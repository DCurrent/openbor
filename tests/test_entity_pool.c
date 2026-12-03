/* Production allocation, spawn and compaction hooks are extracted by the
 * runner. Unrelated model/script services are fixtures; the stable directory
 * and the hooks being tested are the actual engine implementations. */
#include "openbor.h"
#include "models.h"
#include "meshmap_events_runtime.h"
#include <assert.h>
#include <limits.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef malloc
#undef calloc
#undef realloc
#undef free
#undef printf

/* Keep exhaustion controls private to this test translation unit. Production
 * callers see only the opaque directory and its checked reference API. */
#include "../engine/source/gamelib/entity_pool.c"

entity **ent_list, **ent_stack;
entity *textbox, *smartbomber, *self;
s_player player[MAX_PLAYERS];
s_attack emptyattack;
s_axis_principal_float default_model_dropv;
int level_completed;
int ent_list_size, ent_count, ent_max, ent_stack_size;
int maxentities = 5000, spawnoverride = INT_MAX, currentspawnplayer;
int max_attack_types = 1;
uint64_t _time = 1;
static uint64_t entity_unique_id_counter;
uint64_t entity_attack_id_next = UINT64_C(1);
s_level *level;
s_savedata savedata;
s_modelcache *model_cache;
static int fail_after_allocations = -1;
static unsigned allocations, releases;
static entity *expected_retiring;
static uint64_t expected_retiring_unique;
static int retired_before_reset;
static unsigned input_context_fences, bulk_teardown_callbacks;
static int bulk_teardown_expected;
static s_model model;
static s_defense defense;
static s_offense offense;
static uint64_t varlist_lifetime_counter;
static unsigned script_copy_callbacks;
static s_drawmethod drawmethods[1024];
static size_t drawmethod_count;
static jmp_buf fatal_boundary;
static int expecting_fatal;
static char fatal_message[256];
static uint64_t expected_script_allocation_epoch;

void borShutdown(int status, const char *format, ...)
{
    va_list arguments;
    assert(status == 1);
    va_start(arguments, format);
    vsnprintf(fatal_message, sizeof(fatal_message), format, arguments);
    va_end(arguments);
    if(expecting_fatal) longjmp(fatal_boundary, 1);
    fprintf(stderr, "Unexpected fatal shutdown: %s", fatal_message);
    abort();
}

void Varlist_Checkpoint_BeginLifetime(Varlist *vars)
{
    if(vars) vars->checkpoint_lifetime = ++varlist_lifetime_counter;
}

entity *alloc_ent(void)
{
    entity *e;
    if(fail_after_allocations == 0) return NULL;
    if(fail_after_allocations > 0) --fail_after_allocations;
    e = calloc(1, sizeof(*e));
    assert(e);
    e->object_type = OBJECT_TYPE_ENTITY;
    e->pool_id = ENTITY_POOL_ID_NONE;
    e->defense = calloc(1, sizeof(*e->defense));
    e->offense = calloc(1, sizeof(*e->offense));
    e->varlist = calloc(1, sizeof(*e->varlist));
    e->scripts = calloc(1, sizeof(*e->scripts));
    assert(e->defense && e->offense && e->varlist && e->scripts);
    Varlist_Checkpoint_BeginLifetime(e->varlist);
    ++allocations;
    return e;
}

void free_ent(entity *e)
{
    if(!e) return;
    /* Even a fatal spawn boundary must leave allocation-owned resources
     * attached so engine shutdown can release them safely. */
    assert(e->defense && e->offense && e->varlist && e->scripts);
    if(entity_pool_get(e->pool_id) == e) entity_pool_set(e->pool_id, NULL);
    free(e->defense); free(e->offense); free(e->varlist); free(e->scripts);
    free(e);
    ++releases;
}

