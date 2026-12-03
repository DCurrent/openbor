/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Exercise the actual compiled VM, shared script contexts and import cache.
 * Checkpoints own text, preserve compiled references, and publish no partial
 * value restore when any owner or allocation makes restoration unsafe.
 */
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "scriptcommon.h"
#include "ImportCache.h"
#include "InterpreterCheckpoint.h"
/* Observe allocation/reference and exhaustion boundaries without exporting
 * production test hooks. These inclusions retain normal allocation macros. */
#include "../engine/source/scriptlib/ScriptVariant.c"
#include "../engine/source/openborscript/varlist_checkpoint.c"
#include "../engine/source/scriptlib/InterpreterCheckpoint.c"
#undef printf
#undef malloc
#undef calloc
#undef realloc
#undef strdup

enum { TRACKED_ALLOCATIONS = 65536, OBSERVATIONS = 64, OBSERVATION_VALUES = 8,
       IMPORT_FILES = 4, HELD_STRINGS = 256 };
static unsigned checks, failure_cases, script_observations;
#define CHECK(condition) do { ++checks; assert(condition); } while(0)

static void *tracked[TRACKED_ALLOCATIONS];
static size_t tracked_count;
static unsigned allocation_calls, allocation_fail_at;
static int allocation_scope;
void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *pointer, size_t size);
void __real_free(void *pointer);

static void track_add(void *pointer)
{
    if(!pointer) return;
    assert(tracked_count < TRACKED_ALLOCATIONS);
    tracked[tracked_count++] = pointer;
}

static void track_remove(void *pointer)
{
    size_t index;
    if(!pointer) return;
    for(index = 0; index < tracked_count; ++index)
        if(tracked[index] == pointer)
        {
            tracked[index] = tracked[--tracked_count];
            return;
        }
}

static int allocation_rejected(void)
{
    if(!allocation_scope) return 0;
    ++allocation_calls;
    return allocation_fail_at && allocation_calls == allocation_fail_at;
}

void *__wrap_malloc(size_t size)
{
    void *result;
    if(allocation_rejected()) return NULL;
    result = __real_malloc(size); track_add(result); return result;
}

void *__wrap_calloc(size_t count, size_t size)
{
    void *result;
    if(allocation_rejected()) return NULL;
    result = __real_calloc(count, size); track_add(result); return result;
}

void *__wrap_realloc(void *pointer, size_t size)
{
    void *result;
    if(allocation_rejected()) return NULL;
    track_remove(pointer);
    result = __real_realloc(pointer, size);
    if(result) track_add(result);
    else if(size) track_add(pointer);
    return result;
}

void __wrap_free(void *pointer) { track_remove(pointer); __real_free(pointer); }

static void allocation_begin(unsigned fail_at)
{
    CHECK(!allocation_scope);
    allocation_calls = 0; allocation_fail_at = fail_at; allocation_scope = 1;
}

static unsigned allocation_end(void)
{
    CHECK(allocation_scope);
    allocation_scope = 0;
    return allocation_calls;
}

void *checkAlloc(void *pointer, size_t size, const char *function, const char *file, int line)
{
    (void)size; (void)function; (void)file; (void)line;
    CHECK(pointer); return pointer;
}

void borShutdown(int status, const char *format, ...)
{
    va_list arguments;
    (void)status;
    va_start(arguments, format); vfprintf(stderr, format, arguments); va_end(arguments);
    abort();
}

void writeToLogFile(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format); vfprintf(stderr, format, arguments); va_end(arguments);
}

uint64_t timer_uticks(void) { return 1; }
bool Script_MapStringConstants(Instruction *instruction) { (void)instruction; return true; }

typedef struct s_import_file
{
    const char *name, *source;
    int offset, opened;
} s_import_file;
static s_import_file import_files[IMPORT_FILES];

int openpackfile(const char *path, const char *archive)
{
    int index;
    (void)archive;
    for(index = 0; index < IMPORT_FILES; ++index)
        if(import_files[index].name && strcmp(path, import_files[index].name) == 0)
        {
            CHECK(!import_files[index].opened);
            import_files[index].opened = 1; import_files[index].offset = 0;
            return index + 1;
        }
    return -1;
}

int closepackfile(int handle)
{
    if(handle < 0) return -1; /* testpackfile() also closes a failed open. */
    CHECK(handle > 0 && handle <= IMPORT_FILES && import_files[handle - 1].opened);
    import_files[handle - 1].opened = 0;
    return 0;
}

int readpackfile(int handle, void *buffer, int length)
{
    s_import_file *file;
    int available;
    CHECK(handle > 0 && handle <= IMPORT_FILES && length >= 0);
    file = &import_files[handle - 1]; CHECK(file->opened);
    available = (int)strlen(file->source) - file->offset;
    if(length > available) length = available;
    memcpy(buffer, file->source + file->offset, (size_t)length);
    file->offset += length;
    return length;
}

int seekpackfile(int handle, int offset, int origin)
{
    s_import_file *file;
    int position;
    CHECK(handle > 0 && handle <= IMPORT_FILES);
    file = &import_files[handle - 1]; CHECK(file->opened);
    position = origin == SEEK_SET ? offset :
        origin == SEEK_CUR ? file->offset + offset : (int)strlen(file->source) + offset;
    if(position < 0 || position > (int)strlen(file->source)) return -1;
    file->offset = position; return position;
}

char packfile[MAX_FILENAME_LEN];
Varlist global_var_list;
List theFunctionList;
Script *pcurrentscript;
int max_script_vars = 4, no_nested_script, no_cmd_compatible;
static List scriptheap;
static Varlist *reference_varlist;
#include "interpreter_checkpoint_engine.inc"

typedef struct s_value_image
{
    ScriptVariant value;
    char *text;
    size_t length;
} s_value_image;

typedef struct s_instruction_image
{
    Instruction *address;
    Instruction instruction;
    s_value_image value;
    List arguments;
} s_instruction_image;

typedef struct s_vm_image
{
    Interpreter *address;
    Interpreter interpreter;
    s_instruction_image *instructions;
    size_t count;
} s_vm_image;

typedef struct s_observation
{
    int count;
    s_value_image values[OBSERVATION_VALUES];
} s_observation;
static s_observation observations[OBSERVATIONS];

static char *copy_text(const char *text, size_t length)
{
    char *result = malloc(length + 1);
    CHECK(result); memcpy(result, text, length); result[length] = 0; return result;
}

static void value_image(s_value_image *image, const ScriptVariant *value)
{
    ScriptVariantStringView view;
    memset(image, 0, sizeof(*image)); image->value = *value;
    if(value->vt == VT_STR)
    {
        CHECK(ScriptVariant_GetStringView(value, NULL, 0, &view) == S_OK);
        image->length = view.length; image->text = copy_text(view.string, view.length);
    }
}

static void value_compare(const s_value_image *image, const ScriptVariant *value, int identity)
{
    ScriptVariantStringView view;
    CHECK(image->value.vt == value->vt);
    CHECK(image->value.reference_kind == value->reference_kind);
    CHECK(image->value.entity_ref.pool_id == value->entity_ref.pool_id);
    CHECK(image->value.entity_ref.unique_id == value->entity_ref.unique_id);
    CHECK(image->value.entity_ref.lifetime == value->entity_ref.lifetime);
    switch(value->vt)
    {
        case VT_EMPTY: break;
        case VT_INTEGER: CHECK(image->value.lVal == value->lVal); break;
        case VT_INTEGER64: CHECK(image->value.llVal == value->llVal); break;
        case VT_UINTEGER64: CHECK(image->value.ullVal == value->ullVal); break;
        case VT_PTR: CHECK(image->value.ptrVal == value->ptrVal); break;
        case VT_DECIMAL: CHECK(memcmp(&image->value.dblVal, &value->dblVal, sizeof(value->dblVal)) == 0); break;
        case VT_STR:
            CHECK(ScriptVariant_GetStringView(value, NULL, 0, &view) == S_OK);
            CHECK(image->length == view.length && memcmp(image->text, view.string, view.length) == 0);
            if(identity) CHECK(image->value.strVal == value->strVal);
            break;
        default: CHECK(0);
    }
}

static void take_vm_image(s_vm_image *image, Interpreter *interpreter)
{
    size_t index;
    memset(image, 0, sizeof(*image));
    image->address = interpreter; image->interpreter = *interpreter;
    CHECK(interpreter->theInstructionList.size >= 0);
    image->count = (size_t)interpreter->theInstructionList.size;
    image->instructions = calloc(image->count ? image->count : 1, sizeof(*image->instructions));
    CHECK(image->instructions);
    for(index = 0; index < image->count; ++index)
    {
        s_instruction_image *saved = &image->instructions[index];
        Instruction *instruction = interpreter->theInstructionList.solidlist[index];
        CHECK(instruction); saved->address = instruction; saved->instruction = *instruction;
        if(instruction->theVal) value_image(&saved->value, instruction->theVal);
        if(instruction->theRefList) saved->arguments = *instruction->theRefList;
    }
}

static void compare_vm_image(const s_vm_image *image, int identity)
{
    size_t index;
    const Interpreter *interpreter = image->address;
    CHECK(memcmp(&image->interpreter, interpreter, sizeof(*interpreter)) == 0);
    for(index = 0; index < image->count; ++index)
    {
        const s_instruction_image *saved = &image->instructions[index];
        Instruction *instruction = interpreter->theInstructionList.solidlist[index];
        CHECK(instruction == saved->address);
        CHECK(memcmp(&saved->instruction, instruction, sizeof(*instruction)) == 0);
        if(instruction->theVal) value_compare(&saved->value, instruction->theVal, identity);
        if(instruction->theRefList)
            CHECK(memcmp(&saved->arguments, instruction->theRefList, sizeof(*instruction->theRefList)) == 0);
    }
}

static void release_vm_image(s_vm_image *image)
{
    size_t index;
    for(index = 0; index < image->count; ++index) free(image->instructions[index].value.text);
    free(image->instructions); memset(image, 0, sizeof(*image));
}

static size_t string_references(void)
{
    int index;
    size_t result = 0;
    for(index = 0; index < strcache_size; ++index)
    {
        CHECK(strcache[index].ref >= 0);
        CHECK(!!strcache[index].ref == !!strcache[index].str);
        result += (size_t)strcache[index].ref;
    }
    return result;
}

static HRESULT fixture_observe(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    s_observation *observation;
    int index;
    CHECK(script_observations < OBSERVATIONS && count <= OBSERVATION_VALUES);
    observation = &observations[script_observations++]; observation->count = count;
    for(index = 0; index < count; ++index) value_image(&observation->values[index], arguments[index]);
    ScriptVariant_Clear(*result); return S_OK;
}

