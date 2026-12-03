/* Author: Damon V. Caskey. Date: 2026-12-03.
 * Shared independent answers for raw conversions and actual property calls. */
#ifndef OPENBOR_NATIVE_FLOAT_TEST_VECTORS_H
#define OPENBOR_NATIVE_FLOAT_TEST_VECTORS_H

#include "NativeFloat.h"

typedef struct s_native_narrow_vector
{
    uint64_t source;
    NativeFloatStatus status;
    uint32_t result;
    uint64_t widened_result;
} s_native_narrow_vector;

typedef struct s_native_wide_vector
{
    uint32_t source;
    uint64_t result;
} s_native_wide_vector;

#include "test_native_float_vectors.inc"

#endif
