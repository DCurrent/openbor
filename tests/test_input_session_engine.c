/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Run production creator-control, source-admission and tick-retirement
 * helpers against controlled host services. Session ownership and file
 * transactions have their own real-backend fixtures; these checks cover the
 * engine boundary where EOF, callback reentrancy and native history meet.
 */
#include "openbor.h"
#include "source/openborscript/input_recording.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#undef printf

s_player player[MAX_PLAYERS];
static s_playercontrols fixture_controls[MAX_PLAYERS];
s_playercontrols *playercontrolpointers[MAX_PLAYERS];
static s_level fixture_level;
s_level *level;
static entity fixture_entity;
static a_playrecstatus fixture_recorder;
a_playrecstatus *playrecstatus = &fixture_recorder;
uint64_t _time;
e_screen_status screen_status;
char *currentScene;
key_mask_t bothkeys, bothnewkeys;
int _pause, endgame, goto_mainmenu_flag;
static Script input_session_script;
static Script other_script;
Script *pcurrentscript;
static s_savelevel fixture_save;
s_savelevel *savelevel = &fixture_save;
s_savedata savedata;
s_global_sample global_sample_list;
int saveslot, num_difficulties, noshare;
static key_mask_t fixture_menu_button;
static unsigned menu_updates;

/* Test-owned placeholder: bridge adapters may pass but never dereference an
 * opaque session. Real session lifecycle is tested by its separate fixture. */
struct s_input_recording_session
{
    int identity;
};
static s_input_recording_session fixture_session;
static s_input_source_status fixture_source;
static e_input_replay_result prepare_result;
static e_input_recording_session_result command_result;
static int fixture_context, fail_context, fail_finish;
static int eof_on_finish, detach_on_stop_failure;
static unsigned checks, callbacks, timers, preparations, live_captures;
static unsigned applications, native_calls, key_calls, commits;
static unsigned clears, shutdowns, reset_calls, record_calls, play_calls, stop_calls;
static int relative_argument;
static void (*control_action)(void);

typedef struct s_fixture_locals
{
    int can_start;
    int in_game;
    int blocked;
    e_input_replay_result input_result;
} s_fixture_locals;

static s_fixture_locals callback_locals;
#define CHECK(value) do { ++checks; assert(value); } while(0)

static void player_input_system_init(void);
static void inputrefresh_native(int playrecmode, int retain_native);
static void inputrefresh_game(int playrecmode, int retain_native);
static int player_input_tick_context_valid(void);
u32 getinterval(void);
void execute_keyscripts(void);
int playRecordedInputs(void);
int stopRecordInputs(void);
static void fixture_menu_text(int font, int column, int line,
    const char *format, ...);

/* Keep the real load-menu control flow and state lifetime. Its text layout
 * and sound output are unrelated to gameplay admission in this fixture. */
#undef _menutext
#undef _menutextm
#undef Tr
#define Tr(text) (text)
#define _menutext(...) fixture_menu_text(__VA_ARGS__)
#define _menutextm(font, line, shift, ...) fixture_menu_text(font, shift, line, __VA_ARGS__)

#include "input_session_engine.inc"

static void fixture_reset(void)
{
    int index;
    memset(player, 0, sizeof(player));
    memset(fixture_controls, 0, sizeof(fixture_controls));
    memset(&fixture_source, 0, sizeof(fixture_source));
    memset(&input_session_control, 0, sizeof(input_session_control));
    memset(&callback_locals, 0, sizeof(callback_locals));
    memset(&fixture_recorder, 0, sizeof(fixture_recorder));
    memset(&fixture_save, 0, sizeof(fixture_save));
    fixture_save.flag = 1;
    fixture_save.level = 1;
    num_difficulties = 1;
    saveslot = noshare = 0;
    fixture_menu_button = FLAG_ATTACK;
    menu_updates = 0;
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        playercontrolpointers[index] = &fixture_controls[index];
    }
    level = &fixture_level;
    _time = 100;
    _pause = endgame = goto_mainmenu_flag = 0;
    screen_status = IN_SCREEN_NONE;
    currentScene = NULL;
    fixture_context = fail_context = fail_finish = 0;
    eof_on_finish = detach_on_stop_failure = 0;
    fixture_source.idle = 1;
    fixture_source.playback_context_current = 1;
    prepare_result = INPUT_REPLAY_READY;
    command_result = INPUT_SESSION_OK;
    input_session_control.input_result = INPUT_REPLAY_READY;
    input_session_script.initialized = 1;
    pcurrentscript = NULL;
    callbacks = timers = preparations = live_captures = 0;
    applications = native_calls = key_calls = commits = 0;
    clears = shutdowns = reset_calls = record_calls = play_calls = stop_calls = 0;
    bothkeys = bothnewkeys = 0;
    relative_argument = -1;
    player_input_legacy_draining = 0;
    control_action = NULL;
}

