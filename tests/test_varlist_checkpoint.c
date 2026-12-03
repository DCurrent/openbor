/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Production variable ownership, checked string construction, transactional
 * failure, and compiled-script continuation. Container checkpoints deliberately
 * leave persistent interpreter slots and pointer-owned objects outside scope.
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
/* Private observations exercise reference/lifetime exhaustion without adding
 * production test hooks. Include while production allocation macros apply. */
#include "../engine/source/scriptlib/ScriptVariant.c"
#include "../engine/source/openborscript/varlist_registry.c"
#include "../engine/source/openborscript/varlist_checkpoint.c"
#undef printf
#undef malloc
#undef calloc
#undef realloc
#undef strdup

enum { TRACKED_ALLOCATIONS = 32768, IMAGE_LIMIT = 160, OBSERVATIONS = 16, OBSERVATION_VALUES = 10 };
static unsigned checks, script_observations, failure_cases;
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
    /* Retire the tracking entry before realloc can invalidate its address. */
    track_remove(pointer);
    result = __real_realloc(pointer, size);
    if(result) track_add(result);
    else if(size) track_add(pointer);
    return result;
}

void __wrap_free(void *pointer)
{
    track_remove(pointer);
    __real_free(pointer);
}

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
int openpackfile(const char *path, const char *archive) { (void)path; (void)archive; return -1; }
int closepackfile(int handle) { (void)handle; return -1; }
int readpackfile(int handle, void *buffer, int length) { (void)handle; (void)buffer; (void)length; return 0; }
int seekpackfile(int handle, int offset, int origin) { (void)handle; (void)offset; (void)origin; return -1; }
bool Script_MapStringConstants(Instruction *instruction) { (void)instruction; return true; }

char packfile[MAX_FILENAME_LEN];
Varlist global_var_list;
List theFunctionList;
Script *pcurrentscript;
int max_script_vars = 4, no_nested_script, no_cmd_compatible;
static List scriptheap;
static entity fixture_entity;
static Varlist *fixture_array;

#include "varlist_checkpoint_engine.inc"

typedef struct s_value_image
{
    ScriptVariant value;
    char *text;
    size_t length;
} s_value_image;

typedef struct s_varlist_image
{
    int magic, length, named_count, list_index, cursor;
    uint64_t lifetime;
    List *list_address;
    ScriptVariant *vars_address;
    Node *current_address;
    s_value_image indexed[IMAGE_LIMIT], named[IMAGE_LIMIT];
    char *names[IMAGE_LIMIT];
    Node *nodes[IMAGE_LIMIT];
    ScriptVariant *values[IMAGE_LIMIT];
} s_varlist_image;

static char *copy_text(const char *text, size_t length)
{
    char *result = malloc(length + 1);
    CHECK(result);
    memcpy(result, text, length); result[length] = 0;
    return result;
}

static void value_image(s_value_image *image, const ScriptVariant *value)
{
    ScriptVariantStringView view;
    memset(image, 0, sizeof(*image));
    image->value = *value;
    if(value->vt == VT_STR)
    {
        CHECK(ScriptVariant_GetStringView(value, NULL, 0, &view) == S_OK);
        image->length = view.length;
        image->text = copy_text(view.string, view.length);
    }
}

static void value_compare(const s_value_image *image, const ScriptVariant *value)
{
    ScriptVariantStringView view;
    CHECK(image->value.vt == value->vt);
    CHECK(image->value.reference_kind == value->reference_kind);
    CHECK(memcmp(&image->value.entity_ref, &value->entity_ref,
        sizeof(value->entity_ref)) == 0);
    switch(value->vt)
    {
        case VT_EMPTY: break;
        case VT_INTEGER: CHECK(image->value.lVal == value->lVal); break;
        case VT_INTEGER64: CHECK(image->value.llVal == value->llVal); break;
        case VT_UINTEGER64: CHECK(image->value.ullVal == value->ullVal); break;
        case VT_PTR:
            CHECK(image->value.ptrVal == value->ptrVal);
            break;
        case VT_DECIMAL: CHECK(memcmp(&image->value.dblVal, &value->dblVal, sizeof(value->dblVal)) == 0); break;
        case VT_STR:
            CHECK(ScriptVariant_GetStringView(value, NULL, 0, &view) == S_OK);
            CHECK(image->length == view.length && memcmp(image->text, view.string, view.length) == 0);
            break;
        default: CHECK(0);
    }
}

static void take_image(s_varlist_image *image, const Varlist *list)
{
    Node *node;
    int index;
    memset(image, 0, sizeof(*image));
    image->magic = list->magic; image->lifetime = list->checkpoint_lifetime;
    image->list_address = list->list; image->vars_address = list->vars;
    image->length = list->vars->lVal; image->named_count = list->list->size;
    image->list_index = list->list->index; image->current_address = list->list->current;
    image->cursor = -1;
    CHECK(image->length >= 0 && image->length < IMAGE_LIMIT);
    CHECK(image->named_count >= 0 && image->named_count < IMAGE_LIMIT);
    for(index = 0; index < image->length; ++index) value_image(&image->indexed[index], list->vars + index + 1);
    for(index = 0, node = list->list->first; node; node = node->next, ++index)
    {
        CHECK(index < image->named_count && node->name && node->value);
        image->names[index] = copy_text(node->name, strlen(node->name));
        image->nodes[index] = node; image->values[index] = node->value;
        value_image(&image->named[index], node->value);
        if(node == list->list->current) image->cursor = index;
    }
    CHECK(index == image->named_count);
}

static void compare_image(const s_varlist_image *image, const Varlist *list, int identity)
{
    Node *node;
    int index, cursor = -1;
    CHECK(image->magic == list->magic && image->lifetime == list->checkpoint_lifetime);
    CHECK(list->vars->vt == VT_INTEGER && image->length == list->vars->lVal);
    CHECK(image->named_count == list->list->size && image->list_index == list->list->index);
    if(identity) CHECK(image->list_address == list->list && image->vars_address == list->vars && image->current_address == list->list->current);
    for(index = 0; index < image->length; ++index) value_compare(&image->indexed[index], list->vars + index + 1);
    for(index = 0, node = list->list->first; node; node = node->next, ++index)
    {
        CHECK(index < image->named_count);
        CHECK(strcmp(image->names[index], node->name) == 0);
        if(identity) CHECK(image->nodes[index] == node && image->values[index] == node->value);
        value_compare(&image->named[index], node->value);
        if(node == list->list->current) cursor = index;
    }
    CHECK(index == image->named_count && cursor == image->cursor);
}

static void release_image(s_varlist_image *image)
{
    int index;
    for(index = 0; index < image->length; ++index) free(image->indexed[index].text);
    for(index = 0; index < image->named_count; ++index)
    {
        free(image->named[index].text); free(image->names[index]);
    }
    memset(image, 0, sizeof(*image));
}

static ScriptVariant integer_value(int value) { ScriptVariant result = {0}; result.vt = VT_INTEGER; result.lVal = value; return result; }
static ScriptVariant wide_value(uint64_t value) { ScriptVariant result = {0}; result.vt = VT_UINTEGER64; result.ullVal = value; return result; }

static void put_text(Varlist *list, const char *name, int index, const char *text)
{
    ScriptVariant value = {0};
    CHECK(ScriptVariant_TrySetString(&value, text, strlen(text)));
    if(name) CHECK(Varlist_SetByName(list, (char *)name, &value));
    else CHECK(Varlist_SetByIndex(list, index, &value));
    ScriptVariant_Clear(&value);
}

static uint64_t name_hash(const char *name)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    while(*name) { hash ^= (unsigned char)*name++; hash *= UINT64_C(1099511628211); }
    return hash;
}

static char collision_names[7][32];
static void prepare_collision_names(void)
{
    unsigned candidate, found = 0;
    char name[32];
    for(candidate = 0; found < 7; ++candidate)
    {
        snprintf(name, sizeof(name), "collision_%u", candidate);
        if((name_hash(name) & LIST_STRING_HASH_BUCKET_MASK) == 0)
            strcpy(collision_names[found++], name);
    }
}

static void initialize_complex(Varlist *list)
{
    ScriptVariant value;
    int index;
    Varlist_Init(list, 8);
    value = integer_value(-17); CHECK(Varlist_SetByIndex(list, 0, &value));
    value.vt = VT_INTEGER64; value.llVal = INT64_MIN; CHECK(Varlist_SetByIndex(list, 1, &value));
    value = wide_value(UINT64_MAX); CHECK(Varlist_SetByIndex(list, 2, &value));
    value.vt = VT_DECIMAL; value.dblVal = -0.0; CHECK(Varlist_SetByIndex(list, 3, &value));
    value.vt = VT_PTR; value.ptrVal = NULL; CHECK(Varlist_SetByIndex(list, 4, &value));
    put_text(list, NULL, 5, ""); put_text(list, NULL, 6, "original text");
    for(index = 0; index < 7; ++index)
    {
        put_text(list, collision_names[index], 0, collision_names[index]);
        CHECK(list->list->current == list->list->last);
    }
    CHECK(List_FindByName(list->list, collision_names[2]));
    list->list->index = 41; /* Preserve cached index independently of cursor position. */
}

static void mutate_complex(Varlist *list)
{
    ScriptVariant value = integer_value(901);
    Varlist_Cleanup(list);
    CHECK(Varlist_SetByIndex(list, 19, &value));
    put_text(list, "new after capture", 0, "replacement");
    put_text(list, collision_names[6], 0, "different");
    CHECK(List_FindByName(list->list, "new after capture"));
    list->list->index = -9;
}