void meshmap_entity_initialize(entity *e) { e->meshmap.support_id = -1; }
Script *alloc_script(void)
{
    if(expected_script_allocation_epoch)
        assert(entity_checkpoint_resource_epoch() > expected_script_allocation_epoch);
    return calloc(1, sizeof(Script));
}
void clear_all_scripts(s_scripts *scripts, int method) { (void)scripts; (void)method; }
void copy_all_scripts(s_scripts *src, s_scripts *dst, int method)
{
    size_t index;
    (void)src; (void)method;
    for(index = 0; index < entity_pool_capacity(); ++index)
    {
        entity *object = entity_pool_get(index);
        if(object && object->scripts == dst)
        {
            s_entity_reference reference;
            /* Script initialization must already be able to receive this
             * incarnation, despite later native spawn initialization. */
            assert(object->exists && entity_reference_capture(object, &reference));
            assert(reference.unique_id == object->unique_id);
            assert(entity_reference_resolve(&reference) == object);
            ++script_copy_callbacks;
            return;
        }
    }
    assert(!"Missing registered entity for script-copy callback");
}
void Varlist_Cleanup(Varlist *vars) { (void)vars; }
void ent_set_colourmap(entity *e, uint64_t which) { (void)e; (void)which; }
void ent_default_init(entity *e)
{
    assert(entity_pool_get(e->pool_id) == e);
    if(e == expected_retiring) assert(retired_before_reset);
}
void meshmap_events_runtime_refresh(entity *e, unsigned reason)
{
    assert(e && e->exists && entity_pool_get(e->pool_id) == e && e->unique_id);
    (void)reason;
}
void meshmap_events_runtime_remove(entity *e)
{
    if(e == expected_retiring)
    {
        /* Reusing an already dormant allocation still retires the old
         * identity before spawn clears fields or assigns another unique ID. */
        assert(!e->exists && e->unique_id == expected_retiring_unique);
        retired_before_reset = 1;
    }
}
void meshmap_events_runtime_discard(s_meshmap_store *store) { (void)store; }
void meshmap_events_runtime_update(void) {}
s_drawmethod *allocate_drawmethod(void)
{
    /* Rendering is outside this fixture; stable scratch methods avoid giving
     * unrelated renderer allocation/teardown behavior a lifetime-test role. */
    assert(drawmethod_count < sizeof(drawmethods) / sizeof(*drawmethods));
    return &drawmethods[drawmethod_count++];
}
s_model *findmodel(char *name) { (void)name; return &model; }
void ent_post_update(entity *e) { (void)e; }
void adjust_bind(entity *e) { (void)e; }
void ent_unlink(entity *e) { (void)e; }
static void player_input_end_tick_context(void)
{
    /* Bulk replacement must fence input while the old world still exists,
     * before creator teardown callbacks or its clock reset. */
    assert(bulk_teardown_expected && _time != 0);
    assert(ent_count > 0 && bulk_teardown_callbacks == 0);
    ++input_context_fences;
}
void execute_onkill_script(entity *e, e_kill_entity_trigger trigger)
{
    s_entity_reference reference;
    assert(entity_reference_capture(e, &reference));
    assert(entity_reference_resolve(&reference) == e);
    (void)trigger;
    if(bulk_teardown_expected)
    {
        assert(input_context_fences == 1 && _time != 0);
        ++bulk_teardown_callbacks;
    }
}
const s_defense *defense_find_current_object(const entity *e,
    const s_body *body, attack_type_t type)
{
    (void)e; (void)body; (void)type;
    return &defense;
}

#include "entity_pool_native_hooks.inc"

static entity *spawn_one(void)
{
    return spawn(0, 0, 0, DIRECTION_RIGHT, NULL, MODEL_INDEX_NONE, &model);
}

static void model_setup(void)
{
    model.defense = &defense;
    model.offense = &offense;
    model.name = "pool-fixture";
}

