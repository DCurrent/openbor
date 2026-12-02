/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Exercise exact node identities and continuation states through production
 * wrappers, constants and compiled scripts. Private core access reaches
 * full-width identity limits without adding a runtime testing interface.
 */
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Include before script headers so legacy safealloc macros do not alter the
 * separately owned RNG allocator's ordinary, recoverable failure behavior. */
#include "../engine/source/randlib/rand32.c"
#include "scriptcommon.h"
#include "ImportCache.h"
#include "random_node_legacy.inc"

char packfile[MAX_FILENAME_LEN];
int BGHEIGHT;
animation_id_t *animspecials, *animattacks, *animfollows, *animpains;
animation_id_t *animfalls, *animrises, *animriseattacks, *animdies;
animation_id_t *animidles, *animwalks, *animbackwalks, *animups, *animdowns;
animation_id_t *animbackpains, *animbackfalls, *animbackdies, *animbackrises;
animation_id_t *animbackriseattacks, *animblkpains, *animbackblkpains;
Varlist global_var_list;
s_filestream *filestreams;
int numfilestreams;

static unsigned checks, script_checks, allocation_calls;
static int fail_next_allocation;
static List functions;
static List scriptheap;
static s_spawn_entry spawnentry;
static uint64_t teardown_node;
static unsigned teardown_callbacks;

#define CHECK(condition) do { ++checks; assert(condition); } while(0)

void *__real_realloc(void *pointer, size_t size);
void *__wrap_realloc(void *pointer, size_t size)
{
    ++allocation_calls;
    if(fail_next_allocation)
    {
        fail_next_allocation = 0;
        return NULL;
    }
    return __real_realloc(pointer, size);
}

void *checkAlloc(void *pointer, size_t size, const char *function,
    const char *file, int line)
{
    (void)size; (void)function; (void)file; (void)line;
    assert(pointer);
    return pointer;
}

void borShutdown(int status, const char *format, ...)
{
    va_list arguments;
    (void)status;
    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);
    abort();
}

void writeToLogFile(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);
}

uint64_t timer_uticks(void) { return 1; }
int openpackfile(const char *path, const char *archive)
{ (void)path; (void)archive; return -1; }
int closepackfile(int handle) { (void)handle; return -1; }
int readpackfile(int handle, void *buffer, int length)
{ (void)handle; (void)buffer; (void)length; return 0; }
int seekpackfile(int handle, int offset, int origin)
{ (void)handle; (void)offset; (void)origin; return -1; }

static ScriptVariant unsigned_value(uint64_t value)
{
    ScriptVariant result = {0};
    result.vt = VT_UINTEGER64;
    result.ullVal = value;
    return result;
}

static ScriptVariant invoke(SCRIPTFUNCTION function, ScriptVariant **arguments,
    int count)
{
    ScriptVariant result = {0}, *output = &result;
    CHECK(function(arguments, &output, count) == S_OK);
    CHECK(output == &result);
    return result;
}

static ScriptVariant invoke_one(SCRIPTFUNCTION function, ScriptVariant *argument)
{
    ScriptVariant *arguments[] = {argument};
    return invoke(function, arguments, 1);
}

static uint64_t state_of(uint64_t id)
{
    uint64_t result = 0;
    CHECK(random_node_get_state(id, &result));
    return result;
}

/* These unrelated cleanup owners expose the actual global teardown order.
 * Their callbacks may still use a node until the script runtime is cleared. */
static void _freeheapnode(void *pointer)
{
    uint32_t value;
    CHECK(pointer == &teardown_node && teardown_callbacks == 0);
    CHECK(random_node_next(teardown_node, &value));
    ++teardown_callbacks;
}

void Varlist_Clear(Varlist *list)
{
    CHECK(list == &global_var_list && teardown_callbacks == 1);
    CHECK(state_of(teardown_node) != UINT64_C(17));
    ++teardown_callbacks;
}

#define theFunctionList functions
#include "random_node_cleanup.inc"
#undef theFunctionList

