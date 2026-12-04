/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-03
 * Exercise the native world owner with real pool lifetimes and production
 * scrolling/background updates. Host services fail loudly if a continuation
 * attempts spawning or palette publication outside the fixed-world window.
 */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "openbor.h"
#include "native_world_checkpoint.h"
#include "native_world_checkpoint_fields.h"

#undef malloc
#undef calloc
#undef realloc
#undef free
#undef printf

/* Terminal epoch exhaustion stays private to this fixture. Ordinary tests use
 * only the real registry API; no production testing setters are introduced. */
#include "../engine/source/gamelib/entity_pool.c"

#define DECLARE_GLOBAL(type, name) type name;
NATIVE_WORLD_GLOBAL_FIELDS(DECLARE_GLOBAL)
#undef DECLARE_GLOBAL
#define DECLARE_ARRAY(type, name, count) type name[count];
NATIVE_WORLD_GLOBAL_ARRAY_FIELDS(DECLARE_ARRAY)
#undef DECLARE_ARRAY

s_level *level;
s_set_entry *levelsets;
s_player player[MAX_PLAYERS];
int num_difficulties, current_set, current_level, current_stage;
int current_spawn, current_palette;
e_screen_status screen_status;
entity *smartbomber, *textbox;
s_videomodes videomodes;
s_savedata savedata;
int panel_width, panel_height;
float musicfade[2];
char musicname[MAX_BUFFER_LEN];
u32 musicoffset;
int musicloop;
int pixelbytes[5] = {0, 1, 2, 3, 4};

static int idle = 1, fixture_enemy_present;
static entity enemy;
static unsigned checks, contract_checks, capture_failure_points, prepare_failure_points;
static long allocation_failure = -1;
static size_t allocation_calls, live_allocations;

#define CHECK(expression) do { ++checks; if(!(expression)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expression); abort(); \
} } while(0)

void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *pointer, size_t size);
void __real_free(void *pointer);

static int allocation_rejected(void)
{
    size_t call = allocation_calls++;
    return allocation_failure >= 0 && call == (size_t)allocation_failure;
}

void *__wrap_malloc(size_t size)
{
    void *result = allocation_rejected() ? NULL : __real_malloc(size);
    if(result) ++live_allocations;
    return result;
}

void *__wrap_calloc(size_t count, size_t size)
{
    void *result = allocation_rejected() ? NULL : __real_calloc(count, size);
    if(result) ++live_allocations;
    return result;
}

void *__wrap_realloc(void *pointer, size_t size)
{
    void *result;
    if(allocation_rejected()) return NULL;
    result = __real_realloc(pointer, size);
    if(result && !pointer) ++live_allocations;
    if(!size && pointer && !result) --live_allocations;
    return result;
}

void __wrap_free(void *pointer)
{
    if(pointer) { CHECK(live_allocations > 0); --live_allocations; }
    __real_free(pointer);
}

