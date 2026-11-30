/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-29
 * Verify per-player input callbacks and production player APIs. The tests
 * cover held, pressed, released, combined, and rejected player selections.
 */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "scriptcommon.h"

s_player player[MAX_PLAYERS];
s_modelcache *model_cache;
int noshare, credits, keyscriptrate, BGHEIGHT;
/* Constant lookup also owns dynamic animation aliases; this fixture queries
 * action constants and leaves those unrelated animation tables unallocated. */
animation_id_t *animspecials, *animattacks, *animfollows, *animpains;
animation_id_t *animfalls, *animrises, *animriseattacks, *animdies;
animation_id_t *animidles, *animwalks, *animbackwalks, *animups, *animdowns;
animation_id_t *animbackpains, *animbackfalls, *animbackdies, *animbackrises;
animation_id_t *animbackriseattacks, *animblkpains, *animbackblkpains;
static s_player before[MAX_PLAYERS];
static unsigned callbacks[MAX_PLAYERS];
static unsigned checks;
#define CHECK(value) do { assert(value); ++checks; } while(0)

static const char *attack_names[] = {
    "attack", "attack2", "attack3", "attack4", "attack5", "attack6"
};
static const key_mask_t attack_flags[] = {
    FLAG_ATTACK, FLAG_ATTACK2, FLAG_ATTACK3, FLAG_ATTACK4, FLAG_ATTACK5, FLAG_ATTACK6
};

void *__wrap_checkAlloc(void *pointer, size_t size, const char *function,
                        const char *file, int line)
{
    (void)size; (void)function; (void)file; (void)line;
    assert(pointer);
    return pointer;
}

/* These gameplay services are not part of the selected property queries. */
int get_cached_model_index(const char *name)
{ (void)name; assert(!"unexpected model lookup"); return -1; }
void set_weapon(entity *ent, int weapon, int animation)
{ (void)ent; (void)weapon; (void)animation; assert(!"unexpected weapon change"); }

/* Sanitizer registration may retain the unused legacy action tables. */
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

void execute_input_script_all(int index)
{
    assert(index >= 0 && index < MAX_PLAYERS);
    ++callbacks[index];
}

/* Generated from the production definition by the runner. */
#include "controls_input_dispatch.inc"

static void dispatch_contract(void)
{
    int rate, active, event, target;
    for(rate = 0; rate <= 1; ++rate)
    {
        keyscriptrate = rate;
        for(active = 0; active < MAX_PLAYERS; ++active)
        {
            for(event = 0; event < 4; ++event)
            {
                memset(player, 0, sizeof(player));
                memset(callbacks, 0, sizeof(callbacks));
                if(event == 1) player[active].newkeys = FLAG_ATTACK;
                if(event == 2) player[active].keys = FLAG_ATTACK2;
                if(event == 3) player[active].releasekeys = FLAG_ATTACK3;
                for(target = 0; target < MAX_PLAYERS; ++target)
                    execute_input_scripts(target);
                for(target = 0; target < MAX_PLAYERS; ++target)
                {
                    unsigned expected = target == active &&
                        (event == 1 || event == 3 || (event == 2 && rate));
                    CHECK(callbacks[target] == expected);
                }
            }
        }
    }
    memset(player, 0, sizeof(player));
    memset(callbacks, 0, sizeof(callbacks));
    keyscriptrate = 1;
    player[0].newkeys = FLAG_JUMP;
    player[1].keys = FLAG_ATTACK4;
    player[2].releasekeys = FLAG_SPECIAL;
    for(target = 0; target < MAX_PLAYERS; ++target) execute_input_scripts(target);
    CHECK(callbacks[0] == 1 && callbacks[1] == 1 && callbacks[2] == 1 && callbacks[3] == 0);
    execute_input_scripts(-1);
    execute_input_scripts(MAX_PLAYERS);
    CHECK(callbacks[0] == 1 && callbacks[1] == 1 && callbacks[2] == 1 && callbacks[3] == 0);
}

static void prepare_players(void)
{
    int index;
    memset(player, 0, sizeof(player));
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        player[index].score = 100 + index;
        player[index].keys = attack_flags[index] |
            (index & 1 ? FLAG_ATTACK5 : FLAG_ATTACK6);
        player[index].newkeys = attack_flags[(index + 1) % MAX_PLAYERS] |
            (index & 1 ? FLAG_ATTACK6 : FLAG_ATTACK5);
        player[index].releasekeys = attack_flags[(index + 2) % MAX_PLAYERS] |
            (index < 2 ? FLAG_ATTACK5 | FLAG_ATTACK6 : 0);
    }
}

/* Damon V. Caskey - 2026-11-30
 * An intercepted source cannot swallow an independent controller release,
 * and local focus/policy changes cannot erase an already decoded replay.
 */
