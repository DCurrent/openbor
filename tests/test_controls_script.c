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
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "scriptcommon.h"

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

s_player player[MAX_PLAYERS];
s_modelcache *model_cache;
int noshare, credits, keyscriptrate, BGHEIGHT;
entity *self, *textbox, *smartbomber;
uint64_t _time;
e_screen_status screen_status;
char *currentScene;
static s_level native_fixture_level;
s_level *level;
static s_set_entry native_fixture_set;
s_set_entry *levelsets = &native_fixture_set;
int current_set, endgame, _pause;
key_mask_t bothkeys, bothnewkeys;
static s_playercontrols native_fixture_controls[MAX_PLAYERS];
s_playercontrols *playercontrolpointers[MAX_PLAYERS];
static int input_tick_context, input_context_cancel_player;
static unsigned native_history_starts[MAX_PLAYERS], native_history_pushes[MAX_PLAYERS];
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

typedef enum e_input_script_fixture_action
{
    INPUT_SCRIPT_FIXTURE_NONE,
    INPUT_SCRIPT_FIXTURE_CONSUME_PLAYKEYS,
    INPUT_SCRIPT_FIXTURE_CONSUME_RELEASEKEYS,
    INPUT_SCRIPT_FIXTURE_END_TICK_CONTEXT,
    INPUT_SCRIPT_FIXTURE_PAUSE,
    INPUT_SCRIPT_FIXTURE_SCREEN
} e_input_script_fixture_action;

static e_input_script_fixture_action input_script_fixture_action;
static void change_player_mask(int index, const char *property, key_mask_t mask);
static void player_native_input_fence(s_player *acting_player);

int control_tick_context_active(void) { return input_tick_context; }

/* Command matching is independently tested. Count its writes here to prove
 * a context-ending InputAll cannot append history or reach later players. */
static key_mask_t command_input_resolve_direction(key_mask_t flags, const entity *acting_entity)
{ (void)acting_entity; return flags; }
static void command_input_hold_start_update(s_player *acting_player,
    key_mask_t pressed, uint64_t time)
{
    (void)pressed;
    (void)time;
    ++native_history_starts[acting_player - player];
}
static key_mask_t command_input_hold_trigger_collect(s_player *acting_player,
    key_mask_t held, uint64_t time)
{ (void)acting_player; (void)held; (void)time; return 0; }
static void command_input_history_push(s_player *acting_player,
    const s_command_input_event *event)
{ (void)event; ++native_history_pushes[acting_player - player]; }
static uint64_t command_input_history_expiration_time_get(const entity *acting_entity,
    uint64_t time)
{ (void)acting_entity; return time; }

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
    if(input_script_fixture_action == INPUT_SCRIPT_FIXTURE_CONSUME_PLAYKEYS)
        change_player_mask(index, "playkeys", 0);
    else if(input_script_fixture_action == INPUT_SCRIPT_FIXTURE_CONSUME_RELEASEKEYS)
        change_player_mask(index, "releasekeys", 0);
    else if(index == input_context_cancel_player &&
            input_script_fixture_action >= INPUT_SCRIPT_FIXTURE_END_TICK_CONTEXT)
    {
        if(input_script_fixture_action == INPUT_SCRIPT_FIXTURE_END_TICK_CONTEXT)
        {
            int target;
            input_tick_context = 0;
            for(target = 0; target < MAX_PLAYERS; ++target)
                player_native_input_fence(&player[target]);
        }
        else if(input_script_fixture_action == INPUT_SCRIPT_FIXTURE_PAUSE) _pause = 1;
        else screen_status |= IN_SCREEN_OPTIONS_MENU;
    }
}

/* Generated from the production definition by the runner. */
#include "controls_input_dispatch.inc"

/* Use the real property mapping and setter so explicit creator writes cannot
 * pass merely because the fixture directly updates the public player mask. */
static void change_player_mask(int index, const char *property, key_mask_t mask)
{
    ScriptVariant player_index = {.vt = VT_INTEGER, .lVal = index};
    ScriptVariant property_name = {0};
    ScriptVariant value = {.vt = VT_INTEGER, .lVal = (LONG)mask};
    ScriptVariant result = {0}, *output = &result;
    ScriptVariant *arguments[] = {&player_index, &property_name, &value};
    CHECK(ScriptVariant_ParseStringConstant(&property_name, property) == S_OK);
    CHECK(openbor_changeplayerproperty(arguments, &output, 3) == S_OK);
    ScriptVariant_Clear(&property_name);
    ScriptVariant_Clear(&result);
}

