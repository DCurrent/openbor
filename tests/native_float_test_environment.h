/*
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Shared hostile floating environments for raw conversion and property tests.
 * The including fixture supplies NATIVE_FLOAT_TEST_CHECK(condition, label).
 */
#ifndef OPENBOR_NATIVE_FLOAT_TEST_ENVIRONMENT_H
#define OPENBOR_NATIVE_FLOAT_TEST_ENVIRONMENT_H

#include <fenv.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if (defined(__i386__) || defined(__x86_64__)) && defined(__SSE__)
#include <xmmintrin.h>
#define NATIVE_FLOAT_TEST_X86 1
#else
#define NATIVE_FLOAT_TEST_X86 0
#endif
#if defined(__aarch64__)
#define NATIVE_FLOAT_TEST_ARM64 1
#else
#define NATIVE_FLOAT_TEST_ARM64 0
#endif

#define NATIVE_FLOAT_TEST_FTZ 0x8000u
#define NATIVE_FLOAT_TEST_DAZ 0x0040u
#define NATIVE_FLOAT_TEST_FXSAVE_BYTES 512
#define NATIVE_FLOAT_TEST_MXCSR_MASK_OFFSET 28
#define NATIVE_FLOAT_TEST_DEFAULT_MXCSR_MASK 0x0000ffbfu
#define NATIVE_FLOAT_TEST_ARM_FZ (UINT64_C(1) << 24)
#define NATIVE_FLOAT_TEST_ARM_FIZ (UINT64_C(1) << 0)
#define NATIVE_FLOAT_TEST_ARM_AH (UINT64_C(1) << 1)
#define NATIVE_FLOAT_TEST_ARM_TRAPS UINT64_C(0x9f00)
#define NATIVE_FLOAT_TEST_ARM_STATUS_FLAGS (UINT64_C(0x9f) | (UINT64_C(1) << 27))
#if NATIVE_FLOAT_TEST_ARM64
#define NATIVE_FLOAT_TEST_SUBNORMAL_CONTROLS (NATIVE_FLOAT_TEST_ARM_FZ | \
    NATIVE_FLOAT_TEST_ARM_FIZ | NATIVE_FLOAT_TEST_ARM_AH)
#else
#define NATIVE_FLOAT_TEST_SUBNORMAL_CONTROLS (NATIVE_FLOAT_TEST_FTZ | NATIVE_FLOAT_TEST_DAZ)
#endif

typedef struct s_native_float_test_environment
{
    int rounding;
    int exceptions;
#if NATIVE_FLOAT_TEST_X86
    unsigned mxcsr;
#elif NATIVE_FLOAT_TEST_ARM64
    uint64_t fpcr;
    uint64_t fpsr;
#endif
} s_native_float_test_environment;

#if NATIVE_FLOAT_TEST_ARM64
/*
 * Function: dc_native_float_test_arm_control
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Inspect raw Arm controls, including optional input-flush controls.
 * Parameters: None.
 * Returns: The complete FPCR value without evaluating a floating number.
 */
static uint64_t dc_native_float_test_arm_control(void)
{
    uint64_t control;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(control) : : "memory");
    return control;
}

/*
 * Function: dc_native_float_test_arm_set_control
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Change test controls without relying on the C library's field mask.
 * Parameters: control contains valid FPCR bits or optional RES0 controls.
 * Returns: Nothing; probes read back the hardware-supported controls.
 */
static void dc_native_float_test_arm_set_control(uint64_t control)
{
    __asm__ __volatile__("msr fpcr, %0" : : "r"(control) : "memory");
}

/*
 * Function: dc_native_float_test_arm_status
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Inspect every raw status flag, including denormal and saturation.
 * Parameters: None.
 * Returns: The complete FPSR value.
 */
static uint64_t dc_native_float_test_arm_status(void)
{
    uint64_t status;
    __asm__ __volatile__("mrs %0, fpsr" : "=r"(status) : : "memory");
    return status;
}

/*
 * Function: dc_native_float_test_arm_set_status
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Seed or restore flags without performing any floating arithmetic.
 * Parameters: status contains architectural FPSR bits saved or selected here.
 * Returns: Nothing; the surrounding fixture observes and checks these bits.
 */
static void dc_native_float_test_arm_set_status(uint64_t status)
{
    __asm__ __volatile__("msr fpsr, %0" : : "r"(status) : "memory");
}
#endif

/*
 * Function: dc_native_float_test_environment
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Read controls and exception flags without changing them.
 * Parameters: None.
 * Returns: The meaningful C and available hardware floating environment.
 */