static void basic_ownership_contract(void)
{
    Varlist list, other;
    s_varlist_checkpoint *checkpoint = NULL;
    s_varlist_image expected, changed;
    ScriptVariant alias = {0};
    uint64_t lifetime;
    int string_index, references;
    initialize_complex(&list);
    lifetime = list.checkpoint_lifetime;
    take_image(&expected, &list);
    string_index = list.vars[7].strVal;
    references = strcache[string_index].ref;
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
    CHECK(strcache[string_index].ref == references); /* Deep bytes, no saved cache ownership. */
    compare_image(&expected, &list, 1);
    /* Checkpoint bytes are independent even of an explicitly altered shared
     * cache string. The ordinary alias retains its own original reference. */
    ScriptVariant_Copy(&alias, list.vars + 7);
    StrCache_Get(alias.strVal)[0] = 'X';
    mutate_complex(&list);
    take_image(&changed, &list);
    CHECK(Varlist_Checkpoint_Restore(checkpoint, &list));
    compare_image(&expected, &list, 0);
    CHECK(strcmp(StrCache_Get(alias.strVal), "Xriginal text") == 0);
    CHECK(strcache[alias.strVal].ref == 1 && strcache[list.vars[7].strVal].ref == 1);
    CHECK(list.checkpoint_lifetime == lifetime);
    CHECK(Varlist_Checkpoint_Restore(checkpoint, &list));
    compare_image(&expected, &list, 0);
    Varlist_Init(&other, 1);
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, &other));
    CHECK(other.vars->lVal == 1 && other.vars[1].vt == VT_EMPTY);
    Varlist_Clear(&other);
    Varlist_Checkpoint_Free(&checkpoint);
    CHECK(!checkpoint);
    CHECK(strcache[alias.strVal].ref == 1 && strcache[list.vars[7].strVal].ref == 1);
    Varlist_Checkpoint_Free(&checkpoint); Varlist_Checkpoint_Free(NULL);
    ScriptVariant_Clear(&alias);
    release_image(&expected); release_image(&changed); Varlist_Clear(&list); StrCache_Clear();
}

/* Damon V. Caskey - 2026-12-02
 * Automatic coordination must discover actual outer owners without changing
 * their values, list cursors or allocation lifetimes. These observations use
 * production Init/Clear, including heap storage with deliberately nonzero
 * bytes where an intrusive link has not yet been initialized. */
static void live_registry_contract(void)
{
    Varlist first, second, temporary, foreign;
    Varlist *heap = malloc(sizeof(*heap));
    Varlist *owners[3], *previous[3];
    s_varlist_checkpoint *checkpoint = NULL;
    s_varlist_checkpoint_restore *plan = NULL;
    s_varlist_image original;
    uint64_t epoch, lifetime;

    CHECK(heap && Varlist_Checkpoint_RegistryCount() == 0);
    memset(heap, 0xa5, sizeof(*heap));
    epoch = Varlist_Checkpoint_RegistryEpoch();
    CHECK(epoch && Varlist_Checkpoint_RegistryCopy(NULL, 0, epoch));
    allocation_begin(1);
    Varlist_Checkpoint_Register(NULL);
    Varlist_Checkpoint_Unregister(NULL);
    Varlist_Checkpoint_Unregister(&foreign);
    Varlist_Checkpoint_BeginLifetime(&foreign);
    CHECK(allocation_end() == 0);
    CHECK(Varlist_Checkpoint_RegistryEpoch() == epoch);
    CHECK(Varlist_Checkpoint_RegistryCount() == 0);

    initialize_complex(&first);
    Varlist_Init(heap, 2);
    Varlist_Init(&second, 0);
    epoch = Varlist_Checkpoint_RegistryEpoch();
    CHECK(epoch && Varlist_Checkpoint_RegistryCount() == 3);
    take_image(&original, &first);
    allocation_begin(1);
    CHECK(Varlist_Checkpoint_RegistryCopy(owners, 3, epoch));
    CHECK(owners[0] == &second && owners[1] == heap && owners[2] == &first);
    memcpy(previous, owners, sizeof(owners));
    Varlist_Checkpoint_Register(heap);
    Varlist_Checkpoint_Register(&first);
    Varlist_Checkpoint_Unregister(&foreign);
    CHECK(Varlist_Checkpoint_RegistryCopy(owners, 3, epoch));
    CHECK(memcmp(owners, previous, sizeof(owners)) == 0);
    CHECK(!Varlist_Checkpoint_RegistryCopy(owners, 2, epoch));
    CHECK(!Varlist_Checkpoint_RegistryCopy(owners, 4, epoch));
    CHECK(!Varlist_Checkpoint_RegistryCopy(NULL, 3, epoch));
    CHECK(!Varlist_Checkpoint_RegistryCopy(owners, 3, 0));
    CHECK(!Varlist_Checkpoint_RegistryCopy(owners, 3, epoch - 1));
    CHECK(memcmp(owners, previous, sizeof(owners)) == 0);
    CHECK(allocation_end() == 0);
    compare_image(&original, &first, 1);

    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &first));
    mutate_complex(&first);
    CHECK(Varlist_Checkpoint_RegistryEpoch() == epoch);
    CHECK(Varlist_Checkpoint_Prepare(checkpoint, &first, &plan));
    CHECK(Varlist_Checkpoint_RegistryCount() == 3);
    CHECK(Varlist_Checkpoint_RegistryCopy(owners, 3, epoch));
    CHECK(memcmp(owners, previous, sizeof(owners)) == 0);
    Varlist_Checkpoint_Free(&checkpoint);
    allocation_begin(1);
    CHECK(Varlist_Checkpoint_Validate(plan));
    Varlist_Checkpoint_Commit(&plan);
    CHECK(allocation_end() == 0);
    CHECK(!plan && Varlist_Checkpoint_RegistryCopy(owners, 3, epoch));
    CHECK(memcmp(owners, previous, sizeof(owners)) == 0);
    compare_image(&original, &first, 0);
    release_image(&original);

    /* Identical final membership cannot revive the old capture window. */
    Varlist_Init(&temporary, 0);
    Varlist_Clear(&temporary);
    CHECK(Varlist_Checkpoint_RegistryCount() == 3);
    CHECK(!Varlist_Checkpoint_RegistryCopy(owners, 3, epoch));
    CHECK(memcmp(owners, previous, sizeof(owners)) == 0);
    epoch = Varlist_Checkpoint_RegistryEpoch();
    lifetime = first.checkpoint_lifetime;
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &first));
    Varlist_Checkpoint_BeginLifetime(&first);
    CHECK(first.checkpoint_lifetime != lifetime);
    CHECK(Varlist_Checkpoint_RegistryCount() == 3);
    CHECK(!Varlist_Checkpoint_RegistryCopy(owners, 3, epoch));
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, &first));
    Varlist_Checkpoint_Free(&checkpoint);

    epoch = Varlist_Checkpoint_RegistryEpoch();
    lifetime = first.checkpoint_lifetime;
    Varlist_Clear(&first);
    Varlist_Init(&first, 0);
    CHECK(first.checkpoint_lifetime != lifetime);
    CHECK(Varlist_Checkpoint_RegistryCount() == 3);
    CHECK(!Varlist_Checkpoint_RegistryCopy(owners, 3, epoch));
    epoch = Varlist_Checkpoint_RegistryEpoch();
    CHECK(Varlist_Checkpoint_RegistryCopy(owners, 3, epoch));
    CHECK(owners[0] == &first && owners[1] == &second && owners[2] == heap);

    /* Removal at the tail followed by repeated Unregister must not traverse
     * arbitrary caller linkage or count the same retirement twice. */
    Varlist_Checkpoint_Unregister(heap);
    CHECK(Varlist_Checkpoint_RegistryCount() == 2);
    CHECK(!Varlist_Checkpoint_RegistryCopy(owners, 3, epoch));
    epoch = Varlist_Checkpoint_RegistryEpoch();
    allocation_begin(1);
    Varlist_Checkpoint_Unregister(heap);
    CHECK(Varlist_Checkpoint_RegistryCopy(owners, 2, epoch));
    CHECK(owners[0] == &first && owners[1] == &second);
    CHECK(allocation_end() == 0);
    Varlist_Checkpoint_Register(heap);
    CHECK(Varlist_Checkpoint_RegistryCount() == 3);
    CHECK(Varlist_Checkpoint_RegistryEpoch() != epoch);

    CHECK(Varlist_Checkpoint_Capture(&checkpoint, heap));
    CHECK(Varlist_Checkpoint_Prepare(checkpoint, heap, &plan));
    epoch = Varlist_Checkpoint_RegistryEpoch();
    Varlist_Clear(heap);
    free(heap);
    heap = NULL;
    /* Registry rejection and owned snapshot cleanup cannot inspect the freed
     * outer owner. The prepared value image can also be discarded safely. */
    CHECK(!Varlist_Checkpoint_RegistryCopy(owners, 3, epoch));
    Varlist_Checkpoint_Free(&checkpoint);
    Varlist_Checkpoint_Discard(&plan);
    CHECK(!checkpoint && !plan && Varlist_Checkpoint_RegistryCount() == 2);
    Varlist_Clear(&second);
    Varlist_Clear(&first);
    CHECK(Varlist_Checkpoint_RegistryCount() == 0);
    epoch = Varlist_Checkpoint_RegistryEpoch();
    CHECK(epoch && Varlist_Checkpoint_RegistryCopy(NULL, 0, epoch));
    StrCache_Clear();
}

static void registry_exhaustion_contract(void)
{
    Varlist first, second, later;
    Varlist *owners[2];
    ScriptVariant value = integer_value(63);
    const uint64_t saved_epoch = varlist_checkpoint_registry_epoch;

    CHECK(Varlist_Checkpoint_RegistryCount() == 0);
    Varlist_Init(&first, 1);
    Varlist_Init(&second, 1);
    varlist_checkpoint_registry_epoch = UINT64_MAX - UINT64_C(1);
    Varlist_Checkpoint_BeginLifetime(&first);
    CHECK(Varlist_Checkpoint_RegistryEpoch() == UINT64_MAX);
    CHECK(Varlist_Checkpoint_RegistryCopy(owners, 2, UINT64_MAX));
    Varlist_Checkpoint_Unregister(&second);
    CHECK(!Varlist_Checkpoint_RegistryEpoch());
    CHECK(Varlist_Checkpoint_RegistryCount() == 1);
    CHECK(!Varlist_Checkpoint_RegistryCopy(owners, 1, UINT64_MAX));
    CHECK(!Varlist_Checkpoint_RegistryCopy(owners, 1, 0));
    Varlist_Checkpoint_Register(&second);
    Varlist_Checkpoint_BeginLifetime(&first);
    CHECK(!Varlist_Checkpoint_RegistryEpoch());
    CHECK(Varlist_Checkpoint_RegistryCount() == 2);
    CHECK(Varlist_SetByIndex(&first, 0, &value));
    CHECK(Varlist_SetByIndex(&second, 0, &value));
    CHECK(first.vars[1].lVal == 63 && second.vars[1].lVal == 63);
    Varlist_Clear(&second); Varlist_Clear(&first);
    CHECK(!Varlist_Checkpoint_RegistryEpoch() && Varlist_Checkpoint_RegistryCount() == 0);
    CHECK(!Varlist_Checkpoint_RegistryCopy(NULL, 0, UINT64_MAX));
    CHECK(!Varlist_Checkpoint_RegistryCopy(NULL, 0, 0));
    Varlist_Init(&later, 0); Varlist_Clear(&later);
    CHECK(!Varlist_Checkpoint_RegistryEpoch() && Varlist_Checkpoint_RegistryCount() == 0);
    /* Only this isolated fixture resets synthetic exhaustion, after every
     * affected owner has been removed. Production has no registry reset. */
    varlist_checkpoint_registry_epoch = saved_epoch;
}