static void rejected_call(SCRIPTFUNCTION function, ScriptVariant **arguments,
    int count)
{
    ScriptVariant result = {0}, *output = &result;
    result.vt = VT_INTEGER;
    result.lVal = 31415;
    CHECK(function(arguments, &output, count) == E_FAIL);
    CHECK(output == NULL);
}

static void integer_width_contract(void)
{
    static const ScriptVariant seeds[] =
    {
        {.lVal = 0, .vt = VT_INTEGER},
        {.lVal = INT32_MAX, .vt = VT_INTEGER},
        {.llVal = INT64_C(0x100000001), .vt = VT_INTEGER64},
        {.llVal = INT64_MAX, .vt = VT_INTEGER64},
        {.ullVal = UINT64_C(0x8000000000000011), .vt = VT_UINTEGER64},
        {.ullVal = UINT64_MAX, .vt = VT_UINTEGER64}
    };
    uint64_t gameplay = getseed(), audio = state_of(RANDOM_NODE_AUDIO);
    size_t index;

    for(index = 0; index < sizeof(seeds) / sizeof(seeds[0]); ++index)
    {
        ScriptVariant initial = seeds[index];
        ScriptVariant handle = invoke_one(openbor_random_node_create, &initial);
        ScriptVariant current, changed, result;
        ScriptVariant *arguments[] = {&handle, &changed};
        uint64_t expected;

        CHECK(ScriptVariant_Unsigned64Value(&initial, &expected) == S_OK);
        CHECK(handle.vt == VT_UINTEGER64 && handle.ullVal > RANDOM_NODE_AUDIO);
        current = invoke_one(openbor_random_node_get_state, &handle);
        CHECK(current.vt == VT_UINTEGER64 && current.ullVal == expected);
        CHECK(state_of(handle.ullVal) == expected);
        changed = unsigned_value(UINT64_MAX - index);
        result = invoke(openbor_random_node_set_state, arguments, 2);
        CHECK(result.vt == VT_INTEGER && result.lVal == 1);
        current = invoke_one(openbor_random_node_get_state, &handle);
        CHECK(current.vt == VT_UINTEGER64 && current.ullVal == changed.ullVal);
        result = invoke_one(openbor_random_node_destroy, &handle);
        CHECK(result.vt == VT_INTEGER && result.lVal == 1);
    }
    CHECK(getseed() == gameplay && state_of(RANDOM_NODE_AUDIO) == audio);
    random_node_clear_dynamic();
}

