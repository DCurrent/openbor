/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c) OpenBOR Team
 */

#include "NumericText.h"

#include <float.h>
#include <limits.h>
#include <string.h>

#if CHAR_BIT != 8 || FLT_RADIX != 2 || DBL_MANT_DIG != 53 || \
    DBL_MIN_EXP != -1021 || DBL_MAX_EXP != 1024
#error "Deterministic numeric text conversion requires IEEE binary64 double."
#endif
#if FLT_MANT_DIG != 24 || FLT_MIN_EXP != -125 || FLT_MAX_EXP != 128
#error "Deterministic float text conversion requires IEEE binary32 float."
#endif

typedef char script_numeric_float_size[(sizeof(float) == sizeof(uint32_t)) ? 1 : -1];
typedef char script_numeric_double_size[(sizeof(double) == sizeof(uint64_t)) ? 1 : -1];

/*
 * Damon V. Caskey
 * 2026-12-03
 *
 * Keep enough decimal digits to resolve every binary64 rounding boundary.
 * A finite binary64 value or rounding boundary has the form m * 2^e, where
 * m needs at most 54 bits. For e >= 0 it is an integer with at most 309
 * decimal digits, including the overflow boundary. For e < 0, -e is at most
 * 1075 and its terminating decimal coefficient is m * 5^(-e). That needs at
 * most 768 decimal digits because:
 *     log10(m * 5^(-e)) < 54 * log10(2) + 1075 * log10(5) < 768.
 *
 * We retain 800 significant decimal digits and remember whether any later
 * digit is nonzero. A discarded positive tail can cross a rounding boundary
 * only when that boundary equals the retained prefix; the sticky bit then
 * chooses the value above the tie. It also distinguishes an exact value
 * from a longer, inexact spelling that rounds to that same value.
 *
 * Hexadecimal needs at most 54 significant bits at a boundary; retaining 32
 * hex digits is more than sufficient. The same positive-tail argument applies.
 * This is not an input precision limit: arbitrarily distant nonzero digits
 * can still decide a tie, within the existing script string length policy.
 *
 * Decimal orders outside [-324, 308] cannot round to a finite nonzero double.
 * Within those orders, the retained significand and powers of ten need fewer
 * than 3,800 bits even after scaling and quotient comparisons. 4,096 bits
 * bounds every intermediate without allocation or host floating arithmetic.
 */
#define NUMERIC_DECIMAL_DIGITS 800U
#define NUMERIC_HEX_DIGITS      32U
#define NUMERIC_BIG_WORDS      128U
#define NUMERIC_EXPONENT_LIMIT 1000000

typedef struct NumericBig
{
    uint32_t word[NUMERIC_BIG_WORDS];
    unsigned used;
} NumericBig;

/*
 * Damon V. Caskey
 * 2026-12-05
 * Reuse the exact rational parser and midpoint formatter at either storage
 * precision. The existing binary64 bounds on the big integer workspace also
 * cover every binary32 case. A float is rounded once, not via double.
 */
typedef struct NumericRealFormat
{
    unsigned fraction_bits;
    int exponent_bias;
    uint64_t sign_mask;
    uint64_t fraction_mask;
    int max_decimal_order;
    int min_decimal_order;
    unsigned shortest_digits;
    const char *range_reason;
    const char *underflow_reason;
    const char *rounded_reason;
    const char *formatted_reason;
} NumericRealFormat;

static const NumericRealFormat numeric_binary64 =
{
    52, 1023, UINT64_C(0x8000000000000000), UINT64_C(0x000fffffffffffff),
    308, -324, 17,
    "value exceeds the finite binary64 range",
    "nonzero value is too small to retain as a nonzero binary64 number",
    "value rounds to the nearest binary64 number",
    "shortest decimal text is rounded and preserves the original binary64 bits"
};

static const NumericRealFormat numeric_binary32 =
{
    23, 127, UINT64_C(0x80000000), UINT64_C(0x007fffff),
    38, -46, 9,
    "value exceeds the finite binary32 range",
    "nonzero value is too small to retain as a nonzero binary32 number",
    "value rounds to the nearest binary32 number",
    "shortest decimal text is rounded and preserves the original binary32 bits"
};

