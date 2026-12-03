/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Check production binary64 operators against independent rational
 * answers under different host rounding, exception, and subnormal controls.
 */
#include <fenv.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ScriptDecimal.h"

#if (defined(__i386__) || defined(__x86_64__)) && defined(__SSE__)
#include <xmmintrin.h>
#define DECIMAL_TEST_X86_CONTROLS 1
#else
#define DECIMAL_TEST_X86_CONTROLS 0
#endif

#define DECIMAL_OUTPUT_SENTINEL UINT64_C(0x405edd2f1a9fbe77)
#define DECIMAL_NEGATIVE_ZERO UINT64_C(0x8000000000000000)
#define DECIMAL_ONE UINT64_C(0x3ff0000000000000)
#define DECIMAL_TWO UINT64_C(0x4000000000000000)
#define DECIMAL_SIGNALING_NAN UINT64_C(0x7ff0000000000001)
#define DECIMAL_MXCSR_FLUSH_TO_ZERO 0x8000u
#define DECIMAL_MXCSR_DENORMALS_ARE_ZERO 0x0040u
#define DECIMAL_MXCSR_SUBNORMAL_CONTROLS \
    (DECIMAL_MXCSR_FLUSH_TO_ZERO | DECIMAL_MXCSR_DENORMALS_ARE_ZERO)
#define DECIMAL_FXSAVE_BYTES 512
#define DECIMAL_FXSAVE_MASK_OFFSET 28
#define DECIMAL_MXCSR_DEFAULT_MASK 0x0000ffbfu
#define DECIMAL_DIAGNOSTIC_LIMIT 20

typedef struct s_decimal_vector
{
    uint64_t left_bits;
    uint64_t right_bits;
    ScriptDecimalStatus status[4];
    uint64_t result_bits[4];
    ScriptDecimalOrder order;
    int left_finite;
    int right_finite;
} s_decimal_vector;

typedef struct s_decimal_environment
{
    int rounding;
    int exceptions;
#if DECIMAL_TEST_X86_CONTROLS
    unsigned mxcsr;
#endif
} s_decimal_environment;

#include "test_script_decimal_vectors.inc"

static const char decimal_operations[] = "+-*/";
static unsigned failures;
static unsigned checks;
static unsigned operations_checked;
static unsigned environments_checked;
static size_t current_vector;
static char current_operation;
static const char *current_rounding = "initial";
static unsigned current_subnormal_controls;
static int current_seeded_flags;

#define CHECK(condition, label) do { \
    ++checks; \
    if(!(condition)) \
    { \
        if(failures < DECIMAL_DIAGNOSTIC_LIMIT) \
        { \
            fprintf(stderr, "%s:%d: vector=%zu operation=%c rounding=%s subnormals=0x%x seeded=%d: %s: %s\n", \
                __FILE__, __LINE__, current_vector, current_operation, \
                current_rounding, current_subnormal_controls, current_seeded_flags, label, #condition); \
        } \
        ++failures; \
    } \
} while(0)

/*
 * Function: dc_decimal_environment
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Observe the caller's floating-point controls without changing them.
 * Parameters: None.
 * Returns: Rounding mode, exception flags, and available x86 control bits.
 */
static s_decimal_environment dc_decimal_environment(void)
{
    s_decimal_environment environment;

    /* Save the ordinary C view and the complete hardware register where
     * available, so hidden control changes cannot escape the comparison. */
    environment.rounding = fegetround();
    environment.exceptions = fetestexcept(FE_ALL_EXCEPT);
#if DECIMAL_TEST_X86_CONTROLS
    environment.mxcsr = _mm_getcsr();
#endif
    return environment;
}

/*
 * Function: dc_decimal_environment_unchanged
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Prove an arithmetic or comparison call leaves host controls intact.
 * Parameters: expected is the environment saved immediately before the call.
 * Returns: Nothing; failed checks contribute to the executable's exit status.
 */
static void dc_decimal_environment_unchanged(s_decimal_environment expected)
{
    s_decimal_environment actual = dc_decimal_environment();

    /* Check meaningful fields separately rather than comparing padding or
     * relying on one platform's private representation of fenv_t. */
    CHECK(actual.rounding == expected.rounding, "preserve caller rounding");
    CHECK(actual.exceptions == expected.exceptions, "preserve caller exceptions");
#if DECIMAL_TEST_X86_CONTROLS
    CHECK(actual.mxcsr == expected.mxcsr, "preserve complete MXCSR");
#endif
}

/*
 * Function: dc_decimal_reverse_order
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Determine the expected ordering when the operands are exchanged.
 * Parameters: order is the independently generated original comparison.
 * Returns: The reverse order, preserving equality and unordered results.
 */
static ScriptDecimalOrder dc_decimal_reverse_order(ScriptDecimalOrder order)
{
    /* Exchanging operands only exchanges the two strict ordering results. */
    if(order == SCRIPT_DECIMAL_LESS)
    {
        return SCRIPT_DECIMAL_GREATER;
    }
    if(order == SCRIPT_DECIMAL_GREATER)
    {
        return SCRIPT_DECIMAL_LESS;
    }
    return order;
}