bool Script_IsInitialized(Script *script)
{
    return script->initialized != 0;
}

void ScriptVariant_Init(ScriptVariant *value)
{
    memset(value, 0, sizeof(*value));
}

void ScriptVariant_ChangeType(ScriptVariant *value, VARTYPE type)
{
    value->vt = type;
}

void ScriptVariant_Clear(ScriptVariant *value)
{
    value->vt = VT_EMPTY;
}

int Varlist_SetByName(Varlist *variables, char *name, ScriptVariant *value)
{
    (void)variables;
    CHECK(value->vt == VT_INTEGER);
    if(!strcmp(name, "can_start")) callback_locals.can_start = value->lVal;
    else if(!strcmp(name, "in_game")) callback_locals.in_game = value->lVal;
    else if(!strcmp(name, "blocked")) callback_locals.blocked = value->lVal;
    else if(!strcmp(name, "input_result")) callback_locals.input_result = value->lVal;
    else CHECK(0);
    return 1;
}

int Script_Execute(Script *script)
{
    Script *previous = pcurrentscript;
    CHECK(script == &input_session_script);
    pcurrentscript = script;
    ++callbacks;
    if(control_action) control_action();
    pcurrentscript = previous;
    return 1;
}

static void player_input_system_init(void)
{
}

u32 getinterval(void)
{
    ++timers;
    return 1;
}

void spriteq_clear(void)
{
    ++clears;
}

static void fixture_menu_text(int font, int column, int line,
    const char *format, ...)
{
    (void)font;
    (void)column;
    (void)line;
    (void)format;
}

int loadGameFile(void)
{
    return 1;
}

void getPakName(char *name, int type)
{
    CHECK(type == 0);
    strcpy(name, "fixture-save");
}

int sound_play_sample(int sample, unsigned int priority, int left,
    int right, unsigned int speed)
{
    (void)sample;
    (void)priority;
    (void)left;
    (void)right;
    (void)speed;
    return 1;
}

void update(int ingame, int usevwait)
{
    s_player_input_update input_update;
    CHECK(ingame == 0 && usevwait == 0);
    CHECK(screen_status & IN_SCREEN_LOAD_GAME_MENU);
    CHECK(++menu_updates == 1);
    CHECK(player_input_session_prepare_update(&input_update, ingame));
    CHECK(!input_update.tick_driven && !callback_locals.can_start);
    bothnewkeys = fixture_menu_button;
}

void borShutdown(int status, const char *message, ...)
{
    CHECK(status == 1 && message);
    ++shutdowns;
}

int playRecordedInputs(void)
{
    return 1;
}

int stopRecordInputs(void)
{
    playrecstatus->status = A_REC_STOP;
    return 1;
}

void control_get_input_source_status(s_input_source_status *status)
{
    *status = fixture_source;
}

int control_input_playback_active(void)
{
    return fixture_source.playback_selected;
}

int control_set_tick_context(int enabled)
{
    if(fail_context || fixture_source.source_failed) return 0;
    fixture_context = enabled;
    if(!enabled) fixture_source.playback_context_current = 0;
    return 1;
}

int control_tick_context_active(void)
{
    return fixture_context && !fixture_source.source_failed;
}