void *__wrap_checkAlloc(void *pointer, size_t size, const char *function,
    const char *file, int line)
{
    (void)size; (void)function; (void)file; (void)line;
    CHECK(pointer != NULL);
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
entity *findent(int types)
{
    return fixture_enemy_present && (types & TYPE_ENEMY) ? &enemy : NULL;
}
int count_ents(int types) { return findent(types) != NULL; }
entity *smartspawn(s_spawn_entry *entry) { (void)entry; CHECK(0); return NULL; }
void change_system_palette(int palette) { (void)palette; CHECK(0); }

#include "native_world_runtime.inc"

typedef struct test_world
{
    s_level stage, other;
    s_set_entry sets[2];
    entity actors[2];
    s_spawn_entry spawnpoints[1];
    s_textobj text[1];
    Varlist variables;
    char name[32];
} test_world;

typedef struct observation
{
#define OBSERVE_GLOBAL(type, name) type name;
    NATIVE_WORLD_GLOBAL_FIELDS(OBSERVE_GLOBAL)
#undef OBSERVE_GLOBAL
#define OBSERVE_ARRAY(type, name, count) type name[count];
    NATIVE_WORLD_GLOBAL_ARRAY_FIELDS(OBSERVE_ARRAY)
#undef OBSERVE_ARRAY
    s_level stage;
    e_screen_status screen;
    s_player players[MAX_PLAYERS];
} observation;

static void observe(observation *result)
{
    memset(result, 0, sizeof(*result));
#define COPY_GLOBAL(type, name) memcpy(&result->name, &name, sizeof(name));
    NATIVE_WORLD_GLOBAL_FIELDS(COPY_GLOBAL)
#undef COPY_GLOBAL
#define COPY_ARRAY(type, name, count) memcpy(result->name, name, sizeof(name));
    NATIVE_WORLD_GLOBAL_ARRAY_FIELDS(COPY_ARRAY)
#undef COPY_ARRAY
    result->stage = *level;
    result->screen = screen_status;
    memcpy(result->players, player, sizeof(player));
}

static void unchanged(const observation *expected)
{
    observation actual;
    observe(&actual);
    CHECK(memcmp(expected, &actual, sizeof(actual)) == 0);
}

static void world_initialize(test_world *world)
{
    int index;
    memset(world, 0, sizeof(*world));
#define CLEAR_GLOBAL(type, name) memset(&name, 0, sizeof(name));
    NATIVE_WORLD_GLOBAL_FIELDS(CLEAR_GLOBAL)
#undef CLEAR_GLOBAL
#define CLEAR_ARRAY(type, name, count) memset(name, 0, sizeof(name));
    NATIVE_WORLD_GLOBAL_ARRAY_FIELDS(CLEAR_ARRAY)
#undef CLEAR_ARRAY
    memset(player, 0, sizeof(player));
    memset(&videomodes, 0, sizeof(videomodes));
    memset(musicfade, 0, sizeof(musicfade));
    memset(musicname, 0, sizeof(musicname));
    musicoffset = 0; musicloop = 0;
    entity_pool_reset();
    entity_checkpoint_resources_changed();
    CHECK(entity_pool_reserve(4));
    level = &world->stage;
    levelsets = world->sets;
    num_difficulties = 2;
    current_set = 0; current_level = 3; current_stage = 4;
    current_spawn = current_palette = 0;
    screen_status = IN_SCREEN_NONE;
    smartbomber = textbox = NULL;
    fixture_enemy_present = 1;
    idle = 1;
    strcpy(world->name, "Retained stage");
    level->name = world->name;
    levelsets[0].maxplayers = 2;
    levelsets[1].maxplayers = MAX_PLAYERS;
    level->spawnpoints = world->spawnpoints;
    level->numspawns = 1;
    level->width = 1600;
    level->scrollspeed = 2.5f;
    level->scrolldir = SCROLL_RIGHT;
    level->settime = 30;
    level->counter_speed = 200;
    level->quaketime = 1000;
    level->gravity = -0.1f;
    level->maxfallspeed = 6.0f;
    level->maxtossspeed = 4.0f;
    level->pos = 100;
    level->bgspeed = 2.0f;
    level->vbgspeed = 0.5f;
    level->meta_tag = 77;
    videomodes.hRes = 320;
    videomodes.vRes = 240;
    panel_width = 1600; panel_height = 800;
    global_config.object_type = OBJECT_TYPE_GLOBAL_CONFIG;
    global_config.game_speed = 200;
    global_config.counter_speed = 200;
    global_config.command_time = 100;
    _time = 480; timeleft = 6000; go_time = 900; neon_time = 500;
    advancex = 100; advancey = 50;
    scrollmaxx = 1200; scrollmaxz = 500;
    traveltime = 480; texttime = 0;
    credits = 7; groupmin = 0; groupmax = 3;
    light.x = 128; light.y = 64;
    shadowalpha = 1; shadowopacity = 255;
    for(index = 0; index < MAX_PAL_SIZE; ++index) neontable[index] = (unsigned char)index;
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        snprintf(player[index].name, sizeof(player[index].name), "Player %d", index);
        player[index].score = (UINT64_C(1) << 41) + 300 + index;
        player[index].lives = 7 + index;
        player[index].credits = 9 + index;
        player[index].colourmap = index + 2;
        player[index].spawnhealth = 100 + index;
        player[index].spawnmp = 80 + index;
        player[index].hasplayed = 1;
        player[index].meta_tag = 23 + index;
        player[index].input.player_index = index;
        if(index < 2)
        {
            entity *actor = &world->actors[index];
            actor->pool_id = index;
            actor->unique_id = 100 + index;
            actor->exists = true;
            actor->object_type = OBJECT_TYPE_ENTITY;
            actor->playerindex = index;
            actor->position.x = 500 + index * 20;
            actor->position.z = 180 + index * 20;
            CHECK(entity_pool_set(index, actor));
            CHECK(entity_pool_begin_lifetime(index, actor, actor->unique_id));
            player[index].ent = actor;
            player[index].native_input_entity = actor;
        }
    }
}