static s_native_float_test_environment dc_native_float_test_environment(void)
{
    s_native_float_test_environment environment;
    /* Observe standard state and the complete registers on each target. */
    environment.rounding = fegetround();
    environment.exceptions = fetestexcept(FE_ALL_EXCEPT);
#if NATIVE_FLOAT_TEST_X86
    environment.mxcsr = _mm_getcsr();
#elif NATIVE_FLOAT_TEST_ARM64
    environment.fpcr = dc_native_float_test_arm_control();
    environment.fpsr = dc_native_float_test_arm_status();
#endif
    return environment;
}

/*
 * Function: dc_native_float_test_environment_unchanged
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Check that a conversion preserved its caller's floating controls.
 * Parameters: expected is the state from immediately before the tested work.
 * Returns: Nothing; the including fixture records each comparison.
 */
static void dc_native_float_test_environment_unchanged(s_native_float_test_environment expected)
{
    s_native_float_test_environment actual = dc_native_float_test_environment();
    /* Compare named fields so private fenv_t layouts and padding do not matter. */
    NATIVE_FLOAT_TEST_CHECK(actual.rounding == expected.rounding, "caller rounding preserved");
    NATIVE_FLOAT_TEST_CHECK(actual.exceptions == expected.exceptions, "caller exceptions preserved");
#if NATIVE_FLOAT_TEST_X86
    NATIVE_FLOAT_TEST_CHECK(actual.mxcsr == expected.mxcsr, "complete MXCSR preserved");
#elif NATIVE_FLOAT_TEST_ARM64
    NATIVE_FLOAT_TEST_CHECK(actual.fpcr == expected.fpcr, "complete FPCR preserved");
    NATIVE_FLOAT_TEST_CHECK(actual.fpsr == expected.fpsr, "complete FPSR preserved");
#endif
}

#if NATIVE_FLOAT_TEST_X86
/*
 * Function: dc_native_float_test_subnormal_mask
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Find supported x86 controls without writing reserved bits.
 * Parameters: None.
 * Returns: The supported FTZ and DAZ mask.
 */
static unsigned dc_native_float_test_subnormal_mask(void)
{
    unsigned char registers[NATIVE_FLOAT_TEST_FXSAVE_BYTES] __attribute__((aligned(16)));
    unsigned mask;
    /* Read the architectural writable-bit mask; older hardware may omit DAZ. */
    memset(registers, 0, sizeof(registers));
    __asm__ volatile("fxsave %0" : "=m"(registers));
    memcpy(&mask, registers + NATIVE_FLOAT_TEST_MXCSR_MASK_OFFSET, sizeof(mask));
    if(mask == 0)
    {
        mask = NATIVE_FLOAT_TEST_DEFAULT_MXCSR_MASK;
    }
    return mask & NATIVE_FLOAT_TEST_SUBNORMAL_CONTROLS;
}
#elif NATIVE_FLOAT_TEST_ARM64
/*
 * Function: dc_native_float_test_subnormal_mask
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Discover which Arm flush controls can be changed on this processor.
 * Parameters: None; traps are already masked before this probe.
 * Returns: The writable FZ, FIZ and AH controls, with the incoming FPCR restored.
 */
static unsigned dc_native_float_test_subnormal_mask(void)
{
    uint64_t original = dc_native_float_test_arm_control();
    uint64_t base = original & ~NATIVE_FLOAT_TEST_SUBNORMAL_CONTROLS;
    uint64_t enabled;
    uint64_t disabled;

    /* FIZ/AH are RES0 on older cores. A readback prevents unsupported modes
     * from being counted, and no arithmetic runs while the probe is active. */
    dc_native_float_test_arm_set_control(base | NATIVE_FLOAT_TEST_SUBNORMAL_CONTROLS);
    enabled = dc_native_float_test_arm_control();
    dc_native_float_test_arm_set_control(base);
    disabled = dc_native_float_test_arm_control();
    dc_native_float_test_arm_set_control(original);
    return (unsigned)(enabled & ~disabled & NATIVE_FLOAT_TEST_SUBNORMAL_CONTROLS);
}
#endif

/*
 * Function: dc_native_float_test_visit_environments
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Repeat one fixture under rounding, exception, and subnormal modes.
 * Parameters: visit runs the same expected answers in each supported setting.
 * Returns: Number of environments exercised, after restoring the caller state.
 */
