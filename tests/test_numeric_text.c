/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c) OpenBOR Team
 */

/*
 * Damon V. Caskey
 * 2026-12-03
 *
 * Portable conformance test for production numeric parsing and formatting.
 * Expected binary64 bits, strings and conversion categories are fixed data; the host's strtod,
 * printf floating conversion, and floating-point casts are never an oracle.
 * This executable deliberately needs no engine, SDL, process forking, or
 * linker section collection, so the same corpus runs on every desktop build.
 */
#include <fenv.h>
#include <inttypes.h>
#include <locale.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "NumericText.h"

#define ANY_OFFSET (SIZE_MAX - 1)
#define OUTPUT_SENTINEL UINT64_C(0x405edd2f1a9fbe77)

static unsigned failures;
static unsigned cases_checked;
static unsigned format_cases_checked;
static unsigned environments_checked;
static char long_text[SCRIPT_NUMERIC_TEXT_MAX_LENGTH + 2];

#define CHECK(condition, label) do { \
    if(!(condition)) { \
        if(failures < 20) fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, label, #condition); \
        ++failures; \
    } \
} while(0)

static uint64_t numeric_bits(double value)
{
    uint64_t result;
    memcpy(&result, &value, sizeof(result));
    return result;
}

static double numeric_value(uint64_t bits)
{
    double result;
    memcpy(&result, &bits, sizeof(result));
    return result;
}

static void expect_text(const char *label, const char *text, size_t length,
                        ScriptConversionStatus expected, uint64_t expected_bits,
                        size_t expected_offset)
{
    ScriptConversionInfo info;
    ScriptConversionStatus actual;
    uint64_t sentinel = OUTPUT_SENTINEL;
    double output;
    int rounding = fegetround();
    int flags = fetestexcept(FE_ALL_EXCEPT);
    memcpy(&output, &sentinel, sizeof(output));
    memset(&info, 0, sizeof(info));
    actual = ScriptNumeric_ParseDecimal(text, length, &output, &info);
    ++cases_checked;
    CHECK(actual == expected, label);
    CHECK(info.status == actual, label);
    CHECK(info.reason && info.reason[0], label);
    CHECK(fegetround() == rounding, label);
    CHECK(fetestexcept(FE_ALL_EXCEPT) == flags, label);
    if(ScriptConversion_IsAccepted(actual))
    {
        CHECK(numeric_bits(output) == expected_bits, label);
        CHECK(info.offset == SCRIPT_CONVERSION_NO_OFFSET, label);
    }
    else
    {
        CHECK(numeric_bits(output) == OUTPUT_SENTINEL, label);
        CHECK(info.offset == SCRIPT_CONVERSION_NO_OFFSET || info.offset <= length, label);
    }
    if(expected_offset != ANY_OFFSET) CHECK(info.offset == expected_offset, label);
}

