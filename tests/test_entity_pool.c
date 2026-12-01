/* Production allocation, spawn and compaction hooks are extracted by the
 * runner. Unrelated model/script services are fixtures; the stable directory
 * and the hooks being tested are the actual engine implementations. */
#include "openbor.h"
#include "models.h"
#include "meshmap_events_runtime.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef malloc
#undef calloc
#undef realloc
#undef free
#undef printf

entity **ent_list, **ent_stack;
entity *textbox, *smartbomber;
int ent_list_size, ent_count, ent_max, ent_stack_size;
int maxentities = 5000, spawnoverride = INT_MAX, currentspawnplayer;
int max_attack_types = 1;
uint64_t _time = 1;
static uint64_t entity_unique_id_counter;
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
    ++allocations;
    return e;
}

void free_ent(entity *e)
{
    if(!e) return;
    if(entity_pool_get(e->pool_id) == e) entity_pool_set(e->pool_id, NULL);
    free(e->defense); free(e->offense); free(e->varlist); free(e->scripts);
    free(e->drawmethod); free(e);
    ++releases;
}

void meshmap_entity_initialize(entity *e) { e->meshmap.support_id = -1; }
void recursive_effect_free_collection(entity *e) { (void)e; }
void clear_all_scripts(s_scripts *scripts, int method) { (void)scripts; (void)method; }
void copy_all_scripts(s_scripts *src, s_scripts *dst, int method)
{ (void)src; (void)dst; (void)method; }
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
s_drawmethod *allocate_drawmethod(void) { return calloc(1, sizeof(s_drawmethod)); }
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
    (void)e;
    (void)trigger;
    if(bulk_teardown_expected)
    {
        assert(input_context_fences == 1 && _time != 0);
        ++bulk_teardown_callbacks;
    }
}
void kill_entity(entity *e, e_kill_entity_trigger trigger)
{
    (void)trigger;
    if(e && e->exists)
    {
        free(e->drawmethod);
        e->drawmethod = NULL;
        e->exists = 0;
        --ent_count;
    }
}

#include "entity_pool_native_hooks.inc"

static entity *spawn_one(void)
{
    return spawn(0, 0, 0, DIRECTION_RIGHT, NULL, MODEL_INDEX_NONE, &model);
}

int main(void)
{
    entity *first, *second, *third, *replacement;
    uint64_t old_identity;
    unsigned before_allocations, before_releases;
    entity **old_list, **old_stack;
    size_t i;
    model.defense = &defense;
    model.offense = &offense;
    model.name = "pool-fixture";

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
    assert(first->pool_id == 0 && second->pool_id == 1 && third->pool_id == 2);
    old_identity = first->unique_id;
    assert(!entity_pool_set(0, second));
    kill_entity(first, KILL_ENTITY_TRIGGER_ALL);
    arrange_ents();
    assert(ent_list[0] == second && ent_list[1] == third);
    assert(entity_pool_get(0) == first && entity_pool_get(1) == second);
    assert(second->pool_id == 1 && third->pool_id == 2);
    expected_retiring = first;
    expected_retiring_unique = old_identity;
    retired_before_reset = 0;
    replacement = spawn_one();
    assert(retired_before_reset);
    expected_retiring = NULL;
    assert(replacement == first && replacement->pool_id == 0);
    assert(replacement->unique_id != old_identity);
    assert(ent_list[2] == replacement && entity_pool_get(0) == replacement);

    old_identity = second->unique_id;
    second->modeldata.priority = -1;
    spawnoverride = ent_count;
    assert(spawn_one() == second);
    assert(second->pool_id == 1 && second->unique_id != old_identity && ent_count == 3);
    spawnoverride = INT_MAX;

    while(ent_count < 151) assert(spawn_one());
    assert(ent_list_size == 300 && entity_pool_capacity() == 300);
    assert(entity_pool_get(0) == first && entity_pool_get(1) == second);
    for(i = 0; i < 300; ++i)
        assert(entity_pool_get(i) && entity_pool_get(i)->pool_id == i);
    assert(!entity_pool_reserve(SIZE_MAX));
    assert(entity_pool_capacity() == 300 && entity_pool_get(0) == first);

    /* New-object failure must leave both published entity arrays and every
     * existing pool slot intact, and release the unpublished partial batch. */
    old_list = ent_list; old_stack = ent_stack;
    before_allocations = allocations; before_releases = releases;
    fail_after_allocations = 3;
    assert(!alloc_ents());
    assert(ent_list == old_list && ent_stack == old_stack && ent_list_size == 300);
    assert(entity_pool_capacity() == 300 && entity_pool_get(0) == first);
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
    replacement = spawn_one();
    assert(replacement->pool_id == 0 && replacement->unique_id > old_identity);
    free_ents();
    assert(!ent_list && !ent_stack && entity_pool_capacity() == 0);
    assert(!entity_pool_get(0) && allocations == releases);
    puts("entity pool checks passed: stable compaction, spawn reuse, batch growth, atomic failure and bulk recreation");
    return 0;
}