e_input_replay_result control_prepare_tick_input(s_playercontrols **controls, int count)
{
    CHECK(controls == playercontrolpointers && count == MAX_PLAYERS);
    ++preparations;
    if(fixture_source.source_failed) return INPUT_REPLAY_ERROR;
    if(!fixture_source.playback_selected) ++live_captures;
    return prepare_result;
}

e_input_replay_result control_begin_tick_input(s_playercontrols **controls, int count,
    uint64_t world_time, uint64_t *tick_id, uint64_t *context_id)
{
    CHECK(controls == playercontrolpointers && count == MAX_PLAYERS);
    CHECK(world_time == _time && fixture_source.idle);
    if(prepare_result != INPUT_REPLAY_READY) return prepare_result;
    ++applications;
    fixture_source.idle = 0;
    *tick_id = 7;
    *context_id = 3;
    return INPUT_REPLAY_READY;
}

int control_finish_tick_input(e_input_tick_outcome outcome, uint64_t world_time)
{
    CHECK(!fixture_source.idle && world_time == _time);
    CHECK(outcome == INPUT_TICK_ADVANCED || outcome == INPUT_TICK_CONTEXT_RETIRED);
    ++commits;
    fixture_source.idle = 1;
    if(fail_finish)
    {
        fixture_source.source_failed = 1;
        return 0;
    }
    if(eof_on_finish) prepare_result = INPUT_REPLAY_EOF;
    return 1;
}

static void inputrefresh_native(int playrecmode, int retain_native)
{
    CHECK(playrecmode == A_REC_STOP && retain_native);
    ++native_calls;
}

static void inputrefresh_game(int playrecmode, int retain_native)
{
    (void)playrecmode;
    (void)retain_native;
    ++native_calls;
}

void execute_keyscripts(void)
{
    ++key_calls;
}

e_input_recording_session_result input_recording_session_reset_live(
    s_input_recording_session *session, s_playercontrols **controls,
    int count, uint64_t world_time, int relative_supported)
{
    CHECK(session == &fixture_session && controls == playercontrolpointers);
    CHECK(count == MAX_PLAYERS && world_time == _time);
    ++reset_calls;
    relative_argument = relative_supported;
    if(command_result == INPUT_SESSION_OK)
    {
        fixture_source.source_failed = 0;
        fixture_context = 1;
        prepare_result = INPUT_REPLAY_READY;
    }
    return command_result;
}

e_input_recording_session_result input_recording_session_start_recording(
    s_input_recording_session *session, s_playercontrols **controls, int count)
{
    CHECK(session == &fixture_session && controls == playercontrolpointers);
    CHECK(count == MAX_PLAYERS);
    ++record_calls;
    return command_result;
}

e_input_recording_session_result input_recording_session_start_playback(
    s_input_recording_session *session, s_playercontrols **controls, int count,
    uint64_t world_time)
{
    CHECK(session == &fixture_session && controls == playercontrolpointers);
    CHECK(count == MAX_PLAYERS && world_time == _time);
    ++play_calls;
    if(command_result == INPUT_SESSION_OK)
    {
        fixture_source.playback_selected = 1;
        fixture_source.playback_context_current = 1;
        fixture_context = 1;
    }
    return command_result;
}

e_input_recording_session_result input_recording_session_stop_playback(
    s_input_recording_session *session)
{
    CHECK(session == &fixture_session);
    ++stop_calls;
    if(command_result == INPUT_SESSION_OK || detach_on_stop_failure)
    {
        fixture_source.playback_selected = 0;
        fixture_context = 0;
        prepare_result = INPUT_REPLAY_READY;
        fixture_source.source_failed = command_result != INPUT_SESSION_OK;
    }
    return command_result;
}

static void enter_control_scope(void)
{
    input_session_control.active = 1;
    input_session_control.in_game = 1;
    pcurrentscript = &input_session_script;
}

static void leave_control_scope(void)
{
    input_session_control.active = 0;
    pcurrentscript = NULL;
}

static void stop_action(void)
{
    CHECK(input_recording_script_stop_playback(&fixture_session) == command_result);
}