static void change_player_entity(int index, entity *replacement)
{
    ScriptVariant player_index = {.vt = VT_INTEGER, .lVal = index};
    ScriptVariant property_name = {0};
    ScriptVariant value = {.vt = VT_PTR, .ptrVal = replacement};
    ScriptVariant result = {0}, *output = &result;
    ScriptVariant *arguments[] = {&player_index, &property_name, &value};
    CHECK(ScriptVariant_ParseStringConstant(&property_name, "entity") == S_OK);
    CHECK(openbor_changeplayerproperty(arguments, &output, 3) == S_OK);
    ScriptVariant_Clear(&property_name);
    ScriptVariant_Clear(&result);
}

static void native_fixture_reset(void)
{
    int index;
    memset(player, 0, sizeof(player));
    memset(callbacks, 0, sizeof(callbacks));
    memset(native_fixture_controls, 0, sizeof(native_fixture_controls));
    memset(native_history_starts, 0, sizeof(native_history_starts));
    memset(native_history_pushes, 0, sizeof(native_history_pushes));
    for(index = 0; index < MAX_PLAYERS; ++index)
        playercontrolpointers[index] = &native_fixture_controls[index];
    native_fixture_set.maxplayers = MAX_PLAYERS;
    level = &native_fixture_level;
    current_set = endgame = input_tick_context = 0;
    _pause = 0;
    screen_status = IN_SCREEN_NONE;
    currentScene = NULL;
    smartbomber = textbox = NULL;
    input_context_cancel_player = 0;
    keyscriptrate = 0;
    input_script_fixture_action = INPUT_SCRIPT_FIXTURE_NONE;
}

static void native_callback_context_contract(void)
{
    int tick_context, cancel_player, index;
    e_input_script_fixture_action action;
    for(action = INPUT_SCRIPT_FIXTURE_END_TICK_CONTEXT;
        action <= INPUT_SCRIPT_FIXTURE_SCREEN; ++action)
    for(tick_context = 0; tick_context <= 1; ++tick_context)
        for(cancel_player = 0; cancel_player < MAX_PLAYERS; ++cancel_player)
        {
            native_fixture_reset();
            input_tick_context = tick_context;
            input_context_cancel_player = cancel_player;
            input_script_fixture_action = action;
            for(index = 0; index < MAX_PLAYERS; ++index)
            {
                native_fixture_controls[index].newkeyflags = FLAG_ATTACK;
                native_fixture_controls[index].releasedkeyflags = FLAG_ATTACK;
                player[index].newkeys = FLAG_JUMP;
            }
            inputrefresh_native(A_REC_STOP, 1);
            for(index = 0; index < MAX_PLAYERS; ++index)
            {
                unsigned callback_expected = !tick_context || index <= cancel_player;
                unsigned history_expected = !tick_context || index < cancel_player;
                CHECK(callbacks[index] == callback_expected);
                CHECK(native_history_starts[index] == history_expected);
                CHECK(native_history_pushes[index] == history_expected);
                if(tick_context && index > cancel_player)
                    CHECK(player[index].newkeys == FLAG_JUMP);
            }
            CHECK(!player_input_tick_context_valid());
            if(action == INPUT_SCRIPT_FIXTURE_END_TICK_CONTEXT)
            {
                CHECK(!player[cancel_player].native_input_pending.press);
                CHECK(!player[cancel_player].native_input_pending.release);
            }
        }
    native_fixture_reset();
}

/* Preserve production refresh ordering while excluding host collection and
 * command matching, whose own suites exercise those independent boundaries. */
static void native_fixture_refresh(int index, const s_playercontrols *controls,
    int playrecmode, int retain)
{
    s_player *target = &player[index];
    player_native_input_sync_entity(target);
    player_input_cancel_native(target, controls->cancelledkeyflags, playrecmode);
    player_input_refresh_native(target, controls, playrecmode, retain);
    execute_input_scripts(index);
    player_input_commit_native(target);
}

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