static void capture_allocation_contract(void)
{
    unsigned fail_at, total = 0;
    int replacement;
    for(replacement = 0; replacement < 2; ++replacement)
    {
        for(fail_at = 0; fail_at <= total || !fail_at; ++fail_at)
        {
            Varlist list;
            s_varlist_checkpoint *checkpoint = NULL, *prior;
            s_varlist_image original, current;
            size_t allocations;
            bool result;
            initialize_complex(&list);
            take_image(&original, &list);
            if(replacement) CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
            if(replacement) mutate_complex(&list);
            take_image(&current, &list);
            prior = checkpoint; allocations = tracked_count;
            allocation_begin(fail_at);
            result = Varlist_Checkpoint_Capture(&checkpoint, &list);
            if(!fail_at) total = allocation_end(); else (void)allocation_end();
            compare_image(&current, &list, 1);
            if(!fail_at)
            {
                CHECK(result && checkpoint && total > 0);
                CHECK(Varlist_Checkpoint_Restore(checkpoint, &list));
                compare_image(&current, &list, 0);
            }
            else
            {
                ++failure_cases;
                CHECK(!result && allocation_calls >= fail_at && checkpoint == prior);
                CHECK(tracked_count == allocations);
                if(replacement)
                {
                    CHECK(Varlist_Checkpoint_Restore(checkpoint, &list));
                    compare_image(&original, &list, 0);
                }
                CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
                CHECK(Varlist_Checkpoint_Restore(checkpoint, &list));
            }
            Varlist_Checkpoint_Free(&checkpoint); release_image(&original); release_image(&current);
            Varlist_Clear(&list); StrCache_Clear();
        }
    }
}

/* Damon V. Caskey - 2026-12-02
 * Coordination needs preparation to remain unpublished across other work,
 * then a final allocation-free check and commit. Delayed plans also outlive
 * their public snapshot, and must discard safely after owner/cache teardown. */
static void prepared_restore_contract(void)
{
    Varlist list;
    s_varlist_checkpoint *checkpoint = NULL;
    s_varlist_checkpoint_restore *plan = NULL, *prior;
    s_varlist_image original, changed;
    ScriptVariant saved, survivors[128] = {0};
    size_t allocations;
    int index;

    CHECK(!Varlist_Checkpoint_Validate(NULL));
    CHECK(!Varlist_Checkpoint_Prepare(NULL, NULL, &plan));
    Varlist_Checkpoint_Discard(NULL); Varlist_Checkpoint_Commit(NULL);
    Varlist_Checkpoint_Discard(&plan); Varlist_Checkpoint_Commit(&plan);
    initialize_complex(&list); take_image(&original, &list);
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
    mutate_complex(&list); take_image(&changed, &list);
    CHECK(!Varlist_Checkpoint_Prepare(checkpoint, &list, NULL));
    CHECK(Varlist_Checkpoint_Prepare(checkpoint, &list, &plan));
    compare_image(&changed, &list, 1);
    prior = plan; allocations = tracked_count;
    allocation_begin(1);
    CHECK(!Varlist_Checkpoint_Prepare(checkpoint, &list, &plan));
    CHECK(allocation_end() == 1 && plan == prior && tracked_count == allocations);
    compare_image(&changed, &list, 1);

    saved = list.vars[1]; list.vars[1].vt = VT_PTR; list.vars[1].ptrVal = &list;
    allocation_begin(1);
    CHECK(!Varlist_Checkpoint_Validate(plan));
    CHECK(allocation_end() == 0 && list.vars[1].ptrVal == &list);
    list.vars[1] = saved;
    Varlist_Checkpoint_Free(&checkpoint);
    allocation_begin(1);
    CHECK(Varlist_Checkpoint_Validate(plan));
    Varlist_Checkpoint_Commit(&plan);
    CHECK(allocation_end() == 0 && !plan && !checkpoint);
    compare_image(&original, &list, 0);
    release_image(&original); release_image(&changed);

    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
    CHECK(Varlist_Checkpoint_Prepare(checkpoint, &list, &plan));
    Varlist_Clear(&list);
    CHECK(!Varlist_Checkpoint_Validate(plan));
    Varlist_Init(&list, 0);
    CHECK(!Varlist_Checkpoint_Validate(plan));
    Varlist_Checkpoint_Free(&checkpoint); StrCache_Clear();
    /* Occupy recycled cache indices before discarding the retired plan. */
    for(index = 0; index < 128; ++index)
        CHECK(ScriptVariant_TrySetString(survivors + index, "new lifetime", 12));
    allocation_begin(1);
    CHECK(!Varlist_Checkpoint_Validate(plan));
    Varlist_Checkpoint_Discard(&plan);
    CHECK(allocation_end() == 0 && !plan);
    for(index = 0; index < 128; ++index)
    {
        CHECK(strcache[survivors[index].strVal].ref == 1);
        CHECK(strcmp(StrCache_Get(survivors[index].strVal), "new lifetime") == 0);
        ScriptVariant_Clear(survivors + index);
    }
    Varlist_Clear(&list); StrCache_Clear();
}

static void restore_allocation_contract(void)
{
    unsigned fail_at, total = 0;
    for(fail_at = 0; fail_at <= total || !fail_at; ++fail_at)
    {
        Varlist list;
        s_varlist_checkpoint *checkpoint = NULL;
        s_varlist_image original, changed;
        ScriptVariant fillers[128] = {0};
        int fill_count = 0, index;
        size_t allocations;
        bool result;
        initialize_complex(&list); take_image(&original, &list);
        CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
        mutate_complex(&list);
        /* The staged restore must grow a completely occupied string cache,
         * and seven equal-bucket names require hash bucket growth too. */
        while(strcache_top >= 0)
        {
            CHECK(fill_count < 128);
            CHECK(ScriptVariant_TrySetString(&fillers[fill_count++], "held", 4));
        }
        take_image(&changed, &list);
        allocations = tracked_count;
        allocation_begin(fail_at);
        result = Varlist_Checkpoint_Restore(checkpoint, &list);
        if(!fail_at) total = allocation_end(); else (void)allocation_end();
        if(!fail_at)
        {
            CHECK(result && total > 0);
            compare_image(&original, &list, 0);
        }
        else
        {
            ++failure_cases;
            CHECK(!result && allocation_calls >= fail_at);
            compare_image(&changed, &list, 1);
            CHECK(tracked_count == allocations);
            CHECK(Varlist_Checkpoint_Restore(checkpoint, &list));
            compare_image(&original, &list, 0);
        }
        CHECK(Varlist_Checkpoint_Restore(checkpoint, &list));
        compare_image(&original, &list, 0);
        for(index = 0; index < fill_count; ++index)
        {
            CHECK(strcmp(StrCache_Get(fillers[index].strVal), "held") == 0);
            ScriptVariant_Clear(&fillers[index]);
        }
        Varlist_Checkpoint_Free(&checkpoint); release_image(&original); release_image(&changed);
        Varlist_Clear(&list); StrCache_Clear();
    }
}