static void world_destroy(test_world *world)
{
    (void)world;
    entity_checkpoint_resources_changed();
    entity_pool_reset();
    level = NULL; levelsets = NULL;
    memset(player, 0, sizeof(player));
}

static void advance_values(void)
{
    _time += UINT64_C(1) << 39;
    timeleft -= 51; go_time += 400;
    advancex += 15.25f; advancey -= 4.5f;
    native_world_scroll_phase = !native_world_scroll_phase;
    bgtravelled += 2.0f; vbgtravelled += 3.0f;
    credits += 3; nojoin = 1; reached[1] = true;
    screen_status |= IN_SCREEN_SHOW_GO_ARROW;
    level_completed = 1; level_completed_defeating_boss = 1;
    level->pos += 100; level->waiting = 1;
    level->advancetime += 19; level->quake += 8;
    level->quaketime += 60; level->gravity = -0.5f;
    level->bgspeed = -2.0f; level->force_finishlevel = 1;
    global_config.cheats = CHEAT_OPTIONS_IMPLACABLE_ACTIVE;
    neontable[129 * 4] ^= 0x7f;
    player[0].score += 123; --player[0].lives; --player[1].credits;
    player[0].spawnhealth += 50; player[1].spawnmp -= 20;
    player[1].colourmap += 1; player[0].joining = 1;
    player[0].weapnum = 6; player[1].status = 3;
    strcpy(player[0].name, "After checkpoint");
}

static void test_roundtrip_and_plans(void)
{
    test_world world;
    observation saved, advanced;
    s_native_world_checkpoint *checkpoint = NULL;
    s_native_world_checkpoint_restore *plan = NULL;
    size_t before;
    world_initialize(&world);
    _time = (UINT64_C(1) << 40) + 123;
    observe(&saved);
    CHECK(native_world_checkpoint_capture(&checkpoint));
    unchanged(&saved);
    advance_values();
    /* Input queues/masks belong to their input checkpoint, even though their
     * containing player object also owns the gameplay counters being restored. */
    player[0].keys = FLAG_ATTACK;
    player[0].command_input_count = 5;
    player[0].native_input_retaining = 1;
    observe(&advanced);
    CHECK(native_world_checkpoint_prepare(checkpoint, &plan));
    unchanged(&advanced);
    CHECK(native_world_checkpoint_validate(plan));
    CHECK(native_world_checkpoint_input_matches(plan, saved._time, level, current_set));
    CHECK(!native_world_checkpoint_input_matches(plan, saved._time + 1, level, current_set));
    CHECK(!native_world_checkpoint_input_matches(plan, saved._time, &world.other, current_set));
    CHECK(!native_world_checkpoint_input_matches(plan, saved._time, level, current_set + 1));
    native_world_checkpoint_free(&checkpoint);
    CHECK(!checkpoint && native_world_checkpoint_validate(plan));
    before = allocation_calls;
    allocation_failure = (long)allocation_calls;
    native_world_checkpoint_commit(&plan);
    allocation_failure = -1;
    CHECK(!plan && allocation_calls == before);
    saved.players[0].keys = FLAG_ATTACK;
    saved.players[0].command_input_count = 5;
    saved.players[0].native_input_retaining = 1;
    unchanged(&saved);
    CHECK(native_world_checkpoint_capture(&checkpoint));
    advance_values();
    CHECK(native_world_checkpoint_restore(checkpoint));
    unchanged(&saved);
    native_world_checkpoint_free(&checkpoint);
    world_destroy(&world);
    CHECK(live_allocations == 0);
    ++contract_checks;
}

