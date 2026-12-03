/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-03
 * Finite binary64 script arithmetic using only fixed-width unsigned integers.
 * Keep this core independent of the host floating-point environment. Native
 * physics and transcendental functions have separate execution contracts.
 */
#include "ScriptDecimal.h"

#include <limits.h>
#include <stddef.h>

#if CHAR_BIT != 8 || UINT64_MAX != UINT64_C(0xffffffffffffffff)
#error "Script decimal arithmetic requires eight-bit bytes and uint64_t"
#endif

enum
{
    SCRIPT_DECIMAL_WORD_BITS = 64,
    SCRIPT_DECIMAL_HALF_BITS = 32,
    SCRIPT_DECIMAL_FRACTION_BITS = 52,
    SCRIPT_DECIMAL_PRECISION_BITS = SCRIPT_DECIMAL_FRACTION_BITS + 1,
    SCRIPT_DECIMAL_ROUND_BITS = 3,
    SCRIPT_DECIMAL_EXTENDED_TOP = SCRIPT_DECIMAL_FRACTION_BITS + SCRIPT_DECIMAL_ROUND_BITS,
    SCRIPT_DECIMAL_DIVISION_CHUNK_BITS = SCRIPT_DECIMAL_WORD_BITS - SCRIPT_DECIMAL_PRECISION_BITS,
    SCRIPT_DECIMAL_EXPONENT_BIAS = 1023,
    SCRIPT_DECIMAL_MIN_EXPONENT = -1022,
    SCRIPT_DECIMAL_MAX_EXPONENT = 1023
};

#define SCRIPT_DECIMAL_HIDDEN_BIT (UINT64_C(1) << SCRIPT_DECIMAL_FRACTION_BITS)
#define SCRIPT_DECIMAL_EXTENDED_BIT (UINT64_C(1) << SCRIPT_DECIMAL_EXTENDED_TOP)
#define SCRIPT_DECIMAL_ROUND_MASK ((UINT64_C(1) << SCRIPT_DECIMAL_ROUND_BITS) - 1)
#define SCRIPT_DECIMAL_ROUND_HALF (UINT64_C(1) << (SCRIPT_DECIMAL_ROUND_BITS - 1))
#define SCRIPT_DECIMAL_HALF_MASK UINT64_C(0xffffffff)
#define SCRIPT_DECIMAL_MAX_SIGNIFICAND ((SCRIPT_DECIMAL_HIDDEN_BIT << 1) - 1)

typedef struct ScriptDecimalParts
{
    uint64_t significand;
    int exponent;
} ScriptDecimalParts;

typedef struct ScriptDecimalProduct
{
    uint64_t high;
    uint64_t low;
} ScriptDecimalProduct;

/*
 * Function: ScriptDecimal_IsFinite
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Classify an encoding without loading it into floating arithmetic.
 * Parameters: bits is the original binary64 encoding.
 * Returns: Nonzero for a finite value, including either signed zero.
 */
int ScriptDecimal_IsFinite(uint64_t bits)
{
    /* The reserved all-ones exponent covers both infinities and all NaNs. */
    return (bits & SCRIPT_DECIMAL_EXPONENT_MASK) != SCRIPT_DECIMAL_EXPONENT_MASK;
}

/*
 * Function: script_decimal_shift_sticky
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Retain evidence of every discarded nonzero digit during alignment.
 * Parameters: value is an unsigned significand; distance is a bit count.
 * Returns: Shifted value with its lowest bit set if discarded bits were nonzero.
 */
static uint64_t script_decimal_shift_sticky(uint64_t value, unsigned distance)
{
    /* Avoid undefined full-word shifts, including extreme exponent gaps. */
    if(distance == 0)
    {
        return value;
    }
    if(distance >= SCRIPT_DECIMAL_WORD_BITS)
    {
        return value != 0;
    }
    return (value >> distance) |
        ((value << (SCRIPT_DECIMAL_WORD_BITS - distance)) != 0);
}

/*
 * Function: script_decimal_decode
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Give every nonzero finite operand a 53-bit normalized significand.
 * Parameters: bits must encode a finite, nonzero magnitude.
 * Returns: Parts representing significand * 2^(exponent - 52).
 */