/* Damon V. Caskey - 2026-11-30
 * Each captured tap exposes fresh script edges once, while a native opportunity
 * may occur only after several refreshes with no logic or thinker work. */
static void native_fast_tap_contract(void)
{
    s_playercontrols controls = {0};
    s_player *target = &player[0];
    int skipped;
    native_fixture_reset();
    controls.newkeyflags = controls.releasedkeyflags = FLAG_ATTACK;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->keys == 0 && target->newkeys == FLAG_ATTACK);
    CHECK(target->releasekeys == FLAG_ATTACK && target->playkeys == FLAG_ATTACK);
    CHECK(target->native_input_pending.press == FLAG_ATTACK);
    CHECK(target->native_input_pending.release == FLAG_ATTACK);
    CHECK(query_keys(0, 0, "attack", NULL) == 0);
    CHECK(query_keys(0, 1, "attack", NULL) == FLAG_ATTACK);
    CHECK(query_keys(0, 2, "attack", NULL) == FLAG_ATTACK);
    CHECK(callbacks[0] == 1);

    controls.newkeyflags = controls.releasedkeyflags = 0;
    for(skipped = 0; skipped < THINK_SPEED; ++skipped)
    {
        native_fixture_refresh(0, &controls, A_REC_STOP, 1);
        CHECK(target->keys == 0 && target->newkeys == 0 && target->releasekeys == 0);
        CHECK(target->playkeys == FLAG_ATTACK && target->native_input_pending.press == FLAG_ATTACK);
        CHECK(target->native_input_pending.release == FLAG_ATTACK);
        CHECK(query_keys(0, 1, "attack", NULL) == 0);
        CHECK(query_keys(0, 2, "attack", NULL) == 0);
        CHECK(callbacks[0] == 1);
    }

    player_native_input_finish(target);
    CHECK(target->playkeys == 0 && target->native_input_pending.press == 0);
    CHECK(target->native_input_pending.release == 0);
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->playkeys == 0 && callbacks[0] == 1);

    /* Native cleanup does not rewrite this refresh's public script edges.
     * Subsequent catch-up opportunities see no native release to consume. */
    controls.newkeyflags = controls.releasedkeyflags = FLAG_ATTACK;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    player_native_input_finish(target);
    CHECK(target->releasekeys == FLAG_ATTACK && target->newkeys == FLAG_ATTACK);
    CHECK(target->native_input_pending.release == 0 && target->playkeys == 0);
    player_native_input_finish(target);
    CHECK(target->native_input_pending.release == 0 && target->playkeys == 0);

    /* Held, unconsumed presses are allowed to remain after the opportunity,
     * but its subsequent release must not create another pending press. */
    controls.keyflags = controls.newkeyflags = FLAG_JUMP;
    controls.releasedkeyflags = 0;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    player_native_input_finish(target);
    CHECK(target->playkeys == FLAG_JUMP && target->native_input_pending.press == 0);
    controls.keyflags = controls.newkeyflags = 0;
    controls.releasedkeyflags = FLAG_JUMP;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->playkeys == 0 && target->native_input_pending.press == 0);
    CHECK(target->native_input_pending.release == FLAG_JUMP);
}