static void test_allocation_failures(void)
{
    test_world world;
    observation live;
    s_native_world_checkpoint *checkpoint = NULL, *original;
    s_native_world_checkpoint_restore *plan = NULL, *original_plan;
    size_t count, index, baseline;
    world_initialize(&world);
    allocation_calls = 0;
    CHECK(native_world_checkpoint_capture(&checkpoint));
    count = allocation_calls;
    CHECK(count > 0);
    original = checkpoint;
    advance_values(); observe(&live);
    baseline = live_allocations;
    for(index = 0; index < count; ++index)
    {
        allocation_calls = 0; allocation_failure = (long)index;
        CHECK(!native_world_checkpoint_capture(&checkpoint));
        allocation_failure = -1;
        CHECK(checkpoint == original && live_allocations == baseline);
        unchanged(&live); ++capture_failure_points;
    }
    allocation_calls = 0;
    CHECK(native_world_checkpoint_prepare(checkpoint, &plan));
    count = allocation_calls;
    CHECK(count > 0);
    original_plan = plan;
    baseline = live_allocations;
    for(index = 0; index < count; ++index)
    {
        allocation_calls = 0; allocation_failure = (long)index;
        CHECK(!native_world_checkpoint_prepare(checkpoint, &plan));
        allocation_failure = -1;
        CHECK(plan == original_plan && live_allocations == baseline);
        unchanged(&live); ++prepare_failure_points;
    }
    CHECK(native_world_checkpoint_validate(plan));
    native_world_checkpoint_discard(&plan);
    native_world_checkpoint_free(&checkpoint);
    world_destroy(&world);
    CHECK(live_allocations == 0);
    ++contract_checks;
}

static void test_fixed_owner_guards(void)
{
    test_world world;
    observation live;
    s_native_world_checkpoint *checkpoint = NULL, *original;
    s_native_world_checkpoint_restore *plan = NULL, *original_plan;
    world_initialize(&world);
    CHECK(native_world_checkpoint_capture(&checkpoint));
    CHECK(native_world_checkpoint_prepare(checkpoint, &plan));
    original = checkpoint; original_plan = plan;
    advance_values();

#define REJECT_CHANGE(change, undo) do { \
    change; observe(&live); \
    CHECK(!native_world_checkpoint_restore(checkpoint)); \
    CHECK(!native_world_checkpoint_validate(plan)); \
    CHECK(!native_world_checkpoint_prepare(checkpoint, &plan)); \
    CHECK(plan == original_plan && checkpoint == original); \
    unchanged(&live); undo; ++contract_checks; \
} while(0)
    REJECT_CHANGE(screen_status |= IN_SCREEN_MENU, screen_status &= ~IN_SCREEN_MENU);
    REJECT_CHANGE(current_spawn++, current_spawn--);
    REJECT_CHANGE(current_palette++, current_palette--);
    REJECT_CHANGE(current_set++, current_set--);
    REJECT_CHANGE(current_level++, current_level--);
    REJECT_CHANGE(current_stage++, current_stage--);
    REJECT_CHANGE(num_difficulties++, num_difficulties--);
    REJECT_CHANGE(world.sets[0].maxplayers++, world.sets[0].maxplayers--);
    REJECT_CHANGE(world.stage.numspawns++, world.stage.numspawns--);
    REJECT_CHANGE(world.stage.spawnpoints = NULL, world.stage.spawnpoints = world.spawnpoints);
    REJECT_CHANGE(world.stage.meta_data = (s_meta_data *)(uintptr_t)1,
        world.stage.meta_data = NULL);
    REJECT_CHANGE(world.stage.meshmaps = (s_meshmap_store *)(uintptr_t)1,
        world.stage.meshmaps = NULL);
    REJECT_CHANGE(player[0].meta_data = (s_meta_data *)(uintptr_t)1,
        player[0].meta_data = NULL);
    REJECT_CHANGE(player[0].ent = (entity *)(uintptr_t)1,
        player[0].ent = &world.actors[0]);
    REJECT_CHANGE(player[0].ent = &world.actors[1], player[0].ent = &world.actors[0]);
    REJECT_CHANGE(player[0].input.player_index++, player[0].input.player_index--);
    REJECT_CHANGE(level = &world.other, level = &world.stage);