static void lifecycle_and_rejection_contract(void)
{
    Varlist list;
    s_varlist_checkpoint *checkpoint = NULL, *original;
    s_varlist_image before;
    ScriptVariant value = integer_value(81);
    ScriptVariant saved;
    uint64_t lifetime, epoch;
    Node fake_node = {0};
    Node *saved_current;
    int saved_size;
    unsigned index;

    Varlist_Init(&list, 0);
    CHECK(!Varlist_Checkpoint_Capture(NULL, &list));
    CHECK(!Varlist_Checkpoint_Capture(&checkpoint, NULL));
    CHECK(!Varlist_Checkpoint_Restore(NULL, &list));
    CHECK(!Varlist_Checkpoint_Restore(NULL, NULL));
    epoch = StrCache_GetLifetime();
    CHECK(epoch && !strcache_size);
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
    /* Legacy first-string construction is an ordinary value edit. */
    CHECK(ScriptVariant_ParseStringConstant(&value, "first cache allocation") == S_OK);
    CHECK(StrCache_GetLifetime() == epoch);
    CHECK(Varlist_SetByIndex(&list, 5, &value));
    ScriptVariant_Clear(&value);
    CHECK(Varlist_Checkpoint_Restore(checkpoint, &list));
    CHECK(list.vars->lVal == 0 && list.list->size == 0);
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, NULL));
    lifetime = list.checkpoint_lifetime;
    Varlist_Clear(&list);
    CHECK(!list.checkpoint_lifetime && !Varlist_Checkpoint_Restore(checkpoint, &list));
    Varlist_Init(&list, 0);
    CHECK(list.checkpoint_lifetime && list.checkpoint_lifetime != lifetime);
    take_image(&before, &list);
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, &list));
    compare_image(&before, &list, 1); release_image(&before);
    Varlist_Checkpoint_Free(&checkpoint);
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
    epoch = StrCache_GetLifetime();
    StrCache_Clear();
    CHECK(StrCache_GetLifetime() != epoch);
    put_text(&list, "new cache lifetime", 0, "must survive stale free");
    take_image(&before, &list);
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, &list));
    Varlist_Checkpoint_Free(&checkpoint);
    compare_image(&before, &list, 1); release_image(&before);
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
    Varlist_Clear(&list); StrCache_Clear();
    Varlist_Checkpoint_Free(&checkpoint); /* Source and string cache are gone. */
    CHECK(!checkpoint);

    initialize_complex(&list);
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
    original = checkpoint;
    /* Reject unsafe values even at the final slot/node, before allocating or
     * replacing the prior checkpoint. Restore validates current state too. */
    for(index = 0; index < 4; ++index)
    {
        ScriptVariant *slot = index & 1 ? list.list->last->value : list.vars + list.vars->lVal;
        saved = *slot;
        if(index < 2) { slot->vt = VT_PTR; slot->ptrVal = &list; }
        else { slot->vt = (VARTYPE)12345; slot->ptrVal = NULL; }
        allocation_begin(0);
        CHECK(!Varlist_Checkpoint_Capture(&checkpoint, &list));
        CHECK(!Varlist_Checkpoint_Restore(checkpoint, &list));
        CHECK(allocation_end() == 0 && checkpoint == original);
        CHECK(slot->vt == (index < 2 ? VT_PTR : (VARTYPE)12345));
        *slot = saved;
        CHECK(Varlist_Checkpoint_Restore(checkpoint, &list));
    }
    saved = list.vars[0];
    list.vars[0].vt = VT_UINTEGER64;
    CHECK(!Varlist_Checkpoint_Capture(&checkpoint, &list));
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, &list));
    list.vars[0] = saved;
    list.vars[0].lVal = -1;
    CHECK(!Varlist_Checkpoint_Capture(&checkpoint, &list));
    list.vars[0] = saved;
    saved_current = list.list->current;
    list.list->current = &fake_node;
    CHECK(!Varlist_Checkpoint_Capture(&checkpoint, &list));
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, &list));
    CHECK(list.list->current == &fake_node);
    list.list->current = saved_current;
    saved_size = list.list->size; ++list.list->size;
    CHECK(!Varlist_Checkpoint_Capture(&checkpoint, &list));
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, &list));
    list.list->size = saved_size;
    list.list->first->prev = list.list->last;
    CHECK(!Varlist_Checkpoint_Capture(&checkpoint, &list));
    list.list->first->prev = NULL;
    CHECK(checkpoint == original && Varlist_Checkpoint_Restore(checkpoint, &list));
    {
        ScriptVariant *slot = list.vars + 7;
        Varstr *cache_address = strcache;
        int references = strcache[slot->strVal].ref;
        strcache[slot->strVal].ref = 0;
        allocation_begin(0);
        CHECK(!Varlist_Checkpoint_Capture(&checkpoint, &list));
        CHECK(!Varlist_Checkpoint_Restore(checkpoint, &list));
        CHECK(allocation_end() == 0 && checkpoint == original);
        strcache[slot->strVal].ref = references;
        strcache = NULL;
        CHECK(!Varlist_Checkpoint_Capture(&checkpoint, &list));
        CHECK(!Varlist_Checkpoint_Restore(checkpoint, &list));
        strcache = cache_address;
        CHECK(Varlist_Checkpoint_Restore(checkpoint, &list));
    }
    /* Populated lists can deliberately have no current node, while the
     * independently stored index remains a nonzero cached value. */
    list.list->current = NULL; list.list->index = 73;
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
    CHECK(List_GotoFirst(list.list));
    CHECK(Varlist_Checkpoint_Restore(checkpoint, &list));
    CHECK(!list.list->current && list.list->index == 73);
    Varlist_Clear(&list); StrCache_Clear(); Varlist_Checkpoint_Free(&checkpoint);
}

/* Damon V. Caskey - 2026-12-02
 * Use the production registry and complete container images. None of these
 * failures may replace storage, lose aliases, or upgrade an untyped address. */
static void entity_reference_contract(void)
{
    Varlist list;
    entity object = {0};
    ScriptVariant reference = {0}, replacement = {0}, raw = {0};
    ScriptVariant scalar = integer_value(77);
    s_varlist_checkpoint *checkpoint = NULL, *previous;
    s_varlist_checkpoint_restore *plan = NULL;
    s_varlist_image before;

    CHECK(entity_pool_reserve(2));
    CHECK(entity_pool_set(0, &object));
    CHECK(entity_pool_begin_lifetime(0, &object, 7));
    CHECK(ScriptVariant_SetEntity(&reference, &object) == S_OK);
    Varlist_Init(&list, 2);
    CHECK(Varlist_SetByIndex(&list, 0, &reference));
    CHECK(Varlist_SetByName(&list, "alias", &reference));
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
    Varlist_Cleanup(&list);
    CHECK(Varlist_SetByIndex(&list, 1, &scalar));
    CHECK(Varlist_Checkpoint_Restore(checkpoint, &list));
    CHECK(ScriptVariant_Eq(&reference, list.vars + 1)->lVal);
    CHECK(ScriptVariant_Eq(&reference, Varlist_GetByName(&list, "alias"))->lVal);
    CHECK(entity_pool_reserve(16));
    CHECK(Varlist_Checkpoint_Restore(checkpoint, &list));

    raw.vt = VT_PTR; raw.ptrVal = &object;
    CHECK(Varlist_SetByIndex(&list, 1, &raw));
    previous = checkpoint;
    take_image(&before, &list);
    CHECK(!Varlist_Checkpoint_Capture(&checkpoint, &list) && checkpoint == previous);
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, &list));
    compare_image(&before, &list, 1); release_image(&before);
    CHECK(Varlist_SetByIndex(&list, 1, &scalar));

    entity_pool_end_lifetime(0, &object);
    take_image(&before, &list);
    CHECK(!Varlist_Checkpoint_Capture(&checkpoint, &list) && checkpoint == previous);
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, &list));
    compare_image(&before, &list, 1); release_image(&before);
    /* Clearing every current reference must not make a saved dead one safe. */
    Varlist_Cleanup(&list);
    CHECK(Varlist_SetByIndex(&list, 1, &scalar));
    take_image(&before, &list);
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, &list));
    compare_image(&before, &list, 1); release_image(&before);

    /* Reactivation may keep the native spawn ID, but renews reference life. */
    CHECK(entity_pool_begin_lifetime(0, &object, 7));
    CHECK(ScriptVariant_SetEntity(&replacement, &object) == S_OK);
    CHECK(reference.ptrVal == replacement.ptrVal);
    CHECK(!ScriptVariant_Eq(&reference, &replacement)->lVal);
    CHECK(Varlist_SetByIndex(&list, 0, &replacement));
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, &list));
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
    CHECK(Varlist_Checkpoint_Prepare(checkpoint, &list, &plan));
    Varlist_Checkpoint_Free(&checkpoint);
    Varlist_Cleanup(&list);
    CHECK(Varlist_SetByIndex(&list, 1, &scalar));
    entity_pool_end_lifetime(0, &object);
    take_image(&before, &list);
    CHECK(!Varlist_Checkpoint_Validate(plan));
    Varlist_Checkpoint_Discard(&plan);
    compare_image(&before, &list, 1); release_image(&before);

    CHECK(entity_pool_begin_lifetime(0, &object, 8));
    CHECK(ScriptVariant_SetEntity(&replacement, &object) == S_OK);
    CHECK(Varlist_SetByIndex(&list, 0, &replacement));
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
    Varlist_Checkpoint_BeginLifetime(&list);
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, &list));
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
    CHECK(Varlist_Checkpoint_Prepare(checkpoint, &list, &plan));
    entity_pool_reset();
    CHECK(!Varlist_Checkpoint_Validate(plan));
    Varlist_Checkpoint_Discard(&plan);
    Varlist_Checkpoint_Free(&checkpoint);
    Varlist_Clear(&list);
    ScriptVariant_Clear(&reference); ScriptVariant_Clear(&replacement);
}

/* Damon V. Caskey - 2026-12-02
 * Native owner lookup must never inspect an unregistered candidate. Preserve
 * creation identity through copying, retirement and deliberate address reuse;
 * only explicit producers may give a legacy handle checkpoint provenance. */
