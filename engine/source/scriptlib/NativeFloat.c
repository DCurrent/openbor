/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-03
 * Native float storage conversions implemented with fixed-width integers.
 */
#include "NativeFloat.h"

#include <limits.h>
#include <stddef.h>

#if CHAR_BIT != 8 || UINT32_MAX != UINT32_C(0xffffffff) || UINT64_MAX != UINT64_C(0xffffffffffffffff)
#error "Native float conversion requires eight-bit bytes and exact-width integers"
#endif

enum
{
    NATIVE_FLOAT_FRACTION_BITS = 23,
    NATIVE_FLOAT_PRECISION_BITS = 24,
    NATIVE_FLOAT_EXPONENT_BIAS = 127,
    NATIVE_FLOAT_MIN_EXPONENT = -126,
    NATIVE_FLOAT_MIN_SUBNORMAL_EXPONENT = -149,
    NATIVE_FLOAT_ZERO_ROUNDING_EXPONENT = -150,
    NATIVE_FLOAT_DECIMAL_FRACTION_BITS = 52,
    NATIVE_FLOAT_DECIMAL_EXPONENT_BIAS = 1023,
    NATIVE_FLOAT_FRACTION_SHIFT = NATIVE_FLOAT_DECIMAL_FRACTION_BITS -
        NATIVE_FLOAT_FRACTION_BITS,
    NATIVE_FLOAT_SIGN_SHIFT = 32
};

#define NATIVE_FLOAT_SIGN_MASK UINT32_C(0x80000000)
#define NATIVE_FLOAT_EXPONENT_MASK UINT32_C(0x7f800000)
#define NATIVE_FLOAT_FRACTION_MASK UINT32_C(0x007fffff)
#define NATIVE_FLOAT_HIDDEN_BIT (UINT32_C(1) << NATIVE_FLOAT_FRACTION_BITS)
#define NATIVE_FLOAT_DECIMAL_SIGN_MASK UINT64_C(0x8000000000000000)
#define NATIVE_FLOAT_DECIMAL_EXPONENT_MASK UINT64_C(0x7ff0000000000000)
#define NATIVE_FLOAT_DECIMAL_FRACTION_MASK UINT64_C(0x000fffffffffffff)
#define NATIVE_FLOAT_DECIMAL_HIDDEN_BIT (UINT64_C(1) << NATIVE_FLOAT_DECIMAL_FRACTION_BITS)
#define NATIVE_FLOAT_MAX_DECIMAL_BITS UINT64_C(0x47efffffe0000000)

/*
 * Function: native_float_round_significand
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Make one nearest/even rounding decision from the exact source bits.
 * Parameters: significand holds at most 53 bits; shift is between 29 and 53.
 * Returns: The retained significand after rounding, including a possible carry.
 */
static uint32_t native_float_round_significand(uint64_t significand,
    unsigned shift)
{
    uint64_t retained = significand >> shift;
    uint64_t discarded = significand & ((UINT64_C(1) << shift) - 1);
    uint64_t halfway = UINT64_C(1) << (shift - 1);

    /* Values above halfway round upward. At halfway, keep an even low bit. */
    if(discarded > halfway || (discarded == halfway && (retained & 1)))
    {
        ++retained;
    }
    return (uint32_t)retained;
}

/*
 * Function: NativeFloat_Narrow
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Convert a finite script decimal to native float storage predictably.
 * Parameters: source_bits is a binary64 encoding; output_bits receives binary32.
 * Returns: OK on publication, otherwise a named rejection without an output write.
 */