#undef REJECT_CHANGE
    observe(&live);
    idle = 0;
    CHECK(!native_world_checkpoint_capture(&checkpoint));
    CHECK(checkpoint == original);
    CHECK(!native_world_checkpoint_validate(plan));
    CHECK(!native_world_checkpoint_restore(checkpoint));
    unchanged(&live);
    idle = 1;
    CHECK(native_world_checkpoint_validate(plan));
    levelsets = (s_set_entry *)(uintptr_t)1;
    CHECK(!native_world_checkpoint_restore(checkpoint));
    CHECK(!native_world_checkpoint_validate(plan));
    levelsets = world.sets;
    native_world_checkpoint_discard(&plan);
    native_world_checkpoint_free(&checkpoint);
    world_destroy(&world);
    CHECK(live_allocations == 0);
    ++contract_checks;
}

static void test_capture_rejections(void)
{
    test_world world;
    observation live;
    s_native_world_checkpoint *checkpoint = NULL, *original;
    world_initialize(&world);
    CHECK(native_world_checkpoint_capture(&checkpoint));
    original = checkpoint;
#define CAPTURE_REJECT(change, undo) do { \
    change; observe(&live); \
    CHECK(!native_world_checkpoint_capture(&checkpoint)); \
    CHECK(checkpoint == original); unchanged(&live); \
    undo; ++contract_checks; \
} while(0)
    CAPTURE_REJECT(world.stage.meta_data = (s_meta_data *)(uintptr_t)1,
        world.stage.meta_data = NULL);
    CAPTURE_REJECT(world.stage.meshmaps = (s_meshmap_store *)(uintptr_t)1,
        world.stage.meshmaps = NULL);
    CAPTURE_REJECT(player[1].meta_data = (s_meta_data *)(uintptr_t)1,
        player[1].meta_data = NULL);
    CAPTURE_REJECT(player[0].ent = (entity *)(uintptr_t)1,
        player[0].ent = &world.actors[0]);
    CAPTURE_REJECT(world.stage.numspawns = -1, world.stage.numspawns = 1);
    CAPTURE_REJECT(world.sets[0].maxplayers = MAX_PLAYERS + 1,
        world.sets[0].maxplayers = 2);
    world.stage.textobjs = world.text;
    world.stage.numtextobjs = 1;
    world.text[0].text = "Unsupported text";
    observe(&live);
    CHECK(!native_world_checkpoint_capture(&checkpoint));
    CHECK(checkpoint == original); unchanged(&live);
    world.text[0].text = NULL;
    world.text[0].time = 1;
    CHECK(!native_world_checkpoint_capture(&checkpoint));
    world.text[0].time = 0;
    world.text[0].meta_data = (s_meta_data *)(uintptr_t)1;
    CHECK(!native_world_checkpoint_capture(&checkpoint));
    world.text[0].meta_data = NULL;
#undef CAPTURE_REJECT
    native_world_checkpoint_free(&checkpoint);
    world_destroy(&world);
    CHECK(live_allocations == 0);
    ++contract_checks;
}