static void varlist_reference_contract(void)
{
    Varlist owner, other, foreign = {0}, copied;
    Varlist *heap = malloc(sizeof(*heap));
    ScriptVariant reference = {0}, clone = {0}, fresh = {0}, raw = {0};
    ScriptVariant malformed = {0}, destination = {0}, unchanged;
    s_varlist_reference identity = {0}, rejected = {UINT64_C(91)};
    ScriptVariantStringView view;
    entity object = {0};
    char before[128], after[128], expected[128];
    uint64_t lifetime;

    CHECK(heap && sizeof(ScriptVariant) == 40);
    Varlist_Init(&owner, 1); Varlist_Init(&other, 0); Varlist_Init(heap, 0);
    copied = owner;
    Varlist_Checkpoint_BeginLifetime(&foreign);
    CHECK(foreign.checkpoint_lifetime && !Varlist_ReferenceFind(&foreign));
    CHECK(!Varlist_ReferenceFind(&copied));
    CHECK(!Varlist_ReferenceFind((const unsigned char *)&owner + 1));
    CHECK(!Varlist_ReferenceFind((const void *)(uintptr_t)1));
    CHECK(!Varlist_ReferenceCapture((const void *)(uintptr_t)1, &rejected));
    CHECK(rejected.lifetime == 91);
    CHECK(!Varlist_ReferenceCapture(&owner, NULL));
    CHECK(!Varlist_ReferenceCapture(NULL, &rejected));
    CHECK(!Varlist_ReferenceResolve(NULL) && !Varlist_ReferenceResolve(&identity));

    allocation_begin(1);
    CHECK(ScriptVariant_SetVarlist(&reference, &owner) == S_OK);
    CHECK(Varlist_ReferenceCapture(&owner, &identity));
    CHECK(Varlist_ReferenceResolve(&identity) == &owner);
    CHECK(ScriptVariant_GetVarlist(&reference) == &owner);
    CHECK(ScriptVariant_ValidateReference(&reference));
    CHECK(ScriptVariant_ValidateEntityReference(&reference));
    CHECK(ScriptVariant_IsCheckpointSafeReference(&reference));
    CHECK(allocation_end() == 0);
    CHECK(reference.reference_kind == SCRIPT_REFERENCE_VARLIST);
    CHECK(ScriptVariant_IsVarlistReference(&reference));
    CHECK(!ScriptVariant_IsEntityReference(&reference));
    CHECK(reference.varlist_ref.lifetime == owner.checkpoint_lifetime);
    CHECK(ScriptVariant_IsTrue(&reference));
    raw.vt = VT_PTR; raw.ptrVal = &owner;
    CHECK(ScriptVariant_GetVarlist(&raw) == &owner);
    CHECK(raw.reference_kind == SCRIPT_REFERENCE_NONE);
    CHECK(ScriptVariant_ValidateReference(&raw));
    CHECK(!ScriptVariant_IsCheckpointSafeReference(&raw));
    ScriptVariant_Copy(&clone, &reference); ScriptVariant_Copy(&clone, &clone);
    CHECK(ScriptVariant_Eq(&reference, &clone)->lVal);
    CHECK(!ScriptVariant_Eq(&reference, &raw)->lVal);
    CHECK(ScriptVariant_Ne(&raw, &reference)->lVal);
    CHECK(ScriptVariant_GetStringView(&reference, before, sizeof(before), &view) == S_OK);
    snprintf(expected, sizeof(expected), "#varlist:%" PRIu64, identity.lifetime);
    CHECK(strcmp(before, expected) == 0);

    CHECK(ScriptVariant_TrySetString(&destination, "keep this text", 14));
    unchanged = destination;
    CHECK(ScriptVariant_SetVarlist(&destination, &foreign) == E_FAIL);
    CHECK(memcmp(&destination, &unchanged, sizeof(destination)) == 0);
    CHECK(strcmp(StrCache_Get(destination.strVal), "keep this text") == 0);
    CHECK(ScriptVariant_SetVarlist(&destination, &copied) == E_FAIL);
    CHECK(memcmp(&destination, &unchanged, sizeof(destination)) == 0);
    CHECK(ScriptVariant_SetVarlist(NULL, &owner) == E_FAIL);

    malformed = reference; malformed.ptrVal = &other;
    CHECK(!ScriptVariant_ValidateReference(&malformed));
    CHECK(!ScriptVariant_GetVarlist(&malformed));
    malformed = reference; malformed.vt = VT_INTEGER; malformed.lVal = 7;
    CHECK(!ScriptVariant_ValidateReference(&malformed));
    ScriptVariant_Copy(&clone, &malformed);
    CHECK(clone.vt == VT_INTEGER && clone.reference_kind == SCRIPT_REFERENCE_VARLIST);
    CHECK(!ScriptVariant_ValidateReference(&clone));
    malformed = reference; malformed.reference_kind = UINT32_MAX;
    ScriptVariant_Copy(&clone, &malformed);
    CHECK(clone.reference_kind == UINT32_MAX);
    CHECK(clone.varlist_ref.lifetime == identity.lifetime);
    CHECK(!ScriptVariant_ValidateReference(&clone));
    CHECK(!ScriptVariant_IsCheckpointSafeReference(&clone));
    CHECK(!ScriptVariant_GetVarlist(&clone));
    CHECK(!ScriptVariant_Eq(&clone, &raw)->lVal);
    malformed = clone; malformed.ptrVal = NULL;
    CHECK(!ScriptVariant_IsCheckpointSafeReference(&malformed));
    CHECK(!ScriptVariant_GetVarlist(&malformed));
    malformed = reference; malformed.reference_kind = SCRIPT_REFERENCE_NONE;
    CHECK(!ScriptVariant_ValidateReference(&malformed));
    CHECK(!ScriptVariant_GetVarlist(&malformed));
    malformed = reference; malformed.entity_ref.lifetime = 1;
    CHECK(!ScriptVariant_ValidateReference(&malformed));
    malformed = reference; malformed.varlist_ref.lifetime = 0;
    CHECK(!ScriptVariant_ValidateReference(&malformed));

    CHECK(entity_pool_reserve(1) && entity_pool_set(0, &object));
    CHECK(entity_pool_begin_lifetime(0, &object, 19));
    CHECK(ScriptVariant_SetEntity(&clone, &object) == S_OK);
    CHECK(clone.reference_kind == SCRIPT_REFERENCE_ENTITY);
    CHECK(ScriptVariant_ValidateReference(&clone));
    CHECK(!ScriptVariant_IsVarlistReference(&clone));
    CHECK(!ScriptVariant_GetVarlist(&clone));
    CHECK(!ScriptVariant_Eq(&clone, &reference)->lVal);
    CHECK(ScriptVariant_SetVarlist(&clone, &owner) == S_OK);
    CHECK(ScriptVariant_IsCheckpointSafeReference(&clone));
    CHECK(ScriptVariant_SetEntity(&clone, &object) == S_OK);
    CHECK(ScriptVariant_IsCheckpointSafeReference(&clone));
    entity_pool_reset();
    CHECK(!ScriptVariant_ValidateReference(&clone));

    lifetime = owner.checkpoint_lifetime;
    Varlist_Cleanup(&owner);
    CHECK(owner.checkpoint_lifetime == lifetime && ScriptVariant_GetVarlist(&reference) == &owner);
    Varlist_Clear(&owner);
    CHECK(!Varlist_ReferenceResolve(&identity));
    CHECK(!ScriptVariant_ValidateReference(&reference));
    CHECK(!ScriptVariant_ValidateEntityReference(&reference));
    CHECK(!ScriptVariant_GetVarlist(&reference));
    CHECK(!ScriptVariant_GetVarlist(&raw));
    ScriptVariant_Copy(&clone, &reference);
    CHECK(clone.varlist_ref.lifetime == lifetime);
    CHECK(ScriptVariant_Eq(&clone, &reference)->lVal && ScriptVariant_IsTrue(&clone));
    CHECK(ScriptVariant_GetStringView(&clone, after, sizeof(after), &view) == S_OK);
    CHECK(strcmp(before, after) == 0);
    ScriptVariant_Boolean_Not(&clone);
    CHECK(clone.vt == VT_INTEGER && !clone.lVal);
    CHECK(clone.reference_kind == SCRIPT_REFERENCE_NONE && ScriptVariant_ValidateReference(&clone));

    Varlist_Init(&owner, 1);
    CHECK(ScriptVariant_SetVarlist(&fresh, &owner) == S_OK);
    CHECK(fresh.ptrVal == reference.ptrVal && fresh.varlist_ref.lifetime != lifetime);
    CHECK(!ScriptVariant_Eq(&fresh, &reference)->lVal);
    CHECK(!ScriptVariant_ValidateReference(&reference));
    CHECK(ScriptVariant_GetVarlist(&fresh) == &owner);
    CHECK(ScriptVariant_GetVarlist(&raw) == &owner && !ScriptVariant_IsCheckpointSafeReference(&raw));
    Varlist_Checkpoint_BeginLifetime(&owner);
    CHECK(!ScriptVariant_GetVarlist(&fresh));
    CHECK(ScriptVariant_SetVarlist(&fresh, &owner) == S_OK);
    CHECK(ScriptVariant_GetVarlist(&fresh) == &owner);

    CHECK(ScriptVariant_SetVarlist(&clone, heap) == S_OK);
    CHECK(ScriptVariant_GetStringView(&clone, before, sizeof(before), &view) == S_OK);
    Varlist_Clear(heap); free(heap);
    CHECK(!ScriptVariant_ValidateReference(&clone));
    CHECK(!ScriptVariant_GetVarlist(&clone));
    CHECK(ScriptVariant_IsTrue(&clone));
    CHECK(ScriptVariant_GetStringView(&clone, after, sizeof(after), &view) == S_OK);
    CHECK(strcmp(before, after) == 0);

    ScriptVariant_ChangeType(&clone, VT_PTR);
    CHECK(clone.reference_kind == SCRIPT_REFERENCE_NONE);
    CHECK(ScriptVariant_ValidateReference(&clone));
    CHECK(!ScriptVariant_IsCheckpointSafeReference(&clone));
    CHECK(ScriptVariant_SetVarlist(&clone, NULL) == S_OK);
    CHECK(clone.vt == VT_PTR && !clone.ptrVal && !ScriptVariant_IsVarlistReference(&clone));
    CHECK(ScriptVariant_IsCheckpointSafeReference(&clone));
    CHECK(!ScriptVariant_GetVarlist(&clone) && !ScriptVariant_IsTrue(&clone));
    memset(&malformed, 0xff, sizeof(malformed)); ScriptVariant_Init(&malformed);
    CHECK(malformed.vt == VT_EMPTY && ScriptVariant_ValidateReference(&malformed));
    CHECK(!ScriptVariant_ValidateReference(NULL) && !ScriptVariant_GetVarlist(NULL));
    CHECK(!ScriptVariant_IsVarlistReference(NULL));
    Varlist_Clear(&owner); Varlist_Clear(&other);
    ScriptVariant_Clear(&reference); ScriptVariant_Clear(&clone); ScriptVariant_Clear(&fresh);
    ScriptVariant_Clear(&raw); ScriptVariant_Clear(&destination); ScriptVariant_Clear(&malformed);
    StrCache_Clear();
}

/* Damon V. Caskey - 2026-12-02
 * Shared edges and cycles retain owner identity while each component restores
 * its own values. Fixed outer owners never need recursive graph allocation.
 * Saved and prepared edges must reject retirement even after all current
 * slots have been replaced by scalars. */