static void reset_blocked_action(void)
{
    if(callback_locals.blocked)
    {
        CHECK(input_recording_script_reset_live(&fixture_session, 0) == command_result);
    }
}

static void reset_and_record_action(void)
{
    CHECK(callback_locals.can_start);
    CHECK(input_recording_script_reset_live(&fixture_session, 0) == INPUT_SESSION_OK);
    CHECK(input_recording_script_start_recording(&fixture_session) == INPUT_SESSION_OK);
}

static void test_real_screen_flags_allow_gameplay_start(void)
{
    const e_screen_status gameplay_screens[] =
    {
        IN_SCREEN_MENU | IN_SCREEN_GAME_START_MENU,
        IN_SCREEN_MENU,
        IN_SCREEN_TITLE,
        IN_SCREEN_SHOW_GO_ARROW
    };
    s_player_input_update update;
    size_t index;

    for(index = 0; index < sizeof(gameplay_screens) / sizeof(gameplay_screens[0]); ++index)
    {
        fixture_reset();
        screen_status = gameplay_screens[index];
        CHECK(check_in_screen());
        control_action = reset_and_record_action;
        CHECK(player_input_session_prepare_update(&update, 1));
        CHECK(callback_locals.can_start && callback_locals.in_game);
        CHECK(reset_calls == 1 && record_calls == 1 && live_captures == 1);
        CHECK(update.tick_driven && !native_calls && !input_session_control.blocked);
        CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
        CHECK(player_input_tick_context_valid() && applications == 1);
        ++_time;
        CHECK(player_input_commit_tick(&update, INPUT_TICK_ADVANCED) == INPUT_REPLAY_READY);
    }

    fixture_reset();
    screen_status = IN_SCREEN_MENU | IN_SCREEN_GAME_START_MENU;
    CHECK(player_input_session_prepare_update(&update, 0));
    CHECK(!callback_locals.can_start && !callback_locals.in_game);
    CHECK(!update.tick_driven && !reset_calls && !record_calls && !applications);

    /* This script-opened menu keeps ingame == 1 to draw its loaded level,
     * even when pause is false. Its real screen flag is an active UI gate. */
    fixture_reset();
    screen_status = IN_SCREEN_MENU | IN_SCREEN_OPTIONS_MENU;
    CHECK(check_in_screen() && !_pause);
    CHECK(player_input_session_prepare_update(&update, 1));
    CHECK(!callback_locals.can_start && callback_locals.in_game);
    CHECK(!update.tick_driven && !reset_calls && !record_calls && !applications);
}

static void test_load_menu_releases_its_screen_flag(void)
{
    s_player_input_update input_update;
    const e_screen_status ancestors = IN_SCREEN_MENU | IN_SCREEN_GAME_START_MENU;
    fixture_reset();
    screen_status = ancestors;
    CHECK(load_saved_game() == 0);
    CHECK(menu_updates == 1 && screen_status == ancestors);
    CHECK(bothnewkeys == FLAG_ATTACK); /* Preserve the original success masks. */
    CHECK(player_input_session_prepare_update(&input_update, 1));
    CHECK(callback_locals.can_start && input_update.tick_driven);

    fixture_reset();
    screen_status = ancestors;
    fixture_menu_button = FLAG_ESC;
    CHECK(load_saved_game() == -1);
    CHECK(menu_updates == 1 && screen_status == ancestors && !bothnewkeys);
}