static void argument_contract(void)
{
    static const struct
    {
        SCRIPTFUNCTION function;
        int count;
    } functions_to_check[] =
    {
        {openbor_random_node_create, 1}, {openbor_random_node_destroy, 1},
        {openbor_random_node_next, 1}, {openbor_random_node_get_state, 1},
        {openbor_random_node_set_state, 2}
    };
    static const ScriptVariant bad_values[] =
    {
        {.lVal = -1, .vt = VT_INTEGER},
        {.llVal = INT64_MIN, .vt = VT_INTEGER64},
        {.dblVal = 0.0, .vt = VT_DECIMAL},
        {.dblVal = 1.5, .vt = VT_DECIMAL},
        {.dblVal = -1.0, .vt = VT_DECIMAL},
        {.dblVal = NAN, .vt = VT_DECIMAL},
        {.dblVal = INFINITY, .vt = VT_DECIMAL},
        {.dblVal = -INFINITY, .vt = VT_DECIMAL},
        {.dblVal = 18446744073709551616.0, .vt = VT_DECIMAL},
        {.strVal = INT_MAX, .vt = VT_STR},
        {.ptrVal = (void *)(uintptr_t)1, .vt = VT_PTR},
        {.lVal = 0, .vt = VT_EMPTY}
    };
    uint64_t id = random_node_create(UINT64_C(0x8000000000000011));
    uint64_t gameplay = getseed(), audio = state_of(RANDOM_NODE_AUDIO);
    ScriptVariant handle = unsigned_value(id), state = unsigned_value(99);
    ScriptVariant *arguments[] = {&handle, &state, &state};
    unsigned calls = allocation_calls;
    size_t function_index, argument_index, bad_index;

    for(function_index = 0;
        function_index < sizeof(functions_to_check) / sizeof(functions_to_check[0]);
        ++function_index)
    {
        SCRIPTFUNCTION function = functions_to_check[function_index].function;
        int count = functions_to_check[function_index].count;
        ScriptVariant *output;
        rejected_call(function, arguments, -1);
        rejected_call(function, arguments, 0);
        rejected_call(function, arguments, count + 1);
        rejected_call(function, arguments, INT_MAX);
        rejected_call(function, NULL, count);
        CHECK(function(arguments, NULL, count) == E_FAIL);
        output = NULL;
        CHECK(function(arguments, &output, count) == E_FAIL && output == NULL);
        for(argument_index = 0; argument_index < (size_t)count; ++argument_index)
        {
            ScriptVariant *saved = arguments[argument_index];
            arguments[argument_index] = NULL;
            rejected_call(function, arguments, count);
            arguments[argument_index] = saved;
            for(bad_index = 0; bad_index < sizeof(bad_values) / sizeof(bad_values[0]); ++bad_index)
            {
                ScriptVariant invalid = bad_values[bad_index];
                arguments[argument_index] = &invalid;
                rejected_call(function, arguments, count);
                arguments[argument_index] = saved;
            }
        }
    }
    CHECK(allocation_calls == calls);
    CHECK(state_of(id) == UINT64_C(0x8000000000000011));
    CHECK(getseed() == gameplay && state_of(RANDOM_NODE_AUDIO) == audio);
    random_node_clear_dynamic();
}

static void invalid_identity_contract(void)
{
    uint64_t id = random_node_create(71);
    const uint64_t invalid[] = {RANDOM_NODE_NONE, UINT64_MAX,
        id + UINT64_C(0x100000000), id + UINT64_C(0x8000000000000000)};
    ScriptVariant state = unsigned_value(33);
    uint64_t gameplay = getseed(), audio = state_of(RANDOM_NODE_AUDIO);
    size_t index;

    for(index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index)
    {
        ScriptVariant handle = unsigned_value(invalid[index]);
        ScriptVariant *arguments[] = {&handle, &state};
        ScriptVariant result = invoke_one(openbor_random_node_destroy, &handle);
        CHECK(result.vt == VT_INTEGER && result.lVal == 0);
        result = invoke(openbor_random_node_set_state, arguments, 2);
        CHECK(result.vt == VT_INTEGER && result.lVal == 0);
        rejected_call(openbor_random_node_next, arguments, 1);
        rejected_call(openbor_random_node_get_state, arguments, 1);
    }
    for(index = RANDOM_NODE_GAMEPLAY; index <= RANDOM_NODE_AUDIO; ++index)
    {
        ScriptVariant handle = unsigned_value(index);
        ScriptVariant result = invoke_one(openbor_random_node_destroy, &handle);
        CHECK(result.vt == VT_INTEGER && result.lVal == 0);
    }
    CHECK(state_of(id) == 71);
    CHECK(getseed() == gameplay && state_of(RANDOM_NODE_AUDIO) == audio);
    {
        ScriptVariant handle = unsigned_value(id);
        ScriptVariant *arguments[] = {&handle};
        ScriptVariant result = invoke_one(openbor_random_node_destroy, &handle);
        uint64_t replacement = random_node_create(72);
        CHECK(result.lVal == 1 && replacement > id);
        rejected_call(openbor_random_node_next, arguments, 1);
        rejected_call(openbor_random_node_get_state, arguments, 1);
        random_node_clear_dynamic();
        handle = unsigned_value(replacement);
        rejected_call(openbor_random_node_get_state, arguments, 1);
    }
}