static void fixed_vectors(void)
{
    static const struct
    {
        const char *text;
        uint64_t bits;
        ScriptConversionStatus status;
    } accepted[] = {
        {"0", UINT64_C(0), CONVERSION_EXACT},
        {"-0", UINT64_C(0x8000000000000000), CONVERSION_EXACT},
        {"0e999999999999999999999999", UINT64_C(0), CONVERSION_EXACT},
        {"-0.000e-999999999999999999999999", UINT64_C(0x8000000000000000), CONVERSION_EXACT},
        {"1", UINT64_C(0x3ff0000000000000), CONVERSION_EXACT},
        {"1.25", UINT64_C(0x3ff4000000000000), CONVERSION_EXACT},
        {"-1.25", UINT64_C(0xbff4000000000000), CONVERSION_EXACT},
        {".125", UINT64_C(0x3fc0000000000000), CONVERSION_EXACT},
        {" \t\n\r\f\v+1.25 \t\n\r\f\v", UINT64_C(0x3ff4000000000000), CONVERSION_EXACT},
        {"0.1", UINT64_C(0x3fb999999999999a), CONVERSION_ROUNDED},
        {"-0.1", UINT64_C(0xbfb999999999999a), CONVERSION_ROUNDED},
        {"0.0000001", UINT64_C(0x3e7ad7f29abcaf48), CONVERSION_ROUNDED},
        {"1.234567890123456789", UINT64_C(0x3ff3c0ca428c59fb), CONVERSION_ROUNDED},
        {"16777217", UINT64_C(0x4170000010000000), CONVERSION_EXACT},
        {"9007199254740992", UINT64_C(0x4340000000000000), CONVERSION_EXACT},
        {"9007199254740993", UINT64_C(0x4340000000000000), CONVERSION_ROUNDED},
        {"9007199254740995", UINT64_C(0x4340000000000002), CONVERSION_ROUNDED},
        {"-9223372036854775808", UINT64_C(0xc3e0000000000000), CONVERSION_EXACT},
        {"18446744073709551615", UINT64_C(0x43f0000000000000), CONVERSION_ROUNDED},
        {"2.2250738585072014e-308", UINT64_C(0x0010000000000000), CONVERSION_ROUNDED},
        {"4.9406564584124654e-324", UINT64_C(1), CONVERSION_ROUNDED},
        {"5e-324", UINT64_C(1), CONVERSION_ROUNDED},
        {"2.4703282292062328e-324", UINT64_C(1), CONVERSION_ROUNDED},
        {"1.7976931348623157e308", UINT64_C(0x7fefffffffffffff), CONVERSION_ROUNDED},
        {"1.7976931348623158e308", UINT64_C(0x7fefffffffffffff), CONVERSION_ROUNDED},
        {"0x1.8", UINT64_C(0x3ff8000000000000), CONVERSION_EXACT},
        {"0x1e2", UINT64_C(0x407e200000000000), CONVERSION_EXACT},
        {"0x.8p+1", UINT64_C(0x3ff0000000000000), CONVERSION_EXACT},
        {"-0X0P999999999999", UINT64_C(0x8000000000000000), CONVERSION_EXACT},
        {"0x1p-1074", UINT64_C(1), CONVERSION_EXACT},
        {"0x0.fffffffffffffp-1022", UINT64_C(0x000fffffffffffff), CONVERSION_EXACT},
        {"0x1p-1022", UINT64_C(0x0010000000000000), CONVERSION_EXACT},
        {"0x1.0000000000001p-1022", UINT64_C(0x0010000000000001), CONVERSION_EXACT},
        {"0x1.0000000000001p-1075", UINT64_C(1), CONVERSION_ROUNDED},
        {"0x1.fffffffffffffp1023", UINT64_C(0x7fefffffffffffff), CONVERSION_EXACT},
        {"0x1.fffffffffffff7p1023", UINT64_C(0x7fefffffffffffff), CONVERSION_ROUNDED},
        {"0x1.00000000000008p0", UINT64_C(0x3ff0000000000000), CONVERSION_ROUNDED},
        {"0x1.00000000000018p0", UINT64_C(0x3ff0000000000002), CONVERSION_ROUNDED},
        {"1.00000000000000011102230246251565404236316680908203125",
            UINT64_C(0x3ff0000000000000), CONVERSION_ROUNDED},
        {"1.00000000000000011102230246251565404236316680908203124",
            UINT64_C(0x3ff0000000000000), CONVERSION_ROUNDED},
        {"1.00000000000000011102230246251565404236316680908203126",
            UINT64_C(0x3ff0000000000001), CONVERSION_ROUNDED},
        {"1.00000000000000033306690738754696212708950042724609375",
            UINT64_C(0x3ff0000000000002), CONVERSION_ROUNDED}
    };
    static const struct
    {
        const char *text;
        ScriptConversionStatus status;
        size_t offset;
    } rejected[] = {
        {"", CONVERSION_REJECTED_FORMAT, 0},
        {"   ", CONVERSION_REJECTED_FORMAT, 3},
        {"+", CONVERSION_REJECTED_FORMAT, 1},
        {".", CONVERSION_REJECTED_FORMAT, 1},
        {"0x", CONVERSION_REJECTED_FORMAT, 2},
        {"0x.", CONVERSION_REJECTED_FORMAT, 3},
        {"1e", CONVERSION_REJECTED_FORMAT, 2},
        {"1e+", CONVERSION_REJECTED_FORMAT, 3},
        {"0x1p-", CONVERSION_REJECTED_FORMAT, 5},
        {"1.2oops", CONVERSION_REJECTED_FORMAT, 3},
        {"1,25", CONVERSION_REJECTED_FORMAT, 1},
        {"1.2.3", CONVERSION_REJECTED_FORMAT, 3},
        {"1 e2", CONVERSION_REJECTED_FORMAT, 1},
        {"NaN", CONVERSION_REJECTED_NONFINITE, 0},
        {"-infinity", CONVERSION_REJECTED_NONFINITE, 1},
        {"+NaN(payload_1)", CONVERSION_REJECTED_NONFINITE, 1},
        {"NaNx", CONVERSION_REJECTED_FORMAT, 0},
        {"1e400", CONVERSION_REJECTED_RANGE, ANY_OFFSET},
        {"1e-400", CONVERSION_REJECTED_RANGE, ANY_OFFSET},
        {"1e999999999999999999999999", CONVERSION_REJECTED_RANGE, ANY_OFFSET},
        {"1e-999999999999999999999999", CONVERSION_REJECTED_RANGE, ANY_OFFSET},
        {"2.4703282292062327e-324", CONVERSION_REJECTED_RANGE, ANY_OFFSET},
        {"1.7976931348623159e308", CONVERSION_REJECTED_RANGE, ANY_OFFSET},
        {"0x1p-1075", CONVERSION_REJECTED_RANGE, ANY_OFFSET},
        {"0x1.fffffffffffff8p1023", CONVERSION_REJECTED_RANGE, ANY_OFFSET}
    };
    static const char unterminated[] = {'1', '.', '2', '5'};
    static const char embedded_nul[] = {'1', '\0', '.', '2'};
    static const char non_ascii[] = {'1', (char)0xff};
    size_t i;
    for(i = 0; i < sizeof(accepted) / sizeof(accepted[0]); ++i)
        expect_text(accepted[i].text, accepted[i].text, strlen(accepted[i].text),
                    accepted[i].status, accepted[i].bits, SCRIPT_CONVERSION_NO_OFFSET);
    for(i = 0; i < sizeof(rejected) / sizeof(rejected[0]); ++i)
        expect_text(rejected[i].text, rejected[i].text, strlen(rejected[i].text),
                    rejected[i].status, 0, rejected[i].offset);
    expect_text("unterminated bounded input", unterminated, sizeof(unterminated),
                CONVERSION_EXACT, UINT64_C(0x3ff4000000000000), SCRIPT_CONVERSION_NO_OFFSET);
    expect_text("embedded NUL", embedded_nul, sizeof(embedded_nul), CONVERSION_REJECTED_FORMAT, 0, 1);
    expect_text("non-ASCII byte", non_ascii, sizeof(non_ascii), CONVERSION_REJECTED_FORMAT, 0, 1);
}