static void test_eof_control_and_explicit_return(void)
{
    s_player_input_update update;
    unsigned previous_preparations;
    fixture_reset();
    fixture_source.playback_selected = 1;
    fixture_context = 1;
    prepare_result = INPUT_REPLAY_EOF;
    CHECK(!player_input_session_prepare_update(&update, 1));
    CHECK(input_session_control.blocked && fixture_source.playback_selected);
    CHECK(input_session_control.input_result == INPUT_REPLAY_EOF);
    CHECK(callbacks == 1 && timers == 1 && clears == 1 && !shutdowns);
    CHECK(!applications && !native_calls && !key_calls && !live_captures);

    CHECK(!player_input_session_prepare_update(&update, 1));
    CHECK(callback_locals.blocked && callback_locals.input_result == INPUT_REPLAY_EOF);
    CHECK(callbacks == 2 && timers == 2 && clears == 2);
    previous_preparations = preparations;
    control_action = stop_action;
    CHECK(!player_input_session_prepare_update(&update, 1));
    CHECK(!fixture_source.playback_selected && preparations == previous_preparations);
    CHECK(!input_session_control.blocked && input_session_control.input_result == INPUT_REPLAY_READY);
    CHECK(timers == 3 && clears == 3 && !live_captures && !applications);

    /* Repeating stop is harmless and cannot keep deferring admission or erase
     * pending native input after the explicit live transition completed. */
    player[0].native_input_pending.press = FLAG_ATTACK;
    CHECK(player_input_session_prepare_update(&update, 1));
    CHECK(!callback_locals.blocked && callback_locals.input_result == INPUT_REPLAY_READY);
    CHECK(live_captures == 1 && timers == 4 && !native_calls);
    CHECK(player[0].native_input_pending.press == FLAG_ATTACK);
    CHECK(!input_recording_script_commands_allowed());
}

static void test_error_recovery_and_legacy_policy(void)
{
    s_player_input_update update;
    fixture_reset();
    fixture_source.source_failed = 1;
    CHECK(!player_input_session_prepare_update(&update, 1));
    CHECK(input_session_control.blocked && !shutdowns && clears == 1);
    CHECK(input_session_control.input_result == INPUT_REPLAY_ERROR);
    control_action = reset_blocked_action;
    CHECK(!player_input_session_prepare_update(&update, 1));
    CHECK(callback_locals.blocked && callback_locals.input_result == INPUT_REPLAY_ERROR);
    CHECK(reset_calls == 1 && !input_session_control.blocked && !live_captures);
    CHECK(player_input_session_prepare_update(&update, 1));
    CHECK(reset_calls == 1 && live_captures == 1 && timers == 3);

    fixture_reset();
    input_session_script.initialized = 0;
    fixture_source.source_failed = 1;
    CHECK(!player_input_session_prepare_update(&update, 1));
    CHECK(shutdowns == 1 && callbacks == 0 && timers == 1);

    fixture_reset();
    fail_context = 1;
    player_input_end_tick_context();
    CHECK(shutdowns == 1); /* Standalone/menu fences stay fatal. */
}

static void test_policy_error_requires_explicit_recovery(void)
{
    s_player_input_update update;
    unsigned previous_preparations;
    fixture_reset();
    fixture_source.playback_selected = 1;
    fixture_context = 1;
    _pause = 1;
    CHECK(!player_input_session_prepare_update(&update, 1));
    CHECK(input_session_control.blocked && !fixture_source.source_failed);
    CHECK(input_session_control.input_result == INPUT_REPLAY_ERROR);
    previous_preparations = preparations;
    _pause = 0;
    CHECK(!player_input_session_prepare_update(&update, 1));
    CHECK(preparations == previous_preparations && !applications && !live_captures);
    CHECK(callback_locals.blocked && callback_locals.input_result == INPUT_REPLAY_ERROR);
    control_action = stop_action;
    CHECK(!player_input_session_prepare_update(&update, 1));
    CHECK(!input_session_control.blocked && !fixture_source.playback_selected);
    CHECK(player_input_session_prepare_update(&update, 1));
    CHECK(live_captures == 1 && !shutdowns);
}