static void input_cancellation_contract(void)
{
    s_player *target = &player[0];
    unsigned index;
    key_mask_t directions = FLAG_MOVELEFT | FLAG_FORWARD | FLAG_BACKWARD;
    memset(player, 0, sizeof(player));
    target->keys = target->newkeys = target->releasekeys = target->playkeys =
        target->prevkeys = FLAG_ATTACK | FLAG_JUMP;
    target->command_input_hold_start_valid = FLAG_ATTACK | FLAG_JUMP;
    target->command_input_hold_trigger_valid = FLAG_ATTACK | FLAG_JUMP;
    target->command_input_count = 2;
    target->command_input_index = 2;
    target->input.reset_game = 1;
    player_input_cancel_native(target, FLAG_ATTACK, A_REC_REC);
    CHECK(target->keys == FLAG_JUMP && target->newkeys == FLAG_JUMP);
    CHECK(target->releasekeys == FLAG_JUMP && target->playkeys == FLAG_JUMP);
    CHECK(target->prevkeys == FLAG_JUMP);
    CHECK(target->command_input_hold_start_valid == FLAG_JUMP);
    CHECK(target->command_input_hold_trigger_valid == FLAG_JUMP);
    CHECK(target->command_input_count == 0 && target->command_input_index == 0);
    CHECK(!target->input.reset_game);
    /* inputrefresh compares the surviving previous state with the backend's
     * current state; controller Jump released in this refresh still exists. */
    CHECK(((UINT64_C(0) | target->keys) - UINT64_C(0)) == FLAG_JUMP);

    target->keys = FLAG_ATTACK;
    target->newkeys = FLAG_JUMP;
    target->releasekeys = FLAG_ATTACK2;
    target->playkeys = FLAG_SPECIAL;
    target->command_input_count = 3;
    target->command_input_index = 3;
    target->command_input_history[2].press = FLAG_ATTACK;
    target->command_input_hold_start_valid = FLAG_ATTACK;
    target->input.reset_game = 1;
    player_input_cancel_native(target, UINT64_MAX, A_REC_PLAY);
    CHECK(target->keys == FLAG_ATTACK && target->newkeys == FLAG_JUMP);
    CHECK(target->releasekeys == FLAG_ATTACK2 && target->playkeys == FLAG_SPECIAL);
    CHECK(target->command_input_count == 3 && target->command_input_index == 3);
    CHECK(target->command_input_history[2].press == FLAG_ATTACK);
    CHECK(target->command_input_hold_start_valid == FLAG_ATTACK);
    CHECK(!target->input.reset_game);

    target->command_input_hold_start_valid = directions | FLAG_JUMP;
    target->command_input_hold_trigger_valid = directions | FLAG_JUMP;
    for(index = 0; index < COMMAND_INPUT_FLAG_COUNT; ++index)
        target->command_input_hold_start_time[index] =
            target->command_input_hold_trigger_time[index] = 123;
    player_input_cancel_native(target, FLAG_MOVELEFT, A_REC_REC);
    CHECK(target->command_input_hold_start_valid == FLAG_JUMP);
    CHECK(target->command_input_hold_trigger_valid == FLAG_JUMP);
    for(index = 0; index < COMMAND_INPUT_FLAG_COUNT; ++index)
    {
        uint64_t expected = directions & (UINT64_C(1) << index) ? 0 : 123;
        CHECK(target->command_input_hold_start_time[index] == expected);
        CHECK(target->command_input_hold_trigger_time[index] == expected);
    }
}

static void player_selection(ScriptVariant index, int expected)
{
    ScriptVariant property = {0}, value = {.vt = VT_INTEGER, .lVal = 765};
    ScriptVariant mode = {.vt = VT_INTEGER}, key = {0};
    ScriptVariant result = {0}, *output;
    ScriptVariant *properties[] = {&index, &property, &value};
    ScriptVariant *keys[] = {&index, &mode, &key};
    int state, button;

    prepare_players();
    memcpy(before, player, sizeof(before));
    CHECK(ScriptVariant_ParseStringConstant(&property, "score") == S_OK);
    output = &result;
    if(expected < 0)
    {
        CHECK(openbor_getplayerproperty(properties, &output, 2) == E_FAIL && output == NULL);
        output = &result;
        CHECK(openbor_changeplayerproperty(properties, &output, 3) == E_FAIL && output == NULL);
        CHECK(memcmp(before, player, sizeof(before)) == 0);
    }
    else
    {
        CHECK(openbor_getplayerproperty(properties, &output, 2) == S_OK);
        CHECK(output == &result && result.vt == VT_INTEGER && result.lVal == 100 + expected);
        output = &result;
        CHECK(openbor_changeplayerproperty(properties, &output, 3) == S_OK);
        before[expected].score = value.lVal;
        CHECK(memcmp(before, player, sizeof(before)) == 0);
    }
    for(state = 0; state < 3; ++state)
    {
        mode.lVal = state;
        for(button = 0; button < 6; ++button)
        {
            CHECK(ScriptVariant_ParseStringConstant(&key, attack_names[button]) == S_OK);
            output = &result;
            if(expected < 0)
            {
                CHECK(openbor_playerkeys(keys, &output, 3) == E_FAIL && output == NULL);
            }
            else
            {
                key_mask_t held = state == 1 ? player[expected].newkeys :
                                  state == 2 ? player[expected].releasekeys : player[expected].keys;
                CHECK(openbor_playerkeys(keys, &output, 3) == S_OK);
                CHECK(output == &result && result.vt == VT_INTEGER &&
                      result.lVal == (LONG)(held & attack_flags[button]));
            }
            ScriptVariant_Clear(&key);
        }
    }
    CHECK(memcmp(before, player, sizeof(before)) == 0);
    ScriptVariant_Clear(&property);
    ScriptVariant_Clear(&result);
}

