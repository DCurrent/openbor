/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-03
 * Verify native arithmetic scopes with hostile incoming hardware controls.
 */
#include "native_numeric.h"

#include <fenv.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__x86_64__)
#include <xmmintrin.h>
#define NATIVE_TEST_X86_64 1
#elif defined(__aarch64__)
#define NATIVE_TEST_AARCH64 1
#else
#error "Native numeric tests require x86-64 or AArch64"
#endif

static unsigned native_test_checks;
#define NATIVE_CHECK(condition) do \
{ \
    ++native_test_checks; \
    if(!(condition)) \
    { \
        fprintf(stderr, "Native numeric check failed at line %d: %s\n", __LINE__, #condition); \
        abort(); \
    } \
} while(0)

typedef struct native_test_environment
{
    uint64_t control;
    uint64_t status;
    uint16_t x87_control;
    int rounding;
    int flags;
} native_test_environment;

/*
 * Function: native_test_control
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Independently inspect the architecture's raw execution controls.
 * Parameters: None.
 * Returns: The current MXCSR or FPCR value.
 */
static uint64_t native_test_control(void)
{
#if defined(NATIVE_TEST_X86_64)
    return _mm_getcsr();
#else
    uint64_t control;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(control) : : "memory");
    return control;
#endif
}

/*
 * Function: native_test_set_control
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Install a test control pattern without performing arithmetic.
 * Parameters: control is a valid register value for the active architecture.
 * Returns: Nothing.
 */
static void native_test_set_control(uint64_t control)
{
#if defined(NATIVE_TEST_X86_64)
    _mm_setcsr((uint32_t)control);
#else
    __asm__ __volatile__("msr fpcr, %0" : : "r"(control) : "memory");
#endif
}

/*
 * Function: native_test_status
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Include status bits that portable FE_ALL_EXCEPT may not describe.
 * Parameters: None.
 * Returns: The x87 status word or complete Arm FPSR register.
 */
static uint64_t native_test_status(void)
{
#if defined(NATIVE_TEST_X86_64)
    uint16_t status;
    __asm__ __volatile__("fnstsw %0" : "=am"(status) : : "memory");
    return status;
#else
    uint64_t status;
    __asm__ __volatile__("mrs %0, fpsr" : "=r"(status) : : "memory");
    return status;
#endif
}

/*
 * Function: native_test_x87_control
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Check x87 independently from the SSE rounding control.
 * Parameters: None.
 * Returns: The x87 control word on x86-64, or zero on Arm64.
 */
static uint16_t native_test_x87_control(void)
{
#if defined(NATIVE_TEST_X86_64)
    uint16_t control;
    __asm__ __volatile__("fnstcw %0" : "=m"(control) : : "memory");
    return control;
#else
    return 0;
#endif
}

/*
 * Function: native_test_capture
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Record caller-visible flags and every relevant raw control bit.
 * Parameters: None.
 * Returns: An environment image obtained without modifying the hardware.
 */
static native_test_environment native_test_capture(void)
{
    native_test_environment result;

    result.control = native_test_control();
    result.status = native_test_status();
    result.x87_control = native_test_x87_control();
    result.rounding = fegetround();
    result.flags = fetestexcept(FE_ALL_EXCEPT);
    return result;
}

/*
 * Function: native_test_expect_environment
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Detect lost caller flags or altered controls after scope exit.
 * Parameters: expected is the image taken before scope entry.
 * Returns: Nothing; a mismatch terminates this regression test.
 */
static void native_test_expect_environment(native_test_environment expected)
{
    native_test_environment current = native_test_capture();

    NATIVE_CHECK(current.control == expected.control);
    NATIVE_CHECK(current.status == expected.status);
    NATIVE_CHECK(current.x87_control == expected.x87_control);
    NATIVE_CHECK(current.rounding == expected.rounding);
    NATIVE_CHECK(current.flags == expected.flags);
}

/*
 * Function: native_test_raise_extra_flags
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Exercise hardware flags that C's FE_ALL_EXCEPT may omit.
 * Parameters: None; the caller must already have exception traps masked.
 * Returns: Nothing; denormal input and Arm saturation flags are left raised.
 */
