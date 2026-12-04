/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Exercise real native entity snapshots and the real opaque lifetime registry.
 * The host supplies an idle boundary and explicit resource ownership only.
 */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "scriptcommon.h"
#include "native_entity_checkpoint.h"

#undef malloc
#undef calloc
#undef realloc
#undef free

entity **ent_list;
int ent_list_size, ent_max, ent_count, ent_stack_size;
s_level *level;
int current_set, max_attack_types = 3, max_animations = 3;
uint64_t entity_attack_id_next = 1;
entity *self, *textbox, *smartbomber, *stalker, *firstplayer;
int stalking;
s_lasthit lasthit;

static int idle = 1;
static long allocation_failure = -1;
static unsigned allocation_calls;
static unsigned contract_checks;
static unsigned capture_failure_points;

void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *pointer, size_t size);

static int allocation_rejected(void)
{
    unsigned call = allocation_calls++;
    return allocation_failure >= 0 && call == (unsigned)allocation_failure;
}
void *__wrap_malloc(size_t size)
{
    return allocation_rejected() ? NULL : __real_malloc(size);
}
void *__wrap_calloc(size_t count, size_t size)
{
    return allocation_rejected() ? NULL : __real_calloc(count, size);
}
void *__wrap_realloc(void *pointer, size_t size)
{
    return allocation_rejected() ? NULL : __real_realloc(pointer, size);
}
void *__wrap_checkAlloc(void *pointer, size_t size, const char *function,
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
int native_input_checkpoint_idle(void) { return idle; }

static void action_before(void) {}
static void action_after(void) {}
static int move_before(simulation_real_t x, simulation_real_t z) { return x == z; }
static int move_after(simulation_real_t x, simulation_real_t z) { return x != z; }

typedef struct test_world
{
    entity *actors[3];
    entity *directory[3];
    s_model model;
    s_anim animations[2];
    s_anim *animation_slots[3];
    s_collision_collection collisions;
    s_collision_instance collision;
    s_collision_collection *collision_frames[10];
    s_attack attack;
    s_body body;
    unsigned char palette[1024], alternate[1024];
    unsigned char *colours[1];
    s_scripts scripts[2];
    Script contexts[2];
    Varlist variables[2], locals[2];
    s_level stage;
    char name[32];
} test_world;

static void world_initialize(test_world *world)
{
    unsigned index, attack;
    memset(world, 0, sizeof(*world));
    entity_pool_reset();
    entity_checkpoint_resources_changed();
    assert(entity_pool_reserve(3));
    strcpy(world->name, "Checkpoint actor");
    world->model.object_type = OBJECT_TYPE_MODEL;
    world->model.name = world->model.test_pointer = world->name;
    world->model.palette = world->palette;
    world->model.colourmap = world->colours;
    world->model.maps_loaded = 1;
    world->model.animation = world->animation_slots;
    world->model.health = 100;
    world->colours[0] = world->alternate;
    world->animation_slots[0] = &world->animations[0];
    world->animation_slots[1] = &world->animations[1];
    world->animation_slots[2] = &world->animations[0];
    world->animations[0].numframes = 10;
    world->animations[0].hit_count = 7;
    world->animations[0].attack_one = true;
    world->animations[0].quakeframe.cnt = 11;
    world->collision.config = COLLISION_CONFIG_ATTACK | COLLISION_CONFIG_BODY;
    world->collision.attack = &world->attack;
    world->collision.body = &world->body;
    world->collisions.active_status = 1;
    world->collisions.slots[0] = &world->collision;
    world->collision_frames[0] = &world->collisions;
    world->animations[0].collision_attack = world->collision_frames;
    world->animations[0].collision_body = world->collision_frames;
    world->animations[1].numframes = 12;
    world->animations[1].hit_count = 17;
    world->animations[1].quakeframe.cnt = 19;
    for(index = 0; index < 3; ++index)
    {
        entity *object = calloc(1, sizeof(*object));
        assert(object);
        world->actors[index] = world->directory[index] = object;
        object->pool_id = index;
        object->unique_id = 100 + index;
        object->object_type = OBJECT_TYPE_ENTITY;
        assert(entity_pool_set(index, object));
        if(index == 2) continue;
        object->exists = true;
        assert(entity_pool_begin_lifetime(index, object, object->unique_id));
        object->model = object->defaultmodel = &world->model;
        object->modeldata = world->model;
        object->animation = &world->animations[0];
        object->animnum = 0;
        object->animpos = index + 2;
        object->colourmap = world->palette;
        object->position.x = 10 + index;
        object->position.z = 20 + index;
        object->velocity.y = 3.5f;
        object->energy_state.health_current = 100 - index;
        object->playerindex = index;
        object->direction = DIRECTION_RIGHT;
        object->stalltime = UINT64_C(0x100000123);
        object->command_time = UINT64_C(0x200000456);
        object->attack_id_incoming[0] = UINT64_C(0x300000111);
        object->attack_id_outgoing = UINT64_C(0x400000222);
        object->takeaction = action_before;
        object->think = action_before;
        object->trymove = move_before;
        strcpy(object->name, "Before");
        object->defense = calloc((size_t)max_attack_types + 1, sizeof(*object->defense));
        object->offense = calloc((size_t)max_attack_types + 1, sizeof(*object->offense));
        object->drawmethod = calloc(1, sizeof(*object->drawmethod));
        object->item_properties = calloc(1, sizeof(*object->item_properties));
        object->recursive_effect_collection = calloc(MAX_RECURSIVE_EFFECTS,
            sizeof(*object->recursive_effect_collection));
        assert(object->defense && object->offense && object->drawmethod &&
            object->item_properties && object->recursive_effect_collection);
        for(attack = 0; attack <= (unsigned)max_attack_types; ++attack)
        {
            object->defense[attack].factor = 1.5f + attack;
            object->offense[attack].factor = 2.5f + attack;
        }
        object->drawmethod->table = world->palette;
        object->drawmethod->scalex = 256;
        object->item_properties->health = 35;
        strcpy(object->item_properties->alias, "Gift");
        object->recursive_effect_active = 1;
        object->recursive_effect_collection[0].force = 4;
        object->recursive_effect_collection[0].tick = 91;
        world->variables[index].magic = world->locals[index].magic = varlist_magic;
        world->variables[index].checkpoint_lifetime = 200 + index;
        world->locals[index].checkpoint_lifetime = 300 + index;
        world->contexts[index].magic = script_magic;
        world->contexts[index].varlist = &world->locals[index];
        world->scripts[index].update_script = &world->contexts[index];
        object->varlist = &world->variables[index];
        object->scripts = &world->scripts[index];
    }
    world->actors[0]->owner = world->actors[1];
    world->actors[0]->opponent = world->actors[1];
    world->actors[0]->binding.target = world->actors[1];
    world->actors[0]->recursive_effect_collection[0].owner = world->actors[1];
    ent_list = world->directory;
    ent_list_size = 3;
    ent_count = ent_max = 2;
    ent_stack_size = 0;
    level = &world->stage;
    current_set = 2;
    max_attack_types = max_animations = 3;
    self = textbox = stalker = world->actors[0];
    firstplayer = smartbomber = world->actors[1];
    stalking = 12;
    memset(&lasthit, 0, sizeof(lasthit));
    lasthit.target = world->actors[1];
    lasthit.attacker = world->actors[0];
    lasthit.position.x = 3.25f;
    entity_attack_id_next = UINT64_C(0x123456789);
    idle = 1;
}

static void world_destroy(test_world *world)
{
    unsigned index;
    entity_checkpoint_resources_changed();
    entity_pool_reset();
    for(index = 0; index < 3; ++index)
    {
        entity *object = world->actors[index];
        free(object->defense);
        free(object->offense);
        free(object->drawmethod);
        free(object->item_properties);
        free(object->recursive_effect_collection);
        free(object);
    }
    ent_list = NULL;
    ent_count = ent_max = ent_list_size = ent_stack_size = 0;
    level = NULL;
    self = textbox = smartbomber = stalker = firstplayer = NULL;
    memset(&lasthit, 0, sizeof(lasthit));
}

static void advance_values(test_world *world)
{
    entity *object = world->actors[0];
    object->position.x = -18;
    object->velocity.y = -9;
    object->energy_state.health_current = 13;
    object->animpos = 8;
    object->animnum = 1;
    object->animation = &world->animations[1];
    object->colourmap = world->alternate;
    object->direction = DIRECTION_LEFT;
    object->stalltime = 123;
    object->command_time = 456;
    object->modeldata.health = 120;
    object->modeldata.weapon_properties.use_count = 17;
    object->owner = NULL;
    object->opponent = object;
    object->binding.target = object;
    object->takeaction = action_after;
    object->think = action_after;
    object->trymove = move_after;
    object->attack_id_incoming[0] = 8;
    object->attack_id_outgoing = 9;
    strcpy(object->name, "After");
    object->defense[max_attack_types].factor = 31;
    object->offense[max_attack_types].factor = 41;
    object->drawmethod->scalex = 512;
    object->drawmethod->colors.chroma_enabled = 1;
    object->item_properties->health = 77;
    object->recursive_effect_collection[0].force = 19;
    object->recursive_effect_collection[0].owner = object;
    world->animations[0].hit_count = 50;
    world->animations[0].attack_one = false;
    world->animations[0].quakeframe.cnt = 42;
    world->animations[1].hit_count = 91;
    world->animations[1].attack_one = true;
    world->animations[1].quakeframe.cnt = 92;
    self = textbox = stalker = world->actors[1];
    firstplayer = smartbomber = object;
    stalking = -9;
    lasthit.target = object;
    lasthit.attacker = world->actors[1];
    lasthit.position.x = 88;
    entity_attack_id_next += 42;
}

static void assert_original(const test_world *world)
{
    const entity *object = world->actors[0];
    assert(object->position.x == 10 && object->velocity.y == 3.5f);
    assert(object->energy_state.health_current == 100);
    assert(object->animation == &world->animations[0] && object->animpos == 2 && object->animnum == 0);
    assert(object->colourmap == world->palette && object->direction == DIRECTION_RIGHT);
    assert(object->stalltime == UINT64_C(0x100000123));
    assert(object->command_time == UINT64_C(0x200000456));
    assert(object->modeldata.health == 100 && object->modeldata.weapon_properties.use_count == 0);
    assert(object->modeldata.test_pointer == world->name);
    assert(object->owner == world->actors[1] && object->opponent == world->actors[1]);
    assert(object->binding.target == world->actors[1]);
    assert(object->takeaction == action_before && object->think == action_before && object->trymove == move_before);
    assert(object->attack_id_incoming[0] == UINT64_C(0x300000111));
    assert(object->attack_id_outgoing == UINT64_C(0x400000222));
    assert(!strcmp(object->name, "Before"));
    assert(object->defense[max_attack_types].factor == 4.5f);
    assert(object->offense[max_attack_types].factor == 5.5f);
    assert(object->drawmethod->scalex == 256 && !object->drawmethod->colors.chroma_enabled);
    assert(object->item_properties->health == 35);
    assert(object->recursive_effect_collection[0].force == 4);
    assert(object->recursive_effect_collection[0].owner == world->actors[1]);
    assert(world->animations[0].hit_count == 7 && world->animations[0].attack_one);
    assert(world->animations[0].quakeframe.cnt == 11);
    assert(world->animations[1].hit_count == 17 && !world->animations[1].attack_one);
    assert(world->animations[1].quakeframe.cnt == 19);
    assert(self == object && textbox == object && stalker == object);
    assert(firstplayer == world->actors[1] && smartbomber == world->actors[1] && stalking == 12);
    assert(lasthit.target == world->actors[1] && lasthit.attacker == object && lasthit.position.x == 3.25f);
    assert(entity_attack_id_next == UINT64_C(0x123456789));
    ++contract_checks;
}

/*
 * Function: test_binary64_state_roundtrip
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Verify that entity snapshots retain fractions below binary32 resolution,
 * signed zero and binary64 subnormals across the connected gameplay fields.
 */
static void test_binary64_state_roundtrip(void)
{
    static const uint64_t representations[] =
    {
        UINT64_C(0x4170000002000000), UINT64_C(0x8000000000000000),
        UINT64_C(0x3ff0000000000001), UINT64_C(0x0000000000000001),
        UINT64_C(0x3d70000000000000), UINT64_C(0xbfe0000000000001),
        UINT64_C(0x4170000004000000), UINT64_C(0x4170000006000000),
        UINT64_C(0x4170000008000000), UINT64_C(0x3ff0000000000001),
        UINT64_C(0x3ff0000000000002), UINT64_C(0x3ff0000000000003),
        UINT64_C(0x417000000a000000), UINT64_C(0x417000000c000000)
    };
    test_world world;
    s_native_entity_checkpoint *checkpoint = NULL;
    entity *object;
    size_t index;

    world_initialize(&world);
    object = world.actors[0];
    void *fields[] =
    {
        &object->position.x, &object->position.y, &object->position.z,
        &object->velocity.x, &object->velocity.y, &object->velocity.z,
        &object->base, &object->base_old, &object->altbase,
        &object->modeldata.speed.x, &object->defense[0].factor,
        &object->offense[0].factor, &object->meshmap.support_y,
        &object->meshmap.drop_y
    };
    assert(sizeof(fields) / sizeof(fields[0]) ==
        sizeof(representations) / sizeof(representations[0]));

    /* Use byte copies because native owners can contain packed fields. */
    for(index = 0; index < sizeof(fields) / sizeof(fields[0]); ++index)
    {
        memcpy(fields[index], &representations[index], sizeof(representations[index]));
    }
    assert(native_entity_checkpoint_capture(&checkpoint));
    for(index = 0; index < sizeof(fields) / sizeof(fields[0]); ++index)
    {
        memset(fields[index], 0, sizeof(representations[index]));
    }

    /* Restoring the owner must publish all eight bytes of each saved value. */
    assert(native_entity_checkpoint_restore(checkpoint));
    for(index = 0; index < sizeof(fields) / sizeof(fields[0]); ++index)
    {
        assert(memcmp(fields[index], &representations[index],
            sizeof(representations[index])) == 0);
    }
    native_entity_checkpoint_free(&checkpoint);
    world_destroy(&world);
    ++contract_checks;
}

static void test_roundtrip_and_retained_plan(void)
{
    test_world world;
    s_native_entity_checkpoint *checkpoint = NULL;
    s_native_entity_checkpoint_restore *plan = NULL;
    s_entity_reference reference;
    unsigned repeat;
    world_initialize(&world);
    assert(native_entity_checkpoint_capture(&checkpoint));
    assert(entity_reference_capture(world.actors[0], &reference));
    for(repeat = 0; repeat < 2; ++repeat)
    {
        advance_values(&world);
        assert(native_entity_checkpoint_restore(checkpoint));
        assert_original(&world);
    }
    advance_values(&world);
    assert(native_entity_checkpoint_prepare(checkpoint, &plan));
    assert(native_entity_checkpoint_player_matches(plan, &reference, 0, DIRECTION_RIGHT,
        UINT64_C(0x100000123), UINT64_C(0x200000456)));
    assert(!native_entity_checkpoint_player_matches(plan, &reference, 0, DIRECTION_LEFT,
        UINT64_C(0x100000123), UINT64_C(0x200000456)));
    assert(!native_entity_checkpoint_player_matches(plan, &reference, 0, DIRECTION_RIGHT,
        UINT64_C(0x100000123), 123));
    native_entity_checkpoint_free(&checkpoint);
    assert(!checkpoint && native_entity_checkpoint_validate(plan));
    allocation_calls = 0;
    allocation_failure = 0;
    native_entity_checkpoint_commit(&plan);
    allocation_failure = -1;
    assert(!plan && allocation_calls == 0);
    assert_original(&world);
    world_destroy(&world);
}

static void test_capture_and_prepare_allocation_failures(void)
{
    test_world world;
    s_native_entity_checkpoint *checkpoint = NULL, *previous;
    s_native_entity_checkpoint_restore *plan = NULL, *previous_plan;
    unsigned calls, index;
    world_initialize(&world);
    allocation_calls = 0;
    assert(native_entity_checkpoint_capture(&checkpoint));
    calls = allocation_calls;
    assert(calls > 10);
    for(index = 0; index < calls; ++index)
    {
        previous = checkpoint;
        allocation_calls = 0;
        allocation_failure = index;
        assert(!native_entity_checkpoint_capture(&checkpoint));
        allocation_failure = -1;
        assert(checkpoint == previous);
        assert_original(&world);
        ++capture_failure_points;
    }
    assert(native_entity_checkpoint_prepare(checkpoint, &plan));
    previous_plan = plan;
    allocation_failure = 0;
    allocation_calls = 0;
    assert(!native_entity_checkpoint_prepare(checkpoint, &plan));
    allocation_failure = -1;
    assert(plan == previous_plan && native_entity_checkpoint_validate(plan));
    native_entity_checkpoint_discard(&plan);
    advance_values(&world);
    allocation_failure = 0;
    allocation_calls = 0;
    assert(!native_entity_checkpoint_restore(checkpoint));
    allocation_failure = -1;
    assert(world.actors[0]->energy_state.health_current == 13);
    assert(world.animations[0].hit_count == 50);
    assert(native_entity_checkpoint_restore(checkpoint));
    assert_original(&world);
    native_entity_checkpoint_free(&checkpoint);
    world_destroy(&world);
}

static void test_boundaries_and_capture_preservation(void)
{
    test_world world;
    s_native_entity_checkpoint *checkpoint = NULL, *previous;
    entity *object;
    s_meta_data metadata;
    world_initialize(&world);
    object = world.actors[0];
    assert(native_entity_checkpoint_capture(&checkpoint));
    previous = checkpoint;
    idle = 0;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    assert(!native_entity_checkpoint_restore(checkpoint));
    idle = 1;
    object->meta_data = &metadata;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    object->meta_data = NULL;
    object->binding.meta_data = &metadata;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    object->binding.meta_data = NULL;
    object->defense[max_attack_types].meta_data = &metadata;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    object->defense[max_attack_types].meta_data = NULL;
    object->modeldata.meta_data = &metadata;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    object->modeldata.meta_data = NULL;
    object->waypoints = (s_axis_plane_lateral_real *)(uintptr_t)1;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    object->waypoints = NULL;
    object->numwaypoints = 1;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    object->numwaypoints = 0;
    object->drawmethod->depth_source = (s_depthmap *)(uintptr_t)1;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    object->drawmethod->depth_source = NULL;
    world.stage.meshmaps = (s_meshmap_store *)(uintptr_t)1;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    world.stage.meshmaps = NULL;
    ent_stack_size = 1;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    ent_stack_size = 0;
    ent_count = 1;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    ent_count = 2;
    world.directory[0] = (entity *)(uintptr_t)1;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    world.directory[0] = world.actors[1];
    assert(!native_entity_checkpoint_capture(&checkpoint));
    world.directory[0] = world.actors[0];
    ent_list_size = 2;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    ent_list_size = 3;
    world.directory[2] = NULL;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    world.directory[2] = world.actors[2];
    assert(checkpoint == previous);
    assert(!native_entity_checkpoint_capture(NULL));
    assert(!native_entity_checkpoint_restore(NULL));
    assert(!native_entity_checkpoint_validate(NULL));
    assert(native_entity_checkpoint_restore(checkpoint));
    assert_original(&world);
    native_entity_checkpoint_free(&checkpoint);
    world_destroy(&world);
}

static void test_lifetime_and_resource_guards(void)
{
    test_world world;
    s_native_entity_checkpoint *checkpoint = NULL;
    s_native_entity_checkpoint_restore *plan = NULL;
    entity *object;
    s_drawmethod *drawmethod;
    world_initialize(&world);
    object = world.actors[0];
    assert(native_entity_checkpoint_capture(&checkpoint));
    advance_values(&world);
    object->opponent = world.actors[2];
    assert(!native_entity_checkpoint_restore(checkpoint));
    assert(object->energy_state.health_current == 13 && world.animations[0].hit_count == 50);
    object->opponent = object;
    object->recursive_effect_collection[0].owner = world.actors[2];
    assert(!native_entity_checkpoint_restore(checkpoint));
    object->recursive_effect_collection[0].owner = object;
    ++world.locals[0].checkpoint_lifetime;
    assert(!native_entity_checkpoint_restore(checkpoint));
    --world.locals[0].checkpoint_lifetime;
    object->modeldata.test_pointer = (char *)"Different owner";
    assert(!native_entity_checkpoint_restore(checkpoint));
    object->modeldata.test_pointer = world.name;
    world.animation_slots[1] = &world.animations[0];
    assert(!native_entity_checkpoint_restore(checkpoint));
    world.animation_slots[1] = &world.animations[1];
    world.animations[0].numframes++;
    assert(!native_entity_checkpoint_restore(checkpoint));
    world.animations[0].numframes--;
    assert(native_entity_checkpoint_restore(checkpoint));
    assert_original(&world);
    /* A temporary third actor retires the old window even after final
     * membership returns to the original two live actors. */
    world.actors[2]->exists = true;
    assert(entity_pool_begin_lifetime(2, world.actors[2], 102));
    entity_pool_end_lifetime(2, world.actors[2]);
    world.actors[2]->exists = false;
    assert(!native_entity_checkpoint_restore(checkpoint));
    native_entity_checkpoint_free(&checkpoint);
    assert(native_entity_checkpoint_capture(&checkpoint));
    /* Reusing the same address and spawn ID still begins a different active
     * lifetime. Native value snapshots must not revive the retired one. */
    entity_pool_end_lifetime(1, world.actors[1]);
    assert(entity_pool_begin_lifetime(1, world.actors[1], world.actors[1]->unique_id));
    assert(!native_entity_checkpoint_restore(checkpoint));
    native_entity_checkpoint_free(&checkpoint);
    assert(native_entity_checkpoint_capture(&checkpoint));
    entity_checkpoint_resources_changed();
    memset(object->drawmethod, 0, sizeof(*object->drawmethod));
    assert(!native_entity_checkpoint_restore(checkpoint));
    native_entity_checkpoint_free(&checkpoint);
    assert(native_entity_checkpoint_capture(&checkpoint));
    assert(native_entity_checkpoint_prepare(checkpoint, &plan));
    /* The epoch check must run before touching either saved or current
     * resources. ASan turns an incorrect validation order into a UAF report. */
    drawmethod = object->drawmethod;
    entity_checkpoint_resources_changed();
    free(drawmethod);
    assert(!native_entity_checkpoint_validate(plan));
    assert(!native_entity_checkpoint_restore(checkpoint));
    object->drawmethod = NULL;
    world_destroy(&world);
    native_entity_checkpoint_free(&checkpoint);
    native_entity_checkpoint_discard(&plan);
    assert(!checkpoint && !plan);
    ++contract_checks;
}

static void test_inherited_palette_catalog(void)
{
    test_world world;
    s_model other_model;
    unsigned char other_palette[1024] = {0};
    s_native_entity_checkpoint *checkpoint = NULL, *previous;
    world_initialize(&world);
    other_model = world.model;
    other_model.palette = other_palette;
    world.actors[1]->model = world.actors[1]->defaultmodel = &other_model;
    world.actors[1]->modeldata = other_model;
    world.actors[1]->colourmap = other_palette;
    world.actors[0]->colourmap = other_palette;
    world.actors[0]->drawmethod->table = other_palette;
    assert(native_entity_checkpoint_capture(&checkpoint));
    previous = checkpoint;
    world.actors[0]->colourmap = (unsigned char *)(uintptr_t)1;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    assert(!native_entity_checkpoint_restore(checkpoint));
    world.actors[0]->colourmap = world.palette;
    world.actors[0]->drawmethod->table = (unsigned char *)(uintptr_t)1;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    assert(!native_entity_checkpoint_restore(checkpoint));
    world.actors[0]->drawmethod->table = other_palette;
    assert(checkpoint == previous);
    assert(native_entity_checkpoint_restore(checkpoint));
    assert(world.actors[0]->colourmap == other_palette);
    assert(world.actors[0]->drawmethod->table == other_palette);
    native_entity_checkpoint_free(&checkpoint);
    world_destroy(&world);
    ++contract_checks;
}

static void test_retained_collision_and_animation_catalogs(void)
{
    test_world world;
    s_native_entity_checkpoint *checkpoint = NULL, *previous;
    s_native_entity_checkpoint_restore *plan = NULL;
    s_collision_collection collection;
    s_collision_collection *attack_frames[10] = {0};
    s_collision_collection *body_frames[10] = {0};
    s_collision_instance collision;
    s_attack attack, smartbomb, transient;
    s_body body;
    s_model default_model;
    s_anim default_animation;
    s_anim *default_slots[3] = {0};
    world_initialize(&world);
    memset(&collection, 0, sizeof(collection));
    memset(&collision, 0, sizeof(collision));
    memset(&attack, 0, sizeof(attack));
    memset(&smartbomb, 0, sizeof(smartbomb));
    memset(&transient, 0, sizeof(transient));
    memset(&body, 0, sizeof(body));
    memset(&default_animation, 0, sizeof(default_animation));
    collision.config = COLLISION_CONFIG_ATTACK | COLLISION_CONFIG_BODY;
    collision.attack = &attack;
    collision.body = &body;
    collection.active_status = 1;
    collection.slots[0] = &collision;
    attack_frames[0] = body_frames[0] = &collection;
    world.animations[0].collision_attack = attack_frames;
    world.animations[0].collision_body = body_frames;
    world.model.smartbomb = &smartbomb;
    world.actors[0]->modeldata.smartbomb = &smartbomb;
    default_model = world.model;
    default_animation.numframes = 1;
    default_animation.hit_count = 23;
    default_slots[0] = &default_animation;
    default_model.animation = default_slots;
    world.actors[0]->defaultmodel = &default_model;
    world.actors[0]->animation = &default_animation;
    world.actors[0]->animpos = 0;
    lasthit.collision_attack = &collision;
    lasthit.attack = &attack;
    lasthit.detect_collision_body = &collision;
    lasthit.detect_body = &body;
    lasthit.detect_collision_attack = &collision;
    assert(native_entity_checkpoint_capture(&checkpoint));
    previous = checkpoint;
    assert(native_entity_checkpoint_prepare(checkpoint, &plan));
    /* Neither transient stack objects nor arbitrary non-null addresses have
     * the fixed model-resource ownership required by a retained last hit. */
    lasthit.attack = &transient;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    assert(!native_entity_checkpoint_validate(plan));
    assert(!native_entity_checkpoint_restore(checkpoint));
    lasthit.attack = (s_attack *)(uintptr_t)1;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    assert(!native_entity_checkpoint_validate(plan));
    lasthit.attack = &attack;
    lasthit.collision_attack = (s_collision_instance *)(uintptr_t)1;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    assert(!native_entity_checkpoint_validate(plan));
    lasthit.collision_attack = &collision;
    lasthit.detect_body = (s_body *)(uintptr_t)1;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    assert(!native_entity_checkpoint_validate(plan));
    lasthit.detect_body = &body;
    world.actors[0]->animation = (s_anim *)(uintptr_t)1;
    assert(!native_entity_checkpoint_capture(&checkpoint));
    assert(!native_entity_checkpoint_validate(plan));
    assert(!native_entity_checkpoint_restore(checkpoint));
    world.actors[0]->animation = &world.animations[0];
    default_animation.hit_count = 32;
    lasthit.attack = &smartbomb;
    lasthit.collision_attack = NULL;
    lasthit.detect_collision_body = NULL;
    lasthit.detect_body = NULL;
    lasthit.detect_collision_attack = NULL;
    assert(checkpoint == previous && native_entity_checkpoint_validate(plan));
    native_entity_checkpoint_commit(&plan);
    assert(!plan);
    assert(world.actors[0]->animation == &default_animation);
    assert(default_animation.hit_count == 23);
    assert(lasthit.attack == &attack && lasthit.collision_attack == &collision);
    assert(lasthit.detect_body == &body && lasthit.detect_collision_body == &collision);
    assert(lasthit.detect_collision_attack == &collision);
    native_entity_checkpoint_free(&checkpoint);
    world_destroy(&world);
    ++contract_checks;
}

static void property_write(void *object, void *field, VARTYPE type, ScriptVariant value,
    e_property_access_config_flags storage)
{
    s_property_access_map map;
    memset(&map, 0, sizeof(map));
    map.field = field;
    map.type = type;
    map.config_flags = PROPERTY_ACCESS_CONFIG_WRITE | storage;
    map.id_string = "native checkpoint fixture";
    assert(property_access_set_member(object, &map, &value) == S_OK);
}

static void test_property_resource_guards(void)
{
    test_world world;
    s_native_entity_checkpoint *checkpoint = NULL;
    entity *object;
    uint64_t epoch;
    ScriptVariant scalar = {.vt = VT_DECIMAL, .dblVal = 22.5};
    ScriptVariant pointer = {.vt = VT_PTR};
    world_initialize(&world);
    object = world.actors[0];
    assert(native_entity_checkpoint_capture(&checkpoint));
    epoch = entity_checkpoint_resource_epoch();
    property_write(&object->modeldata, &object->modeldata.speed.x, VT_DECIMAL, scalar,
        PROPERTY_ACCESS_CONFIG_BINARY64);
    property_write(object->defense, &object->defense[max_attack_types].factor, VT_DECIMAL, scalar,
        PROPERTY_ACCESS_CONFIG_BINARY64);
    property_write(object->offense, &object->offense[max_attack_types].factor, VT_DECIMAL, scalar,
        PROPERTY_ACCESS_CONFIG_BINARY64);
    property_write(object->drawmethod, &object->drawmethod->rotate, VT_DECIMAL, scalar,
        PROPERTY_ACCESS_CONFIG_NONE);
    pointer.ptrVal = object;
    property_write(object, &object->opponent, VT_PTR, pointer, PROPERTY_ACCESS_CONFIG_NONE);
    property_write(&object->binding, &object->binding.target, VT_PTR, pointer, PROPERTY_ACCESS_CONFIG_NONE);
    property_write(object->recursive_effect_collection,
        &object->recursive_effect_collection[0].owner, VT_PTR, pointer, PROPERTY_ACCESS_CONFIG_NONE);
    assert(entity_checkpoint_resource_epoch() == epoch);
    assert(native_entity_checkpoint_restore(checkpoint));
    assert_original(&world);
    property_write(&world.model, &world.model.speed.x, VT_DECIMAL, scalar,
        PROPERTY_ACCESS_CONFIG_BINARY64);
    assert(entity_checkpoint_resource_epoch() != epoch);
    assert(!native_entity_checkpoint_restore(checkpoint));
    native_entity_checkpoint_free(&checkpoint);
    assert(native_entity_checkpoint_capture(&checkpoint));
    epoch = entity_checkpoint_resource_epoch();
    pointer.ptrVal = world.alternate;
    property_write(object->drawmethod, &object->drawmethod->table, VT_PTR, pointer, PROPERTY_ACCESS_CONFIG_NONE);
    pointer.ptrVal = world.palette;
    property_write(object->drawmethod, &object->drawmethod->table, VT_PTR, pointer, PROPERTY_ACCESS_CONFIG_NONE);
    assert(entity_checkpoint_resource_epoch() != epoch);
    assert(!native_entity_checkpoint_restore(checkpoint));
    native_entity_checkpoint_free(&checkpoint);
    world_destroy(&world);
    ++contract_checks;
}

static void test_empty_world(void)
{
    s_native_entity_checkpoint *checkpoint = NULL;
    entity_pool_reset();
    ent_list = NULL;
    ent_list_size = ent_count = ent_max = ent_stack_size = 0;
    self = textbox = smartbomber = stalker = firstplayer = NULL;
    memset(&lasthit, 0, sizeof(lasthit));
    level = NULL;
    assert(native_entity_checkpoint_capture(&checkpoint));
    entity_attack_id_next = 99;
    assert(native_entity_checkpoint_restore(checkpoint));
    native_entity_checkpoint_free(&checkpoint);
    native_entity_checkpoint_free(&checkpoint);
    native_entity_checkpoint_discard(NULL);
    ++contract_checks;
}

int main(void)
{
    test_binary64_state_roundtrip();
    test_roundtrip_and_retained_plan();
    test_capture_and_prepare_allocation_failures();
    test_boundaries_and_capture_preservation();
    test_lifetime_and_resource_guards();
    test_inherited_palette_catalog();
    test_retained_collision_and_animation_catalogs();
    test_property_resource_guards();
    test_empty_world();
    printf("Native entity checkpoint tests passed (%u state contracts, %u capture allocation failures).\n",
        contract_checks, capture_failure_points);
    return 0;
}