static void allocation_failure_contract(void)
{
    ScriptVariant initial = unsigned_value(UINT64_MAX), handle;
    uint64_t next = random_node_next_id, gameplay = getseed();
    uint64_t audio = state_of(RANDOM_NODE_AUDIO);
    unsigned calls = allocation_calls;

    random_node_clear_dynamic();
    fail_next_allocation = 1;
    handle = invoke_one(openbor_random_node_create, &initial);
    CHECK(handle.vt == VT_UINTEGER64 && handle.ullVal == RANDOM_NODE_NONE);
    CHECK(allocation_calls == calls + 1 && !fail_next_allocation);
    CHECK(random_node_next_id == next);
    CHECK(getseed() == gameplay && state_of(RANDOM_NODE_AUDIO) == audio);
    handle = invoke_one(openbor_random_node_create, &initial);
    CHECK(handle.vt == VT_UINTEGER64 && handle.ullVal == next);
    CHECK(state_of(handle.ullVal) == UINT64_MAX);
    random_node_clear_dynamic();
}

static void full_width_identity_contract(void)
{
    ScriptVariant initial = unsigned_value(0), handle, output, saved;
    ScriptVariant *arguments[] = {&handle, &saved};
    uint32_t expected[8];
    uint64_t continuation, final;
    size_t index;

    CHECK(random_node_count == 0);
    random_node_next_id = UINT64_C(0x8000000000000123);
    handle = invoke_one(openbor_random_node_create, &initial);
    CHECK(handle.vt == VT_UINTEGER64 && handle.ullVal == UINT64_C(0x8000000000000123));
    CHECK(handle.ullVal > INT64_MAX);
    output = invoke_one(openbor_random_node_next, &handle);
    CHECK(output.vt == VT_UINTEGER64 && output.ullVal == UINT32_C(0x36c78ce9));
    saved = invoke_one(openbor_random_node_get_state, &handle);
    CHECK(saved.vt == VT_UINTEGER64);
    continuation = saved.ullVal;
    for(index = 0; index < 8; ++index)
    {
        output = invoke_one(openbor_random_node_next, &handle);
        CHECK(output.vt == VT_UINTEGER64 && output.ullVal <= UINT32_MAX);
        expected[index] = (uint32_t)output.ullVal;
    }
    final = state_of(handle.ullVal);
    output = invoke(openbor_random_node_set_state, arguments, 2);
    CHECK(output.vt == VT_INTEGER && output.lVal == 1);
    CHECK(state_of(handle.ullVal) == continuation);
    for(index = 0; index < 8; ++index)
    {
        output = invoke_one(openbor_random_node_next, &handle);
        CHECK(output.vt == VT_UINTEGER64 && output.ullVal == expected[index]);
    }
    CHECK(state_of(handle.ullVal) == final);
    random_node_clear_dynamic();
    rejected_call(openbor_random_node_get_state, arguments, 1);
}

static void legacy_contract(void)
{
    ScriptVariant initial = {.lVal = -1, .vt = VT_INTEGER};
    ScriptVariant result = {0}, *output = &result;
    ScriptVariant *arguments[] = {&initial};
    uint64_t audio = state_of(RANDOM_NODE_AUDIO);

    CHECK(system_srand(arguments, &output, 1) == S_OK && output == NULL);
    CHECK(getseed() == UINT64_MAX);
    result = invoke(system_rand, NULL, 0);
    CHECK(result.vt == VT_INTEGER && result.lVal == INT32_C(0x2e97c15b));
    result = invoke(system_rand, NULL, 0);
    CHECK(result.vt == VT_INTEGER && result.lVal == INT32_C(0x0683df85));
    result = invoke(system_rand, NULL, 0);
    CHECK(result.vt == VT_INTEGER && result.lVal == -INT32_C(598338240));
    CHECK(state_of(RANDOM_NODE_AUDIO) == audio);
    {
        ScriptVariant gameplay = {.lVal = (LONG)RANDOM_NODE_GAMEPLAY, .vt = VT_INTEGER};
        ScriptVariant state = {.llVal = INT64_C(1234567890), .vt = VT_INTEGER64};
        ScriptVariant *set_arguments[] = {&gameplay, &state};
        result = invoke(openbor_random_node_set_state, set_arguments, 2);
        CHECK(result.vt == VT_INTEGER && result.lVal == 1);
        result = invoke_one(openbor_random_node_next, &gameplay);
        CHECK(result.vt == VT_UINTEGER64 && result.ullVal == UINT32_C(0x7c81c8c2));
        result = invoke(system_rand, NULL, 0);
        CHECK(result.vt == VT_INTEGER && result.lVal == -INT32_C(1115215283));
    }
}