static ScriptDecimalParts script_decimal_decode(uint64_t bits)
{
    ScriptDecimalParts parts;
    unsigned stored_exponent = (unsigned)((bits & SCRIPT_DECIMAL_EXPONENT_MASK) >>
        SCRIPT_DECIMAL_FRACTION_BITS);

    /* Normal values have an implicit leading one; subnormals do not. */
    parts.significand = bits & SCRIPT_DECIMAL_FRACTION_MASK;
    if(stored_exponent != 0)
    {
        parts.significand |= SCRIPT_DECIMAL_HIDDEN_BIT;
        parts.exponent = (int)stored_exponent - SCRIPT_DECIMAL_EXPONENT_BIAS;
    }
    else
    {
        parts.exponent = SCRIPT_DECIMAL_MIN_EXPONENT;
        while(parts.significand < SCRIPT_DECIMAL_HIDDEN_BIT)
        {
            parts.significand <<= 1;
            --parts.exponent;
        }
    }
    return parts;
}

/*
 * Function: script_decimal_round
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Apply the finite-range policy and round exactly once to binary64.
 * Parameters: sign is the sign mask; exponent and extended hold a normalized
 *             magnitude with three low rounding bits; result_bits receives it.
 * Returns: OK on publication, or OVERFLOW without changing the destination.
 */
static ScriptDecimalStatus script_decimal_round(uint64_t sign, int exponent,
    uint64_t extended, uint64_t *result_bits)
{
    uint64_t significand;
    uint64_t rounding;
    uint64_t encoded;

    /* Reject a mathematical value beyond the largest finite number, even if
     * ordinary hardware rounding would have brought it back down to DBL_MAX.
     * The sticky low bit also detects an excess too small to retain outright. */
    if(exponent > SCRIPT_DECIMAL_MAX_EXPONENT ||
       (exponent == SCRIPT_DECIMAL_MAX_EXPONENT &&
        extended > (SCRIPT_DECIMAL_MAX_SIGNIFICAND << SCRIPT_DECIMAL_ROUND_BITS)))
    {
        return SCRIPT_DECIMAL_OVERFLOW;
    }

    /* Move tiny results into the subnormal scale before rounding. Combining
     * discarded digits into the sticky bit avoids a second rounding step. */
    if(exponent < SCRIPT_DECIMAL_MIN_EXPONENT)
    {
        extended = script_decimal_shift_sticky(extended,
            (unsigned)(SCRIPT_DECIMAL_MIN_EXPONENT - exponent));
        exponent = SCRIPT_DECIMAL_MIN_EXPONENT;
    }
    significand = extended >> SCRIPT_DECIMAL_ROUND_BITS;
    rounding = extended & SCRIPT_DECIMAL_ROUND_MASK;
    if(rounding > SCRIPT_DECIMAL_ROUND_HALF ||
       (rounding == SCRIPT_DECIMAL_ROUND_HALF && (significand & 1)))
    {
        ++significand;
    }

    /* Rounding may carry into the next exponent, or promote a subnormal to
     * the smallest normal. A result rounded to zero keeps its computed sign. */
    if(significand >= (SCRIPT_DECIMAL_HIDDEN_BIT << 1))
    {
        significand >>= 1;
        ++exponent;
    }
    if(exponent > SCRIPT_DECIMAL_MAX_EXPONENT)
    {
        return SCRIPT_DECIMAL_OVERFLOW;
    }
    encoded = sign | (significand & SCRIPT_DECIMAL_FRACTION_MASK);
    if(significand >= SCRIPT_DECIMAL_HIDDEN_BIT)
    {
        encoded |= (uint64_t)(exponent + SCRIPT_DECIMAL_EXPONENT_BIAS) <<
            SCRIPT_DECIMAL_FRACTION_BITS;
    }
    *result_bits = encoded;
    return SCRIPT_DECIMAL_OK;
}

/*
 * Function: script_decimal_add
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Add signed magnitudes with enough retained digits for exact rounding.
 * Parameters: operands are finite encodings; result_bits receives the sum.
 * Returns: OK on publication, or OVERFLOW with the destination unchanged.
 */