static void native_lifecycle_contract(void)
{
    entity *first, *second, *third, *replacement;
    uint64_t old_identity, old_varlist_lifetime;
    s_entity_reference first_reference, second_reference, third_reference, replacement_reference;
    unsigned before_allocations, before_releases;
    entity **old_list, **old_stack;
    size_t i;
    model_setup();

    assert(entity_pool_capacity() == 0);
    assert(!entity_pool_get(0) && !entity_pool_get(ENTITY_POOL_ID_NONE));
    assert(!entity_pool_set(0, NULL));
    assert(!entity_pool_reserve(SIZE_MAX));
    assert(alloc_ents() && ent_list_size == 150);
    assert(entity_pool_capacity() == 150);
    for(i = 0; i < 150; ++i)
        assert(entity_pool_get(i) == ent_list[i] && ent_list[i]->pool_id == i);

    first = spawn_one(); second = spawn_one(); third = spawn_one();
    assert(first && second && third && ent_count == 3);
    assert(script_copy_callbacks == 3);
    assert(entity_reference_capture(first, &first_reference));
    assert(entity_reference_capture(second, &second_reference));
    assert(entity_reference_capture(third, &third_reference));
    assert(first->pool_id == 0 && second->pool_id == 1 && third->pool_id == 2);
    old_identity = first->unique_id;
    old_varlist_lifetime = first->varlist->checkpoint_lifetime;
    assert(!entity_pool_set(0, second));
    kill_entity(first, KILL_ENTITY_TRIGGER_ALL);
    assert(!entity_reference_resolve(&first_reference));
    assert(!entity_reference_capture(first, &replacement_reference));
    assert(first->varlist->checkpoint_lifetime != old_varlist_lifetime);
    old_varlist_lifetime = first->varlist->checkpoint_lifetime;
    arrange_ents();
    assert(ent_list[0] == second && ent_list[1] == third);
    assert(entity_pool_get(0) == first && entity_pool_get(1) == second);
    assert(second->pool_id == 1 && third->pool_id == 2);
    assert(entity_reference_resolve(&second_reference) == second);
    assert(entity_reference_resolve(&third_reference) == third);
    expected_retiring = first;
    expected_retiring_unique = old_identity;
    retired_before_reset = 0;
    replacement = spawn_one();
    assert(retired_before_reset);
    expected_retiring = NULL;
    assert(replacement == first && replacement->pool_id == 0);
    assert(replacement->unique_id != old_identity);
    assert(!entity_reference_resolve(&first_reference));
    assert(first->varlist->checkpoint_lifetime != old_varlist_lifetime);
    assert(entity_reference_capture(replacement, &replacement_reference));
    assert(ent_list[2] == replacement && entity_pool_get(0) == replacement);

    old_identity = second->unique_id;
    second->modeldata.priority = -1;
    spawnoverride = ent_count;
    assert(spawn_one() == second);
    assert(second->pool_id == 1 && second->unique_id != old_identity && ent_count == 3);
    assert(!entity_reference_resolve(&second_reference));
    spawnoverride = INT_MAX;

    while(ent_count < 151) assert(spawn_one());
    assert(ent_list_size == 300 && entity_pool_capacity() == 300);
    assert(entity_pool_get(0) == first && entity_pool_get(1) == second);
    assert(entity_reference_resolve(&replacement_reference) == replacement);
    assert(entity_reference_resolve(&third_reference) == third);
    for(i = 0; i < 300; ++i)
        assert(entity_pool_get(i) && entity_pool_get(i)->pool_id == i);
    assert(!entity_pool_reserve(SIZE_MAX));
    assert(entity_pool_capacity() == 300 && entity_pool_get(0) == first);
    assert(entity_reference_resolve(&replacement_reference) == replacement);

    /* New-object failure must leave both published entity arrays and every
     * existing pool slot intact, and release the unpublished partial batch. */
    old_list = ent_list; old_stack = ent_stack;
    before_allocations = allocations; before_releases = releases;
    fail_after_allocations = 3;
    assert(!alloc_ents());
    assert(ent_list == old_list && ent_stack == old_stack && ent_list_size == 300);
    assert(entity_pool_capacity() == 300 && entity_pool_get(0) == first);
    assert(entity_reference_resolve(&replacement_reference) == replacement);
    assert(allocations - before_allocations == 3 && releases - before_releases == 3);
    fail_after_allocations = -1;

    /* Bulk removal takes the real shrinking path and begins a fresh slot
     * directory. Spawn identities continue across that pool recreation. */
    old_identity = replacement->unique_id;
    bulk_teardown_expected = 1;
    kill_all();
    bulk_teardown_expected = 0;
    assert(input_context_fences == 1 && bulk_teardown_callbacks > 0 && _time == 0);
    assert(ent_list_size == 150 && entity_pool_capacity() == 150 && ent_count == 0);
    assert(!entity_reference_resolve(&replacement_reference));
    assert(!entity_reference_resolve(&third_reference));
    replacement = spawn_one();
    assert(replacement->pool_id == 0 && replacement->unique_id > old_identity);
    free_ents();
    assert(!ent_list && !ent_stack && entity_pool_capacity() == 0);
    assert(!entity_pool_get(0) && allocations == releases);
    puts("Entity pool native lifecycle passed: spawn/callback binding, removal, reuse, compaction, growth, atomic failure and bulk recreation.");
}