static void constant_contract(void)
{
    static const struct { const char *name; uint64_t value; } constants[] =
    {
        {"RANDOM_NODE_NONE", RANDOM_NODE_NONE},
        {"RANDOM_NODE_GAMEPLAY", RANDOM_NODE_GAMEPLAY},
        {"RANDOM_NODE_AUDIO", RANDOM_NODE_AUDIO},
        {"RANDOM_NODE_DEFAULT_SEED", RANDOM_NODE_DEFAULT_SEED}
    };
    size_t index;
    for(index = 0; index < sizeof(constants) / sizeof(constants[0]); ++index)
    {
        ScriptVariant name = {0}, result;
        CHECK(ScriptVariant_ParseStringConstant(&name, constants[index].name) == S_OK);
        result = invoke_one(openbor_transconst, &name);
        CHECK(result.vt == VT_UINTEGER64 && result.ullVal == constants[index].value);
        ScriptVariant_Clear(&name);
        ScriptVariant_Clear(&result);
    }
}

bool Script_MapStringConstants(Instruction *instruction)
{
    if(instruction->functionRef == openbor_transconst)
        return mapstrings_transconst(
            (ScriptVariant **)instruction->theRefList->solidlist,
            (int)instruction->theRef->lVal);
    return true;
}

static HRESULT fixture_check(ScriptVariant **arguments,
    ScriptVariant **result, int count)
{
    CHECK(count == 1 && ScriptVariant_IsTrue(arguments[0]));
    ++script_checks;
    ScriptVariant_Clear(*result);
    return S_OK;
}

static void compiled_script_contract(void)
{
    Interpreter interpreter;
    const char *source =
        "void main() {\n"
        " void gameplay = openborconstant(\"RANDOM_NODE_GAMEPLAY\");\n"
        " void audio = openborconstant(\"RANDOM_NODE_AUDIO\");\n"
        " void original = random_node_get_state(gameplay);\n"
        " void first = random_node_create(0xffffffffffffffff);\n"
        " void second = random_node_create(0xffffffffffffffff);\n"
        " check(first > 0x8000000000000000);\n"
        " check(second > first);\n"
        " check(random_node_get_state(first) == 0xffffffffffffffff);\n"
        " check(random_node_set_state(audio, 0x8000000000000011));\n"
        " void saved = random_node_get_state(first);\n"
        " void a = random_node_next(first);\n"
        " random_node_next(audio);\n"
        " check(a == random_node_next(second));\n"
        " void b = random_node_next(first);\n"
        " check(random_node_set_state(first, saved));\n"
        " check(random_node_next(first) == a);\n"
        " check(random_node_next(first) == b);\n"
        " check(random_node_get_state(gameplay) == original);\n"
        " check(random_node_destroy(first));\n"
        " check(!random_node_destroy(first));\n"
        " check(!random_node_set_state(first, 123));\n"
        " void replacement = random_node_create(openborconstant(\"RANDOM_NODE_DEFAULT_SEED\"));\n"
        " check(replacement > second);\n"
        " check(!random_node_destroy(gameplay));\n"
        " check(!random_node_destroy(audio));\n"
        " check(random_node_next(replacement) == 0x7c81c8c2);\n"
        " check(random_node_next(replacement) == 0xbd872a4d);\n"
        " check(random_node_destroy(second));\n"
        " check(random_node_destroy(replacement));\n"
        " srand(-1);\n"
        " check(random_node_get_state(gameplay) == 0xffffffffffffffff);\n"
        " check(rand() == 0x2e97c15b);\n"
        " check(random_node_set_state(gameplay, original));\n"
        " check(openborconstant(\"RANDOM_NODE_NONE\") == 0);\n"
        "}\n";
    char *text = strdup(source);
    unsigned before = script_checks, checks_per_pass;

    CHECK(text);
    Interpreter_Init(&interpreter, "random_nodes.c", &functions);
    CHECK(SUCCEEDED(Interpreter_ParseText(&interpreter, text, 1, "random_nodes.c")));
    CHECK(SUCCEEDED(Interpreter_CompileInstructions(&interpreter)));
    Interpreter_Reset(&interpreter);
    CHECK(SUCCEEDED(Interpreter_EvaluateImmediate(&interpreter)));
    CHECK(script_checks > before);
    checks_per_pass = script_checks - before;
    /* Reuse the compiled native call/result slots after every previous node
     * was freed. New handles must retain width and acquire fresh identities. */
    Interpreter_Reset(&interpreter);
    CHECK(SUCCEEDED(Interpreter_EvaluateImmediate(&interpreter)));
    CHECK(script_checks == before + checks_per_pass * 2);
    CHECK(random_node_count == 0);
    Interpreter_Clear(&interpreter);
    free(text);
}