static void native_script_authority_contract(void)
{
    s_playercontrols controls = {0};
    s_player *target = &player[0];
    native_fixture_reset();
    controls.newkeyflags = controls.releasedkeyflags = FLAG_ATTACK;
    input_script_fixture_action = INPUT_SCRIPT_FIXTURE_CONSUME_PLAYKEYS;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(callbacks[0] == 1 && target->newkeys == FLAG_ATTACK);
    CHECK(target->playkeys == 0 && target->native_input_pending.press == 0);
    input_script_fixture_action = INPUT_SCRIPT_FIXTURE_NONE;
    controls.newkeyflags = controls.releasedkeyflags = 0;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->playkeys == 0 && target->native_input_pending.press == 0);

    /* Key scripts run after the InputAll commit. Their real property setter
     * must remove the same pending press without a later refresh restoring it. */
    controls.newkeyflags = controls.releasedkeyflags = FLAG_ATTACK;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->playkeys == FLAG_ATTACK);
    change_player_mask(0, "playkeys", 0);
    CHECK(target->playkeys == 0 && target->native_input_pending.press == 0);
    controls.newkeyflags = controls.releasedkeyflags = 0;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->playkeys == 0);

    /* Public releasekeys is already zero on this later refresh. Writing the
     * same zero is nevertheless an explicit cancellation of native retention. */
    CHECK(target->releasekeys == 0 && target->native_input_pending.release == FLAG_ATTACK);
    change_player_mask(0, "releasekeys", 0);
    CHECK(target->releasekeys == 0 && target->native_input_pending.release == 0);
    player_input_commit_native(target);
    CHECK(target->native_input_pending.release == 0);
    change_player_mask(0, "releasekeys", FLAG_JUMP);
    CHECK(target->releasekeys == FLAG_JUMP && target->native_input_pending.release == FLAG_JUMP);
    player_native_input_finish(target);
    CHECK(target->releasekeys == FLAG_JUMP && target->native_input_pending.release == 0);

    input_script_fixture_action = INPUT_SCRIPT_FIXTURE_CONSUME_RELEASEKEYS;
    controls.newkeyflags = controls.releasedkeyflags = FLAG_ATTACK;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->releasekeys == 0 && target->native_input_pending.release == 0);
    CHECK(target->playkeys == FLAG_ATTACK);
    input_script_fixture_action = INPUT_SCRIPT_FIXTURE_NONE;
}

static void native_fence_contract(void)
{
    s_playercontrols controls = {0};
    s_player *target = &player[0];
    native_fixture_reset();
    controls.newkeyflags = controls.releasedkeyflags = FLAG_ATTACK;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    change_player_mask(0, "disablekeys", FLAG_ATTACK);
    CHECK(target->native_input_pending.press == 0 && target->native_input_pending.release == 0);
    player_native_input_finish(target);
    CHECK(target->playkeys == 0);
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->keys == 0 && target->newkeys == 0 && target->releasekeys == 0);
    CHECK(target->playkeys == 0 && target->native_input_pending.press == 0);
    CHECK(target->native_input_pending.release == 0);
    change_player_mask(0, "disablekeys", 0);

    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->playkeys == FLAG_ATTACK && target->native_input_pending.release == FLAG_ATTACK);
    target->input.reset_game = 1;
    target->command_input_count = target->command_input_index = 1;
    /* The completed old tap has no held bit to cancel. A reset still ends
     * that pending opportunity, while a fresh unaffected Jump survives. */
    CHECK(target->keys == 0 && controls.cancelledkeyflags == 0);
    controls.newkeyflags = controls.releasedkeyflags = FLAG_JUMP;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(!target->input.reset_game && target->command_input_count == 0);
    CHECK(target->playkeys == FLAG_JUMP && target->native_input_pending.press == FLAG_JUMP);
    CHECK(target->releasekeys == FLAG_JUMP && target->native_input_pending.release == FLAG_JUMP);

    controls.newkeyflags = controls.releasedkeyflags = 0;
    controls.cancelledkeyflags = FLAG_JUMP;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->playkeys == 0 && target->native_input_pending.press == 0);
    CHECK(target->releasekeys == 0 && target->native_input_pending.release == 0);
}

static void native_entity_contract(void)
{
    static entity first, replacement;
    s_playercontrols controls = {0};
    s_player *target = &player[0];
    native_fixture_reset();
    target->ent = &first;
    controls.keyflags = FLAG_JUMP;
    controls.newkeyflags = FLAG_ATTACK | FLAG_JUMP;
    controls.releasedkeyflags = FLAG_ATTACK;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->native_input_entity == &first && target->playkeys == (FLAG_ATTACK | FLAG_JUMP));
    target->ent = &replacement;
    player_native_input_sync_entity(target);
    CHECK(target->native_input_entity == &replacement && target->playkeys == FLAG_JUMP);
    CHECK(target->native_input_pending.press == 0 && target->native_input_pending.release == 0);

    native_fixture_reset();
    target->ent = &first;
    controls.keyflags = 0;
    controls.newkeyflags = controls.releasedkeyflags = FLAG_ATTACK;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    change_player_entity(0, &first);
    CHECK(target->playkeys == FLAG_ATTACK && target->native_input_pending.press == FLAG_ATTACK);
    change_player_entity(0, &replacement);
    CHECK(target->ent == &replacement && target->native_input_entity == &replacement);
    CHECK(target->playkeys == 0 && !target->native_input_retaining);
    CHECK(target->native_input_pending.press == 0 && target->native_input_pending.release == 0);
    player_input_commit_native(target);
    CHECK(target->native_input_pending.release == 0);
    change_player_entity(0, NULL);
    CHECK(target->ent == NULL && target->native_input_entity == NULL);
}