static ScriptDecimalStatus script_decimal_add(uint64_t left_bits,
    uint64_t right_bits, uint64_t *result_bits)
{
    uint64_t left_magnitude = left_bits & ~SCRIPT_DECIMAL_SIGN_MASK;
    uint64_t right_magnitude = right_bits & ~SCRIPT_DECIMAL_SIGN_MASK;
    ScriptDecimalParts left;
    ScriptDecimalParts right;
    uint64_t extended;
    uint64_t aligned_right;

    /* Zero operands can be copied exactly. Opposite signed zeros and exact
     * cancellation use positive zero under round to nearest, ties to even. */
    if(left_magnitude == 0 && right_magnitude == 0)
    {
        *result_bits = left_bits & right_bits & SCRIPT_DECIMAL_SIGN_MASK;
        return SCRIPT_DECIMAL_OK;
    }
    if(left_magnitude == 0)
    {
        *result_bits = right_bits;
        return SCRIPT_DECIMAL_OK;
    }
    if(right_magnitude == 0)
    {
        *result_bits = left_bits;
        return SCRIPT_DECIMAL_OK;
    }

    /* Keep the larger magnitude on the left, so subtraction stays unsigned
     * and the result's sign always comes from this left operand. */
    if(left_magnitude < right_magnitude)
    {
        uint64_t exchanged = left_bits;
        left_bits = right_bits;
        right_bits = exchanged;
    }
    left = script_decimal_decode(left_bits);
    right = script_decimal_decode(right_bits);
    extended = left.significand << SCRIPT_DECIMAL_ROUND_BITS;
    aligned_right = script_decimal_shift_sticky(
        right.significand << SCRIPT_DECIMAL_ROUND_BITS,
        (unsigned)(left.exponent - right.exponent));
    if(((left_bits ^ right_bits) & SCRIPT_DECIMAL_SIGN_MASK) == 0)
    {
        extended += aligned_right;
        if(extended >= (SCRIPT_DECIMAL_EXTENDED_BIT << 1))
        {
            extended = script_decimal_shift_sticky(extended, 1);
            ++left.exponent;
        }
    }
    else
    {
        extended -= aligned_right;
        if(extended == 0)
        {
            *result_bits = 0;
            return SCRIPT_DECIMAL_OK;
        }
        /* Deep cancellation only occurs with nearby exponents, where the
         * alignment above discarded no digits. Larger gaps need at most one
         * normalization shift and retain sufficient rounding information. */
        while(extended < SCRIPT_DECIMAL_EXTENDED_BIT)
        {
            extended <<= 1;
            --left.exponent;
        }
    }
    return script_decimal_round(left_bits & SCRIPT_DECIMAL_SIGN_MASK,
        left.exponent, extended, result_bits);
}

/*
 * Function: script_decimal_product
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Keep all 106 product bits without compiler-specific 128-bit types.
 * Parameters: left and right are normalized 53-bit unsigned significands.
 * Returns: The exact product in two unsigned words.
 */
static ScriptDecimalProduct script_decimal_product(uint64_t left, uint64_t right)
{
    uint64_t left_low = left & SCRIPT_DECIMAL_HALF_MASK;
    uint64_t right_low = right & SCRIPT_DECIMAL_HALF_MASK;
    uint64_t left_high = left >> SCRIPT_DECIMAL_HALF_BITS;
    uint64_t right_high = right >> SCRIPT_DECIMAL_HALF_BITS;
    uint64_t low_product = left_low * right_low;
    uint64_t cross_left = left_high * right_low;
    uint64_t cross_right = left_low * right_high;
    uint64_t middle;
    ScriptDecimalProduct product;

    /* Each partial multiply fits one word. Collect carries from the middle
     * halves explicitly instead of relying on an unavailable wider integer. */
    middle = (low_product >> SCRIPT_DECIMAL_HALF_BITS) +
        (cross_left & SCRIPT_DECIMAL_HALF_MASK) +
        (cross_right & SCRIPT_DECIMAL_HALF_MASK);
    product.low = (middle << SCRIPT_DECIMAL_HALF_BITS) |
        (low_product & SCRIPT_DECIMAL_HALF_MASK);
    product.high = left_high * right_high +
        (cross_left >> SCRIPT_DECIMAL_HALF_BITS) +
        (cross_right >> SCRIPT_DECIMAL_HALF_BITS) +
        (middle >> SCRIPT_DECIMAL_HALF_BITS);
    return product;
}

