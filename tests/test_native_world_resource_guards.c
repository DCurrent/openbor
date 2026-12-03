/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-03
 * Test the actual production mutations that retire a retained world resource
 * window. The wrapped hook observes ordering, then invokes the real pool API.
 * No checkpoint implementation or mutation hook is replaced by a test stub.
 */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "scriptcommon.h"

#undef malloc
#undef calloc
#undef realloc
#undef free
#undef printf

s_level *level;
s_drawmethod drawmethod;
int max_attack_types;
uint64_t _time;

static unsigned checks, contracts, hook_calls;
static int observing, expect_reallocation;
static uint64_t before_epoch;
static const void *watched_field;
static size_t watched_size;
static unsigned char previous_value[sizeof(s_layer) + sizeof(s_level)];
static void *watched_release, *watched_reallocation;
static unsigned releases_observed, reallocations_observed;

#define CHECK(test) do { ++checks; assert(test); } while(0)

void __real_entity_checkpoint_resources_changed(void);
void __real_free(void *pointer);
void *__real_realloc(void *pointer, size_t size);

void __wrap_entity_checkpoint_resources_changed(void)
{
    if(observing && !hook_calls)
        CHECK(!memcmp(watched_field, previous_value, watched_size));
    __real_entity_checkpoint_resources_changed();
    if(observing) ++hook_calls;
}

void __wrap_free(void *pointer)
{
    if(observing && pointer && pointer == watched_release)
    {
        CHECK(entity_checkpoint_resource_epoch() != before_epoch);
        ++releases_observed;
        watched_release = NULL;
    }
    __real_free(pointer);
}