static void native_context_contract(void)
{
    s_playercontrols controls = {0};
    s_player *target = &player[0];
    native_fixture_reset();
    controls.newkeyflags = controls.releasedkeyflags = FLAG_ATTACK;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->native_input_pending.release == FLAG_ATTACK);
    controls.newkeyflags = controls.releasedkeyflags = FLAG_JUMP;
    native_fixture_refresh(0, &controls, A_REC_STOP, 0);
    CHECK(target->playkeys == FLAG_JUMP && target->newkeys == FLAG_JUMP);
    CHECK(target->releasekeys == FLAG_JUMP && !target->native_input_retaining);
    CHECK(target->native_input_pending.press == 0 && target->native_input_pending.release == 0);
    change_player_mask(0, "releasekeys", FLAG_ATTACK);
    player_input_commit_native(target);
    CHECK(target->releasekeys == FLAG_ATTACK && target->native_input_pending.release == 0);

    controls.newkeyflags = controls.releasedkeyflags = 0;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->keys == 0 && target->newkeys == 0 && target->releasekeys == 0);
    CHECK(target->playkeys == 0 && target->native_input_pending.press == 0);
    CHECK(target->native_input_pending.release == 0);
}

static void native_recorder_contract(void)
{
    s_playercontrols controls = {0};
    s_player *target = &player[0];
    native_fixture_reset();
    /* Later decoded INP10 records may contain only the retained playkeys
     * of a tap, with no new/held/release bit left in that record. */
    target->playkeys = FLAG_ATTACK;
    native_fixture_refresh(0, &controls, A_REC_PLAY, 1);
    CHECK(target->keys == 0 && target->newkeys == 0 && target->releasekeys == 0);
    CHECK(target->playkeys == FLAG_ATTACK && target->native_input_pending.press == FLAG_ATTACK);
    CHECK(callbacks[0] == 0);
    change_player_mask(0, "playkeys", 0);
    native_fixture_refresh(0, &controls, A_REC_PLAY, 1);
    CHECK(target->playkeys == 0 && target->native_input_pending.press == 0);

    target->playkeys = target->newkeys = target->releasekeys = FLAG_ATTACK;
    target->input.reset_game = 1;
    controls.cancelledkeyflags = FLAG_ATTACK;
    controls.newkeyflags = controls.releasedkeyflags = FLAG_JUMP;
    native_fixture_refresh(0, &controls, A_REC_PLAY, 1);
    CHECK(target->keys == 0 && !target->input.reset_game);
    CHECK(target->newkeys == (FLAG_ATTACK | FLAG_JUMP));
    CHECK(target->releasekeys == (FLAG_ATTACK | FLAG_JUMP));
    CHECK(target->playkeys == (FLAG_ATTACK | FLAG_JUMP));
    CHECK(target->native_input_pending.press == (FLAG_ATTACK | FLAG_JUMP));
    CHECK(target->native_input_pending.release == (FLAG_ATTACK | FLAG_JUMP));
    player_native_input_finish(target);
    CHECK(target->playkeys == 0 && target->native_input_pending.release == 0);
}

/* Reproduce the native acceptance point without invoking animation, sound,
 * or collision services: Attack was consumed, its ordinary charge timer was
 * started, and the scheduled native opportunity has finished. */
static void native_fixture_begin_charge(entity *actor, uint64_t time)
{
    s_playercontrols controls = {0};
    native_fixture_reset();
    memset(actor, 0, sizeof(*actor));
    player[0].ent = actor;
    _time = time;
    controls.keyflags = controls.newkeyflags = FLAG_ATTACK;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(player[0].native_input_pending.charge_eligible == 0);
    player[0].playkeys &= ~FLAG_ATTACK;
    player_native_input_charge_start(&player[0], actor);
    player_native_input_finish(&player[0]);
    CHECK(player[0].native_input_pending.charge_eligible == FLAG_ATTACK);
    CHECK(actor->stalltime == time);
}