static void selection_contract(void)
{
    const ScriptVariant invalid[] = {
        {.vt = VT_INTEGER, .lVal = -1}, {.vt = VT_INTEGER, .lVal = MAX_PLAYERS},
        {.vt = VT_INTEGER64, .llVal = -1}, {.vt = VT_INTEGER64, .llVal = MAX_PLAYERS},
        {.vt = VT_INTEGER64, .llVal = INT64_MIN}, {.vt = VT_INTEGER64, .llVal = INT64_MAX},
        {.vt = VT_INTEGER64, .llVal = INT64_C(4294967296)},
        {.vt = VT_UINTEGER64, .ullVal = MAX_PLAYERS}, {.vt = VT_UINTEGER64, .ullVal = UINT64_MAX},
        {.vt = VT_UINTEGER64, .ullVal = UINT64_C(4294967297)},
        {.vt = VT_DECIMAL, .dblVal = -1.0}, {.vt = VT_DECIMAL, .dblVal = MAX_PLAYERS},
        {.vt = VT_DECIMAL, .dblVal = NAN}, {.vt = VT_DECIMAL, .dblVal = INFINITY},
        {.vt = VT_DECIMAL, .dblVal = -INFINITY}, {.vt = VT_DECIMAL, .dblVal = 1e100}
    };
    ScriptVariant index = {0};
    unsigned i;
    for(i = 0; i < MAX_PLAYERS; ++i)
    {
        index.vt = VT_INTEGER; index.lVal = i; player_selection(index, i);
        index.vt = VT_INTEGER64; index.llVal = i; player_selection(index, i);
        index.vt = VT_UINTEGER64; index.ullVal = i; player_selection(index, i);
        index.vt = VT_DECIMAL; index.dblVal = i + 0.75; player_selection(index, i);
    }
    index.vt = VT_DECIMAL; index.dblVal = -0.5; player_selection(index, 0);
    for(i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) player_selection(invalid[i], -1);
    index.vt = VT_EMPTY; player_selection(index, 0);
    index.vt = VT_PTR; index.ptrVal = &player[1]; player_selection(index, 0);
    index.vt = VT_EMPTY;
    CHECK(ScriptVariant_ParseStringConstant(&index, "legacy default") == S_OK);
    player_selection(index, 0);
    ScriptVariant_Clear(&index);
}

/* Damon V. Caskey - 2026-11-29
 * Query through production string mapping so an omitted or misordered lookup
 * entry cannot pass merely because the engine's flag itself is correct. */
static key_mask_t query_keys(int player_index, int state, const char *first, const char *second)
{
    ScriptVariant index = {.vt = VT_INTEGER, .lVal = player_index};
    ScriptVariant mode = {.vt = VT_INTEGER, .lVal = state};
    ScriptVariant key1 = {0}, key2 = {0}, result = {0}, *output = &result;
    ScriptVariant *arguments[] = {&index, &mode, &key1, &key2};
    key_mask_t value;

    CHECK(ScriptVariant_ParseStringConstant(&key1, first) == S_OK);
    if(second) CHECK(ScriptVariant_ParseStringConstant(&key2, second) == S_OK);
    CHECK(openbor_playerkeys(arguments, &output, second ? 4 : 3) == S_OK);
    CHECK(output == &result && result.vt == VT_INTEGER);
    value = (key_mask_t)result.lVal;
    ScriptVariant_Clear(&key1);
    ScriptVariant_Clear(&key2);
    ScriptVariant_Clear(&result);
    return value;
}

