/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-03
 * Verify decimal operators through ScriptVariant and the compiled interpreter.
 * Expected answers are fixed binary64 encodings, independent of host math.
 */

#if defined(__SSE2__)
#include <xmmintrin.h>
#endif

#define NUMERIC_DECIMAL_SIGN_BIT UINT64_C(0x8000000000000000)
#define NUMERIC_DECIMAL_MAGNITUDE_BITS UINT64_C(0x7fffffffffffffff)
#define NUMERIC_DECIMAL_ONE_BITS UINT64_C(0x3ff0000000000000)
#define NUMERIC_DECIMAL_HALF_BITS UINT64_C(0x3fe0000000000000)
#define NUMERIC_DECIMAL_SMALLEST_BITS UINT64_C(1)
#define NUMERIC_DECIMAL_MAXIMUM_BITS UINT64_C(0x7fefffffffffffff)

enum
{
    NUMERIC_DECIMAL_UNORDERED = 2,
    NUMERIC_DECIMAL_PROGRAM_RUNS = 2,
    NUMERIC_DECIMAL_MXCSR_DAZ = 0x0040,
    NUMERIC_DECIMAL_MXCSR_FTZ = 0x8000
};

typedef struct s_numeric_decimal_binary_case
{
    binary_function ordinary;
    binary_function assignment;
    uint64_t left_bits;
    uint64_t right_bits;
    uint64_t expected_bits;
} s_numeric_decimal_binary_case;

/*
 * Function: numeric_decimal_value_bits
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Construct an exact decimal without asking the host to calculate it.
 * Parameters: bits contains the complete binary64 representation.
 * Returns: The decimal variant with those exact bits.
 */
static ScriptVariant numeric_decimal_value_bits(uint64_t bits)
{
    /* Copy bytes so even subnormal and signaling-NaN inputs remain untouched. */
    ScriptVariant value = {0};
    value.vt = VT_DECIMAL;
    memcpy(&value.dblVal, &bits, sizeof(bits));
    return value;
}

/*
 * Function: numeric_decimal_expect_bits
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Check an answer without a floating-point comparison or formatter.
 * Parameters: actual is the result; expected_bits is its exact representation.
 * Returns: Nothing; a mismatch fails the fixture.
 */
static void numeric_decimal_expect_bits(const ScriptVariant *actual, uint64_t expected_bits)
{
    uint64_t actual_bits;

    /* Report bit patterns rather than converting an exceptional value to text. */
    CHECK(actual && actual->vt == VT_DECIMAL);
    memcpy(&actual_bits, &actual->dblVal, sizeof(actual_bits));
    if(actual_bits != expected_bits)
    {
        fprintf(stderr, "Decimal operator bits: expected %016" PRIx64
            ", received %016" PRIx64 ".\n", expected_bits, actual_bits);
    }
    CHECK(actual_bits == expected_bits);
}

/*
 * Function: numeric_decimal_binary_contract
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Exercise rounding, gradual underflow, signed zero and operand aliases.
 * Parameters: None; the caller selects the hostile floating-point environment.
 * Returns: Nothing; every ordinary and compound result must match exact bits.
 */