static void long_vectors(void)
{
    static const char midpoint[] = "1.00000000000000011102230246251565404236316680908203125";
    size_t prefix = sizeof(midpoint) - 1;
    size_t length = SCRIPT_NUMERIC_TEXT_MAX_LENGTH;
    size_t zero_count = 65000;
    int suffix;

    memcpy(long_text, midpoint, prefix);
    memset(long_text + prefix, '0', length - prefix);
    expect_text("maximum-length exact midpoint", long_text, length, CONVERSION_ROUNDED,
                UINT64_C(0x3ff0000000000000), SCRIPT_CONVERSION_NO_OFFSET);
    long_text[length - 1] = '1';
    expect_text("maximum-length sticky digit above midpoint", long_text, length, CONVERSION_ROUNDED,
                UINT64_C(0x3ff0000000000001), SCRIPT_CONVERSION_NO_OFFSET);
    memmove(long_text + 1, long_text, length - 1);
    long_text[0] = '-';
    long_text[length - 1] = '1';
    expect_text("negative distant sticky digit", long_text, length, CONVERSION_ROUNDED,
                UINT64_C(0xbff0000000000001), SCRIPT_CONVERSION_NO_OFFSET);

    memset(long_text, '0', length);
    expect_text("maximum-length zero", long_text, length, CONVERSION_EXACT,
                UINT64_C(0), SCRIPT_CONVERSION_NO_OFFSET);
    long_text[0] = '-';
    expect_text("maximum-length negative zero", long_text, length, CONVERSION_EXACT,
                UINT64_C(0x8000000000000000), SCRIPT_CONVERSION_NO_OFFSET);
    long_text[0] = '0';
    long_text[length - 1] = '#';
    expect_text("invalid final byte after maximum digit prefix", long_text, length,
                CONVERSION_REJECTED_FORMAT, 0, length - 1);
    expect_text("length beyond script policy", long_text, length + 1,
                CONVERSION_REJECTED_FORMAT, 0, SCRIPT_NUMERIC_TEXT_MAX_LENGTH);

    long_text[0] = '1';
    memset(long_text + 1, '0', zero_count);
    suffix = snprintf(long_text + zero_count + 1, sizeof(long_text) - zero_count - 1,
                       "e-%u", (unsigned)zero_count);
    CHECK(suffix > 0 && (size_t)suffix < sizeof(long_text) - zero_count - 1,
          "long exponent construction");
    expect_text("large coefficient with cancelling exponent", long_text,
                zero_count + 1 + (size_t)suffix, CONVERSION_EXACT,
                UINT64_C(0x3ff0000000000000), SCRIPT_CONVERSION_NO_OFFSET);

    memcpy(long_text, "0x1.00000000000008", 18);
    memset(long_text + 18, '0', 1200);
    memcpy(long_text + 1218, "1p0", 3);
    expect_text("hexadecimal distant sticky digit", long_text, 1221, CONVERSION_ROUNDED,
                UINT64_C(0x3ff0000000000001), SCRIPT_CONVERSION_NO_OFFSET);
}

