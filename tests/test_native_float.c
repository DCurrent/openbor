/*
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Test engine-owned binary32 narrowing and widening against exact rational
 * answers, independent of host casts, rounding modes, and subnormal controls.
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

#include "NativeFloat.h"

#define NATIVE_FLOAT_OUTPUT_SENTINEL UINT32_C(0x4a123456)
#define NATIVE_FLOAT_DIAGNOSTIC_LIMIT 20
#define NATIVE_FLOAT_TEST_INFINITY UINT32_C(0x7f800000)
#define NATIVE_FLOAT_TEST_SIGN UINT32_C(0x80000000)

static unsigned checks;
static unsigned failures;
static unsigned narrow_checks;
static unsigned wide_checks;
static size_t current_vector;
static const char *current_direction = "environment";

#define NATIVE_FLOAT_TEST_CHECK(condition, label) do { \
    ++checks; \
    if(!(condition)) \
    { \
        if(failures < NATIVE_FLOAT_DIAGNOSTIC_LIMIT) \
        { \
            fprintf(stderr, "%s:%d: %s vector=%zu: %s: %s\n", \
                __FILE__, __LINE__, current_direction, current_vector, label, #condition); \
        } \
        ++failures; \
    } \
} while(0)

#include "native_float_test_environment.h"
#include "native_float_test_vectors.h"

/*
 * Function: dc_native_float_vectors
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Check both conversion directions in the selected host environment.
 * Parameters: None.
 * Returns: Nothing; failures retain enough context to reproduce the vector.
 */
static void dc_native_float_vectors(void)
{
    s_native_float_test_environment environment = dc_native_float_test_environment();

    /* Narrow only after classifying and checking the exact finite range. */
    current_direction = "narrow";
    for(current_vector = 0; current_vector < sizeof(native_narrow_vectors) / sizeof(native_narrow_vectors[0]); ++current_vector)
    {
        const s_native_narrow_vector *vector = &native_narrow_vectors[current_vector];
        uint32_t output = NATIVE_FLOAT_OUTPUT_SENTINEL;
        NativeFloatStatus status = NativeFloat_Narrow(vector->source, &output);
        uint32_t expected = vector->status == NATIVE_FLOAT_OK ? vector->result : NATIVE_FLOAT_OUTPUT_SENTINEL;
        ++narrow_checks;
        if((status != vector->status || output != expected) && failures < NATIVE_FLOAT_DIAGNOSTIC_LIMIT)
        {
            fprintf(stderr, "  source=%016" PRIx64 " expected=(%d,%08" PRIx32 ") actual=(%d,%08" PRIx32 ")\n",
                vector->source, (int)vector->status, expected, (int)status, output);
        }
        NATIVE_FLOAT_TEST_CHECK(status == vector->status, "narrow category");
        NATIVE_FLOAT_TEST_CHECK(output == expected, "narrow bits or preserved failure output");
        NATIVE_FLOAT_TEST_CHECK(NativeFloat_Narrow(vector->source, NULL) == NATIVE_FLOAT_INVALID_ARGUMENT,
            "null output precedes source classification");
        dc_native_float_test_environment_unchanged(environment);
    }

    /* Widen every stored representation, including signaling NaN payloads,
     * then prove every finite representation narrows back without change. */
    current_direction = "widen";
    for(current_vector = 0; current_vector < sizeof(native_wide_vectors) / sizeof(native_wide_vectors[0]); ++current_vector)
    {
        const s_native_wide_vector *vector = &native_wide_vectors[current_vector];
        uint64_t output = NativeFloat_Widen(vector->source);
        uint32_t roundtrip = NATIVE_FLOAT_OUTPUT_SENTINEL;
        NativeFloatStatus status = NativeFloat_Narrow(output, &roundtrip);
        int finite = (vector->source & ~NATIVE_FLOAT_TEST_SIGN) < NATIVE_FLOAT_TEST_INFINITY;
        ++wide_checks;
        NATIVE_FLOAT_TEST_CHECK(output == vector->result, "widen exact value or payload");
        NATIVE_FLOAT_TEST_CHECK(status == (finite ? NATIVE_FLOAT_OK : NATIVE_FLOAT_NONFINITE), "roundtrip category");
        NATIVE_FLOAT_TEST_CHECK(roundtrip == (finite ? vector->source : NATIVE_FLOAT_OUTPUT_SENTINEL),
            "finite roundtrip or preserved rejection output");
        dc_native_float_test_environment_unchanged(environment);
    }
}

/*
 * Function: main
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Run portable native float conformance and report useful CI totals.
 * Parameters: None.
 * Returns: Zero for complete success; nonzero for any mismatched contract.
 */
int main(void)
{
    unsigned environments = dc_native_float_test_visit_environments(dc_native_float_vectors);
    if(failures)
    {
        fprintf(stderr, "Native float conformance FAILED: %u failures in %u checks.\n", failures, checks);
        return 1;
    }
    printf("Native float conformance passed: %u narrow, %u widen, %u checks, %u environments.\n",
        narrow_checks, wide_checks, checks, environments);
    return 0;
}
