/*
 * Damon V. Caskey
 * 2026-12-03
 *
 * Exercise the public conversion probe and the production decimal parser.
 * Expected bits are fixed mathematical answers, not the result of asking
 * the host strtod(), cast, or printf() to serve as its own oracle.
 */

static uint64_t numeric_decimal_bits(double value)
{
    uint64_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static double numeric_decimal_from_bits(uint64_t bits)
{
    double value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static void numeric_expect_value(const ScriptVariant *actual, ScriptVariant expected)
{
    if(expected.vt == VT_DECIMAL)
    {
        CHECK(actual->vt == VT_DECIMAL);
        if(numeric_decimal_bits(actual->dblVal) != numeric_decimal_bits(expected.dblVal))
            fprintf(stderr, "Decimal bits: expected %016" PRIx64 ", received %016" PRIx64 ".\n",
                numeric_decimal_bits(expected.dblVal), numeric_decimal_bits(actual->dblVal));
        CHECK(numeric_decimal_bits(actual->dblVal) == numeric_decimal_bits(expected.dblVal));
    }
    else expect_value(actual, expected);
}

static void numeric_expect_conversion(ScriptVariant *input, VARTYPE target,
    ScriptConversionStatus status, ScriptVariant expected)
{
    ScriptVariant output = value_i32(123), target_value = value_i32(target), probe, converted;
    ScriptConversionInfo info;
    unsigned char input_before[sizeof(*input)], output_before[sizeof(output)];
    const int mode = fegetround();
    memcpy(input_before, input, sizeof(input_before));
    memcpy(output_before, &output, sizeof(output_before));
    memset(&info, 0, sizeof(info));
    CHECK(ScriptVariant_TryConvert(input, target, NULL, &info) == status);
    CHECK(info.status == status);
    CHECK(memcmp(input, input_before, sizeof(input_before)) == 0);
    CHECK(ScriptVariant_TryConvert(input, target, &output, &info) == status);
    CHECK(info.status == status);
    CHECK(memcmp(input, input_before, sizeof(input_before)) == 0);
    CHECK(fegetround() == mode);
    probe = invoke_two(system_check_conversion, input, &target_value);
    expect_value(&probe, value_i32(status));
    CHECK(memcmp(input, input_before, sizeof(input_before)) == 0);
    if(ScriptConversion_IsAccepted(status))
    {
        numeric_expect_value(&output, expected);
        converted = invoke_two(system_convert, input, &target_value);
        numeric_expect_value(&converted, expected);
        ScriptVariant_Clear(&converted);
    }
    else
    {
        CHECK(info.reason && *info.reason);
        CHECK(memcmp(&output, output_before, sizeof(output_before)) == 0);
    }
    CHECK(fegetround() == mode);
    ScriptVariant_Clear(&probe);
    ScriptVariant_Clear(&output);
}

static void numeric_expect_string(const char *text, VARTYPE target,
    ScriptConversionStatus status, ScriptVariant expected)
{
    ScriptVariant input = {0};
    CHECK(ScriptVariant_TrySetString(&input, text, strlen(text)));
    numeric_expect_conversion(&input, target, status, expected);
    CHECK(strcmp(StrCache_Get(input.strVal), text) == 0);
    ScriptVariant_Clear(&input);
}

static void numeric_conversion_status_contract(void)
{
    static const int modes[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
    const int original_mode = fegetround();
    ScriptVariant input, output, result, target, *result_slot;
    ScriptVariant *arguments[2];
    ScriptConversionInfo info;
    unsigned char before[sizeof(ScriptVariant)];
    unsigned index;
    CHECK(original_mode != -1);
    for(index = 0; index < sizeof(modes) / sizeof(modes[0]); ++index)
    {
        CHECK(fesetround(modes[index]) == 0);
        input = value_i32(INT32_MAX);
        numeric_expect_conversion(&input, VT_INTEGER64, CONVERSION_EXACT, value_i64(INT32_MAX));
        input = value_i64(INT64_MIN);
        numeric_expect_conversion(&input, VT_DECIMAL, CONVERSION_EXACT, value_decimal(-0x1p63));
        input = value_i64(INT64_MAX);
        numeric_expect_conversion(&input, VT_DECIMAL, CONVERSION_ROUNDED, value_decimal(0x1p63));
        input = value_i64(INT64_C(9007199254740993));
        numeric_expect_conversion(&input, VT_DECIMAL, CONVERSION_ROUNDED, value_decimal(0x1p53));
        input = value_i64(INT64_C(9007199254740995));
        numeric_expect_conversion(&input, VT_DECIMAL, CONVERSION_ROUNDED, value_decimal(0x1.0000000000002p53));
        input = value_u64(UINT64_MAX);
        numeric_expect_conversion(&input, VT_DECIMAL, CONVERSION_ROUNDED, value_decimal(0x1p64));
        numeric_expect_conversion(&input, VT_INTEGER64, CONVERSION_REJECTED_RANGE, value_i32(0));
        input = value_i64(-1);
        numeric_expect_conversion(&input, VT_UINTEGER64, CONVERSION_WRAPPED, value_u64(UINT64_MAX));
        input = value_i64(INT64_MIN);
        numeric_expect_conversion(&input, VT_UINTEGER64, CONVERSION_WRAPPED, value_u64(UINT64_C(1) << 63));
        input = value_i32(0);
        numeric_expect_conversion(&input, VT_UINTEGER64, CONVERSION_EXACT, value_u64(0));
        input = value_decimal(3.75);
        numeric_expect_conversion(&input, VT_INTEGER, CONVERSION_TRUNCATED, value_i32(3));
        input = value_decimal(-3.75);
        numeric_expect_conversion(&input, VT_INTEGER64, CONVERSION_TRUNCATED, value_i64(-3));
        input = value_decimal(-0.5);
        numeric_expect_conversion(&input, VT_UINTEGER64, CONVERSION_TRUNCATED, value_u64(0));
        input = value_decimal(-0.0);
        numeric_expect_conversion(&input, VT_DECIMAL, CONVERSION_EXACT, value_decimal(-0.0));
        numeric_expect_conversion(&input, VT_INTEGER, CONVERSION_EXACT, value_i32(0));
        input = value_decimal(2147483647.75);
        numeric_expect_conversion(&input, VT_INTEGER, CONVERSION_TRUNCATED, value_i32(INT32_MAX));
        input = value_decimal(-2147483648.75);
        numeric_expect_conversion(&input, VT_INTEGER, CONVERSION_TRUNCATED, value_i32(INT32_MIN));
        input = value_decimal(0x1p63);
        numeric_expect_conversion(&input, VT_INTEGER64, CONVERSION_REJECTED_RANGE, value_i32(0));
        input = value_decimal(0x1p64);
        numeric_expect_conversion(&input, VT_UINTEGER64, CONVERSION_REJECTED_RANGE, value_i32(0));
        input = value_decimal(-1.0);
        numeric_expect_conversion(&input, VT_UINTEGER64, CONVERSION_REJECTED_RANGE, value_i32(0));
        input = value_decimal(NAN);
        numeric_expect_conversion(&input, VT_DECIMAL, CONVERSION_REJECTED_NONFINITE, value_i32(0));
        numeric_expect_conversion(&input, VT_INTEGER64, CONVERSION_REJECTED_NONFINITE, value_i32(0));
        input = value_decimal(INFINITY);
        numeric_expect_conversion(&input, VT_UINTEGER64, CONVERSION_REJECTED_NONFINITE, value_i32(0));
        input = (ScriptVariant){0};
        numeric_expect_conversion(&input, VT_DECIMAL, CONVERSION_REJECTED_TYPE, value_i32(0));
        input.vt = VT_PTR; input.ptrVal = (void *)(uintptr_t)1;
        numeric_expect_conversion(&input, VT_INTEGER, CONVERSION_REJECTED_TYPE, value_i32(0));
        numeric_expect_string("1.25", VT_DECIMAL, CONVERSION_EXACT, value_decimal(1.25));
        numeric_expect_string("0.1", VT_DECIMAL, CONVERSION_ROUNDED,
            value_decimal(numeric_decimal_from_bits(UINT64_C(0x3fb999999999999a))));
        numeric_expect_string("3.75", VT_INTEGER, CONVERSION_REJECTED_FORMAT, value_i32(0));
        numeric_expect_string("2147483648", VT_INTEGER, CONVERSION_REJECTED_RANGE, value_i32(0));
        numeric_expect_string("-9223372036854775808", VT_INTEGER64, CONVERSION_EXACT, value_i64(INT64_MIN));
        numeric_expect_string("18446744073709551615", VT_UINTEGER64, CONVERSION_EXACT, value_u64(UINT64_MAX));
        numeric_expect_string("-1", VT_UINTEGER64, CONVERSION_WRAPPED, value_u64(UINT64_MAX));
        numeric_expect_string("-18446744073709551615", VT_UINTEGER64, CONVERSION_WRAPPED, value_u64(1));
        numeric_expect_string("-0", VT_UINTEGER64, CONVERSION_EXACT, value_u64(0));
        numeric_expect_string("18446744073709551616", VT_UINTEGER64, CONVERSION_REJECTED_RANGE, value_i32(0));
        numeric_expect_string("0x10", VT_INTEGER, CONVERSION_REJECTED_FORMAT, value_i32(0));
        numeric_expect_string("12oops", VT_DECIMAL, CONVERSION_REJECTED_FORMAT, value_i32(0));
        numeric_expect_string("", VT_DECIMAL, CONVERSION_REJECTED_FORMAT, value_i32(0));
        numeric_expect_string("NaN", VT_DECIMAL, CONVERSION_REJECTED_NONFINITE, value_i32(0));
        numeric_expect_string("-INFINITY", VT_DECIMAL, CONVERSION_REJECTED_NONFINITE, value_i32(0));
    }
    CHECK(fesetround(original_mode) == 0);

    /* Optional outputs and rejected destination types must remain nonfatal. */
    input = value_i32(7); output = value_i32(123);
    memcpy(before, &output, sizeof(before));
    CHECK(ScriptVariant_TryConvert(&input, VT_PTR, &output, &info) == CONVERSION_REJECTED_TYPE);
    CHECK(info.status == CONVERSION_REJECTED_TYPE && memcmp(before, &output, sizeof(before)) == 0);
    CHECK(ScriptVariant_TryConvert(&input, VT_INTANY, NULL, NULL) == CONVERSION_REJECTED_TYPE);
    CHECK(ScriptVariant_TryConvert(NULL, VT_INTEGER, &output, &info) == CONVERSION_REJECTED_TYPE);
    CHECK(memcmp(before, &output, sizeof(before)) == 0);
    CHECK(ScriptVariant_TryConvert(&input, VT_INTEGER64, NULL, NULL) == CONVERSION_EXACT);

    /* Conversion can alias its input, but rejection cannot retire that input's
     * string-cache owner or overwrite even a single byte of its variant. */
    input = (ScriptVariant){0};
    CHECK(ScriptVariant_TrySetString(&input, "9007199254740993", 16));
    CHECK(ScriptVariant_TryConvert(&input, VT_DECIMAL, &input, &info) == CONVERSION_ROUNDED);
    numeric_expect_value(&input, value_decimal(0x1p53));
    CHECK(ScriptVariant_TrySetString(&input, "42bad", 5));
    memcpy(before, &input, sizeof(before));
    CHECK(ScriptVariant_TryConvert(&input, VT_INTEGER, &input, &info) == CONVERSION_REJECTED_FORMAT);
    CHECK(memcmp(before, &input, sizeof(before)) == 0 && strcmp(StrCache_Get(input.strVal), "42bad") == 0);
    target = value_i32(VT_INTEGER); result = value_i32(123); result_slot = &result;
    arguments[0] = &input; arguments[1] = &target;
    CHECK(system_check_conversion(arguments, &result_slot, 2) == S_OK);
    expect_value(&result, value_i32(CONVERSION_REJECTED_FORMAT));
    CHECK(memcmp(before, &input, sizeof(before)) == 0);
    target = value_i32(VT_STR);
    CHECK(system_check_conversion(arguments, &result_slot, 2) == S_OK);
    expect_value(&result, value_i32(CONVERSION_EXACT));
    target = value_u64(UINT64_MAX);
    CHECK(system_check_conversion(arguments, &result_slot, 2) == S_OK);
    expect_value(&result, value_i32(CONVERSION_REJECTED_TYPE));
    target = value_decimal(VT_INTEGER);
    CHECK(system_check_conversion(arguments, &result_slot, 2) == S_OK);
    expect_value(&result, value_i32(CONVERSION_REJECTED_TYPE));
    target = value_i32(VT_INTEGER);
    result_slot = &target;
    CHECK(system_check_conversion(arguments, &result_slot, 2) == S_OK);
    expect_value(&target, value_i32(CONVERSION_REJECTED_FORMAT));
    target = value_i32(VT_INTEGER);
    result_slot = &input;
    CHECK(system_check_conversion(arguments, &result_slot, 2) == S_OK);
    expect_value(&input, value_i32(CONVERSION_REJECTED_FORMAT));
    ScriptVariant_Clear(&input);
}

static void numeric_expect_text(const char *text, size_t length, ScriptConversionStatus expected, uint64_t bits)
{
    const uint64_t sentinel = UINT64_C(0x4021000000000000);
    double output = numeric_decimal_from_bits(sentinel);
    ScriptConversionInfo info = {CONVERSION_EXACT, SCRIPT_CONVERSION_NO_OFFSET, NULL};
    ScriptConversionStatus status;
    const int mode = fegetround();
    status = ScriptNumeric_ParseDecimal(text, length, &output, &info);
    if(status != expected)
        fprintf(stderr, "Unexpected parser status %d (expected %d) for %.80s.\n", status, expected, text);
    CHECK(status == expected && info.status == expected);
    if(ScriptConversion_IsAccepted(expected))
    {
        if(numeric_decimal_bits(output) != bits)
            fprintf(stderr, "Parser bits for %.80s: expected %016" PRIx64 ", received %016" PRIx64 ".\n",
                text, bits, numeric_decimal_bits(output));
        CHECK(numeric_decimal_bits(output) == bits);
    }
    else
    {
        CHECK(numeric_decimal_bits(output) == sentinel);
        CHECK(info.reason && *info.reason);
        CHECK(info.offset == SCRIPT_CONVERSION_NO_OFFSET || info.offset <= length);
    }
    CHECK(fegetround() == mode);
}

#include "test_numeric_decimal_boundaries.inc"

static void numeric_text_bit_contract(void)
{
    static const int modes[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
    static const struct { const char *text; ScriptConversionStatus status; uint64_t bits; } cases[] = {
        {"0", CONVERSION_EXACT, UINT64_C(0)},
        {"-0.000", CONVERSION_EXACT, UINT64_C(0x8000000000000000)},
        {" +0e-9999999999999999999999999 ", CONVERSION_EXACT, UINT64_C(0)},
        {"-0e9999999999999999999999999", CONVERSION_EXACT, UINT64_C(0x8000000000000000)},
        {"1.25", CONVERSION_EXACT, UINT64_C(0x3ff4000000000000)},
        {"\t +.125\r\n", CONVERSION_EXACT, UINT64_C(0x3fc0000000000000)},
        {"1.", CONVERSION_EXACT, UINT64_C(0x3ff0000000000000)},
        {"0.1", CONVERSION_ROUNDED, UINT64_C(0x3fb999999999999a)},
        {"-0.1", CONVERSION_ROUNDED, UINT64_C(0xbfb999999999999a)},
        {"1.0000001", CONVERSION_ROUNDED, UINT64_C(0x3ff000001ad7f29b)},
        {"1.23456789", CONVERSION_ROUNDED, UINT64_C(0x3ff3c0ca4283de1b)},
        {"1.234567890123456789", CONVERSION_ROUNDED, UINT64_C(0x3ff3c0ca428c59fb)},
        {"0.0000001", CONVERSION_ROUNDED, UINT64_C(0x3e7ad7f29abcaf48)},
        {"1e-7", CONVERSION_ROUNDED, UINT64_C(0x3e7ad7f29abcaf48)},
        {"9007199254740993", CONVERSION_ROUNDED, UINT64_C(0x4340000000000000)},
        {"9007199254740995", CONVERSION_ROUNDED, UINT64_C(0x4340000000000002)},
        {"18446744073709551615", CONVERSION_ROUNDED, UINT64_C(0x43f0000000000000)},
        {"1.00000000000000011102230246251565404236316680908203124", CONVERSION_ROUNDED, UINT64_C(0x3ff0000000000000)},
        {"1.00000000000000011102230246251565404236316680908203125", CONVERSION_ROUNDED, UINT64_C(0x3ff0000000000000)},
        {"1.00000000000000011102230246251565404236316680908203126", CONVERSION_ROUNDED, UINT64_C(0x3ff0000000000001)},
        {"-1.00000000000000011102230246251565404236316680908203125", CONVERSION_ROUNDED, UINT64_C(0xbff0000000000000)},
        {"1.00000000000000033306690738754696212708950042724609375", CONVERSION_ROUNDED, UINT64_C(0x3ff0000000000002)},
        {"2.2250738585072014e-308", CONVERSION_ROUNDED, UINT64_C(0x0010000000000000)},
        {"2.2250738585072011e-308", CONVERSION_ROUNDED, UINT64_C(0x000fffffffffffff)},
        {"4.9406564584124654e-324", CONVERSION_ROUNDED, UINT64_C(1)},
        {"5e-324", CONVERSION_ROUNDED, UINT64_C(1)},
        {"-5e-324", CONVERSION_ROUNDED, UINT64_C(0x8000000000000001)},
        {"2.4703282292062327e-324", CONVERSION_REJECTED_RANGE, UINT64_C(0)},
        {"2.4703282292062328e-324", CONVERSION_ROUNDED, UINT64_C(1)},
        {"1.7976931348623157e308", CONVERSION_ROUNDED, UINT64_C(0x7fefffffffffffff)},
        {"1.7976931348623158e308", CONVERSION_ROUNDED, UINT64_C(0x7fefffffffffffff)},
        {"1.7976931348623159e308", CONVERSION_REJECTED_RANGE, UINT64_C(0)},
        {"1e9999999999999999999999999", CONVERSION_REJECTED_RANGE, UINT64_C(0)},
        {"1e-9999999999999999999999999", CONVERSION_REJECTED_RANGE, UINT64_C(0)},
        {"0x1.8", CONVERSION_EXACT, UINT64_C(0x3ff8000000000000)},
        {"-0x0p99999999999999999999", CONVERSION_EXACT, UINT64_C(0x8000000000000000)},
        {"0x1.00000000000008p0", CONVERSION_ROUNDED, UINT64_C(0x3ff0000000000000)},
        {"0x1.00000000000018p0", CONVERSION_ROUNDED, UINT64_C(0x3ff0000000000002)},
        {"0x1p-1074", CONVERSION_EXACT, UINT64_C(1)},
        {"0x1p-1075", CONVERSION_REJECTED_RANGE, UINT64_C(0)},
        {"0x1.0000000000001p-1075", CONVERSION_ROUNDED, UINT64_C(1)},
        {"0x0.fffffffffffffp-1022", CONVERSION_EXACT, UINT64_C(0x000fffffffffffff)},
        {"0x1p-1022", CONVERSION_EXACT, UINT64_C(0x0010000000000000)},
        {"0x1.fffffffffffffp-1023", CONVERSION_ROUNDED, UINT64_C(0x0010000000000000)},
        {"0X1.FFFFFFFFFFFFFP+1023", CONVERSION_EXACT, UINT64_C(0x7fefffffffffffff)},
        {"0x1.fffffffffffff7p1023", CONVERSION_ROUNDED, UINT64_C(0x7fefffffffffffff)},
        {"0x1.fffffffffffff8p1023", CONVERSION_REJECTED_RANGE, UINT64_C(0)},
        {"nan", CONVERSION_REJECTED_NONFINITE, UINT64_C(0)},
        {"+NaN", CONVERSION_REJECTED_NONFINITE, UINT64_C(0)},
        {"-INFINITY", CONVERSION_REJECTED_NONFINITE, UINT64_C(0)},
        {"1,25", CONVERSION_REJECTED_FORMAT, UINT64_C(0)},
        {"1e+", CONVERSION_REJECTED_FORMAT, UINT64_C(0)},
        {"0x1p", CONVERSION_REJECTED_FORMAT, UINT64_C(0)},
        {"0x.p1", CONVERSION_REJECTED_FORMAT, UINT64_C(0)},
        {"0x1p2oops", CONVERSION_REJECTED_FORMAT, UINT64_C(0)},
        {"1.23456789garbage", CONVERSION_REJECTED_FORMAT, UINT64_C(0)},
        {"0e999999999999999999x", CONVERSION_REJECTED_FORMAT, UINT64_C(0)},
        {"", CONVERSION_REJECTED_FORMAT, UINT64_C(0)},
        {" \t", CONVERSION_REJECTED_FORMAT, UINT64_C(0)}
    };
    static const char midpoint[] = "1.00000000000000011102230246251565404236316680908203125";
    const int original_mode = fegetround();
    const size_t max_length = MAX_SCRIPT_STRING_LENGTH;
    char *long_text = malloc(max_length + 1);
    char *tiny_tail = malloc(strlen(numeric_half_minimum) + 1026);
    unsigned mode, index;
    CHECK(original_mode != -1 && long_text && tiny_tail);
    for(mode = 0; mode < sizeof(modes) / sizeof(modes[0]); ++mode)
    {
        size_t prefix, tail_length;
        CHECK(fesetround(modes[mode]) == 0);
        for(index = 0; index < sizeof(cases) / sizeof(cases[0]); ++index)
            numeric_expect_text(cases[index].text, strlen(cases[index].text), cases[index].status, cases[index].bits);
        numeric_expect_text(numeric_minimum, strlen(numeric_minimum), CONVERSION_EXACT, UINT64_C(1));
        numeric_expect_text(numeric_half_minimum, strlen(numeric_half_minimum), CONVERSION_REJECTED_RANGE, 0);
        numeric_expect_text(numeric_maximum, strlen(numeric_maximum), CONVERSION_EXACT, UINT64_C(0x7fefffffffffffff));
        numeric_expect_text(numeric_overflow_midpoint, strlen(numeric_overflow_midpoint), CONVERSION_REJECTED_RANGE, 0);
        numeric_expect_text(numeric_below_overflow_midpoint, strlen(numeric_below_overflow_midpoint),
            CONVERSION_ROUNDED, UINT64_C(0x7fefffffffffffff));

        /* Sticky tails must affect a halfway decision even when the deciding
         * digit is thousands of characters beyond the retained significand. */
        prefix = strlen(midpoint);
        memcpy(long_text, midpoint, prefix);
        memset(long_text + prefix, '0', max_length - prefix);
        long_text[max_length] = '\0';
        numeric_expect_text(long_text, max_length, CONVERSION_ROUNDED, UINT64_C(0x3ff0000000000000));
        long_text[max_length - 1] = '1';
        numeric_expect_text(long_text, max_length, CONVERSION_ROUNDED, UINT64_C(0x3ff0000000000001));

        prefix = strlen(numeric_half_minimum); tail_length = prefix + 1025;
        memcpy(tiny_tail, numeric_half_minimum, prefix);
        memset(tiny_tail + prefix, '0', 1025);
        tiny_tail[tail_length - 1] = '1'; tiny_tail[tail_length] = '\0';
        numeric_expect_text(tiny_tail, tail_length, CONVERSION_ROUNDED, UINT64_C(1));

        memset(long_text, '0', max_length);
        numeric_expect_text(long_text, max_length, CONVERSION_EXACT, 0);
        long_text[0] = '1';
        /* Huge coefficients with compensating exponents can still equal
         * one; input length is not a reason to discard meaningful digits. */
        memcpy(long_text + max_length - 7, "e-65527", 7);
        numeric_expect_text(long_text, max_length, CONVERSION_EXACT, UINT64_C(0x3ff0000000000000));
    }
    CHECK(fesetround(original_mode) == 0);
    {
        const char embedded_nul[] = {'1', '\0', '2'};
        numeric_expect_text(embedded_nul, sizeof(embedded_nul), CONVERSION_REJECTED_FORMAT, 0);
    }
    free(tiny_tail); free(long_text);
}

static void numeric_text_locale_contract(void)
{
    static const char *locales[] = {"C", "C.UTF-8", "de_DE.UTF-8", "fr_FR.UTF-8", "de_DE.utf8", "fr_FR.utf8"};
    const char *original_locale = setlocale(LC_NUMERIC, NULL);
    char *saved_locale;
    unsigned index;
    CHECK(original_locale);
    saved_locale = malloc(strlen(original_locale) + 1);
    CHECK(saved_locale); strcpy(saved_locale, original_locale);
    for(index = 0; index < sizeof(locales) / sizeof(locales[0]); ++index)
    {
        char active_locale[128];
        const char *active = setlocale(LC_NUMERIC, locales[index]);
        if(!active) continue;
        CHECK(strlen(active) < sizeof(active_locale)); strcpy(active_locale, active);
        if(strcmp(localeconv()->decimal_point, ".") != 0) ++non_dot_locale_checks;
        numeric_expect_string("0.1", VT_DECIMAL, CONVERSION_ROUNDED,
            value_decimal(numeric_decimal_from_bits(UINT64_C(0x3fb999999999999a))));
        numeric_expect_string("1.25", VT_DECIMAL, CONVERSION_EXACT, value_decimal(1.25));
        numeric_expect_string("1,25", VT_DECIMAL, CONVERSION_REJECTED_FORMAT, value_i32(0));
        CHECK(strcmp(setlocale(LC_NUMERIC, NULL), active_locale) == 0);
    }
    CHECK(setlocale(LC_NUMERIC, saved_locale));
    free(saved_locale);
}

static void numeric_status_script_contract(void)
{
    static const struct { const char *name; int value; } constants[] = {
        {"CONVERSION_EXACT", CONVERSION_EXACT}, {"CONVERSION_ROUNDED", CONVERSION_ROUNDED},
        {"CONVERSION_TRUNCATED", CONVERSION_TRUNCATED}, {"CONVERSION_WRAPPED", CONVERSION_WRAPPED},
        {"CONVERSION_REJECTED_FORMAT", CONVERSION_REJECTED_FORMAT},
        {"CONVERSION_REJECTED_RANGE", CONVERSION_REJECTED_RANGE},
        {"CONVERSION_REJECTED_NONFINITE", CONVERSION_REJECTED_NONFINITE},
        {"CONVERSION_REJECTED_TYPE", CONVERSION_REJECTED_TYPE},
        {"CONVERSION_REJECTED_RESOURCE", CONVERSION_REJECTED_RESOURCE},
        {"CONVERSION_CLAMPED", CONVERSION_CLAMPED}
    };
    ScriptVariant text = {0}, result;
    unsigned index;
    for(index = 0; index < sizeof(constants) / sizeof(constants[0]); ++index)
    {
        CHECK(ScriptVariant_TrySetString(&text, constants[index].name, strlen(constants[index].name)));
        result = invoke_one(openbor_transconst, &text);
        expect_value(&result, value_i32(constants[index].value));
        ScriptVariant_Clear(&result);
    }
    ScriptVariant_Clear(&text);
    run_script_times("void main() { void t = openborconstant(\"VT_DECIMAL\"); "
        "void s = check_conversion(\"0.1\", t); "
        "observe(s == openborconstant(\"CONVERSION_ROUNDED\")); "
        "if(s == openborconstant(\"CONVERSION_EXACT\") || s == openborconstant(\"CONVERSION_ROUNDED\")) "
        "observe(convert(\"0.1\", t)); "
        "s = check_conversion(\"12oops\", t); "
        "if(s == openborconstant(\"CONVERSION_REJECTED_FORMAT\")) observe(7); "
        "else observe(convert(\"12oops\", t)); "
        "observe(check_conversion(3.75, openborconstant(\"VT_INTEGER\")) == openborconstant(\"CONVERSION_TRUNCATED\"), "
        "check_conversion(\"3.75\", openborconstant(\"VT_INTEGER\")) == openborconstant(\"CONVERSION_REJECTED_FORMAT\"), "
        "check_conversion(-1, openborconstant(\"VT_UINTEGER64\")) == openborconstant(\"CONVERSION_WRAPPED\")); }", 2);
    CHECK(observed == 12);
    for(index = 0; index < observed; index += 6)
    {
        expect_value(&observations[index], value_i32(1));
        numeric_expect_value(&observations[index + 1],
            value_decimal(numeric_decimal_from_bits(UINT64_C(0x3fb999999999999a))));
        expect_value(&observations[index + 2], value_i32(7));
        expect_value(&observations[index + 3], value_i32(1));
        expect_value(&observations[index + 4], value_i32(1));
        expect_value(&observations[index + 5], value_i32(1));
    }
    clear_observations();

    /* Expected user mistakes must neither print to a console nor append an
     * engine diagnostic. Check the real native entry point with both streams
     * captured, then restore them before reporting an assertion failure. */
    {
        FILE *sink = tmpfile();
        int saved_out, saved_err, call_status;
        long output_length;
        ScriptVariant target = value_i32(VT_DECIMAL), *output = &result;
        ScriptVariant *arguments[] = {&text, &target};
        char before[sizeof(diagnostics)];
        CHECK(sink && ScriptVariant_TrySetString(&text, "1.2junk", 7));
        result = value_i32(123); memcpy(before, diagnostics, sizeof(before));
        fflush(NULL); saved_out = dup(STDOUT_FILENO); saved_err = dup(STDERR_FILENO);
        CHECK(saved_out >= 0 && saved_err >= 0);
        CHECK(dup2(fileno(sink), STDOUT_FILENO) >= 0 && dup2(fileno(sink), STDERR_FILENO) >= 0);
        call_status = system_check_conversion(arguments, &output, 2);
        fflush(NULL); output_length = ftell(sink);
        CHECK(dup2(saved_out, STDOUT_FILENO) >= 0 && dup2(saved_err, STDERR_FILENO) >= 0);
        close(saved_out); close(saved_err); fclose(sink);
        CHECK(call_status == S_OK && output_length == 0 && output == &result);
        CHECK(memcmp(before, diagnostics, sizeof(before)) == 0);
        expect_value(&result, value_i32(CONVERSION_REJECTED_FORMAT));
        CHECK(strcmp(StrCache_Get(text.strVal), "1.2junk") == 0);
        ScriptVariant_Clear(&text);
    }
}

static void numeric_require_diagnostic(const char *part)
{
    CHECK(required_diagnostic_count < sizeof(required_diagnostic_parts) / sizeof(required_diagnostic_parts[0]));
    required_diagnostic_parts[required_diagnostic_count++] = part;
}

typedef struct s_numeric_diagnostic_case
{
    s_creator_case conversion;
    const char *parts[8];
    unsigned count;
} s_numeric_diagnostic_case;

static void numeric_diagnostic_fault(void *context)
{
    s_numeric_diagnostic_case *test = context;
    unsigned index;
    for(index = 0; index < test->count; ++index) numeric_require_diagnostic(test->parts[index]);
    guard_numeric_exceptions();
    creator_fault(&test->conversion);
}

static void numeric_compiled_diagnostic_fault(void *context)
{
    numeric_require_diagnostic("numeric-contract.c");
    numeric_require_diagnostic("1.23456789oops");
    numeric_require_diagnostic("byte 11");
    numeric_require_diagnostic("VT_DECIMAL");
    numeric_require_diagnostic("Destination unchanged");
    compiled_fault(context);
}

static void numeric_long_script_diagnostic_fault(void *context)
{
    Interpreter interpreter = {0};
    Script script = {0};
    char *name = interpreter.theSymbolTable.name;
    const size_t size = sizeof(interpreter.theSymbolTable.name);
    /* Expanded control characters cross the diagnostic's bounded name
     * buffer at an awkward byte alignment. The escaped tail and ellipsis
     * must fit together with the terminating NUL. */
    memcpy(name, "long:", 5);
    memset(name + 5, '\n', size - 6);
    name[size - 1] = '\0';
    script.pinterpreter = &interpreter;
    pcurrentscript = &script;
    numeric_require_diagnostic("convert (script 'long:\\x0a\\x0a");
    numeric_require_diagnostic("\\x0a...')");
    numeric_require_diagnostic("VT_DECIMAL");
    numeric_require_diagnostic("Destination unchanged");
    guard_numeric_exceptions();
    creator_fault(context);
}

static void numeric_conversion_diagnostics_contract(void)
{
    s_numeric_diagnostic_case test = {0};
    static const char escaped[] = "1.23456789\\\n\too";
    char long_input[2049];
    test.conversion.target = value_i32(VT_DECIMAL);
    test.conversion.alias_output = 1;
    CHECK(ScriptVariant_TrySetString(&test.conversion.value, escaped, strlen(escaped)));
    test.parts[0] = "\\\\"; test.parts[1] = "\\n"; test.parts[2] = "\\t";
    test.parts[3] = "byte 11"; test.parts[4] = "VT_DECIMAL";
    test.parts[5] = "15 bytes"; test.parts[6] = "Destination unchanged"; test.count = 7;
    expect_fatal("escaped numeric diagnostic", "convert", numeric_diagnostic_fault, &test);
    ScriptVariant_Clear(&test.conversion.value);

    memset(long_input, '0', sizeof(long_input) - 1); long_input[sizeof(long_input) - 1] = '\0';
    memcpy(long_input + 1536, "BADTAIL", 7);
    CHECK(ScriptVariant_TrySetString(&test.conversion.value, long_input, strlen(long_input)));
    test.parts[0] = "BADTAIL"; test.parts[1] = "byte 1537";
    test.parts[2] = "2048 bytes"; test.parts[3] = "Excerpt begins at byte 1505";
    test.parts[4] = "Destination unchanged"; test.count = 5;
    expect_fatal("numeric excerpt near distant failure", "convert", numeric_diagnostic_fault, &test);
    ScriptVariant_Clear(&test.conversion.value);

    CHECK(ScriptVariant_TrySetString(&test.conversion.value, "1e+", 3));
    test.parts[0] = "exponent"; test.parts[1] = "byte 4"; test.parts[2] = "1e+"; test.count = 3;
    expect_fatal("numeric missing exponent diagnostic", "convert", numeric_diagnostic_fault, &test);
    ScriptVariant_Clear(&test.conversion.value);

    CHECK(ScriptVariant_TrySetString(&test.conversion.value, "1e400", 5));
    test.parts[0] = "finite binary64 range"; test.parts[1] = "1e400"; test.count = 2;
    expect_fatal("numeric range diagnostic", "convert", numeric_diagnostic_fault, &test);
    expect_fatal("long script-name diagnostic escaping", "convert",
        numeric_long_script_diagnostic_fault, &test.conversion);
    ScriptVariant_Clear(&test.conversion.value);

    expect_fatal("numeric diagnostic script context", "convert", numeric_compiled_diagnostic_fault,
        "void main() { void x = convert(\"1.23456789oops\", openborconstant(\"VT_DECIMAL\")); observe(x); }");
}