static void native_test_raise_extra_flags(void)
{
#if defined(NATIVE_TEST_X86_64)
    const float subnormal = 0x1p-149f;

    /* Loading a subnormal into x87 raises its denormal flag without SSE/DAZ. */
    __asm__ __volatile__("flds %0\n\tfstp %%st(0)" : : "m"(subnormal) : "st", "memory");
    native_test_set_control(native_test_control() | UINT64_C(0x0002));
    NATIVE_CHECK((native_test_status() & UINT64_C(0x0002)) != 0);
    NATIVE_CHECK((native_test_control() & UINT64_C(0x0002)) != 0);
#else
    const uint64_t extra_flags = (UINT64_C(1) << 7) | (UINT64_C(1) << 27);
    uint64_t status = native_test_status() | extra_flags;

    /* IDC and QC are raw FPSR state even when the C library ignores them. */
    __asm__ __volatile__("msr fpsr, %0" : : "r"(status) : "memory");
    NATIVE_CHECK((native_test_status() & extra_flags) == extra_flags);
#endif
}

#if !defined(NATIVE_NUMERIC_TEST_FAILURES)
/*
 * Function: native_test_float_bits
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Compare a computed float against an independently specified encoding.
 * Parameters: value is the stored arithmetic result.
 * Returns: Its binary32 representation.
 */