NativeFloatStatus NativeFloat_Narrow(uint64_t source_bits, uint32_t *output_bits)
{
    uint64_t magnitude = source_bits & ~NATIVE_FLOAT_DECIMAL_SIGN_MASK;
    uint64_t significand;
    uint32_t sign;
    uint32_t rounded;
    uint32_t result;
    unsigned stored_exponent;
    int exponent;

    /* Check arguments and the exact finite range before preparing any result. */
    if(output_bits == NULL)
    {
        return NATIVE_FLOAT_INVALID_ARGUMENT;
    }
    if((magnitude & NATIVE_FLOAT_DECIMAL_EXPONENT_MASK) ==
        NATIVE_FLOAT_DECIMAL_EXPONENT_MASK)
    {
        return NATIVE_FLOAT_NONFINITE;
    }
    if(magnitude > NATIVE_FLOAT_MAX_DECIMAL_BITS)
    {
        return NATIVE_FLOAT_RANGE;
    }

    sign = (uint32_t)(source_bits >> NATIVE_FLOAT_SIGN_SHIFT) & NATIVE_FLOAT_SIGN_MASK;
    stored_exponent = (unsigned)(magnitude >> NATIVE_FLOAT_DECIMAL_FRACTION_BITS);
    exponent = (int)stored_exponent - NATIVE_FLOAT_DECIMAL_EXPONENT_BIAS;

    /* Binary64 subnormals and every value below half a binary32 subnormal
     * round to signed zero. No normalization of these tiny inputs is needed. */
    if(exponent < NATIVE_FLOAT_ZERO_ROUNDING_EXPONENT)
    {
        *output_bits = sign;
        return NATIVE_FLOAT_OK;
    }
    significand = (magnitude & NATIVE_FLOAT_DECIMAL_FRACTION_MASK) |
        NATIVE_FLOAT_DECIMAL_HIDDEN_BIT;

    if(exponent < NATIVE_FLOAT_MIN_EXPONENT)
    {
        /* Round directly at the subnormal scale, avoiding double rounding.
         * A carry may naturally produce the smallest normal float encoding. */
        unsigned shift = (unsigned)(NATIVE_FLOAT_DECIMAL_FRACTION_BITS +
            NATIVE_FLOAT_MIN_SUBNORMAL_EXPONENT - exponent);
        rounded = native_float_round_significand(significand, shift);
        result = sign | rounded;
    }
    else
    {
        /* Normal floats keep 24 significant bits. Normalize a rounding carry
         * before encoding the exponent; range validation excludes infinity. */
        rounded = native_float_round_significand(significand,
            NATIVE_FLOAT_FRACTION_SHIFT);
        if(rounded == (UINT32_C(1) << NATIVE_FLOAT_PRECISION_BITS))
        {
            rounded >>= 1;
            ++exponent;
        }
        result = sign | ((uint32_t)(exponent + NATIVE_FLOAT_EXPONENT_BIAS) <<
            NATIVE_FLOAT_FRACTION_BITS) | (rounded & NATIVE_FLOAT_FRACTION_MASK);
    }
    *output_bits = result;
    return NATIVE_FLOAT_OK;
}

/*
 * Function: NativeFloat_Widen
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Read native float storage into script decimal storage without loss.
 * Parameters: source_bits may be any binary32 encoding.
 * Returns: The corresponding binary64 encoding, retaining sign and NaN payload.
 */
uint64_t NativeFloat_Widen(uint32_t source_bits)
{
    uint64_t sign = (uint64_t)(source_bits & NATIVE_FLOAT_SIGN_MASK) <<
        NATIVE_FLOAT_SIGN_SHIFT;
    uint32_t fraction = source_bits & NATIVE_FLOAT_FRACTION_MASK;
    unsigned stored_exponent = (source_bits & NATIVE_FLOAT_EXPONENT_MASK) >>
        NATIVE_FLOAT_FRACTION_BITS;
    int exponent;

    /* Preserve infinities and both NaN kinds without loading floating values. */
    if((source_bits & NATIVE_FLOAT_EXPONENT_MASK) == NATIVE_FLOAT_EXPONENT_MASK)
    {
        return sign | NATIVE_FLOAT_DECIMAL_EXPONENT_MASK |
            ((uint64_t)fraction << NATIVE_FLOAT_FRACTION_SHIFT);
    }

    if(stored_exponent == 0)
    {
        if(fraction == 0)
        {
            return sign;
        }

        /* Every float subnormal is a normal decimal. Recover its leading bit
         * and exponent before widening its exact remaining fraction. */
        exponent = NATIVE_FLOAT_MIN_EXPONENT;
        while(fraction < NATIVE_FLOAT_HIDDEN_BIT)
        {
            fraction <<= 1;
            --exponent;
        }
        fraction &= NATIVE_FLOAT_FRACTION_MASK;
    }
    else
    {
        exponent = (int)stored_exponent - NATIVE_FLOAT_EXPONENT_BIAS;
    }
    return sign | ((uint64_t)(exponent + NATIVE_FLOAT_DECIMAL_EXPONENT_BIAS) <<
        NATIVE_FLOAT_DECIMAL_FRACTION_BITS) |
        ((uint64_t)fraction << NATIVE_FLOAT_FRACTION_SHIFT);
}