static void test_failed_return_retains_recovery(void)
{
    s_player_input_update update;
    fixture_reset();
    fixture_source.playback_selected = 1;
    fixture_context = 1;
    prepare_result = INPUT_REPLAY_EOF;
    CHECK(!player_input_session_prepare_update(&update, 1));
    command_result = INPUT_SESSION_BACKEND_ERROR;
    detach_on_stop_failure = 1;
    control_action = stop_action;
    CHECK(!player_input_session_prepare_update(&update, 1));
    CHECK(!fixture_source.playback_selected && fixture_source.source_failed);
    CHECK(input_session_control.blocked && input_session_control.input_result == INPUT_REPLAY_ERROR);
    CHECK(!live_captures && !shutdowns);
    command_result = INPUT_SESSION_OK;
    control_action = reset_blocked_action;
    CHECK(!player_input_session_prepare_update(&update, 1));
    CHECK(!input_session_control.blocked && !fixture_source.source_failed);
    CHECK(!live_captures);
    CHECK(player_input_session_prepare_update(&update, 1));
    CHECK(live_captures == 1);
}

static void test_explicit_failed_backend_recovery_in_menu(void)
{
    s_player_input_update update;
    fixture_reset();
    level = NULL;
    fixture_source.source_failed = 1;
    CHECK(!player_input_session_prepare_update(&update, 0));
    CHECK(input_session_control.blocked && !callback_locals.can_start);
    control_action = reset_blocked_action;
    CHECK(!player_input_session_prepare_update(&update, 0));
    CHECK(reset_calls == 1 && !fixture_source.source_failed);
    CHECK(!input_session_control.blocked && !native_calls && timers == 2);
    CHECK(player_input_session_prepare_update(&update, 0));
    CHECK(!fixture_context && native_calls == 1 && !applications);
    CHECK(_time == 100 && level == NULL && !shutdowns);
}

static void test_explicit_stop_after_external_teardown(void)
{
    s_player_input_update update;
    fixture_reset();
    fixture_source.playback_selected = 1;
    fixture_context = 1;
    prepare_result = INPUT_REPLAY_EOF;
    CHECK(!player_input_session_prepare_update(&update, 1));
    CHECK(input_session_control.blocked);

    /* Complete player/world teardown can release the cursor before a menu's
     * next control callback. Stop still acknowledges the retained terminal
     * boundary, although there is no source left to detach. */
    fixture_source.playback_selected = 0;
    fixture_context = 0;
    prepare_result = INPUT_REPLAY_READY;
    level = NULL;
    player[0].native_input_pending.press = FLAG_ATTACK;
    control_action = stop_action;
    CHECK(!player_input_session_prepare_update(&update, 0));
    CHECK(!callback_locals.can_start && !input_session_control.blocked);
    CHECK(!native_calls && timers == 2 && !shutdowns);
    CHECK(player[0].native_input_pending.press == FLAG_ATTACK);
    CHECK(player_input_session_prepare_update(&update, 0));
    CHECK(!callback_locals.blocked && native_calls == 1 && timers == 3);
    CHECK(player[0].native_input_pending.press == FLAG_ATTACK);
}

static void recursive_action(void)
{
    s_player_input_update nested;
    unsigned previous_timers = timers, previous_callbacks = callbacks;
    unsigned previous_preparations = preparations;
    CHECK(input_recording_script_commands_allowed());
    CHECK(!player_input_session_prepare_update(&nested, 1));
    CHECK(timers == previous_timers && callbacks == previous_callbacks);
    CHECK(preparations == previous_preparations);
    pcurrentscript = &other_script;
    CHECK(!input_recording_script_commands_allowed());
    CHECK(input_recording_script_reset_live(&fixture_session, 0) == INPUT_SESSION_BUSY);
    pcurrentscript = &input_session_script;
    CHECK(input_recording_script_commands_allowed());
}

static void test_callback_scope_and_tick_refusal(void)
{
    s_player_input_update update;
    fixture_reset();
    control_action = recursive_action;
    CHECK(player_input_session_prepare_update(&update, 1));
    CHECK(callbacks == 1 && timers == 1 && preparations == 1 && !reset_calls);
    CHECK(callback_locals.can_start && callback_locals.in_game);
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
    CHECK(!fixture_source.idle && applications == 1 && native_calls == 1 && key_calls == 1);
    CHECK(input_recording_script_reset_live(&fixture_session, 0) == INPUT_SESSION_BUSY);
    CHECK(input_recording_script_start_recording(&fixture_session) == INPUT_SESSION_BUSY);
    CHECK(input_recording_script_start_playback(&fixture_session) == INPUT_SESSION_BUSY);
    CHECK(input_recording_script_stop_playback(&fixture_session) == INPUT_SESSION_BUSY);
    CHECK(!reset_calls && !record_calls && !play_calls && !stop_calls);
    CHECK(!fixture_source.idle && update.active_tick);
    ++_time;
    CHECK(player_input_commit_tick(&update, INPUT_TICK_ADVANCED) == INPUT_REPLAY_READY);
}

