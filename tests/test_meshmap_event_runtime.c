/* Engine dispatch and handler ownership tests. Numerical events, stable pool
 * lookup, movement resolution and variant values are production code. Only
 * the script compiler/executor is replaced with observable creator actions. */
#include "openbor.h"
#include "meshmap_events_runtime.h"
#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef malloc
#undef calloc
#undef realloc
#undef free
#undef printf

/*
 * Damon V. Caskey - 2026-12-02
 * Numeric faults terminate the engine before an unsafe operation. Preserve
 * that boundary in this standalone host: print the production diagnostic and
 * abort, so an unexpected fault cannot be mistaken for an ordinary API error.
 */
void borShutdown(int status, const char *format, ...)
{
    va_list arguments;
    (void)status;
    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);
    abort();
}

s_level *level;
entity *self;
uint64_t _time = 1;
s_global_config global_config = {.game_speed = 100};
static s_level stage;
static entity actors[4];
static uint64_t next_unique = 100;
static unsigned live_scripts, script_inits, script_clears, checks;
static uint32_t compile_target;

#define CHECK(value) do { ++checks; if(!(value)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #value); exit(1); } } while(0)

typedef struct fixture_local
{
    char name[40];
    ScriptVariant value;
} fixture_local;

typedef struct fixture_script
{
    Varlist base;
    char path[96];
    unsigned local_count, executing;
    fixture_local locals[48];
} fixture_script;

typedef struct event_record
{
    char path[96];
    entity *subject;
    ScriptVariant subject_value;
    s_meshmap_event event;
    e_meshmap_bank_type bank;
    uint64_t entity_type;
    int64_t playerindex;
} event_record;

static event_record records[256];
static size_t record_count;

void *checkAlloc(void *pointer, size_t size, const char *function, const char *file, int line)
{
    (void)size; (void)function; (void)file; (void)line;
    CHECK(pointer != NULL);
    return pointer;
}

void Script_Init(Script *script, char *name, char *comment, int first)
{
    fixture_script *fixture = calloc(1, sizeof(*fixture));
    (void)name; (void)first;
    CHECK(fixture);
    memset(script, 0, sizeof(*script));
    script->varlist = &fixture->base;
    script->pinterpreter = calloc(1, sizeof(*script->pinterpreter));
    CHECK(script->pinterpreter);
    script->pinterpreter->pClearEntry = (Instruction **)(uintptr_t)1;
    snprintf(fixture->path, sizeof(fixture->path), "%s", comment);
    ++live_scripts; ++script_inits;
}

int load_script(Script *script, char *path)
{
    fixture_script *fixture = (fixture_script *)script->varlist;
    CHECK(!strcmp(fixture->path, path));
    return strcmp(path, "missing") != 0;
}

int Script_Compile(Script *script)
{
    fixture_script *fixture = (fixture_script *)script->varlist;
    if(!strcmp(fixture->path, "badcompile")) return 0;
    if(!strcmp(fixture->path, "compile-replace"))
    {
        CHECK(meshmap_remove(level->meshmaps, compile_target));
        CHECK(meshmap_create(level->meshmaps, compile_target));
    }
    script->initialized = 1;
    return 1;
}

void Script_Clear(Script *script, int localclear)
{
    fixture_script *fixture = (fixture_script *)script->varlist;
    unsigned i;
    (void)localclear;
    CHECK(fixture && !fixture->executing);
    CHECK(!script->pinterpreter || !script->pinterpreter->pClearEntry);
    for(i = 0; i < fixture->local_count; ++i)
    {
        CHECK(fixture->locals[i].value.vt == VT_EMPTY);
        ScriptVariant_Clear(&fixture->locals[i].value);
    }
    free(fixture);
    free(script->pinterpreter);
    memset(script, 0, sizeof(*script));
    CHECK(live_scripts > 0);
    --live_scripts; ++script_clears;
}