static void numeric_decimal_binary_contract(void)
{
    static const s_numeric_decimal_binary_case cases[] =
    {
        /* Halfway answers choose the even significand in both directions. */
        {ScriptVariant_Add, ScriptVariant_AddAssign, UINT64_C(0x3ff0000000000000), UINT64_C(0x3ca0000000000000), UINT64_C(0x3ff0000000000000)},
        {ScriptVariant_Add, ScriptVariant_AddAssign, UINT64_C(0x3ff0000000000001), UINT64_C(0x3ca0000000000000), UINT64_C(0x3ff0000000000002)},
        {ScriptVariant_Sub, ScriptVariant_SubAssign, UINT64_C(0x3ff0000000000000), UINT64_C(0x3c90000000000000), UINT64_C(0x3ff0000000000000)},
        {ScriptVariant_Mul, ScriptVariant_MulAssign, UINT64_C(0x3ff0000000000001), UINT64_C(0x3ff0000000000001), UINT64_C(0x3ff0000000000002)},
        {ScriptVariant_Div, ScriptVariant_DivAssign, UINT64_C(0x3ff0000000000000), UINT64_C(0x4008000000000000), UINT64_C(0x3fd5555555555555)},
        /* Values below the normal range survive hardware flush settings. */
        {ScriptVariant_Add, ScriptVariant_AddAssign, UINT64_C(1), UINT64_C(1), UINT64_C(2)},
        {ScriptVariant_Add, ScriptVariant_AddAssign, UINT64_C(0x000fffffffffffff), UINT64_C(1), UINT64_C(0x0010000000000000)},
        {ScriptVariant_Sub, ScriptVariant_SubAssign, UINT64_C(0x0010000000000000), UINT64_C(0x000fffffffffffff), UINT64_C(1)},
        {ScriptVariant_Sub, ScriptVariant_SubAssign, UINT64_C(1), UINT64_C(2), UINT64_C(0x8000000000000001)},
        {ScriptVariant_Mul, ScriptVariant_MulAssign, UINT64_C(0x0010000000000000), UINT64_C(0x3fe0000000000000), UINT64_C(0x0008000000000000)},
        {ScriptVariant_Mul, ScriptVariant_MulAssign, UINT64_C(0x000fffffffffffff), UINT64_C(0x4000000000000000), UINT64_C(0x001ffffffffffffe)},
        {ScriptVariant_Div, ScriptVariant_DivAssign, UINT64_C(1), UINT64_C(0x4000000000000000), UINT64_C(0)},
        {ScriptVariant_Div, ScriptVariant_DivAssign, UINT64_C(3), UINT64_C(0x4000000000000000), UINT64_C(2)},
        {ScriptVariant_Div, ScriptVariant_DivAssign, UINT64_C(0x8000000000000001), UINT64_C(0x4000000000000000), UINT64_C(0x8000000000000000)},
        {ScriptVariant_Div, ScriptVariant_DivAssign, UINT64_C(0x0010000000000000), UINT64_C(0x4008000000000000), UINT64_C(0x0005555555555555)},
        /* Zero signs follow the fixed round-to-nearest rule. */
        {ScriptVariant_Add, ScriptVariant_AddAssign, UINT64_C(0x8000000000000000), UINT64_C(0x8000000000000000), UINT64_C(0x8000000000000000)},
        {ScriptVariant_Add, ScriptVariant_AddAssign, UINT64_C(0x8000000000000000), UINT64_C(0), UINT64_C(0)},
        {ScriptVariant_Sub, ScriptVariant_SubAssign, UINT64_C(0x8000000000000000), UINT64_C(0), UINT64_C(0x8000000000000000)},
        {ScriptVariant_Sub, ScriptVariant_SubAssign, UINT64_C(0x8000000000000000), UINT64_C(0x8000000000000000), UINT64_C(0)},
        {ScriptVariant_Mul, ScriptVariant_MulAssign, UINT64_C(0x8000000000000000), UINT64_C(0x3ff0000000000000), UINT64_C(0x8000000000000000)},
        {ScriptVariant_Mul, ScriptVariant_MulAssign, UINT64_C(0x8000000000000000), UINT64_C(0x8000000000000000), UINT64_C(0)},
        {ScriptVariant_Add, ScriptVariant_AddAssign, UINT64_C(0xbff0000000000000), UINT64_C(0x3ff0000000000000), UINT64_C(0)},
        /* Valid answers at the upper boundary must remain accepted. */
        {ScriptVariant_Mul, ScriptVariant_MulAssign, UINT64_C(0x7fdfffffffffffff), UINT64_C(0x4000000000000000), UINT64_C(0x7fefffffffffffff)},
        {ScriptVariant_Div, ScriptVariant_DivAssign, UINT64_C(0x7fefffffffffffff), UINT64_C(0x3ff0000000000000), UINT64_C(0x7fefffffffffffff)}
    };
    size_t case_index;
    ScriptVariant left, right, original_left, original_right;

    /* Ordinary expressions preserve both operands; compound forms change only left. */
    for(case_index = 0; case_index < sizeof(cases) / sizeof(cases[0]); ++case_index)
    {
        const s_numeric_decimal_binary_case *test = &cases[case_index];
        left = numeric_decimal_value_bits(test->left_bits);
        right = numeric_decimal_value_bits(test->right_bits);
        original_left = left;
        original_right = right;
        numeric_decimal_expect_bits(test->ordinary(&left, &right), test->expected_bits);
        CHECK(memcmp(&left, &original_left, sizeof(left)) == 0);
        CHECK(memcmp(&right, &original_right, sizeof(right)) == 0);
        CHECK(test->assignment(&left, &right) == &left);
        numeric_decimal_expect_bits(&left, test->expected_bits);
        CHECK(memcmp(&right, &original_right, sizeof(right)) == 0);
    }

    /* Self-aliasing must read the original value before publishing its replacement. */
    left = numeric_decimal_value_bits(NUMERIC_DECIMAL_SMALLEST_BITS);
    CHECK(ScriptVariant_AddAssign(&left, &left) == &left);
    numeric_decimal_expect_bits(&left, UINT64_C(2));
    CHECK(ScriptVariant_DivAssign(&left, &left) == &left);
    numeric_decimal_expect_bits(&left, NUMERIC_DECIMAL_ONE_BITS);
    left = numeric_decimal_value_bits(UINT64_C(0x3ff0000000000001));
    CHECK(ScriptVariant_MulAssign(&left, &left) == &left);
    numeric_decimal_expect_bits(&left, UINT64_C(0x3ff0000000000002));

    /* Mixed carriers first use the existing deterministic integer conversion. */
    left = value_i64(INT64_C(9007199254740993));
    right = numeric_decimal_value_bits(NUMERIC_DECIMAL_ONE_BITS);
    numeric_decimal_expect_bits(ScriptVariant_Add(&left, &right), UINT64_C(0x4340000000000000));
    left = value_u64(UINT64_MAX);
    right = numeric_decimal_value_bits(UINT64_C(0xc3f0000000000000));
    numeric_decimal_expect_bits(ScriptVariant_Add(&left, &right), UINT64_C(0));
    left = numeric_decimal_value_bits(NUMERIC_DECIMAL_SMALLEST_BITS);
    right = value_i32(2);
    numeric_decimal_expect_bits(ScriptVariant_Mul(&left, &right), UINT64_C(2));
}