static void clear_observations(void)
{
    unsigned observation;
    int index;
    for(observation = 0; observation < script_observations; ++observation)
        for(index = 0; index < observations[observation].count; ++index)
            free(observations[observation].values[index].text);
    memset(observations, 0, sizeof(observations)); script_observations = 0;
}

static void compare_observations(const s_observation *expected, unsigned count)
{
    unsigned observation;
    int index;
    CHECK(script_observations == count);
    for(observation = 0; observation < count; ++observation)
    {
        CHECK(expected[observation].count == observations[observation].count);
        for(index = 0; index < observations[observation].count; ++index)
        {
            const s_value_image *reference = &expected[observation].values[index];
            const s_value_image *actual = &observations[observation].values[index];
            CHECK(reference->value.vt == actual->value.vt);
            if(actual->value.vt == VT_STR)
                CHECK(reference->length == actual->length && memcmp(reference->text, actual->text, actual->length) == 0);
            else value_compare(reference, &actual->value, 0);
        }
    }
}

static void retain_observations(s_observation *destination)
{
    unsigned observation;
    int index;
    for(observation = 0; observation < script_observations; ++observation)
    {
        destination[observation] = observations[observation];
        for(index = 0; index < observations[observation].count; ++index)
            destination[observation].values[index].text = observations[observation].values[index].text
                ? copy_text(observations[observation].values[index].text, observations[observation].values[index].length) : NULL;
    }
}

static void release_observations(s_observation *saved, unsigned count)
{
    unsigned observation;
    int index;
    for(observation = 0; observation < count; ++observation)
        for(index = 0; index < saved[observation].count; ++index) free(saved[observation].values[index].text);
}

static void compile_script(Script *script, const char *source)
{
    char *text = copy_text(source, strlen(source));
    Script_Init(script, "interpreter-checkpoint.c", NULL, 1);
    CHECK(SUCCEEDED(Interpreter_ParseText(script->pinterpreter, text, 1, "interpreter-checkpoint.c")));
    CHECK(SUCCEEDED(Interpreter_CompileInstructions(script->pinterpreter)));
    free(text);
}

static ScriptVariant integer_value(int value)
{
    ScriptVariant result = {0}; result.vt = VT_INTEGER; result.lVal = value; return result;
}

static void clear_string_cache(void)
{
    ScriptVariant zero = integer_value(0);
    /* The legacy concatenation helper retains one scratch result outside
     * the VM. Retire that temporary reference before synthetic cache teardown
     * so the next isolated fixture does not inherit an invalid cache handle. */
    ScriptVariant_Add(&zero, &zero);
    StrCache_Clear();
}

static const char retained_source[] =
    "void main() { void counter; void text; "
    "if(isempty(counter)) counter = 0; if(isempty(text)) text = \"seed\"; "
    "counter++; text = text + \"x\"; observe(counter, text); }";

static const char reference_retained_source[] =
    "void main() { void counter; void text; void graph; void alias; "
    "if(isempty(counter)) { counter = 0; text = \"seed\"; graph = varlist_source(); } "
    "alias = graph; counter++; text = text + \"x\"; observe(counter, text, graph, alias); }";

static void retained_continuation_contract(void)
{
    Script script;
    s_interpreter_checkpoint *checkpoint = NULL;
    s_vm_image original, completed;
    s_observation expected[3] = {0};
    size_t references;
    int round, call;
    compile_script(&script, retained_source);
    CHECK(Script_Execute(&script));
    CHECK(script_observations == 1 && observations[0].values[0].value.lVal == 1);
    clear_observations(); take_vm_image(&original, script.pinterpreter);
    references = string_references();
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    CHECK(checkpoint->owner_count == 1);
    CHECK(string_references() == references); compare_vm_image(&original, 1);
    for(round = 0; round < 4; ++round)
    {
        for(call = 0; call < 3; ++call) CHECK(Script_Execute(&script));
        CHECK(script_observations == 3);
        CHECK(observations[0].values[0].value.lVal == 2);
        CHECK(observations[1].values[0].value.lVal == 3);
        CHECK(observations[2].values[0].value.lVal == 4);
        if(!round) { retain_observations(expected); take_vm_image(&completed, script.pinterpreter); }
        else { compare_observations(expected, 3); compare_vm_image(&completed, 0); }
        clear_observations();
        CHECK(Interpreter_Checkpoint_Restore(checkpoint)); compare_vm_image(&original, 0);
        CHECK(string_references() == references);
    }
    Interpreter_Checkpoint_Free(&checkpoint); CHECK(!checkpoint);
    Interpreter_Checkpoint_Free(&checkpoint); Interpreter_Checkpoint_Free(NULL);
    release_vm_image(&original); release_vm_image(&completed); release_observations(expected, 3);
    Script_Clear(&script, 2);
}

static void composed_shared_continuation_contract(void)
{
    static const char source[] =
        "void main() { void count; if(isempty(count)) count = 0; count++; "
        "setlocalvar(\"local\", getlocalvar(\"local\") + 1); "
        "observe(count, getlocalvar(\"local\"), random_node_next(getglobalvar(\"rng\"))); }";
    Script owner, alias;
    s_interpreter_checkpoint *checkpoint = NULL;
    s_varlist_checkpoint *owner_vars = NULL, *alias_vars = NULL;
    s_random_node_checkpoint *random_state = NULL;
    s_observation expected[3] = {0};
    ScriptVariant value;
    uint64_t random_id, random_expected = 0, random_actual;
    int round;
    compile_script(&owner, source); Script_Init(&alias, NULL, NULL, 1); Script_Copy(&alias, &owner, 0);
    CHECK(owner.pinterpreter == alias.pinterpreter && owner.interpreterowner && !alias.interpreterowner);
    value = integer_value(10); CHECK(Varlist_SetByName(owner.varlist, "local", &value));
    value = integer_value(100); CHECK(Varlist_SetByName(alias.varlist, "local", &value));
    random_id = random_node_create(UINT64_C(0x8000000000000009)); CHECK(random_id != RANDOM_NODE_NONE);
    value.vt = VT_UINTEGER64; value.ullVal = random_id;
    CHECK(Varlist_SetByName(&global_var_list, "rng", &value));
    CHECK(Script_Execute(&owner)); clear_observations();
    CHECK(Varlist_Checkpoint_Capture(&owner_vars, owner.varlist));
    CHECK(Varlist_Checkpoint_Capture(&alias_vars, alias.varlist));
    CHECK(random_node_checkpoint_capture(&random_state));
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    CHECK(checkpoint->owner_count == 1);
    for(round = 0; round < 3; ++round)
    {
        CHECK(Script_Execute(&alias) && Script_Execute(&owner) && Script_Execute(&alias));
        CHECK(script_observations == 3);
        CHECK(observations[0].values[0].value.lVal == 2 && observations[0].values[1].value.lVal == 101);
        CHECK(observations[1].values[0].value.lVal == 3 && observations[1].values[1].value.lVal == 12);
        CHECK(observations[2].values[0].value.lVal == 4 && observations[2].values[1].value.lVal == 102);
        CHECK(random_node_get_state(random_id, &random_actual));
        if(!round) { retain_observations(expected); random_expected = random_actual; }
        else { compare_observations(expected, 3); CHECK(random_expected == random_actual); }
        clear_observations();
        CHECK(Interpreter_Checkpoint_Restore(checkpoint));
        /* VM restoration deliberately leaves each script's separate Varlist
         * alone. Its explicit owner participates in the controlled replay. */
        CHECK(Varlist_GetByName(alias.varlist, "local")->lVal == 102);
        CHECK(Varlist_Checkpoint_Restore(owner_vars, owner.varlist));
        CHECK(Varlist_Checkpoint_Restore(alias_vars, alias.varlist));
        CHECK(random_node_checkpoint_restore(random_state));
    }
    release_observations(expected, 3);
    Interpreter_Checkpoint_Free(&checkpoint); Varlist_Checkpoint_Free(&owner_vars);
    Varlist_Checkpoint_Free(&alias_vars); random_node_checkpoint_free(&random_state);
    CHECK(random_node_destroy(random_id));
    Script_Clear(&alias, 2); Script_Clear(&owner, 2); Varlist_Cleanup(&global_var_list);
}

static void imported_continuation_contract(void)
{
    Script first, second, alias;
    s_interpreter_checkpoint *checkpoint = NULL;
    s_observation expected[3] = {0};
    int round, index;
    import_files[0].name = "leaf.c";
    import_files[0].source = "void leaf() { void count; if(isempty(count)) count = 0; count++; return count; }";
    import_files[1].name = "shared.c";
    import_files[1].source = "#import \"leaf.c\"\nvoid shared() { void sum; if(isempty(sum)) sum = 100; sum += leaf(); return sum; }";
    compile_script(&first, "#import \"shared.c\"\nvoid main() { observe(shared()); }");
    compile_script(&second, "#import \"shared.c\"\nvoid main() { observe(shared()); }");
    Script_Init(&alias, NULL, NULL, 1); Script_Copy(&alias, &first, 0);
    CHECK(Script_Execute(&first) && Script_Execute(&second));
    CHECK(script_observations == 2 && observations[0].values[0].value.lVal == 101);
    CHECK(observations[1].values[0].value.lVal == 103); clear_observations();
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    CHECK(checkpoint->owner_count == 4); /* Two roots, shared import, leaf. */
    for(round = 0; round < 4; ++round)
    {
        CHECK(Script_Execute(&alias) && Script_Execute(&second) && Script_Execute(&first));
        CHECK(script_observations == 3);
        CHECK(observations[0].values[0].value.lVal == 106);
        CHECK(observations[1].values[0].value.lVal == 110);
        CHECK(observations[2].values[0].value.lVal == 115);
        if(!round) retain_observations(expected); else compare_observations(expected, 3);
        clear_observations(); CHECK(Interpreter_Checkpoint_Restore(checkpoint));
    }
    release_observations(expected, 3);
    Script_Clear(&alias, 2); Script_Clear(&second, 2); Script_Clear(&first, 2);
    CHECK(!Interpreter_Checkpoint_Restore(checkpoint));
    ImportCache_Clear(); ImportCache_Init(&theFunctionList);
    Interpreter_Checkpoint_Free(&checkpoint);
    for(index = 0; index < IMPORT_FILES; ++index) CHECK(!import_files[index].opened);
    memset(import_files, 0, sizeof(import_files));
}