static void malformed_tail_vectors(void)
{
    uint32_t state = UINT32_C(20261203);
    unsigned i;
    for(i = 0; i < 256; ++i)
    {
        size_t j, length = 3 + (i * 37U) % 1800U;
        long_text[0] = '1';
        long_text[1] = '.';
        for(j = 2; j + 1 < length; ++j)
        {
            state = state * UINT32_C(1664525) + UINT32_C(1013904223);
            long_text[j] = (char)('0' + state % 10);
        }
        long_text[length - 1] = '#';
        expect_text("deterministic malformed tail corpus", long_text, length,
                    CONVERSION_REJECTED_FORMAT, 0, length - 1);
    }
}

static void optional_details_contract(void)
{
    ScriptConversionInfo info;
    uint64_t sentinel = OUTPUT_SENTINEL;
    double output;
    memcpy(&output, &sentinel, sizeof(output));
    CHECK(ScriptNumeric_ParseDecimal(NULL, 0, &output, &info) == CONVERSION_REJECTED_TYPE,
          "NULL input rejects");
    CHECK(numeric_bits(output) == OUTPUT_SENTINEL, "NULL input preserves output");
    CHECK(ScriptNumeric_ParseDecimal("1", 1, NULL, &info) == CONVERSION_REJECTED_TYPE,
          "NULL output rejects");
    CHECK(ScriptNumeric_ParseDecimal("1.25", 4, &output, NULL) == CONVERSION_EXACT,
          "optional diagnostic output");
    CHECK(numeric_bits(output) == UINT64_C(0x3ff4000000000000), "optional diagnostic result");
    CHECK(ScriptNumeric_ParseDecimal("1x", 2, &output, NULL) == CONVERSION_REJECTED_FORMAT,
          "optional diagnostic rejection");
    CHECK(numeric_bits(output) == UINT64_C(0x3ff4000000000000), "rejection preserves prior result");
}

#include "test_numeric_format_vectors.inc"

