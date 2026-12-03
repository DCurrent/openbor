/* Damon V. Caskey - 2026-12-03
 * Exercise explicit numeric/string conversion through real cache ownership,
 * creator-facing functions, compiled scripts, and allocation failures. */

typedef struct { int len; int ref; CHAR *str; } s_numeric_cache_entry;
extern s_numeric_cache_entry *strcache;
extern int strcache_size, strcache_top, *strcache_index;

static void numeric_expect_string_value(const ScriptVariant *value, const char *text)
{
    CHECK(value->vt == VT_STR);
    CHECK(strcmp(StrCache_Get(value->strVal), text) == 0);
}

typedef struct s_numeric_cache_image
{
    const void *entries_address, *indices_address;
    s_numeric_cache_entry entries[64];
    int indices[64], size, top;
    uint64_t lifetime;
    size_t allocations;
} s_numeric_cache_image;

static void numeric_capture_cache(s_numeric_cache_image *image)
{
    CHECK(strcache_size >= 0 && strcache_size <= 64);
    image->entries_address = strcache; image->indices_address = strcache_index;
    image->size = strcache_size; image->top = strcache_top;
    image->lifetime = StrCache_GetLifetime(); image->allocations = numeric_live_allocations;
    if(strcache_size)
    {
        memcpy(image->entries, strcache, (size_t)strcache_size * sizeof(*strcache));
        memcpy(image->indices, strcache_index, (size_t)strcache_size * sizeof(*strcache_index));
    }
}

static void numeric_expect_cache(const s_numeric_cache_image *image)
{
    CHECK(image->entries_address == strcache && image->indices_address == strcache_index);
    CHECK(image->size == strcache_size && image->top == strcache_top);
    CHECK(image->lifetime == StrCache_GetLifetime() && image->allocations == numeric_live_allocations);
    if(strcache_size)
    {
        CHECK(memcmp(image->entries, strcache, (size_t)strcache_size * sizeof(*strcache)) == 0);
        CHECK(memcmp(image->indices, strcache_index, (size_t)strcache_size * sizeof(*strcache_index)) == 0);
    }
}

static void numeric_string_failure_case(unsigned population, int alias, int string_input, unsigned fail_at)
{
    ScriptVariant held[64] = {0}, input = value_decimal(numeric_decimal_from_bits(UINT64_C(0x3fb999999999999a)));
    ScriptVariant destination = value_i32(77), retained = {0}, target = value_i32(VT_STR), probe = value_i32(123);
    ScriptVariant *output = alias ? &input : &destination, *probe_slot = &probe;
    ScriptVariant *arguments[] = {&input, &target};
    ScriptConversionInfo info;
    s_numeric_cache_image cache;
    unsigned char input_before[sizeof(input)], output_before[sizeof(*output)];
    char diagnostics_before[sizeof(diagnostics)];
    const size_t initial_allocations = numeric_live_allocations;
    const ScriptConversionStatus accepted = string_input ? CONVERSION_EXACT : CONVERSION_ROUNDED;
    const char *expected = string_input ? "cache owner" : "0.1";
    unsigned i;
    CHECK(strcache_size == 0);
    for(i = 0; i < population; ++i) CHECK(ScriptVariant_TrySetString(&held[i], "cache owner", 11));
    if(string_input) ScriptVariant_Copy(&input, &held[0]);
    if(population && !alias) ScriptVariant_Copy(&destination, &held[population - 1]);
    memcpy(input_before, &input, sizeof(input)); memcpy(output_before, output, sizeof(*output));
    memcpy(diagnostics_before, diagnostics, sizeof(diagnostics));
    numeric_capture_cache(&cache);

    /* The probe reports a representable result even when the next allocation
     * will fail; allocating that result belongs to the publication step. */
    numeric_begin_allocations(1);
    CHECK(ScriptVariant_TryConvert(&input, VT_STR, NULL, &info) == accepted);
    CHECK(system_check_conversion(arguments, &probe_slot, 2) == S_OK && probe_slot == &probe);
    CHECK(numeric_end_allocations() == 0);
    expect_value(&probe, value_i32(accepted));
    CHECK(memcmp(diagnostics_before, diagnostics, sizeof(diagnostics)) == 0);
    CHECK(memcmp(input_before, &input, sizeof(input)) == 0);
    numeric_expect_cache(&cache);

    numeric_begin_allocations(fail_at);
    CHECK(ScriptVariant_TryConvert(&input, VT_STR, output, &info) == CONVERSION_REJECTED_RESOURCE);
    CHECK(numeric_end_allocations() == fail_at);
    CHECK(info.status == CONVERSION_REJECTED_RESOURCE && info.reason && info.reason[0]);
    CHECK(info.offset == SCRIPT_CONVERSION_NO_OFFSET && !ScriptConversion_IsAccepted(info.status));
    CHECK(memcmp(input_before, &input, sizeof(input)) == 0);
    CHECK(memcmp(output_before, output, sizeof(*output)) == 0);
    numeric_expect_cache(&cache);
    CHECK(memcmp(diagnostics_before, diagnostics, sizeof(diagnostics)) == 0);

    CHECK(ScriptVariant_TryConvert(&input, VT_STR, output, &info) == accepted);
    numeric_expect_string_value(output, expected);
    ScriptVariant_Copy(&retained, output);
    ScriptVariant_Clear(output);
    numeric_expect_string_value(&retained, expected);
    for(i = 0; i < population; ++i)
    {
        numeric_expect_string_value(&held[i], "cache owner");
        ScriptVariant_Clear(&held[i]);
    }
    if(!alias) ScriptVariant_Clear(&input);
    ScriptVariant_Clear(&retained); ScriptVariant_Clear(&destination); ScriptVariant_Clear(&probe);
    StrCache_Clear();
    CHECK(numeric_live_allocations == initial_allocations);
}