static size_t find_data_slots(Interpreter *interpreter, ScriptVariant **slots, size_t capacity)
{
    int index;
    size_t count = 0;
    for(index = 0; index < interpreter->theInstructionList.size; ++index)
    {
        Instruction *instruction = interpreter->theInstructionList.solidlist[index];
        if(instruction->OpCode == DATA)
        {
            CHECK(count < capacity && instruction->theVal);
            slots[count++] = instruction->theVal;
        }
    }
    return count;
}

static void check_comparisons(ScriptVariant *left, ScriptVariant *right,
    int equal, int not_equal, int less, int greater, int less_equal, int greater_equal)
{
    CHECK((ScriptVariant_Eq(left, right)->lVal != 0) == equal);
    CHECK((ScriptVariant_Ne(left, right)->lVal != 0) == not_equal);
    CHECK((ScriptVariant_Lt(left, right)->lVal != 0) == less);
    CHECK((ScriptVariant_Gt(left, right)->lVal != 0) == greater);
    CHECK((ScriptVariant_Le(left, right)->lVal != 0) == less_equal);
    CHECK((ScriptVariant_Ge(left, right)->lVal != 0) == greater_equal);
}

static void mixed_comparison_continuation_contract(void)
{
    Script script;
    ScriptVariant *slots[3], padded_string, padded_integer;
    ScriptVariant signed_value = {0}, unsigned_value = {0}, decimal_value = {0},
        first_text = {0}, same_text = {0}, later_text = {0}, empty = {0}, null_pointer = {0};
    s_interpreter_checkpoint *checkpoint = NULL;
    s_observation expected[4] = {0};
    int round, observation, value, previous_string_id;
    unsigned pattern;
    static const int forward[] = {0, 1, 0, 1, 0, 1};
    static const int reverse[] = {0, 1, 1, 0, 1, 0};
    compile_script(&script,
        "void main() { void text; void number; void pointer; "
        "observe(text == number, text != number, text < number, text > number, text <= number, text >= number); "
        "observe(number == text, number != text, number < text, number > text, number <= text, number >= text); "
        "observe(text == pointer, text != pointer, text < pointer, text > pointer, text <= pointer, text >= pointer); "
        "observe(pointer == text, pointer != text, pointer < text, pointer > text, pointer <= text, pointer >= text); }");
    CHECK(find_data_slots(script.pinterpreter, slots, 3) == 3);
    CHECK(ScriptVariant_TrySetString(slots[0], "same text", 9));
    *slots[1] = integer_value(slots[0]->strVal);
    slots[2]->vt = VT_PTR; slots[2]->ptrVal = NULL;
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    for(round = 0; round < 4; ++round)
    {
        CHECK(Script_Execute(&script)); CHECK(script_observations == 4);
        for(observation = 0; observation < 4; ++observation)
            for(value = 0; value < 6; ++value)
            {
                if(observations[observation].values[value].value.lVal !=
                    ((observation & 1) ? reverse[value] : forward[value]))
                    fprintf(stderr, "Mixed comparison changed: replay %d, direction %d, operator %d, cache ID %d, number %d.\n",
                        round, observation, value, slots[0]->strVal, (int)slots[1]->lVal);
                CHECK(observations[observation].values[value].value.lVal ==
                    ((observation & 1) ? reverse[value] : forward[value]));
            }
        if(!round) retain_observations(expected); else compare_observations(expected, 4);
        clear_observations(); previous_string_id = slots[0]->strVal;
        CHECK(Interpreter_Checkpoint_Restore(checkpoint));
        CHECK(slots[0]->strVal != previous_string_id);
    }
    /* Union bytes above a legacy integer or cache index are not part of its
     * value. Native callers may leave them different without changing type
     * comparisons or replay results. Neither temporary acquires ownership. */
    for(pattern = 0; pattern < 256; pattern += 17)
    {
        memset(&padded_string, (int)pattern, sizeof(padded_string));
        padded_string.vt = VT_STR; padded_string.strVal = slots[0]->strVal;
        memset(&padded_integer, (int)(255 - pattern), sizeof(padded_integer));
        padded_integer.vt = VT_INTEGER; padded_integer.lVal = (int)pattern - 127;
        check_comparisons(&padded_string, &padded_integer, 0, 1, 0, 1, 0, 1);
        check_comparisons(&padded_integer, &padded_string, 0, 1, 1, 0, 1, 0);
    }
    release_observations(expected, 4); Interpreter_Checkpoint_Free(&checkpoint); Script_Clear(&script, 2);

    /* The incompatible-type fallback must leave established numeric,
     * lexical, typed-null and empty-value comparison branches intact. */
    signed_value.vt = VT_INTEGER64; signed_value.llVal = INT64_MAX;
    unsigned_value.vt = VT_UINTEGER64; unsigned_value.ullVal = UINT64_C(0x8000000000000000);
    check_comparisons(&signed_value, &unsigned_value, 0, 1, 1, 0, 1, 0);
    check_comparisons(&unsigned_value, &signed_value, 0, 1, 0, 1, 0, 1);
    signed_value.llVal = -1; unsigned_value.ullVal = UINT64_MAX;
    check_comparisons(&signed_value, &unsigned_value, 1, 0, 0, 0, 1, 1);
    signed_value.llVal = INT64_MAX; unsigned_value.ullVal = (uint64_t)INT64_MAX;
    check_comparisons(&signed_value, &unsigned_value, 1, 0, 0, 0, 1, 1);
    signed_value = integer_value(1); decimal_value.vt = VT_DECIMAL; decimal_value.dblVal = 1.5;
    check_comparisons(&signed_value, &decimal_value, 0, 1, 1, 0, 1, 0);
    CHECK(ScriptVariant_TrySetString(&first_text, "alpha", 5));
    CHECK(ScriptVariant_TrySetString(&same_text, "alpha", 5));
    CHECK(ScriptVariant_TrySetString(&later_text, "beta", 4));
    CHECK(first_text.strVal != same_text.strVal);
    check_comparisons(&first_text, &same_text, 1, 0, 0, 0, 1, 1);
    check_comparisons(&first_text, &later_text, 0, 1, 1, 0, 1, 0);
    null_pointer.vt = VT_PTR; null_pointer.ptrVal = NULL;
    CHECK(ScriptVariant_Eq(&null_pointer, &null_pointer)->lVal == 1);
    CHECK(ScriptVariant_Ne(&null_pointer, &null_pointer)->lVal == 0);
    check_comparisons(&empty, &empty, 1, 0, 0, 0, 0, 0);
    check_comparisons(&first_text, &empty, 0, 1, 0, 0, 0, 0);
    check_comparisons(&empty, &first_text, 0, 1, 0, 0, 0, 0);
    ScriptVariant_Clear(&first_text); ScriptVariant_Clear(&same_text); ScriptVariant_Clear(&later_text);
}

static void call_cursor_and_structure_contract(void)
{
    Script script;
    s_interpreter_checkpoint *checkpoint = NULL;
    s_vm_image expected;
    Instruction *call = NULL, *native = NULL;
    ScriptVariant *saved_parameter, *saved_result;
    int index, saved_size;
    compile_script(&script,
        "void helper(void arg, void missing) { void text; "
        "if(isempty(text)) text = \"call\"; text = text + \"x\"; "
        "observe(arg, missing, text); return text; } "
        "void main() { void result = helper(7); observe(result); }");
    CHECK(Script_Execute(&script)); CHECK(script_observations == 2);
    CHECK(observations[0].values[0].value.lVal == 7 && observations[0].values[1].value.vt == VT_EMPTY);
    clear_observations();
    for(index = 0; index < script.pinterpreter->theInstructionList.size; ++index)
    {
        Instruction *instruction = script.pinterpreter->theInstructionList.solidlist[index];
        if(instruction->OpCode == CALL) call = instruction;
        if(instruction->OpCode == CALL_NATIVE) native = instruction;
    }
    CHECK(call && native && call->theRefList->index == 2 && call->theRefList->size == 1);
    CHECK(native->nativeCall->result == native->theVal);
    take_vm_image(&expected, script.pinterpreter); CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    call->theRefList->index = INT_MAX; native->theRefList->index = INT_MIN;
    script.pinterpreter->theInstructionList.index = -37;
    CHECK(Interpreter_Checkpoint_Restore(checkpoint)); compare_vm_image(&expected, 0);
    CHECK(Script_Execute(&script)); CHECK(script_observations == 2);
    CHECK(strcmp(observations[0].values[2].text, "callxx") == 0);
    clear_observations(); CHECK(Interpreter_Checkpoint_Restore(checkpoint)); compare_vm_image(&expected, 0);

    /* Compiled borrow addresses must remain stable. Reject changed reference
     * tables, descriptors and topology before allocating or touching values. */
    saved_parameter = call->theRefList->solidlist[0];
    call->theRefList->solidlist[0] = native->theVal;
    allocation_begin(1); CHECK(!Interpreter_Checkpoint_Restore(checkpoint)); CHECK(allocation_end() == 0);
    call->theRefList->solidlist[0] = saved_parameter;
    saved_result = native->nativeCall->result; native->nativeCall->result = call->theVal;
    allocation_begin(1); CHECK(!Interpreter_Checkpoint_Restore(checkpoint)); CHECK(allocation_end() == 0);
    native->nativeCall->result = saved_result;
    saved_size = script.pinterpreter->theInstructionList.size;
    script.pinterpreter->theInstructionList.size = saved_size - 1;
    allocation_begin(1); CHECK(!Interpreter_Checkpoint_Restore(checkpoint)); CHECK(allocation_end() == 0);
    script.pinterpreter->theInstructionList.size = saved_size;
    CHECK(Interpreter_Checkpoint_Restore(checkpoint)); compare_vm_image(&expected, 0);
    release_vm_image(&expected); Interpreter_Checkpoint_Free(&checkpoint); Script_Clear(&script, 2);
}