static void expect_format(uint64_t bits, const char *expected, ScriptConversionStatus expected_status)
{
    unsigned char guarded[SCRIPT_NUMERIC_FORMAT_BUFFER_LENGTH + 2];
    char *output = (char *)guarded + 1;
    ScriptConversionInfo info;
    ScriptConversionStatus status;
    size_t length = SIZE_MAX;
    double parsed = numeric_value(OUTPUT_SENTINEL);
    const int rounding = fegetround(), flags = fetestexcept(FE_ALL_EXCEPT);
    memset(guarded, 0xa5, sizeof(guarded));
    status = ScriptNumeric_FormatDecimal(numeric_value(bits), output,
        SCRIPT_NUMERIC_FORMAT_BUFFER_LENGTH, &length, &info);
    ++format_cases_checked;
    if(status != expected_status || !ScriptConversion_IsAccepted(status) ||
       strcmp(output, expected) != 0)
        fprintf(stderr, "Formatter %016" PRIx64 ": expected '%s' (%d), received '%.*s' (%d).\n",
            bits, expected, expected_status, SCRIPT_NUMERIC_FORMAT_BUFFER_LENGTH, output, status);
    CHECK(status == expected_status && info.status == status, expected);
    CHECK(ScriptConversion_IsAccepted(status), expected);
    if(!ScriptConversion_IsAccepted(status)) return;
    CHECK(length == strlen(expected) && strcmp(output, expected) == 0, expected);
    CHECK(guarded[0] == 0xa5 && guarded[sizeof(guarded) - 1] == 0xa5, expected);
    CHECK(info.reason && info.reason[0] && info.offset == SCRIPT_CONVERSION_NO_OFFSET, expected);
    CHECK(fegetround() == rounding && fetestexcept(FE_ALL_EXCEPT) == flags, expected);
    length = SIZE_MAX;
    CHECK(ScriptNumeric_FormatDecimal(numeric_value(bits), NULL, 0, &length, NULL) == status, expected);
    CHECK(length == strlen(expected), expected);
    CHECK(ScriptNumeric_ParseDecimal(output, length, &parsed, &info) == expected_status, expected);
    CHECK(numeric_bits(parsed) == bits, expected);
    CHECK(fegetround() == rounding && fetestexcept(FE_ALL_EXCEPT) == flags, expected);
}

static void format_fixed_vectors(void)
{
    size_t i;
    for(i = 0; i < sizeof(numeric_format_vectors) / sizeof(numeric_format_vectors[0]); ++i)
        expect_format(numeric_format_vectors[i].bits, numeric_format_vectors[i].text,
                      numeric_format_vectors[i].status);
}