/*
 * Function: dc_decimal_argument_contract
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Verify argument precedence and failure without output publication.
 * Parameters: None.
 * Returns: Nothing; every rejected operation must retain its sentinel.
 */
static void dc_decimal_argument_contract(void)
{
    static const char invalid_operations[] = {'\0', '%', '^', '=', '?'};
    s_decimal_environment environment = dc_decimal_environment();
    uint64_t result_bits = DECIMAL_OUTPUT_SENTINEL;
    size_t operation_index;

    /* Invalid API arguments win even when the encoded values are nonfinite
     * or the divisor is zero. No error is allowed to publish a result. */
    for(operation_index = 0; operation_index < sizeof(invalid_operations); ++operation_index)
    {
        current_operation = '?';
        CHECK(ScriptDecimal_Calculate(DECIMAL_ONE, DECIMAL_TWO,
            invalid_operations[operation_index], &result_bits) == SCRIPT_DECIMAL_INVALID_ARGUMENT,
            "reject unsupported operation");
        CHECK(result_bits == DECIMAL_OUTPUT_SENTINEL, "preserve output after invalid operation");
        CHECK(ScriptDecimal_Calculate(DECIMAL_SIGNALING_NAN, 0,
            invalid_operations[operation_index], &result_bits) == SCRIPT_DECIMAL_INVALID_ARGUMENT,
            "invalid operation precedes classification");
        CHECK(result_bits == DECIMAL_OUTPUT_SENTINEL, "preserve nonfinite invalid output");
        dc_decimal_environment_unchanged(environment);
    }
    for(operation_index = 0; operation_index < sizeof(decimal_operations) - 1; ++operation_index)
    {
        current_operation = decimal_operations[operation_index];
        CHECK(ScriptDecimal_Calculate(DECIMAL_ONE, DECIMAL_TWO,
            current_operation, NULL) == SCRIPT_DECIMAL_INVALID_ARGUMENT, "reject null output");
        CHECK(ScriptDecimal_Calculate(DECIMAL_SIGNALING_NAN, 0,
            current_operation, NULL) == SCRIPT_DECIMAL_INVALID_ARGUMENT,
            "null output precedes classification");
        dc_decimal_environment_unchanged(environment);
    }
}

/*
 * Function: dc_decimal_run_vectors
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Evaluate all fixed answers in the currently selected environment.
 * Parameters: None.
 * Returns: Nothing; exact bits, categories, ordering, and controls are checked.
 */
static void dc_decimal_run_vectors(void)
{
    s_decimal_environment environment = dc_decimal_environment();

    /* The vector file contains only integer encodings and independent
     * answers. Even signaling NaNs never become host floating operands. */
    for(current_vector = 0; current_vector < sizeof(decimal_vectors) / sizeof(decimal_vectors[0]); ++current_vector)
    {
        const s_decimal_vector *vector = &decimal_vectors[current_vector];
        size_t operation_index;
        current_operation = 'c';
        CHECK(ScriptDecimal_IsFinite(vector->left_bits) == vector->left_finite, "classify left operand");
        CHECK(ScriptDecimal_IsFinite(vector->right_bits) == vector->right_finite, "classify right operand");
        CHECK(ScriptDecimal_Compare(vector->left_bits, vector->right_bits) == vector->order,
            "exact value ordering");
        CHECK(ScriptDecimal_Compare(vector->right_bits, vector->left_bits) == dc_decimal_reverse_order(vector->order),
            "reverse value ordering");
        dc_decimal_environment_unchanged(environment);

        for(operation_index = 0; operation_index < sizeof(decimal_operations) - 1; ++operation_index)
        {
            uint64_t result_bits = DECIMAL_OUTPUT_SENTINEL;
            ScriptDecimalStatus status;
            uint64_t expected_bits = vector->status[operation_index] == SCRIPT_DECIMAL_OK
                ? vector->result_bits[operation_index] : DECIMAL_OUTPUT_SENTINEL;
            current_operation = decimal_operations[operation_index];
            status = ScriptDecimal_Calculate(vector->left_bits, vector->right_bits,
                current_operation, &result_bits);
            ++operations_checked;
            if((status != vector->status[operation_index] || result_bits != expected_bits)
                && failures < DECIMAL_DIAGNOSTIC_LIMIT)
            {
                fprintf(stderr, "  operands=%016" PRIx64 ",%016" PRIx64
                    " expected=(%d,%016" PRIx64 ") actual=(%d,%016" PRIx64 ")\n",
                    vector->left_bits, vector->right_bits, (int)vector->status[operation_index],
                    expected_bits, (int)status, result_bits);
            }
            CHECK(status == vector->status[operation_index], "arithmetic result category");
            CHECK(result_bits == expected_bits, "exact answer or unchanged failure output");
            dc_decimal_environment_unchanged(environment);
        }
    }
    dc_decimal_argument_contract();
}

