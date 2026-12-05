/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Check numeric representation boundaries through production helpers and
 * compiled scripts. Deliberate fatal cases run in separate processes: their
 * shutdown callback verifies the diagnostic and terminates without executing
 * the invalid operation or returning into an interrupted interpreter.
 */
#include <assert.h>
#include <float.h>
#include <fenv.h>
#include <inttypes.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include "scriptcommon.h"
#include "ScriptVariantInteger.h"
#include "NumericText.h"
#include "ImportCache.h"
#undef printf

static unsigned checks, fatal_cases, observed, compiled_programs, script_runs;
#define CHECK(condition) do { ++checks; assert(condition); } while(0)
enum { EXPECTED_FATAL_EXIT = 86, MAX_OBSERVED = 24 };
static ScriptVariant observations[MAX_OBSERVED];
static int expecting_fatal;
static const char *expected_operation;
static const char *expected_case;
static char diagnostics[16384];
static const void *unchanged_address;
static unsigned char unchanged_bytes[sizeof(ScriptVariant)];
static size_t unchanged_size;
static int require_clear_numeric_exceptions;
static const char *required_diagnostic_parts[8];
static unsigned required_diagnostic_count, non_dot_locale_checks;

/* Wrap production allocations at the linker boundary, so conversion can
 * fail at each real allocation without adding engine test hooks. */
enum { NUMERIC_TRACKED_ALLOCATIONS = 32768 };
static void *numeric_allocations[NUMERIC_TRACKED_ALLOCATIONS];
static size_t numeric_live_allocations;
static unsigned numeric_allocation_calls, numeric_allocation_fail_at;
static int numeric_allocation_scope;

void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *pointer, size_t size);
void __real_free(void *pointer);

static void numeric_track_allocation(void *pointer)
{
    if(!pointer) return;
    assert(numeric_live_allocations < NUMERIC_TRACKED_ALLOCATIONS);
    numeric_allocations[numeric_live_allocations++] = pointer;
}

static void numeric_untrack_allocation(void *pointer)
{
    size_t index;
    if(!pointer) return;
    for(index = 0; index < numeric_live_allocations; ++index)
        if(numeric_allocations[index] == pointer)
        {
            numeric_allocations[index] = numeric_allocations[--numeric_live_allocations];
            return;
        }
}

static int numeric_refuse_allocation(void)
{
    if(!numeric_allocation_scope) return 0;
    ++numeric_allocation_calls;
    return numeric_allocation_fail_at && numeric_allocation_calls == numeric_allocation_fail_at;
}

void *__wrap_malloc(size_t size)
{
    void *result;
    if(numeric_refuse_allocation()) return NULL;
    result = __real_malloc(size); numeric_track_allocation(result); return result;
}

void *__wrap_calloc(size_t count, size_t size)
{
    void *result;
    if(numeric_refuse_allocation()) return NULL;
    result = __real_calloc(count, size); numeric_track_allocation(result); return result;
}

void *__wrap_realloc(void *pointer, size_t size)
{
    void *result;
    if(numeric_refuse_allocation()) return NULL;
    numeric_untrack_allocation(pointer);
    result = __real_realloc(pointer, size);
    if(result) numeric_track_allocation(result);
    else if(size) numeric_track_allocation(pointer);
    return result;
}

void __wrap_free(void *pointer)
{
    numeric_untrack_allocation(pointer); __real_free(pointer);
}

static void numeric_begin_allocations(unsigned fail_at)
{
    CHECK(!numeric_allocation_scope);
    numeric_allocation_calls = 0; numeric_allocation_fail_at = fail_at; numeric_allocation_scope = 1;
}

static unsigned numeric_end_allocations(void)
{
    CHECK(numeric_allocation_scope);
    numeric_allocation_scope = 0;
    return numeric_allocation_calls;
}

char packfile[MAX_FILENAME_LEN];
List theFunctionList;
Script *pcurrentscript;
int no_nested_script, no_cmd_compatible;
int BGHEIGHT;
/* Production openborconstant() also exposes animation arrays. These tests
 * exercise only numeric constants, so the unused engine-owned arrays stay
 * NULL instead of replacing the production constant mapper with a mock. */
animation_id_t *animspecials, *animattacks, *animfollows, *animpains, *animfalls;
animation_id_t *animrises, *animriseattacks, *animdies, *animidles, *animwalks;
animation_id_t *animbackwalks, *animups, *animdowns, *animbackpains, *animbackfalls;
animation_id_t *animbackdies, *animbackrises, *animbackriseattacks, *animblkpains;
animation_id_t *animbackblkpains;

void *checkAlloc(void *pointer, size_t size, const char *function, const char *file, int line)
{
    (void)size; (void)function; (void)file; (void)line;
    CHECK(pointer); return pointer;
}

static void append_diagnostic(const char *format, va_list arguments)
{
    size_t used = strlen(diagnostics);
    if(used < sizeof(diagnostics) - 1)
        vsnprintf(diagnostics + used, sizeof(diagnostics) - used, format, arguments);
}

void writeToLogFile(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format); append_diagnostic(format, arguments); va_end(arguments);
}

void borShutdown(int status, const char *format, ...)
{
    va_list arguments;
    unsigned part;
    int has_parts = 1;
    va_start(arguments, format); append_diagnostic(format, arguments); va_end(arguments);
    for(part = 0; part < required_diagnostic_count; ++part)
        if(!required_diagnostic_parts[part] || !strstr(diagnostics, required_diagnostic_parts[part])) has_parts = 0;
    if(expecting_fatal && status != 0 && !observed &&
       has_parts &&
       expected_operation && strstr(diagnostics, expected_operation) &&
       (!require_clear_numeric_exceptions || !fetestexcept(FE_INVALID | FE_DIVBYZERO | FE_OVERFLOW)) &&
       (!unchanged_address || memcmp(unchanged_address, unchanged_bytes, unchanged_size) == 0))
        _Exit(EXPECTED_FATAL_EXIT);
    fprintf(stderr, "Unexpected shutdown for %s (expected operation '%s', status %d):\n%s\n",
        expected_case ? expected_case : "ordinary execution", expected_operation ? expected_operation : "none",
        status, diagnostics);
    _Exit(87);
}

uint64_t timer_uticks(void) { return 1; }
int openpackfile(const char *path, const char *archive) { (void)path; (void)archive; return -1; }
int closepackfile(int handle) { (void)handle; return -1; }
int readpackfile(int handle, void *buffer, int length) { (void)handle; (void)buffer; (void)length; return 0; }
int seekpackfile(int handle, int offset, int origin) { (void)handle; (void)offset; (void)origin; return -1; }
bool Script_MapStringConstants(Instruction *instruction) { (void)instruction; return true; }
#include "script_numeric_engine.inc"

static ScriptVariant value_i32(int32_t value) { ScriptVariant r = {0}; r.vt = VT_INTEGER; r.lVal = value; return r; }
static ScriptVariant value_i64(int64_t value) { ScriptVariant r = {0}; r.vt = VT_INTEGER64; r.llVal = value; return r; }
static ScriptVariant value_u64(uint64_t value) { ScriptVariant r = {0}; r.vt = VT_UINTEGER64; r.ullVal = value; return r; }
static ScriptVariant value_decimal(double value) { ScriptVariant r = {0}; r.vt = VT_DECIMAL; r.dblVal = value; return r; }