static void test_script_owner_and_empty_text(void)
{
    test_world world;
    s_native_world_checkpoint *checkpoint = NULL, *original;
    s_native_world_checkpoint_restore *plan = NULL, *original_plan;
    observation live;
    world_initialize(&world);
    world.stage.textobjs = world.text;
    world.stage.numtextobjs = 1;
    world.variables.magic = varlist_magic;
    world.variables.checkpoint_lifetime = 55;
    world.stage.update_script.magic = script_magic;
    world.stage.update_script.varlist = &world.variables;
    CHECK(native_world_checkpoint_capture(&checkpoint));
    CHECK(native_world_checkpoint_prepare(checkpoint, &plan));
    original = checkpoint; original_plan = plan;
    advance_values(); observe(&live);
    ++world.variables.checkpoint_lifetime;
    CHECK(!native_world_checkpoint_validate(plan));
    CHECK(!native_world_checkpoint_restore(checkpoint));
    CHECK(!native_world_checkpoint_prepare(checkpoint, &plan));
    CHECK(checkpoint == original && plan == original_plan);
    CHECK(world.variables.checkpoint_lifetime == 56);
    unchanged(&live);
    native_world_checkpoint_discard(&plan);
    native_world_checkpoint_free(&checkpoint);
    CHECK(native_world_checkpoint_capture(&checkpoint));
    CHECK(native_world_checkpoint_prepare(checkpoint, &plan));
    original = checkpoint;
    world.variables.checkpoint_lifetime = 0;
    CHECK(!native_world_checkpoint_capture(&checkpoint));
    CHECK(checkpoint == original && !native_world_checkpoint_validate(plan));
    native_world_checkpoint_discard(&plan);
    native_world_checkpoint_free(&checkpoint);
    world.variables.checkpoint_lifetime = 57;
    CHECK(native_world_checkpoint_capture(&checkpoint));
    CHECK(native_world_checkpoint_prepare(checkpoint, &plan));
    world.stage.update_script.varlist = NULL;
    observe(&live);
    CHECK(!native_world_checkpoint_validate(plan));
    CHECK(!native_world_checkpoint_restore(checkpoint));
    unchanged(&live);
    native_world_checkpoint_discard(&plan);
    native_world_checkpoint_free(&checkpoint);
    world_destroy(&world);
    CHECK(live_allocations == 0);
    ++contract_checks;
}

static void test_lifetimes_and_teardown(void)
{
    test_world world;
    observation live;
    s_native_world_checkpoint *checkpoint = NULL;
    s_native_world_checkpoint_restore *plan = NULL;
    s_level *allocated;
    world_initialize(&world);
    CHECK(native_world_checkpoint_capture(&checkpoint));
    CHECK(native_world_checkpoint_prepare(checkpoint, &plan));
    advance_values(); observe(&live);
    CHECK(entity_pool_begin_lifetime(0, &world.actors[0], world.actors[0].unique_id));
    CHECK(!native_world_checkpoint_validate(plan));
    CHECK(!native_world_checkpoint_restore(checkpoint));
    unchanged(&live);
    native_world_checkpoint_discard(&plan);
    native_world_checkpoint_free(&checkpoint);
    CHECK(native_world_checkpoint_capture(&checkpoint));
    CHECK(native_world_checkpoint_prepare(checkpoint, &plan));
    entity_pool_end_lifetime(0, &world.actors[0]);
    CHECK(!native_world_checkpoint_validate(plan));
    CHECK(!native_world_checkpoint_restore(checkpoint));
    unchanged(&live);
    native_world_checkpoint_discard(&plan);
    native_world_checkpoint_free(&checkpoint);
    CHECK(entity_pool_begin_lifetime(0, &world.actors[0], world.actors[0].unique_id));

    allocated = malloc(sizeof(*allocated));
    CHECK(allocated != NULL);
    *allocated = world.stage;
    level = allocated;
    CHECK(native_world_checkpoint_capture(&checkpoint));
    CHECK(native_world_checkpoint_prepare(checkpoint, &plan));
    entity_checkpoint_resources_changed();
    free(allocated);
    /* Keep the dead address visible: validation must reject the resource
     * generation before reading any retained level pointer or script owner. */
    CHECK(!native_world_checkpoint_validate(plan));
    CHECK(!native_world_checkpoint_restore(checkpoint));
    CHECK(!native_world_checkpoint_prepare(checkpoint, &plan));
    level = NULL;
    entity_pool_reset();
    native_world_checkpoint_free(&checkpoint);
    native_world_checkpoint_discard(&plan);
    CHECK(!checkpoint && !plan);
    world_destroy(&world);
    CHECK(live_allocations == 0);
    ++contract_checks;
}