static void varlist_graph_checkpoint_contract(void)
{
    Varlist graph[3];
    ScriptVariant references[3] = {0}, value = integer_value(17), bad;
    s_varlist_checkpoint *checkpoints[3] = {0}, *previous;
    s_varlist_checkpoint_restore *plans[3] = {0};
    s_varlist_image before[3];
    unsigned index;

    for(index = 0; index < 3; ++index)
    {
        Varlist_Init(graph + index, 2);
        CHECK(ScriptVariant_SetVarlist(references + index, graph + index) == S_OK);
    }
    CHECK(Varlist_SetByIndex(graph, 0, references + 1));
    CHECK(Varlist_SetByIndex(graph, 1, references + 1));
    CHECK(Varlist_SetByName(graph, "self", references));
    CHECK(Varlist_SetByName(graph, "last", references + 2));
    CHECK(Varlist_SetByIndex(graph + 1, 0, references + 2));
    CHECK(Varlist_SetByIndex(graph + 1, 1, &value));
    CHECK(Varlist_SetByIndex(graph + 2, 0, references));
    for(index = 0; index < 3; ++index)
    {
        take_image(before + index, graph + index);
        CHECK(Varlist_Checkpoint_Capture(checkpoints + index, graph + index));
        Varlist_Cleanup(graph + index);
        CHECK(Varlist_SetByIndex(graph + index, 0, &value));
        CHECK(Varlist_Checkpoint_Prepare(checkpoints[index], graph + index, plans + index));
    }
    for(index = 0; index < 3; ++index) CHECK(Varlist_Checkpoint_Validate(plans[index]));
    for(index = 0; index < 3; ++index) Varlist_Checkpoint_Commit(plans + index);
    for(index = 0; index < 3; ++index)
    {
        compare_image(before + index, graph + index, 0);
        release_image(before + index);
    }
    CHECK(ScriptVariant_GetVarlist(graph[0].vars + 1) == graph + 1);
    CHECK(ScriptVariant_Eq(graph[0].vars + 1, graph[0].vars + 2)->lVal);
    CHECK(ScriptVariant_GetVarlist(Varlist_GetByName(graph, "self")) == graph);
    CHECK(ScriptVariant_GetVarlist(graph[2].vars + 1) == graph);

    value.lVal = 73;
    CHECK(Varlist_SetByIndex(graph + 1, 1, &value));
    CHECK(Varlist_Checkpoint_Restore(checkpoints[0], graph));
    CHECK(graph[1].vars[2].lVal == 73);
    CHECK(Varlist_Checkpoint_Prepare(checkpoints[0], graph, plans));
    for(index = 0; index < 3; ++index) Varlist_Cleanup(graph + index);
    take_image(before, graph);
    Varlist_Checkpoint_BeginLifetime(graph + 1);
    CHECK(!Varlist_Checkpoint_Validate(plans[0]));
    Varlist_Checkpoint_Discard(plans);
    CHECK(!Varlist_Checkpoint_Restore(checkpoints[0], graph));
    compare_image(before, graph, 1); release_image(before);

    CHECK(ScriptVariant_SetVarlist(references + 1, graph + 1) == S_OK);
    CHECK(Varlist_SetByIndex(graph, 0, references + 1));
    CHECK(Varlist_Checkpoint_Capture(checkpoints, graph));
    previous = checkpoints[0];
    bad = references[1]; bad.reference_kind = UINT32_MAX;
    CHECK(Varlist_SetByIndex(graph, 1, &bad));
    take_image(before, graph);
    CHECK(!Varlist_Checkpoint_Capture(checkpoints, graph) && checkpoints[0] == previous);
    CHECK(!Varlist_Checkpoint_Restore(checkpoints[0], graph));
    compare_image(before, graph, 1); release_image(before);
    CHECK(Varlist_SetByIndex(graph, 1, &value));
    Varlist_Cleanup(graph);
    take_image(before, graph);
    checkpoints[0]->indexed[0].value.reference_kind = UINT32_MAX;
    CHECK(!Varlist_Checkpoint_Prepare(checkpoints[0], graph, plans) && !plans[0]);
    CHECK(!Varlist_Checkpoint_Restore(checkpoints[0], graph));
    compare_image(before, graph, 1); release_image(before);
    checkpoints[0]->indexed[0].value.reference_kind = SCRIPT_REFERENCE_VARLIST;
    CHECK(Varlist_Checkpoint_Prepare(checkpoints[0], graph, plans));
    plans[0]->staged.vars[1].reference_kind = UINT32_MAX;
    CHECK(!Varlist_Checkpoint_Validate(plans[0]));
    plans[0]->staged.vars[1].reference_kind = SCRIPT_REFERENCE_VARLIST;
    plans[0]->staged.vars[1].vt = VT_INTEGER;
    CHECK(!Varlist_Checkpoint_Validate(plans[0]));
    plans[0]->staged.vars[1].vt = VT_PTR;
    CHECK(Varlist_Checkpoint_Validate(plans[0]));
    Varlist_Clear(graph + 1); Varlist_Init(graph + 1, 2);
    take_image(before, graph);
    CHECK(!Varlist_Checkpoint_Validate(plans[0]));
    CHECK(!Varlist_Checkpoint_Restore(checkpoints[0], graph));
    Varlist_Checkpoint_Discard(plans);
    compare_image(before, graph, 1); release_image(before);

    for(index = 0; index < 3; ++index)
    {
        Varlist_Checkpoint_Free(checkpoints + index);
        Varlist_Clear(graph + index);
        ScriptVariant_Clear(references + index);
    }
    StrCache_Clear();
}

static void string_failure_case(int full_cache, unsigned fail_at)
{
    ScriptVariant values[64] = {0}, destination = integer_value(77);
    ScriptVariant alias = {0};
    const char *text = "replacement";
    int index, old_size, old_top;
    uint64_t epoch;
    size_t allocations;
    unsigned calls;
    if(full_cache)
    {
        for(index = 0; index < 64; ++index)
            CHECK(ScriptVariant_TrySetString(&values[index], "original", 8));
        CHECK(strcache_top == -1);
        ScriptVariant_Copy(&destination, &values[0]);
        ScriptVariant_Copy(&alias, &values[0]);
        text = StrCache_Get(destination.strVal) + 1;
    }
    old_size = strcache_size; old_top = strcache_top;
    epoch = StrCache_GetLifetime(); allocations = tracked_count;
    allocation_begin(fail_at);
    CHECK(!ScriptVariant_TrySetString(&destination, text, strlen(text)));
    calls = allocation_end();
    CHECK(calls == fail_at && tracked_count == allocations);
    CHECK(strcache_size == old_size && strcache_top == old_top && StrCache_GetLifetime() == epoch);
    if(full_cache)
    {
        CHECK(destination.vt == VT_STR && destination.strVal == values[0].strVal);
        CHECK(strcmp(StrCache_Get(alias.strVal), "original") == 0);
    }
    else CHECK(destination.vt == VT_INTEGER && destination.lVal == 77);
    CHECK(ScriptVariant_TrySetString(&destination, text, strlen(text)));
    CHECK(strcmp(StrCache_Get(destination.strVal), full_cache ? "riginal" : "replacement") == 0);
    if(full_cache)
        for(index = 0; index < 64; ++index)
        {
            CHECK(strcmp(StrCache_Get(values[index].strVal), "original") == 0);
            ScriptVariant_Clear(&values[index]);
        }
    ScriptVariant_Clear(&destination); ScriptVariant_Clear(&alias); StrCache_Clear();
    ++failure_cases;
}

static void string_construction_contract(void)
{
    ScriptVariant value = integer_value(19), alias = {0}, malformed = {0};
    s_value_image before;
    char *maximum;
    unsigned failure;
    uint64_t epoch;
    size_t allocations;
    for(failure = 1; failure <= 3; ++failure)
    {
        string_failure_case(0, failure);
        string_failure_case(1, failure);
    }
    CHECK(ScriptVariant_TrySetString(&value, "original", 8));
    ScriptVariant_Copy(&alias, &value);
    value_image(&before, &value);
    allocations = tracked_count;
    allocation_begin(1);
    CHECK(!ScriptVariant_TrySetString(&value, "later", 5));
    CHECK(allocation_end() == 1 && tracked_count == allocations);
    value_compare(&before, &value); free(before.text); ++failure_cases;
    CHECK(ScriptVariant_TrySetString(&value, StrCache_Get(value.strVal) + 2, 6));
    CHECK(strcmp(StrCache_Get(value.strVal), "iginal") == 0);
    CHECK(strcmp(StrCache_Get(alias.strVal), "original") == 0);
    CHECK(ScriptVariant_TrySetString(&value, StrCache_Get(value.strVal), 6));
    CHECK(strcmp(StrCache_Get(value.strVal), "iginal") == 0);
    CHECK(ScriptVariant_TrySetString(&value, NULL, 0));
    CHECK(value.vt == VT_STR && !StrCache_Get(value.strVal)[0]);
    value_image(&before, &value);
    allocation_begin(0);
    CHECK(!ScriptVariant_TrySetString(NULL, "x", 1));
    CHECK(!ScriptVariant_TrySetString(&value, NULL, 1));
    CHECK(!ScriptVariant_TrySetString(&value, "x", SIZE_MAX));
    CHECK(!ScriptVariant_TrySetString(&value, "x\0y", 3));
    CHECK(allocation_end() == 0);
    value_compare(&before, &value); free(before.text);
    malformed.vt = VT_STR; malformed.strVal = -1;
    CHECK(!ScriptVariant_TrySetString(&malformed, "x", 1));
    CHECK(malformed.vt == VT_STR && malformed.strVal == -1);
    malformed.vt = (VARTYPE)12345;
    CHECK(!ScriptVariant_TrySetString(&malformed, "x", 1));
    maximum = malloc(MAX_SCRIPT_STRING_LENGTH + 2U); CHECK(maximum);
    memset(maximum, 'q', MAX_SCRIPT_STRING_LENGTH + 1U); maximum[MAX_SCRIPT_STRING_LENGTH + 1U] = 0;
    CHECK(ScriptVariant_TrySetString(&value, maximum, MAX_SCRIPT_STRING_LENGTH));
    CHECK(strlen(StrCache_Get(value.strVal)) == MAX_SCRIPT_STRING_LENGTH);
    CHECK(!ScriptVariant_TrySetString(&value, maximum, MAX_SCRIPT_STRING_LENGTH + 1U));
    {
        Varlist list;
        s_varlist_checkpoint *checkpoint = NULL;
        Varlist_Init(&list, 1);
        CHECK(Varlist_SetByIndex(&list, 0, &value));
        CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
        Varlist_Cleanup(&list);
        CHECK(Varlist_Checkpoint_Restore(checkpoint, &list));
        CHECK(list.vars[1].vt == VT_STR && strlen(StrCache_Get(list.vars[1].strVal)) == MAX_SCRIPT_STRING_LENGTH);
        CHECK(memcmp(StrCache_Get(list.vars[1].strVal), maximum, MAX_SCRIPT_STRING_LENGTH) == 0);
        /* Legacy cache allocations may contain a terminator before their
         * capacity. Snapshot the logical view, not unused bytes after it. */
        ScriptVariant_ChangeType(&value, VT_STR);
        value.strVal = StrCache_Pop(5);
        memcpy(StrCache_Get(value.strVal), "ab\0cd", 5);
        CHECK(Varlist_SetByIndex(&list, 0, &value));
        CHECK(Varlist_Checkpoint_Capture(&checkpoint, &list));
        Varlist_Cleanup(&list);
        CHECK(Varlist_Checkpoint_Restore(checkpoint, &list));
        CHECK(strcmp(StrCache_Get(list.vars[1].strVal), "ab") == 0 && strcache[list.vars[1].strVal].len == 2);
        Varlist_Checkpoint_Free(&checkpoint); Varlist_Clear(&list);
    }
    free(maximum); ScriptVariant_Clear(&value); ScriptVariant_Clear(&alias);
    epoch = StrCache_GetLifetime(); StrCache_Clear();
    CHECK(StrCache_GetLifetime() != epoch);
    epoch = StrCache_GetLifetime(); StrCache_Clear();
    CHECK(StrCache_GetLifetime() != epoch); /* Empty explicit clear still retires lifetime. */
}

