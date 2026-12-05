/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-05
 * Direct binary32 arithmetic. Use integer encodings rather than binary64
 * intermediates so promotion, subnormal rounding and overflow are independent
 * of the host floating-point environment and cannot round twice.
 */
#include "ScriptFloat.h"

#include <limits.h>
#include <stddef.h>

#if CHAR_BIT != 8 || UINT32_MAX != UINT32_C(0xffffffff) || UINT64_MAX != UINT64_C(0xffffffffffffffff)
#error "Script float arithmetic requires eight-bit bytes and exact-width integers"
#endif

enum
{
    SCRIPT_FLOAT_WORD_BITS = 64,
    SCRIPT_FLOAT_FRACTION_BITS = 23,
    SCRIPT_FLOAT_ROUND_BITS = 3,
    SCRIPT_FLOAT_EXTENDED_TOP = SCRIPT_FLOAT_FRACTION_BITS + SCRIPT_FLOAT_ROUND_BITS,
    SCRIPT_FLOAT_EXPONENT_BIAS = 127,
    SCRIPT_FLOAT_MIN_EXPONENT = -126,
    SCRIPT_FLOAT_MAX_EXPONENT = 127
};

#define SCRIPT_FLOAT_HIDDEN_BIT (UINT64_C(1) << SCRIPT_FLOAT_FRACTION_BITS)
#define SCRIPT_FLOAT_EXTENDED_BIT (UINT64_C(1) << SCRIPT_FLOAT_EXTENDED_TOP)
#define SCRIPT_FLOAT_ROUND_MASK ((UINT64_C(1) << SCRIPT_FLOAT_ROUND_BITS) - 1)
#define SCRIPT_FLOAT_ROUND_HALF (UINT64_C(1) << (SCRIPT_FLOAT_ROUND_BITS - 1))
#define SCRIPT_FLOAT_MAX_SIGNIFICAND ((SCRIPT_FLOAT_HIDDEN_BIT << 1) - 1)

typedef struct ScriptFloatParts
{
    uint64_t significand;
    int exponent;
} ScriptFloatParts;

/*
 * Damon V. Caskey
 * 2026-12-05
 * Preserve a nonzero discarded tail in the low bit. This sticky bit is
 * required both for midpoint decisions and for strict finite-range rejection.
 */
static uint64_t script_float_shift_sticky(uint64_t value, unsigned distance)
{
    if(distance == 0)
    {
        return value;
    }
    if(distance >= SCRIPT_FLOAT_WORD_BITS)
    {
        return value != 0;
    }
    return (value >> distance) |
        ((value << (SCRIPT_FLOAT_WORD_BITS - distance)) != 0);
}

int ScriptFloat_IsFinite(uint32_t bits)
{
    return (bits & SCRIPT_FLOAT_EXPONENT_MASK) != SCRIPT_FLOAT_EXPONENT_MASK;
}

/*
 * Damon V. Caskey
 * 2026-12-05
 * Normalize each nonzero finite operand to 24 significant bits, including
 * subnormals. Value = significand * 2^(exponent - 23).
 */
static ScriptFloatParts script_float_decode(uint32_t bits)
{
    ScriptFloatParts parts;
    unsigned stored_exponent = (unsigned)((bits & SCRIPT_FLOAT_EXPONENT_MASK) >>
        SCRIPT_FLOAT_FRACTION_BITS);

    parts.significand = bits & SCRIPT_FLOAT_FRACTION_MASK;
    if(stored_exponent)
    {
        parts.significand |= SCRIPT_FLOAT_HIDDEN_BIT;
        parts.exponent = (int)stored_exponent - SCRIPT_FLOAT_EXPONENT_BIAS;
    }
    else
    {
        parts.exponent = SCRIPT_FLOAT_MIN_EXPONENT;
        while(parts.significand < SCRIPT_FLOAT_HIDDEN_BIT)
        {
            parts.significand <<= 1;
            --parts.exponent;
        }
    }
    return parts;
}

/*
 * Damon V. Caskey
 * 2026-12-05
 * Round the normalized significand once, after scaling to the subnormal
 * quantum if necessary. Reject exact overflow before rounding, even when
 * nearest/even would otherwise bring the result back down to FLT_MAX.
 */