/*
 * Function: numeric_decimal_unary_contract
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Verify truth, unary signs and decimal increment/decrement publication.
 * Parameters: None; the caller selects the floating-point environment.
 * Returns: Nothing; exact representations and integer truth results are checked.
 */
static void numeric_decimal_unary_contract(void)
{
    static const uint64_t finite_values[] =
    {
        UINT64_C(0), NUMERIC_DECIMAL_SIGN_BIT, NUMERIC_DECIMAL_SMALLEST_BITS,
        NUMERIC_DECIMAL_SIGN_BIT | NUMERIC_DECIMAL_SMALLEST_BITS,
        UINT64_C(0x000fffffffffffff), UINT64_C(0x0010000000000000),
        NUMERIC_DECIMAL_HALF_BITS, NUMERIC_DECIMAL_MAXIMUM_BITS
    };
    size_t value_index;
    ScriptVariant value;

    /* Truth depends on stored magnitude, including values hardware treats as zero. */
    for(value_index = 0; value_index < sizeof(finite_values) / sizeof(finite_values[0]); ++value_index)
    {
        const uint64_t bits = finite_values[value_index];
        value = numeric_decimal_value_bits(bits);
        /* Native callers may request the decimal in the variant's own storage. */
        CHECK(ScriptVariant_DecimalValue(&value, &value.dblVal) == S_OK);
        numeric_decimal_expect_bits(&value, bits);
        CHECK(ScriptVariant_IsTrue(&value) == ((bits & NUMERIC_DECIMAL_MAGNITUDE_BITS) != 0));
        ScriptVariant_Pos(&value);
        numeric_decimal_expect_bits(&value, bits);
        ScriptVariant_Neg(&value);
        numeric_decimal_expect_bits(&value, bits ^ NUMERIC_DECIMAL_SIGN_BIT);
        ScriptVariant_Boolean_Not(&value);
        expect_value(&value, value_i32((bits & NUMERIC_DECIMAL_MAGNITUDE_BITS) == 0));
    }

    /* Prefix and postfix updates share the same rounding as ordinary addition. */
    value = numeric_decimal_value_bits(UINT64_C(0x4340000000000000));
    ScriptVariant_Inc_Op(&value);
    numeric_decimal_expect_bits(&value, UINT64_C(0x4340000000000000));
    numeric_decimal_expect_bits(ScriptVariant_Dec_Op2(&value), UINT64_C(0x4340000000000000));
    numeric_decimal_expect_bits(&value, UINT64_C(0x433fffffffffffff));
    value = numeric_decimal_value_bits(UINT64_C(0x4340000000000001));
    numeric_decimal_expect_bits(ScriptVariant_Inc_Op2(&value), UINT64_C(0x4340000000000001));
    numeric_decimal_expect_bits(&value, UINT64_C(0x4340000000000002));
    ScriptVariant_Dec_Op(&value);
    numeric_decimal_expect_bits(&value, UINT64_C(0x4340000000000002));
}