static void lifetime_exhaustion_contract(void)
{
    const uint64_t saved_next = varlist_checkpoint_next_lifetime;
    const bool saved_exhausted = varlist_checkpoint_lifetime_exhausted;
    const uint64_t saved_cache_lifetime = strcache_lifetime;
    Varlist last, exhausted;
    Varlist *owners[2];
    s_varlist_checkpoint *checkpoint = NULL, *saved_checkpoint;
    ScriptVariant value = integer_value(17), reference = {0}, unchanged;
    varlist_checkpoint_next_lifetime = UINT64_MAX;
    Varlist_Init(&last, 1);
    CHECK(last.checkpoint_lifetime == UINT64_MAX && !varlist_checkpoint_next_lifetime);
    CHECK(ScriptVariant_SetVarlist(&reference, &last) == S_OK);
    CHECK(reference.varlist_ref.lifetime == UINT64_MAX);
    CHECK(Varlist_Checkpoint_LifetimesAvailable());
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &last));
    CHECK(Varlist_SetByIndex(&last, 0, &value));
    CHECK(Varlist_Checkpoint_Restore(checkpoint, &last));
    CHECK(last.vars[1].vt == VT_EMPTY);
    Varlist_Init(&exhausted, 1);
    CHECK(!exhausted.checkpoint_lifetime && varlist_checkpoint_lifetime_exhausted);
    CHECK(!Varlist_Checkpoint_LifetimesAvailable());
    unchanged = reference;
    CHECK(ScriptVariant_SetVarlist(&reference, &exhausted) == E_FAIL);
    CHECK(memcmp(&reference, &unchanged, sizeof(reference)) == 0);
    CHECK(ScriptVariant_GetVarlist(&reference) == &last);
    CHECK(!Varlist_Checkpoint_RegistryEpoch());
    CHECK(Varlist_Checkpoint_RegistryCount() == 2);
    CHECK(!Varlist_Checkpoint_RegistryCopy(owners, 2, varlist_checkpoint_registry_epoch));
    saved_checkpoint = checkpoint;
    CHECK(!Varlist_Checkpoint_Capture(&checkpoint, &last) && checkpoint == saved_checkpoint);
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, &last));
    CHECK(Varlist_SetByIndex(&last, 0, &value));
    CHECK(Varlist_SetByIndex(&exhausted, 0, &value));
    CHECK(last.vars[1].lVal == 17 && exhausted.vars[1].lVal == 17);
    Varlist_Clear(&exhausted); Varlist_Init(&exhausted, 0);
    CHECK(!exhausted.checkpoint_lifetime && varlist_checkpoint_lifetime_exhausted);
    Varlist_Clear(&last); Varlist_Clear(&exhausted); Varlist_Checkpoint_Free(&checkpoint);
    CHECK(!ScriptVariant_ValidateReference(&reference));
    ScriptVariant_Clear(&reference);
    /* Restore private fixture counters only after every synthetic owner is
     * gone, so later independent tests can run in this same process. */
    varlist_checkpoint_next_lifetime = saved_next;
    varlist_checkpoint_lifetime_exhausted = saved_exhausted;

    strcache_lifetime = UINT64_MAX;
    Varlist_Init(&last, 1);
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, &last));
    StrCache_Clear();
    CHECK(!StrCache_GetLifetime());
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, &last));
    saved_checkpoint = checkpoint;
    CHECK(!Varlist_Checkpoint_Capture(&checkpoint, &last) && checkpoint == saved_checkpoint);
    CHECK(ScriptVariant_TrySetString(&value, "ordinary strings remain available", 33));
    CHECK(Varlist_SetByIndex(&last, 0, &value));
    CHECK(strcmp(StrCache_Get(last.vars[1].strVal), "ordinary strings remain available") == 0);
    ScriptVariant_Clear(&value); Varlist_Clear(&last);
    StrCache_Clear(); CHECK(!StrCache_GetLifetime());
    Varlist_Checkpoint_Free(&checkpoint);
    strcache_lifetime = saved_cache_lifetime;
}

typedef struct s_observation
{
    int count;
    s_value_image values[OBSERVATION_VALUES];
} s_observation;
static s_observation observations[OBSERVATIONS];

static HRESULT fixture_observe(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    int index;
    s_observation *observation;
    CHECK(script_observations < OBSERVATIONS && count <= OBSERVATION_VALUES);
    observation = &observations[script_observations++];
    observation->count = count;
    for(index = 0; index < count; ++index) value_image(&observation->values[index], arguments[index]);
    ScriptVariant_Clear(*result);
    return S_OK;
}

static HRESULT fixture_entity_handle(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    (void)arguments; CHECK(count == 0);
    ScriptVariant_ChangeType(*result, VT_PTR); (*result)->ptrVal = &fixture_entity;
    return S_OK;
}