int Varlist_SetByName(Varlist *list, char *name, ScriptVariant *value)
{
    fixture_script *fixture = (fixture_script *)list;
    unsigned i;
    for(i = 0; i < fixture->local_count; ++i)
        if(!strcmp(fixture->locals[i].name, name)) break;
    CHECK(i < sizeof(fixture->locals) / sizeof(fixture->locals[0]));
    if(i == fixture->local_count)
    {
        ++fixture->local_count;
        snprintf(fixture->locals[i].name, sizeof(fixture->locals[i].name), "%s", name);
        ScriptVariant_Init(&fixture->locals[i].value);
    }
    ScriptVariant_Copy(&fixture->locals[i].value, value);
    return 1;
}

static const ScriptVariant *get_local(fixture_script *fixture, const char *name)
{
    unsigned i;
    for(i = 0; i < fixture->local_count; ++i)
        if(!strcmp(fixture->locals[i].name, name)) return &fixture->locals[i].value;
    CHECK(0);
    return NULL;
}

static uint64_t unsigned_local(fixture_script *fixture, const char *name)
{
    const ScriptVariant *value = get_local(fixture, name);
    CHECK(value->vt == VT_UINTEGER64);
    return value->ullVal;
}

static int64_t integer_local(fixture_script *fixture, const char *name)
{
    const ScriptVariant *value = get_local(fixture, name);
    CHECK(value->vt == VT_INTEGER64);
    return value->llVal;
}

static double decimal_local(fixture_script *fixture, const char *name)
{
    const ScriptVariant *value = get_local(fixture, name);
    CHECK(value->vt == VT_DECIMAL);
    return value->dblVal;
}

int Script_Execute(Script *script)
{
    fixture_script *fixture = (fixture_script *)script->varlist;
    event_record *record;
    const ScriptVariant *subject = get_local(fixture, "self");
    CHECK(script->initialized && !fixture->executing && record_count < 256);
    ++fixture->executing;
    record = &records[record_count++];
    memset(record, 0, sizeof(*record));
    snprintf(record->path, sizeof(record->path), "%s", fixture->path);
    CHECK(subject->vt == VT_PTR || subject->vt == VT_EMPTY);
    record->subject = subject->vt == VT_PTR ? subject->ptrVal : NULL;
    ScriptVariant_Copy(&record->subject_value, (ScriptVariant *)subject);
    CHECK(self == record->subject);
    if(record->subject && record->subject->exists)
    {
        CHECK(ScriptVariant_IsEntityReference(subject));
        CHECK(ScriptVariant_IsCheckpointSafeReference(subject));
    }
    else
    {
        CHECK(!ScriptVariant_IsEntityReference(subject));
        if(record->subject) CHECK(!ScriptVariant_IsCheckpointSafeReference(subject));
    }
    CHECK(get_local(fixture, "collection")->ptrVal == level->meshmaps);
    record->event.kind = integer_local(fixture, "event");
    record->event.reason = integer_local(fixture, "reason");
    record->event.depth = (unsigned)integer_local(fixture, "scope");
    record->bank = (e_meshmap_bank_type)integer_local(fixture, "bank");
    record->event.id = (uint32_t)unsigned_local(fixture, "id");
    record->event.generation = unsigned_local(fixture, "generation");
    record->event.entity.pool_id = unsigned_local(fixture, "pool_id");
    record->event.entity.unique_id = unsigned_local(fixture, "unique_id");
    record->entity_type = unsigned_local(fixture, "entity_type");
    record->playerindex = integer_local(fixture, "playerindex");
    record->event.occupants_before = (size_t)unsigned_local(fixture, "occupants_before");
    record->event.occupants_after = (size_t)unsigned_local(fixture, "occupants_after");
    record->event.entity.position = (s_meshmap_vec3){decimal_local(fixture, "x"),
        decimal_local(fixture, "y"), decimal_local(fixture, "z")};
    record->event.axis = integer_local(fixture, "axis");
    record->event.contact_kind = integer_local(fixture, "contact_kind");
    record->event.contact = (s_meshmap_vec3){decimal_local(fixture, "contact_x"),
        decimal_local(fixture, "contact_y"), decimal_local(fixture, "contact_z")};
    record->event.normal = (s_meshmap_vec3){decimal_local(fixture, "normal_x"),
        decimal_local(fixture, "normal_y"), decimal_local(fixture, "normal_z")};
    record->event.requested = (s_meshmap_vec3){decimal_local(fixture, "requested_x"),
        decimal_local(fixture, "requested_y"), decimal_local(fixture, "requested_z")};
    record->event.accepted = (s_meshmap_vec3){decimal_local(fixture, "accepted_x"),
        decimal_local(fixture, "accepted_y"), decimal_local(fixture, "accepted_z")};
    record->event.boundary = (int)integer_local(fixture, "boundary");
    record->event.walkable = (int)integer_local(fixture, "walkable");
    record->event.fraction = decimal_local(fixture, "fraction");

    if(!strcmp(fixture->path, "remove-self"))
        CHECK(meshmap_remove(level->meshmaps, record->event.id));
    else if(!strcmp(fixture->path, "remove-room"))
        CHECK(meshmap_bank_remove(level->meshmaps, MESHMAP_EVENT_SCOPE_ROOM, record->event.id));
    else if(!strcmp(fixture->path, "discard-level"))
    {
        meshmap_events_runtime_discard(level->meshmaps);
        meshmap_store_free(level->meshmaps);
        level->meshmaps = NULL;
    }
    else if(!strcmp(fixture->path, "recursive-update"))
        meshmap_events_runtime_update();
    else if(!strcmp(fixture->path, "replace-self-handler"))
    {
        char error[256];
        CHECK(meshmap_events_script_set(level->meshmaps, 4, record->event.id,
            MESHMAP_EVENT_ENTER, "replacement-handler", error, sizeof(error)));
    }
    --fixture->executing;
    return 1;
}