static uint32_t native_test_float_bits(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

/*
 * Function: native_test_double_bits
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Compare a computed double without rounding it again for display.
 * Parameters: value is the stored arithmetic result.
 * Returns: Its binary64 representation.
 */
static uint64_t native_test_double_bits(double value)
{
    uint64_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

/*
 * Function: native_test_arithmetic
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Exercise actual native operations under the installed profile.
 * Parameters: None; volatile operands prevent compile-time replacement.
 * Returns: Nothing; exact expected bits cover rounding, underflow and contraction.
 */
static void native_test_arithmetic(void)
{
    volatile float float_one = 1.0f;
    volatile float float_halfway = 0x1p-24f;
    volatile float float_normal = 0x1p-126f;
    volatile float float_subnormal = 0x1p-149f;
    volatile float float_half = 0.5f;
    volatile float float_two = 2.0f;
    volatile double double_one = 1.0;
    volatile double double_halfway = 0x1p-53;
    volatile double double_normal = 0x1p-1022;
    volatile double double_subnormal = 0x1p-1074;
    volatile double double_half = 0.5;
    volatile double double_two = 2.0;
    volatile double factor_above = 0x1.0000002p0;
    volatile double factor_below = 0x1.ffffffcp-1;
    volatile double negative_one = -1.0;
    volatile double zero = 0.0;

    /* Halfway values must choose the even neighbor in both native formats. */
    NATIVE_CHECK(native_test_float_bits(float_one + float_halfway) == UINT32_C(0x3f800000));
    NATIVE_CHECK(native_test_double_bits(double_one + double_halfway) == UINT64_C(0x3ff0000000000000));

    /* Preserve subnormal inputs and outputs; neither FTZ nor DAZ may win. */
    NATIVE_CHECK(native_test_float_bits(float_normal * float_half) == UINT32_C(0x00400000));
    NATIVE_CHECK(native_test_float_bits(float_subnormal * float_two) == UINT32_C(2));
    NATIVE_CHECK(native_test_double_bits(double_normal * double_half) == UINT64_C(0x0008000000000000));
    NATIVE_CHECK(native_test_double_bits(double_subnormal * double_two) == UINT64_C(2));

    /* Separate multiply/add rounds to zero; an implicit FMA yields -2^-54. */
    NATIVE_CHECK(native_test_double_bits(factor_above * factor_below + negative_one) == UINT64_C(0));

    /* Incoming traps must be masked. Work flags are permitted until exit. */
    NATIVE_CHECK(native_test_double_bits(double_one / zero) == UINT64_C(0x7ff0000000000000));
    NATIVE_CHECK((fetestexcept(FE_DIVBYZERO) & FE_DIVBYZERO) != 0);
    NATIVE_CHECK(native_numeric_is_controlled());
}

/*
 * Function: native_test_hostile_environment
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Create caller environments with independent rounding and flush modes.
 * Parameters: rounding selects FE mode; flush selects controls; precision selects
 *             x87 precision; raised requests caller sticky flags.
 * Returns: Nothing; callers capture the resulting environment before entry.
 */
static void native_test_hostile_environment(int rounding, unsigned flush,
    unsigned precision, int raised)
{
    uint64_t control;

    /* Start masked, then enable only a trap whose status flag remains clear. */
    NATIVE_CHECK(fesetenv(FE_DFL_ENV) == 0);
    NATIVE_CHECK(fesetround(rounding) == 0);
    NATIVE_CHECK(feclearexcept(FE_ALL_EXCEPT) == 0);
    if(raised)
    {
        NATIVE_CHECK(feraiseexcept(FE_INVALID | FE_INEXACT) == 0);
        native_test_raise_extra_flags();
    }
    control = native_test_control();
#if defined(NATIVE_TEST_X86_64)
    {
        static const uint16_t precisions[] = {UINT16_C(0), UINT16_C(0x0200), UINT16_C(0x0300)};
        uint16_t x87_control = native_test_x87_control();

        x87_control = (uint16_t)((x87_control & ~UINT16_C(0x0304)) | precisions[precision]);
        __asm__ __volatile__("fldcw %0" : : "m"(x87_control) : "memory");
        control &= ~UINT64_C(0x8240);
        if(flush & 1)
        {
            control |= UINT64_C(0x0040);
        }
        if(flush & 2)
        {
            control |= UINT64_C(0x8000);
        }
    }
#else
    (void)precision;
    control &= ~((UINT64_C(1) << 24) | UINT64_C(3));
    if(flush & 1)
    {
        control |= UINT64_C(1) << 24;
    }
    if(flush & 2)
    {
        /* Optional AFP bits read back zero on processors without FEAT_AFP. */
        control |= UINT64_C(3);
    }
#endif
    native_test_set_control(control);
}

/*
 * Function: native_test_scopes
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Verify clean entry, nested restoration and exact caller preservation.
 * Parameters: None.
 * Returns: Nothing; all supported host rounding and flush combinations run.
 */
static void native_test_scopes(void)
{
    static const int rounding_modes[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
    unsigned mode;
    unsigned flush;
    unsigned precision;
    unsigned raised;
#if defined(NATIVE_TEST_X86_64)
    const unsigned precision_count = 3;
#else
    const unsigned precision_count = 1;
#endif

    for(mode = 0; mode < sizeof(rounding_modes) / sizeof(rounding_modes[0]); ++mode)
    {
        for(flush = 0; flush < 4; ++flush)
        {
            for(precision = 0; precision < precision_count; ++precision)
            {
                for(raised = 0; raised < 2; ++raised)
                {
                    s_native_numeric_scope outer = {0};
                    s_native_numeric_scope inner = {0};
                    native_test_environment caller;
                    native_test_environment parent;

                    native_test_hostile_environment(rounding_modes[mode], flush, precision, (int)raised);
                    caller = native_test_capture();
                    NATIVE_CHECK(native_numeric_scope_begin(&outer));
                    NATIVE_CHECK(outer.active && native_numeric_is_controlled());
                    NATIVE_CHECK(fegetround() == FE_TONEAREST);
                    NATIVE_CHECK(fetestexcept(FE_ALL_EXCEPT) == 0);
#if defined(NATIVE_TEST_X86_64)
                    NATIVE_CHECK((native_test_control() & UINT64_C(0x3f)) == 0);
                    NATIVE_CHECK((native_test_status() & UINT64_C(0x3f)) == 0);
                    NATIVE_CHECK((native_test_x87_control() & UINT16_C(0x0f3f)) == UINT16_C(0x033f));
#else
                    NATIVE_CHECK(native_test_status() == 0);
#endif
                    native_test_arithmetic();
                    parent = native_test_capture();

                    /* Invalid ownership cannot erase parent state or flags. */
                    NATIVE_CHECK(!native_numeric_scope_begin(&outer));
                    NATIVE_CHECK(!native_numeric_scope_begin(NULL));
                    NATIVE_CHECK(!native_numeric_scope_end(NULL));
                    NATIVE_CHECK(!native_numeric_scope_end(&inner));
                    native_test_expect_environment(parent);

                    NATIVE_CHECK(native_numeric_scope_begin(&inner));
                    NATIVE_CHECK(fetestexcept(FE_ALL_EXCEPT) == 0);
                    NATIVE_CHECK(feraiseexcept(FE_INVALID) == 0);
                    NATIVE_CHECK(native_numeric_is_controlled());
                    NATIVE_CHECK(native_numeric_scope_end(&inner));
                    NATIVE_CHECK(!inner.active);
                    native_test_expect_environment(parent);

                    NATIVE_CHECK(native_numeric_scope_end(&outer));
                    NATIVE_CHECK(!outer.active);
                    native_test_expect_environment(caller);
                    NATIVE_CHECK(!native_numeric_scope_end(&outer));
                    native_test_expect_environment(caller);
                }
            }
        }
    }
}

/*
 * Function: native_test_drift
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Reject changed controls while still restoring the caller's state.
 * Parameters: None.
 * Returns: Nothing; architecture-specific drift paths are exercised separately.
 */
static void native_test_drift(void)
{
    unsigned kind;

    for(kind = 0; kind < 6; ++kind)
    {
        s_native_numeric_scope scope = {0};
        native_test_environment caller;
        uint64_t control;

        native_test_hostile_environment(FE_DOWNWARD, 3, 0, 1);
        caller = native_test_capture();
        NATIVE_CHECK(native_numeric_scope_begin(&scope));
        control = native_test_control();
        if(kind == 0)
        {
            NATIVE_CHECK(fesetround(FE_UPWARD) == 0);
        }
#if defined(NATIVE_TEST_X86_64)
        else if(kind < 4)
        {
            static const uint64_t changes[] = {0, UINT64_C(0x0040), UINT64_C(0x8000), UINT64_C(0x2000)};
            native_test_set_control(control | changes[kind]);
        }
        else
        {
            uint16_t x87_control = native_test_x87_control();
            if(kind == 4)
            {
                x87_control ^= UINT16_C(0x0100);
            }
            else
            {
                x87_control |= UINT16_C(0x0400);
            }
            __asm__ __volatile__("fldcw %0" : : "m"(x87_control) : "memory");
        }
#else
        else
        {
            static const uint64_t changes[] = {0, UINT64_C(1) << 24, UINT64_C(1) << 25,
                UINT64_C(1) << 22, UINT64_C(1), UINT64_C(2)};
            native_test_set_control(control | changes[kind]);
            if(native_test_control() == control)
            {
                /* Optional fields are RES0 without the corresponding feature. */
                NATIVE_CHECK(native_numeric_scope_end(&scope));
                native_test_expect_environment(caller);
                continue;
            }
        }
#endif
        NATIVE_CHECK(!native_numeric_is_controlled());
        NATIVE_CHECK(!native_numeric_scope_end(&scope));
        NATIVE_CHECK(!scope.active);
        native_test_expect_environment(caller);
    }
}
#else
enum native_test_failure
{
    NATIVE_TEST_NO_FAILURE,
    NATIVE_TEST_GET_FAILURE,
    NATIVE_TEST_HOLD_FAILURE,
    NATIVE_TEST_ROUND_FAILURE,
    NATIVE_TEST_VALIDATE_FAILURE,
    NATIVE_TEST_RESTORE_FAILURE,
    NATIVE_TEST_HOLD_EXTRA_FLAGS
};
static enum native_test_failure native_test_pending_failure;

/*
 * Function: native_numeric_test_fegetenv
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Inject a failed environment capture before setup changes anything.
 * Parameters: environment receives the actual caller state when not rejected.
 * Returns: The real status, or one injected failure.
 */
int native_numeric_test_fegetenv(fenv_t *environment)
{
    if(native_test_pending_failure == NATIVE_TEST_GET_FAILURE)
    {
        native_test_pending_failure = NATIVE_TEST_NO_FAILURE;
        return 1;
    }
    return fegetenv(environment);
}

/*
 * Function: native_numeric_test_feholdexcept
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Reject after the real operation has cleared caller exception flags.
 * Parameters: environment receives the real saved state.
 * Returns: The real status, or one injected late failure.
 */
int native_numeric_test_feholdexcept(fenv_t *environment)
{
    int status = feholdexcept(environment);
    if(native_test_pending_failure == NATIVE_TEST_HOLD_FAILURE)
    {
        native_test_pending_failure = NATIVE_TEST_NO_FAILURE;
        return 1;
    }
    if(native_test_pending_failure == NATIVE_TEST_HOLD_EXTRA_FLAGS)
    {
        /* Model a libc that clears its FE flags but leaves hardware extras. */
        native_test_pending_failure = NATIVE_TEST_NO_FAILURE;
        native_test_raise_extra_flags();
    }
    return status;
}

/*
 * Function: native_numeric_test_fesetround
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Reject after the real operation has changed the rounding mode.
 * Parameters: rounding is the requested mode.
 * Returns: The real status, or one injected late failure.
 */
int native_numeric_test_fesetround(int rounding)
{
    int status = fesetround(rounding);
    if(native_test_pending_failure == NATIVE_TEST_ROUND_FAILURE)
    {
        native_test_pending_failure = NATIVE_TEST_NO_FAILURE;
        return 1;
    }
    return status;
}

/*
 * Function: native_numeric_test_fetestexcept
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Reject final validation after every setup operation succeeded.
 * Parameters: exceptions selects status flags to inspect.
 * Returns: Real flags, or one injected nonzero validation result.
 */
int native_numeric_test_fetestexcept(int exceptions)
{
    if(native_test_pending_failure == NATIVE_TEST_VALIDATE_FAILURE)
    {
        native_test_pending_failure = NATIVE_TEST_NO_FAILURE;
        return FE_INVALID;
    }
    return fetestexcept(exceptions);
}

/*
 * Function: native_numeric_test_fesetenv
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Verify a reported libc restore failure cannot skip raw restoration.
 * Parameters: environment contains caller state captured by real fegetenv.
 * Returns: The real status, or one injected late failure.
 */
int native_numeric_test_fesetenv(const fenv_t *environment)
{
    int status = fesetenv(environment);
    if(native_test_pending_failure == NATIVE_TEST_RESTORE_FAILURE)
    {
        native_test_pending_failure = NATIVE_TEST_NO_FAILURE;
        return 1;
    }
    return status;
}

/*
 * Function: native_test_failures
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Prove failed setup is atomic and failed exit still retires its owner.
 * Parameters: None.
 * Returns: Nothing; every failure is followed by exact caller-state checks.
 */
static void native_test_failures(void)
{
    enum native_test_failure failure;

    for(failure = NATIVE_TEST_GET_FAILURE; failure <= NATIVE_TEST_RESTORE_FAILURE; ++failure)
    {
        s_native_numeric_scope scope = {0};
        native_test_environment caller;

        NATIVE_CHECK(fesetenv(FE_DFL_ENV) == 0);
        NATIVE_CHECK(fesetround(FE_DOWNWARD) == 0);
        NATIVE_CHECK(feraiseexcept(FE_INVALID | FE_INEXACT) == 0);
        native_test_raise_extra_flags();
#if defined(NATIVE_TEST_X86_64)
        native_test_set_control(native_test_control() | UINT64_C(0x8040));
#else
        native_test_set_control(native_test_control() | (UINT64_C(1) << 24));
#endif
        caller = native_test_capture();
        if(failure == NATIVE_TEST_RESTORE_FAILURE)
        {
            NATIVE_CHECK(native_numeric_scope_begin(&scope));
            native_test_pending_failure = failure;
            NATIVE_CHECK(!native_numeric_scope_end(&scope));
        }
        else
        {
            native_test_pending_failure = failure;
            NATIVE_CHECK(!native_numeric_scope_begin(&scope));
        }
        NATIVE_CHECK(native_test_pending_failure == NATIVE_TEST_NO_FAILURE);
        NATIVE_CHECK(!scope.active);
        native_test_expect_environment(caller);
        NATIVE_CHECK(native_numeric_scope_begin(&scope));
        NATIVE_CHECK(native_numeric_scope_end(&scope));
        native_test_expect_environment(caller);
    }

    /* A successful C hold is insufficient unless every raw flag is cleared. */
    {
        s_native_numeric_scope scope = {0};
        native_test_environment caller;

        NATIVE_CHECK(fesetenv(FE_DFL_ENV) == 0);
        caller = native_test_capture();
        native_test_pending_failure = NATIVE_TEST_HOLD_EXTRA_FLAGS;
        NATIVE_CHECK(native_numeric_scope_begin(&scope));
        NATIVE_CHECK(native_test_pending_failure == NATIVE_TEST_NO_FAILURE);
        NATIVE_CHECK(fetestexcept(FE_ALL_EXCEPT) == 0);
#if defined(NATIVE_TEST_X86_64)
        NATIVE_CHECK((native_test_control() & UINT64_C(0x3f)) == 0);
        NATIVE_CHECK((native_test_status() & UINT64_C(0x3f)) == 0);
#else
        NATIVE_CHECK(native_test_status() == 0);
#endif
        NATIVE_CHECK(native_numeric_scope_end(&scope));
        native_test_expect_environment(caller);
    }
}
#endif

/*
 * Function: main
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Run the native numeric contract and leave the test host unchanged.
 * Parameters: None.
 * Returns: EXIT_SUCCESS after every requested assertion passes.
 */
int main(void)
{
    fenv_t original;

    NATIVE_CHECK(fegetenv(&original) == 0);
#if defined(NATIVE_NUMERIC_TEST_FAILURES)
    native_test_failures();
#else
    native_test_scopes();
    native_test_drift();
#endif
    NATIVE_CHECK(fesetenv(&original) == 0);
    printf("Native numeric %s tests passed (%u checks).\n",
#if defined(NATIVE_NUMERIC_TEST_FAILURES)
        "failure restoration",
#else
        "execution scope",
#endif
        native_test_checks);
    return EXIT_SUCCESS;
}