static ScriptConversionStatus numeric_result(ScriptConversionInfo *info,
                                            ScriptConversionStatus status,
                                            size_t offset, const char *reason)
{
    if(info)
    {
        info->status = status;
        info->offset = offset;
        info->reason = reason;
    }
    return status;
}

static int numeric_space(unsigned char value)
{
    return value == ' ' || value == '\t' || value == '\n' ||
           value == '\r' || value == '\f' || value == '\v';
}

static int numeric_digit(unsigned char value, int hexadecimal)
{
    if(value >= '0' && value <= '9') return value - '0';
    if(hexadecimal && value >= 'a' && value <= 'f') return value - 'a' + 10;
    if(hexadecimal && value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

static int numeric_word_equal(const char *text, size_t length, const char *word)
{
    size_t i;
    for(i = 0; i < length && word[i]; ++i)
    {
        unsigned char value = (unsigned char)text[i];
        if(value >= 'A' && value <= 'Z') value += 'a' - 'A';
        if(value != (unsigned char)word[i]) return 0;
    }
    return i == length && word[i] == '\0';
}

static int numeric_nonfinite(const char *text, size_t length)
{
    size_t i;
    if(numeric_word_equal(text, length, "inf") ||
       numeric_word_equal(text, length, "infinity") ||
       numeric_word_equal(text, length, "nan")) return 1;
    if(length < 5 || !numeric_word_equal(text, 3, "nan") ||
       text[3] != '(' || text[length - 1] != ')') return 0;
    for(i = 4; i + 1 < length; ++i)
    {
        unsigned char value = (unsigned char)text[i];
        if(!((value >= '0' && value <= '9') ||
             (value >= 'A' && value <= 'Z') ||
             (value >= 'a' && value <= 'z') || value == '_')) return 0;
    }
    return 1;
}

static void numeric_big_set(NumericBig *number, uint32_t value)
{
    memset(number, 0, sizeof(*number));
    number->word[0] = value;
    number->used = value ? 1U : 0U;
}

static int numeric_big_multiply_add(NumericBig *number, unsigned factor, unsigned digit)
{
    uint64_t carry = digit;
    unsigned i;
    for(i = 0; i < number->used; ++i)
    {
        uint64_t value = (uint64_t)number->word[i] * factor + carry;
        number->word[i] = (uint32_t)value;
        carry = value >> 32;
    }
    if(carry)
    {
        if(number->used == NUMERIC_BIG_WORDS) return 0;
        number->word[number->used++] = (uint32_t)carry;
    }
    return 1;
}

static unsigned numeric_big_bits(const NumericBig *number)
{
    unsigned result;
    uint32_t top;
    if(!number->used) return 0;
    result = (number->used - 1) * 32;
    top = number->word[number->used - 1];
    do { ++result; top >>= 1; } while(top);
    return result;
}

static int numeric_big_shift(NumericBig *number, unsigned bits)
{
    unsigned words = bits / 32, remainder = bits % 32, i, extra;
    uint32_t carry = 0;
    if(!number->used || !bits) return 1;
    extra = remainder && (number->word[number->used - 1] >> (32 - remainder));
    if(words > NUMERIC_BIG_WORDS ||
       number->used + words + extra > NUMERIC_BIG_WORDS) return 0;
    if(remainder)
    {
        for(i = 0; i < number->used; ++i)
        {
            uint64_t value = ((uint64_t)number->word[i] << remainder) | carry;
            number->word[i] = (uint32_t)value;
            carry = (uint32_t)(value >> 32);
        }
        if(carry) number->word[number->used++] = carry;
    }
    if(words)
    {
        for(i = number->used; i-- > 0;) number->word[i + words] = number->word[i];
        memset(number->word, 0, words * sizeof(number->word[0]));
        number->used += words;
    }
    return 1;
}

static int numeric_big_compare(const NumericBig *left, const NumericBig *right)
{
    unsigned i;
    if(left->used != right->used) return left->used > right->used ? 1 : -1;
    for(i = left->used; i-- > 0;)
    {
        if(left->word[i] != right->word[i]) return left->word[i] > right->word[i] ? 1 : -1;
    }
    return 0;
}

/* Caller has already established left >= right. */
static void numeric_big_subtract(NumericBig *left, const NumericBig *right)
{
    unsigned i;
    uint64_t borrow = 0;
    for(i = 0; i < left->used; ++i)
    {
        uint64_t subtrahend = (i < right->used ? right->word[i] : 0) + borrow;
        uint64_t value = left->word[i];
        left->word[i] = (uint32_t)(value - subtrahend);
        borrow = value < subtrahend;
    }
    while(left->used && !left->word[left->used - 1]) --left->used;
}

/* The caller scales this quotient to at most 53 bits. Leave the exact
 * remainder in numerator so both rounding and exactness use the same fact. */
static int numeric_big_divide(NumericBig *numerator, const NumericBig *denominator,
                              uint64_t *quotient)
{
    NumericBig shifted;
    int bit = (int)numeric_big_bits(numerator) - (int)numeric_big_bits(denominator);
    *quotient = 0;
    if(bit >= 64) return 0;
    for(; bit >= 0; --bit)
    {
        shifted = *denominator;
        if(!numeric_big_shift(&shifted, (unsigned)bit)) return 0;
        if(numeric_big_compare(numerator, &shifted) >= 0)
        {
            numeric_big_subtract(numerator, &shifted);
            *quotient |= UINT64_C(1) << bit;
        }
    }
    return 1;
}

static ScriptConversionStatus numeric_encode(NumericBig numerator, NumericBig denominator,
                                             int negative, int sticky, uint64_t *output,
                                             const NumericRealFormat *format,
                                             ScriptConversionInfo *info)
{
    NumericBig comparison;
    uint64_t significand, bits;
    int exponent, quantum, relation, inexact;
    const int min_exponent = 1 - format->exponent_bias;
    const int min_quantum = min_exponent - (int)format->fraction_bits;
    exponent = (int)numeric_big_bits(&numerator) - (int)numeric_big_bits(&denominator);
    if(exponent >= 0)
    {
        comparison = denominator;
        if(!numeric_big_shift(&comparison, (unsigned)exponent)) goto capacity;
        if(numeric_big_compare(&numerator, &comparison) < 0) --exponent;
    }
    else
    {
        comparison = numerator;
        if(!numeric_big_shift(&comparison, (unsigned)-exponent)) goto capacity;
        if(numeric_big_compare(&comparison, &denominator) < 0) --exponent;
    }
    if(exponent > format->exponent_bias) goto overflow;
    if(exponent < min_quantum - 1) goto underflow;
    quantum = exponent >= min_exponent ? exponent - (int)format->fraction_bits : min_quantum;
    if(quantum < 0)
    {
        if(!numeric_big_shift(&numerator, (unsigned)-quantum)) goto capacity;
    }
    else if(!numeric_big_shift(&denominator, (unsigned)quantum)) goto capacity;
    if(!numeric_big_divide(&numerator, &denominator, &significand)) goto capacity;
    inexact = numerator.used != 0 || sticky;
    comparison = numerator;
    if(!numeric_big_shift(&comparison, 1)) goto capacity;
    relation = numeric_big_compare(&comparison, &denominator);
    if(relation > 0 || (relation == 0 && (sticky || (significand & 1)))) ++significand;

    if(exponent >= min_exponent)
    {
        if(significand == (UINT64_C(1) << (format->fraction_bits + 1)))
        {
            significand >>= 1;
            ++exponent;
        }
        if(exponent > format->exponent_bias) goto overflow;
        bits = ((uint64_t)(exponent + format->exponent_bias) << format->fraction_bits) |
               (significand & format->fraction_mask);
    }
    else
    {
        if(!significand) goto underflow;
        /* Rounding the largest subnormal up produces the smallest normal.
         * Its encoded bits are also exactly this integer significand. */
        bits = significand;
    }
    if(negative) bits |= format->sign_mask;
    *output = bits;
    return numeric_result(info, inexact ? CONVERSION_ROUNDED : CONVERSION_EXACT,
                          SCRIPT_CONVERSION_NO_OFFSET,
                          inexact ? format->rounded_reason : "value is exactly representable");

overflow:
    return numeric_result(info, CONVERSION_REJECTED_RANGE, SCRIPT_CONVERSION_NO_OFFSET,
                          format->range_reason);
underflow:
    return numeric_result(info, CONVERSION_REJECTED_RANGE, SCRIPT_CONVERSION_NO_OFFSET,
                          format->underflow_reason);
capacity:
    return numeric_result(info, CONVERSION_REJECTED_RANGE, SCRIPT_CONVERSION_NO_OFFSET,
                          "numeric conversion exceeded its bounded working capacity");
}

/*
 * Damon V. Caskey
 * 2026-12-03
 *
 * Formatting uses the same bounded integers as parsing. A dyadic m * 2^e
 * has an exact decimal coefficient: m << e when e >= 0, or m * 5^(-e)
 * with decimal scale e when e < 0. The value and both binary64 midpoint
 * boundaries fit the coefficient bound proved above. No approximate power
 * of ten, host decimal formatting, floating arithmetic, or locale is used.
 */
typedef struct NumericDecimal
{
    char digit[NUMERIC_DECIMAL_DIGITS + 1];
    unsigned length;
    int scale;
} NumericDecimal;

static unsigned numeric_u64_digits(uint64_t value, char *output)
{
    char reverse[20];
    unsigned length = 0, i;
    do
    {
        reverse[length++] = (char)('0' + value % 10);
        value /= 10;
    } while(value);
    for(i = 0; i < length; ++i) output[i] = reverse[length - i - 1];
    return length;
}

/* The divisor is 10^9, so the combined remainder and next word fit uint64_t. */
static uint32_t numeric_big_divide_small(NumericBig *number, uint32_t divisor)
{
    uint64_t remainder = 0;
    unsigned i;
    for(i = number->used; i-- > 0;)
    {
        uint64_t value = (remainder << 32) | number->word[i];
        number->word[i] = (uint32_t)(value / divisor);
        remainder = value % divisor;
    }
    while(number->used && !number->word[number->used - 1]) --number->used;
    return (uint32_t)remainder;
}

static int numeric_decimal_from_dyadic(uint64_t significand, int exponent,
                                       NumericDecimal *decimal)
{
    NumericBig coefficient;
    uint32_t group[(NUMERIC_DECIMAL_DIGITS + 8) / 9];
    unsigned count = 0, i;
    int power;

    /* Cancel factors of two first. This is exact and avoids constructing
     * needless decimal zeroes for ordinary integers and simple fractions. */
    while(exponent < 0 && !(significand & 1))
    {
        significand >>= 1;
        ++exponent;
    }
    numeric_big_set(&coefficient, (uint32_t)significand);
    if(significand >> 32)
    {
        coefficient.word[1] = (uint32_t)(significand >> 32);
        coefficient.used = 2;
    }
    decimal->scale = exponent < 0 ? exponent : 0;
    if(exponent >= 0)
    {
        if(!numeric_big_shift(&coefficient, (unsigned)exponent)) return 0;
    }
    else
    {
        for(power = exponent; power < 0; ++power)
            if(!numeric_big_multiply_add(&coefficient, 5, 0)) return 0;
    }

    do
    {
        if(count == sizeof(group) / sizeof(group[0])) return 0;
        group[count++] = numeric_big_divide_small(&coefficient, UINT32_C(1000000000));
    } while(coefficient.used);
    decimal->length = numeric_u64_digits(group[--count], decimal->digit);
    while(count)
    {
        uint32_t value = group[--count];
        if(decimal->length + 9 > NUMERIC_DECIMAL_DIGITS) return 0;
        for(i = 9; i-- > 0;)
        {
            decimal->digit[decimal->length + i] = (char)('0' + value % 10);
            value /= 10;
        }
        decimal->length += 9;
    }
    while(decimal->length > 1 && decimal->digit[decimal->length - 1] == '0')
    {
        --decimal->length;
        ++decimal->scale;
    }
    decimal->digit[decimal->length] = '\0';
    return 1;
}

/* Both coefficients have no leading zeroes. Decimal order decides first;
 * equal orders can then be compared as digit streams padded with zeroes. */
static int numeric_decimal_compare(uint64_t coefficient, int scale,
                                   const NumericDecimal *right)
{
    char digit[20];
    unsigned length = numeric_u64_digits(coefficient, digit), i, count;
    int left_order = (int)length + scale;
    int right_order = (int)right->length + right->scale;
    if(left_order != right_order) return left_order > right_order ? 1 : -1;
    count = length > right->length ? length : right->length;
    for(i = 0; i < count; ++i)
    {
        char left_digit = i < length ? digit[i] : '0';
        char right_digit = i < right->length ? right->digit[i] : '0';
        if(left_digit != right_digit) return left_digit > right_digit ? 1 : -1;
    }
    return 0;
}

static int numeric_decimal_eligible(uint64_t coefficient, int scale,
                                    const NumericDecimal *lower,
                                    const NumericDecimal *upper, int inclusive)
{
    int comparison = numeric_decimal_compare(coefficient, scale, lower);
    if(comparison < 0 || (!comparison && !inclusive)) return 0;
    comparison = numeric_decimal_compare(coefficient, scale, upper);
    return comparison < 0 || (!comparison && inclusive);
}

static ScriptConversionStatus numeric_publish_text(const char *text, size_t count,
                                                    ScriptConversionStatus status,
                                                    char *output, size_t capacity,
                                                    size_t *length,
                                                    const NumericRealFormat *format,
                                                    ScriptConversionInfo *info)
{
    if(output && capacity <= count)
        return numeric_result(info, CONVERSION_REJECTED_RANGE, SCRIPT_CONVERSION_NO_OFFSET,
                              "numeric text output buffer is too small, including its terminator");
    if(output) memcpy(output, text, count + 1);
    if(length) *length = count;
    return numeric_result(info, status, SCRIPT_CONVERSION_NO_OFFSET,
                          status == CONVERSION_EXACT
                              ? "numeric text equals the input exactly"
                              : format->formatted_reason);
}

ScriptConversionStatus ScriptNumeric_FormatInteger(uint64_t magnitude, int negative,
                                                   char *output, size_t capacity,
                                                   size_t *length,
                                                   ScriptConversionInfo *info)
{
    char text[SCRIPT_NUMERIC_FORMAT_BUFFER_LENGTH];
    unsigned count = 0;
    if(negative && magnitude) text[count++] = '-';
    count += numeric_u64_digits(magnitude, text + count);
    text[count] = '\0';
    return numeric_publish_text(text, count, CONVERSION_EXACT, output, capacity, length,
                                &numeric_binary64, info);
}

static ScriptConversionStatus numeric_format_real(uint64_t bits, char *output,
                                                  size_t capacity, size_t *length,
                                                  const NumericRealFormat *format,
                                                  ScriptConversionInfo *info)
{
    NumericDecimal exact, lower, upper;
    uint64_t significand, prefix = 0, chosen = 0;
    unsigned exponent_field, precision, count = 0, digits, i;
    int negative, exponent, scale = 0, inclusive, fixed_point, order;
    char text[SCRIPT_NUMERIC_FORMAT_BUFFER_LENGTH], digit[20];
    ScriptConversionStatus status;
    const unsigned reserved_exponent = (unsigned)(2 * format->exponent_bias + 1);
    const uint64_t hidden_bit = UINT64_C(1) << format->fraction_bits;

    negative = (bits & format->sign_mask) != 0;
    exponent_field = (unsigned)((bits >> format->fraction_bits) & reserved_exponent);
    significand = bits & format->fraction_mask;
    if(exponent_field == reserved_exponent)
        return numeric_result(info, CONVERSION_REJECTED_NONFINITE, SCRIPT_CONVERSION_NO_OFFSET,
                              "NaN and infinity are not permitted numeric inputs");
    if(negative) text[count++] = '-';
    if(!exponent_field && !significand)
    {
        text[count++] = '0';
        text[count] = '\0';
        return numeric_publish_text(text, count, CONVERSION_EXACT, output, capacity, length, format, info);
    }
    exponent = (exponent_field ? (int)exponent_field : 1) -
               format->exponent_bias - (int)format->fraction_bits;
    if(exponent_field) significand |= hidden_bit;
    inclusive = !(significand & 1);

    if(!numeric_decimal_from_dyadic(significand, exponent, &exact) ||
       !numeric_decimal_from_dyadic(2 * significand + 1, exponent - 1, &upper))
        goto capacity;
    /* Powers of two above the smallest normal have a predecessor spacing
     * half as large as their successor spacing. The smallest normal still
     * has the uniform spacing of its subnormal predecessor. */
    if(exponent_field > 1 && significand == hidden_bit)
    {
        if(!numeric_decimal_from_dyadic(4 * significand - 1, exponent - 2, &lower))
            goto capacity;
    }
    else if(!numeric_decimal_from_dyadic(2 * significand - 1, exponent - 1, &lower))
        goto capacity;

    /*
     * At each precision, floor and ceil are the adjacent decimal grid points
     * around the exact value. Every other point on that grid is farther away
     * on one side, so an eligible point implies an eligible adjacent point.
     * If the interval crosses a decimal decade, the shared power of ten is
     * already considered at precision one; a shorter representation on the
     * other side cannot be missed. Increasing precision therefore finds the
     * fewest significant digits. Seventeen suffice for binary64, nine for binary32.
     *
     * The interval uses exact predecessor/successor midpoints, including each
     * endpoint only when this binary significand is even. This also excludes
     * the minimum subnormal's tie to zero and the maximum's tie to infinity. When
     * both adjacent decimals are eligible, exact discarded digits select the
     * closest, and an exact decimal half-way tie selects an even coefficient.
     */
    for(precision = 1; precision <= format->shortest_digits && precision <= exact.length; ++precision)
    {
        int floor_ok, ceil_ok;
        prefix = prefix * 10 + (unsigned)(exact.digit[precision - 1] - '0');
        scale = exact.scale + (int)(exact.length - precision);
        floor_ok = numeric_decimal_eligible(prefix, scale, &lower, &upper, inclusive);
        ceil_ok = precision < exact.length &&
                  numeric_decimal_eligible(prefix + 1, scale, &lower, &upper, inclusive);
        if(!floor_ok && !ceil_ok) continue;
        chosen = prefix;
        if(!floor_ok) ++chosen;
        else if(ceil_ok)
        {
            /* The exact coefficient has no trailing zeroes. Consequently,
             * any digits beyond a discarded 5 make the remainder > 1/2. */
            char next = exact.digit[precision];
            if(next > '5' || (next == '5' &&
               (precision + 1 < exact.length || (prefix & 1)))) ++chosen;
        }
        break;
    }
    if(!chosen) goto capacity;
    status = numeric_decimal_compare(chosen, scale, &exact) == 0
                 ? CONVERSION_EXACT : CONVERSION_ROUNDED;
    while(chosen % 10 == 0)
    {
        chosen /= 10;
        ++scale;
    }
    digits = numeric_u64_digits(chosen, digit);
    order = (int)digits - 1 + scale;
    if(order >= -4 && order <= 15)
    {
        fixed_point = (int)digits + scale;
        if(fixed_point <= 0)
        {
            text[count++] = '0';
            text[count++] = '.';
            while(fixed_point++ < 0) text[count++] = '0';
            for(i = 0; i < digits; ++i) text[count++] = digit[i];
        }
        else
        {
            for(i = 0; i < digits; ++i)
            {
                if(i == (unsigned)fixed_point) text[count++] = '.';
                text[count++] = digit[i];
            }
            while(fixed_point-- > (int)digits) text[count++] = '0';
        }
    }
    else
    {
        text[count++] = digit[0];
        if(digits > 1)
        {
            text[count++] = '.';
            for(i = 1; i < digits; ++i) text[count++] = digit[i];
        }
        text[count++] = 'e';
        text[count++] = order < 0 ? '-' : '+';
        count += numeric_u64_digits((uint64_t)(order < 0 ? -order : order), text + count);
    }
    text[count] = '\0';
    return numeric_publish_text(text, count, status, output, capacity, length, format, info);

capacity:
    return numeric_result(info, CONVERSION_REJECTED_RANGE, SCRIPT_CONVERSION_NO_OFFSET,
                          "numeric formatting exceeded its bounded working capacity");
}

static int numeric_binary64_supported(void)
{
    double one = 1.0;
    uint64_t bits;
    memcpy(&bits, &one, sizeof(bits));
    return bits == UINT64_C(0x3ff0000000000000);
}

static int numeric_binary32_supported(void)
{
    float one = 1.0f;
    uint32_t bits;
    memcpy(&bits, &one, sizeof(bits));
    return bits == UINT32_C(0x3f800000);
}

ScriptConversionStatus ScriptNumeric_FormatDecimal(double value, char *output,
                                                   size_t capacity, size_t *length,
                                                   ScriptConversionInfo *info)
{
    uint64_t bits;
    if(!numeric_binary64_supported())
        return numeric_result(info, CONVERSION_REJECTED_TYPE, SCRIPT_CONVERSION_NO_OFFSET,
                              "numeric conversion requires the supported binary64 representation");
    memcpy(&bits, &value, sizeof(bits));
    return numeric_format_real(bits, output, capacity, length, &numeric_binary64, info);
}

ScriptConversionStatus ScriptNumeric_FormatFloat(float value, char *output,
                                                 size_t capacity, size_t *length,
                                                 ScriptConversionInfo *info)
{
    uint32_t bits;
    if(!numeric_binary32_supported())
        return numeric_result(info, CONVERSION_REJECTED_TYPE, SCRIPT_CONVERSION_NO_OFFSET,
                              "numeric conversion requires the supported binary32 representation");
    memcpy(&bits, &value, sizeof(bits));
    return numeric_format_real(bits, output, capacity, length, &numeric_binary32, info);
}

static ScriptConversionStatus numeric_parse_real(const char *text, size_t length,
                                                 uint64_t *output,
                                                 const NumericRealFormat *format,
                                                 ScriptConversionInfo *info)
{
    NumericBig numerator, denominator;
    size_t cursor = 0, end = length, number_start;
    unsigned fraction_digits = 0, significant_digits = 0, retained_digits = 0;
    unsigned limit, base;
    int negative = 0, hexadecimal = 0, point = 0, digits = 0, sticky = 0;
    int exponent = 0, exponent_negative = 0, scale, order, digit;

    if(!text || !output)
        return numeric_result(info, CONVERSION_REJECTED_TYPE, SCRIPT_CONVERSION_NO_OFFSET,
                              "numeric text conversion requires input and output storage");
    if(length > SCRIPT_NUMERIC_TEXT_MAX_LENGTH)
        return numeric_result(info, CONVERSION_REJECTED_FORMAT, SCRIPT_NUMERIC_TEXT_MAX_LENGTH,
                              "numeric text exceeds the script string length limit");
    /* float.h establishes the arithmetic profile; this also rejects a mixed
     * byte-order representation before manufacturing any floating bits. */
    if(format == &numeric_binary32 ? !numeric_binary32_supported() : !numeric_binary64_supported())
        return numeric_result(info, CONVERSION_REJECTED_TYPE, SCRIPT_CONVERSION_NO_OFFSET,
                              format == &numeric_binary32
                                ? "numeric conversion requires the supported binary32 representation"
                                : "numeric conversion requires the supported binary64 representation");
    while(cursor < end && numeric_space((unsigned char)text[cursor])) ++cursor;
    while(end > cursor && numeric_space((unsigned char)text[end - 1])) --end;
    if(cursor == end)
        return numeric_result(info, CONVERSION_REJECTED_FORMAT, cursor,
                              "expected a number; input is empty or contains only whitespace");
    if(text[cursor] == '+' || text[cursor] == '-') negative = text[cursor++] == '-';
    number_start = cursor;
    if(numeric_nonfinite(text + cursor, end - cursor))
        return numeric_result(info, CONVERSION_REJECTED_NONFINITE, cursor,
                              "NaN and infinity are not permitted numeric inputs");
    if(cursor + 1 < end && text[cursor] == '0' &&
       (text[cursor + 1] == 'x' || text[cursor + 1] == 'X'))
    {
        hexadecimal = 1;
        cursor += 2;
    }
    base = hexadecimal ? 16U : 10U;
    limit = hexadecimal ? NUMERIC_HEX_DIGITS : NUMERIC_DECIMAL_DIGITS;
    numeric_big_set(&numerator, 0);
    while(cursor < end)
    {
        digit = numeric_digit((unsigned char)text[cursor], hexadecimal);
        if(digit >= 0)
        {
            digits = 1;
            if(point) ++fraction_digits;
            if(digit || significant_digits)
            {
                ++significant_digits;
                if(retained_digits < limit)
                {
                    if(!numeric_big_multiply_add(&numerator, base, (unsigned)digit))
                        return numeric_result(info, CONVERSION_REJECTED_RANGE, cursor,
                                              "numeric significand exceeded its bounded working capacity");
                    ++retained_digits;
                }
                else if(digit) sticky = 1;
            }
            ++cursor;
        }
        else if(text[cursor] == '.' && !point)
        {
            point = 1;
            ++cursor;
        }
        else break;
    }
    if(!digits)
        return numeric_result(info, CONVERSION_REJECTED_FORMAT, cursor,
                              hexadecimal ? "expected a hexadecimal digit" : "expected a decimal digit");
    if(cursor < end && (hexadecimal ? (text[cursor] == 'p' || text[cursor] == 'P')
                                   : (text[cursor] == 'e' || text[cursor] == 'E')))
    {
        ++cursor;
        if(cursor < end && (text[cursor] == '+' || text[cursor] == '-'))
            exponent_negative = text[cursor++] == '-';
        if(cursor == end || text[cursor] < '0' || text[cursor] > '9')
            return numeric_result(info, CONVERSION_REJECTED_FORMAT, cursor,
                                  "exponent is missing its decimal digits");
        do
        {
            digit = text[cursor++] - '0';
            if(exponent < NUMERIC_EXPONENT_LIMIT)
            {
                exponent = exponent * 10 + digit;
                if(exponent > NUMERIC_EXPONENT_LIMIT) exponent = NUMERIC_EXPONENT_LIMIT;
            }
        } while(cursor < end && text[cursor] >= '0' && text[cursor] <= '9');
        if(exponent_negative) exponent = -exponent;
    }
    if(cursor != end)
        return numeric_result(info, CONVERSION_REJECTED_FORMAT, cursor,
                              "unexpected character after numeric value");
    if(!significant_digits)
    {
        *output = negative ? format->sign_mask : UINT64_C(0);
        return numeric_result(info, CONVERSION_EXACT, SCRIPT_CONVERSION_NO_OFFSET,
                              "zero is exactly representable");
    }

    /* Discarded leading zeros do not enter the significand. Discarded trailing
     * positions do enter its scale, even when their digits were all zero. */
    scale = exponent - (int)fraction_digits * (hexadecimal ? 4 : 1) +
            (int)(significant_digits - retained_digits) * (hexadecimal ? 4 : 1);
    order = hexadecimal ? (int)numeric_big_bits(&numerator) - 1 + scale
                        : (int)retained_digits - 1 + scale;
    if(order > (hexadecimal ? format->exponent_bias : format->max_decimal_order))
        return numeric_result(info, CONVERSION_REJECTED_RANGE, number_start,
                              format->range_reason);
    if(order < (hexadecimal ? -format->exponent_bias - (int)format->fraction_bits : format->min_decimal_order))
        return numeric_result(info, CONVERSION_REJECTED_RANGE, number_start,
                              format->underflow_reason);
    numeric_big_set(&denominator, 1);
    if(hexadecimal)
    {
        if(scale >= 0)
        {
            if(!numeric_big_shift(&numerator, (unsigned)scale)) goto capacity;
        }
        else if(!numeric_big_shift(&denominator, (unsigned)-scale)) goto capacity;
    }
    else if(scale >= 0)
    {
        while(scale-- > 0) if(!numeric_big_multiply_add(&numerator, 10, 0)) goto capacity;
    }
    else
    {
        while(scale++ < 0) if(!numeric_big_multiply_add(&denominator, 10, 0)) goto capacity;
    }
    return numeric_encode(numerator, denominator, negative, sticky, output, format, info);

capacity:
    return numeric_result(info, CONVERSION_REJECTED_RANGE, SCRIPT_CONVERSION_NO_OFFSET,
                          "numeric conversion exceeded its bounded working capacity");
}

/*
 * Damon V. Caskey
 * 2026-12-05
 * Publish the correctly sized encoding only after the common parser accepts
 * the entire input. No conversion through another floating carrier occurs.
 */
ScriptConversionStatus ScriptNumeric_ParseDecimal(const char *text, size_t length,
                                                  double *output,
                                                  ScriptConversionInfo *info)
{
    uint64_t bits;
    ScriptConversionStatus status = numeric_parse_real(text, length, output ? &bits : NULL,
                                                       &numeric_binary64, info);
    if(ScriptConversion_IsAccepted(status))
    {
        memcpy(output, &bits, sizeof(bits));
    }
    return status;
}

ScriptConversionStatus ScriptNumeric_ParseFloat(const char *text, size_t length,
                                                float *output,
                                                ScriptConversionInfo *info)
{
    uint64_t bits;
    ScriptConversionStatus status = numeric_parse_real(text, length, output ? &bits : NULL,
                                                       &numeric_binary32, info);
    if(ScriptConversion_IsAccepted(status))
    {
        uint32_t float_bits = (uint32_t)bits;
        memcpy(output, &float_bits, sizeof(float_bits));
    }
    return status;
}