static void require_start_refusal(void)
{
    CHECK(!player_input_session_can_start());
    CHECK(input_recording_script_reset_live(&fixture_session, 0) == INPUT_SESSION_INVALID_STATE);
    CHECK(input_recording_script_start_recording(&fixture_session) == INPUT_SESSION_INVALID_STATE);
    CHECK(input_recording_script_start_playback(&fixture_session) == INPUT_SESSION_INVALID_STATE);
    CHECK(!reset_calls && !record_calls && !play_calls);
}

static void test_current_world_eligibility(void)
{
    s_player_input_update update;
    fixture_reset();
    enter_control_scope();
    CHECK(player_input_session_can_start());
    _pause = 1;
    require_start_refusal();
    _pause = 0;
    level = NULL;
    require_start_refusal();
    level = &fixture_level;
    currentScene = "fixture-scene";
    require_start_refusal();
    currentScene = NULL;
    screen_status = IN_SCREEN_OPTIONS_MENU;
    require_start_refusal();
    screen_status = IN_SCREEN_NONE;
    endgame = 1;
    require_start_refusal();
    endgame = 0;
    goto_mainmenu_flag = 1;
    require_start_refusal();
    goto_mainmenu_flag = 0;
    playrecstatus->status = A_REC_REC;
    require_start_refusal();
    playrecstatus->status = A_REC_PLAY;
    require_start_refusal();
    playrecstatus->status = A_REC_STOP;
    input_session_control.in_game = 2;
    require_start_refusal();
    leave_control_scope();
    CHECK(player_input_session_prepare_update(&update, 2));
    CHECK(!callback_locals.can_start && !callback_locals.in_game);
}

static void fill_native_state(void)
{
    int index;
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        player[index].ent = &fixture_entity;
        player[index].lives = 8;
        player[index].score = 123;
        player[index].disablekeys = FLAG_JUMP;
        player[index].input.processing = INPUT_PROCESS_ALL;
        player[index].keys = player[index].newkeys = player[index].playkeys = FLAG_ATTACK;
        player[index].releasekeys = player[index].prevkeys = FLAG_ATTACK;
        player[index].native_input_pending.press = FLAG_ATTACK;
        player[index].native_input_pending.release = FLAG_ATTACK;
        player[index].native_input_pending.charge_eligible = FLAG_ATTACK;
        player[index].native_input_retaining = 1;
        memset(player[index].command_input_history, 1, sizeof(player[index].command_input_history));
        memset(player[index].command_input_hold_start_time, 1, sizeof(player[index].command_input_hold_start_time));
        memset(player[index].command_input_hold_trigger_time, 1, sizeof(player[index].command_input_hold_trigger_time));
        player[index].command_input_hold_start_valid = FLAG_ATTACK;
        player[index].command_input_hold_trigger_valid = FLAG_ATTACK;
        player[index].command_input_count = player[index].command_input_index = 1;
    }
    bothkeys = bothnewkeys = FLAG_ATTACK;
}