#if DECIMAL_TEST_X86_CONTROLS
/*
 * Function: dc_decimal_supported_subnormal_controls
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Find writable x86 subnormal controls without setting reserved bits.
 * Parameters: None.
 * Returns: Supported FTZ and DAZ bits from the architectural MXCSR mask.
 */
static unsigned dc_decimal_supported_subnormal_controls(void)
{
    unsigned char saved_registers[DECIMAL_FXSAVE_BYTES] __attribute__((aligned(16)));
    unsigned supported_mask;

    /* FXSAVE reports which control bits this CPU accepts. Older processors
     * can omit DAZ; the architectural fallback mask also excludes that bit. */
    memset(saved_registers, 0, sizeof(saved_registers));
    __asm__ volatile("fxsave %0" : "=m"(saved_registers));
    memcpy(&supported_mask, saved_registers + DECIMAL_FXSAVE_MASK_OFFSET, sizeof(supported_mask));
    if(supported_mask == 0)
    {
        supported_mask = DECIMAL_MXCSR_DEFAULT_MASK;
    }
    return supported_mask & DECIMAL_MXCSR_SUBNORMAL_CONTROLS;
}
#endif

/*
 * Function: dc_decimal_run_environments
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Repeat the same answers with changed host floating-point settings.
 * Parameters: None.
 * Returns: Nothing; the original environment is restored before returning.
 */
static void dc_decimal_run_environments(void)
{
    static const struct { int value; const char *name; } rounding_modes[] = {
#ifdef FE_TONEAREST
        {FE_TONEAREST, "nearest"},
#endif
#ifdef FE_UPWARD
        {FE_UPWARD, "upward"},
#endif
#ifdef FE_DOWNWARD
        {FE_DOWNWARD, "downward"},
#endif
#ifdef FE_TOWARDZERO
        {FE_TOWARDZERO, "toward-zero"},
#endif
    };
    static const unsigned subnormal_settings[] = {
        0, DECIMAL_MXCSR_FLUSH_TO_ZERO, DECIMAL_MXCSR_DENORMALS_ARE_ZERO,
        DECIMAL_MXCSR_SUBNORMAL_CONTROLS
    };
    unsigned supported_subnormal_controls = 0;
    size_t rounding_index;
    fenv_t saved_environment;
    s_decimal_environment original = dc_decimal_environment();

    /* Hold exceptions while creating hostile test settings. The production
     * functions must preserve those settings, not silently repair the host. */
    if(feholdexcept(&saved_environment) != 0)
    {
        CHECK(0, "save caller floating environment");
        return;
    }
#if DECIMAL_TEST_X86_CONTROLS
    supported_subnormal_controls = dc_decimal_supported_subnormal_controls();
#else
    puts("SKIP: x86 FTZ/DAZ controls are unavailable on this architecture.");
#endif

    for(rounding_index = 0; rounding_index < sizeof(rounding_modes) / sizeof(rounding_modes[0]); ++rounding_index)
    {
        size_t subnormal_index;
        current_rounding = rounding_modes[rounding_index].name;
        if(fesetround(rounding_modes[rounding_index].value) != 0)
        {
            printf("SKIP: host rounding mode %s is unavailable.\n", current_rounding);
            continue;
        }
        for(subnormal_index = 0; subnormal_index < sizeof(subnormal_settings) / sizeof(subnormal_settings[0]); ++subnormal_index)
        {
            int seed_flags;
            unsigned controls = subnormal_settings[subnormal_index];
            if(controls & ~supported_subnormal_controls)
            {
                continue;
            }
            current_subnormal_controls = controls;
#if DECIMAL_TEST_X86_CONTROLS
            _mm_setcsr((_mm_getcsr() & ~supported_subnormal_controls) | controls);
#endif
            for(seed_flags = 0; seed_flags <= 1; ++seed_flags)
            {
                current_seeded_flags = seed_flags;
                CHECK(feclearexcept(FE_ALL_EXCEPT) == 0, "clear old exception flags");
                if(seed_flags)
                {
                    CHECK(feraiseexcept(FE_ALL_EXCEPT) == 0, "seed existing exception flags");
                }
                dc_decimal_run_vectors();
                ++environments_checked;
            }
        }
    }

    /* Restore exactly what the executable inherited, including exception
     * flags. Returning successfully may not leave the test harness altered. */
    CHECK(fesetenv(&saved_environment) == 0, "restore original floating environment");
    dc_decimal_environment_unchanged(original);
}

/*
 * Function: main
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Run portable binary64 conformance and report a useful CI summary.
 * Parameters: None.
 * Returns: Zero on success; nonzero for any category, value, or environment mismatch.
 */
int main(void)
{
    dc_decimal_run_environments();
    CHECK(environments_checked != 0, "execute at least one supported environment");
    if(failures)
    {
        fprintf(stderr, "Script decimal conformance FAILED: %u failures in %u checks.\n", failures, checks);
        return 1;
    }
    printf("Script decimal conformance passed: %zu pairs, %u arithmetic operations, %u checks, %u environments.\n",
        sizeof(decimal_vectors) / sizeof(decimal_vectors[0]), operations_checked, checks, environments_checked);
    return 0;
}