static void scene(void)
{
    if(level && level->meshmaps)
    {
        meshmap_events_runtime_discard(level->meshmaps);
        meshmap_store_free(level->meshmaps);
    }
    CHECK(live_scripts == 0);
    entity_pool_reset();
    memset(&stage, 0, sizeof(stage));
    memset(actors, 0, sizeof(actors));
    stage.meshmaps = meshmap_store_create();
    CHECK(stage.meshmaps && entity_pool_reserve(300));
    level = &stage;
    self = NULL;
    record_count = 0;
}

static entity *actor(unsigned fixture_index, uint64_t pool_id, simulation_real_t x, simulation_real_t y, simulation_real_t z)
{
    entity *e = &actors[fixture_index];
    memset(e, 0, sizeof(*e));
    meshmap_entity_initialize(e);
    e->pool_id = pool_id;
    e->unique_id = ++next_unique;
    e->exists = 1;
    e->position = (s_axis_principal_real){x, y, z};
    e->modeldata.size.x = 2;
    e->modeldata.size.y = 4;
    e->meshmap.max_step_height = 0;
    e->playerindex = -1;
    e->base = MESHMAP_ENTITY_VOID_BASE;
    CHECK(entity_pool_set(pool_id, e));
    CHECK(entity_pool_begin_lifetime(pool_id, e, e->unique_id));
    return e;
}

static s_meshmap *map(uint32_t id)
{
    s_meshmap *result = meshmap_create(level->meshmaps, id);
    CHECK(result);
    return result;
}

static void set_handler(unsigned depth, uint32_t id, unsigned kind, const char *path)
{
    char error[256];
    CHECK(meshmap_events_script_set(level->meshmaps, depth, id, kind, path, error, sizeof(error)));
    CHECK(!strcmp(meshmap_events_script_get(level->meshmaps, depth, id, kind), path ? path : ""));
}

static s_meshmap_gate bounds(void)
{
    s_meshmap_gate gate = {1, MESHMAP_GATE_POSITION, {{-10, -10, -10}, {10, 10, 10}}};
    return gate;
}