static void numeric_string_resource_contract(void)
{
    unsigned failure;
    int alias;
    ScriptVariant input = {0};
    ScriptConversionInfo info;
    s_numeric_cache_image cache;
    unsigned char before[sizeof(input)];
    for(alias = 0; alias <= 1; ++alias)
    {
        for(failure = 1; failure <= 3; ++failure)
        {
            numeric_string_failure_case(0, alias, 0, failure);
            numeric_string_failure_case(64, alias, 0, failure);
        }
        numeric_string_failure_case(2, alias, 0, 1);
    }
    for(failure = 1; failure <= 3; ++failure)
        numeric_string_failure_case(64, 0, 1, failure);
    numeric_string_failure_case(2, 0, 1, 1);

    CHECK(ScriptVariant_TrySetString(&input, "typed garbage is still text", 27));
    memcpy(before, &input, sizeof(before)); numeric_capture_cache(&cache);
    numeric_begin_allocations(1);
    CHECK(ScriptVariant_TryConvert(&input, VT_STR, &input, &info) == CONVERSION_EXACT);
    CHECK(numeric_end_allocations() == 0);
    CHECK(memcmp(before, &input, sizeof(before)) == 0);
    numeric_expect_cache(&cache);
    ScriptVariant_Clear(&input); StrCache_Clear();
    CHECK(numeric_live_allocations == 0);
}

static void numeric_expect_string_conversion(ScriptVariant *input, const char *text,
                                             ScriptConversionStatus expected)
{
    ScriptVariant output = {0}, target = value_i32(VT_STR), probe, strict, retained = {0}, alias = {0};
    ScriptConversionInfo info;
    unsigned char before[sizeof(*input)];
    const int rounding = fegetround(), flags = fetestexcept(FE_ALL_EXCEPT);
    memcpy(before, input, sizeof(before));
    numeric_begin_allocations(1);
    CHECK(ScriptVariant_TryConvert(input, VT_STR, NULL, &info) == expected);
    probe = invoke_two(system_check_conversion, input, &target);
    CHECK(numeric_end_allocations() == 0);
    expect_value(&probe, value_i32(expected));
    CHECK(memcmp(before, input, sizeof(before)) == 0);
    CHECK(ScriptVariant_TryConvert(input, VT_STR, &output, &info) == expected);
    CHECK(info.status == expected && info.offset == SCRIPT_CONVERSION_NO_OFFSET);
    numeric_expect_string_value(&output, text);
    strict = invoke_two(system_convert, input, &target);
    numeric_expect_string_value(&strict, text);
    CHECK(memcmp(before, input, sizeof(before)) == 0);
    ScriptVariant_Copy(&retained, &output); ScriptVariant_Clear(&output);
    numeric_expect_string_value(&retained, text);
    ScriptVariant_Copy(&alias, input);
    CHECK(ScriptVariant_TryConvert(&alias, VT_STR, &alias, &info) == expected);
    numeric_expect_string_value(&alias, text);
    ScriptVariant_Clear(&strict); ScriptVariant_Clear(&retained);
    ScriptVariant_Clear(&alias); ScriptVariant_Clear(&probe);
    CHECK(fegetround() == rounding && fetestexcept(FE_ALL_EXCEPT) == flags);
}