static void expect_value(const ScriptVariant *actual, ScriptVariant expected)
{
    if(!actual || actual->vt != expected.vt)
        fprintf(stderr, "Expected variant type %d, received %d.\n", (int)expected.vt, actual ? (int)actual->vt : -1);
    CHECK(actual && actual->vt == expected.vt);
    switch(expected.vt)
    {
        case VT_INTEGER:
            if(actual->lVal != expected.lVal)
                fprintf(stderr, "Expected integer %" PRId32 ", received %" PRId32 ".\n", expected.lVal, actual->lVal);
            CHECK(actual->lVal == expected.lVal); break;
        case VT_INTEGER64:
            if(actual->llVal != expected.llVal)
                fprintf(stderr, "Expected integer64 %" PRId64 ", received %" PRId64 ".\n", expected.llVal, actual->llVal);
            CHECK(actual->llVal == expected.llVal); break;
        case VT_UINTEGER64:
            if(actual->ullVal != expected.ullVal)
                fprintf(stderr, "Expected unsigned64 %" PRIu64 ", received %" PRIu64 ".\n", expected.ullVal, actual->ullVal);
            CHECK(actual->ullVal == expected.ullVal); break;
        case VT_DECIMAL:
            if(actual->dblVal != expected.dblVal)
                fprintf(stderr, "Expected decimal %.17g (%a), received %.17g (%a).\n",
                    expected.dblVal, expected.dblVal, actual->dblVal, actual->dblVal);
            CHECK(actual->dblVal == expected.dblVal); break;
        default: CHECK(0);
    }
}

static HRESULT observe(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    int index;
    CHECK(observed + (unsigned)count <= MAX_OBSERVED);
    for(index = 0; index < count; ++index)
        ScriptVariant_Copy(&observations[observed++], arguments[index]);
    ScriptVariant_Clear(*result); return S_OK;
}

static void clear_observations(void)
{
    unsigned index;
    for(index = 0; index < observed; ++index) ScriptVariant_Clear(&observations[index]);
    observed = 0;
}

static void run_script_times(const char *source, unsigned executions)
{
    Interpreter interpreter;
    Script script = {0};
    char *text = malloc(strlen(source) + 1);
    CHECK(text); strcpy(text, source);
    Interpreter_Init(&interpreter, "numeric-contract.c", &theFunctionList);
    CHECK(SUCCEEDED(Interpreter_ParseText(&interpreter, text, 1, "numeric-contract.c")));
    CHECK(SUCCEEDED(Interpreter_CompileInstructions(&interpreter)));
    free(text); script.pinterpreter = &interpreter; script.initialized = 1;
    ++compiled_programs;
    while(executions--)
    {
        CHECK(Script_Execute(&script)); ++script_runs;
    }
    Interpreter_Clear(&interpreter);
}

static void run_script(const char *source) { run_script_times(source, 1); }

static ScriptVariant invoke_one(SCRIPTFUNCTION function, ScriptVariant *argument)
{
    ScriptVariant result = {0}, *output = &result;
    ScriptVariant *arguments[] = {argument};
    CHECK(function(arguments, &output, 1) == S_OK && output == &result);
    return result;
}

static ScriptVariant invoke_two(SCRIPTFUNCTION function, ScriptVariant *left, ScriptVariant *right)
{
    ScriptVariant result = {0}, *output = &result;
    ScriptVariant *arguments[] = {left, right};
    CHECK(function(arguments, &output, 2) == S_OK && output == &result);
    return result;
}

static void guard_unchanged(const void *address, size_t size)
{
    CHECK(size <= sizeof(unchanged_bytes));
    unchanged_address = address; unchanged_size = size; memcpy(unchanged_bytes, address, size);
}

static void guard_numeric_exceptions(void)
{
    /* Rejection must precede the invalid machine operation, not just detect
     * its exceptional result after the hardware has already evaluated it. */
    CHECK(feclearexcept(FE_ALL_EXCEPT) == 0);
    require_clear_numeric_exceptions = 1;
}

typedef void (*fatal_action)(void *context);
static void expect_fatal(const char *label, const char *operation, fatal_action action, void *context)
{
    pid_t child;
    int status;
    CHECK(!observed);
    fflush(NULL); child = fork(); CHECK(child >= 0);
    if(!child)
    {
        expecting_fatal = 1; expected_operation = operation; expected_case = label;
        diagnostics[0] = 0; unchanged_address = NULL; unchanged_size = 0;
        require_clear_numeric_exceptions = 0;
        required_diagnostic_count = 0;
        action(context);
        fprintf(stderr, "Expected numeric shutdown did not occur: %s\n", label);
        _Exit(88);
    }
    CHECK(waitpid(child, &status, 0) == child);
    if(!WIFEXITED(status) || WEXITSTATUS(status) != EXPECTED_FATAL_EXIT)
        fprintf(stderr, "Fatal case failed: %s (wait status %d)\n", label, status);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == EXPECTED_FATAL_EXIT);
    ++fatal_cases;
}

typedef ScriptVariant *(*binary_function)(ScriptVariant *, ScriptVariant *);
typedef struct s_binary_case { binary_function function; ScriptVariant left, right; } s_binary_case;
static void binary_fault(void *context)
{
    s_binary_case *test = context;
    guard_unchanged(&test->left, sizeof(test->left));
    guard_numeric_exceptions();
    test->function(&test->left, &test->right);
}

static void fatal_binary(const char *label, const char *operation, binary_function function,
    ScriptVariant left, ScriptVariant right)
{
    s_binary_case test = {function, left, right};
    char token[32];
    snprintf(token, sizeof(token), "'%s'", operation);
    expect_fatal(label, token, binary_fault, &test);
}

typedef void (*unary_function)(ScriptVariant *);
typedef struct s_unary_case { unary_function function; ScriptVariant value; } s_unary_case;
static void unary_fault(void *context)
{
    s_unary_case *test = context;
    guard_unchanged(&test->value, sizeof(test->value)); guard_numeric_exceptions();
    test->function(&test->value);
}

static void fatal_unary(const char *label, const char *operation, unary_function function, ScriptVariant value)
{
    s_unary_case test = {function, value};
    char token[32];
    snprintf(token, sizeof(token), "'%s'", operation);
    expect_fatal(label, token, unary_fault, &test);
}

static void increment_post(ScriptVariant *value) { (void)ScriptVariant_Inc_Op2(value); }
static void decrement_post(ScriptVariant *value) { (void)ScriptVariant_Dec_Op2(value); }

typedef struct s_conversion_case { int kind; ScriptVariant value; } s_conversion_case;
static void conversion_fault(void *context)
{
    s_conversion_case *test = context;
    LONG narrow = 123;
    int64_t signed_wide = 123;
    uint64_t unsigned_wide = 123;
    guard_numeric_exceptions();
    if(test->kind == 0)
    {
        guard_unchanged(&narrow, sizeof(narrow)); ScriptVariant_IntegerValue(&test->value, &narrow);
    }
    else if(test->kind == 1)
    {
        guard_unchanged(&signed_wide, sizeof(signed_wide)); ScriptVariant_Integer64Value(&test->value, &signed_wide);
    }
    else if(test->kind == 2)
    {
        guard_unchanged(&unsigned_wide, sizeof(unsigned_wide)); ScriptVariant_Unsigned64Value(&test->value, &unsigned_wide);
    }
    else
    {
        guard_unchanged(&unsigned_wide, sizeof(unsigned_wide)); ScriptVariant_NonnegativeUnsigned64Value(&test->value, &unsigned_wide);
    }
}