static s_meshmap *wall(uint32_t id)
{
    s_meshmap *result = map(id);
    s_meshmap_config config;
    const uint16_t samples[] = {1, 1, 1, 1};
    meshmap_config_default(&config);
    config.axis = MESHMAP_AXIS_X;
    config.side = MESHMAP_SIDE_POSITIVE;
    config.origin = (s_meshmap_vec3){0, 20, -10};
    config.spacing_u = config.spacing_v = 20;
    config.min_height = config.max_height = 5;
    CHECK(meshmap_configure(result, &config));
    CHECK(meshmap_set_geometry(result, 2, 2, samples, "wall"));
    return result;
}

static void test_hierarchy_and_identity(void)
{
    static const e_meshmap_bank_type expected_banks[] = {
        MESHMAP_BANK_LEVEL, MESHMAP_BANK_AREA, MESHMAP_BANK_SECTOR,
        MESHMAP_BANK_ROOM, MESHMAP_BANK_MESH
    };
    unsigned depth;
    s_meshmap_gate gate = bounds();
    entity *e;
    scene(); map(0); e = actor(0, 149, 0, 0, 0);
    e->modeldata.type = TYPE_PLAYER; e->playerindex = 2;
    for(depth = 0; depth < 5; ++depth)
    {
        if(depth == 4) CHECK(meshmap_set_gate(meshmap_get(level->meshmaps, 0), &gate));
        else CHECK(meshmap_bank_set_gate(meshmap_bank_get(level->meshmaps, depth, 0, 0), &gate));
        set_handler(depth, 0, MESHMAP_EVENT_ENTER, "enter");
        set_handler(depth, 0, MESHMAP_EVENT_EXIT, "exit");
    }
    meshmap_events_runtime_update();
    CHECK(record_count == 5);
    for(depth = 0; depth < 5; ++depth)
    {
        unsigned native_depth = 99;
        CHECK(records[depth].event.depth == depth && records[depth].subject == e);
        CHECK(records[depth].bank == expected_banks[depth]);
        CHECK(meshmap_bank_depth_from_type(records[depth].bank, &native_depth));
        CHECK(native_depth == depth);
        if(native_depth < 4)
        {
            s_meshmap_bank *owner;
            owner = meshmap_bank_get(level->meshmaps, native_depth, records[depth].event.id, 0);
            CHECK(owner && owner->generation == records[depth].event.generation);
        }
        else
        {
            s_meshmap *owner = meshmap_get(level->meshmaps, records[depth].event.id);
            CHECK(owner && owner->generation == records[depth].event.generation);
        }
        CHECK(records[depth].event.entity.pool_id == 149 && records[depth].event.entity.unique_id == e->unique_id);
        CHECK(records[depth].entity_type == TYPE_PLAYER && records[depth].playerindex == 2);
        CHECK(records[depth].event.occupants_before == 0 && records[depth].event.occupants_after == 1);
    }
    meshmap_events_runtime_update(); CHECK(record_count == 5);
    e->position.x = 20;
    meshmap_events_runtime_refresh(e, MESHMAP_EVENT_REASON_TELEPORT);
    meshmap_events_runtime_update();
    CHECK(record_count == 10);
    for(depth = 0; depth < 5; ++depth)
    {
        CHECK(records[5 + depth].event.depth == 4 - depth);
        CHECK(records[5 + depth].bank == expected_banks[4 - depth]);
        CHECK(records[5 + depth].event.reason == MESHMAP_EVENT_REASON_TELEPORT);
        CHECK(records[5 + depth].event.occupants_after == 0);
    }
}

/*
 * Damon V. Caskey
 * 2026-12-03
 * Crossing a narrow event bank at a large world coordinate must interpolate
 * its event along the same binary64 path that native movement commits.
 */
