/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-29
 * Test fixed-width narrowing and promotion through production script helpers,
 * then pass native animation property results into legacy entity queries.
 */
#include <assert.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "scriptcommon.h"
#include "ScriptVariantInteger.h"

static unsigned checks, failures;
#define CHECK(condition) do { \
    ++checks; \
    if(!(condition)) { \
        ++failures; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
    } \
} while(0)

s_level *level;
s_sprite_map *sprite_map;
int max_animations = 4;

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
    va_start(arguments, format); vfprintf(stderr, format, arguments); va_end(arguments);
    abort();
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Unrelated legacy property branches are linked but never exercised here.
 * Fail immediately if a fixture accidentally enters one of those branches.
 */
unsigned char *model_get_colourmap(s_model *model, unsigned which)
{ (void)model; (void)which; assert(!"unexpected palette lookup"); return NULL; }
e_falldie_config death_config_get_falldie_from_value(e_death_config_flags value)
{ (void)value; assert(!"unexpected death config lookup"); return 0; }
e_nodieblink_config death_config_get_nodieblink_from_value(e_death_config_flags value)
{ (void)value; assert(!"unexpected death config lookup"); return 0; }
e_air_control_legacy_x air_control_interpret_to_legacy_jumpmove_x(e_air_control value)
{ (void)value; assert(!"unexpected air control lookup"); return 0; }
e_air_control_legacy_z air_control_interpret_to_legacy_jumpmove_z(e_air_control value)
{ (void)value; assert(!"unexpected air control lookup"); return 0; }
e_air_control_legacy_x air_control_interpret_to_legacy_walkoffmove_x(e_air_control value)
{ (void)value; assert(!"unexpected air control lookup"); return 0; }
e_air_control_legacy_z air_control_interpret_to_legacy_walkoffmove_z(e_air_control value)
{ (void)value; assert(!"unexpected air control lookup"); return 0; }
e_weapon_loss_condition_legacy weapon_loss_condition_interpret_to_legacy(e_weapon_loss_condition value)
{ (void)value; assert(!"unexpected weapon config lookup"); return 0; }

/* Sanitizer metadata retains the legacy action tables. None of these gameplay
 * callbacks is part of a property query, so any invocation fails the fixture. */