/*
 * Function: numeric_decimal_comparison_contract
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Verify all comparisons, including subnormals and unordered NaNs.
 * Parameters: None; the caller selects the floating-point environment.
 * Returns: Nothing; comparisons must return legacy integer Boolean values.
 */
static void numeric_decimal_comparison_contract(void)
{
    static const struct
    {
        uint64_t left_bits;
        uint64_t right_bits;
        int order;
    } cases[] =
    {
        {UINT64_C(1), UINT64_C(0), 1},
        {UINT64_C(0x8000000000000001), UINT64_C(0), -1},
        {UINT64_C(1), UINT64_C(0x8000000000000001), 1},
        {UINT64_C(0x8000000000000000), UINT64_C(0), 0},
        {UINT64_C(0x7ff0000000000000), NUMERIC_DECIMAL_MAXIMUM_BITS, 1},
        {UINT64_C(0xfff0000000000000), UINT64_C(0xffefffffffffffff), -1},
        {UINT64_C(0x7ff0000000000000), UINT64_C(0x7ff0000000000000), 0},
        {UINT64_C(0x7ff8000000000001), NUMERIC_DECIMAL_ONE_BITS, NUMERIC_DECIMAL_UNORDERED},
        {UINT64_C(0x7ff0000000000001), UINT64_C(0), NUMERIC_DECIMAL_UNORDERED},
        {NUMERIC_DECIMAL_ONE_BITS, UINT64_C(0xfff0000000000001), NUMERIC_DECIMAL_UNORDERED}
    };
    size_t case_index;
    ScriptVariant left, right;

    /* NaNs stay unordered without raising hardware invalid-operation flags. */
    for(case_index = 0; case_index < sizeof(cases) / sizeof(cases[0]); ++case_index)
    {
        const int order = cases[case_index].order;
        const int ordered = order != NUMERIC_DECIMAL_UNORDERED;
        left = numeric_decimal_value_bits(cases[case_index].left_bits);
        right = numeric_decimal_value_bits(cases[case_index].right_bits);
        expect_value(ScriptVariant_Eq(&left, &right), value_i32(ordered && order == 0));
        expect_value(ScriptVariant_Ne(&left, &right), value_i32(!ordered || order != 0));
        expect_value(ScriptVariant_Lt(&left, &right), value_i32(ordered && order < 0));
        expect_value(ScriptVariant_Le(&left, &right), value_i32(ordered && order <= 0));
        expect_value(ScriptVariant_Gt(&left, &right), value_i32(ordered && order > 0));
        expect_value(ScriptVariant_Ge(&left, &right), value_i32(ordered && order >= 0));
        CHECK(ScriptVariant_IsTrue(&left) ==
            ((cases[case_index].left_bits & NUMERIC_DECIMAL_MAGNITUDE_BITS) != 0));
        CHECK(ScriptVariant_IsTrue(&right) ==
            ((cases[case_index].right_bits & NUMERIC_DECIMAL_MAGNITUDE_BITS) != 0));
    }

    /* Decimal participation intentionally retains the documented rounded promotion. */
    left = value_i64(INT64_C(9007199254740993));
    right = numeric_decimal_value_bits(UINT64_C(0x4340000000000000));
    expect_value(ScriptVariant_Eq(&left, &right), value_i32(1));
    expect_value(ScriptVariant_Lt(&left, &right), value_i32(0));
    expect_value(ScriptVariant_Gt(&left, &right), value_i32(0));
}