static unsigned dc_native_float_test_visit_environments(void (*visit)(void))
{
    static const int rounding_modes[] = {
#ifdef FE_TONEAREST
        FE_TONEAREST,
#endif
#ifdef FE_UPWARD
        FE_UPWARD,
#endif
#ifdef FE_DOWNWARD
        FE_DOWNWARD,
#endif
#ifdef FE_TOWARDZERO
        FE_TOWARDZERO,
#endif
    };
    static const unsigned subnormal_modes[] = {
#if NATIVE_FLOAT_TEST_ARM64
        0, NATIVE_FLOAT_TEST_ARM_FZ, NATIVE_FLOAT_TEST_ARM_FIZ,
        NATIVE_FLOAT_TEST_ARM_FZ | NATIVE_FLOAT_TEST_ARM_FIZ,
        NATIVE_FLOAT_TEST_ARM_AH, NATIVE_FLOAT_TEST_ARM_AH | NATIVE_FLOAT_TEST_ARM_FZ,
        NATIVE_FLOAT_TEST_ARM_AH | NATIVE_FLOAT_TEST_ARM_FIZ,
        NATIVE_FLOAT_TEST_SUBNORMAL_CONTROLS
#else
        0, NATIVE_FLOAT_TEST_FTZ, NATIVE_FLOAT_TEST_DAZ,
        NATIVE_FLOAT_TEST_SUBNORMAL_CONTROLS
#endif
    };
    s_native_float_test_environment original = dc_native_float_test_environment();
    unsigned supported_controls = 0;
    unsigned environments = 0;
    fenv_t saved;
    size_t rounding_index;

    /* Mask traps while deliberately raising flags. Each production call must
     * leave those flags and controls exactly as its caller supplied them. */
    if(feholdexcept(&saved) != 0)
    {
        NATIVE_FLOAT_TEST_CHECK(0, "save floating environment");
        return 0;
    }
#if NATIVE_FLOAT_TEST_ARM64
    /* Older libcs omit hardware traps or extra flags from feholdexcept. */
    dc_native_float_test_arm_set_control(dc_native_float_test_arm_control() & ~NATIVE_FLOAT_TEST_ARM_TRAPS);
    dc_native_float_test_arm_set_status(0);
#endif
#if NATIVE_FLOAT_TEST_X86 || NATIVE_FLOAT_TEST_ARM64
    supported_controls = dc_native_float_test_subnormal_mask();
#endif
    for(rounding_index = 0; rounding_index < sizeof(rounding_modes) / sizeof(rounding_modes[0]); ++rounding_index)
    {
        size_t subnormal_index;
        if(fesetround(rounding_modes[rounding_index]) != 0)
        {
            continue;
        }
        for(subnormal_index = 0; subnormal_index < sizeof(subnormal_modes) / sizeof(subnormal_modes[0]); ++subnormal_index)
        {
            unsigned controls = subnormal_modes[subnormal_index];
            int seeded;
            if(controls & ~supported_controls)
            {
                continue;
            }
#if NATIVE_FLOAT_TEST_X86
            _mm_setcsr((_mm_getcsr() & ~supported_controls) | controls);
#elif NATIVE_FLOAT_TEST_ARM64
            dc_native_float_test_arm_set_control((dc_native_float_test_arm_control() & ~supported_controls) | controls);
#endif
            for(seeded = 0; seeded <= 1; ++seeded)
            {
                NATIVE_FLOAT_TEST_CHECK(feclearexcept(FE_ALL_EXCEPT) == 0, "clear exception flags");
#if NATIVE_FLOAT_TEST_ARM64
                dc_native_float_test_arm_set_status(0);
#endif
                if(seeded)
                {
#if NATIVE_FLOAT_TEST_ARM64
                    /* Raw writes also cover IDC/QC and avoid libc-specific
                     * feraiseexcept behavior for extra Apple exception bits. */
                    dc_native_float_test_arm_set_status(NATIVE_FLOAT_TEST_ARM_STATUS_FLAGS);
#else
                    NATIVE_FLOAT_TEST_CHECK(feraiseexcept(FE_ALL_EXCEPT) == 0, "seed exception flags");
#endif
                }
                visit();
                ++environments;
            }
        }
    }
    /* Successful tests may not leak their deliberately unusual environment. */
#if NATIVE_FLOAT_TEST_ARM64
    dc_native_float_test_arm_set_control(dc_native_float_test_arm_control() & ~NATIVE_FLOAT_TEST_ARM_TRAPS);
    dc_native_float_test_arm_set_status(0);
#endif
    NATIVE_FLOAT_TEST_CHECK(fesetenv(&saved) == 0, "restore floating environment");
#if NATIVE_FLOAT_TEST_ARM64
    /* Recover optional bits even when libc restores only its known fields. */
    dc_native_float_test_arm_set_control(original.fpcr & ~NATIVE_FLOAT_TEST_ARM_TRAPS);
    dc_native_float_test_arm_set_status(original.fpsr);
    dc_native_float_test_arm_set_control(original.fpcr);
#endif
    dc_native_float_test_environment_unchanged(original);
    NATIVE_FLOAT_TEST_CHECK(environments != 0, "run at least one environment");
    return environments;
}

#endif