#define UNUSED_GAME_CALLBACK(name) \
    void name(void) { assert(!"unexpected gameplay callback: " #name); }
UNUSED_GAME_CALLBACK(common_think)
UNUSED_GAME_CALLBACK(player_think)
UNUSED_GAME_CALLBACK(steam_think)
UNUSED_GAME_CALLBACK(steamer_think)
UNUSED_GAME_CALLBACK(text_think)
UNUSED_GAME_CALLBACK(trap_think)
UNUSED_GAME_CALLBACK(bomb_explode)
UNUSED_GAME_CALLBACK(common_animation_normal)
UNUSED_GAME_CALLBACK(common_attack_proc)
UNUSED_GAME_CALLBACK(common_block)
UNUSED_GAME_CALLBACK(common_drop)
UNUSED_GAME_CALLBACK(common_fall)
UNUSED_GAME_CALLBACK(common_get)
UNUSED_GAME_CALLBACK(common_grab)
UNUSED_GAME_CALLBACK(common_grabattack)
UNUSED_GAME_CALLBACK(common_grabbed)
UNUSED_GAME_CALLBACK(common_jump)
UNUSED_GAME_CALLBACK(common_land)
UNUSED_GAME_CALLBACK(common_lie)
UNUSED_GAME_CALLBACK(common_pain)
UNUSED_GAME_CALLBACK(common_prejump)
UNUSED_GAME_CALLBACK(common_rise)
UNUSED_GAME_CALLBACK(common_spawn)
UNUSED_GAME_CALLBACK(common_turn)
UNUSED_GAME_CALLBACK(normal_prepare)
UNUSED_GAME_CALLBACK(npc_recall)
UNUSED_GAME_CALLBACK(player_blink)
UNUSED_GAME_CALLBACK(suicide)
#undef UNUSED_GAME_CALLBACK

static void narrowing_contract(void)
{
    static const int64_t accepted[] = {INT32_MIN, -1, 0, 1, INT32_MAX};
    static const int64_t rejected[] = {
        INT64_MIN, (int64_t)INT32_MIN - 1, (int64_t)INT32_MAX + 1,
        INT64_C(4294967296), INT64_C(4294967297), INT64_MAX
    };
    static const uint64_t unsigned_rejected[] = {
        (uint64_t)INT32_MAX + 1, UINT64_C(4294967296),
        UINT64_C(4294967297), UINT64_MAX
    };
    ScriptVariant argument = {0};
    LONG result;
    unsigned index;

    CHECK(sizeof(LONG) == sizeof(int32_t));
    for(index = 0; index < sizeof(accepted) / sizeof(accepted[0]); ++index)
    {
        argument.vt = VT_INTEGER64;
        argument.llVal = accepted[index];
        result = 123;
        CHECK(ScriptVariant_IntegerValue(&argument, &result) == S_OK);
        CHECK(result == accepted[index]);
    }
    for(index = 0; index < sizeof(rejected) / sizeof(rejected[0]); ++index)
    {
        argument.vt = VT_INTEGER64;
        argument.llVal = rejected[index];
        result = 123;
        CHECK(ScriptVariant_IntegerValue(&argument, &result) == E_FAIL);
        CHECK(result == 123);
    }
    for(index = 0; index < sizeof(unsigned_rejected) / sizeof(unsigned_rejected[0]); ++index)
    {
        argument.vt = VT_UINTEGER64;
        argument.ullVal = unsigned_rejected[index];
        result = 123;
        CHECK(ScriptVariant_IntegerValue(&argument, &result) == E_FAIL);
        CHECK(result == 123);
    }
    argument.vt = VT_UINTEGER64;
    argument.ullVal = INT32_MAX;
    CHECK(ScriptVariant_IntegerValue(&argument, &result) == S_OK && result == INT32_MAX);
    argument.vt = VT_INTEGER;
    argument.lVal = INT32_MIN;
    CHECK(ScriptVariant_IntegerValue(&argument, &result) == S_OK && result == INT32_MIN);
    argument.vt = VT_DECIMAL;
    argument.dblVal = 12.75;
    CHECK(ScriptVariant_IntegerValue(&argument, &result) == S_OK && result == 12);
    CHECK(ScriptVariant_IntegerValue(NULL, &result) == E_FAIL);
    CHECK(ScriptVariant_IntegerValue(&argument, NULL) == E_FAIL);
}

static void promotion_contract(void)
{
    static const int64_t signed_values[] = {
        INT64_MIN, (int64_t)INT32_MIN - 1, INT32_MIN, -1, 0, INT32_MAX,
        (int64_t)INT32_MAX + 1, INT64_C(4294967296), INT64_MAX
    };
    static const uint64_t unsigned_values[] = {
        0, INT32_MAX, (uint64_t)INT32_MAX + 1,
        UINT64_C(4294967296), UINT64_MAX
    };
    ScriptVariant result = {0}, left = {0}, right = {0}, *sum;
    unsigned index;

    for(index = 0; index < sizeof(signed_values) / sizeof(signed_values[0]); ++index)
    {
        int64_t value = signed_values[index];
        int narrow = value >= INT32_MIN && value <= INT32_MAX;
        CHECK(ScriptVariant_SetSignedIntegerResult(&result, value, 0) == S_OK);
        CHECK(result.vt == (narrow ? VT_INTEGER : VT_INTEGER64));
        CHECK(narrow ? result.lVal == value : result.llVal == value);
    }
    for(index = 0; index < sizeof(unsigned_values) / sizeof(unsigned_values[0]); ++index)
    {
        uint64_t value = unsigned_values[index];
        int narrow = value <= INT32_MAX;
        CHECK(ScriptVariant_SetUnsignedIntegerResult(&result, value, 0) == S_OK);
        CHECK(result.vt == (narrow ? VT_INTEGER : VT_UINTEGER64));
        CHECK(narrow ? (uint64_t)result.lVal == value : result.ullVal == value);
    }
    CHECK(ScriptVariant_SetSignedIntegerResult(&result, 1, 1) == S_OK);
    CHECK(result.vt == VT_INTEGER64 && result.llVal == 1);
    CHECK(ScriptVariant_SetUnsignedIntegerResult(&result, 1, 1) == S_OK);
    CHECK(result.vt == VT_UINTEGER64 && result.ullVal == 1);

    left.vt = right.vt = VT_INTEGER;
    left.lVal = INT32_MAX - 1;
    right.lVal = 1;
    sum = ScriptVariant_Add(&left, &right);
    CHECK(sum && sum->vt == VT_INTEGER && sum->lVal == INT32_MAX);
    ScriptVariant_Inc_Op(&left);
    CHECK(left.vt == VT_INTEGER && left.lVal == INT32_MAX);
    left.vt = VT_INTEGER;
    left.lVal = INT32_MIN + 1;
    ScriptVariant_Dec_Op(&left);
    CHECK(left.vt == VT_INTEGER && left.lVal == INT32_MIN);
    /* The operation's operand types determine width. An explicit wide
     * operand permits values beyond the signed 32-bit range. */
    left.vt = VT_INTEGER64; left.llVal = INT32_MAX;
    sum = ScriptVariant_Add(&left, &right);
    CHECK(sum && sum->vt == VT_INTEGER64 && sum->llVal == (int64_t)INT32_MAX + 1);
}

static ScriptVariant native_animation(entity *object, s_bind *binding, unsigned source)
{
    ScriptVariant args[] = {
        {.vt = VT_PTR, .ptrVal = object},
        {.vt = VT_INTEGER, .lVal = ENTITY_PROPERTY_ALTERNATE_IDLE}
    };
    const ScriptVariant *pointers[] = {&args[0], &args[1]};
    ScriptVariant result = {0}, *output = &result;
    HRESULT status;

    if(source == 2)
    {
        args[0].ptrVal = binding;
        args[1].lVal = BIND_PROPERTY_ANIMATION_ID;
        status = openbor_get_bind_property(pointers, &output, 2);
    }
    else
    {
        if(source == 1) args[1].lVal = ENTITY_PROPERTY_ALTERNATE_WALK;
        status = openbor_get_entity_property(pointers, &output, 2);
    }
    CHECK(status == S_OK && output == &result);
    CHECK(result.vt == VT_UINTEGER64 && result.ullVal == source + 1);
    return result;
}

static HRESULT legacy_animation_query(entity *object, ScriptVariant animation,
                                      const char *property, const char *subproperty,
                                      ScriptVariant frame, LONG *value)
{
    ScriptVariant args[] = {{.vt = VT_PTR, .ptrVal = object}, {0}, {0}, {0}};
    ScriptVariant *pointers[] = {&args[0], &args[1], &args[2], &args[3]};
    ScriptVariant result = {0}, *output = &result;
    HRESULT status;
    unsigned index;

    CHECK(ScriptVariant_ParseStringConstant(&args[1], property) == S_OK);
    if(subproperty)
    {
        CHECK(ScriptVariant_ParseStringConstant(&args[2], subproperty) == S_OK);
        args[3] = animation;
    }
    else
    {
        args[2] = animation;
        args[3] = frame;
    }
    status = openbor_getentityproperty(pointers, &output, 4);
    if(status == S_OK)
    {
        CHECK(output == &result && result.vt == (value ? VT_INTEGER : VT_EMPTY));
        if(value) *value = result.lVal;
    }
    for(index = 0; index < 4; ++index) ScriptVariant_Clear(&args[index]);
    ScriptVariant_Clear(&result);
    return status;
}

static void animation_contract(void)
{
    static const ScriptVariant absent_indices[] = {
        {.vt = VT_INTEGER, .lVal = -1},
        {.vt = VT_INTEGER, .lVal = 4},
        {.vt = VT_INTEGER64, .llVal = -1},
        {.vt = VT_INTEGER64, .llVal = 4},
        {.vt = VT_INTEGER64, .llVal = INT64_MIN},
        {.vt = VT_INTEGER64, .llVal = INT64_C(4294967297)},
        {.vt = VT_INTEGER64, .llVal = INT64_MAX},
        {.vt = VT_UINTEGER64, .ullVal = 4},
        {.vt = VT_UINTEGER64, .ullVal = UINT64_C(4294967297)},
        {.vt = VT_UINTEGER64, .ullVal = UINT64_MAX}
    };
    static const ScriptVariant unloaded_indices[] = {
        {.vt = VT_INTEGER, .lVal = 3},
        {.vt = VT_INTEGER64, .llVal = 3},
        {.vt = VT_UINTEGER64, .ullVal = 3}
    };
    entity object = {0};
    s_bind binding = {0};
    s_anim animations[4] = {{0}};
    s_anim *animation_table[4];
    int64_t vulnerability[4][2];
    ScriptVariant animation, frame = {.vt = VT_INTEGER, .lVal = 1};
    LONG value;
    unsigned index, source;

    object.object_type = OBJECT_TYPE_ENTITY;
    object.idlemode = 1;
    object.walkmode = 2;
    object.modeldata.animation = animation_table;
    binding.object_type = OBJECT_TYPE_BIND;
    binding.animation = 3;
    for(index = 0; index < 4; ++index)
    {
        animation_table[index] = &animations[index];
        animations[index].numframes = 2;
        animations[index].vulnerable = vulnerability[index];
        vulnerability[index][0] = 0;
        vulnerability[index][1] = 10 + index;
        animations[index].landframe.frame = 20 + index;
        animations[index].range.x.max = 30 + index;
    }
    for(source = 0; source < 5; ++source)
    {
        if(source < 3) animation = native_animation(&object, &binding, source);
        else if(source == 3) { animation.vt = VT_INTEGER; animation.lVal = 0; }
        else { animation.vt = VT_INTEGER64; animation.llVal = 2; }
        index = source < 3 ? source + 1 : (source == 3 ? 0 : 2);
        CHECK(legacy_animation_query(&object, animation, "vulnerable", NULL, frame, &value) == S_OK && value == 10 + (LONG)index);
        CHECK(legacy_animation_query(&object, animation, "landframe", "frame", frame, &value) == S_OK && value == 20 + (LONG)index);
        CHECK(legacy_animation_query(&object, animation, "range", "xmax", frame, &value) == S_OK && value == 30 + (LONG)index);
    }

    /*
     * Damon V. Caskey
     * 2026-11-29
     * Range and landframe preserve S_OK/empty for absent integer animation
     * slots. Neither wide values nor an unloaded slot may access the table
     * before validation. Explicit vulnerable indices instead report failure.
     */
    for(index = 0; index < sizeof(absent_indices) / sizeof(absent_indices[0]); ++index)
    {
        animation = absent_indices[index];
        CHECK(legacy_animation_query(&object, animation, "range", "xmax", frame, NULL) == S_OK);
        CHECK(legacy_animation_query(&object, animation, "landframe", "frame", frame, NULL) == S_OK);
        CHECK(legacy_animation_query(&object, animation, "vulnerable", NULL, frame, &value) == E_FAIL);
    }
    animation_table[3] = NULL;
    for(index = 0; index < sizeof(unloaded_indices) / sizeof(unloaded_indices[0]); ++index)
    {
        animation = unloaded_indices[index];
        CHECK(legacy_animation_query(&object, animation, "range", "xmax", frame, NULL) == S_OK);
        CHECK(legacy_animation_query(&object, animation, "landframe", "frame", frame, NULL) == S_OK);
    }
    animation_table[3] = &animations[3];
    animations[3].numframes = 0;
    CHECK(legacy_animation_query(&object, animation, "range", "xmax", frame, NULL) == S_OK);
    CHECK(legacy_animation_query(&object, animation, "landframe", "frame", frame, NULL) == S_OK);

    animation.vt = VT_DECIMAL;
    animation.dblVal = 1;
    CHECK(legacy_animation_query(&object, animation, "landframe", "frame", frame, &value) == E_FAIL);
    CHECK(legacy_animation_query(&object, animation, "range", "xmax", frame, &value) == E_FAIL);
    CHECK(legacy_animation_query(&object, animation, "vulnerable", NULL, frame, &value) == E_FAIL);
    animation.vt = VT_INTEGER;
    animation.lVal = 1;
    frame.vt = VT_INTEGER64;
    frame.llVal = 1;
    CHECK(legacy_animation_query(&object, animation, "vulnerable", NULL, frame, &value) == S_OK && value == 11);
    frame.llVal = 2;
    CHECK(legacy_animation_query(&object, animation, "vulnerable", NULL, frame, &value) == E_FAIL);
}

int main(int argc, char **argv)
{
    int numeric = argc < 2 || strcmp(argv[1], "numeric") == 0;
    int animation = argc < 2 || strcmp(argv[1], "animation") == 0;
    if(numeric) { narrowing_contract(); promotion_contract(); }
    if(animation) animation_contract();
    StrCache_Clear();
    printf("Script integer consumer tests: %u checks, %u failures.\n", checks, failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