static void test_binary64_subpixel_event_path(void)
{
    const simulation_real_t world_origin = 0x1p24;
    const simulation_real_t entry_move = 0.25;
    const simulation_real_t exit_move = 0.5;
    s_meshmap_gate gate = {1, MESHMAP_GATE_POSITION,
        {{world_origin + 0.25, -10.0, -10.0},
         {world_origin + 0.75, 10.0, 10.0}}};
    simulation_real_t move_x, move_z;
    entity *subject;

    /* Observe a narrow bank without physical collision. A binary32 endpoint
     * would round outside it, losing both the crossing and its stored value. */
    scene();
    CHECK(meshmap_set_gate(map(0), &gate));
    subject = actor(0, 0, world_origin + 0.125, 0.0, 0.0);
    subject->meshmap.enabled = 0;
    set_handler(4, 0, MESHMAP_EVENT_ENTER, "binary64-enter");
    set_handler(4, 0, MESHMAP_EVENT_EXIT, "binary64-exit");
    meshmap_events_runtime_update();
    CHECK(record_count == 0);

    /* Complete the engine's accepted move before dispatching the callback. */
    move_x = entry_move;
    move_z = 0.0;
    meshmap_events_runtime_move(subject, &move_x, &move_z);
    subject->position.x += move_x;
    subject->position.z += move_z;
    meshmap_events_runtime_update();
    CHECK(record_count == 1);
    CHECK(records[0].event.kind == MESHMAP_EVENT_ENTER);
    CHECK(records[0].event.reason == MESHMAP_EVENT_REASON_MOVE);
    CHECK(subject->position.x == world_origin + 0.375);
    CHECK(records[0].event.entity.position.x == gate.bounds.min.x);
    CHECK(records[0].event.fraction == 0.5);
    CHECK(meshmap_event_watch_contains(meshmap_get(level->meshmaps, 0)->event_watch,
        subject->pool_id));

    /* Leaving the same bank must retain the distinct fractional destination. */
    move_x = exit_move;
    move_z = 0.0;
    meshmap_events_runtime_move(subject, &move_x, &move_z);
    subject->position.x += move_x;
    subject->position.z += move_z;
    meshmap_events_runtime_update();
    CHECK(record_count == 2);
    CHECK(records[1].event.kind == MESHMAP_EVENT_EXIT);
    CHECK(records[1].event.reason == MESHMAP_EVENT_REASON_MOVE);
    CHECK(subject->position.x == world_origin + 0.875);
    CHECK(records[1].event.entity.position.x == gate.bounds.max.x);
    CHECK(records[1].event.fraction == 0.75);
    CHECK(!meshmap_event_watch_contains(meshmap_get(level->meshmaps, 0)->event_watch,
        subject->pool_id));
}

static void test_self_removal_and_child_cancel(void)
{
    uint64_t generation;
    scene(); generation = map(0)->generation; actor(0, 0, 0, 0, 0);
    set_handler(4, 0, MESHMAP_EVENT_ENTER, "remove-self");
    set_handler(4, 0, MESHMAP_EVENT_EXIT, "detached-exit");
    meshmap_events_runtime_update();
    CHECK(record_count == 1 && !meshmap_get(level->meshmaps, 0));
    CHECK(live_scripts == 1); /* Detached exit retains its handler. */
    meshmap_events_runtime_update();
    CHECK(record_count == 2 && !strcmp(records[1].path, "detached-exit"));
    CHECK(records[1].event.generation == generation && records[1].event.reason == MESHMAP_EVENT_REASON_REMOVE);
    CHECK(live_scripts == 0);

    scene(); map(0); actor(0, 0, 0, 0, 0);
    set_handler(3, 0, MESHMAP_EVENT_ENTER, "remove-room");
    set_handler(3, 0, MESHMAP_EVENT_EXIT, "room-exit");
    set_handler(4, 0, MESHMAP_EVENT_ENTER, "child-enter");
    set_handler(4, 0, MESHMAP_EVENT_EXIT, "child-exit");
    meshmap_events_runtime_update();
    CHECK(record_count == 1 && !strcmp(records[0].path, "remove-room"));
    meshmap_events_runtime_update();
    CHECK(record_count == 3 && !strcmp(records[1].path, "child-exit") && !strcmp(records[2].path, "room-exit"));
}