static void exact_value_and_reference_contract(void)
{
    Script script;
    ScriptVariant *slots[8];
    ScriptVariant preserved;
    s_interpreter_checkpoint *checkpoint = NULL, *prior;
    s_vm_image expected;
    uint64_t nan_bits = UINT64_C(0x7ff8000000000345);
    size_t references, allocations;
    int index;
    compile_script(&script, "void main() { void a; void b; void c; void d; void e; void f; void g; void h; }");
    CHECK(find_data_slots(script.pinterpreter, slots, 8) == 8);
    *slots[0] = integer_value(INT32_MIN);
    slots[1]->vt = VT_INTEGER64; slots[1]->llVal = INT64_MIN;
    slots[2]->vt = VT_UINTEGER64; slots[2]->ullVal = UINT64_MAX;
    slots[3]->vt = VT_DECIMAL; slots[3]->dblVal = -0.0;
    slots[4]->vt = VT_DECIMAL; memcpy(&slots[4]->dblVal, &nan_bits, sizeof(nan_bits));
    slots[5]->vt = VT_PTR; slots[5]->ptrVal = NULL;
    CHECK(ScriptVariant_TrySetString(slots[6], "captured text", 13));
    CHECK(slots[7]->vt == VT_EMPTY);
    take_vm_image(&expected, script.pinterpreter); references = string_references();
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint)); CHECK(string_references() == references);
    /* Snapshot text must remain independent even of a native caller that
     * changes the source cache bytes without replacing its slot. */
    StrCache_Get(slots[6]->strVal)[0] = 'X';
    for(index = 0; index < 6; ++index) *slots[index] = integer_value(index + 50);
    *slots[7] = integer_value(77);
    CHECK(Interpreter_Checkpoint_Restore(checkpoint)); compare_vm_image(&expected, 0);
    prior = checkpoint; preserved = *slots[0]; allocations = tracked_count;
    slots[0]->vt = VT_PTR; slots[0]->ptrVal = &script;
    allocation_begin(1);
    CHECK(!Interpreter_Checkpoint_Capture(&checkpoint));
    CHECK(!Interpreter_Checkpoint_Restore(checkpoint));
    CHECK(allocation_end() == 0 && checkpoint == prior && tracked_count == allocations);
    *slots[0] = preserved;
    slots[0]->vt = (VARTYPE)0x4000;
    allocation_begin(1);
    CHECK(!Interpreter_Checkpoint_Capture(&checkpoint)); CHECK(!Interpreter_Checkpoint_Restore(checkpoint));
    CHECK(allocation_end() == 0 && checkpoint == prior);
    *slots[0] = preserved;
    slots[0]->vt = VT_STR; slots[0]->strVal = -1;
    allocation_begin(1);
    CHECK(!Interpreter_Checkpoint_Capture(&checkpoint)); CHECK(!Interpreter_Checkpoint_Restore(checkpoint));
    CHECK(allocation_end() == 0 && checkpoint == prior);
    *slots[0] = preserved;
    CHECK(Interpreter_Checkpoint_Restore(checkpoint)); compare_vm_image(&expected, 0);
    release_vm_image(&expected); Script_Clear(&script, 2); Interpreter_Checkpoint_Free(&checkpoint);
}

static void capture_failure_contract(void)
{
    Script first, second;
    Varlist variables;
    s_interpreter_checkpoint *checkpoint = NULL, *prior;
    s_vm_image original[2], changed[2];
    unsigned total, failure;
    size_t allocations, references;
    Varlist_Init(&variables, 1); reference_varlist = &variables;
    compile_script(&first, reference_retained_source); compile_script(&second, reference_retained_source);
    CHECK(Script_Execute(&first) && Script_Execute(&second)); clear_observations();
    take_vm_image(&original[0], first.pinterpreter); take_vm_image(&original[1], second.pinterpreter);
    allocation_begin(0); CHECK(Interpreter_Checkpoint_Capture(&checkpoint)); total = allocation_end();
    CHECK(total > 2);
    CHECK(Script_Execute(&first) && Script_Execute(&second)); clear_observations();
    take_vm_image(&changed[0], first.pinterpreter); take_vm_image(&changed[1], second.pinterpreter);
    for(failure = 1; failure <= total; ++failure)
    {
        prior = checkpoint; allocations = tracked_count; references = string_references();
        allocation_begin(failure);
        CHECK(!Interpreter_Checkpoint_Capture(&checkpoint));
        CHECK(allocation_end() >= failure);
        CHECK(checkpoint == prior && tracked_count == allocations && string_references() == references);
        compare_vm_image(&changed[0], 1); compare_vm_image(&changed[1], 1);
        CHECK(Interpreter_Checkpoint_Restore(checkpoint));
        compare_vm_image(&original[0], 0); compare_vm_image(&original[1], 0);
        CHECK(Script_Execute(&first) && Script_Execute(&second)); clear_observations();
        /* Replayed strings may acquire different cache indices. Keep a fresh
         * current image so failed capture proves even handles are untouched. */
        release_vm_image(&changed[0]); release_vm_image(&changed[1]);
        take_vm_image(&changed[0], first.pinterpreter); take_vm_image(&changed[1], second.pinterpreter);
        ++failure_cases;
    }
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    CHECK(Script_Execute(&first) && Script_Execute(&second)); clear_observations();
    CHECK(Interpreter_Checkpoint_Restore(checkpoint));
    compare_vm_image(&changed[0], 0); compare_vm_image(&changed[1], 0);
    Interpreter_Checkpoint_Free(&checkpoint);
    release_vm_image(&original[0]); release_vm_image(&original[1]);
    release_vm_image(&changed[0]); release_vm_image(&changed[1]);
    Script_Clear(&second, 2); Script_Clear(&first, 2);
    Varlist_Clear(&variables); reference_varlist = NULL;
}

/* Damon V. Caskey - 2026-12-02
 * Plans are unpublished, independently owned work. Validate catches changes
 * after staging; commit has no allocation path and preserves slot addresses.
 * Retired plans must never release cache entries belonging to a later world. */
static void prepared_restore_contract(void)
{
    Script script;
    ScriptVariant *slots[2], saved, survivors[128] = {0};
    s_interpreter_checkpoint *checkpoint = NULL;
    s_interpreter_checkpoint_restore *plan = NULL, *prior;
    s_vm_image original, changed;
    size_t allocations, references;
    Instruction *instruction;
    unsigned saved_opcode;
    int index;

    CHECK(!Interpreter_Checkpoint_Validate(NULL));
    CHECK(!Interpreter_Checkpoint_Prepare(NULL, &plan));
    Interpreter_Checkpoint_Discard(NULL); Interpreter_Checkpoint_Commit(NULL);
    Interpreter_Checkpoint_Discard(&plan); Interpreter_Checkpoint_Commit(&plan);
    compile_script(&script, "void main() { void text; void count; }");
    CHECK(find_data_slots(script.pinterpreter, slots, 2) == 2);
    CHECK(ScriptVariant_TrySetString(slots[0], "snapshot", 8));
    *slots[1] = integer_value(17);
    take_vm_image(&original, script.pinterpreter);
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    CHECK(ScriptVariant_TrySetString(slots[0], "changed", 7));
    *slots[1] = integer_value(29);
    take_vm_image(&changed, script.pinterpreter);
    CHECK(!Interpreter_Checkpoint_Prepare(checkpoint, NULL));
    CHECK(Interpreter_Checkpoint_Prepare(checkpoint, &plan));
    compare_vm_image(&changed, 1);
    prior = plan; allocations = tracked_count; references = checkpoint->references;
    allocation_begin(1);
    CHECK(!Interpreter_Checkpoint_Prepare(checkpoint, &plan));
    CHECK(allocation_end() == 1 && plan == prior && tracked_count == allocations);
    CHECK(checkpoint->references == references);
    checkpoint->references = SIZE_MAX;
    allocation_begin(1);
    CHECK(!Interpreter_Checkpoint_Prepare(checkpoint, &plan));
    CHECK(allocation_end() == 0 && plan == prior);
    checkpoint->references = references;

    Interpreter_Checkpoint_EnterExecution();
    CHECK(!Interpreter_Checkpoint_Validate(plan));
    Interpreter_Checkpoint_LeaveExecution();
    saved = *slots[1]; slots[1]->vt = VT_PTR; slots[1]->ptrVal = &script;
    CHECK(!Interpreter_Checkpoint_Validate(plan)); *slots[1] = saved;
    instruction = script.pinterpreter->theInstructionList.solidlist[0];
    saved_opcode = instruction->OpCode; instruction->OpCode = OPCODE_END;
    CHECK(!Interpreter_Checkpoint_Validate(plan)); instruction->OpCode = saved_opcode;
    compare_vm_image(&changed, 1);
    Interpreter_Checkpoint_Free(&checkpoint);
    allocation_begin(1);
    CHECK(Interpreter_Checkpoint_Validate(plan));
    Interpreter_Checkpoint_Commit(&plan);
    CHECK(allocation_end() == 0 && !plan && !checkpoint);
    compare_vm_image(&original, 0);
    release_vm_image(&original); release_vm_image(&changed);

    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    CHECK(Interpreter_Checkpoint_Prepare(checkpoint, &plan));
    Interpreter_Checkpoint_Free(&checkpoint);
    Script_Clear(&script, 2);
    CHECK(!Interpreter_Checkpoint_Validate(plan));
    clear_string_cache();
    for(index = 0; index < 128; ++index)
        CHECK(ScriptVariant_TrySetString(survivors + index, "new lifetime", 12));
    allocation_begin(1);
    CHECK(!Interpreter_Checkpoint_Validate(plan));
    Interpreter_Checkpoint_Discard(&plan);
    CHECK(allocation_end() == 0 && !plan);
    for(index = 0; index < 128; ++index)
    {
        CHECK(strcache[survivors[index].strVal].ref == 1);
        CHECK(strcmp(StrCache_Get(survivors[index].strVal), "new lifetime") == 0);
        ScriptVariant_Clear(survivors + index);
    }
    clear_string_cache();
}

static void component_commit_order_contract(void)
{
    Script script;
    Varlist variables;
    ScriptVariant *slots[1];
    s_interpreter_checkpoint *checkpoint = NULL;
    s_varlist_checkpoint *varlist_checkpoint = NULL;
    s_interpreter_checkpoint_restore *plan = NULL;
    s_varlist_checkpoint_restore *varlist_plan = NULL;
    int order;

    compile_script(&script, "void main() { void text; }");
    CHECK(find_data_slots(script.pinterpreter, slots, 1) == 1);
    Varlist_Init(&variables, 1);
    CHECK(ScriptVariant_TrySetString(slots[0], "shared snapshot", 15));
    CHECK(Varlist_SetByIndex(&variables, 0, slots[0]));
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    CHECK(Varlist_Checkpoint_Capture(&varlist_checkpoint, &variables));
    for(order = 0; order < 2; ++order)
    {
        CHECK(ScriptVariant_TrySetString(slots[0], "shared changed", 14));
        CHECK(Varlist_SetByIndex(&variables, 0, slots[0]));
        CHECK(strcache[slots[0]->strVal].ref == 2);
        CHECK(Interpreter_Checkpoint_Prepare(checkpoint, &plan));
        CHECK(Varlist_Checkpoint_Prepare(varlist_checkpoint, &variables, &varlist_plan));
        allocation_begin(1);
        CHECK(Interpreter_Checkpoint_Validate(plan));
        CHECK(Varlist_Checkpoint_Validate(varlist_plan));
        if(order)
        {
            Interpreter_Checkpoint_Commit(&plan);
            Varlist_Checkpoint_Commit(&varlist_plan);
        }
        else
        {
            Varlist_Checkpoint_Commit(&varlist_plan);
            Interpreter_Checkpoint_Commit(&plan);
        }
        CHECK(allocation_end() == 0 && !plan && !varlist_plan);
        CHECK(strcmp(StrCache_Get(slots[0]->strVal), "shared snapshot") == 0);
        CHECK(strcmp(StrCache_Get(variables.vars[1].strVal), "shared snapshot") == 0);
        CHECK(strcache[slots[0]->strVal].ref == 1);
        CHECK(strcache[variables.vars[1].strVal].ref == 1);
    }
    Interpreter_Checkpoint_Free(&checkpoint);
    Varlist_Checkpoint_Free(&varlist_checkpoint);
    Varlist_Clear(&variables); Script_Clear(&script, 2);
}