/*
 * Function: numeric_decimal_compiled_contract
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Run parser-produced bytecode twice while retaining compiled operands.
 * Parameters: None; the caller selects the floating-point environment.
 * Returns: Nothing; each execution must reproduce the complete expected trace.
 */
static void numeric_decimal_compiled_contract(void)
{
    static const struct
    {
        const char *source;
        uint64_t bits[12];
        unsigned integer_mask;
    } programs[] =
    {
        {
            "void main() { void unit = 1.0; "
            "void halfway = 0.00000000000000011102230246251565404236316680908203125; "
            "void tiny = 5e-324; observe(unit + halfway, 1.0000000000000002 + halfway, "
            "1.0 / 3.0, tiny + tiny, tiny * 2.0, 2.2250738585072014e-308 / 2.0, "
            "tiny / 2.0, 1.5e-323 / 2.0, -tiny / 2.0, -0.0 + -0.0, "
            "9007199254740993L + 1.0, 18446744073709551615u - 18446744073709551616.0); }",
            {
                UINT64_C(0x3ff0000000000000), UINT64_C(0x3ff0000000000002),
                UINT64_C(0x3fd5555555555555), UINT64_C(2), UINT64_C(2),
                UINT64_C(0x0008000000000000), UINT64_C(0), UINT64_C(2),
                NUMERIC_DECIMAL_SIGN_BIT, NUMERIC_DECIMAL_SIGN_BIT,
                UINT64_C(0x4340000000000000), UINT64_C(0)
            },
            0
        },
        {
            "void main() { void value = 1.0; "
            "void halfway = 0.00000000000000011102230246251565404236316680908203125; "
            "value += halfway; observe(value); value = 1.0000000000000002; "
            "value += halfway; observe(value); value = 2.2250738585072014e-308; "
            "value *= 0.5; observe(value); value = 1.5e-323; value /= 2.0; observe(value); "
            "value = 2.2250738585072014e-308; value -= 2.225073858507201e-308; observe(value); "
            "value = 0.5; observe(value++); observe(value); observe(--value); "
            "value = 9007199254740994.0; observe(++value); value = 5e-324; "
            "value += value; observe(value); value /= value; observe(value); "
            "value = -0.0; value *= 2.0; observe(value); }",
            {
                UINT64_C(0x3ff0000000000000), UINT64_C(0x3ff0000000000002),
                UINT64_C(0x0008000000000000), UINT64_C(2), UINT64_C(1),
                NUMERIC_DECIMAL_HALF_BITS, UINT64_C(0x3ff8000000000000),
                NUMERIC_DECIMAL_HALF_BITS, UINT64_C(0x4340000000000002),
                UINT64_C(2), NUMERIC_DECIMAL_ONE_BITS, NUMERIC_DECIMAL_SIGN_BIT
            },
            0
        },
        {
            "void main() { void tiny = 5e-324; void negative_tiny = -tiny; void selected = 0; "
            "if(tiny) { selected = 7; } else { selected = 9; } "
            "observe(selected, tiny > 0.0, negative_tiny < 0.0, -0.0 == 0.0, "
            "tiny && 1, !tiny, !-0.0, +tiny, -tiny, - -0.0, "
            "9007199254740993L == 9007199254740992.0, 0.0 || tiny); }",
            {
                UINT64_C(7), UINT64_C(1), UINT64_C(1), UINT64_C(1), UINT64_C(1),
                UINT64_C(0), UINT64_C(1), UINT64_C(1),
                UINT64_C(0x8000000000000001), UINT64_C(0), UINT64_C(1), UINT64_C(1)
            },
            /* The three unary-sign answers retain decimal type. */
            (1U << 0) | (1U << 1) | (1U << 2) | (1U << 3) | (1U << 4) |
            (1U << 5) | (1U << 6) | (1U << 10) | (1U << 11)
        }
    };
    size_t program_index, answer_index;
    unsigned execution;

    /* Reusing each compiled program catches mutated constants and temporary slots. */
    for(program_index = 0; program_index < sizeof(programs) / sizeof(programs[0]); ++program_index)
    {
        const size_t answer_count = sizeof(programs[program_index].bits) /
            sizeof(programs[program_index].bits[0]);
        CHECK(observed == 0);
        run_script_times(programs[program_index].source, NUMERIC_DECIMAL_PROGRAM_RUNS);
        CHECK(observed == NUMERIC_DECIMAL_PROGRAM_RUNS * answer_count);
        for(execution = 0; execution < NUMERIC_DECIMAL_PROGRAM_RUNS; ++execution)
        {
            for(answer_index = 0; answer_index < answer_count; ++answer_index)
            {
                const ScriptVariant *actual = &observations[execution * answer_count + answer_index];
                const uint64_t expected = programs[program_index].bits[answer_index];
                if(programs[program_index].integer_mask & (1U << answer_index))
                {
                    expect_value(actual, value_i32((int32_t)expected));
                }
                else
                {
                    numeric_decimal_expect_bits(actual, expected);
                }
            }
        }
        clear_observations();
    }
}