/* Damon V. Caskey - 2026-11-30
 * An eligible held charge survives ordinary opportunities and waits for a
 * release. Explicit release cancellation and the script-writable stalltime
 * remain authoritative; finishing never clears that shared entity timer. */
static void native_charge_hold_contract(void)
{
    static entity actor;
    const uint64_t start = 10, duration = 20;
    s_playercontrols controls = {0};
    s_player *target = &player[0];
    native_fixture_begin_charge(&actor, start);
    controls.keyflags = FLAG_ATTACK;
    _time = start + duration;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->native_input_pending.charge_eligible == FLAG_ATTACK);
    CHECK(!player_native_input_charge_ready(target, &actor, duration));
    controls.keyflags = 0;
    controls.releasedkeyflags = FLAG_ATTACK;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->native_input_pending.release == FLAG_ATTACK);
    CHECK(!player_native_input_charge_ready(target, &actor, duration));
    ++_time;
    CHECK(player_native_input_charge_ready(target, &actor, duration));
    change_player_mask(0, "releasekeys", 0);
    CHECK(!player_native_input_charge_ready(target, &actor, duration));
    change_player_mask(0, "releasekeys", FLAG_ATTACK);
    CHECK(player_native_input_charge_ready(target, &actor, duration));

    actor.stalltime = _time;
    CHECK(!player_native_input_charge_ready(target, &actor, duration));
    actor.stalltime = start;
    CHECK(player_native_input_charge_ready(target, &actor, duration));
    actor.stalltime = 0;
    CHECK(!player_native_input_charge_ready(target, &actor, duration));
    actor.stalltime = _time + 1;
    CHECK(!player_native_input_charge_ready(target, &actor, duration));
    actor.stalltime = start;

    controls.releasedkeyflags = 0;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->releasekeys == 0 && target->native_input_pending.release == FLAG_ATTACK);
    CHECK(player_native_input_charge_ready(target, &actor, duration));
    player_native_input_finish(target);
    CHECK(target->native_input_pending.charge_eligible == 0);
    CHECK(!player_native_input_charge_ready(target, &actor, duration));
    CHECK(actor.stalltime == start);
}

static void native_charge_cancelled_tap_contract(void)
{
    static entity actor;
    const uint64_t start = 10, duration = 20, later = 100;
    s_playercontrols controls = {0};
    s_player *target = &player[0];
    native_fixture_begin_charge(&actor, start);
    _time = later;
    controls.keyflags = FLAG_ATTACK;
    target->input.reset_game = 1;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->native_input_pending.charge_eligible == 0);
    CHECK(actor.stalltime == start);

    /* The cancelled hold left an old shared timer. The complete new tap must
     * perform its ordinary press, never spend that timer as a charged release. */
    controls.keyflags = 0;
    controls.newkeyflags = controls.releasedkeyflags = FLAG_ATTACK;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(target->playkeys == FLAG_ATTACK && target->native_input_pending.release == FLAG_ATTACK);
    CHECK(actor.stalltime == start && later - start > duration);
    CHECK(!player_native_input_charge_ready(target, &actor, duration));
    target->playkeys &= ~FLAG_ATTACK;
    player_native_input_charge_start(target, &actor);
    CHECK(actor.stalltime == later && target->native_input_pending.charge_eligible == 0);
    CHECK(!player_native_input_charge_ready(target, &actor, 0));
    player_native_input_finish(target);

    /* Release/repress ordering is coalesced at this native mask boundary.
     * Fresh presses start over, then their still-held keys may earn a new charge. */
    native_fixture_begin_charge(&actor, start);
    _time = later;
    controls.keyflags = controls.newkeyflags = controls.releasedkeyflags = FLAG_ATTACK;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(!player_native_input_charge_ready(target, &actor, duration));
    target->playkeys &= ~FLAG_ATTACK;
    player_native_input_charge_start(target, &actor);
    player_native_input_finish(target);
    CHECK(actor.stalltime == later && target->native_input_pending.charge_eligible == FLAG_ATTACK);
    _time = later + duration + 1;
    controls.keyflags = controls.newkeyflags = 0;
    native_fixture_refresh(0, &controls, A_REC_STOP, 1);
    CHECK(player_native_input_charge_ready(target, &actor, duration));
}

