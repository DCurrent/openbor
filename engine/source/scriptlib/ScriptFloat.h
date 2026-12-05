/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-05
 * Binary32 numeric primitives for the separate script float carrier.
 */
#ifndef SCRIPT_FLOAT_H
#define SCRIPT_FLOAT_H

#include "ScriptDecimal.h"

#define SCRIPT_FLOAT_SIGN_MASK     UINT32_C(0x80000000)
#define SCRIPT_FLOAT_EXPONENT_MASK UINT32_C(0x7f800000)
#define SCRIPT_FLOAT_FRACTION_MASK UINT32_C(0x007fffff)

/*
 * Operands and results are IEEE binary32 encodings. Apply the same finite
 * arithmetic contract as ScriptDecimal_Calculate, but round directly to
 * binary32. Reject exact magnitudes above FLT_MAX, nonfinite operands and
 * either signed zero divisor. Every failure preserves the output. No host
 * floating arithmetic, rounding controls, or allocation participates.
 */
ScriptDecimalStatus ScriptFloat_Calculate(uint32_t left_bits,
    uint32_t right_bits, char operation, uint32_t *result_bits);

/* Signed zeros compare equal; infinities order normally; NaNs are unordered. */
ScriptDecimalOrder ScriptFloat_Compare(uint32_t left_bits, uint32_t right_bits);
int ScriptFloat_IsFinite(uint32_t bits);

/*
 * All signed/unsigned 64-bit integer magnitudes fit the float exponent range.
 * Round once from the original magnitude, never through a double carrier.
 * If exact is supplied, report whether any value bits were discarded.
 * Integer zero has no negative representation, regardless of negative.
 */
uint32_t ScriptFloat_FromInteger(uint64_t magnitude, int negative, int *exact);

#endif