static void reference_contract(void)
{
    entity first = {0}, second = {0}, foreign = {0};
    s_entity_reference saved = {11, 22, 33}, reference, replacement, malformed;
    unsigned cycle;
    assert(entity_pool_reserve(2));
    assert(entity_pool_set(0, &first));
    assert(!entity_reference_capture(&first, &saved));
    assert(saved.pool_id == 11 && saved.unique_id == 22 && saved.lifetime == 33);
    assert(!entity_reference_capture(NULL, &saved));
    assert(!entity_reference_capture(&foreign, &saved));
    assert(!entity_reference_capture((const char *)&first + 1, &saved));
    assert(!entity_reference_capture((const void *)(uintptr_t)1, &saved));
    assert(!entity_reference_capture(&first, NULL));
    assert(!entity_reference_resolve(NULL));
    assert(!entity_pool_set(1, &first));
    assert(entity_pool_set(1, &second));
    assert(!entity_pool_begin_lifetime(0, &foreign, 1));
    assert(!entity_pool_begin_lifetime(0, NULL, 1));
    assert(!entity_pool_begin_lifetime(2, &first, 1));
    assert(!entity_pool_begin_lifetime(0, &first, 0));
    assert(!entity_pool_begin_lifetime(0, &first, UINT64_MAX));

    /* Identity is authoritative registry metadata. These zero-filled entity
     * objects deliberately provide no usable object type, pool or spawn ID. */
    assert(entity_pool_begin_lifetime(0, &first, 42));
    assert(entity_reference_capture(&first, &reference));
    assert(reference.pool_id == 0 && reference.unique_id == 42 && reference.lifetime);
    assert(entity_reference_resolve(&reference) == &first);
    assert(entity_pool_set(0, &first));
    assert(entity_pool_reserve(7));
    assert(entity_reference_resolve(&reference) == &first);
    assert(!entity_pool_reserve(SIZE_MAX));
    assert(entity_reference_resolve(&reference) == &first);
    entity_pool_end_lifetime(0, &foreign);
    entity_pool_end_lifetime(7, &first);
    assert(entity_reference_resolve(&reference) == &first);

    malformed = reference; malformed.pool_id = ENTITY_POOL_ID_NONE;
    assert(!entity_reference_resolve(&malformed));
    malformed = reference; malformed.unique_id = 0;
    assert(!entity_reference_resolve(&malformed));
    malformed = reference; malformed.unique_id = UINT64_MAX;
    assert(!entity_reference_resolve(&malformed));
    malformed = reference; ++malformed.unique_id;
    assert(!entity_reference_resolve(&malformed));
    malformed = reference; malformed.lifetime = 0;
    assert(!entity_reference_resolve(&malformed));
    malformed = reference; ++malformed.lifetime;
    assert(!entity_reference_resolve(&malformed));

    /* End/revive and unregister/register both keep the same address and ID;
     * neither may revive the old reference or reuse its lifetime token. */
    for(cycle = 0; cycle < 2; ++cycle)
    {
        entity_pool_end_lifetime(0, &first);
        entity_pool_end_lifetime(0, &first);
        assert(!entity_reference_resolve(&reference));
        assert(!entity_reference_capture(&first, &replacement));
        assert(entity_pool_begin_lifetime(0, &first, 42));
        assert(entity_reference_capture(&first, &replacement));
        assert(replacement.lifetime > reference.lifetime);
        assert(!entity_reference_resolve(&reference));
        reference = replacement;
    }
    assert(entity_pool_set(0, NULL));
    assert(!entity_reference_resolve(&reference));
    assert(entity_pool_set(0, &first));
    assert(!entity_reference_capture(&first, &replacement));
    assert(entity_pool_begin_lifetime(0, &first, 42));
    assert(entity_reference_capture(&first, &replacement));
    assert(replacement.lifetime > reference.lifetime && !entity_reference_resolve(&reference));
    reference = replacement;

    entity_pool_reset(); entity_pool_reset();
    assert(!entity_reference_resolve(&reference));
    assert(entity_pool_reserve(1) && entity_pool_set(0, &first));
    assert(entity_pool_begin_lifetime(0, &first, 42));
    assert(entity_reference_capture(&first, &replacement));
    assert(replacement.lifetime > reference.lifetime && !entity_reference_resolve(&reference));
    entity_pool_reset();
    puts("Entity references passed: opaque lookup, foreign/interior rejection, growth, revival, registration reuse and reset.");
}

