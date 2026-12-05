/*
 * Damon V. Caskey
 * 2026-12-05
 * Portable binary32 conformance cases. Exact expected encodings were derived
 * from integer/rational arithmetic, not the host's float operations.
 */
#include "ScriptFloat.h"
#include "NumericText.h"

#include <assert.h>
#include <fenv.h>
#include <stdio.h>
#include <string.h>

#define GUARD UINT32_C(0xa5a5a5a5)
#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

static unsigned long checks;

#define CHECK(expression) do { assert(expression); ++checks; } while(0)

static uint32_t float_bits(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static float float_value(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static const struct
{
    uint32_t left, right;
    char operation;
    ScriptDecimalStatus status;
    uint32_t result;
} operators[] =
{
    {0x3f800000U, 0x33800000U, '+', SCRIPT_DECIMAL_OK, 0x3f800000U},
    {0x3f800001U, 0x33800000U, '+', SCRIPT_DECIMAL_OK, 0x3f800002U},
    {0x3f800000U, 0x33000000U, '-', SCRIPT_DECIMAL_OK, 0x3f800000U},
    {0x3f800000U, 0x33000001U, '-', SCRIPT_DECIMAL_OK, 0x3f7fffffU},
    {0x3f800000U, 0x3f7fffffU, '-', SCRIPT_DECIMAL_OK, 0x33800000U},
    {0x3f7fffffU, 0x3f800000U, '-', SCRIPT_DECIMAL_OK, 0xb3800000U},
    {0x7f7fffffU, 0x00000001U, '+', SCRIPT_DECIMAL_OVERFLOW, 0x00000000U},
    {0xff7fffffU, 0x80000001U, '+', SCRIPT_DECIMAL_OVERFLOW, 0x00000000U},
    {0x7f7fffffU, 0x00000001U, '-', SCRIPT_DECIMAL_OK, 0x7f7fffffU},
    {0x7f7fffffU, 0x3f800001U, '*', SCRIPT_DECIMAL_OVERFLOW, 0x00000000U},
    {0x7f7fffffU, 0x3f7fffffU, '/', SCRIPT_DECIMAL_OVERFLOW, 0x00000000U},
    {0x3f800000U, 0x40400000U, '/', SCRIPT_DECIMAL_OK, 0x3eaaaaabU},
    {0xbf800000U, 0x40400000U, '/', SCRIPT_DECIMAL_OK, 0xbeaaaaabU},
    {0x00000001U, 0x3f000000U, '*', SCRIPT_DECIMAL_OK, 0x00000000U},
    {0x00000003U, 0x3f000000U, '*', SCRIPT_DECIMAL_OK, 0x00000002U},
    {0x80000001U, 0x40000000U, '/', SCRIPT_DECIMAL_OK, 0x80000000U},
    {0x80000003U, 0x40000000U, '/', SCRIPT_DECIMAL_OK, 0x80000002U},
    {0x007fffffU, 0x00000001U, '+', SCRIPT_DECIMAL_OK, 0x00800000U},
    {0x00800000U, 0x00000001U, '-', SCRIPT_DECIMAL_OK, 0x007fffffU},
    {0x00800000U, 0x3f7fffffU, '*', SCRIPT_DECIMAL_OK, 0x00800000U},
    {0x00800000U, 0x3f7ffffeU, '*', SCRIPT_DECIMAL_OK, 0x007fffffU},
    {0x00000000U, 0x80000000U, '+', SCRIPT_DECIMAL_OK, 0x00000000U},
    {0x80000000U, 0x80000000U, '+', SCRIPT_DECIMAL_OK, 0x80000000U},
    {0x80000000U, 0x00000000U, '-', SCRIPT_DECIMAL_OK, 0x80000000U},
    {0x00000000U, 0x80000000U, '*', SCRIPT_DECIMAL_OK, 0x80000000U},
    {0x80000000U, 0x3f800000U, '/', SCRIPT_DECIMAL_OK, 0x80000000U},
    {0x3f800000U, 0x80000000U, '/', SCRIPT_DECIMAL_DIVIDE_BY_ZERO, 0x00000000U},
    {0x7fc00000U, 0x00000000U, '/', SCRIPT_DECIMAL_NONFINITE, 0x00000000U},
    {0x7f800000U, 0x3f800000U, '*', SCRIPT_DECIMAL_NONFINITE, 0x00000000U},
    {0x7f800001U, 0x7fc00000U, '+', SCRIPT_DECIMAL_NONFINITE, 0x00000000U},
    {0x00800001U, 0x807fffffU, '+', SCRIPT_DECIMAL_OK, 0x00000002U},
    {0x12345678U, 0x12345677U, '-', SCRIPT_DECIMAL_OK, 0x06800000U},
    {0x79aaaaaaU, 0x02f12345U, '*', SCRIPT_DECIMAL_OK, 0x3d20c22dU},
    {0x39ae45abU, 0xd1234567U, '/', SCRIPT_DECIMAL_OK, 0xa8089fe0U},
    {0x4abc5678U, 0x4bbbbbbbU, '+', SCRIPT_DECIMAL_OK, 0x4bead159U},
    {0xff7fffffU, 0x7f7fffffU, '+', SCRIPT_DECIMAL_OK, 0x00000000U},
    {0x7f7fffffU, 0x7f7fffffU, '+', SCRIPT_DECIMAL_OVERFLOW, 0x00000000U},
    {0x7f7fffffU, 0x7f7fffffU, '/', SCRIPT_DECIMAL_OK, 0x3f800000U},
    {0x3f7fffffU, 0x3f7fffffU, '*', SCRIPT_DECIMAL_OK, 0x3f7ffffeU},
    {0x3f800001U, 0x3f800001U, '*', SCRIPT_DECIMAL_OK, 0x3f800002U},
    {0x3f800001U, 0x3f800002U, '/', SCRIPT_DECIMAL_OK, 0x3f7ffffeU},
    {0x3f800000U, 0x3f800001U, '/', SCRIPT_DECIMAL_OK, 0x3f7ffffeU}
};

static const struct
{
    uint64_t magnitude;
    uint32_t result;
    int exact;
} integers[] =
{
    {UINT64_C(0), 0x00000000U, 1},
    {UINT64_C(1), 0x3f800000U, 1},
    {UINT64_C(16777215), 0x4b7fffffU, 1},
    {UINT64_C(16777216), 0x4b800000U, 1},
    {UINT64_C(16777217), 0x4b800000U, 0},
    {UINT64_C(16777219), 0x4b800002U, 0},
    {UINT64_C(18014399583223808), 0x5a800000U, 0},
    {UINT64_C(18014399583223809), 0x5a800001U, 0},
    {UINT64_C(9223372036854775808), 0x5f000000U, 1},
    {UINT64_MAX, 0x5f800000U, 0}
};

static const struct
{
    const char *text;
    ScriptConversionStatus status;
    uint32_t result;
} parses[] =
{
    {"-0", CONVERSION_EXACT, 0x80000000U},
    {"1.25", CONVERSION_EXACT, 0x3fa00000U},
    {"0.1", CONVERSION_ROUNDED, 0x3dcccccdU},
    {"1.000000059604644775390625", CONVERSION_ROUNDED, 0x3f800000U},
    {"1.0000000596046447753906250000000001", CONVERSION_ROUNDED, 0x3f800001U},
    {"0x1.000001p0", CONVERSION_ROUNDED, 0x3f800000U},
    {"0x1.00000100000001p0", CONVERSION_ROUNDED, 0x3f800001U},
    {"0x1.000003p0", CONVERSION_ROUNDED, 0x3f800002U},
    {"0x1p-149", CONVERSION_EXACT, 0x00000001U},
    {"0x1p-150", CONVERSION_REJECTED_RANGE, 0},
    {"-0x1.0000001p-150", CONVERSION_ROUNDED, 0x80000001U},
    {"0x1.fffffcp-127", CONVERSION_EXACT, 0x007fffffU},
    {"0x1.fffffep-127", CONVERSION_ROUNDED, 0x00800000U},
    {"0x1.fffffep127", CONVERSION_EXACT, 0x7f7fffffU},
    {"3.4028235e38", CONVERSION_ROUNDED, 0x7f7fffffU},
    {"0x1.ffffffp127", CONVERSION_REJECTED_RANGE, 0},
    {"-1e-200", CONVERSION_REJECTED_RANGE, 0},
    {"1e10000", CONVERSION_REJECTED_RANGE, 0},
    {"nan", CONVERSION_REJECTED_NONFINITE, 0},
    {"-inf", CONVERSION_REJECTED_NONFINITE, 0},
    {"1e-", CONVERSION_REJECTED_FORMAT, 0},
    {"1.25f", CONVERSION_REJECTED_FORMAT, 0},
    {"1.2 garbage", CONVERSION_REJECTED_FORMAT, 0}
};

static const struct
{
    uint32_t bits;
    const char *text;
    ScriptConversionStatus status;
} formats[] =
{
    {0x00000000U, "0", CONVERSION_EXACT},
    {0x80000000U, "-0", CONVERSION_EXACT},
    {0x3fa00000U, "1.25", CONVERSION_EXACT},
    {0x3dcccccdU, "0.1", CONVERSION_ROUNDED},
    {0x3f800001U, "1.0000001", CONVERSION_ROUNDED},
    {0x00000001U, "1e-45", CONVERSION_ROUNDED},
    {0x80000001U, "-1e-45", CONVERSION_ROUNDED},
    {0x00800000U, "1.1754944e-38", CONVERSION_ROUNDED},
    {0x7f7fffffU, "3.4028235e+38", CONVERSION_ROUNDED}
};

static void test_operators(void)
{
    size_t i;
    uint32_t result = GUARD;
    for(i = 0; i < COUNT(operators); ++i)
    {
        result = GUARD;
        CHECK(ScriptFloat_Calculate(operators[i].left, operators[i].right,
              operators[i].operation, &result) == operators[i].status);
        CHECK(result == (operators[i].status == SCRIPT_DECIMAL_OK ? operators[i].result : GUARD));
    }
    CHECK(ScriptFloat_Calculate(0, 0, '+', NULL) == SCRIPT_DECIMAL_INVALID_ARGUMENT);
    result = GUARD;
    CHECK(ScriptFloat_Calculate(0, 0, '%', &result) == SCRIPT_DECIMAL_INVALID_ARGUMENT);
    CHECK(result == GUARD);
    CHECK(ScriptFloat_Compare(0, SCRIPT_FLOAT_SIGN_MASK) == SCRIPT_DECIMAL_EQUAL);
    CHECK(ScriptFloat_Compare(0x7f800001U, 0) == SCRIPT_DECIMAL_UNORDERED);
    CHECK(ScriptFloat_Compare(0xff800000U, 0xff7fffffU) == SCRIPT_DECIMAL_LESS);
    CHECK(ScriptFloat_Compare(0xff7fffffU, 0xff800000U) == SCRIPT_DECIMAL_GREATER);
    CHECK(ScriptFloat_Compare(0x00000001U, 0) == SCRIPT_DECIMAL_GREATER);
    CHECK(ScriptFloat_IsFinite(0x7f7fffffU));
    CHECK(!ScriptFloat_IsFinite(0x7f800000U));
    CHECK(!ScriptFloat_IsFinite(0xff800001U));
}

static void test_integers(void)
{
    size_t i;
    for(i = 0; i < COUNT(integers); ++i)
    {
        int exact = -1;
        CHECK(ScriptFloat_FromInteger(integers[i].magnitude, 0, &exact) == integers[i].result);
        CHECK(exact == integers[i].exact);
        CHECK(ScriptFloat_FromInteger(integers[i].magnitude, 1, NULL) ==
              (integers[i].result | (integers[i].magnitude ? SCRIPT_FLOAT_SIGN_MASK : 0)));
    }
}

static void test_text(void)
{
    size_t i;
    char text[SCRIPT_NUMERIC_FORMAT_BUFFER_LENGTH];
    char tail[1024];
    float value;
    ScriptConversionInfo info;
    for(i = 0; i < COUNT(parses); ++i)
    {
        value = float_value(GUARD);
        CHECK(ScriptNumeric_ParseFloat(parses[i].text, strlen(parses[i].text), &value, &info) == parses[i].status);
        CHECK(info.status == parses[i].status);
        CHECK(float_bits(value) == (ScriptConversion_IsAccepted(info.status) ? parses[i].result : GUARD));
    }
    memset(tail, '0', sizeof(tail));
    memcpy(tail, "1.000000059604644775390625", sizeof("1.000000059604644775390625") - 1);
    tail[sizeof(tail) - 2] = '1';
    tail[sizeof(tail) - 1] = '\0';
    CHECK(ScriptNumeric_ParseFloat(tail, strlen(tail), &value, NULL) == CONVERSION_ROUNDED);
    CHECK(float_bits(value) == 0x3f800001U);
    for(i = 0; i < COUNT(formats); ++i)
    {
        size_t length = 0;
        CHECK(ScriptNumeric_FormatFloat(float_value(formats[i].bits), text, sizeof(text), &length, &info) == formats[i].status);
        CHECK(!strcmp(text, formats[i].text));
        CHECK(length == strlen(formats[i].text));
        CHECK(ScriptNumeric_ParseFloat(text, length, &value, NULL) == formats[i].status);
        CHECK(float_bits(value) == formats[i].bits);
    }
    strcpy(text, "unchanged");
    i = 123;
    CHECK(ScriptNumeric_FormatFloat(1.25f, text, 4, &i, NULL) == CONVERSION_REJECTED_RANGE);
    CHECK(!strcmp(text, "unchanged") && i == 123);
    CHECK(ScriptNumeric_FormatFloat(float_value(0x7f800000U), text, sizeof(text), &i, NULL) == CONVERSION_REJECTED_NONFINITE);
    CHECK(!strcmp(text, "unchanged") && i == 123);
}

static void test_roundtrip(void)
{
    uint32_t state = UINT32_C(0xdec132);
    unsigned exponent, i;
    for(exponent = 0; exponent < 255; ++exponent)
    {
        for(i = 0; i < 12; ++i)
        {
            char text[SCRIPT_NUMERIC_FORMAT_BUFFER_LENGTH];
            size_t length;
            float result;
            uint32_t bits;
            ScriptConversionStatus status;
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            bits = (state & (SCRIPT_FLOAT_SIGN_MASK | SCRIPT_FLOAT_FRACTION_MASK)) | (exponent << 23);
            status = ScriptNumeric_FormatFloat(float_value(bits), text, sizeof(text), &length, NULL);
            CHECK(ScriptConversion_IsAccepted(status));
            CHECK(ScriptNumeric_ParseFloat(text, length, &result, NULL) == status);
            CHECK(float_bits(result) == bits);
        }
    }
}

int main(void)
{
    const int modes[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    fenv_t original;
    size_t i;
    CHECK(fegetenv(&original) == 0);
    for(i = 0; i < COUNT(modes); ++i)
    {
        int exceptions;
        CHECK(fesetround(modes[i]) == 0);
        CHECK(feclearexcept(FE_ALL_EXCEPT) == 0);
        CHECK(feraiseexcept(FE_INEXACT | FE_INVALID) == 0);
        exceptions = fetestexcept(FE_ALL_EXCEPT);
        test_operators();
        test_integers();
        test_text();
        test_roundtrip();
        CHECK(fegetround() == modes[i]);
        CHECK(fetestexcept(FE_ALL_EXCEPT) == exceptions);
    }
    CHECK(fesetenv(&original) == 0);
    printf("Script float conformance: %lu checks passed\n", checks);
    return 0;
}