static void restore_failure_contract(void)
{
    unsigned failure, total = 0;
    /* Rebuild each trial so a successful cache growth before a later failure
     * cannot hide growth allocations from the next injected failure. */
    for(failure = 0; !failure || failure <= total; ++failure)
    {
        Script first, second;
        Varlist variables;
        ScriptVariant held[HELD_STRINGS] = {0};
        s_interpreter_checkpoint *checkpoint = NULL;
        s_vm_image original[2], changed[2];
        size_t references, baseline;
        unsigned calls;
        int held_count = 0, index;
        bool result;
        clear_string_cache(); baseline = tracked_count;
        Varlist_Init(&variables, 1); reference_varlist = &variables;
        compile_script(&first, reference_retained_source); compile_script(&second, reference_retained_source);
        CHECK(Script_Execute(&first) && Script_Execute(&second)); clear_observations();
        take_vm_image(&original[0], first.pinterpreter); take_vm_image(&original[1], second.pinterpreter);
        CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
        CHECK(Script_Execute(&first) && Script_Execute(&second)); clear_observations();
        take_vm_image(&changed[0], first.pinterpreter); take_vm_image(&changed[1], second.pinterpreter);
        while(strcache_top >= 0)
        {
            CHECK(held_count < HELD_STRINGS);
            CHECK(ScriptVariant_TrySetString(&held[held_count++], "held", 4));
        }
        references = string_references();
        allocation_begin(failure); result = Interpreter_Checkpoint_Restore(checkpoint); calls = allocation_end();
        if(!failure)
        {
            CHECK(result && calls > 3); total = calls;
            compare_vm_image(&original[0], 0); compare_vm_image(&original[1], 0);
        }
        else
        {
            CHECK(!result && calls >= failure);
            compare_vm_image(&changed[0], 1); compare_vm_image(&changed[1], 1);
            CHECK(string_references() == references);
            CHECK(Interpreter_Checkpoint_Restore(checkpoint));
            compare_vm_image(&original[0], 0); compare_vm_image(&original[1], 0);
            ++failure_cases;
        }
        CHECK(Interpreter_Checkpoint_Restore(checkpoint));
        compare_vm_image(&original[0], 0); compare_vm_image(&original[1], 0);
        for(index = 0; index < held_count; ++index) ScriptVariant_Clear(&held[index]);
        Interpreter_Checkpoint_Free(&checkpoint);
        release_vm_image(&original[0]); release_vm_image(&original[1]);
        release_vm_image(&changed[0]); release_vm_image(&changed[1]);
        Script_Clear(&second, 2); Script_Clear(&first, 2);
        Varlist_Clear(&variables); reference_varlist = NULL; clear_string_cache();
        CHECK(tracked_count == baseline);
    }
}

static void lifecycle_contract(void)
{
    Script script;
    Interpreter temporary;
    s_interpreter_checkpoint *checkpoint = NULL, *empty = NULL, *prior;
    s_vm_image image;
    char empty_text[] = "";
    CHECK(!Interpreter_Checkpoint_Capture(NULL)); CHECK(!Interpreter_Checkpoint_Restore(NULL));
    CHECK(Interpreter_Checkpoint_Capture(&empty)); CHECK(Interpreter_Checkpoint_Restore(empty));
    Interpreter_Init(&temporary, "temporary", &theFunctionList);
    CHECK(!Interpreter_Checkpoint_Restore(empty)); CHECK(!Interpreter_Checkpoint_Capture(&checkpoint));
    CHECK(!checkpoint);
    CHECK(SUCCEEDED(Interpreter_CompileInstructions(&temporary)));
    CHECK(temporary.theInstructionList.size == 0);
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint)); CHECK(Interpreter_Checkpoint_Restore(checkpoint));
    CHECK(SUCCEEDED(Interpreter_CompileInstructions(&temporary)));
    CHECK(!Interpreter_Checkpoint_Restore(checkpoint));
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    CHECK(SUCCEEDED(Interpreter_ParseText(&temporary, empty_text, 1, "temporary")));
    CHECK(!Interpreter_Checkpoint_Restore(checkpoint)); prior = checkpoint;
    CHECK(!Interpreter_Checkpoint_Capture(&checkpoint) && checkpoint == prior);
    Interpreter_Clear(&temporary); Interpreter_Checkpoint_Free(&checkpoint); Interpreter_Checkpoint_Free(&empty);

    compile_script(&script, retained_source); CHECK(Script_Execute(&script)); clear_observations();
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint)); take_vm_image(&image, script.pinterpreter);
    Interpreter_Init(&temporary, "transient", &theFunctionList); Interpreter_Clear(&temporary);
    allocation_begin(1); CHECK(!Interpreter_Checkpoint_Restore(checkpoint)); CHECK(allocation_end() == 0);
    compare_vm_image(&image, 1); release_vm_image(&image);
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    Script_Clear(&script, 2);
    allocation_begin(1); CHECK(!Interpreter_Checkpoint_Restore(checkpoint)); CHECK(allocation_end() == 0);
    compile_script(&script, retained_source);
    CHECK(!Interpreter_Checkpoint_Restore(checkpoint));
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    Script_Clear(&script, 2); clear_string_cache();
    Interpreter_Checkpoint_Free(&checkpoint); CHECK(!checkpoint);

    /* Numeric-only owners still bind to the cache lifetime. Clearing it must
     * reject before reading or rewriting any captured slot. */
    compile_script(&script, "void main() { void counter; counter = 7; }");
    CHECK(Script_Execute(&script)); CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    take_vm_image(&image, script.pinterpreter); clear_string_cache();
    allocation_begin(1); CHECK(!Interpreter_Checkpoint_Restore(checkpoint)); CHECK(allocation_end() == 0);
    compare_vm_image(&image, 1); release_vm_image(&image);
    Script_Clear(&script, 2); Interpreter_Checkpoint_Free(&checkpoint);
}

static s_interpreter_checkpoint *active_checkpoint;
static Interpreter *active_interpreter;
static unsigned active_probes;
static int active_failure;

static HRESULT fixture_probe(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    s_interpreter_checkpoint *previous = active_checkpoint;
    BOOL reset;
    (void)arguments; CHECK(count == 0 && active_interpreter);
    allocation_begin(1);
    CHECK(!Interpreter_Checkpoint_Capture(&active_checkpoint));
    CHECK(!Interpreter_Checkpoint_Restore(active_checkpoint));
    /* exit() can clear bReset while native execution is still active. */
    reset = active_interpreter->bReset; active_interpreter->bReset = FALSE;
    CHECK(!Interpreter_Checkpoint_Capture(&active_checkpoint));
    CHECK(!Interpreter_Checkpoint_Restore(active_checkpoint));
    active_interpreter->bReset = reset;
    CHECK(allocation_end() == 0 && active_checkpoint == previous);
    ++active_probes; ScriptVariant_Clear(*result);
    return active_failure ? E_FAIL : S_OK;
}

static Instruction **find_native_call(Interpreter *interpreter, SCRIPTFUNCTION function)
{
    int index;
    for(index = 0; index < interpreter->theInstructionList.size; ++index)
    {
        Instruction *instruction = interpreter->theInstructionList.solidlist[index];
        if(instruction->functionRef == function) return (Instruction **)&interpreter->theInstructionList.solidlist[index];
    }
    CHECK(0); return NULL;
}

/*
 * Damon V. Caskey
 * 2026-12-02
 * Production-time stamps must survive real VM assignments and native results.
 * Reuse deliberately keeps the same allocation address and sometimes the
 * same spawn ID: only the independent lifetime can distinguish those worlds.
 */
static entity reference_entity;
static unsigned entity_native_calls;

static void reference_entity_begin(uint64_t unique_id)
{
    CHECK(entity_pool_reserve(4));
    CHECK(entity_pool_set(2, &reference_entity));
    CHECK(entity_pool_begin_lifetime(2, &reference_entity, unique_id));
}

static HRESULT fixture_entity_source(ScriptVariant **arguments,
    ScriptVariant **result, int count)
{
    (void)arguments;
    CHECK(count == 0);
    return ScriptVariant_SetEntity(*result, &reference_entity);
}

static HRESULT fixture_entity_use(ScriptVariant **arguments,
    ScriptVariant **result, int count)
{
    /* Count before examining the argument. The stale-value tests require the
     * dispatcher to reject the call before this function executes at all. */
    ++entity_native_calls;
    CHECK(count == 1 && arguments[0]->vt == VT_PTR);
    ScriptVariant_ChangeType(*result, VT_INTEGER);
    (*result)->lVal = 1;
    return S_OK;
}

