/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-03
 * Establish and verify the native float/double execution environment.
 */
#include "native_numeric.h"

#include <float.h>
#include <limits.h>
#include <stddef.h>

#if defined(__FAST_MATH__) || (defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__ > 0)
#error "Native numeric scopes require strict floating-point compilation"
#endif
#if CHAR_BIT != 8 || FLT_RADIX != 2 || FLT_MANT_DIG != 24 || FLT_MAX_EXP != 128 || FLT_MIN_EXP != -125 || DBL_MANT_DIG != 53 || DBL_MAX_EXP != 1024 || DBL_MIN_EXP != -1021
#error "Native numeric scopes require IEEE binary32 and binary64 storage"
#endif
#if FLT_EVAL_METHOD != 0
#error "Native float/double expressions must be evaluated in their declared precision"
#endif
typedef char NativeNumeric_FloatSizeRequired[(sizeof(float) == sizeof(uint32_t)) ? 1 : -1];
typedef char NativeNumeric_DoubleSizeRequired[(sizeof(double) == sizeof(uint64_t)) ? 1 : -1];

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#define NATIVE_NUMERIC_X86_64 1
#include <xmmintrin.h>
#elif defined(__aarch64__) && (defined(__GNUC__) || defined(__clang__))
#define NATIVE_NUMERIC_AARCH64 1
#else
#error "Native numeric scopes currently support GCC/Clang x86-64 and AArch64 targets"
#endif

enum
{
    NATIVE_NUMERIC_SCOPE_ACTIVE = 1
};

#if defined(NATIVE_NUMERIC_X86_64)
/* Intel SDM volume 1: x87 control/status and MXCSR control/status fields. */
#define NATIVE_NUMERIC_MXCSR_FLAGS UINT64_C(0x003f)
#define NATIVE_NUMERIC_MXCSR_DAZ UINT64_C(0x0040)
#define NATIVE_NUMERIC_MXCSR_EXCEPTION_MASKS UINT64_C(0x1f80)
#define NATIVE_NUMERIC_MXCSR_ROUNDING UINT64_C(0x6000)
#define NATIVE_NUMERIC_MXCSR_FTZ UINT64_C(0x8000)
#define NATIVE_NUMERIC_MXCSR_PROFILE_MASK (NATIVE_NUMERIC_MXCSR_DAZ | \
    NATIVE_NUMERIC_MXCSR_EXCEPTION_MASKS | NATIVE_NUMERIC_MXCSR_ROUNDING | \
    NATIVE_NUMERIC_MXCSR_FTZ)
#define NATIVE_NUMERIC_X87_FLAGS UINT16_C(0x003f)
#define NATIVE_NUMERIC_X87_EXCEPTION_MASKS UINT16_C(0x003f)
#define NATIVE_NUMERIC_X87_PRECISION UINT16_C(0x0300)
#define NATIVE_NUMERIC_X87_EXTENDED_PRECISION UINT16_C(0x0300)
#define NATIVE_NUMERIC_X87_ROUNDING UINT16_C(0x0c00)
#define NATIVE_NUMERIC_X87_PROFILE_MASK (NATIVE_NUMERIC_X87_EXCEPTION_MASKS | \
    NATIVE_NUMERIC_X87_PRECISION | NATIVE_NUMERIC_X87_ROUNDING)
#define NATIVE_NUMERIC_X87_PROFILE (NATIVE_NUMERIC_X87_EXCEPTION_MASKS | \
    NATIVE_NUMERIC_X87_EXTENDED_PRECISION)
#else
/* Arm FPCR: optional controls are RES0 when their feature is unavailable.
 * Clearing them is valid on older Arm64 targets as well as newer processors. */
#define NATIVE_NUMERIC_FPCR_FIZ (UINT64_C(1) << 0)
#define NATIVE_NUMERIC_FPCR_AH (UINT64_C(1) << 1)
#define NATIVE_NUMERIC_FPCR_NEP (UINT64_C(1) << 2)
#define NATIVE_NUMERIC_FPCR_EXCEPTION_ENABLES UINT64_C(0x9f00)
#define NATIVE_NUMERIC_FPCR_FZ16 (UINT64_C(1) << 19)
#define NATIVE_NUMERIC_FPCR_ROUNDING (UINT64_C(3) << 22)
#define NATIVE_NUMERIC_FPCR_FZ (UINT64_C(1) << 24)
#define NATIVE_NUMERIC_FPCR_DN (UINT64_C(1) << 25)
#define NATIVE_NUMERIC_FPCR_AHP (UINT64_C(1) << 26)
#define NATIVE_NUMERIC_FPCR_PROFILE_MASK (NATIVE_NUMERIC_FPCR_FIZ | \
    NATIVE_NUMERIC_FPCR_AH | NATIVE_NUMERIC_FPCR_NEP | \
    NATIVE_NUMERIC_FPCR_EXCEPTION_ENABLES | NATIVE_NUMERIC_FPCR_FZ16 | \
    NATIVE_NUMERIC_FPCR_ROUNDING | NATIVE_NUMERIC_FPCR_FZ | \
    NATIVE_NUMERIC_FPCR_DN | NATIVE_NUMERIC_FPCR_AHP)
