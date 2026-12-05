/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for details.
 *
 * Damon V. Caskey
 * 2026-12-05
 * Round integer magnitudes directly to either IEEE real carrier. Both native
 * field conversion and VM operand promotion use this same integer-only core.
 */
#ifndef OPENBOR_REAL_INTEGER_H
#define OPENBOR_REAL_INTEGER_H

#include <stdint.h>

/* Only the two supported widths may call this internal helper. Every uint64_t
 * magnitude is within their finite exponent ranges. All shifts are bounded;
 * negative integer magnitudes are formed in unsigned arithmetic by callers.
 * Rounding happens once, from the original integer, with ties to even. */
static inline uint64_t ScriptReal_IntegerBits(uint64_t magnitude, int negative,
    int wide, int *exact)
{
    const unsigned fraction_bits = wide ? 52U : 23U;
    const unsigned bias = wide ? 1023U : 127U;
    const uint64_t sign_mask = wide ? UINT64_C(0x8000000000000000) : UINT64_C(0x80000000);
    uint64_t significand = magnitude;
    uint64_t discarded = 0;
    unsigned exponent = 0;

    if(exact)
    {
        *exact = 1;
    }
    if(!magnitude)
    {
        return 0;
    }

    if(significand >> 32) { significand >>= 32; exponent += 32; }
    if(significand >> 16) { significand >>= 16; exponent += 16; }
    if(significand >> 8)  { significand >>= 8;  exponent += 8; }
    if(significand >> 4)  { significand >>= 4;  exponent += 4; }
    if(significand >> 2)  { significand >>= 2;  exponent += 2; }
    if(significand >> 1)  { ++exponent; }

    if(exponent <= fraction_bits)
    {
        significand = magnitude << (fraction_bits - exponent);
    }
    else
    {
        unsigned shift = exponent - fraction_bits;
        uint64_t halfway = UINT64_C(1) << (shift - 1);
        discarded = magnitude & ((UINT64_C(1) << shift) - 1);
        significand = magnitude >> shift;
        if(discarded > halfway || (discarded == halfway && (significand & 1)))
        {
            ++significand;
            if(significand == (UINT64_C(1) << (fraction_bits + 1)))
            {
                significand >>= 1;
                ++exponent;
            }
        }
    }
    if(exact)
    {
        *exact = discarded == 0;
    }
    return (negative ? sign_mask : 0) |
        ((uint64_t)(exponent + bias) << fraction_bits) |
        (significand & ((UINT64_C(1) << fraction_bits) - 1));
}

static inline uint32_t ScriptReal_IntegerToFloatBits(uint64_t magnitude,
    int negative, int *exact)
{
    return (uint32_t)ScriptReal_IntegerBits(magnitude, negative, 0, exact);
}

static inline uint64_t ScriptReal_IntegerToDoubleBits(uint64_t magnitude,
    int negative, int *exact)
{
    return ScriptReal_IntegerBits(magnitude, negative, 1, exact);
}

#endif