static HRESULT fixture_array_handle(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    (void)arguments; CHECK(count == 0);
    ScriptVariant_ChangeType(*result, VT_PTR); (*result)->ptrVal = fixture_array;
    return S_OK;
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

static void compile_script(Script *script, const char *source)
{
    char *text = copy_text(source, strlen(source));
    Script_Init(script, "checkpoint.c", NULL, 1);
    CHECK(SUCCEEDED(Interpreter_ParseText(script->pinterpreter, text, 1, "checkpoint.c")));
    CHECK(SUCCEEDED(Interpreter_CompileInstructions(script->pinterpreter)));
    free(text);
}

static void register_functions(void)
{
    List_Init(&theFunctionList); List_Init(&scriptheap);
#include "varlist_checkpoint_registration.inc"
    List_InsertAfter(&theFunctionList, (void *)fixture_observe, "observe");
    List_InsertAfter(&theFunctionList, (void *)fixture_entity_handle, "entity_handle");
    List_InsertAfter(&theFunctionList, (void *)fixture_array_handle, "array_handle");
    ImportCache_Init(&theFunctionList);
}

static void compiled_continuation_contract(void)
{
    static const char source[] =
        "void main() {\n"
        " void count = getglobalvar(\"count\") + 1;\n"
        " void draw = random_node_next(getglobalvar(\"rng\"));\n"
        " void text = getlocalvar(\"text\") + \"x\";\n"
        " observe(count, draw, text, key(array_handle()), value(array_handle()), getindexedvar(2));\n"
        " setglobalvar(\"count\", count);\n"
        " setindexedvar(2, getindexedvar(2) + 0x100000000);\n"
        " setlocalvar(\"text\", text);\n"
        " setscriptvar(1, getscriptvar(1) + 0.25);\n"
        " setentityvar(entity_handle(), \"hp\", getentityvar(entity_handle(), \"hp\") - count);\n"
        " set(array_handle(), 0, get(array_handle(), 0) + count);\n"
        " set(array_handle(), 6, count);\n"
        " set(array_handle(), \"tail\", get(array_handle(), \"tail\") + \"y\");\n"
        " setglobalvar(\"added after capture\", count);\n"
        " next(array_handle());\n"
        " observe(getentityvar(entity_handle(), \"hp\"), getscriptvar(1), get(array_handle(), 0), get(array_handle(), \"tail\"));\n"
        "}\n";
    Script script;
    Varlist entity_vars;
    Varlist *containers[4];
    s_varlist_checkpoint *checkpoints[4] = {0};
    s_random_node_checkpoint *rng_checkpoint = NULL;
    s_varlist_image initial[4], completed[4];
    s_observation expected[6] = {0};
    ScriptVariant value, *result, argument;
    ScriptVariant *arguments[] = {&argument};
    uint64_t node, expected_rng = 0, actual_rng;
    int index, call, round, argument_index;

    Varlist_Init(&global_var_list, 3);
    Varlist_Init(&entity_vars, 1);
    fixture_entity.varlist = &entity_vars;
    compile_script(&script, source);
    value = integer_value(0); CHECK(Varlist_SetByName(&global_var_list, "count", &value));
    node = random_node_create(UINT64_C(0x8000000000000011)); CHECK(node != RANDOM_NODE_NONE);
    value = wide_value(node); CHECK(Varlist_SetByName(&global_var_list, "rng", &value));
    value = wide_value(UINT64_C(0x100000000)); CHECK(Varlist_SetByIndex(&global_var_list, 2, &value));
    put_text(script.varlist, "text", 0, "seed");
    value.vt = VT_DECIMAL; value.dblVal = 0.5; CHECK(Varlist_SetByIndex(script.varlist, 1, &value));
    value = integer_value(100); CHECK(Varlist_SetByName(&entity_vars, "hp", &value));
    argument = integer_value(2); value = integer_value(0); result = &value;
    CHECK(openbor_array(arguments, &result, 1) == S_OK && value.vt == VT_PTR);
    fixture_array = value.ptrVal;
    value = integer_value(5); CHECK(Varlist_SetByIndex(fixture_array, 0, &value));
    put_text(fixture_array, "head", 0, "first"); put_text(fixture_array, "tail", 0, "last");
    CHECK(List_FindByName(fixture_array->list, "head")); fixture_array->list->index = 23;
    containers[0] = &global_var_list; containers[1] = script.varlist;
    containers[2] = &entity_vars; containers[3] = fixture_array;
    for(index = 0; index < 4; ++index)
    {
        take_image(&initial[index], containers[index]);
        CHECK(Varlist_Checkpoint_Capture(&checkpoints[index], containers[index]));
        compare_image(&initial[index], containers[index], 1);
    }
    CHECK(random_node_checkpoint_capture(&rng_checkpoint));
    for(round = 0; round < 3; ++round)
    {
        for(call = 0; call < 3; ++call) CHECK(Script_Execute(&script));
        CHECK(script_observations == 6);
        for(call = 0; call < 3; ++call)
        {
            const s_observation *start = &observations[call * 2];
            const s_observation *finish = &observations[call * 2 + 1];
            static const int health[] = {99, 97, 94};
            static const int totals[] = {6, 8, 11};
            static const char *texts[] = {"seedx", "seedxx", "seedxxx"};
            static const char *tails[] = {"lasty", "lastyy", "lastyyy"};
            CHECK(start->values[0].value.vt == VT_INTEGER && start->values[0].value.lVal == call + 1);
            CHECK(start->values[1].value.vt == VT_UINTEGER64);
            CHECK(start->values[2].value.vt == VT_STR && strcmp(start->values[2].text, texts[call]) == 0);
            CHECK(start->values[5].value.vt == VT_UINTEGER64 && start->values[5].value.ullVal == (uint64_t)(call + 1) * UINT64_C(0x100000000));
            CHECK(finish->values[0].value.vt == VT_INTEGER && finish->values[0].value.lVal == health[call]);
            CHECK(finish->values[1].value.vt == VT_DECIMAL && finish->values[1].value.dblVal == 0.75 + call * 0.25);
            CHECK(finish->values[2].value.vt == VT_INTEGER && finish->values[2].value.lVal == totals[call]);
            CHECK(finish->values[3].value.vt == VT_STR && strcmp(finish->values[3].text, tails[call]) == 0);
        }
        CHECK(observations[0].values[3].value.vt == VT_STR && strcmp(observations[0].values[3].text, "head") == 0);
        CHECK(observations[0].values[4].value.vt == VT_STR && strcmp(observations[0].values[4].text, "first") == 0);
        CHECK(random_node_get_state(node, &actual_rng));
        if(!round)
        {
            expected_rng = actual_rng;
            for(index = 0; index < 6; ++index)
            {
                expected[index].count = observations[index].count;
                for(argument_index = 0; argument_index < observations[index].count; ++argument_index)
                {
                    const s_value_image *observed = &observations[index].values[argument_index];
                    expected[index].values[argument_index] = *observed;
                    expected[index].values[argument_index].text = observed->text ? copy_text(observed->text, observed->length) : NULL;
                }
            }
            for(index = 0; index < 4; ++index) take_image(&completed[index], containers[index]);
        }
        else
        {
            CHECK(actual_rng == expected_rng);
            for(index = 0; index < 6; ++index)
            {
                CHECK(expected[index].count == observations[index].count);
                for(argument_index = 0; argument_index < observations[index].count; ++argument_index)
                {
                    const s_value_image *observed = &observations[index].values[argument_index];
                    const s_value_image *reference = &expected[index].values[argument_index];
                    CHECK(reference->value.vt == observed->value.vt);
                    if(observed->value.vt == VT_STR)
                        CHECK(reference->length == observed->length && strcmp(reference->text, observed->text) == 0);
                    else value_compare(reference, &observed->value);
                }
            }
            for(index = 0; index < 4; ++index) compare_image(&completed[index], containers[index], 0);
        }
        clear_observations();
        for(index = 0; index < 4; ++index)
        {
            CHECK(Varlist_Checkpoint_Restore(checkpoints[index], containers[index]));
            compare_image(&initial[index], containers[index], 0);
        }
        CHECK(random_node_checkpoint_restore(rng_checkpoint));
    }
    for(index = 0; index < 4; ++index)
    {
        Varlist_Checkpoint_Free(&checkpoints[index]); release_image(&initial[index]); release_image(&completed[index]);
    }
    for(index = 0; index < 6; ++index)
        for(argument_index = 0; argument_index < expected[index].count; ++argument_index)
            free(expected[index].values[argument_index].text);
    random_node_checkpoint_free(&rng_checkpoint); CHECK(random_node_destroy(node));
    Script_Clear(&script, 2); Varlist_Clear(&global_var_list); Varlist_Clear(&entity_vars);
    Varlist_Clear(fixture_array); free(fixture_array); fixture_array = NULL;
    List_Clear(&scriptheap); List_Init(&scriptheap);
}

static void shared_interpreter_and_boundary_contract(void)
{
    Script owner, alias;
    s_varlist_checkpoint *owner_state = NULL, *alias_state = NULL;
    ScriptVariant value;
    Interpreter *interpreter;
    compile_script(&owner, "void main() { setlocalvar(\"calls\", getlocalvar(\"calls\") + 1); }");
    Script_Init(&alias, NULL, NULL, 1);
    Script_Copy(&alias, &owner, 0);
    interpreter = owner.pinterpreter;
    CHECK(alias.pinterpreter == interpreter && owner.interpreterowner && !alias.interpreterowner);
    value = integer_value(10); CHECK(Varlist_SetByName(owner.varlist, "calls", &value));
    value = integer_value(100); CHECK(Varlist_SetByName(alias.varlist, "calls", &value));
    CHECK(Varlist_Checkpoint_Capture(&owner_state, owner.varlist));
    CHECK(Varlist_Checkpoint_Capture(&alias_state, alias.varlist));
    CHECK(Script_Execute(&owner) && Script_Execute(&alias) && Script_Execute(&owner));
    CHECK(Varlist_GetByName(owner.varlist, "calls")->lVal == 12);
    CHECK(Varlist_GetByName(alias.varlist, "calls")->lVal == 101);
    CHECK(Varlist_Checkpoint_Restore(owner_state, owner.varlist));
    CHECK(Varlist_GetByName(owner.varlist, "calls")->lVal == 10);
    CHECK(Varlist_GetByName(alias.varlist, "calls")->lVal == 101);
    CHECK(!Varlist_Checkpoint_Restore(owner_state, alias.varlist));
    CHECK(Varlist_Checkpoint_Restore(alias_state, alias.varlist));
    CHECK(Script_Execute(&owner) && Script_Execute(&alias) && Script_Execute(&owner));
    CHECK(Varlist_GetByName(owner.varlist, "calls")->lVal == 12);
    CHECK(Varlist_GetByName(alias.varlist, "calls")->lVal == 101);
    CHECK(owner.pinterpreter == interpreter && alias.pinterpreter == interpreter);
    Script_Clear(&alias, 2); Script_Clear(&owner, 2);
    Varlist_Checkpoint_Free(&owner_state); Varlist_Checkpoint_Free(&alias_state);

    compile_script(&owner,
        "void main() { void counter; if(isempty(counter)) counter = 0; counter++; observe(counter); }");
    CHECK(Script_Execute(&owner));
    CHECK(script_observations == 1 && observations[0].values[0].value.lVal == 1);
    CHECK(Varlist_Checkpoint_Capture(&owner_state, owner.varlist));
    CHECK(Script_Execute(&owner));
    CHECK(script_observations == 2 && observations[1].values[0].value.lVal == 2);
    CHECK(Varlist_Checkpoint_Restore(owner_state, owner.varlist));
    CHECK(Script_Execute(&owner));
    /* Deliberate negative boundary: ordinary DATA slots belong to the shared
     * compiled interpreter, so this container restore cannot rewind them. */
    CHECK(script_observations == 3 && observations[2].values[0].value.lVal == 3);
    clear_observations(); Varlist_Checkpoint_Free(&owner_state); Script_Clear(&owner, 2);
}

static void script_context_lifetime_contract(void)
{
    Script owner = {0}, alias = {0};
    s_varlist_checkpoint *checkpoint = NULL;
    ScriptVariant value = integer_value(73);
    uint64_t lifetime;

    compile_script(&owner, "void main() { } ");
    Script_Init(&alias, NULL, NULL, 1);
    Script_Copy(&alias, &owner, 0);
    CHECK(Varlist_SetByIndex(alias.varlist, 0, &value));
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, alias.varlist));
    lifetime = alias.varlist->checkpoint_lifetime;
    Script_Copy(&alias, &owner, 0);
    CHECK(alias.pinterpreter == owner.pinterpreter);
    CHECK(alias.varlist->checkpoint_lifetime != lifetime);
    CHECK(alias.varlist->vars[1].lVal == 73);
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, alias.varlist));
    CHECK(Varlist_Checkpoint_Capture(&checkpoint, alias.varlist));
    Script_Clear(&alias, 0);
    CHECK(alias.varlist->vars[1].lVal == 73);
    CHECK(!Varlist_Checkpoint_Restore(checkpoint, alias.varlist));
    Varlist_Checkpoint_Free(&checkpoint);
    Script_Clear(&alias, 2); Script_Clear(&owner, 2);
}

int main(void)
{
    size_t baseline = tracked_count;
    prepare_collision_names();
    basic_ownership_contract();
    live_registry_contract();
    registry_exhaustion_contract();
    prepared_restore_contract();
    capture_allocation_contract();
    restore_allocation_contract();
    lifecycle_and_rejection_contract();
    entity_reference_contract();
    varlist_reference_contract();
    varlist_graph_checkpoint_contract();
    string_construction_contract();
    lifetime_exhaustion_contract();
    CHECK(tracked_count == baseline);
    register_functions();
    compiled_continuation_contract();
    shared_interpreter_and_boundary_contract();
    script_context_lifetime_contract();
    ImportCache_Clear(); List_Clear(&scriptheap); List_Clear(&theFunctionList);
    random_node_clear_dynamic(); StrCache_Clear();
    CHECK(tracked_count == baseline);
    CHECK(Varlist_Checkpoint_RegistryCount() == 0);
    CHECK(Varlist_Checkpoint_RegistryCopy(NULL, 0, Varlist_Checkpoint_RegistryEpoch()));
    printf("Varlist checkpoint tests passed (%u checks, %u injected allocation failures, compiled continuation verified).\n", checks, failure_cases);
    return 0;
}