static void checkpoint_epoch_contract(void)
{
    entity first = {0}, second = {0}, foreign = {0};
    s_entity_reference reference;
    uint64_t population = entity_pool_checkpoint_epoch();
    uint64_t resources = entity_checkpoint_resource_epoch();
    assert(population && resources);

    /* Storage reservation and rejected/no-op API calls do not change the
     * population. A registration is independent of active lifetime. */
    assert(entity_pool_reserve(2));
    assert(entity_pool_reserve(2));
    assert(!entity_pool_reserve(SIZE_MAX));
    assert(entity_pool_set(0, NULL));
    assert(!entity_pool_set(2, &first));
    assert(entity_pool_checkpoint_epoch() == population);
    assert(entity_pool_set(0, &first));
    assert(entity_pool_checkpoint_epoch() == ++population);
    assert(entity_pool_set(0, &first));
    assert(!entity_pool_set(0, &second));
    assert(!entity_pool_set(1, &first));
    assert(!entity_pool_begin_lifetime(0, &foreign, 1));
    assert(!entity_pool_begin_lifetime(0, &first, 0));
    assert(!entity_pool_begin_lifetime(0, &first, UINT64_MAX));
    entity_pool_end_lifetime(0, &first);
    assert(entity_pool_checkpoint_epoch() == population);

    assert(entity_pool_begin_lifetime(0, &first, 10));
    assert(entity_pool_checkpoint_epoch() == ++population);
    assert(entity_reference_capture(&first, &reference));
    assert(entity_pool_reserve(8));
    entity_pool_end_lifetime(0, &foreign);
    entity_pool_end_lifetime(8, &first);
    assert(entity_pool_checkpoint_epoch() == population);

    /* An unrelated transient actor leaves the saved reference valid, but
     * must still make a fixed-population checkpoint obsolete. */
    assert(entity_pool_set(1, &second));
    assert(entity_pool_checkpoint_epoch() == ++population);
    assert(entity_pool_begin_lifetime(1, &second, 11));
    assert(entity_pool_checkpoint_epoch() == ++population);
    entity_pool_end_lifetime(1, &second);
    assert(entity_pool_checkpoint_epoch() == ++population);
    entity_pool_end_lifetime(1, &second);
    assert(entity_pool_checkpoint_epoch() == population);
    assert(entity_reference_resolve(&reference) == &first);
    assert(entity_pool_set(1, NULL));
    assert(entity_pool_checkpoint_epoch() == ++population);
    assert(entity_pool_set(1, NULL));
    assert(entity_pool_checkpoint_epoch() == population);

    /* Beginning another lifetime at the same address and spawn ID remains a
     * population mutation even if a caller omitted its explicit end. */
    assert(entity_pool_begin_lifetime(0, &first, 10));
    assert(entity_pool_checkpoint_epoch() == ++population);
    assert(!entity_reference_resolve(&reference));
    assert(entity_checkpoint_resource_epoch() == resources);
    entity_checkpoint_resources_changed();
    assert(entity_checkpoint_resource_epoch() == ++resources);
    assert(entity_pool_checkpoint_epoch() == population);

    entity_pool_reset();
    assert(entity_pool_checkpoint_epoch() == ++population);
    entity_pool_reset();
    assert(entity_pool_checkpoint_epoch() == ++population);
    assert(entity_checkpoint_resource_epoch() == resources);
    puts("Entity checkpoint epochs passed: transient population changes, no-op calls, growth, resets and independent resource invalidation.");
}