static void numeric_string_allocation_fault(void *context)
{
    numeric_require_diagnostic("string publication failed");
    numeric_require_diagnostic("VT_STR");
    numeric_require_diagnostic("Destination unchanged");
    numeric_begin_allocations(1);
    creator_fault(context);
}

static void numeric_string_locale_contract(void)
{
    static const char *locales[] = {"C", "C.UTF-8", "de_DE.UTF-8", "fr_FR.UTF-8", "de_DE.utf8", "fr_FR.utf8"};
    const char *current = setlocale(LC_NUMERIC, NULL);
    char *saved;
    unsigned i;
    CHECK(current);
    saved = malloc(strlen(current) + 1); CHECK(saved); strcpy(saved, current);
    for(i = 0; i < sizeof(locales) / sizeof(locales[0]); ++i)
    {
        ScriptVariant input = value_decimal(numeric_decimal_from_bits(UINT64_C(0x3fb999999999999a)));
        char active_name[128];
        const char *active = setlocale(LC_NUMERIC, locales[i]);
        if(!active) continue;
        CHECK(strlen(active) < sizeof(active_name)); strcpy(active_name, active);
        numeric_expect_string_conversion(&input, "0.1", CONVERSION_ROUNDED);
        input = value_decimal(numeric_decimal_from_bits(UINT64_C(0x4341c37937e08000)));
        numeric_expect_string_conversion(&input, "1e+16", CONVERSION_EXACT);
        CHECK(strcmp(setlocale(LC_NUMERIC, NULL), active_name) == 0);
    }
    CHECK(setlocale(LC_NUMERIC, saved)); free(saved);
}