void *__wrap_realloc(void *pointer, size_t size)
{
    if(observing && expect_reallocation && pointer == watched_reallocation)
    {
        CHECK(entity_checkpoint_resource_epoch() != before_epoch);
        ++reallocations_observed;
        expect_reallocation = 0;
    }
    return __real_realloc(pointer, size);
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

#include "native_world_resource_runtime.inc"

static void watch(const void *field, size_t size)
{
    CHECK(size <= sizeof(previous_value));
    observing = 1;
    hook_calls = 0;
    before_epoch = entity_checkpoint_resource_epoch();
    CHECK(before_epoch != 0);
    watched_field = field;
    watched_size = size;
    memcpy(previous_value, field, size);
    watched_release = watched_reallocation = NULL;
    expect_reallocation = 0;
    releases_observed = reallocations_observed = 0;
}

static void completed(int changed)
{
    CHECK(changed ? hook_calls > 0 : hook_calls == 0);
    CHECK(changed ? entity_checkpoint_resource_epoch() != before_epoch :
        entity_checkpoint_resource_epoch() == before_epoch);
    observing = 0;
    ++contracts;
}

static HRESULT call(HRESULT (*function)(ScriptVariant **, ScriptVariant **, int),
    ScriptVariant *arguments, int count)
{
    ScriptVariant *values[7];
    ScriptVariant result = {0}, *output = &result;
    HRESULT status;
    int index;
    CHECK(count <= (int)(sizeof(values) / sizeof(values[0])));
    for(index = 0; index < count; ++index) values[index] = &arguments[index];
    status = function(values, &output, count);
    ScriptVariant_Clear(&result);
    return status;
}

static HRESULT property(void *owner, int property_id, ScriptVariant value,
    HRESULT (*function)(ScriptVariant **, ScriptVariant **, int))
{
    ScriptVariant arguments[] = {
        {.vt = VT_PTR, .ptrVal = owner},
        {.vt = VT_INTEGER, .lVal = property_id}, value
    };
    return call(function, arguments, 3);
}

static void modern_properties(s_level *stage)
{
    s_basemap maps[2] = {0};
    s_level_entry orders[2] = {0};
    s_set_entry difficulty = {0};
    Script original = {0}, replacement = {.magic = script_magic, .initialized = 1};
    static const struct { int property; size_t offset; } scripts[] = {
        {LEVEL_PROPERTY_SCRIPT_LEVEL_END, offsetof(s_level, endlevel_script)},
        {LEVEL_PROPERTY_SCRIPT_LEVEL_START, offsetof(s_level, level_script)},
        {LEVEL_PROPERTY_SCRIPT_KEY, offsetof(s_level, key_script)},
        {LEVEL_PROPERTY_SCRIPT_UPDATE_LOGIC, offsetof(s_level, update_logic_script)},
        {LEVEL_PROPERTY_SCRIPT_UPDATE, offsetof(s_level, update_script)},
        {LEVEL_PROPERTY_SCRIPT_UPDATED_LOGIC, offsetof(s_level, updated_logic_script)},
        {LEVEL_PROPERTY_SCRIPT_UPDATED, offsetof(s_level, updated_script)}
    };
    size_t index;
    uint64_t first_epoch;

    watch(&stage->cameraxoffset, sizeof(stage->cameraxoffset));
    CHECK(property(stage, LEVEL_PROPERTY_CAMERA_OFFSET_X,
        (ScriptVariant){.vt = VT_INTEGER, .lVal = 73}, openbor_set_level_property) == S_OK);
    CHECK(stage->cameraxoffset == 73);
    completed(0);
    watch(&stage->gravity, sizeof(stage->gravity));
    CHECK(property(stage, LEVEL_PROPERTY_GRAVITY,
        (ScriptVariant){.vt = VT_DECIMAL, .dblVal = -0.25}, openbor_set_level_property) == S_OK);
    CHECK(stage->gravity == -0.25f);
    completed(0);

    stage->basemaps = maps;
    first_epoch = entity_checkpoint_resource_epoch();
    for(index = 0; index < 2; ++index)
    {
        watch(&stage->basemaps, sizeof(stage->basemaps));
        CHECK(property(stage, LEVEL_PROPERTY_BASEMAP_COLLECTION,
            (ScriptVariant){.vt = VT_PTR, .ptrVal = &maps[index ? 0 : 1]},
            openbor_set_level_property) == S_OK);
        CHECK(stage->basemaps == &maps[index ? 0 : 1]);
        completed(1);
    }
    CHECK(stage->basemaps == maps && entity_checkpoint_resource_epoch() != first_epoch);
    stage->basemaps = NULL;
    for(index = 0; index < sizeof(scripts) / sizeof(scripts[0]); ++index)
    {
        Script *target = (Script *)((char *)stage + scripts[index].offset);
        first_epoch = entity_checkpoint_resource_epoch();
        watch(target, sizeof(*target));
        CHECK(property(stage, scripts[index].property,
            (ScriptVariant){.vt = VT_PTR, .ptrVal = &replacement}, openbor_set_level_property) == S_OK);
        CHECK(!memcmp(target, &replacement, sizeof(*target)));
        completed(1);
        watch(target, sizeof(*target));
        CHECK(property(stage, scripts[index].property,
            (ScriptVariant){.vt = VT_PTR, .ptrVal = &original}, openbor_set_level_property) == S_OK);
        CHECK(!memcmp(target, &original, sizeof(*target)));
        completed(1);
        CHECK(entity_checkpoint_resource_epoch() != first_epoch);
    }
    difficulty.levelorder = orders;
    first_epoch = entity_checkpoint_resource_epoch();
    for(index = 0; index < 2; ++index)
    {
        watch(&difficulty.levelorder, sizeof(difficulty.levelorder));
        CHECK(property(&difficulty, SET_PROPERTY_LEVELSET_COLLECTION,
            (ScriptVariant){.vt = VT_PTR, .ptrVal = &orders[index ? 0 : 1]},
            openbor_set_set_property) == S_OK);
        completed(1);
    }
    CHECK(difficulty.levelorder == orders && entity_checkpoint_resource_epoch() != first_epoch);
}

static void legacy_resources(s_level *stage)
{
    ScriptVariant arguments[6] = {
        {.vt = VT_INTEGER, .lVal = _lp_hole}, {.vt = VT_INTEGER, .lVal = 0},
        {.vt = VT_INTEGER, .lVal = _lp_terrain_height}, {.vt = VT_DECIMAL, .dblVal = 7.25},
        {.vt = VT_INTEGER, .lVal = 0}, {.vt = VT_DECIMAL, .dblVal = 5.5}
    };
    watch(&stage->holes, sizeof(stage->holes));
    expect_reallocation = 1;
    CHECK(call(openbor_changelevelproperty, arguments, 4) == S_OK);
    CHECK(reallocations_observed == 1 && stage->numholes == 1 && stage->holes[0].height == 7.25f);
    completed(1);
    watch(&stage->holes[0].height, sizeof(stage->holes[0].height));
    arguments[3].dblVal = 8.5;
    CHECK(call(openbor_changelevelproperty, arguments, 4) == S_OK);
    CHECK(stage->holes[0].height == 8.5f);
    completed(1);

    arguments[0].lVal = _lp_wall;
    watch(&stage->walls, sizeof(stage->walls));
    expect_reallocation = 1;
    CHECK(call(openbor_changelevelproperty, arguments, 4) == S_OK);
    CHECK(reallocations_observed == 1 && stage->numwalls == 1 && stage->walls[0].height == 8.5f);
    completed(1);

    arguments[0].lVal = _lp_basemap;
    arguments[2].lVal = _lp_bm_xsize;
    arguments[3].dblVal = 2;
    watch(&stage->basemaps, sizeof(stage->basemaps));
    expect_reallocation = 1;
    CHECK(call(openbor_changelevelproperty, arguments, 4) == S_OK);
    CHECK(reallocations_observed == 1 && stage->numbasemaps == 1 && stage->basemaps[0].size.x == 2);
    completed(1);
    arguments[2].lVal = _lp_bm_zsize;
    watch(&stage->basemaps[0].size.z, sizeof(stage->basemaps[0].size.z));
    CHECK(call(openbor_changelevelproperty, arguments, 4) == S_OK);
    CHECK(stage->basemaps[0].size.z == 2);
    completed(1);
    arguments[2].lVal = _lp_bm_map;
    arguments[3].dblVal = 0;
    watch(&stage->basemaps[0].map, sizeof(stage->basemaps[0].map));
    CHECK(call(openbor_changelevelproperty, arguments, 6) == S_OK);
    CHECK(stage->basemaps[0].map && stage->basemaps[0].map[0] == 5.5f);
    completed(1);
    watch(&stage->basemaps[0].map[0], sizeof(stage->basemaps[0].map[0]));
    arguments[5].dblVal = 1.25;
    CHECK(call(openbor_changelevelproperty, arguments, 6) == S_OK);
    CHECK(stage->basemaps[0].map[0] == 1.25f);
    completed(1);
    arguments[0].lVal = _lp_bgspeed;
    arguments[1] = (ScriptVariant){.vt = VT_DECIMAL, .dblVal = 0.5};
    watch(&stage->bgspeed, sizeof(stage->bgspeed));
    CHECK(call(openbor_changelevelproperty, arguments, 2) == S_OK);
    CHECK(stage->bgspeed == 0.5f);
    completed(0);
}

static void text_resources(s_level *stage)
{
    ScriptVariant arguments[7] = {
        {.vt = VT_INTEGER, .lVal = 0}, {.vt = VT_INTEGER, .lVal = 12},
        {.vt = VT_INTEGER, .lVal = 13}, {.vt = VT_INTEGER, .lVal = 2},
        {.vt = VT_INTEGER, .lVal = 17}, {.vt = VT_INTEGER, .lVal = 12345},
        {.vt = VT_INTEGER, .lVal = 100}
    };
    uint64_t empty_epoch = entity_checkpoint_resource_epoch();
    watch(&stage->textobjs, sizeof(stage->textobjs));
    expect_reallocation = 1;
    CHECK(call(openbor_settextobj, arguments, 7) == S_OK);
    CHECK(reallocations_observed == 1 && stage->numtextobjs == 1);
    CHECK(!strcmp(stage->textobjs[0].text, "12345") && stage->textobjs[0].time == 100);
    completed(1);

    watch(&stage->textobjs[0].text, sizeof(stage->textobjs[0].text));
    watched_release = stage->textobjs[0].text;
    CHECK(call(openbor_cleartextobj, arguments, 1) == S_OK);
    CHECK(releases_observed == 1 && !stage->textobjs[0].text && !stage->textobjs[0].time);
    completed(1);
    CHECK(entity_checkpoint_resource_epoch() != empty_epoch);

    arguments[1].lVal = _top_font;
    arguments[2].lVal = 3;
    watch(&stage->textobjs[0].font, sizeof(stage->textobjs[0].font));
    CHECK(call(openbor_changetextobjproperty, arguments, 3) == S_OK);
    CHECK(stage->textobjs[0].font == 3);
    completed(1);
    arguments[1].lVal = _top_text;
    arguments[2].lVal = 54321;
    watch(&stage->textobjs[0].text, sizeof(stage->textobjs[0].text));
    CHECK(call(openbor_changetextobjproperty, arguments, 3) == S_OK);
    CHECK(!strcmp(stage->textobjs[0].text, "54321"));
    completed(1);

    stage->textobjs[0].time = _time = 100;
    watch(&stage->textobjs[0].time, sizeof(stage->textobjs[0].time));
    watched_release = stage->textobjs[0].text;
    expire_textobjs();
    CHECK(releases_observed == 1 && !stage->textobjs[0].text && !stage->textobjs[0].time);
    completed(1);
}

static void layer_and_configuration(void)
{
    s_layer layer = {0};
    s_global_config configuration = {.object_type = OBJECT_TYPE_GLOBAL_CONFIG};
    ScriptVariant value = {.vt = VT_INTEGER, .lVal = 37};
    int property_id;
    for(property_id = 0; property_id < _glp_the_end; ++property_id)
    {
        memset(&layer, 0, sizeof(layer));
        watch(&layer, sizeof(layer));
        CHECK(_changelayerproperty(&layer, property_id, &value) == S_OK);
        CHECK(memcmp(&layer, previous_value, sizeof(layer)) != 0);
        completed(1);
    }
    /* Native global-config values are checkpointed, while this generic script
     * setter conservatively retires resources outside known entity owners. */
    watch(&configuration.showgo, sizeof(configuration.showgo));
    CHECK(property(&configuration, GLOBAL_CONFIG_PROPERTY_SHOW_GO,
        (ScriptVariant){.vt = VT_UINTEGER64, .ullVal = UINT64_C(0x100000001)},
        openbor_set_global_config_property) == S_OK);
    CHECK(configuration.showgo == UINT64_C(0x100000001));
    completed(1);
}

int main(void)
{
    s_level stage = {0};
    level = &stage;
    entity_pool_reset();
    modern_properties(&stage);
    legacy_resources(&stage);
    text_resources(&stage);
    layer_and_configuration();
    free(stage.holes);
    free(stage.walls);
    free(stage.basemaps[0].map);
    free(stage.basemaps);
    free(stage.textobjs);
    StrCache_Clear();
    entity_pool_reset();
    printf("native world production resource guards: %u checks, %u mutation contracts\n", checks, contracts);
    return 0;
}