static void format_buffer_and_integer_contract(void)
{
    static const struct { uint64_t magnitude; int negative; const char *text; } integers[] = {
        {UINT64_C(0), 0, "0"}, {UINT64_C(0), 1, "0"},
        {UINT64_C(1), 0, "1"}, {UINT64_C(1), 1, "-1"},
        {UINT64_C(2147483647), 0, "2147483647"},
        {UINT64_C(2147483648), 1, "-2147483648"},
        {UINT64_C(9007199254740993), 0, "9007199254740993"},
        {UINT64_C(9223372036854775807), 0, "9223372036854775807"},
        {UINT64_C(9223372036854775808), 1, "-9223372036854775808"},
        {UINT64_MAX, 0, "18446744073709551615"},
        {UINT64_MAX, 1, "-18446744073709551615"}
    };
    static const uint64_t rejected[] = {
        UINT64_C(0x7ff0000000000000), UINT64_C(0xfff0000000000000),
        UINT64_C(0x7ff8000000000000), UINT64_C(0xfff8000000000000),
        UINT64_C(0x7ff0000000000001), UINT64_C(0xfff0000000000001)
    };
    unsigned char guarded[SCRIPT_NUMERIC_FORMAT_BUFFER_LENGTH + 2], before[sizeof(guarded)];
    char *output = (char *)guarded + 1;
    ScriptConversionInfo info;
    size_t i, length;
    const int rounding = fegetround(), flags = fetestexcept(FE_ALL_EXCEPT);
    for(i = 0; i < sizeof(integers) / sizeof(integers[0]); ++i)
    {
        size_t needed = strlen(integers[i].text);
        memset(guarded, 0xa5, sizeof(guarded)); memcpy(before, guarded, sizeof(before));
        length = SIZE_MAX;
        CHECK(ScriptNumeric_FormatInteger(integers[i].magnitude, integers[i].negative,
            output, needed, &length, &info) == CONVERSION_REJECTED_RANGE, "integer insufficient capacity");
        CHECK(length == SIZE_MAX && memcmp(guarded, before, sizeof(before)) == 0,
              "integer capacity failure is atomic");
        CHECK(ScriptNumeric_FormatInteger(integers[i].magnitude, integers[i].negative,
            output, needed + 1, &length, &info) == CONVERSION_EXACT, integers[i].text);
        CHECK(info.status == CONVERSION_EXACT && length == needed && strcmp(output, integers[i].text) == 0,
              integers[i].text);
        CHECK(guarded[0] == 0xa5 && guarded[needed + 2] == 0xa5, "exact-size integer buffer guards");
        CHECK(ScriptNumeric_FormatInteger(integers[i].magnitude, integers[i].negative,
            NULL, 0, NULL, NULL) == CONVERSION_EXACT, "integer optional outputs");
        ++format_cases_checked;
    }
    memset(guarded, 0xa5, sizeof(guarded)); memcpy(before, guarded, sizeof(before));
    length = SIZE_MAX;
    CHECK(ScriptNumeric_FormatDecimal(numeric_value(UINT64_C(0x3fb999999999999a)),
        output, 3, &length, &info) == CONVERSION_REJECTED_RANGE, "decimal insufficient capacity");
    CHECK(length == SIZE_MAX && memcmp(guarded, before, sizeof(before)) == 0,
          "decimal capacity failure is atomic");
    CHECK(ScriptNumeric_FormatDecimal(numeric_value(UINT64_C(0x3fb999999999999a)),
        output, 4, &length, NULL) == CONVERSION_ROUNDED, "exact-size decimal buffer");
    CHECK(length == 3 && strcmp(output, "0.1") == 0 && guarded[5] == 0xa5,
          "decimal optional info and buffer guard");
    for(i = 0; i < sizeof(rejected) / sizeof(rejected[0]); ++i)
    {
        memset(guarded, 0xa5, sizeof(guarded)); memcpy(before, guarded, sizeof(before));
        length = SIZE_MAX;
        CHECK(ScriptNumeric_FormatDecimal(numeric_value(rejected[i]), output,
            SCRIPT_NUMERIC_FORMAT_BUFFER_LENGTH, &length, &info) == CONVERSION_REJECTED_NONFINITE,
              "nonfinite formatting rejects quietly");
        CHECK(info.status == CONVERSION_REJECTED_NONFINITE && info.reason && info.reason[0],
              "nonfinite formatting reason");
        CHECK(memcmp(guarded, before, sizeof(before)) == 0 && length == SIZE_MAX,
              "nonfinite formatting preserves outputs");
        CHECK(ScriptNumeric_FormatDecimal(numeric_value(rejected[i]), NULL, 0, NULL, NULL) ==
              CONVERSION_REJECTED_NONFINITE, "nonfinite preflight rejects quietly");
        ++format_cases_checked;
    }
    CHECK(fegetround() == rounding && fetestexcept(FE_ALL_EXCEPT) == flags,
          "formatter buffer and integer operations preserve floating environment");
}

static void format_roundtrip_corpus(void)
{
    uint64_t state = UINT64_C(0x9136d03c20261203);
    unsigned i;
    const int rounding = fegetround(), flags = fetestexcept(FE_ALL_EXCEPT);
    for(i = 0; i < 4096; ++i)
    {
        char text[SCRIPT_NUMERIC_FORMAT_BUFFER_LENGTH], again[sizeof(text)];
        size_t length = SIZE_MAX, again_length = SIZE_MAX;
        double restored = numeric_value(OUTPUT_SENTINEL);
        ScriptConversionStatus status;
        uint64_t bits;
        state = state * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
        bits = state;
        if((bits & UINT64_C(0x7ff0000000000000)) == UINT64_C(0x7ff0000000000000))
            bits ^= UINT64_C(0x0010000000000000);
        status = ScriptNumeric_FormatDecimal(numeric_value(bits), text, sizeof(text), &length, NULL);
        ++format_cases_checked;
        CHECK(status == CONVERSION_EXACT || status == CONVERSION_ROUNDED, "seeded formatter accepts finite input");
        if(!ScriptConversion_IsAccepted(status)) continue;
        CHECK(length < sizeof(text) && strlen(text) == length, "seeded formatter length");
        CHECK(ScriptNumeric_ParseDecimal(text, length, &restored, NULL) == status,
              "seeded formatter mathematical status agrees with exact parser");
        CHECK(numeric_bits(restored) == bits, "seeded formatter bit-exact roundtrip");
        CHECK(ScriptNumeric_FormatDecimal(restored, again, sizeof(again), &again_length, NULL) == status,
              "seeded formatter status is stable");
        CHECK(again_length == length && strcmp(again, text) == 0, "seeded formatter canonical text is stable");
        CHECK(fegetround() == rounding && fetestexcept(FE_ALL_EXCEPT) == flags,
              "seeded formatter preserves floating environment");
    }
}