static void conversion_contract(void)
{
    static const double narrow_values[] = {0.0, -0.0, 12.75, -12.75, 2147483647.75, -2147483648.75};
    static const int32_t narrow_expected[] = {0, 0, 12, -12, INT32_MAX, INT32_MIN};
    ScriptVariant value;
    LONG narrow;
    int64_t signed_wide;
    uint64_t unsigned_wide;
    double converted;
    unsigned index;
    for(index = 0; index < sizeof(narrow_values) / sizeof(narrow_values[0]); ++index)
    {
        value = value_decimal(narrow_values[index]); narrow = 123;
        CHECK(ScriptVariant_IntegerValue(&value, &narrow) == S_OK && narrow == narrow_expected[index]);
    }
    value = value_decimal(-9223372036854775808.0);
    CHECK(ScriptVariant_Integer64Value(&value, &signed_wide) == S_OK && signed_wide == INT64_MIN);
    value = value_decimal(nextafter(9223372036854775808.0, 0.0));
    CHECK(ScriptVariant_Integer64Value(&value, &signed_wide) == S_OK && signed_wide == INT64_MAX - 1023);
    value = value_decimal(nextafter(18446744073709551616.0, 0.0));
    CHECK(ScriptVariant_Unsigned64Value(&value, &unsigned_wide) == S_OK && unsigned_wide == UINT64_MAX - 2047);
    value = value_decimal(-0.5);
    CHECK(ScriptVariant_Unsigned64Value(&value, &unsigned_wide) == S_OK && unsigned_wide == 0);
    value = value_i64(-1);
    CHECK(ScriptVariant_Unsigned64Value(&value, &unsigned_wide) == S_OK && unsigned_wide == UINT64_MAX);
    value = value_i32(-2);
    CHECK(ScriptVariant_Unsigned64Value(&value, &unsigned_wide) == S_OK && unsigned_wide == UINT64_MAX - 1);
    unsigned_wide = 123;
    CHECK(ScriptVariant_NonnegativeUnsigned64Value(&value, &unsigned_wide) == E_FAIL && unsigned_wide == 123);
    value = value_i64(-1);
    CHECK(ScriptVariant_NonnegativeUnsigned64Value(&value, &unsigned_wide) == E_FAIL && unsigned_wide == 123);
    value = value_decimal(-0.5);
    CHECK(ScriptVariant_NonnegativeUnsigned64Value(&value, &unsigned_wide) == E_FAIL && unsigned_wide == 123);
    value = value_decimal(-0.0);
    CHECK(ScriptVariant_NonnegativeUnsigned64Value(&value, &unsigned_wide) == S_OK && unsigned_wide == 0);
    value = value_u64(UINT64_MAX);
    CHECK(ScriptVariant_NonnegativeUnsigned64Value(&value, &unsigned_wide) == S_OK && unsigned_wide == UINT64_MAX);
    value = value_i64(INT64_C(9007199254740993));
    CHECK(ScriptVariant_DecimalValue(&value, &converted) == S_OK && converted == 9007199254740992.0);
    value = value_u64(UINT64_MAX); signed_wide = 123;
    CHECK(ScriptVariant_Integer64Value(&value, &signed_wide) == E_FAIL && signed_wide == 123);
    value = value_i64((int64_t)INT32_MAX + 1); narrow = 123;
    CHECK(ScriptVariant_IntegerValue(&value, &narrow) == E_FAIL && narrow == 123);
    CHECK(ScriptVariant_IntegerValue(NULL, &narrow) == E_FAIL);
    CHECK(ScriptVariant_Integer64Value(&value, NULL) == E_FAIL);

    for(index = 0; index < 3; ++index)
    {
        static const char *operations[] = {"'integer'", "'integer64'", "'unsigned64'"};
        s_conversion_case test = {(int)index, value_decimal(NAN)};
        expect_fatal("NaN to integer", operations[index], conversion_fault, &test);
        test.value = value_decimal(INFINITY); expect_fatal("positive infinity to integer", operations[index], conversion_fault, &test);
        test.value = value_decimal(-INFINITY); expect_fatal("negative infinity to integer", operations[index], conversion_fault, &test);
        test.value = value_decimal(index == 0 ? 2147483648.0 : index == 1 ? 9223372036854775808.0 : 18446744073709551616.0);
        expect_fatal("upper integer conversion boundary", operations[index], conversion_fault, &test);
        test.value = value_decimal(index == 0 ? -2147483649.0 : index == 1 ? nextafter(-9223372036854775808.0, -INFINITY) : -1.0);
        expect_fatal("lower integer conversion boundary", operations[index], conversion_fault, &test);
    }
    {
        s_conversion_case test = {3, value_decimal(NAN)};
        expect_fatal("nonnegative adapter nonfinite input", "'unsigned64'", conversion_fault, &test);
    }
}