static void check_native_baseline(void)
{
    int index;
    static const s_player empty_player;
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        CHECK(!player[index].keys && !player[index].newkeys && !player[index].playkeys);
        CHECK(!player[index].releasekeys && !player[index].prevkeys);
        CHECK(!memcmp(&player[index].native_input_pending, &empty_player.native_input_pending,
            sizeof(player[index].native_input_pending)));
        CHECK(!player[index].native_input_retaining && player[index].native_input_entity == &fixture_entity);
        CHECK(!memcmp(player[index].command_input_history, empty_player.command_input_history,
            sizeof(player[index].command_input_history)));
        CHECK(!memcmp(player[index].command_input_hold_start_time, empty_player.command_input_hold_start_time,
            sizeof(player[index].command_input_hold_start_time)));
        CHECK(!memcmp(player[index].command_input_hold_trigger_time, empty_player.command_input_hold_trigger_time,
            sizeof(player[index].command_input_hold_trigger_time)));
        CHECK(!player[index].command_input_hold_start_valid && !player[index].command_input_hold_trigger_valid);
        CHECK(!player[index].command_input_count && !player[index].command_input_index);
        CHECK(player[index].disablekeys == FLAG_JUMP && player[index].ent == &fixture_entity);
        CHECK(player[index].lives == 8 && player[index].score == 123);
        CHECK(player[index].input.processing == INPUT_PROCESS_ALL);
    }
    CHECK(!bothkeys && !bothnewkeys && _time == 100);
}

static void test_native_baseline_and_passive_observer(void)
{
    s_player previous_players[MAX_PLAYERS];
    fixture_reset();
    enter_control_scope();
    fill_native_state();
    memcpy(previous_players, player, sizeof(player));
    CHECK(input_recording_script_start_recording(&fixture_session) == INPUT_SESSION_OK);
    CHECK(!memcmp(previous_players, player, sizeof(player)));
    CHECK(!input_session_control.source_changed && record_calls == 1);

    command_result = INPUT_SESSION_BUSY;
    CHECK(input_recording_script_reset_live(&fixture_session, 1) == INPUT_SESSION_BUSY);
    CHECK(!memcmp(previous_players, player, sizeof(player)));
    command_result = INPUT_SESSION_OK;
    CHECK(input_recording_script_reset_live(&fixture_session, 1) == INPUT_SESSION_OK);
    CHECK(relative_argument == 1);
    check_native_baseline();
    fill_native_state();
    CHECK(input_recording_script_start_playback(&fixture_session) == INPUT_SESSION_OK);
    check_native_baseline();
    fill_native_state();
    CHECK(input_recording_script_stop_playback(&fixture_session) == INPUT_SESSION_OK);
    check_native_baseline();
    leave_control_scope();
}

static void test_retired_tick_terminal_results(void)
{
    s_player_input_update update;
    fixture_reset();
    fixture_source.playback_selected = 1;
    fixture_context = 1;
    CHECK(player_input_session_prepare_update(&update, 1));
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
    eof_on_finish = 1;
    _pause = 1;
    CHECK(player_input_end_changed_context(&update));
    CHECK(commits == 1 && !update.active_tick && fixture_source.idle);
    CHECK(input_session_control.blocked && input_session_control.input_result == INPUT_REPLAY_EOF);
    CHECK(fixture_source.playback_selected && !shutdowns && clears == 1);
    CHECK(!player_input_session_prepare_update(&update, 1));
    CHECK(callback_locals.blocked && callback_locals.input_result == INPUT_REPLAY_EOF);

    fixture_reset();
    CHECK(player_input_session_prepare_update(&update, 1));
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
    fail_finish = 1;
    _pause = 1;
    CHECK(player_input_end_changed_context(&update));
    CHECK(commits == 1 && !update.active_tick && fixture_source.source_failed);
    CHECK(input_session_control.blocked && input_session_control.input_result == INPUT_REPLAY_ERROR);
    CHECK(!shutdowns && clears == 1);
}

int main(void)
{
    test_real_screen_flags_allow_gameplay_start();
    test_load_menu_releases_its_screen_flag();
    test_eof_control_and_explicit_return();
    test_error_recovery_and_legacy_policy();
    test_policy_error_requires_explicit_recovery();
    test_failed_return_retains_recovery();
    test_explicit_failed_backend_recovery_in_menu();
    test_explicit_stop_after_external_teardown();
    test_callback_scope_and_tick_refusal();
    test_current_world_eligibility();
    test_native_baseline_and_passive_observer();
    test_retired_tick_terminal_results();
    printf("Input session engine tests passed (%u checks).\n", checks);
    return 0;
}
