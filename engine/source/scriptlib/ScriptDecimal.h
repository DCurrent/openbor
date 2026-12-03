/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-03
 * Binary64 script operators with an engine-owned rounding contract.
 */
#ifndef SCRIPT_DECIMAL_H
#define SCRIPT_DECIMAL_H

#include <stdint.h>

#define SCRIPT_DECIMAL_SIGN_MASK     UINT64_C(0x8000000000000000)
#define SCRIPT_DECIMAL_EXPONENT_MASK UINT64_C(0x7ff0000000000000)
#define SCRIPT_DECIMAL_FRACTION_MASK UINT64_C(0x000fffffffffffff)

typedef enum ScriptDecimalStatus
{
    SCRIPT_DECIMAL_OK = 0,
    SCRIPT_DECIMAL_NONFINITE,
    SCRIPT_DECIMAL_DIVIDE_BY_ZERO,
    SCRIPT_DECIMAL_OVERFLOW,
    SCRIPT_DECIMAL_INVALID_ARGUMENT
} ScriptDecimalStatus;

typedef enum ScriptDecimalOrder
{
    SCRIPT_DECIMAL_LESS = -1,
    SCRIPT_DECIMAL_EQUAL = 0,
    SCRIPT_DECIMAL_GREATER = 1,
    SCRIPT_DECIMAL_UNORDERED = 2
} ScriptDecimalOrder;

/*
 * Operands and results are IEEE binary64 encodings, copied with memcpy at
 * double storage boundaries. No floating-point operation, host library call,
 * allocation or mutable global state participates in this implementation.
 *
 * Accepted operations are '+', '-', '*' and '/'. Each uses round to nearest,
 * ties to even, with gradual underflow and signed zero. As in the existing
 * script finite profile, an exact magnitude greater than DBL_MAX is rejected
 * before rounding. Nonfinite operands and either signed zero divisor reject.
 * Failure leaves result_bits untouched. A null output or unknown operation
 * returns INVALID_ARGUMENT before inspecting the operands.
 */
ScriptDecimalStatus ScriptDecimal_Calculate(uint64_t left_bits,
    uint64_t right_bits, char operation, uint64_t *result_bits);

/* Signed zeros compare equal; infinities retain their usual ordering. Either
 * NaN operand returns UNORDERED, without raising a hardware exception. */
ScriptDecimalOrder ScriptDecimal_Compare(uint64_t left_bits, uint64_t right_bits);
int ScriptDecimal_IsFinite(uint64_t bits);

#endif