static void checkpoint_epoch_exhaustion_contract(void)
{
    entity first = {0};
    s_entity_reference reference;
    assert(entity_pool_reserve(1));
    entity_pool_population_epoch = UINT64_MAX - UINT64_C(1);
    entity_resource_epoch = UINT64_MAX - UINT64_C(1);
    assert(entity_pool_set(0, &first));
    assert(entity_pool_checkpoint_epoch() == UINT64_MAX);
    assert(entity_pool_begin_lifetime(0, &first, 1));
    assert(!entity_pool_checkpoint_epoch());
    assert(entity_reference_capture(&first, &reference));
    assert(entity_reference_resolve(&reference) == &first);
    entity_pool_end_lifetime(0, &first);
    assert(!entity_pool_checkpoint_epoch());
    assert(entity_pool_begin_lifetime(0, &first, 2));
    assert(!entity_pool_checkpoint_epoch());
    assert(!entity_reference_resolve(&reference));
    entity_pool_reset();
    assert(!entity_pool_checkpoint_epoch());
    assert(entity_pool_reserve(1) && entity_pool_set(0, &first));
    assert(entity_pool_begin_lifetime(0, &first, 3));
    assert(entity_reference_capture(&first, &reference));
    assert(!entity_pool_checkpoint_epoch());
    entity_checkpoint_resources_changed();
    assert(entity_checkpoint_resource_epoch() == UINT64_MAX);
    entity_checkpoint_resources_changed();
    assert(!entity_checkpoint_resource_epoch());
    entity_checkpoint_resources_changed();
    assert(!entity_checkpoint_resource_epoch());
    entity_pool_reset();
    assert(!entity_pool_checkpoint_epoch() && !entity_checkpoint_resource_epoch());
    puts("Entity checkpoint epoch exhaustion passed: terminal zero prevents checkpoint reuse while ordinary lifetimes and cleanup continue.");
}

static void attack_identity_contract(void)
{
    /* Preserve the engine's historical first issued ID while making the
     * allocator visible to fixed-population checkpoint restoration. */
    assert(entity_attack_id_next == UINT64_C(1));
    assert(entity_attack_id_allocate() == UINT64_C(2));
    assert(entity_attack_id_allocate() == UINT64_C(3));
    entity_attack_id_next = UINT64_MAX - UINT64_C(1);
    assert(entity_attack_id_allocate() == UINT64_MAX);
    expecting_fatal = 1;
    if(!setjmp(fatal_boundary))
    {
        (void)entity_attack_id_allocate();
        assert(!"Exhausted attack identity did not stop allocation");
    }
    expecting_fatal = 0;
    assert(strstr(fatal_message, "attack identity exhausted"));
    assert(entity_attack_id_next == UINT64_MAX);
    puts("Entity attack identity passed: historical initial sequence, last valid ID and loud nonwrapping exhaustion.");
}

static void native_resource_epoch_contract(void)
{
    entity object = {0};
    s_spawn_entry entry = {0};
    s_scripts *scripts = NULL;
    s_anim animation = {0};
    s_drawmethod first = {0}, second = {0};
    s_drawmethod *methods[1] = {NULL};
    uint64_t population = entity_pool_checkpoint_epoch();
    uint64_t resources = entity_checkpoint_resource_epoch();

    expected_script_allocation_epoch = resources;
    alloc_all_scripts(&scripts);
    expected_script_allocation_epoch = 0;
    assert(scripts && entity_checkpoint_resource_epoch() == ++resources);
    alloc_all_scripts(&scripts);
    assert(entity_checkpoint_resource_epoch() == resources);
    free_all_scripts(&scripts);
    assert(!scripts && entity_checkpoint_resource_epoch() == ++resources);

    animation.numframes = 1;
    animation.drawmethods = methods;
    setDrawMethod(&animation, 0, &first);
    assert(methods[0] == &first && entity_checkpoint_resource_epoch() == ++resources);
    setDrawMethod(&animation, 0, &first);
    assert(entity_checkpoint_resource_epoch() == resources);
    setDrawMethod(&animation, 0, &second);
    assert(methods[0] == &second && entity_checkpoint_resource_epoch() == ++resources);

    entry.item_properties.index = 7;
    entry.item_properties.health = 90;
    strcpy(entry.item_properties.alias, "checkpoint-item");
    initialize_item_carry(&object, &entry);
    assert(entity_checkpoint_resource_epoch() == ++resources);
    assert(object.item_properties && object.item_properties->index == 7);
    assert(object.item_properties->health == 90);
    assert(!strcmp(object.item_properties->alias, "checkpoint-item"));
    initialize_item_carry(&object, NULL);
    assert(entity_checkpoint_resource_epoch() == ++resources);
    assert(object.item_properties && !object.item_properties->health);
    free(object.item_properties);

    recursive_effect_free_collection(&object);
    assert(entity_checkpoint_resource_epoch() == resources);
    object.recursive_effect_collection = calloc(1, sizeof(*object.recursive_effect_collection));
    assert(object.recursive_effect_collection);
    object.recursive_effect_active = 1;
    recursive_effect_free_collection(&object);
    assert(entity_checkpoint_resource_epoch() == ++resources);
    assert(!object.recursive_effect_collection && !object.recursive_effect_active);
    recursive_effect_free_collection(&object);
    assert(entity_checkpoint_resource_epoch() == resources);
    assert(entity_pool_checkpoint_epoch() == population);
    puts("Entity native resource guards passed: script owners, animation methods, carried-item replacement and recursive collection release.");
}