/*
 * Function: script_decimal_multiply
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Multiply finite encodings and preserve the entire rounding decision.
 * Parameters: operands are finite encodings; result_bits receives the product.
 * Returns: OK on publication, or OVERFLOW with the destination unchanged.
 */
static ScriptDecimalStatus script_decimal_multiply(uint64_t left_bits,
    uint64_t right_bits, uint64_t *result_bits)
{
    uint64_t sign = (left_bits ^ right_bits) & SCRIPT_DECIMAL_SIGN_MASK;
    ScriptDecimalParts left;
    ScriptDecimalParts right;
    ScriptDecimalProduct product;
    uint64_t extended;
    unsigned shift;
    int exponent;
    const unsigned product_top = SCRIPT_DECIMAL_FRACTION_BITS * 2;

    /* Multiplication preserves the exclusive-or sign even for zero. */
    if((left_bits & ~SCRIPT_DECIMAL_SIGN_MASK) == 0 ||
       (right_bits & ~SCRIPT_DECIMAL_SIGN_MASK) == 0)
    {
        *result_bits = sign;
        return SCRIPT_DECIMAL_OK;
    }
    left = script_decimal_decode(left_bits);
    right = script_decimal_decode(right_bits);
    product = script_decimal_product(left.significand, right.significand);
    exponent = left.exponent + right.exponent;
    shift = product_top - SCRIPT_DECIMAL_EXTENDED_TOP;

    /* The exact product lies in [1, 4), so at most one normalization bit is
     * needed. Both possible shifts are strictly between zero and 64. */
    if(product.high & (UINT64_C(1) <<
        (product_top + 1 - SCRIPT_DECIMAL_WORD_BITS)))
    {
        ++shift;
        ++exponent;
    }
    extended = (product.high << (SCRIPT_DECIMAL_WORD_BITS - shift)) |
        (product.low >> shift) |
        ((product.low & ((UINT64_C(1) << shift) - 1)) != 0);
    return script_decimal_round(sign, exponent, extended, result_bits);
}

/*
 * Function: script_decimal_divide
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Generate a normalized quotient and its exact rounding remainder.
 * Parameters: operands are finite and the divisor is nonzero; output receives
 *             the quotient encoding.
 * Returns: OK on publication, or OVERFLOW with the destination unchanged.
 */
static ScriptDecimalStatus script_decimal_divide(uint64_t left_bits,
    uint64_t right_bits, uint64_t *result_bits)
{
    uint64_t sign = (left_bits ^ right_bits) & SCRIPT_DECIMAL_SIGN_MASK;
    ScriptDecimalParts left;
    ScriptDecimalParts right;
    uint64_t remainder;
    uint64_t quotient = 1;
    unsigned remaining_digits = SCRIPT_DECIMAL_EXTENDED_TOP;
    int exponent;

    /* Zero divided by a nonzero finite number keeps the computed sign. */
    if((left_bits & ~SCRIPT_DECIMAL_SIGN_MASK) == 0)
    {
        *result_bits = sign;
        return SCRIPT_DECIMAL_OK;
    }
    left = script_decimal_decode(left_bits);
    right = script_decimal_decode(right_bits);
    exponent = left.exponent - right.exponent;
    if(left.significand < right.significand)
    {
        left.significand <<= 1;
        --exponent;
    }
    remainder = left.significand - right.significand;

    /* The remainder stays below the 53-bit divisor. Shifting by at most
     * 11 bits therefore fits one uint64_t, allowing exact integer division
     * to supply several quotient digits at once. Five chunks produce the
     * same 55 remaining digits as bit-at-a-time long division. */
    while(remaining_digits != 0 && remainder != 0)
    {
        unsigned chunk = remaining_digits < SCRIPT_DECIMAL_DIVISION_CHUNK_BITS ?
            remaining_digits : SCRIPT_DECIMAL_DIVISION_CHUNK_BITS;
        uint64_t scaled_remainder = remainder << chunk;

        quotient = (quotient << chunk) | (scaled_remainder / right.significand);
        remainder = scaled_remainder % right.significand;
        remaining_digits -= chunk;
    }
    /* Exact quotients need no more divides; their remaining digits are zero. */
    quotient <<= remaining_digits;
    quotient |= remainder != 0;
    return script_decimal_round(sign, exponent, quotient, result_bits);
}