static ScriptDecimalStatus script_float_round(uint32_t sign, int exponent,
    uint64_t extended, uint32_t *result_bits)
{
    uint64_t significand, rounding;
    uint32_t encoded;

    if(exponent > SCRIPT_FLOAT_MAX_EXPONENT ||
       (exponent == SCRIPT_FLOAT_MAX_EXPONENT &&
        extended > (SCRIPT_FLOAT_MAX_SIGNIFICAND << SCRIPT_FLOAT_ROUND_BITS)))
    {
        return SCRIPT_DECIMAL_OVERFLOW;
    }
    if(exponent < SCRIPT_FLOAT_MIN_EXPONENT)
    {
        extended = script_float_shift_sticky(extended,
            (unsigned)(SCRIPT_FLOAT_MIN_EXPONENT - exponent));
        exponent = SCRIPT_FLOAT_MIN_EXPONENT;
    }
    significand = extended >> SCRIPT_FLOAT_ROUND_BITS;
    rounding = extended & SCRIPT_FLOAT_ROUND_MASK;
    if(rounding > SCRIPT_FLOAT_ROUND_HALF ||
       (rounding == SCRIPT_FLOAT_ROUND_HALF && (significand & 1)))
    {
        ++significand;
    }
    if(significand >= (SCRIPT_FLOAT_HIDDEN_BIT << 1))
    {
        significand >>= 1;
        ++exponent;
    }
    if(exponent > SCRIPT_FLOAT_MAX_EXPONENT)
    {
        return SCRIPT_DECIMAL_OVERFLOW;
    }
    encoded = sign | ((uint32_t)significand & SCRIPT_FLOAT_FRACTION_MASK);
    if(significand >= SCRIPT_FLOAT_HIDDEN_BIT)
    {
        encoded |= (uint32_t)(exponent + SCRIPT_FLOAT_EXPONENT_BIAS) <<
            SCRIPT_FLOAT_FRACTION_BITS;
    }
    *result_bits = encoded;
    return SCRIPT_DECIMAL_OK;
}

/*
 * Damon V. Caskey
 * 2026-12-05
 * Align the smaller magnitude with guard, round and sticky bits. Deep
 * cancellation occurs only for nearby exponents, where no digits are lost.
 */
static ScriptDecimalStatus script_float_add(uint32_t left_bits,
    uint32_t right_bits, uint32_t *result_bits)
{
    uint32_t left_magnitude = left_bits & ~SCRIPT_FLOAT_SIGN_MASK;
    uint32_t right_magnitude = right_bits & ~SCRIPT_FLOAT_SIGN_MASK;
    ScriptFloatParts left, right;
    uint64_t extended, aligned_right;

    if(!left_magnitude && !right_magnitude)
    {
        *result_bits = left_bits & right_bits & SCRIPT_FLOAT_SIGN_MASK;
        return SCRIPT_DECIMAL_OK;
    }
    if(!left_magnitude || !right_magnitude)
    {
        *result_bits = left_magnitude ? left_bits : right_bits;
        return SCRIPT_DECIMAL_OK;
    }
    if(left_magnitude < right_magnitude)
    {
        uint32_t exchanged = left_bits;
        left_bits = right_bits;
        right_bits = exchanged;
    }
    left = script_float_decode(left_bits);
    right = script_float_decode(right_bits);
    extended = left.significand << SCRIPT_FLOAT_ROUND_BITS;
    aligned_right = script_float_shift_sticky(right.significand << SCRIPT_FLOAT_ROUND_BITS,
        (unsigned)(left.exponent - right.exponent));
    if(((left_bits ^ right_bits) & SCRIPT_FLOAT_SIGN_MASK) == 0)
    {
        extended += aligned_right;
        if(extended >= (SCRIPT_FLOAT_EXTENDED_BIT << 1))
        {
            extended = script_float_shift_sticky(extended, 1);
            ++left.exponent;
        }
    }
    else
    {
        extended -= aligned_right;
        if(!extended)
        {
            *result_bits = 0;
            return SCRIPT_DECIMAL_OK;
        }
        while(extended < SCRIPT_FLOAT_EXTENDED_BIT)
        {
            extended <<= 1;
            --left.exponent;
        }
    }
    return script_float_round(left_bits & SCRIPT_FLOAT_SIGN_MASK,
        left.exponent, extended, result_bits);
}

/*
 * Damon V. Caskey
 * 2026-12-05
 * The entire product of two 24-bit significands fits in one uint64_t. Retain
 * its sticky tail when reducing to the extended single-precision significand.
 */
static ScriptDecimalStatus script_float_multiply(uint32_t left_bits,
    uint32_t right_bits, uint32_t *result_bits)
{
    uint32_t sign = (left_bits ^ right_bits) & SCRIPT_FLOAT_SIGN_MASK;
    ScriptFloatParts left, right;
    uint64_t product;
    int exponent;
    const unsigned product_top = SCRIPT_FLOAT_FRACTION_BITS * 2;
    unsigned shift = product_top - SCRIPT_FLOAT_EXTENDED_TOP;

    if(!(left_bits & ~SCRIPT_FLOAT_SIGN_MASK) || !(right_bits & ~SCRIPT_FLOAT_SIGN_MASK))
    {
        *result_bits = sign;
        return SCRIPT_DECIMAL_OK;
    }
    left = script_float_decode(left_bits);
    right = script_float_decode(right_bits);
    product = left.significand * right.significand;
    exponent = left.exponent + right.exponent;
    if(product & (UINT64_C(1) << (product_top + 1)))
    {
        ++exponent;
        ++shift;
    }
    return script_float_round(sign, exponent,
        script_float_shift_sticky(product, shift), result_bits);
}

/*
 * Damon V. Caskey
 * 2026-12-05
 * Scale the normalized dividend to the extended precision and perform exact
 * integer division. The scaled numerator is at most 51 bits, and any nonzero
 * remainder makes the quotient's low bit sticky.
 */