static void run_environment_corpus(const char *locale_name)
{
    static const struct { int value; const char *name; } modes[] = {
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
    fenv_t saved;
    size_t i;
    if(feholdexcept(&saved) != 0)
    {
        CHECK(0, "could not preserve floating environment");
        return;
    }
    for(i = 0; i < sizeof(modes) / sizeof(modes[0]); ++i)
    {
        if(fesetround(modes[i].value) != 0)
        {
            printf("SKIP: unavailable rounding mode %s in locale %s.\n", modes[i].name, locale_name);
            continue;
        }
        CHECK(feclearexcept(FE_ALL_EXCEPT) == 0, "clear exception flags");
        fixed_vectors();
        format_fixed_vectors();
#ifdef FE_INEXACT
        CHECK(feraiseexcept(FE_INEXACT) == 0, "seed existing exception flag");
#endif
        fixed_vectors();
        format_fixed_vectors();
        format_buffer_and_integer_contract();
        if(strcmp(locale_name, "C") == 0) format_roundtrip_corpus();
        long_vectors();
        optional_details_contract();
        ++environments_checked;
    }
    CHECK(fesetenv(&saved) == 0, "restore floating environment");
}

int main(void)
{
    static const char *const locales[] = {
        "de_DE.UTF-8", "fr_FR.UTF-8", "de_DE.utf8", "fr_FR.utf8",
        "German_Germany.1252", "French_France.1252", "de-DE", "fr-FR"
    };
    const char *current = setlocale(LC_NUMERIC, NULL);
    char *saved_locale;
    size_t i, length;
    unsigned comma_locales = 0;
    if(!current)
    {
        fprintf(stderr, "Could not read the current numeric locale.\n");
        return 1;
    }
    length = strlen(current) + 1;
    saved_locale = malloc(length);
    if(!saved_locale)
    {
        fprintf(stderr, "Could not preserve the numeric locale.\n");
        return 1;
    }
    memcpy(saved_locale, current, length);
    CHECK(setlocale(LC_NUMERIC, "C") != NULL, "C numeric locale");
    run_environment_corpus("C");
    malformed_tail_vectors();
    for(i = 0; i < sizeof(locales) / sizeof(locales[0]); ++i)
    {
        if(!setlocale(LC_NUMERIC, locales[i])) continue;
        if(strcmp(localeconv()->decimal_point, ",") != 0) continue;
        ++comma_locales;
        run_environment_corpus(locales[i]);
    }
    if(!comma_locales)
        puts("SKIP: no comma-decimal numeric locale is installed; invariant C-locale corpus ran.");
    CHECK(setlocale(LC_NUMERIC, saved_locale) != NULL, "restore numeric locale");
    free(saved_locale);
    CHECK(environments_checked != 0, "at least one floating environment was tested");
    if(failures)
    {
        fprintf(stderr, "Numeric text conformance: %u failure(s), %u parser cases, %u formatter cases, %u environments.\n",
                failures, cases_checked, format_cases_checked, environments_checked);
        return 1;
    }
    printf("Numeric text conformance passed: %u parser cases, %u formatter cases, %u environments, %u comma-decimal locales.\n",
           cases_checked, format_cases_checked, environments_checked, comma_locales);
    return 0;
}