/*
 * Function: ScriptDecimal_Calculate
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Validate operands before publishing one deterministic decimal result.
 * Parameters: left_bits and right_bits encode operands; operation selects an
 *             operator; result_bits points to caller-owned output storage.
 * Returns: A named status; every rejection leaves the output unchanged.
 */
ScriptDecimalStatus ScriptDecimal_Calculate(uint64_t left_bits,
    uint64_t right_bits, char operation, uint64_t *result_bits)
{
    /* Argument errors take precedence; valid calls then retain the script
     * profile's nonfinite-before-zero-divisor diagnostic order. */
    if(result_bits == NULL ||
       (operation != '+' && operation != '-' && operation != '*' && operation != '/'))
    {
        return SCRIPT_DECIMAL_INVALID_ARGUMENT;
    }
    if(!ScriptDecimal_IsFinite(left_bits) || !ScriptDecimal_IsFinite(right_bits))
    {
        return SCRIPT_DECIMAL_NONFINITE;
    }
    if(operation == '/' && (right_bits & ~SCRIPT_DECIMAL_SIGN_MASK) == 0)
    {
        return SCRIPT_DECIMAL_DIVIDE_BY_ZERO;
    }

    /* Subtraction is signed addition after changing only the right sign bit. */
    switch(operation)
    {
    case '+':
    {
        return script_decimal_add(left_bits, right_bits, result_bits);
    }
    case '-':
    {
        return script_decimal_add(left_bits, right_bits ^ SCRIPT_DECIMAL_SIGN_MASK,
            result_bits);
    }
    case '*':
    {
        return script_decimal_multiply(left_bits, right_bits, result_bits);
    }
    case '/':
    {
        return script_decimal_divide(left_bits, right_bits, result_bits);
    }
    default:
    {
        return SCRIPT_DECIMAL_INVALID_ARGUMENT;
    }
    }
}

/*
 * Function: ScriptDecimal_Compare
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Compare stored values without host denormal flushing or NaN traps.
 * Parameters: left_bits and right_bits may be any binary64 encodings.
 * Returns: LESS, EQUAL, GREATER, or UNORDERED when either operand is NaN.
 */
ScriptDecimalOrder ScriptDecimal_Compare(uint64_t left_bits, uint64_t right_bits)
{
    uint64_t left_magnitude = left_bits & ~SCRIPT_DECIMAL_SIGN_MASK;
    uint64_t right_magnitude = right_bits & ~SCRIPT_DECIMAL_SIGN_MASK;

    /* Magnitudes above infinity encode NaNs, including signaling payloads. */
    if(left_magnitude > SCRIPT_DECIMAL_EXPONENT_MASK ||
       right_magnitude > SCRIPT_DECIMAL_EXPONENT_MASK)
    {
        return SCRIPT_DECIMAL_UNORDERED;
    }
    if(left_bits == right_bits || (left_magnitude == 0 && right_magnitude == 0))
    {
        return SCRIPT_DECIMAL_EQUAL;
    }

    /* Positive encodings increase with value; negative magnitudes run in the
     * opposite direction. Signed zero equality was handled above. */
    if((left_bits ^ right_bits) & SCRIPT_DECIMAL_SIGN_MASK)
    {
        return (left_bits & SCRIPT_DECIMAL_SIGN_MASK) ?
            SCRIPT_DECIMAL_LESS : SCRIPT_DECIMAL_GREATER;
    }
    if(left_bits & SCRIPT_DECIMAL_SIGN_MASK)
    {
        return left_magnitude > right_magnitude ?
            SCRIPT_DECIMAL_LESS : SCRIPT_DECIMAL_GREATER;
    }
    return left_magnitude < right_magnitude ?
        SCRIPT_DECIMAL_LESS : SCRIPT_DECIMAL_GREATER;
}