static void runtime_cleanup_contract(void)
{
    s_random_node_checkpoint *checkpoint = NULL;
    uint64_t gameplay = getseed(), audio = state_of(RANDOM_NODE_AUDIO);
    uint64_t next, frontier, untouched = UINT64_MAX;
    unsigned calls;

    teardown_node = random_node_create(17);
    CHECK(teardown_node != RANDOM_NODE_NONE);
    CHECK(random_node_checkpoint_capture(&checkpoint));
    List_Init(&scriptheap);
    List_InsertAfter(&scriptheap, &teardown_node, "RNG cleanup observer");
    Script_Global_Clear();
    CHECK(teardown_callbacks == 2);
    CHECK(!random_node_get_state(teardown_node, &untouched) && untouched == UINT64_MAX);
    CHECK(getseed() == gameplay && state_of(RANDOM_NODE_AUDIO) == audio);
    CHECK(random_node_set_state(RANDOM_NODE_GAMEPLAY, UINT64_C(0x123456789abcdef0)));
    CHECK(random_node_set_state(RANDOM_NODE_AUDIO, UINT64_MAX));
    calls = allocation_calls;
    CHECK(!random_node_checkpoint_restore(checkpoint));
    CHECK(allocation_calls == calls);
    CHECK(getseed() == UINT64_C(0x123456789abcdef0));
    CHECK(state_of(RANDOM_NODE_AUDIO) == UINT64_MAX);
    next = random_node_create(18);
    CHECK(next > teardown_node);
    frontier = random_node_next_id;
    CHECK(!random_node_checkpoint_restore(checkpoint));
    CHECK(random_node_next_id == frontier && state_of(next) == 18);
    CHECK(getseed() == UINT64_C(0x123456789abcdef0));
    CHECK(state_of(RANDOM_NODE_AUDIO) == UINT64_MAX);
    random_node_checkpoint_free(&checkpoint);
    CHECK(checkpoint == NULL && state_of(next) == 18);
    random_node_checkpoint_free(&checkpoint);
    CHECK(!random_node_destroy(teardown_node));
    CHECK(random_node_destroy(next));
}

int main(void)
{
    integer_width_contract();
    argument_contract();
    invalid_identity_contract();
    allocation_failure_contract();
    full_width_identity_contract();
    legacy_contract();
    constant_contract();

    List_Init(&functions);
#define theFunctionList functions
#include "random_node_registration.inc"
#undef theFunctionList
    List_InsertAfter(&functions, openbor_transconst, "openborconstant");
    List_InsertAfter(&functions, fixture_check, "check");
    ImportCache_Init(&functions);
    compiled_script_contract();
    runtime_cleanup_contract();
    random_node_clear_dynamic();
    ImportCache_Clear();
    List_Clear(&functions);
    StrCache_Clear();
    printf("Random node script tests passed: %u checks, %u compiled-script checks.\n",
        checks, script_checks);
    return 0;
}