static void unique_exhaustion_contract(void)
{
    entity *first, *last;
    entity before;
    s_entity_reference reference;
    uint64_t varlist_lifetime;
    int count;
    model_setup();
    first = spawn_one(); assert(first);
    assert(entity_reference_capture(first, &reference));
    entity_unique_id_counter = UINT64_MAX - UINT64_C(2);
    last = spawn_one();
    assert(last && last->unique_id == UINT64_MAX - UINT64_C(1));
    first->modeldata.priority = -1;
    spawnoverride = ent_count;
    before = *first; count = ent_count;
    varlist_lifetime = first->varlist->checkpoint_lifetime;
    expecting_fatal = 1;
    if(!setjmp(fatal_boundary))
    {
        (void)spawn_one();
        assert(!"Exhausted entity identity did not stop spawn");
    }
    expecting_fatal = 0;
    assert(strstr(fatal_message, "identity exhausted"));
    assert(entity_unique_id_counter == UINT64_MAX - UINT64_C(1));
    assert(memcmp(first, &before, sizeof(before)) == 0 && ent_count == count);
    assert(first->varlist->checkpoint_lifetime == varlist_lifetime);
    assert(entity_reference_resolve(&reference) == first);
    free_ents();
    assert(allocations == releases);
    puts("Entity identity exhaustion passed: last valid ID accepted, next spawn stops before override or mutation.");
}

static void lifetime_exhaustion_contract(void)
{
    entity first = {0}, second = {0};
    s_entity_reference penultimate, last;
    assert(entity_pool_reserve(2));
    assert(entity_pool_set(0, &first) && entity_pool_set(1, &second));
    entity_pool_next_lifetime = UINT64_MAX - UINT64_C(1);
    assert(entity_pool_begin_lifetime(0, &first, 51));
    assert(entity_reference_capture(&first, &penultimate));
    assert(penultimate.lifetime == UINT64_MAX - UINT64_C(1));
    assert(entity_pool_begin_lifetime(1, &second, 52));
    assert(entity_reference_capture(&second, &last) && last.lifetime == UINT64_MAX);
    assert(!entity_pool_next_lifetime);
    assert(!entity_pool_begin_lifetime(0, &first, 99));
    assert(entity_reference_resolve(&penultimate) == &first);
    assert(entity_reference_resolve(&last) == &second);
    entity_pool_reset(); entity_pool_reset();
    assert(!entity_reference_resolve(&penultimate) && !entity_reference_resolve(&last));
    assert(entity_pool_reserve(1) && entity_pool_set(0, &first));
    assert(!entity_pool_begin_lifetime(0, &first, 51));
    entity_pool_reset();

    model_setup();
    expecting_fatal = 1;
    if(!setjmp(fatal_boundary))
    {
        (void)spawn_one();
        assert(!"Exhausted reference lifetime did not stop native spawn");
    }
    expecting_fatal = 0;
    assert(strstr(fatal_message, "Cannot establish entity reference lifetime"));
    assert(!entity_pool_next_lifetime);
    free_ents();
    assert(allocations == releases);
    puts("Entity reference lifetime exhaustion passed: no wrap, reset cannot revive, native spawn stops loudly.");
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    if(!strcmp(argv[1], "references")) reference_contract();
    else if(!strcmp(argv[1], "lifecycle")) native_lifecycle_contract();
    else if(!strcmp(argv[1], "epochs")) checkpoint_epoch_contract();
    else if(!strcmp(argv[1], "epoch_exhaustion")) checkpoint_epoch_exhaustion_contract();
    else if(!strcmp(argv[1], "attack_identity")) attack_identity_contract();
    else if(!strcmp(argv[1], "resource_epochs")) native_resource_epoch_contract();
    else if(!strcmp(argv[1], "unique_exhaustion")) unique_exhaustion_contract();
    else if(!strcmp(argv[1], "lifetime_exhaustion")) lifetime_exhaustion_contract();
    else assert(!"Unknown entity pool test case");
    return 0;
}