/*
 * Function: test_binary64_world_roundtrip
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Ensure that native world snapshots use eight-byte scroll and physics values,
 * including precision that a float checkpoint image would silently discard.
 */
static void test_binary64_world_roundtrip(void)
{
    static const uint64_t representations[] =
    {
        UINT64_C(0x4170000002000000), UINT64_C(0x4170000004000000),
        UINT64_C(0x3fb999999999999a), UINT64_C(0x0000000000000001),
        UINT64_C(0x8000000000000000), UINT64_C(0x4170000006000000),
        UINT64_C(0x4170000008000000), UINT64_C(0x417000000a000000),
        UINT64_C(0x417000000c000000), UINT64_C(0x3ff0000000000001),
        UINT64_C(0x3ff0000000000002), UINT64_C(0xbfb999999999999a),
        UINT64_C(0xc014000000000001), UINT64_C(0x4014000000000001),
        UINT64_C(0x3fd0000000000001)
    };
    test_world world;
    s_native_world_checkpoint *checkpoint = NULL;
    size_t index;

    world_initialize(&world);
    void *fields[] =
    {
        &advancex, &advancey, &scrolldx, &scrolldy,
        &scrollminx, &scrollmaxx, &scrollminz, &scrollmaxz,
        &blockade, &bgtravelled, &vbgtravelled, &level->gravity,
        &level->maxfallspeed, &level->maxtossspeed, &level->scrollspeed
    };
    CHECK(sizeof(fields) / sizeof(fields[0]) ==
        sizeof(representations) / sizeof(representations[0]));

    /* Copy exact encodings so signed zero and subnormals remain observable. */
    for(index = 0; index < sizeof(fields) / sizeof(fields[0]); ++index)
    {
        memcpy(fields[index], &representations[index], sizeof(representations[index]));
    }
    CHECK(native_world_checkpoint_capture(&checkpoint));
    for(index = 0; index < sizeof(fields) / sizeof(fields[0]); ++index)
    {
        memset(fields[index], 0, sizeof(representations[index]));
    }
    CHECK(native_world_checkpoint_restore(checkpoint));
    for(index = 0; index < sizeof(fields) / sizeof(fields[0]); ++index)
    {
        CHECK(memcmp(fields[index], &representations[index],
            sizeof(representations[index])) == 0);
    }
    native_world_checkpoint_free(&checkpoint);
    world_destroy(&world);
    CHECK(live_allocations == 0);
    ++contract_checks;
}

static void continue_scrolling(void)
{
    ++_time;
    update_scroller();
    update_scrolled_bg();
    player[0].score += 3;
    --timeleft;
}