static void entity_variant_contract(void)
{
    ScriptVariant original = {0}, copy = {0}, fresh = {0}, raw = {0};
    ScriptVariant text = {0}, unchanged, malformed = {0};
    ScriptVariantStringView view;
    char before[128], after[128];
    s_entity_reference no_reference = {0};
    size_t references;
    entity foreign = {0};

    reference_entity_begin(UINT64_C(0x100000001));
    raw.vt = VT_PTR; raw.ptrVal = &reference_entity;
    CHECK(!ScriptVariant_IsEntityReference(&raw));
    CHECK(ScriptVariant_ValidateEntityReference(&raw));
    CHECK(!ScriptVariant_IsCheckpointSafeReference(&raw));
    CHECK(SUCCEEDED(ScriptVariant_SetEntity(&original, &reference_entity)));
    CHECK(ScriptVariant_IsCheckpointSafeReference(&original));
    CHECK(original.vt == VT_PTR && original.ptrVal == raw.ptrVal);
    ScriptVariant_Copy(&copy, &original); ScriptVariant_Copy(&copy, &copy);
    CHECK(ScriptVariant_Assign(&fresh, &copy) == &copy);
    CHECK(ScriptVariant_Eq(&original, &copy)->lVal == 1);
    CHECK(ScriptVariant_Eq(&original, &fresh)->lVal == 1);
    CHECK(ScriptVariant_Eq(&original, &raw)->lVal == 0);
    CHECK(ScriptVariant_Eq(&raw, &raw)->lVal == 1);
    CHECK(SUCCEEDED(ScriptVariant_GetStringView(&original, before, sizeof(before), &view)));
    CHECK(strncmp(before, "#entity:2:4294967297:", 21) == 0);
    unchanged = original;
    CHECK(FAILED(ScriptVariant_SetEntity(&original, &foreign)));
    CHECK(memcmp(&unchanged, &original, sizeof(original)) == 0);
    CHECK(FAILED(ScriptVariant_SetEntity(NULL, &reference_entity)));

    entity_pool_end_lifetime(2, &reference_entity);
    CHECK(!ScriptVariant_ValidateEntityReference(&original));
    CHECK(!ScriptVariant_IsCheckpointSafeReference(&original));
    ScriptVariant_Copy(&copy, &original); ScriptVariant_Copy(&copy, &copy);
    CHECK(copy.entity_ref.lifetime == original.entity_ref.lifetime);
    CHECK(!ScriptVariant_ValidateEntityReference(&copy));
    CHECK(ScriptVariant_Eq(&original, &copy)->lVal == 1);
    CHECK(ScriptVariant_IsTrue(&copy));
    /* Retired identity remains logically non-null. Negation must consume
     * that identity without evaluating its old address or retaining its tag. */
    ScriptVariant_Copy(&malformed, &copy);
    ScriptVariant_Boolean_Not(&malformed);
    CHECK(malformed.vt == VT_INTEGER && malformed.lVal == 0);
    CHECK(!ScriptVariant_IsEntityReference(&malformed));
    CHECK(SUCCEEDED(ScriptVariant_GetStringView(&copy, after, sizeof(after), &view)));
    CHECK(strcmp(before, after) == 0);
    reference_entity_begin(UINT64_C(0x100000001));
    CHECK(SUCCEEDED(ScriptVariant_SetEntity(&fresh, &reference_entity)));
    CHECK(fresh.entity_ref.unique_id == original.entity_ref.unique_id);
    CHECK(fresh.entity_ref.lifetime != original.entity_ref.lifetime);
    CHECK(ScriptVariant_Eq(&original, &fresh)->lVal == 0);
    CHECK(ScriptVariant_Ne(&original, &fresh)->lVal == 1);
    CHECK(!ScriptVariant_ValidateEntityReference(&original));

    malformed = fresh; malformed.vt = VT_INTEGER; malformed.lVal = 7;
    CHECK(!ScriptVariant_ValidateEntityReference(&malformed));
    CHECK(!ScriptVariant_IsCheckpointSafeReference(&malformed));
    malformed = fresh; malformed.ptrVal = &foreign;
    CHECK(!ScriptVariant_ValidateEntityReference(&malformed));
    ScriptVariant_ChangeType(&copy, VT_PTR);
    CHECK(memcmp(&copy.entity_ref, &no_reference, sizeof(no_reference)) == 0);
    CHECK(!ScriptVariant_IsCheckpointSafeReference(&copy));
    CHECK(SUCCEEDED(ScriptVariant_SetEntity(&copy, NULL)));
    CHECK(copy.vt == VT_PTR && !copy.ptrVal);
    CHECK(ScriptVariant_IsCheckpointSafeReference(&copy));

    /* The cache-hit parser path used to assign vt directly. Replacing a
     * stamped entity with interned text must clear its provenance as well. */
    CHECK(ScriptVariant_TrySetString(&text, "interned", 8));
    CHECK(SUCCEEDED(ScriptVariant_SetEntity(&copy, &reference_entity)));
    CHECK(SUCCEEDED(ScriptVariant_ParseStringConstant(&copy, "interned")));
    CHECK(!ScriptVariant_IsEntityReference(&copy) && copy.vt == VT_STR);
    references = string_references();
    ScriptVariant_Copy(&copy, &copy);
    CHECK(string_references() == references);
    CHECK(strcmp(StrCache_Get(copy.strVal), "interned") == 0);
    CHECK(SUCCEEDED(ScriptVariant_ParseStringConstant(&copy, "interned")));
    CHECK(string_references() == references);
    ScriptVariant_Clear(&copy); ScriptVariant_Clear(&text);
    CHECK(SUCCEEDED(ScriptVariant_SetEntity(&copy, &reference_entity)));
    ScriptVariant_Clear(&copy);
    CHECK(copy.vt == VT_EMPTY && !ScriptVariant_IsEntityReference(&copy));
    memset(&malformed, 0xff, sizeof(malformed)); ScriptVariant_Init(&malformed);
    CHECK(malformed.vt == VT_EMPTY && !ScriptVariant_IsEntityReference(&malformed));
    CHECK(!ScriptVariant_ValidateEntityReference(NULL));
    CHECK(!ScriptVariant_IsCheckpointSafeReference(NULL));
    entity_pool_reset();
    CHECK(!ScriptVariant_ValidateEntityReference(&fresh));
    CHECK(SUCCEEDED(ScriptVariant_GetStringView(&original, after, sizeof(after), &view)));
    CHECK(strcmp(before, after) == 0);
    ScriptVariant_Clear(&original); ScriptVariant_Clear(&fresh); ScriptVariant_Clear(&raw);
}

static size_t replace_entity_slots(Interpreter *interpreter)
{
    size_t changed = 0;
    int index;
    for(index = 0; index < interpreter->theInstructionList.size; ++index)
    {
        Instruction *instruction = interpreter->theInstructionList.solidlist[index];
        if(ScriptVariant_IsEntityReference(instruction->theVal))
        {
            ScriptVariant_ChangeType(instruction->theVal, VT_INTEGER);
            instruction->theVal->lVal = 700 + (LONG)changed++;
        }
    }
    return changed;
}

static void entity_checkpoint_contract(void)
{
    Script owner, alias;
    s_interpreter_checkpoint *checkpoint = NULL, *scalars = NULL;
    s_interpreter_checkpoint_restore *plan = NULL;
    s_vm_image original, changed;
    ScriptVariant stale, *data[4];
    size_t tagged, index;

    reference_entity_begin(73);
    compile_script(&owner,
        "void relay(void value) { return value; } "
        "void main() { void retained; void copied; "
        "if(isempty(retained)) retained = entity_source(); copied = retained; "
        "observe(retained, copied, relay(copied)); }");
    Script_Init(&alias, NULL, NULL, 1); Script_Copy(&alias, &owner, 0);
    CHECK(Script_Execute(&owner));
    CHECK(script_observations == 1 && observations[0].count == 3);
    stale = observations[0].values[0].value;
    for(index = 0; index < 3; ++index)
    {
        CHECK(ScriptVariant_ValidateEntityReference(&observations[0].values[index].value));
        CHECK(observations[0].values[index].value.entity_ref.lifetime == stale.entity_ref.lifetime);
    }
    clear_observations();
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    CHECK(checkpoint->owner_count == 1);
    take_vm_image(&original, owner.pinterpreter);
    tagged = replace_entity_slots(owner.pinterpreter); CHECK(tagged >= 5);
    CHECK(Interpreter_Checkpoint_Restore(checkpoint)); compare_vm_image(&original, 0);
    CHECK(Script_Execute(&alias));
    CHECK(script_observations == 1);
    CHECK(observations[0].values[0].value.entity_ref.lifetime == stale.entity_ref.lifetime);
    clear_observations();

    /* Lifetime can change after preparation without changing any VM pointer
     * or value. Final validation must recheck the saved target before commit. */
    CHECK(Interpreter_Checkpoint_Prepare(checkpoint, &plan));
    entity_pool_end_lifetime(2, &reference_entity);
    CHECK(!Interpreter_Checkpoint_Validate(plan));
    Interpreter_Checkpoint_Discard(&plan); CHECK(!plan);
    /* The second invocation can also leave the retained pointer in a load
     * temporary used by isempty(), which was empty on the first invocation. */
    CHECK(replace_entity_slots(owner.pinterpreter) >= tagged);
    take_vm_image(&changed, owner.pinterpreter);
    CHECK(!Interpreter_Checkpoint_Restore(checkpoint)); compare_vm_image(&changed, 1);
    reference_entity_begin(73);
    CHECK(!Interpreter_Checkpoint_Restore(checkpoint)); compare_vm_image(&changed, 1);
    CHECK(Interpreter_Checkpoint_Capture(&scalars));

    /* Current stale values must reject even when the saved image is entirely
     * scalar. A copied old reference must never become an unguarded raw one. */
    CHECK(find_data_slots(owner.pinterpreter, data, 4) >= 2);
    ScriptVariant_Copy(data[0], &stale);
    CHECK(!Interpreter_Checkpoint_Capture(&scalars));
    CHECK(!Interpreter_Checkpoint_Restore(scalars));
    CHECK(data[0]->entity_ref.lifetime == stale.entity_ref.lifetime);
    data[0]->vt = VT_INTEGER; data[0]->lVal = 99;
    CHECK(!Interpreter_Checkpoint_Capture(&scalars));
    CHECK(!Interpreter_Checkpoint_Restore(scalars));
    ScriptVariant_Clear(data[0]);
    CHECK(Interpreter_Checkpoint_Restore(scalars)); compare_vm_image(&changed, 0);
    release_vm_image(&original); release_vm_image(&changed);
    Script_Clear(&alias, 2); Script_Clear(&owner, 2);
    entity_pool_reset();
    Interpreter_Checkpoint_Free(&checkpoint); Interpreter_Checkpoint_Free(&scalars);
}