static ScriptDecimalStatus script_float_divide(uint32_t left_bits,
    uint32_t right_bits, uint32_t *result_bits)
{
    uint32_t sign = (left_bits ^ right_bits) & SCRIPT_FLOAT_SIGN_MASK;
    ScriptFloatParts left, right;
    uint64_t numerator, quotient;
    int exponent;

    if(!(left_bits & ~SCRIPT_FLOAT_SIGN_MASK))
    {
        *result_bits = sign;
        return SCRIPT_DECIMAL_OK;
    }
    left = script_float_decode(left_bits);
    right = script_float_decode(right_bits);
    exponent = left.exponent - right.exponent;
    if(left.significand < right.significand)
    {
        left.significand <<= 1;
        --exponent;
    }
    numerator = left.significand << SCRIPT_FLOAT_EXTENDED_TOP;
    quotient = numerator / right.significand;
    quotient |= (numerator % right.significand) != 0;
    return script_float_round(sign, exponent, quotient, result_bits);
}

ScriptDecimalStatus ScriptFloat_Calculate(uint32_t left_bits,
    uint32_t right_bits, char operation, uint32_t *result_bits)
{
    if(!result_bits || (operation != '+' && operation != '-' &&
                       operation != '*' && operation != '/'))
    {
        return SCRIPT_DECIMAL_INVALID_ARGUMENT;
    }
    if(!ScriptFloat_IsFinite(left_bits) || !ScriptFloat_IsFinite(right_bits))
    {
        return SCRIPT_DECIMAL_NONFINITE;
    }
    if(operation == '/' && !(right_bits & ~SCRIPT_FLOAT_SIGN_MASK))
    {
        return SCRIPT_DECIMAL_DIVIDE_BY_ZERO;
    }
    switch(operation)
    {
        case '+':
        {
            return script_float_add(left_bits, right_bits, result_bits);
        }
        case '-':
        {
            return script_float_add(left_bits, right_bits ^ SCRIPT_FLOAT_SIGN_MASK, result_bits);
        }
        case '*':
        {
            return script_float_multiply(left_bits, right_bits, result_bits);
        }
        case '/':
        {
            return script_float_divide(left_bits, right_bits, result_bits);
        }
        default:
        {
            return SCRIPT_DECIMAL_INVALID_ARGUMENT;
        }
    }
}

ScriptDecimalOrder ScriptFloat_Compare(uint32_t left_bits, uint32_t right_bits)
{
    uint32_t left_magnitude = left_bits & ~SCRIPT_FLOAT_SIGN_MASK;
    uint32_t right_magnitude = right_bits & ~SCRIPT_FLOAT_SIGN_MASK;

    if(left_magnitude > SCRIPT_FLOAT_EXPONENT_MASK || right_magnitude > SCRIPT_FLOAT_EXPONENT_MASK)
    {
        return SCRIPT_DECIMAL_UNORDERED;
    }
    if(left_bits == right_bits || (!left_magnitude && !right_magnitude))
    {
        return SCRIPT_DECIMAL_EQUAL;
    }
    if((left_bits ^ right_bits) & SCRIPT_FLOAT_SIGN_MASK)
    {
        return (left_bits & SCRIPT_FLOAT_SIGN_MASK) ? SCRIPT_DECIMAL_LESS : SCRIPT_DECIMAL_GREATER;
    }
    if(left_bits & SCRIPT_FLOAT_SIGN_MASK)
    {
        return left_magnitude > right_magnitude ? SCRIPT_DECIMAL_LESS : SCRIPT_DECIMAL_GREATER;
    }
    return left_magnitude < right_magnitude ? SCRIPT_DECIMAL_LESS : SCRIPT_DECIMAL_GREATER;
}

/*
 * Damon V. Caskey
 * 2026-12-05
 * Promote directly from the original unsigned magnitude. A uint64_t can
 * straddle a float midpoint by one integer while rounding to that very
 * midpoint as a double, so the double carrier must never mediate this path.
 */
uint32_t ScriptFloat_FromInteger(uint64_t magnitude, int negative, int *exact)
{
    uint64_t remaining = magnitude;
    uint64_t extended;
    int exponent = 0;
    uint32_t result = 0;

    if(exact)
    {
        *exact = 1;
    }
    if(!magnitude)
    {
        return 0;
    }
    while(remaining >>= 1)
    {
        ++exponent;
    }
    if(exact && exponent > SCRIPT_FLOAT_FRACTION_BITS)
    {
        unsigned discarded = (unsigned)(exponent - SCRIPT_FLOAT_FRACTION_BITS);
        *exact = (magnitude & ((UINT64_C(1) << discarded) - 1)) == 0;
    }
    if(exponent <= SCRIPT_FLOAT_EXTENDED_TOP)
    {
        extended = magnitude << (SCRIPT_FLOAT_EXTENDED_TOP - exponent);
    }
    else
    {
        extended = script_float_shift_sticky(magnitude,
            (unsigned)(exponent - SCRIPT_FLOAT_EXTENDED_TOP));
    }
    /* Every uint64_t magnitude rounds within the finite binary32 range. */
    script_float_round(negative ? SCRIPT_FLOAT_SIGN_MASK : 0, exponent, extended, &result);
    return result;
}
