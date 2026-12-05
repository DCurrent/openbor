/*
 * Damon V. Caskey
 * 2026-12-05
 * Independent real width conversion contract, including rejection atomicity,
 * direct integer rounding and explicit finite-only clamping.
 */
#include "RealConversion.h"
#include <assert.h>
#include <errno.h>
#include <fenv.h>
#include <inttypes.h>
#include <stdio.h>

static unsigned checks;
#define CHECK(x) do { ++checks; assert(x); } while(0)
#define GUARD32 UINT32_C(0xdeadbeef)
#define GUARD64 UINT64_C(0xdeadbeefcafef00d)

static void check_double(uint64_t source, int clamp,
    ScriptConversionStatus expected, uint32_t expected_bits)
{
    uint32_t bits = GUARD32;
    CHECK(ScriptReal_DoubleToFloatBits(source, clamp, NULL) == expected);
    CHECK(ScriptReal_DoubleToFloatBits(source, clamp, &bits) == expected);
    CHECK(bits == (ScriptConversion_IsAccepted(expected) ? expected_bits : GUARD32));
}

static void check_integer(uint64_t source, int negative,
    uint32_t single, uint64_t wide, int exact_single, int exact_wide)
{
    uint32_t bits32 = GUARD32;
    uint64_t bits64 = GUARD64;
    ScriptConversionStatus status32 = exact_single ? CONVERSION_EXACT : CONVERSION_ROUNDED;
    ScriptConversionStatus status64 = exact_wide ? CONVERSION_EXACT : CONVERSION_ROUNDED;
    CHECK(ScriptReal_IntegerToFloat(source, negative, NULL) == status32);
    CHECK(ScriptReal_IntegerToDouble(source, negative, NULL) == status64);
    CHECK(ScriptReal_IntegerToFloat(source, negative, &bits32) == status32);
    CHECK(ScriptReal_IntegerToDouble(source, negative, &bits64) == status64);
    CHECK(bits32 == single);
    CHECK(bits64 == wide);
}

static void check_cases(void)
{
    static const uint64_t invalid[] = {
        UINT64_C(0x7ff0000000000000), UINT64_C(0xfff0000000000000),
        UINT64_C(0x7ff0000000000001), UINT64_C(0xfff8000000000000)
    };
    uint32_t random = UINT32_C(0x1215cafe);
    unsigned i;
    check_double(0, 0, CONVERSION_EXACT, 0);
    check_double(UINT64_C(0x8000000000000000), 0, CONVERSION_EXACT, UINT32_C(0x80000000));
    check_double(UINT64_C(0x3ff4000000000000), 0, CONVERSION_EXACT, UINT32_C(0x3fa00000));
    check_double(UINT64_C(0x3ff0000010000000), 0, CONVERSION_ROUNDED, UINT32_C(0x3f800000));
    check_double(UINT64_C(0x3ff0000010000001), 0, CONVERSION_ROUNDED, UINT32_C(0x3f800001));
    check_double(UINT64_C(0x3ff0000030000000), 0, CONVERSION_ROUNDED, UINT32_C(0x3f800002));
    check_double(UINT64_C(0x36a0000000000000), 0, CONVERSION_EXACT, 1);
    check_double(UINT64_C(0xb690000000000000), 0, CONVERSION_ROUNDED, UINT32_C(0x80000000));
    check_double(UINT64_C(0x3690000000000001), 1, CONVERSION_ROUNDED, 1);
    check_double(UINT64_C(0x47efffffe0000000), 0, CONVERSION_EXACT, UINT32_C(0x7f7fffff));
    check_double(UINT64_C(0x47efffffe0000001), 0, CONVERSION_REJECTED_RANGE, 0);
    check_double(UINT64_C(0x47efffffe0000001), 1, CONVERSION_CLAMPED, UINT32_C(0x7f7fffff));
    check_double(UINT64_C(0xffefffffffffffff), 0, CONVERSION_REJECTED_RANGE, 0);
    check_double(UINT64_C(0xffefffffffffffff), 1, CONVERSION_CLAMPED, UINT32_C(0xff7fffff));
    for(i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
    {
        uint64_t output = GUARD64;
        check_double(invalid[i], 0, CONVERSION_REJECTED_NONFINITE, 0);
        check_double(invalid[i], 1, CONVERSION_REJECTED_NONFINITE, 0);
        CHECK(ScriptReal_ValidateDoubleBits(invalid[i], &output) == CONVERSION_REJECTED_NONFINITE);
        CHECK(output == GUARD64);
    }
    check_integer(0, 1, 0, 0, 1, 1);
    check_integer(1, 1, UINT32_C(0xbf800000), UINT64_C(0xbff0000000000000), 1, 1);
    check_integer(UINT64_C(16777217), 0, UINT32_C(0x4b800000), UINT64_C(0x4170000010000000), 0, 1);
    check_integer(UINT64_C(0x8000008000000000), 0, UINT32_C(0x5f000000), UINT64_C(0x43e0000010000000), 0, 1);
    check_integer(UINT64_C(0x8000008000000001), 0, UINT32_C(0x5f000001), UINT64_C(0x43e0000010000000), 0, 0);
    check_integer(UINT64_C(0x8000000000000000), 1, UINT32_C(0xdf000000), UINT64_C(0xc3e0000000000000), 1, 1);
    check_integer(UINT64_MAX, 0, UINT32_C(0x5f800000), UINT64_C(0x43f0000000000000), 0, 0);
    /* Sample the entire float encoding space, including signs and special
     * exponents. Every finite value must widen and narrow exactly. */
    for(i = 0; i < 65536; ++i)
    {
        uint32_t single = GUARD32;
        uint64_t wide = GUARD64;
        ScriptConversionStatus expected;
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        expected = (random & UINT32_C(0x7f800000)) == UINT32_C(0x7f800000) ?
            CONVERSION_REJECTED_NONFINITE : CONVERSION_EXACT;
        CHECK(ScriptReal_ValidateFloatBits(random, NULL) == expected);
        CHECK(ScriptReal_ValidateFloatBits(random, &single) == expected);
        CHECK(single == (expected == CONVERSION_EXACT ? random : GUARD32));
        CHECK(ScriptReal_FloatToDoubleBits(random, NULL) == expected);
        CHECK(ScriptReal_FloatToDoubleBits(random, &wide) == expected);
        if(expected == CONVERSION_EXACT)
        {
            CHECK(ScriptReal_ValidateDoubleBits(wide, NULL) == CONVERSION_EXACT);
            check_double(wide, 0, CONVERSION_EXACT, random);
        }
        else
        {
            CHECK(wide == GUARD64);
        }
    }
}

int main(void)
{
    static const int modes[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
    unsigned i;
    fenv_t original;
    CHECK(fegetenv(&original) == 0);
    for(i = 0; i < sizeof(modes) / sizeof(modes[0]); ++i)
    {
        int exceptions;
        CHECK(fesetround(modes[i]) == 0);
        CHECK(feclearexcept(FE_ALL_EXCEPT) == 0);
        CHECK(feraiseexcept(FE_INEXACT) == 0);
        exceptions = fetestexcept(FE_ALL_EXCEPT);
        errno = EDOM;
        check_cases();
        CHECK(errno == EDOM);
        CHECK(fegetround() == modes[i]);
        CHECK(fetestexcept(FE_ALL_EXCEPT) == exceptions);
    }
    CHECK(fesetenv(&original) == 0);
    printf("Real conversion contract passed (%u checks, %zu environments).\n", checks, sizeof(modes) / sizeof(modes[0]));
    return 0;
}