static void test_block_and_replacement(void)
{
    entity *e;
    simulation_real_t dx, dz;
    uint64_t generation;
    scene(); wall(0); e = actor(0, 0, 0, 5, 0);
    set_handler(4, 0, MESHMAP_EVENT_BLOCK, "block");
    CHECK(!meshmap_entity_test_move(e, 0, 0, 10, 0));
    meshmap_events_runtime_update(); CHECK(record_count == 0);
    dx = 10; dz = 0; meshmap_events_runtime_move(e, &dx, &dz);
    e->position.x += dx; e->position.z += dz;
    CHECK(dx > 4.9 && dx < 5.0 && !record_count);
    meshmap_events_runtime_update();
    CHECK(record_count == 1 && records[0].event.kind == MESHMAP_EVENT_BLOCK);
    CHECK(records[0].event.axis == MESHMAP_AXIS_X && records[0].event.contact_kind == MESHMAP_CONTACT_SIDE);
    CHECK(fabs(records[0].event.contact.x - 5) < 0.025 && records[0].event.normal.x < -0.9);
    CHECK(records[0].event.requested.x == 10 && fabs(records[0].event.accepted.x - dx) < 0.025);

    /* Gravity's swept landing and final base confirmation describe the same
     * landing. The runtime keeps one event with the useful fall displacement. */
    scene();
    {
        s_meshmap *floor = map(0);
        s_meshmap_config config;
        const uint16_t samples[] = {1, 1, 1, 1};
        meshmap_config_default(&config);
        config.origin = (s_meshmap_vec3){-10, 0, -10};
        config.spacing_u = config.spacing_v = 20;
        config.min_height = config.max_height = 0;
        CHECK(meshmap_configure(floor, &config));
        CHECK(meshmap_set_geometry(floor, 2, 2, samples, "floor"));
    }
    e = actor(0, 0, 0, 5, 0);
    set_handler(4, 0, MESHMAP_EVENT_BLOCK, "landing");
    e->position.y = meshmap_events_runtime_vertical(e, -5);
    CHECK(e->position.y == 0);
    meshmap_events_runtime_land(e);
    meshmap_events_runtime_update();
    CHECK(record_count == 1 && records[0].event.contact_kind == MESHMAP_CONTACT_LANDING);
    CHECK(records[0].event.requested.y == -10 && records[0].event.accepted.y == -5);

    scene(); generation = wall(0)->generation; e = actor(0, 0, 0, 5, 0);
    set_handler(4, 0, MESHMAP_EVENT_ENTER, "old-enter");
    set_handler(4, 0, MESHMAP_EVENT_EXIT, "old-exit");
    set_handler(4, 0, MESHMAP_EVENT_BLOCK, "old-block");
    meshmap_events_runtime_refresh(e, MESHMAP_EVENT_REASON_SPAWN);
    dx = 10; dz = 0; meshmap_events_runtime_move(e, &dx, &dz);
    e->position.x += dx;
    CHECK(meshmap_remove(level->meshmaps, 0));
    CHECK(wall(0)->generation != generation);
    set_handler(4, 0, MESHMAP_EVENT_ENTER, "replacement-enter");
    meshmap_events_runtime_update();
    CHECK(record_count == 2 && !strcmp(records[0].path, "old-exit") && !strcmp(records[1].path, "replacement-enter"));
    CHECK(records[0].event.generation == generation && records[1].event.generation != generation);
}