static void entity_native_dispatch_contract(void)
{
    Script script;
    Instruction **call;
    ScriptVariant *argument, stale;
    unsigned expected = 0;
    int generic;

    reference_entity_begin(91); entity_native_calls = 0;
    compile_script(&script,
        "void main() { void value; value = entity_source(); entity_use(value); }");
    CHECK(Script_Execute(&script)); CHECK(entity_native_calls == ++expected);
    call = find_native_call(script.pinterpreter, fixture_entity_use);
    CHECK((*call)->OpCode == CALL_NATIVE);
    argument = ((ScriptVariant **)(*call)->theRefList->solidlist)[0];
    CHECK(ScriptVariant_IsEntityReference(argument)); stale = *argument;
    for(generic = 0; generic < 2; ++generic)
    {
        Interpreter_Reset(script.pinterpreter); script.pinterpreter->pCurrentInstruction = call;
        CHECK(SUCCEEDED(generic ? Interpreter_Call(script.pinterpreter)
            : Interpreter_EvalInstruction(script.pinterpreter)));
        CHECK(entity_native_calls == ++expected);
    }
    entity_pool_end_lifetime(2, &reference_entity);
    for(generic = 0; generic < 2; ++generic)
    {
        Interpreter_Reset(script.pinterpreter); script.pinterpreter->pCurrentInstruction = call;
        CHECK(FAILED(generic ? Interpreter_Call(script.pinterpreter)
            : Interpreter_EvalInstruction(script.pinterpreter)));
        CHECK(entity_native_calls == expected && !interpreter_checkpoint_depth);
    }
    reference_entity_begin(92);
    ScriptVariant_Copy(argument, &stale);
    for(generic = 0; generic < 2; ++generic)
    {
        Interpreter_Reset(script.pinterpreter); script.pinterpreter->pCurrentInstruction = call;
        CHECK(FAILED(generic ? Interpreter_Call(script.pinterpreter)
            : Interpreter_EvalInstruction(script.pinterpreter)));
        CHECK(entity_native_calls == expected);
    }
    CHECK(SUCCEEDED(ScriptVariant_SetEntity(argument, &reference_entity)));
    argument->vt = VT_INTEGER; argument->lVal = 5;
    Interpreter_Reset(script.pinterpreter); script.pinterpreter->pCurrentInstruction = call;
    CHECK(FAILED(Interpreter_EvalInstruction(script.pinterpreter)));
    CHECK(entity_native_calls == expected);
    CHECK(SUCCEEDED(ScriptVariant_SetEntity(argument, &reference_entity)));
    for(generic = 0; generic < 2; ++generic)
    {
        Interpreter_Reset(script.pinterpreter); script.pinterpreter->pCurrentInstruction = call;
        CHECK(SUCCEEDED(generic ? Interpreter_Call(script.pinterpreter)
            : Interpreter_EvalInstruction(script.pinterpreter)));
        CHECK(entity_native_calls == ++expected);
    }
    ScriptVariant_ChangeType(argument, VT_PTR); argument->ptrVal = &reference_entity;
    Interpreter_Reset(script.pinterpreter); script.pinterpreter->pCurrentInstruction = call;
    CHECK(SUCCEEDED(Interpreter_EvalInstruction(script.pinterpreter)));
    CHECK(entity_native_calls == ++expected); /* Existing raw native API. */
    CHECK(SUCCEEDED(ScriptVariant_SetEntity(argument, &reference_entity)));
    entity_pool_reset();
    Interpreter_Reset(script.pinterpreter); script.pinterpreter->pCurrentInstruction = call;
    CHECK(FAILED(Interpreter_EvalInstruction(script.pinterpreter)));
    CHECK(entity_native_calls == expected);
    Script_Clear(&script, 2);
}

static unsigned varlist_native_calls;

static HRESULT fixture_varlist_source(ScriptVariant **arguments,
    ScriptVariant **result, int count)
{
    (void)arguments; CHECK(count == 0 && reference_varlist);
    return ScriptVariant_SetVarlist(*result, reference_varlist);
}

static HRESULT fixture_varlist_use(ScriptVariant **arguments,
    ScriptVariant **result, int count)
{
    ++varlist_native_calls;
    CHECK(count == 1 && ScriptVariant_GetVarlist(arguments[0]) == reference_varlist);
    ScriptVariant_ChangeType(*result, VT_INTEGER); (*result)->lVal = 1;
    return S_OK;
}

static size_t replace_varlist_slots(Interpreter *interpreter)
{
    size_t changed = 0;
    int index;
    for(index = 0; index < interpreter->theInstructionList.size; ++index)
    {
        Instruction *instruction = interpreter->theInstructionList.solidlist[index];
        if(ScriptVariant_IsVarlistReference(instruction->theVal))
        {
            ScriptVariant_ChangeType(instruction->theVal, VT_INTEGER);
            instruction->theVal->lVal = 900 + (LONG)changed++;
        }
    }
    return changed;
}

/* Retained VM references borrow the owner lifetime. Replacing every current
 * slot with a scalar must not conceal an invalid target in the saved image. */
static void varlist_checkpoint_contract(void)
{
    Script owner, alias;
    s_interpreter_checkpoint *checkpoint = NULL, *scalars = NULL, *prior;
    s_interpreter_checkpoint_restore *plan = NULL;
    s_vm_image original, changed;
    ScriptVariant stale, *data[4];
    size_t tagged, index, allocations;
    uint64_t lifetime;

    reference_varlist = malloc(sizeof(*reference_varlist)); CHECK(reference_varlist);
    Varlist_Init(reference_varlist, 2);
    compile_script(&owner,
        "void relay(void value) { return value; } "
        "void main() { void retained; void copied; "
        "if(isempty(retained)) retained = varlist_source(); copied = retained; "
        "observe(retained, copied, relay(copied)); }");
    Script_Init(&alias, NULL, NULL, 1); Script_Copy(&alias, &owner, 0);
    CHECK(Script_Execute(&owner));
    CHECK(script_observations == 1 && observations[0].count == 3);
    stale = observations[0].values[0].value;
    for(index = 0; index < 3; ++index)
    {
        CHECK(ScriptVariant_IsVarlistReference(&observations[0].values[index].value));
        CHECK(ScriptVariant_GetVarlist(&observations[0].values[index].value) == reference_varlist);
        CHECK(observations[0].values[index].value.varlist_ref.lifetime == stale.varlist_ref.lifetime);
    }
    clear_observations();
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    CHECK(checkpoint->owner_count == 1);
    take_vm_image(&original, owner.pinterpreter);
    tagged = replace_varlist_slots(owner.pinterpreter); CHECK(tagged >= 5);
    CHECK(Interpreter_Checkpoint_Restore(checkpoint)); compare_vm_image(&original, 0);
    CHECK(Script_Execute(&alias));
    CHECK(script_observations == 1);
    CHECK(observations[0].values[0].value.varlist_ref.lifetime == stale.varlist_ref.lifetime);
    clear_observations();

    CHECK(Interpreter_Checkpoint_Prepare(checkpoint, &plan));
    lifetime = reference_varlist->checkpoint_lifetime;
    Varlist_Checkpoint_BeginLifetime(reference_varlist);
    CHECK(reference_varlist->checkpoint_lifetime != lifetime);
    allocation_begin(1);
    CHECK(!Interpreter_Checkpoint_Validate(plan));
    Interpreter_Checkpoint_Discard(&plan);
    CHECK(allocation_end() == 0 && !plan);
    CHECK(replace_varlist_slots(owner.pinterpreter) >= tagged);
    take_vm_image(&changed, owner.pinterpreter);
    CHECK(!Interpreter_Checkpoint_Restore(checkpoint)); compare_vm_image(&changed, 1);
    CHECK(Interpreter_Checkpoint_Capture(&scalars));

    CHECK(find_data_slots(owner.pinterpreter, data, 4) >= 2);
    ScriptVariant_Copy(data[0], &stale);
    prior = scalars; allocations = tracked_count;
    allocation_begin(1);
    CHECK(!Interpreter_Checkpoint_Capture(&scalars));
    CHECK(!Interpreter_Checkpoint_Restore(scalars));
    CHECK(allocation_end() == 0 && scalars == prior && tracked_count == allocations);
    CHECK(data[0]->varlist_ref.lifetime == stale.varlist_ref.lifetime);
    data[0]->vt = VT_INTEGER; data[0]->lVal = 99;
    CHECK(!Interpreter_Checkpoint_Capture(&scalars));
    CHECK(!Interpreter_Checkpoint_Restore(scalars));
    ScriptVariant_Clear(data[0]);
    data[0]->reference_kind = UINT32_MAX;
    CHECK(!Interpreter_Checkpoint_Capture(&scalars));
    CHECK(!Interpreter_Checkpoint_Restore(scalars));
    ScriptVariant_Clear(data[0]);
    CHECK(Interpreter_Checkpoint_Restore(scalars)); compare_vm_image(&changed, 0);
    release_vm_image(&original); release_vm_image(&changed);

    /* Reinitializing the same allocation cannot revive saved references. */
    CHECK(ScriptVariant_SetVarlist(data[0], reference_varlist) == S_OK);
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    CHECK(replace_varlist_slots(owner.pinterpreter) == 1);
    take_vm_image(&changed, owner.pinterpreter);
    lifetime = reference_varlist->checkpoint_lifetime;
    Varlist_Clear(reference_varlist); Varlist_Init(reference_varlist, 2);
    CHECK(reference_varlist->checkpoint_lifetime != lifetime);
    CHECK(!Interpreter_Checkpoint_Restore(checkpoint)); compare_vm_image(&changed, 1);
    release_vm_image(&changed);

    /* Validate staged references after the actual pointed-to allocation is
     * freed. Discard and checkpoint destruction must also avoid that address. */
    CHECK(ScriptVariant_SetVarlist(data[0], reference_varlist) == S_OK);
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    CHECK(Interpreter_Checkpoint_Prepare(checkpoint, &plan));
    Varlist_Clear(reference_varlist); free(reference_varlist); reference_varlist = NULL;
    CHECK(replace_varlist_slots(owner.pinterpreter) == 1);
    take_vm_image(&changed, owner.pinterpreter);
    allocation_begin(1);
    CHECK(!Interpreter_Checkpoint_Validate(plan));
    Interpreter_Checkpoint_Discard(&plan);
    CHECK(!Interpreter_Checkpoint_Restore(checkpoint));
    CHECK(allocation_end() == 0 && !plan);
    compare_vm_image(&changed, 1); release_vm_image(&changed);
    Script_Clear(&alias, 2); Script_Clear(&owner, 2);
    Interpreter_Checkpoint_Free(&checkpoint); Interpreter_Checkpoint_Free(&scalars);
}

