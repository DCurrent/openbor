/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-29
 * Verify that native model and player-index getters compose with spawn HUD
 * accessors using the model's inline array. Full-width values must not wrap
 * into a valid player slot.
 */
#include <assert.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "scriptcommon.h"

/* No indexed defense/offense collections are owned by this fixture. */
int max_attack_types = 0;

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

void *__wrap_checkAlloc(void *pointer, size_t size, const char *function,
                        const char *file, int line)
{
    (void)size; (void)function; (void)file; (void)line;
    assert(pointer);
    return pointer;
}

static s_model model = {.object_type = OBJECT_TYPE_MODEL};
static ScriptVariant hud_handle;
static unsigned valid_calls, invalid_calls;

static void access_index(ScriptVariant index, int expected_index)
{
    const int properties[] = {SPAWN_HUD_PROPERTY_POSITION_X,
                             SPAWN_HUD_PROPERTY_POSITION_Y,
                             SPAWN_HUD_PROPERTY_SPRITE};
    ScriptVariant object = hud_handle;
    ScriptVariant property = {.vt = VT_INTEGER};
    ScriptVariant value = {.vt = VT_INTEGER};
    ScriptVariant *arguments[] = {&object, &index, &property, &value};
    ScriptVariant result = {0}, *output;
    s_spawn_hud before[MAX_PLAYERS];
    unsigned i;

    for(i = 0; i < sizeof(properties) / sizeof(properties[0]); ++i)
    {
        property.lVal = properties[i];
        value.lVal = 1000 + valid_calls;
        memcpy(before, model.player_arrow, sizeof(before));
        output = &result;
        if(expected_index < 0)
        {
            assert(openbor_get_spawn_hud_property(arguments, &output, 3) == E_FAIL);
            assert(output == NULL);
            output = &result;
            assert(openbor_set_spawn_hud_property(arguments, &output, 4) == E_FAIL);
            assert(memcmp(before, model.player_arrow, sizeof(before)) == 0);
            invalid_calls += 2;
        }
        else
        {
            assert(openbor_set_spawn_hud_property(arguments, &output, 4) == S_OK);
            output = &result;
            assert(openbor_get_spawn_hud_property(arguments, &output, 3) == S_OK);
            assert(output == &result && result.vt == VT_INTEGER && result.lVal == value.lVal);
            if(i == 0) before[expected_index].position.x = value.lVal;
            else if(i == 1) before[expected_index].position.y = value.lVal;
            else before[expected_index].sprite = value.lVal;
            assert(memcmp(before, model.player_arrow, sizeof(before)) == 0);
            valid_calls += 2;
        }
    }
    ScriptVariant_Clear(&result);
}

int main(void)
{
    entity player = {.object_type = OBJECT_TYPE_ENTITY};
    ScriptVariant object = {.vt = VT_PTR, .ptrVal = &player};
    ScriptVariant property = {.vt = VT_INTEGER, .lVal = ENTITY_PROPERTY_PLAYER_INDEX};
    const ScriptVariant *arguments[] = {&object, &property};
    ScriptVariant index = {0}, *output;
    const int64_t signed_invalid[] = {INT64_MIN, -1, MAX_PLAYERS, INT64_C(0x100000000),
                                     INT64_C(0x100000001), INT64_MAX};
    const uint64_t unsigned_invalid[] = {MAX_PLAYERS, UINT32_MAX,
                                        UINT64_C(0x100000000), UINT64_C(0x100000001), UINT64_MAX};
    const double decimals[] = {0.0, 1.5, NAN, INFINITY};
    unsigned i;

    {
        ScriptVariant model_object = {.vt = VT_PTR, .ptrVal = &model};
        ScriptVariant hud_property = {.vt = VT_INTEGER, .lVal = MODEL_PROPERTY_SPAWN_HUD};
        const ScriptVariant *model_arguments[] = {&model_object, &hud_property};
        output = &hud_handle;
        assert(openbor_get_model_property(model_arguments, &output, 2) == S_OK);
        assert(hud_handle.vt == VT_PTR && hud_handle.ptrVal == model.player_arrow);
    }
    for(i = 0; i < MAX_PLAYERS; ++i)
    {
        player.playerindex = i;
        output = &index;
        assert(openbor_get_entity_property(arguments, &output, 2) == S_OK);
        assert(index.vt == VT_INTEGER64 && index.llVal == (int64_t)i);
        access_index(index, i);
        index.vt = VT_INTEGER;
        index.lVal = i;
        access_index(index, i);
        index.vt = VT_UINTEGER64;
        index.ullVal = i;
        access_index(index, i);
    }
    for(i = 0; i < sizeof(signed_invalid) / sizeof(signed_invalid[0]); ++i)
    {
        index.vt = VT_INTEGER64;
        index.llVal = signed_invalid[i];
        access_index(index, -1);
    }
    for(i = 0; i < sizeof(unsigned_invalid) / sizeof(unsigned_invalid[0]); ++i)
    {
        index.vt = VT_UINTEGER64;
        index.ullVal = unsigned_invalid[i];
        access_index(index, -1);
    }
    for(i = 0; i < sizeof(decimals) / sizeof(decimals[0]); ++i)
    {
        index.vt = VT_DECIMAL;
        index.dblVal = decimals[i];
        access_index(index, -1);
    }
    index.vt = VT_INTEGER;
    index.lVal = -1;
    access_index(index, -1);
    index.lVal = MAX_PLAYERS;
    access_index(index, -1);
    index.vt = VT_PTR;
    index.ptrVal = &player;
    access_index(index, -1);
    index.vt = VT_EMPTY;
    access_index(index, -1);
    printf("spawn HUD script checks passed: %u valid operations, %u invalid index rejections\n",
           valid_calls, invalid_calls);
    return 0;
}