#endif

/*
 * Function: native_numeric_read_control
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Read the hardware control register without evaluating a number.
 * Parameters: None.
 * Returns: MXCSR on x86-64, or FPCR on AArch64.
 */
static uint64_t native_numeric_read_control(void)
{
#if defined(NATIVE_NUMERIC_X86_64)
    return _mm_getcsr();
#else
    uint64_t control;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(control) : : "memory");
    return control;
#endif
}

/*
 * Function: native_numeric_write_control
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Install a previously read or validated hardware control value.
 * Parameters: control contains MXCSR or FPCR bits for this architecture.
 * Returns: Nothing; the caller verifies the register after installation.
 */
static void native_numeric_write_control(uint64_t control)
{
#if defined(NATIVE_NUMERIC_X86_64)
    _mm_setcsr((uint32_t)control);
#else
    __asm__ __volatile__("msr fpcr, %0" : : "r"(control) : "memory");
#endif
}

/*
 * Function: native_numeric_read_status
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Read status without triggering a pending floating-point exception.
 * Parameters: None.
 * Returns: The x87 status word on x86-64, or FPSR on AArch64.
 */
static uint64_t native_numeric_read_status(void)
{
#if defined(NATIVE_NUMERIC_X86_64)
    uint16_t status;
    __asm__ __volatile__("fnstsw %0" : "=am"(status) : : "memory");
    return status;
#else
    uint64_t status;
    __asm__ __volatile__("mrs %0, fpsr" : "=r"(status) : : "memory");
    return status;
#endif
}

#if defined(NATIVE_NUMERIC_X86_64)
/*
 * Function: native_numeric_read_x87_control
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Inspect the separate x87 control word used by library internals.
 * Parameters: None.
 * Returns: The unmodified x87 control word.
 */
static uint16_t native_numeric_read_x87_control(void)
{
    uint16_t control;
    __asm__ __volatile__("fnstcw %0" : "=m"(control) : : "memory");
    return control;
}
#else
/*
 * Function: native_numeric_write_status
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Restore every Arm status bit, including flags outside C FE_ALL_EXCEPT.
 * Parameters: status is a previously read FPSR value or zero for clean entry.
 * Returns: Nothing; this operation evaluates no floating-point expression.
 */
static void native_numeric_write_status(uint64_t status)
{
    __asm__ __volatile__("msr fpsr, %0" : : "r"(status) : "memory");
}
#endif

/*
 * Function: native_numeric_mask_and_clear
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Remove pending work exceptions before restoring another environment.
 * Parameters: None.
 * Returns: Nothing; all hardware exception traps are masked and flags cleared.
 */
static void native_numeric_mask_and_clear(void)
{
    uint64_t control = native_numeric_read_control();

#if defined(NATIVE_NUMERIC_X86_64)
    uint16_t x87_control;

    /* FNCLEx is the non-waiting form: drift may have unmasked a raised flag. */
    __asm__ __volatile__("fnclex" : : : "memory");
    x87_control = native_numeric_read_x87_control() | NATIVE_NUMERIC_X87_EXCEPTION_MASKS;
    __asm__ __volatile__("fldcw %0" : : "m"(x87_control) : "memory");
    control = (control & ~NATIVE_NUMERIC_MXCSR_FLAGS) | NATIVE_NUMERIC_MXCSR_EXCEPTION_MASKS;
    native_numeric_write_control(control);
#else
    /* Restore flags before any later write can enable the caller's traps. */
    native_numeric_write_control(control & ~NATIVE_NUMERIC_FPCR_EXCEPTION_ENABLES);
    native_numeric_write_status(0);
#endif
}

/*
 * Function: native_numeric_restore
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Restore saved caller state while discarding every work exception.
 * Parameters: scope owns a successfully captured C and hardware environment.
 * Returns: Nonzero only when the C restore and raw register verification succeed.
 */
static int native_numeric_restore(const s_native_numeric_scope *scope)
{
    int restored;

    /* fesetenv restores saved flags; feupdateenv would incorrectly merge work. */
    native_numeric_mask_and_clear();
    restored = fesetenv(&scope->saved_environment) == 0;
#if defined(NATIVE_NUMERIC_X86_64)
    /* libc may omit x87 denormal or precision state. Clear pending flags before
     * FLDENV restores the complete saved status and control together. */
    __asm__ __volatile__("fnclex\n\tfldenv %0" : :
        "m"(scope->saved_x87_environment) : "memory");
    native_numeric_write_control(scope->saved_control);
    return restored && native_numeric_read_control() == scope->saved_control &&
        native_numeric_read_status() == scope->saved_status &&
        native_numeric_read_x87_control() == scope->saved_x87_control;
#else
    /* Preserve optional controls and all FPSR bits, not only libc's FE flags. */
    native_numeric_write_control(scope->saved_control & ~NATIVE_NUMERIC_FPCR_EXCEPTION_ENABLES);
    native_numeric_write_status(scope->saved_status);
    native_numeric_write_control(scope->saved_control);
    return restored && native_numeric_read_control() == scope->saved_control &&
        native_numeric_read_status() == scope->saved_status;
#endif
}