static void test_native_scrolling_continuation(int direction, int waiting, int frozen)
{
    test_world world;
    observation expected[3], start;
    s_native_world_checkpoint *checkpoint = NULL;
    int step;
    world_initialize(&world);
    level->scrolldir = direction;
    level->rocking = 3;
    level->quake = 32;
    level->quaketime = _time + 1;
    level->waiting = waiting;
    if(waiting) fixture_enemy_present = 0;
    if(frozen) smartbomber = &world.actors[0];
    native_world_scroll_phase = 1;
    neon_time = _time + 1;
    observe(&start);
    CHECK(native_world_checkpoint_capture(&checkpoint));
    for(step = 0; step < 3; ++step)
    {
        continue_scrolling();
        observe(&expected[step]);
    }
    CHECK(_time == start._time + 3);
    if(frozen)
    {
        CHECK(texttime == start.texttime + 3);
        CHECK(advancey == start.advancey && bgtravelled == start.bgtravelled);
    }
    else
    {
        CHECK(bgtravelled != start.bgtravelled);
        CHECK(memcmp(neontable, start.neontable, sizeof(neontable)) != 0);
        if(direction == SCROLL_UP)
        {
            CHECK(advancey == start.advancey + 2);
            CHECK(native_world_scroll_phase != start.native_world_scroll_phase);
        }
        else CHECK(advancex > start.advancex);
    }
    if(waiting)
    {
        CHECK(!level->waiting);
        CHECK(timeleft == level->settime * global_config.counter_speed - 3);
        CHECK(go_time == start._time + 1 + 3 * global_config.game_speed);
    }
    CHECK(native_world_checkpoint_restore(checkpoint));
    unchanged(&start);
    for(step = 0; step < 3; ++step)
    {
        continue_scrolling();
        unchanged(&expected[step]);
    }
    CHECK(current_spawn == 0 && current_palette == 0);
    CHECK(!musicname[0] && musicfade[0] == 0 && musicfade[1] == 0);
    native_world_checkpoint_free(&checkpoint);
    smartbomber = NULL;
    world_destroy(&world);
    CHECK(live_allocations == 0);
    ++contract_checks;
}

static void test_terminal_epochs(int population)
{
    test_world world;
    s_native_world_checkpoint *checkpoint = NULL, *original;
    s_native_world_checkpoint_restore *plan = NULL;
    observation live;
    world_initialize(&world);
    CHECK(native_world_checkpoint_capture(&checkpoint));
    original = checkpoint;
    CHECK(native_world_checkpoint_prepare(checkpoint, &plan));
    advance_values(); observe(&live);
    if(population) entity_pool_population_epoch = 0;
    else entity_resource_epoch = 0;
    CHECK(!native_world_checkpoint_capture(&checkpoint));
    CHECK(!native_world_checkpoint_validate(plan));
    CHECK(!native_world_checkpoint_restore(checkpoint));
    CHECK(checkpoint == original); unchanged(&live);
    native_world_checkpoint_free(&checkpoint);
    native_world_checkpoint_discard(&plan);
    world_destroy(&world);
    CHECK(population ? !entity_pool_checkpoint_epoch() : !entity_checkpoint_resource_epoch());
    CHECK(live_allocations == 0);
    ++contract_checks;
}

int main(int argc, char **argv)
{
    if(argc == 2)
    {
        CHECK(!strcmp(argv[1], "population_exhaustion") || !strcmp(argv[1], "resource_exhaustion"));
        test_terminal_epochs(!strcmp(argv[1], "population_exhaustion"));
        printf("Native world checkpoint %s passed (%u checks).\n", argv[1], checks);
        return 0;
    }
    CHECK(argc == 1);
    test_roundtrip_and_plans();
    test_binary64_world_roundtrip();
    test_allocation_failures();
    test_fixed_owner_guards();
    test_capture_rejections();
    test_script_owner_and_empty_text();
    test_lifetimes_and_teardown();
    test_native_scrolling_continuation(SCROLL_UP, 0, 0);
    test_native_scrolling_continuation(SCROLL_RIGHT, 0, 0);
    test_native_scrolling_continuation(SCROLL_RIGHT, 1, 0);
    test_native_scrolling_continuation(SCROLL_RIGHT, 0, 1);
    native_world_checkpoint_free(NULL);
    native_world_checkpoint_discard(NULL);
    CHECK(!native_world_checkpoint_validate(NULL));
    CHECK(!native_world_checkpoint_input_matches(NULL, 0, NULL, 0));
    printf("Native world checkpoint tests passed (%u checks, %u state contracts, %u capture / %u prepare allocation failures).\n",
        checks, contract_checks, capture_failure_points, prepare_failure_points);
    return 0;
}