static void test_entity_reuse_and_handler_replacement(void)
{
    entity *e;
    uint64_t old_unique;
    s_meshmap_gate gate = bounds();
    scene(); map(0); e = actor(0, 0, 0, 0, 0);
    e->modeldata.type = TYPE_PLAYER; e->playerindex = 2;
    old_unique = e->unique_id;
    set_handler(4, 0, MESHMAP_EVENT_ENTER, "enter");
    set_handler(4, 0, MESHMAP_EVENT_EXIT, "exit");
    meshmap_events_runtime_refresh(e, MESHMAP_EVENT_REASON_SPAWN);
    e->exists = 0;
    entity_pool_end_lifetime(e->pool_id, e);
    /* Directly cleared EXISTS can leave a remembered bit. Spawn's unconditional
     * retirement must still clear it before this allocation is reused. */
    CHECK(meshmap_event_watch_contains(meshmap_get(level->meshmaps, 0)->event_watch, e->pool_id));
    meshmap_events_runtime_remove(e);
    CHECK(!meshmap_event_watch_contains(meshmap_get(level->meshmaps, 0)->event_watch, e->pool_id));
    e = actor(0, 0, 0, 0, 0);
    meshmap_events_runtime_update();
    CHECK(record_count == 2 && records[0].event.kind == MESHMAP_EVENT_EXIT);
    CHECK(!records[0].subject && records[0].event.entity.unique_id == old_unique);
    CHECK(records[0].entity_type == TYPE_PLAYER && records[0].playerindex == 2);
    CHECK(records[1].subject == e && records[1].event.entity.unique_id == e->unique_id);

    scene(); CHECK(meshmap_set_gate(map(0), &gate)); e = actor(0, 0, 0, 0, 0);
    set_handler(4, 0, MESHMAP_EVENT_ENTER, "old-handler");
    set_handler(4, 0, MESHMAP_EVENT_EXIT, "exit");
    meshmap_events_runtime_refresh(e, MESHMAP_EVENT_REASON_SPAWN);
    set_handler(4, 0, MESHMAP_EVENT_ENTER, "new-handler");
    CHECK(live_scripts == 3);
    meshmap_events_runtime_update();
    CHECK(record_count == 1 && !strcmp(records[0].path, "old-handler") && live_scripts == 2);
    e->position.x = 20; meshmap_events_runtime_update();
    e->position.x = 0; meshmap_events_runtime_update();
    CHECK(record_count == 3 && !strcmp(records[2].path, "new-handler"));

    scene(); CHECK(meshmap_set_gate(map(0), &gate)); e = actor(0, 0, 0, 0, 0);
    set_handler(4, 0, MESHMAP_EVENT_ENTER, "replace-self-handler");
    meshmap_events_runtime_update();
    CHECK(record_count == 1 && live_scripts == 1);
    CHECK(!strcmp(meshmap_events_script_get(level->meshmaps, 4, 0, MESHMAP_EVENT_ENTER), "replacement-handler"));
    e->position.x = 20; meshmap_events_runtime_update();
    e->position.x = 0; meshmap_events_runtime_update();
    CHECK(record_count == 2 && !strcmp(records[1].path, "replacement-handler"));
}

/*
 * Damon V. Caskey
 * 2026-12-02
 * EXIT callbacks retain ordinary inspection of a retired allocation, while
 * saved live subjects and raw callback subjects cannot acquire a later token.
 */