static void numeric_string_conversion_contract(void)
{
    static const int modes[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
    static const struct { uint64_t bits; const char *text; ScriptConversionStatus status; } decimals[] = {
        {UINT64_C(0), "0", CONVERSION_EXACT},
        {UINT64_C(0x8000000000000000), "-0", CONVERSION_EXACT},
        {UINT64_C(0x3ff4000000000000), "1.25", CONVERSION_EXACT},
        {UINT64_C(0x3fb999999999999a), "0.1", CONVERSION_ROUNDED},
        {UINT64_C(0x3e60000000000000), "2.9802322387695312e-8", CONVERSION_ROUNDED},
        {UINT64_C(0x3e70000000000000), "5.960464477539063e-8", CONVERSION_ROUNDED},
        {UINT64_C(0x3f1a36e2eb1c432d), "0.0001", CONVERSION_ROUNDED},
        {UINT64_C(0x3ee4f8b588e368f1), "1e-5", CONVERSION_ROUNDED},
        {UINT64_C(0x430c6bf526340000), "1000000000000000", CONVERSION_EXACT},
        {UINT64_C(0x4341c37937e08000), "1e+16", CONVERSION_EXACT},
        {UINT64_C(1), "5e-324", CONVERSION_ROUNDED},
        {UINT64_C(0x7fefffffffffffff), "1.7976931348623157e+308", CONVERSION_ROUNDED}
    };
    const int original_mode = fegetround();
    ScriptVariant input;
    unsigned mode, i;
    fenv_t saved;
    CHECK(feholdexcept(&saved) == 0);
    for(mode = 0; mode < sizeof(modes) / sizeof(modes[0]); ++mode)
    {
        CHECK(fesetround(modes[mode]) == 0);
        CHECK(feraiseexcept(FE_INEXACT) == 0);
        input = value_i32(INT32_MIN); numeric_expect_string_conversion(&input, "-2147483648", CONVERSION_EXACT);
        input = value_i32(INT32_MAX); numeric_expect_string_conversion(&input, "2147483647", CONVERSION_EXACT);
        input = value_i64(INT64_MIN); numeric_expect_string_conversion(&input, "-9223372036854775808", CONVERSION_EXACT);
        input = value_i64(INT64_MAX); numeric_expect_string_conversion(&input, "9223372036854775807", CONVERSION_EXACT);
        input = value_u64(UINT64_MAX); numeric_expect_string_conversion(&input, "18446744073709551615", CONVERSION_EXACT);
        input = value_i64(INT64_C(9007199254740993));
        numeric_expect_string_conversion(&input, "9007199254740993", CONVERSION_EXACT);
        for(i = 0; i < sizeof(decimals) / sizeof(decimals[0]); ++i)
        {
            input = value_decimal(numeric_decimal_from_bits(decimals[i].bits));
            numeric_expect_string_conversion(&input, decimals[i].text, decimals[i].status);
        }
        input = (ScriptVariant){0};
        CHECK(ScriptVariant_TrySetString(&input, "typed garbage is still text", 27));
        numeric_expect_string_conversion(&input, "typed garbage is still text", CONVERSION_EXACT);
        ScriptVariant_Clear(&input);
        CHECK(ScriptVariant_TrySetString(&input, "", 0));
        numeric_expect_string_conversion(&input, "", CONVERSION_EXACT);
        ScriptVariant_Clear(&input);
        input = value_decimal(numeric_decimal_from_bits(UINT64_C(0x7ff0000000000001)));
        numeric_expect_conversion(&input, VT_STR, CONVERSION_REJECTED_NONFINITE, value_i32(0));
        input = value_decimal(numeric_decimal_from_bits(UINT64_C(0xfff0000000000000)));
        numeric_expect_conversion(&input, VT_STR, CONVERSION_REJECTED_NONFINITE, value_i32(0));
        input = (ScriptVariant){0};
        numeric_expect_conversion(&input, VT_STR, CONVERSION_REJECTED_TYPE, value_i32(0));
        input.vt = VT_PTR; input.ptrVal = (void *)(uintptr_t)1;
        numeric_expect_conversion(&input, VT_STR, CONVERSION_REJECTED_TYPE, value_i32(0));
    }
    CHECK(fesetenv(&saved) == 0 && fegetround() == original_mode);
    numeric_string_locale_contract();
    {
        ScriptVariant type = value_i32(VT_STR), *output = &type;
        ScriptVariant *arguments[] = {&input, &type};
        input = value_decimal(1.25);
        CHECK(system_convert(arguments, &output, 2) == S_OK && output == &type);
        numeric_expect_string_value(&type, "1.25");
        numeric_expect_value(&input, value_decimal(1.25));
        ScriptVariant_Clear(&type);
    }
    {
        s_creator_case test = {value_decimal(0.1), value_i32(VT_STR), 1};
        expect_fatal("string output allocation failure", "convert", numeric_string_allocation_fault, &test);
    }
}

static void numeric_string_script_contract(void)
{
    unsigned i;
    run_script_times("void main() { void t = openborconstant(\"VT_STR\"); "
        "void x = convert(0.1, t); void y = x; "
        "observe(convert(1.25, t), convert(0.1, t), convert(-0.0, t), "
        "convert(-9223372036854775808L, t), convert(18446744073709551615ULL, t)); "
        "observe(check_conversion(0.1, t) == openborconstant(\"CONVERSION_ROUNDED\"), "
        "check_conversion(1.25, t) == openborconstant(\"CONVERSION_EXACT\"), "
        "check_conversion(\"typed garbage\", t) == openborconstant(\"CONVERSION_EXACT\")); "
        "x = convert(1.25, t); observe(y, x); "
        "observe(convert(convert(18446744073709551615ULL, t), openborconstant(\"VT_UINTEGER64\"))); }", 2);
    CHECK(observed == 22);
    for(i = 0; i < observed; i += 11)
    {
        numeric_expect_string_value(&observations[i], "1.25");
        numeric_expect_string_value(&observations[i + 1], "0.1");
        numeric_expect_string_value(&observations[i + 2], "-0");
        numeric_expect_string_value(&observations[i + 3], "-9223372036854775808");
        numeric_expect_string_value(&observations[i + 4], "18446744073709551615");
        expect_value(&observations[i + 5], value_i32(1));
        expect_value(&observations[i + 6], value_i32(1));
        expect_value(&observations[i + 7], value_i32(1));
        numeric_expect_string_value(&observations[i + 8], "0.1");
        numeric_expect_string_value(&observations[i + 9], "1.25");
        expect_value(&observations[i + 10], value_u64(UINT64_MAX));
    }
    clear_observations();
}