static void varlist_native_dispatch_contract(void)
{
    Script script;
    Varlist variables;
    Instruction **call;
    ScriptVariant *argument, stale;
    unsigned expected = 0;
    int generic, invalid;

    Varlist_Init(&variables, 2); reference_varlist = &variables; varlist_native_calls = 0;
    compile_script(&script,
        "void main() { void value; value = varlist_source(); varlist_use(value); }");
    CHECK(Script_Execute(&script)); CHECK(varlist_native_calls == ++expected);
    call = find_native_call(script.pinterpreter, fixture_varlist_use);
    CHECK((*call)->OpCode == CALL_NATIVE);
    argument = ((ScriptVariant **)(*call)->theRefList->solidlist)[0];
    CHECK(ScriptVariant_IsVarlistReference(argument)); stale = *argument;
    for(generic = 0; generic < 2; ++generic)
    {
        Interpreter_Reset(script.pinterpreter); script.pinterpreter->pCurrentInstruction = call;
        CHECK(SUCCEEDED(generic ? Interpreter_Call(script.pinterpreter)
            : Interpreter_EvalInstruction(script.pinterpreter)));
        CHECK(varlist_native_calls == ++expected);
    }
    Varlist_Clear(&variables);
    for(invalid = 0; invalid < 4; ++invalid)
    {
        if(invalid == 1) Varlist_Init(&variables, 2);
        ScriptVariant_Copy(argument, &stale);
        if(invalid == 2) { argument->vt = VT_INTEGER; argument->lVal = 5; }
        if(invalid == 3) argument->reference_kind = UINT32_MAX;
        for(generic = 0; generic < 2; ++generic)
        {
            Interpreter_Reset(script.pinterpreter); script.pinterpreter->pCurrentInstruction = call;
            CHECK(FAILED(generic ? Interpreter_Call(script.pinterpreter)
                : Interpreter_EvalInstruction(script.pinterpreter)));
            CHECK(varlist_native_calls == expected && !interpreter_checkpoint_depth);
        }
    }
    CHECK(ScriptVariant_SetVarlist(argument, &variables) == S_OK);
    for(generic = 0; generic < 2; ++generic)
    {
        Interpreter_Reset(script.pinterpreter); script.pinterpreter->pCurrentInstruction = call;
        CHECK(SUCCEEDED(generic ? Interpreter_Call(script.pinterpreter)
            : Interpreter_EvalInstruction(script.pinterpreter)));
        CHECK(varlist_native_calls == ++expected);
    }
    ScriptVariant_ChangeType(argument, VT_PTR); argument->ptrVal = &variables;
    Interpreter_Reset(script.pinterpreter); script.pinterpreter->pCurrentInstruction = call;
    CHECK(SUCCEEDED(Interpreter_EvalInstruction(script.pinterpreter)));
    CHECK(varlist_native_calls == ++expected); /* Existing live raw native API. */
    CHECK(argument->reference_kind == SCRIPT_REFERENCE_NONE);
    Script_Clear(&script, 2); Varlist_Clear(&variables); reference_varlist = NULL;
}

static void execution_boundary_contract(void)
{
    Script script;
    Instruction **call;
    unsigned expected = 0;
    int failure;
    compile_script(&script, "void main() { probe(); }");
    active_interpreter = script.pinterpreter; active_probes = 0;
    CHECK(Interpreter_Checkpoint_Capture(&active_checkpoint));
    CHECK(Script_Execute(&script)); CHECK(active_probes == ++expected);
    CHECK(Interpreter_Checkpoint_Restore(active_checkpoint));
    call = find_native_call(active_interpreter, fixture_probe);
    for(failure = 0; failure < 2; ++failure)
    {
        HRESULT result;
        active_failure = failure;
        Interpreter_Reset(active_interpreter);
        result = Interpreter_EvaluateImmediate(active_interpreter);
        CHECK((FAILED(result) != 0) == failure && active_probes == ++expected);
        CHECK(Interpreter_Checkpoint_Restore(active_checkpoint));
        Interpreter_Reset(active_interpreter); active_interpreter->pCurrentInstruction = active_interpreter->pMainEntry;
        result = Interpreter_EvaluateCall(active_interpreter);
        CHECK((FAILED(result) != 0) == failure && active_probes == ++expected);
        CHECK(Interpreter_Checkpoint_Restore(active_checkpoint));
        Interpreter_Reset(active_interpreter); active_interpreter->pCurrentInstruction = call;
        result = Interpreter_EvalInstruction(active_interpreter);
        CHECK((FAILED(result) != 0) == failure && active_probes == ++expected);
        CHECK(Interpreter_Checkpoint_Restore(active_checkpoint));
        Interpreter_Reset(active_interpreter); active_interpreter->pCurrentInstruction = call;
        result = Interpreter_Call(active_interpreter);
        CHECK((FAILED(result) != 0) == failure && active_probes == ++expected);
        CHECK(Interpreter_Checkpoint_Restore(active_checkpoint));
    }
    active_failure = 0;
    CHECK(FAILED(Interpreter_Call(NULL))); CHECK(Interpreter_Checkpoint_Restore(active_checkpoint));
    Interpreter_Checkpoint_Free(&active_checkpoint); Script_Clear(&script, 2); active_interpreter = NULL;
}

static Script *nested_owner;
static Script nested_created;
static int nested_entered;

static HRESULT fixture_nested(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    (void)arguments; CHECK(count == 0);
    if(!nested_entered)
    {
        nested_entered = 1;
        CHECK(Script_Execute(nested_owner));
    }
    else
    {
        compile_script(&nested_created, retained_source);
        CHECK(Script_Execute(&nested_created));
    }
    ScriptVariant_Clear(*result); return S_OK;
}

static void nested_registry_contract(void)
{
    Script script;
    s_interpreter_checkpoint *checkpoint = NULL;
    compile_script(&script, "void main() { nested(); }");
    nested_owner = &script; nested_entered = 0; no_cmd_compatible = 1;
    CHECK(Script_Execute(&script)); no_cmd_compatible = 0;
    CHECK(script_observations == 1 && observations[0].values[0].value.lVal == 1);
    clear_observations(); CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    CHECK(checkpoint->owner_count == 2);
    CHECK(Script_Execute(&nested_created));
    CHECK(script_observations == 1 && observations[0].values[0].value.lVal == 2);
    clear_observations(); CHECK(Interpreter_Checkpoint_Restore(checkpoint));
    CHECK(Script_Execute(&nested_created));
    CHECK(script_observations == 1 && observations[0].values[0].value.lVal == 2);
    clear_observations(); Interpreter_Checkpoint_Free(&checkpoint);
    Script_Clear(&nested_created, 2); Script_Clear(&script, 2); nested_owner = NULL;
}

static void exhaustion_contract(void)
{
    uint64_t saved_epoch = interpreter_checkpoint_epoch;
    size_t saved_depth = interpreter_checkpoint_depth;
    bool saved_exhausted = interpreter_checkpoint_execution_exhausted;
    s_interpreter_checkpoint *checkpoint = NULL, *previous;
    Interpreter temporary;
    Script script;
    unsigned init_allocations;
    CHECK(!interpreter_checkpoint_registry && !saved_depth && !saved_exhausted);
    interpreter_checkpoint_epoch = UINT64_MAX;
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    Interpreter_Init(&temporary, "exhausted", &theFunctionList);
    CHECK(interpreter_checkpoint_epoch == 0);
    CHECK(!Interpreter_Checkpoint_Restore(checkpoint)); previous = checkpoint;
    CHECK(!Interpreter_Checkpoint_Capture(&checkpoint) && checkpoint == previous);
    CHECK(SUCCEEDED(Interpreter_CompileInstructions(&temporary)));
    Interpreter_Clear(&temporary); CHECK(!interpreter_checkpoint_registry);
    Interpreter_Checkpoint_Free(&checkpoint);
    interpreter_checkpoint_epoch = saved_epoch;

    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    interpreter_checkpoint_depth = SIZE_MAX;
    Interpreter_Checkpoint_EnterExecution();
    CHECK(interpreter_checkpoint_execution_exhausted);
    CHECK(!Interpreter_Checkpoint_Capture(&checkpoint)); CHECK(!Interpreter_Checkpoint_Restore(checkpoint));
    Interpreter_Checkpoint_LeaveExecution(); Interpreter_Checkpoint_Free(&checkpoint);
    interpreter_checkpoint_depth = saved_depth; interpreter_checkpoint_execution_exhausted = saved_exhausted;

    /* Optional checkpoint registry storage must not turn ordinary script
     * initialization into a new fatal-allocation path. */
    allocation_begin(0); Interpreter_Init(&temporary, "registry-allocation", &theFunctionList);
    init_allocations = allocation_end(); CHECK(init_allocations > 0);
    Interpreter_Clear(&temporary);
    allocation_begin(init_allocations); Interpreter_Init(&temporary, "registry-allocation", &theFunctionList);
    CHECK(allocation_end() == init_allocations && interpreter_checkpoint_epoch == 0);
    CHECK(SUCCEEDED(Interpreter_CompileInstructions(&temporary)));
    CHECK(!Interpreter_Checkpoint_Capture(&checkpoint));
    Interpreter_Clear(&temporary); CHECK(!interpreter_checkpoint_registry);
    interpreter_checkpoint_epoch = saved_epoch;

    compile_script(&script, retained_source); CHECK(Script_Execute(&script)); clear_observations();
    CHECK(Interpreter_Checkpoint_Capture(&checkpoint));
    Script_Clear(&script, 2); Interpreter_Checkpoint_Free(&checkpoint);
}

static void register_functions(void)
{
    List_Init(&theFunctionList); List_Init(&scriptheap);
#include "interpreter_checkpoint_registration.inc"
    List_InsertAfter(&theFunctionList, (void *)fixture_observe, "observe");
    List_InsertAfter(&theFunctionList, (void *)fixture_probe, "probe");
    List_InsertAfter(&theFunctionList, (void *)fixture_nested, "nested");
    List_InsertAfter(&theFunctionList, (void *)fixture_entity_source, "entity_source");
    List_InsertAfter(&theFunctionList, (void *)fixture_entity_use, "entity_use");
    List_InsertAfter(&theFunctionList, (void *)fixture_varlist_source, "varlist_source");
    List_InsertAfter(&theFunctionList, (void *)fixture_varlist_use, "varlist_use");
    ImportCache_Init(&theFunctionList); Varlist_Init(&global_var_list, 0);
}

int main(void)
{
    size_t baseline = tracked_count;
    register_functions();
    mixed_comparison_continuation_contract();
    retained_continuation_contract();
    composed_shared_continuation_contract();
    imported_continuation_contract();
    call_cursor_and_structure_contract();
    exact_value_and_reference_contract();
    prepared_restore_contract();
    component_commit_order_contract();
    entity_variant_contract();
    entity_checkpoint_contract();
    entity_native_dispatch_contract();
    varlist_checkpoint_contract();
    varlist_native_dispatch_contract();
    capture_failure_contract();
    restore_failure_contract();
    lifecycle_contract();
    execution_boundary_contract();
    nested_registry_contract();
    exhaustion_contract();
    CHECK(!interpreter_checkpoint_registry && !interpreter_checkpoint_depth);
    ImportCache_Clear(); List_Clear(&scriptheap); List_Clear(&theFunctionList);
    Varlist_Clear(&global_var_list); random_node_clear_dynamic(); clear_string_cache();
    CHECK(tracked_count == baseline);
    printf("Interpreter checkpoint tests passed (%u checks, %u injected allocation failures, shared/imported continuation verified).\n", checks, failure_cases);
    return 0;
}