static void extra_action_contract(void)
{
    const key_mask_t inputs[] = {FLAG_ATTACK5, FLAG_ATTACK6, FLAG_ATTACK5 | FLAG_ATTACK6};
    int active, state, combination, target;

    for(active = 0; active < MAX_PLAYERS; ++active)
    {
        for(state = 0; state < 3; ++state)
        {
            for(combination = 0; combination < 3; ++combination)
            {
                key_mask_t input = inputs[combination];
                memset(player, 0, sizeof(player));
                if(state == 1) player[active].newkeys = input;
                else if(state == 2) player[active].releasekeys = input;
                else player[active].keys = input;
                memcpy(before, player, sizeof(before));

                for(target = 0; target < MAX_PLAYERS; ++target)
                {
                    key_mask_t expected = target == active ? input : 0;
                    CHECK(query_keys(target, state, "attack5", NULL) == (expected & FLAG_ATTACK5));
                    CHECK(query_keys(target, state, "attack6", NULL) == (expected & FLAG_ATTACK6));
                    CHECK(query_keys(target, state, "anybutton", NULL) == expected);
                    /* Multiple names require every input and retain the legacy
                     * result of the final matching button. */
                    CHECK(query_keys(target, state, "attack5", "attack6") ==
                          (expected == (FLAG_ATTACK5 | FLAG_ATTACK6) ? FLAG_ATTACK6 : 0));
                    CHECK(query_keys(target, (state + 1) % 3, "anybutton", NULL) == 0);
                }
                CHECK(memcmp(before, player, sizeof(before)) == 0);

                memset(callbacks, 0, sizeof(callbacks));
                keyscriptrate = 1;
                for(target = 0; target < MAX_PLAYERS; ++target) execute_input_scripts(target);
                for(target = 0; target < MAX_PLAYERS; ++target)
                    CHECK(callbacks[target] == (unsigned)(target == active));

                if(state == 0)
                {
                    memset(callbacks, 0, sizeof(callbacks));
                    keyscriptrate = 0;
                    for(target = 0; target < MAX_PLAYERS; ++target) execute_input_scripts(target);
                    for(target = 0; target < MAX_PLAYERS; ++target) CHECK(callbacks[target] == 0);
                }
            }
        }
    }
}

static void constant_contract(void)
{
    const struct { const char *name; LONG value; } constants[] = {
        {"FLAG_ATTACK5", FLAG_ATTACK5}, {"FLAG_ATTACK6", FLAG_ATTACK6},
        {"SDID_ATTACK5", SDID_ATTACK5}, {"SDID_ATTACK6", SDID_ATTACK6},
        {"AJSPECIAL_KEY_ATTACK5", AJSPECIAL_KEY_ATTACK5},
        {"AJSPECIAL_KEY_ATTACK6", AJSPECIAL_KEY_ATTACK6},
        {"flag_attack5", FLAG_ATTACK5}, {"flag_attack6", FLAG_ATTACK6},
        {"FLAG_CONTROLKEYS", FLAG_CONTROLKEYS}, {"SDID_ESC", SDID_ESC},
        {"flag_controlkeys", FLAG_CONTROLKEYS}, {"sdid_esc", SDID_ESC},
        {"A_REC_STOP", A_REC_STOP}, {"A_REC_REC", A_REC_REC},
        {"A_REC_PLAY", A_REC_PLAY}, {"A_REC_FREE", A_REC_FREE},
        {"a_rec_stop", A_REC_STOP}, {"a_rec_rec", A_REC_REC},
        {"a_rec_play", A_REC_PLAY}, {"a_rec_free", A_REC_FREE},
        {"FLAG_ATTACK4", FLAG_ATTACK4}, {"SDID_JUMP", SDID_JUMP},
        {"AJSPECIAL_KEY_ATTACK4", AJSPECIAL_KEY_ATTACK4}
    };
    unsigned i;
    for(i = 0; i < sizeof(constants) / sizeof(constants[0]); ++i)
    {
        ScriptVariant name = {0}, result = {0}, *output = &result;
        ScriptVariant *arguments[] = {&name};
        CHECK(ScriptVariant_ParseStringConstant(&name, constants[i].name) == S_OK);
        CHECK(openbor_transconst(arguments, &output, 1) == S_OK);
        CHECK(output == &result && result.vt == VT_INTEGER && result.lVal == constants[i].value);
        ScriptVariant_Clear(&name);
        ScriptVariant_Clear(&result);
    }
}

int main(void)
{
    dispatch_contract();
    input_cancellation_contract();
    selection_contract();
    extra_action_contract();
    constant_contract();
    StrCache_Clear();
    printf("Controls script tests passed: %u checks; six attack inputs, named constants, player-local callbacks, held/new/released queries, index validation and legacy conversion.\n", checks);
    return 0;
}
