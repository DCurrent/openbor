/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for details.
 *
 * Damon V. Caskey
 * 2026-12-05
 * Width-specific conversion and validation for script/native real carriers.
 * Every function operates on integer encodings. NULL output is a preflight;
 * a rejected source never changes caller-owned bytes.
 */
#ifndef OPENBOR_REAL_CONVERSION_H
#define OPENBOR_REAL_CONVERSION_H

#include "NativeFloat.h"
#include "NumericConversion.h"
#include "RealInteger.h"

/* Clamping is deliberately separate from the ordinary conversion contract.
 * Only finite magnitude overflow may clamp. Nonfinite values always reject. */
static inline ScriptConversionStatus ScriptReal_DoubleToFloatBits(uint64_t source,
    int clamp, uint32_t *output)
{
    uint32_t bits;
    NativeFloatStatus status = NativeFloat_Narrow(source, &bits);
    if(status == NATIVE_FLOAT_NONFINITE)
    {
        return CONVERSION_REJECTED_NONFINITE;
    }
    if(status == NATIVE_FLOAT_RANGE)
    {
        if(!clamp)
        {
            return CONVERSION_REJECTED_RANGE;
        }
        bits = UINT32_C(0x7f7fffff) |
            ((uint32_t)(source >> 32) & UINT32_C(0x80000000));
        if(output)
        {
            *output = bits;
        }
        return CONVERSION_CLAMPED;
    }
    if(status != NATIVE_FLOAT_OK)
    {
        return CONVERSION_REJECTED_TYPE;
    }
    if(output)
    {
        *output = bits;
    }
    return NativeFloat_Widen(bits) == source ? CONVERSION_EXACT : CONVERSION_ROUNDED;
}

static inline ScriptConversionStatus ScriptReal_FloatToDoubleBits(uint32_t source,
    uint64_t *output)
{
    if((source & UINT32_C(0x7f800000)) == UINT32_C(0x7f800000))
    {
        return CONVERSION_REJECTED_NONFINITE;
    }
    if(output)
    {
        *output = NativeFloat_Widen(source);
    }
    return CONVERSION_EXACT;
}

static inline ScriptConversionStatus ScriptReal_ValidateFloatBits(uint32_t source,
    uint32_t *output)
{
    if((source & UINT32_C(0x7f800000)) == UINT32_C(0x7f800000))
    {
        return CONVERSION_REJECTED_NONFINITE;
    }
    if(output)
    {
        *output = source;
    }
    return CONVERSION_EXACT;
}

static inline ScriptConversionStatus ScriptReal_ValidateDoubleBits(uint64_t source,
    uint64_t *output)
{
    if((source & UINT64_C(0x7ff0000000000000)) == UINT64_C(0x7ff0000000000000))
    {
        return CONVERSION_REJECTED_NONFINITE;
    }
    if(output)
    {
        *output = source;
    }
    return CONVERSION_EXACT;
}

static inline ScriptConversionStatus ScriptReal_IntegerToFloat(uint64_t magnitude,
    int negative, uint32_t *output)
{
    int exact;
    uint32_t bits = ScriptReal_IntegerToFloatBits(magnitude, negative, &exact);
    if(output)
    {
        *output = bits;
    }
    return exact ? CONVERSION_EXACT : CONVERSION_ROUNDED;
}

static inline ScriptConversionStatus ScriptReal_IntegerToDouble(uint64_t magnitude,
    int negative, uint64_t *output)
{
    int exact;
    uint64_t bits = ScriptReal_IntegerToDoubleBits(magnitude, negative, &exact);
    if(output)
    {
        *output = bits;
    }
    return exact ? CONVERSION_EXACT : CONVERSION_ROUNDED;
}

#endif