static void integer_to_decimal_contract(void)
{
    static const int modes[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
    static const struct { int64_t value; double expected; } signed_cases[] = {
        {INT64_C(9007199254740991), 0x1.fffffffffffffp52},
        {INT64_C(9007199254740993), 0x1p53},
        {INT64_C(9007199254740995), 0x1.0000000000002p53},
        {-INT64_C(9007199254740993), -0x1p53},
        {-INT64_C(9007199254740995), -0x1.0000000000002p53},
        {INT64_MIN, -0x1p63}, {INT64_MAX, 0x1p63}
    };
    static const struct { uint64_t value; double expected; } unsigned_cases[] = {
        {UINT64_C(9007199254740993), 0x1p53},
        {UINT64_C(9007199254740995), 0x1.0000000000002p53},
        {UINT64_C(0x8000000000000400), 0x1p63},
        {UINT64_C(0x8000000000000c00), 0x1.0000000000002p63},
        {UINT64_MAX, 0x1p64}
    };
    const int original_mode = fegetround();
    unsigned mode, index;
    ScriptVariant value;
    double result;
    CHECK(original_mode != -1);
    for(mode = 0; mode < sizeof(modes) / sizeof(modes[0]); ++mode)
    {
        CHECK(fesetround(modes[mode]) == 0);
        for(index = 0; index < sizeof(signed_cases) / sizeof(signed_cases[0]); ++index)
        {
            value = value_i64(signed_cases[index].value);
            CHECK(ScriptVariant_DecimalValue(&value, &result) == S_OK && result == signed_cases[index].expected);
            CHECK(fegetround() == modes[mode]);
        }
        for(index = 0; index < sizeof(unsigned_cases) / sizeof(unsigned_cases[0]); ++index)
        {
            value = value_u64(unsigned_cases[index].value);
            CHECK(ScriptVariant_DecimalValue(&value, &result) == S_OK && result == unsigned_cases[index].expected);
            CHECK(fegetround() == modes[mode]);
        }
    }
    CHECK(fesetround(original_mode) == 0);
}

static void text_conversion_contract(void)
{
    static const char *invalid_integer[] = {"", " ", "+", "-", "12x", "1.0", "0x10", "1L",
        "18446744073709551616", "-18446744073709551616", "1 2"};
    static const char *invalid_decimal[] = {"", " ", "1.5x", "nan", "inf", "-infinity", "1e9999", "1e-9999", "1,5", "1.0f"};
    ScriptVariant value = value_i32(17), text = {0}, converted;
    unsigned index;
    CHECK(ScriptVariant_ParseIntegerText(&value, " \t-2147483648\r\n", VT_INTEGER) == S_OK);
    expect_value(&value, value_i32(INT32_MIN));
    CHECK(ScriptVariant_ParseIntegerText(&value, "2147483647", VT_INTEGER) == S_OK);
    expect_value(&value, value_i32(INT32_MAX));
    CHECK(ScriptVariant_ParseIntegerText(&value, "2147483648", VT_INTEGER) == E_FAIL);
    expect_value(&value, value_i32(INT32_MAX));
    CHECK(ScriptVariant_ParseIntegerText(&value, "-9223372036854775808", VT_INTEGER64) == S_OK);
    expect_value(&value, value_i64(INT64_MIN));
    CHECK(ScriptVariant_ParseIntegerText(&value, "9223372036854775807", VT_INTEGER64) == S_OK);
    expect_value(&value, value_i64(INT64_MAX));
    CHECK(ScriptVariant_ParseIntegerText(&value, "9223372036854775808", VT_INTEGER64) == E_FAIL);
    expect_value(&value, value_i64(INT64_MAX));
    CHECK(ScriptVariant_ParseIntegerText(&value, "18446744073709551615", VT_UINTEGER64) == S_OK);
    expect_value(&value, value_u64(UINT64_MAX));
    CHECK(ScriptVariant_ParseIntegerText(&value, "-1", VT_UINTEGER64) == S_OK);
    expect_value(&value, value_u64(UINT64_MAX));
    CHECK(ScriptVariant_ParseIntegerText(&value, "-18446744073709551615", VT_UINTEGER64) == S_OK);
    expect_value(&value, value_u64(1));
    for(index = 0; index < sizeof(invalid_integer) / sizeof(invalid_integer[0]); ++index)
    {
        CHECK(ScriptVariant_ParseIntegerText(&value, invalid_integer[index], VT_UINTEGER64) == E_FAIL);
        expect_value(&value, value_u64(1));
    }
    CHECK(ScriptVariant_ParseDecimalText(&value, " \t16777217.0\r\n") == S_OK);
    expect_value(&value, value_decimal(16777217.0));
    for(index = 0; index < sizeof(invalid_decimal) / sizeof(invalid_decimal[0]); ++index)
    {
        CHECK(ScriptVariant_ParseDecimalText(&value, invalid_decimal[index]) == E_FAIL);
        expect_value(&value, value_decimal(16777217.0));
    }
    CHECK(ScriptVariant_TrySetString(&text, "16777217", 8));
    converted = invoke_one(system_string_to_float, &text); expect_value(&converted, value_decimal(16777217.0));
    CHECK(ScriptVariant_TrySetString(&text, " -42 ", 5));
    converted = invoke_one(system_string_to_int, &text); expect_value(&converted, value_i32(-42));
    ScriptVariant_Clear(&text);
}

typedef struct s_creator_case { ScriptVariant value, target; int alias_output; } s_creator_case;
static void creator_fault(void *context)
{
    s_creator_case *test = context;
    ScriptVariant result = value_i32(123), *output = test->alias_output ? &test->value : &result;
    ScriptVariant *arguments[] = {&test->value, &test->target};
    guard_unchanged(output, sizeof(*output));
    (void)system_convert(arguments, &output, 2);
}

static void creator_conversion_contract(void)
{
    ScriptVariant value = {0}, target = value_i32(VT_INTEGER64), result;
    ScriptVariant *output, *arguments[] = {&value, &target};
    s_creator_case test;
    CHECK(ScriptVariant_TrySetString(&value, "9223372036854775807", 19));
    result = invoke_two(system_convert, &value, &target); expect_value(&result, value_i64(INT64_MAX));
    CHECK(ScriptVariant_TrySetString(&value, "18446744073709551615", 20));
    target = value_i32(VT_UINTEGER64); output = &value;
    CHECK(system_convert(arguments, &output, 2) == S_OK && output == &value);
    expect_value(&value, value_u64(UINT64_MAX));
    target = value_i32(VT_DECIMAL); result = invoke_two(system_convert, &value, &target);
    expect_value(&result, value_decimal(0x1p64));
    value = value_i32(-1); target = value_i32(VT_UINTEGER64);
    result = invoke_two(system_convert, &value, &target); expect_value(&result, value_u64(UINT64_MAX));
    value = value_decimal(-7.75); target = value_i32(VT_INTEGER);
    result = invoke_two(system_convert, &value, &target); expect_value(&result, value_i32(-7));
    test.value = value_u64(UINT64_MAX); test.target = value_i32(VT_INTEGER64); test.alias_output = 0;
    expect_fatal("creator signed narrowing", "'convert'", creator_fault, &test);
    test.value = value_i32(1); test.target = value_i32(VT_PTR);
    expect_fatal("creator unsupported reference target", "'convert'", creator_fault, &test);
    test.target = value_decimal(VT_INTEGER);
    expect_fatal("creator noninteger type tag", "'convert'", creator_fault, &test);
    test.value = value_decimal(NAN); test.target = value_i32(VT_DECIMAL);
    expect_fatal("creator nonfinite decimal", "'convert'", creator_fault, &test);
    test.value = value_i32(0); test.target = value_i32(VT_INTEGER64); test.alias_output = 1;
    CHECK(ScriptVariant_TrySetString(&test.value, "42trailing", 10));
    expect_fatal("creator malformed text with aliased destination", "'convert'", creator_fault, &test);
    ScriptVariant_Clear(&test.value);
}

static void arithmetic_contract(void)
{
    ScriptVariant left = value_i32(INT32_MAX), right = value_i32(0), value;
    expect_value(ScriptVariant_Add(&left, &right), value_i32(INT32_MAX));
    left = value_i32(INT32_MIN); expect_value(ScriptVariant_Sub(&left, &right), value_i32(INT32_MIN));
    left = value_i32(INT32_MAX); right = value_i64(1);
    expect_value(ScriptVariant_Add(&left, &right), value_i64((int64_t)INT32_MAX + 1));
    left = value_u64(UINT64_MAX); right = value_u64(1);
    expect_value(ScriptVariant_Add(&left, &right), value_u64(0));
    left = value_u64(0); expect_value(ScriptVariant_Sub(&left, &right), value_u64(UINT64_MAX));
    left = value_u64(UINT64_MAX); right = value_u64(2);
    expect_value(ScriptVariant_Mul(&left, &right), value_u64(UINT64_MAX - 1));
    left = value_i64(-1); right = value_u64(1);
    expect_value(ScriptVariant_Add(&left, &right), value_u64(0));
    right = value_u64(UINT64_MAX);
    CHECK(ScriptVariant_Eq(&left, &right)->lVal == 1);
    CHECK(ScriptVariant_Ne(&left, &right)->lVal == 0);
    CHECK(ScriptVariant_Lt(&left, &right)->lVal == 0 && ScriptVariant_Ge(&left, &right)->lVal == 1);
    left = value_i32(-7); right = value_i32(3);
    expect_value(ScriptVariant_Div(&left, &right), value_i32(-2));
    expect_value(ScriptVariant_Mod(&left, &right), value_i32(-1));
    left = value_decimal(2.25); right = value_i64(1);
    expect_value(ScriptVariant_Add(&left, &right), value_decimal(3.25));
    left = value_decimal(DBL_MAX); right = value_decimal(0.5);
    expect_value(ScriptVariant_Mul(&left, &right), value_decimal(DBL_MAX * 0.5));
    left = value_decimal(DBL_MAX / 2); right = value_decimal(2.0);
    expect_value(ScriptVariant_Mul(&left, &right), value_decimal(DBL_MAX));
    left = value_decimal(DBL_MAX); right = value_decimal(1.0);
    expect_value(ScriptVariant_Div(&left, &right), value_decimal(DBL_MAX));
    left = value_decimal(-DBL_MAX); right = value_decimal(-1.0);
    expect_value(ScriptVariant_Div(&left, &right), value_decimal(DBL_MAX));
    left = value_decimal(-DBL_MAX); right = value_decimal(DBL_MAX);
    expect_value(ScriptVariant_Add(&left, &right), value_decimal(0.0));
    value = value_u64(UINT64_MAX); ScriptVariant_Inc_Op(&value); expect_value(&value, value_u64(0));
    ScriptVariant_Dec_Op(&value); expect_value(&value, value_u64(UINT64_MAX));
    expect_value(ScriptVariant_Inc_Op2(&value), value_u64(UINT64_MAX)); expect_value(&value, value_u64(0));
    expect_value(ScriptVariant_Dec_Op2(&value), value_u64(0)); expect_value(&value, value_u64(UINT64_MAX));
    value = value_u64(1); ScriptVariant_Neg(&value); expect_value(&value, value_u64(UINT64_MAX));
    value = value_i32(INT32_MAX - 1); ScriptVariant_Inc_Op(&value); expect_value(&value, value_i32(INT32_MAX));
    value = value_i64(INT64_MIN + 1); ScriptVariant_Dec_Op(&value); expect_value(&value, value_i64(INT64_MIN));
    value = value_i32(INT32_MIN + 1); ScriptVariant_Neg(&value); expect_value(&value, value_i32(INT32_MAX));

    fatal_binary("signed32 addition overflow", "+", ScriptVariant_Add, value_i32(INT32_MAX), value_i32(1));
    fatal_binary("signed64 addition overflow", "+", ScriptVariant_Add, value_i64(INT64_MAX), value_i64(1));
    fatal_binary("signed32 subtraction overflow", "-", ScriptVariant_Sub, value_i32(INT32_MIN), value_i32(1));
    fatal_binary("signed64 subtraction overflow", "-", ScriptVariant_Sub, value_i64(INT64_MIN), value_i64(1));
    fatal_binary("signed32 multiplication overflow", "*", ScriptVariant_Mul, value_i32(INT32_MAX), value_i32(2));
    fatal_binary("signed64 multiplication overflow", "*", ScriptVariant_Mul, value_i64(INT64_MAX), value_i64(2));
    fatal_binary("signed32 division overflow", "/", ScriptVariant_Div, value_i32(INT32_MIN), value_i32(-1));
    fatal_binary("signed64 division overflow", "/", ScriptVariant_Div, value_i64(INT64_MIN), value_i64(-1));
    fatal_binary("signed32 remainder overflow", "%", ScriptVariant_Mod, value_i32(INT32_MIN), value_i32(-1));
    fatal_binary("signed64 remainder overflow", "%", ScriptVariant_Mod, value_i64(INT64_MIN), value_i64(-1));
    fatal_binary("signed division zero", "/", ScriptVariant_Div, value_i32(1), value_i32(0));
    fatal_binary("unsigned division zero", "/", ScriptVariant_Div, value_u64(1), value_u64(0));
    fatal_binary("unsigned remainder zero", "%", ScriptVariant_Mod, value_u64(1), value_u64(0));
    fatal_binary("decimal division zero", "/", ScriptVariant_Div, value_decimal(1.0), value_decimal(0.0));
    fatal_binary("decimal remainder operands", "%", ScriptVariant_Mod, value_decimal(3.0), value_i32(2));
    fatal_binary("decimal multiplication overflow", "*", ScriptVariant_Mul, value_decimal(DBL_MAX), value_decimal(2.0));
    fatal_binary("decimal adjacent multiplication overflow", "*", ScriptVariant_Mul, value_decimal(DBL_MAX), value_decimal(nextafter(1.0, INFINITY)));
    fatal_binary("decimal adjacent division overflow", "/", ScriptVariant_Div, value_decimal(DBL_MAX), value_decimal(nextafter(1.0, 0.0)));
    fatal_binary("decimal negative division overflow", "/", ScriptVariant_Div, value_decimal(-DBL_MAX), value_decimal(nextafter(1.0, 0.0)));
    fatal_binary("decimal addition overflow", "+", ScriptVariant_Add, value_decimal(DBL_MAX), value_decimal(DBL_MAX));
    fatal_binary("decimal positive addition beyond maximum", "+", ScriptVariant_Add, value_decimal(DBL_MAX), value_decimal(1.0));
    fatal_binary("decimal negative addition beyond maximum", "+", ScriptVariant_Add, value_decimal(-DBL_MAX), value_decimal(-1.0));
    fatal_binary("decimal subtraction beyond maximum", "-", ScriptVariant_Sub, value_decimal(DBL_MAX), value_decimal(-1.0));
    fatal_binary("nonfinite arithmetic operand", "+", ScriptVariant_Add, value_decimal(NAN), value_i32(1));
    value.vt = VT_EMPTY;
    fatal_binary("empty arithmetic operand", "*", ScriptVariant_Mul, value, value_i32(1));
    fatal_unary("signed32 increment overflow", "++", ScriptVariant_Inc_Op, value_i32(INT32_MAX));
    fatal_unary("signed64 postincrement overflow", "++", increment_post, value_i64(INT64_MAX));
    fatal_unary("signed32 decrement overflow", "--", ScriptVariant_Dec_Op, value_i32(INT32_MIN));
    fatal_unary("signed64 postdecrement overflow", "--", decrement_post, value_i64(INT64_MIN));
    fatal_unary("signed32 negation overflow", "unary -", ScriptVariant_Neg, value_i32(INT32_MIN));
    fatal_unary("signed64 negation overflow", "unary -", ScriptVariant_Neg, value_i64(INT64_MIN));
}

static void shift_contract(void)
{
    ScriptVariant left = value_i32(1), right = value_i32(30);
    expect_value(ScriptVariant_Shl(&left, &right), value_i32(INT32_C(1073741824)));
    left = value_i64(1); right = value_i32(62); expect_value(ScriptVariant_Shl(&left, &right), value_i64(INT64_C(4611686018427387904)));
    left = value_u64(UINT64_MAX); right = value_i32(1); expect_value(ScriptVariant_Shl(&left, &right), value_u64(UINT64_MAX - 1));
    left = value_i32(-1); expect_value(ScriptVariant_Shr(&left, &right), value_i32(-1));
    left = value_i32(INT32_MIN); right = value_i32(31); expect_value(ScriptVariant_Shr(&left, &right), value_i32(-1));
    left = value_i64(INT64_MIN); right = value_i32(63); expect_value(ScriptVariant_Shr(&left, &right), value_i64(-1));
    left = value_u64(UINT64_MAX); expect_value(ScriptVariant_Shr(&left, &right), value_u64(1));
    fatal_binary("negative shift count", "<<", ScriptVariant_Shl, value_i32(1), value_i32(-1));
    fatal_binary("signed32 shift count width", "<<", ScriptVariant_Shl, value_i32(1), value_i32(32));
    fatal_binary("unsigned64 shift count width", ">>", ScriptVariant_Shr, value_u64(1), value_i32(64));
    fatal_binary("signed32 left shift overflow", "<<", ScriptVariant_Shl, value_i32(1), value_i32(31));
    fatal_binary("signed64 left shift overflow", "<<", ScriptVariant_Shl, value_i64(1), value_i32(63));
    fatal_binary("negative signed left shift", "<<", ScriptVariant_Shl, value_i64(-1), value_i32(0));
    fatal_binary("decimal left shift operand", "<<", ScriptVariant_Shl, value_decimal(1.0), value_i32(1));
    fatal_binary("decimal shift count", ">>", ScriptVariant_Shr, value_i32(1), value_decimal(1.0));
    fatal_binary("decimal bitwise operand", "|", ScriptVariant_Bit_Or, value_decimal(1.0), value_i32(1));
    fatal_unary("decimal bitwise complement", "~", ScriptVariant_Bitwise_Not, value_decimal(1.0));
    left.vt = VT_PTR; left.ptrVal = NULL; right = left;
    fatal_binary("opaque pointer ordering", "<", ScriptVariant_Lt, left, right);
    fatal_binary("opaque pointer inclusive ordering", ">=", ScriptVariant_Ge, left, right);
}

typedef struct s_native_case { SCRIPTFUNCTION function; ScriptVariant value; } s_native_case;
static void native_fault(void *context)
{
    s_native_case *test = context;
    (void)invoke_one(test->function, &test->value);
}

static void math_arity_contract(void)
{
    static const struct { SCRIPTFUNCTION function; int count; } functions[] = {
        {math_sin, 1}, {math_cos, 1}, {math_scos, 1}, {math_sqrt, 1},
        {math_pow, 2}, {math_asin, 1}, {math_ssin, 1}, {math_acos, 1},
        {math_atan, 1}, {math_atan2, 2}, {math_angle, 2}, {math_floor, 1},
        {math_ceil, 1}, {math_trunc, 1}, {math_round, 1}, {math_abs, 1}
    };
    unsigned index;
    int missing;
    ScriptVariant value = value_i32(1), result, original = value_i32(123), *output;
    ScriptVariant *arguments[] = {&value, &value, &value};
    for(index = 0; index < sizeof(functions) / sizeof(functions[0]); ++index)
    {
        SCRIPTFUNCTION function = functions[index].function;
        int count = functions[index].count;
        result = original; output = &result;
        CHECK(function(arguments, &output, count - 1) == E_FAIL && output == &result);
        CHECK(memcmp(&result, &original, sizeof(result)) == 0);
        CHECK(function(arguments, &output, count + 1) == E_FAIL && output == &result);
        CHECK(memcmp(&result, &original, sizeof(result)) == 0);
        for(missing = 0; missing < count; ++missing)
        {
            arguments[missing] = NULL;
            CHECK(function(arguments, &output, count) == E_FAIL && output == &result);
            CHECK(memcmp(&result, &original, sizeof(result)) == 0);
            arguments[missing] = &value;
        }
        CHECK(function(NULL, &output, count) == E_FAIL && output == &result);
        CHECK(memcmp(&result, &original, sizeof(result)) == 0);
        CHECK(function(arguments, NULL, count) == E_FAIL);
        CHECK(memcmp(&result, &original, sizeof(result)) == 0);
        output = NULL;
        CHECK(function(arguments, &output, count) == E_FAIL && output == NULL);
        CHECK(memcmp(&result, &original, sizeof(result)) == 0);
    }
}

static void math_contract(void)
{
    static SCRIPTFUNCTION functions[] = {math_trunc, math_floor, math_ceil};
    static const char *names[] = {"trunc", "floor", "ceil"};
    ScriptVariant value, result;
    unsigned index;
    for(index = 0; index < 3; ++index)
    {
        s_native_case test;
        value = value_i64(INT64_C(9007199254740993)); result = invoke_one(functions[index], &value); expect_value(&result, value);
        value = value_u64(UINT64_MAX); result = invoke_one(functions[index], &value); expect_value(&result, value);
        value = value_decimal(3000000000.0); result = invoke_one(functions[index], &value); expect_value(&result, value_i64(INT64_C(3000000000)));
        value = value_decimal(-9223372036854775808.0); result = invoke_one(functions[index], &value); expect_value(&result, value_i64(INT64_MIN));
        value = value_decimal(9223372036854775808.0); result = invoke_one(functions[index], &value); expect_value(&result, value_u64(UINT64_C(9223372036854775808)));
        test.function = functions[index]; test.value = value_decimal(NAN); expect_fatal("nonfinite integer math result", names[index], native_fault, &test);
        test.value = value_decimal(18446744073709551616.0); expect_fatal("unrepresentable integer math result", names[index], native_fault, &test);
    }
    value = value_decimal(-1.75); result = invoke_one(math_trunc, &value); expect_value(&result, value_i32(-1));
    result = invoke_one(math_floor, &value); expect_value(&result, value_i32(-2));
    result = invoke_one(math_ceil, &value); expect_value(&result, value_i32(-1));
    {
        ScriptVariant base = value_i32(-2), exponent = value_i32(3);
        result = invoke_two(math_pow, &base, &exponent); expect_value(&result, value_i32(-8));
        exponent = value_i32(2); result = invoke_two(math_pow, &base, &exponent); expect_value(&result, value_i32(4));
        base = value_i32(2); exponent = value_i32(-1);
        result = invoke_two(math_pow, &base, &exponent); expect_value(&result, value_decimal(0.5));
    }
    {
        static SCRIPTFUNCTION angles[] = {math_ssin, math_scos};
        ScriptVariant *output, *arguments[] = {&value}, original;
        for(index = 0; index < 2; ++index)
        {
            value = value_decimal(123.5);
            result = invoke_one(angles[index], &value);
            expect_value(&result, value_decimal(index == 0 ?
                sin(value.dblVal * M_PI / 180.0) : cos(value.dblVal * M_PI / 180.0)));
            value = value_decimal(DBL_MAX); result = value_i32(123); original = result; output = &result;
            CHECK(angles[index](arguments, &output, 1) == E_FAIL && output == NULL);
            CHECK(memcmp(&result, &original, sizeof(result)) == 0);
            value = value_decimal(-DBL_MAX); output = &result;
            CHECK(angles[index](arguments, &output, 1) == E_FAIL && output == NULL);
            CHECK(memcmp(&result, &original, sizeof(result)) == 0);
        }
    }
}

static void compiled_fault(void *context) { run_script(context); }

static void oversized_literal_contract(void)
{
    const char *prefix = "void main() { observe(";
    char source[2 * MAX_TOKEN_LENGTH + 64];
    unsigned test;
    for(test = 0; test < 3; ++test)
    {
        Interpreter interpreter;
        size_t used = test == 2 ? 0 : strlen(prefix);
        size_t digits = test == 1 ? MAX_TOKEN_LENGTH : 2 * MAX_TOKEN_LENGTH;
        memcpy(source, prefix, used);
        if(test == 1) source[used++] = '-';
        memset(source + used, '0', digits); source[used + digits - 1] = '1'; used += digits;
        strcpy(source + used, test == 2 ? "\nvoid main() { observe(0); }\n" : "); }");
        Interpreter_Init(&interpreter, "numeric-token-boundary.c", &theFunctionList);
        /* Malformed input must terminate parsing. Bound a future lexer retry
         * regression so the fixture cannot hang indefinitely in CI. */
        alarm(10);
        CHECK(FAILED(Interpreter_ParseText(&interpreter, source, 1, "numeric-token-boundary.c")));
        alarm(0);
        CHECK(!observed);
        Interpreter_Clear(&interpreter);
    }
}

static void preprocessor_contract(void)
{
    static const struct { const char *expression; int expected; } accepted[] = {
        {"1 || (1 / 0)", 1}, {"0 && (1 / 0)", 0},
        {"(-1 == 18446744073709551615U)", 1},
        {"(18446744073709551615U + 1U) == 0", 1},
        {"(0U - 1U) == 18446744073709551615U", 1},
        {"(18446744073709551615U * 2U) == 18446744073709551614U", 1},
        {"((-9223372036854775807LL - 1) >> 63) == -1", 1},
        {"(1LL << 62) > 0", 1},
        {"0x8000000000000000 > 9223372036854775807LL", 1},
        {"(-7 / 3 == -2) && (-7 % 3 == -1)", 1},
        {"(0 || 0 || 3) && (1 && 2)", 1},
        {"0 && (1 << 64)", 0}
    };
    static const struct { const char *expression, *token; } rejected[] = {
        {"9223372036854775807LL + 1", "+"}, {"(-9223372036854775807LL - 1) - 1", "-"},
        {"9223372036854775807LL * 2", "*"}, {"(-9223372036854775807LL - 1) / -1", "/"},
        {"(-9223372036854775807LL - 1) % -1", "%"}, {"-(-9223372036854775807LL - 1)", "-"},
        {"1 / 0", "/"}, {"1 % 0", "%"}, {"1 << 64", "<<"}, {"1 >> -1", ">>"}, {"(-1) << 0", "<<"}, {"1 << 63", "<<"},
        {"9223372036854775808", "9223372036854775808"}, {"0 && 18446744073709551616U", "18446744073709551616U"}
    };
    char source[4096];
    size_t used = 0;
    unsigned index, repeat;
    int written;
    written = snprintf(source, sizeof(source), "void main() {\n"); CHECK(written > 0);
    used = (size_t)written;
    for(index = 0; index < sizeof(accepted) / sizeof(accepted[0]); ++index)
    {
        written = snprintf(source + used, sizeof(source) - used,
            "#if %s\nobserve(1);\n#else\nobserve(0);\n#endif\n", accepted[index].expression);
        CHECK(written > 0 && (size_t)written < sizeof(source) - used); used += (size_t)written;
    }
    CHECK(used + 3 <= sizeof(source)); strcpy(source + used, "}\n");
    run_script_times(source, 2); CHECK(observed == 24);
    for(repeat = 0; repeat < 2; ++repeat)
        for(index = 0; index < sizeof(accepted) / sizeof(accepted[0]); ++index)
            expect_value(&observations[repeat * 12 + index], value_i32(accepted[index].expected));
    clear_observations();
    run_script_times("void main() {\n#if 1\nobserve(7);\n#elif (1 / 0)\nobserve(9);\n#endif\n"
        "#if 0\n#if (1 / 0)\nobserve(99);\n#endif\n#endif\n}\n", 2);
    CHECK(observed == 2); expect_value(&observations[0], value_i32(7)); expect_value(&observations[1], value_i32(7));
    clear_observations();
    for(index = 0; index < sizeof(rejected) / sizeof(rejected[0]); ++index)
    {
        char diagnostic[128];
        written = snprintf(source, sizeof(source), "#if %s\n#endif\nvoid main() { observe(0); }\n", rejected[index].expression);
        CHECK(written > 0 && (size_t)written < sizeof(source));
        snprintf(diagnostic, sizeof(diagnostic), "Script preprocessor numeric error in '%s'", rejected[index].token);
        expect_fatal(rejected[index].expression, diagnostic, compiled_fault, source);
    }
}

static void compiled_logical_contract(void)
{
    unsigned index;
    run_script_times("void main() { observe(0 && (1 / 0), 1 || (1 / 0), 1 && (4 / 2), "
        "0 || (4 / 2), 0 || 1 && 0, 0 && 0 || 1, 0 || 0 || 3, 1 && 2 && 0); }", 2);
    CHECK(observed == 16);
    for(index = 0; index < observed; index += 8)
    {
        expect_value(&observations[index + 0], value_i32(0)); expect_value(&observations[index + 1], value_i32(1));
        expect_value(&observations[index + 2], value_i32(1)); expect_value(&observations[index + 3], value_i32(1));
        expect_value(&observations[index + 4], value_i32(0)); expect_value(&observations[index + 5], value_i32(1));
        expect_value(&observations[index + 6], value_i32(1)); expect_value(&observations[index + 7], value_i32(0));
    }
    clear_observations();
    run_script_times("void main() { void x = 0; void z = 0 && ++x; observe(z, x); "
        "z = 1 || ++x; observe(z, x); z = 1 && ++x; observe(z, x); "
        "z = 0 || ++x; observe(z, x); observe(0 && (1 || ++x), 1 || (0 && ++x), x); }", 2);
    CHECK(observed == 22);
    for(index = 0; index < observed; index += 11)
    {
        expect_value(&observations[index + 0], value_i32(0)); expect_value(&observations[index + 1], value_i32(0));
        expect_value(&observations[index + 2], value_i32(1)); expect_value(&observations[index + 3], value_i32(0));
        expect_value(&observations[index + 4], value_i32(1)); expect_value(&observations[index + 5], value_i32(1));
        expect_value(&observations[index + 6], value_i32(1)); expect_value(&observations[index + 7], value_i32(2));
        expect_value(&observations[index + 8], value_i32(0)); expect_value(&observations[index + 9], value_i32(1));
        expect_value(&observations[index + 10], value_i32(2));
    }
    clear_observations();
    /* Both paths reuse the same compiled result slots across loop iterations. */
    run_script_times("void main() { void x; for(x = 1; x >= 0; x--) observe(x && 2, x || 7); }", 2);
    CHECK(observed == 8);
    for(index = 0; index < observed; index += 4)
    {
        expect_value(&observations[index + 0], value_i32(1)); expect_value(&observations[index + 1], value_i32(1));
        expect_value(&observations[index + 2], value_i32(0)); expect_value(&observations[index + 3], value_i32(1));
    }
    clear_observations();
    expect_fatal("compiled required logical-and right operand", "'/'", compiled_fault,
        "void main() { void x = 1 && (1 / 0); observe(x); }");
    expect_fatal("compiled required logical-or right operand", "'/'", compiled_fault,
        "void main() { void x = 0 || (1 / 0); observe(x); }");
}

static void compiled_contract(void)
{
    char source[1024];
    unsigned index;
    run_script("void main() { observe(1, 1u, 1L, 1LL, 0x1U, -1u, -1L, -2147483648, "
        "-9223372036854775808L, 1e3f, 1.0e3L, -1LL, -1ULL, 1e-3, 1.0f); }");
    CHECK(observed == 15);
    expect_value(&observations[0], value_i32(1)); expect_value(&observations[1], value_u64(1));
    expect_value(&observations[2], value_i64(1)); expect_value(&observations[3], value_i64(1));
    expect_value(&observations[4], value_u64(1)); expect_value(&observations[5], value_u64(UINT64_MAX));
    expect_value(&observations[6], value_i64(-1)); expect_value(&observations[7], value_i32(INT32_MIN));
    expect_value(&observations[8], value_i64(INT64_MIN)); expect_value(&observations[9], value_decimal(1000.0));
    expect_value(&observations[10], value_decimal(1000.0)); expect_value(&observations[11], value_i64(-1));
    expect_value(&observations[12], value_u64(UINT64_MAX)); expect_value(&observations[13], value_decimal(0.001));
    expect_value(&observations[14], value_decimal(1.0)); clear_observations();
    run_script("void main() { void x = 2147483647; void wide = 1L; "
        "observe(x + wide, 18446744073709551615u + 1u, -1L + 1u, -1 >> 1, "
        "trunc(9007199254740993L), string_to_float(\"16777217\"), string_to_int(\"2147483647\")); }");
    CHECK(observed == 7);
    expect_value(&observations[0], value_i64(INT64_C(2147483648)));
    expect_value(&observations[1], value_u64(0)); expect_value(&observations[2], value_u64(0));
    expect_value(&observations[3], value_i32(-1)); expect_value(&observations[4], value_i64(INT64_C(9007199254740993)));
    expect_value(&observations[5], value_decimal(16777217.0)); expect_value(&observations[6], value_i32(INT32_MAX));
    clear_observations();
    snprintf(source, sizeof(source), "void main() { observe(convert(\"9007199254740993\", %u), "
        "convert(\"18446744073709551615\", %u), convert(-1, %u), convert(\"16777217\", %u)); }",
        (unsigned)VT_INTEGER64, (unsigned)VT_UINTEGER64, (unsigned)VT_UINTEGER64, (unsigned)VT_DECIMAL);
    run_script(source); CHECK(observed == 4);
    expect_value(&observations[0], value_i64(INT64_C(9007199254740993)));
    expect_value(&observations[1], value_u64(UINT64_MAX)); expect_value(&observations[2], value_u64(UINT64_MAX));
    expect_value(&observations[3], value_decimal(16777217.0)); clear_observations();
    run_script_times("void main() { observe(!0.5, !0.0, !18446744073709551615ULL, !\"\", !\"x\", "
        "+9007199254740993L, +18446744073709551615u, - -1, ~1); }", 2);
    CHECK(observed == 18);
    for(index = 0; index < observed; index += 9)
    {
        expect_value(&observations[index + 0], value_i32(0)); expect_value(&observations[index + 1], value_i32(1));
        expect_value(&observations[index + 2], value_i32(0)); expect_value(&observations[index + 3], value_i32(1));
        expect_value(&observations[index + 4], value_i32(0)); expect_value(&observations[index + 5], value_i64(INT64_C(9007199254740993)));
        expect_value(&observations[index + 6], value_u64(UINT64_MAX)); expect_value(&observations[index + 7], value_i32(1));
        expect_value(&observations[index + 8], value_i32(-2));
    }
    clear_observations();
    run_script_times("void main() { void x = 7; observe(-x, x, ~x, x, !x, x, +x, x); }", 2);
    CHECK(observed == 16);
    for(index = 0; index < observed; index += 8)
    {
        expect_value(&observations[index + 0], value_i32(-7)); expect_value(&observations[index + 1], value_i32(7));
        expect_value(&observations[index + 2], value_i32(-8)); expect_value(&observations[index + 3], value_i32(7));
        expect_value(&observations[index + 4], value_i32(0)); expect_value(&observations[index + 5], value_i32(7));
        expect_value(&observations[index + 6], value_i32(7)); expect_value(&observations[index + 7], value_i32(7));
    }
    clear_observations();
    expect_fatal("compiled signed addition overflow", "+", compiled_fault,
        "void main() { void x = 2147483647; void y = 1; void z = x + y; observe(z); }");
    expect_fatal("compiled signed increment overflow", "++", compiled_fault,
        "void main() { void x = 9223372036854775807L; x++; observe(x); }");
    expect_fatal("compiled division zero", "/", compiled_fault,
        "void main() { void x = 8; void y = 0; void z = x / y; observe(z); }");
    expect_fatal("compiled invalid shift", "<<", compiled_fault,
        "void main() { void x = 1; void y = 32; void z = x << y; observe(z); }");
    expect_fatal("compiled native conversion failure", "string_to_int", compiled_fault,
        "void main() { void x = string_to_int(\"2147483648\"); observe(x); }");
    expect_fatal("compiled invalid numeric text", "string_to_float", compiled_fault,
        "void main() { void x = string_to_float(\"2.5trailing\"); observe(x); }");
    expect_fatal("compiled degree conversion overflow", "There's an exception", compiled_fault,
        "void main() { void x = ssin(1.7976931348623157e308); observe(x); }");
    expect_fatal("compiled missing unary math argument", "There's an exception", compiled_fault,
        "void main() { void x = trunc(); observe(x); }");
    expect_fatal("compiled missing binary math argument", "There's an exception", compiled_fault,
        "void main() { void x = pow(2); observe(x); }");
    snprintf(source, sizeof(source), "void main() { void x = convert(\"9223372036854775808\", %u); observe(x); }",
        (unsigned)VT_INTEGER64);
    expect_fatal("compiled creator conversion range failure", "convert", compiled_fault, source);
    expect_fatal("compiled unary plus type failure", "'unary +'", compiled_fault,
        "void main() { void x = +\"x\"; observe(x); }");
    expect_fatal("compiled repeated minimum negation", "'unary -'", compiled_fault,
        "void main() { void x = - -9223372036854775808L; observe(x); }");
}

#include "test_numeric_conversion_status.inc"
#include "test_numeric_string_conversions.inc"
#include "test_script_decimal_arithmetic.inc"
#include "test_script_numeric_scope.inc"

int main(void)
{
    numeric_string_resource_contract();
    List_Init(&theFunctionList); ImportCache_Init(&theFunctionList);
#include "script_numeric_registration.inc"
    List_InsertAfter(&theFunctionList, (void *)observe, "observe");
    /* Resolve the creator-facing constants through the actual compiled VM. */
    run_script("void main() { observe(openborconstant(\"SCRIPT_PROFILER_NONE\"), "
        "openborconstant(\"SCRIPT_PROFILER_FLOAT_CARRIER\"), "
        "openborconstant(\"SCRIPT_PROFILER_ALL\")); }");
    CHECK(observed == 3);
    expect_value(&observations[0], value_i32(0));
    expect_value(&observations[1], value_i32(1));
    expect_value(&observations[2], value_i32(SCRIPT_PROFILER_ALL));
    clear_observations();
    conversion_contract(); integer_to_decimal_contract(); text_conversion_contract(); creator_conversion_contract();
    numeric_conversion_status_contract(); numeric_text_bit_contract(); numeric_text_locale_contract();
    numeric_status_script_contract(); numeric_conversion_diagnostics_contract();
    numeric_string_conversion_contract(); numeric_string_script_contract();
    numeric_decimal_arithmetic_contract();
    numeric_execution_scope_contract();
    arithmetic_contract(); shift_contract(); math_arity_contract(); math_contract(); compiled_contract(); compiled_logical_contract();
    oversized_literal_contract(); preprocessor_contract();
    clear_observations(); ImportCache_Clear(); List_Clear(&theFunctionList); StrCache_Clear();
    CHECK(numeric_live_allocations == 0);
    printf("Script numeric contract tests passed (%u checks, %u expected fatal cases, %u compiled programs / %u successful executions, %u non-dot locale checks).\n",
        checks, fatal_cases, compiled_programs, script_runs, non_dot_locale_checks);
    return 0;
}