/*
 * Function: numeric_decimal_arithmetic_contract
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Prove script decimal results do not depend on host FP control state.
 * Parameters: None; the caller's complete environment is saved and restored.
 * Returns: Nothing; every rounding mode and supported flush mode is verified.
 */
static void numeric_decimal_arithmetic_contract(void)
{
    static const int rounding_modes[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
    fenv_t saved_environment;
    size_t mode_index;
    unsigned flush_index, flag_index;
    unsigned flush_mode_count = 1;
#if defined(__SSE2__)
    const unsigned saved_mxcsr = _mm_getcsr();
    flush_mode_count = 2;
#endif

    /* Disable traps only in this fixture; keep a full copy for the caller. */
    CHECK(feholdexcept(&saved_environment) == 0);
    for(mode_index = 0; mode_index < sizeof(rounding_modes) / sizeof(rounding_modes[0]); ++mode_index)
    {
        CHECK(fesetround(rounding_modes[mode_index]) == 0);
        for(flush_index = 0; flush_index < flush_mode_count; ++flush_index)
        {
#if defined(__SSE2__)
            unsigned configured_mxcsr = _mm_getcsr() &
                ~(NUMERIC_DECIMAL_MXCSR_DAZ | NUMERIC_DECIMAL_MXCSR_FTZ);
            if(flush_index)
            {
                configured_mxcsr |= NUMERIC_DECIMAL_MXCSR_DAZ | NUMERIC_DECIMAL_MXCSR_FTZ;
            }
            _mm_setcsr(configured_mxcsr);
#endif
            /* Check both a clean status word and pre-existing sticky exception flags. */
            for(flag_index = 0; flag_index < 2; ++flag_index)
            {
                int expected_flags;
#if defined(__SSE2__)
                unsigned expected_mxcsr;
#endif
                CHECK(feclearexcept(FE_ALL_EXCEPT) == 0);
                if(flag_index)
                {
                    CHECK(feraiseexcept(FE_INEXACT | FE_UNDERFLOW) == 0);
                }
                expected_flags = fetestexcept(FE_ALL_EXCEPT);
#if defined(__SSE2__)
                expected_mxcsr = _mm_getcsr();
#endif
                numeric_decimal_binary_contract();
                numeric_decimal_unary_contract();
                numeric_decimal_comparison_contract();
                numeric_decimal_compiled_contract();
                CHECK(fegetround() == rounding_modes[mode_index]);
                CHECK(fetestexcept(FE_ALL_EXCEPT) == expected_flags);
#if defined(__SSE2__)
                CHECK(_mm_getcsr() == expected_mxcsr);
#endif
            }

            /* Rejection remains atomic even when tiny operands would flush on the host. */
            fatal_binary("decimal exact overflow with a subnormal addend", "+", ScriptVariant_Add,
                numeric_decimal_value_bits(NUMERIC_DECIMAL_MAXIMUM_BITS),
                numeric_decimal_value_bits(NUMERIC_DECIMAL_SMALLEST_BITS));
            fatal_binary("decimal division by negative zero", "/", ScriptVariant_Div,
                numeric_decimal_value_bits(NUMERIC_DECIMAL_SMALLEST_BITS),
                numeric_decimal_value_bits(NUMERIC_DECIMAL_SIGN_BIT));
        }
    }

    /* Restore exception flags, rounding and platform flush controls exactly. */
    CHECK(fesetenv(&saved_environment) == 0);
#if defined(__SSE2__)
    _mm_setcsr(saved_mxcsr);
#endif
}