static void test_retired_exit_reference(void)
{
    entity *e;
    ScriptVariant original = {0}, borrowed = {0};

    scene(); map(0); e = actor(0, 0, 0, 0, 0);
    set_handler(4, 0, MESHMAP_EVENT_ENTER, "enter-reference");
    set_handler(4, 0, MESHMAP_EVENT_EXIT, "retired-exit-reference");
    meshmap_events_runtime_update();
    CHECK(record_count == 1 && records[0].subject == e);
    ScriptVariant_Copy(&original, &records[0].subject_value);
    CHECK(ScriptVariant_IsEntityReference(&original));
    CHECK(ScriptVariant_IsCheckpointSafeReference(&original));

    meshmap_events_runtime_remove(e);
    entity_pool_end_lifetime(e->pool_id, e);
    e->exists = 0;
    meshmap_events_runtime_update();
    CHECK(record_count == 2 && records[1].event.kind == MESHMAP_EVENT_EXIT);
    CHECK(records[1].subject == e && !e->exists);
    ScriptVariant_Copy(&borrowed, &records[1].subject_value);
    CHECK(!ScriptVariant_IsEntityReference(&borrowed));
    CHECK(!ScriptVariant_IsCheckpointSafeReference(&borrowed));
    CHECK(!ScriptVariant_ValidateEntityReference(&original));

    e->exists = 1;
    CHECK(entity_pool_begin_lifetime(e->pool_id, e, e->unique_id));
    meshmap_events_runtime_update();
    CHECK(record_count == 3 && records[2].subject == e);
    CHECK(ScriptVariant_IsCheckpointSafeReference(&records[2].subject_value));
    CHECK(!ScriptVariant_Eq(&original, &records[2].subject_value)->lVal);
    CHECK(!ScriptVariant_IsCheckpointSafeReference(&original));
    CHECK(!ScriptVariant_IsCheckpointSafeReference(&borrowed));
    ScriptVariant_Clear(&original);
    ScriptVariant_Clear(&borrowed);
}

static void test_atomic_compile_and_discard(void)
{
    char error[256];
    uint64_t generation;
    scene(); generation = map(0)->generation; actor(0, 0, 0, 0, 0);
    set_handler(4, 0, MESHMAP_EVENT_ENTER, "kept");
    CHECK(!meshmap_events_script_set(level->meshmaps, 4, 0, MESHMAP_EVENT_ENTER, "missing", error, sizeof(error)));
    CHECK(error[0] && !strcmp(meshmap_events_script_get(level->meshmaps, 4, 0, MESHMAP_EVENT_ENTER), "kept"));
    CHECK(!meshmap_events_script_set(level->meshmaps, 4, 0, MESHMAP_EVENT_ENTER, "badcompile", error, sizeof(error)));
    CHECK(error[0] && live_scripts == 1);
    CHECK(!meshmap_events_script_set(level->meshmaps, 3, 0, MESHMAP_EVENT_BLOCK, "bad-bank-block", error, sizeof(error)));
    meshmap_events_runtime_update(); CHECK(record_count == 1 && !strcmp(records[0].path, "kept"));
    compile_target = 0;
    CHECK(!meshmap_events_script_set(level->meshmaps, 4, 0, MESHMAP_EVENT_ENTER, "compile-replace", error, sizeof(error)));
    CHECK(meshmap_get(level->meshmaps, 0)->generation != generation);
    CHECK(!meshmap_get(level->meshmaps, 0)->event_watch && live_scripts == 0);

    scene(); map(0); actor(0, 0, 0, 0, 0);
    set_handler(0, 0, MESHMAP_EVENT_ENTER, "discard-level");
    set_handler(4, 0, MESHMAP_EVENT_ENTER, "stale-child");
    meshmap_events_runtime_update();
    CHECK(!level->meshmaps && record_count == 1 && live_scripts == 0);

    scene(); map(0); actor(0, 0, 0, 0, 0);
    set_handler(4, 0, MESHMAP_EVENT_ENTER, "recursive-update");
    meshmap_events_runtime_update(); CHECK(record_count == 1);
}

int main(void)
{
    test_hierarchy_and_identity();
    test_binary64_subpixel_event_path();
    test_self_removal_and_child_cancel();
    test_block_and_replacement();
    test_entity_reuse_and_handler_replacement();
    test_retired_exit_reference();
    test_atomic_compile_and_discard();
    scene();
    meshmap_events_runtime_discard(level->meshmaps);
    meshmap_store_free(level->meshmaps);
    level = NULL;
    entity_pool_reset();
    CHECK(live_scripts == 0 && script_inits == script_clears);
    printf("meshmap runtime checks passed: %u checks; retained handlers, mutation, stable identities, block payload, atomic replacement and entity reference lifetimes\n", checks);
    return 0;
}