static void native_charge_fence_contract(void)
{
    typedef enum e_charge_fence_fixture
    {
        CHARGE_FENCE_CONTEXT,
        CHARGE_FENCE_SOURCE_CANCEL,
        CHARGE_FENCE_DISABLED,
        CHARGE_FENCE_ENTITY_SETTER,
        CHARGE_FENCE_ENTITY_SYNC,
        CHARGE_FENCE_NO_RETENTION,
        CHARGE_FENCE_END
    } e_charge_fence_fixture;
    static entity actor, replacement;
    const uint64_t start = 10;
    s_player *target = &player[0];
    e_charge_fence_fixture fence;
    for(fence = CHARGE_FENCE_CONTEXT; fence < CHARGE_FENCE_END; ++fence)
    {
        s_playercontrols controls = {0};
        native_fixture_begin_charge(&actor, start);
        switch(fence)
        {
            case CHARGE_FENCE_CONTEXT:
                player_native_input_fence(target);
                break;
            case CHARGE_FENCE_SOURCE_CANCEL:
                player_input_cancel_native(target, FLAG_ATTACK, A_REC_STOP);
                break;
            case CHARGE_FENCE_DISABLED:
                change_player_mask(0, "disablekeys", FLAG_ATTACK);
                break;
            case CHARGE_FENCE_ENTITY_SETTER:
                change_player_entity(0, &replacement);
                break;
            case CHARGE_FENCE_ENTITY_SYNC:
                target->ent = &replacement;
                player_native_input_sync_entity(target);
                break;
            case CHARGE_FENCE_NO_RETENTION:
                controls.keyflags = FLAG_ATTACK;
                native_fixture_refresh(0, &controls, A_REC_STOP, 0);
                break;
            default:
                CHECK(0);
        }
        CHECK(target->native_input_pending.charge_eligible == 0);
        CHECK(actor.stalltime == start);
    }
    _time = 0;
}

static void frozen_player_argument_contract(void)
{
    static entity subject, unrelated;
    const uint64_t current_tick = 100;
    memset(&subject, 0, sizeof(subject));
    memset(&unrelated, 0, sizeof(unrelated));
    subject.modeldata.type = unrelated.modeldata.type = TYPE_PLAYER;
    textbox = smartbomber = NULL;
    self = &unrelated;
    _time = current_tick;
    subject.frozen = 1;
    subject.freezetime = current_tick + 1;
    CHECK(is_frozen(&subject));
    subject.frozen = 0;
    unrelated.frozen = 1;
    unrelated.freezetime = current_tick + 1;
    CHECK(!is_frozen(&subject));
    self = NULL;
    CHECK(!is_frozen(&subject));
    subject.frozen = 1;
    subject.freezetime = current_tick;
    CHECK(!is_frozen(&subject));
    subject.frozen = 0;
    textbox = &unrelated;
    CHECK(is_frozen(&subject));
    subject.modeldata.type = TYPE_TEXTBOX;
    CHECK(!is_frozen(&subject));
    subject.modeldata.type = TYPE_PLAYER;
    textbox = NULL;
    smartbomber = &unrelated;
    CHECK(is_frozen(&subject));
    smartbomber = &subject;
    CHECK(!is_frozen(&subject));
    self = textbox = smartbomber = NULL;
    _time = 0;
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
    native_fast_tap_contract();
    native_script_authority_contract();
    native_fence_contract();
    native_entity_contract();
    native_context_contract();
    native_recorder_contract();
    native_callback_context_contract();
    native_charge_hold_contract();
    native_charge_cancelled_tap_contract();
    native_charge_fence_contract();
    frozen_player_argument_contract();
    constant_contract();
    StrCache_Clear();
    printf("Controls script tests passed: %u checks; player APIs, native opportunity retention, authoritative script writes, lifecycle fences and recorded taps.\n", checks);
    return 0;
}
