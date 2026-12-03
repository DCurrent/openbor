/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-03
 * Deterministic conversion between script decimals and native float storage.
 */
#ifndef NATIVE_FLOAT_H
#define NATIVE_FLOAT_H

#include <stdint.h>

typedef enum NativeFloatStatus
{
    NATIVE_FLOAT_OK = 0,
    NATIVE_FLOAT_NONFINITE,
    NATIVE_FLOAT_RANGE,
    NATIVE_FLOAT_INVALID_ARGUMENT
} NativeFloatStatus;

/*
 * Convert an IEEE binary64 encoding to an IEEE binary32 encoding. Round to
 * nearest, ties to even, with gradual underflow and signed zero. The native
 * field contract rejects every exact magnitude greater than FLT_MAX before
 * rounding, even if that value would otherwise round back down to FLT_MAX.
 * NaN and infinity reject. A null destination is INVALID_ARGUMENT first.
 * Rejection leaves the caller's output untouched.
 *
 * Use memcpy at floating storage boundaries. No floating-point operation,
 * allocation, mutable global state or host rounding mode participates.
 */
NativeFloatStatus NativeFloat_Narrow(uint64_t source_bits, uint32_t *output_bits);

/*
 * Widen any IEEE binary32 encoding exactly into binary64. Signed zero and
 * infinity retain their signs. NaN sign and fraction/payload bits map directly
 * into the high binary64 fraction bits, preserving quiet/signaling status.
 * Widening does not evaluate a NaN or raise a hardware exception.
 */
uint64_t NativeFloat_Widen(uint32_t source_bits);

#endif