/*
 * Function: native_numeric_is_controlled
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Detect altered execution rules without disturbing exception flags.
 * Parameters: None.
 * Returns: Nonzero when rounding, denormals and exception controls match.
 */
int native_numeric_is_controlled(void)
{
    uint64_t control = native_numeric_read_control();

#if defined(NATIVE_NUMERIC_X86_64)
    return (control & NATIVE_NUMERIC_MXCSR_PROFILE_MASK) == NATIVE_NUMERIC_MXCSR_EXCEPTION_MASKS &&
        (native_numeric_read_x87_control() & NATIVE_NUMERIC_X87_PROFILE_MASK) ==
            NATIVE_NUMERIC_X87_PROFILE;
#else
    return (control & NATIVE_NUMERIC_FPCR_PROFILE_MASK) == 0;
#endif
}

/*
 * Function: native_numeric_scope_begin
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Save caller state and establish a controlled native calculation scope.
 * Parameters: scope is a zero-initialized, inactive stack owner on this thread.
 * Returns: Nonzero on activation; failure preserves caller state and ownership.
 */
int native_numeric_scope_begin(s_native_numeric_scope *scope)
{
    s_native_numeric_scope prepared = {0};
    fenv_t discarded_environment;
    uint64_t control;
    int flags_are_clear;

    /* Invalid ownership must not change this thread's current environment. */
    if(scope == NULL || scope->active != 0)
    {
        return 0;
    }
    if(fegetenv(&prepared.saved_environment) != 0)
    {
        return 0;
    }
    prepared.saved_control = native_numeric_read_control();
    prepared.saved_status = native_numeric_read_status();
#if defined(NATIVE_NUMERIC_X86_64)
    prepared.saved_x87_control = native_numeric_read_x87_control();
    /* FNSTENV also masks x87 exceptions; setup now owns that temporary change. */
    __asm__ __volatile__("fnstenv %0" : "=m"(prepared.saved_x87_environment) : : "memory");
#endif

    /* Standard setup covers libc's environment; raw setup covers denormals and
     * hardware fields that C's portable interface does not expose. */
    if(feholdexcept(&discarded_environment) != 0)
    {
        (void)native_numeric_restore(&prepared);
        return 0;
    }
    /* C libraries need not expose denormal flags through FE_ALL_EXCEPT.
     * Clear the actual hardware status before relying on a clean scope. */
    native_numeric_mask_and_clear();
    if(fesetround(FE_TONEAREST) != 0)
    {
        (void)native_numeric_restore(&prepared);
        return 0;
    }
    control = native_numeric_read_control();
#if defined(NATIVE_NUMERIC_X86_64)
    {
        uint16_t x87_control = native_numeric_read_x87_control();

        /* Ordinary float/double expressions use SSE2 (FLT_EVAL_METHOD=0).
         * Pin x87 to its usual extended precision for library internals;
         * portable long-double arithmetic is outside this profile. */
        x87_control = (uint16_t)((x87_control & ~NATIVE_NUMERIC_X87_PROFILE_MASK) |
            NATIVE_NUMERIC_X87_PROFILE);
        __asm__ __volatile__("fldcw %0" : : "m"(x87_control) : "memory");
        control = (control & ~(NATIVE_NUMERIC_MXCSR_PROFILE_MASK | NATIVE_NUMERIC_MXCSR_FLAGS)) |
            NATIVE_NUMERIC_MXCSR_EXCEPTION_MASKS;
        native_numeric_write_control(control);
        flags_are_clear = (native_numeric_read_control() & NATIVE_NUMERIC_MXCSR_FLAGS) == 0 &&
            (native_numeric_read_status() & NATIVE_NUMERIC_X87_FLAGS) == 0;
    }
#else
    native_numeric_write_control(control & ~NATIVE_NUMERIC_FPCR_PROFILE_MASK);
    native_numeric_write_status(0);
    flags_are_clear = native_numeric_read_status() == 0;
#endif
    if(!native_numeric_is_controlled() || !flags_are_clear || fetestexcept(FE_ALL_EXCEPT) != 0)
    {
        (void)native_numeric_restore(&prepared);
        return 0;
    }

    /* Publish ownership only after every setup check has succeeded. */
    prepared.active = NATIVE_NUMERIC_SCOPE_ACTIVE;
    *scope = prepared;
    return 1;
}

/*
 * Function: native_numeric_scope_end
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Detect control drift and restore the caller even when drift occurred.
 * Parameters: scope is the active owner most recently begun on this thread.
 * Returns: Nonzero for controlled execution and successful restoration.
 */
int native_numeric_scope_end(s_native_numeric_scope *scope)
{
    int controlled;
    int restored;

    if(scope == NULL || scope->active != NATIVE_NUMERIC_SCOPE_ACTIVE)
    {
        return 0;
    }
    /* Exception flags may legitimately change; only execution controls matter. */
    controlled = native_numeric_is_controlled();
    restored = native_numeric_restore(scope);
    scope->active = 0;
    return controlled && restored;
}
