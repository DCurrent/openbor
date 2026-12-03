/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Exercise the production engine scheduling boundary. The runner extracts
 * its helpers verbatim; provider and creator services record their calls.
 * Source packet transactions are covered by the timeline/backend fixtures.
 */
#include "openbor.h"
#include "native_numeric.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#undef printf

s_player player[MAX_PLAYERS];
static s_playercontrols fixture_controls[MAX_PLAYERS];
s_playercontrols *playercontrolpointers[MAX_PLAYERS];
static s_level fixture_level;
static s_set_entry fixture_set;
s_set_entry *levelsets = &fixture_set;
int current_set, keyscriptrate;
static entity fixture_entity;
s_level *level;
static a_playrecstatus fixture_recorder;
a_playrecstatus *playrecstatus = &fixture_recorder;
uint64_t _time;
e_screen_status screen_status;
char *currentScene;
key_mask_t bothnewkeys;
int _pause, nopause, goto_mainmenu_flag;
int alwaysupdate, noshare, credits;
uint64_t timeleft;
entity *smartbomber, *textbox;

typedef enum e_fixture_phase
{
    FIXTURE_PHASE_NONE,
    FIXTURE_PHASE_APPLY,
    FIXTURE_PHASE_NATIVE,
    FIXTURE_PHASE_KEY_SCRIPT,
    FIXTURE_PHASE_PRE_LOGIC,
    FIXTURE_PHASE_SCROLLER,
    FIXTURE_PHASE_BACKGROUND,
    FIXTURE_PHASE_STATUS,
    FIXTURE_PHASE_ENTITIES,
    FIXTURE_PHASE_POST_LOGIC,
    FIXTURE_PHASE_SORT_IDS,
    FIXTURE_PHASE_TEXT_EXPIRY,
    FIXTURE_PHASE_TIMEOUT,
    FIXTURE_PHASE_COUNT
} e_fixture_phase;

typedef enum e_fixture_context_change
{
    FIXTURE_CONTEXT_FENCE,
    FIXTURE_CONTEXT_PAUSE,
    FIXTURE_CONTEXT_SCENE
} e_fixture_context_change;

static unsigned checks;
#define CHECK(value) do { ++checks; assert(value); } while(0)
#define NATIVE_FLOAT_TEST_CHECK(value, label) CHECK(value)
#include "native_float_test_environment.h"
#undef NATIVE_FLOAT_TEST_CHECK
static char phase_trace[128];
static size_t phase_count;
static int fixture_context, fixture_active;
static int fail_context, fail_capture, fail_apply, fail_finish;
static int playback_selected, playback_eof, eof_on_finish;
static int expect_shutdown;
static unsigned shutdown_calls;
static e_input_tick_outcome finished_outcome;
static uint64_t finished_time;
static int native_mode, native_retain, legacy_mode, legacy_retain;
static unsigned captures, applications, commits, native_calls, key_calls;
static uint64_t next_tick_id, context_id, application_time;
static key_mask_t host_edges, captured_edges, host_held;
static key_mask_t input_all_consume, key_script_consume;
static e_fixture_phase cancel_phase;
static e_fixture_context_change context_change;
static unsigned key_callback_count[MAX_PLAYERS][4];
static int cancel_key_stage;
static e_input_execution_mode fixture_execution_mode;
static unsigned execution_failures;
static unsigned world_calls[FIXTURE_PHASE_COUNT];
static uint64_t world_clocks[FIXTURE_PHASE_COUNT];
static e_fixture_phase adjust_clock_phase, consume_start_phase;
static uint64_t adjusted_clock;
static int consume_entity_input, consume_join_input;
static int numeric_profile_watch, numeric_profile_poison_finish;
static unsigned numeric_profile_callbacks;

static void phase(char value)
{
    /* Every guarded engine tick establishes its profile before any service runs. */
    if(numeric_profile_watch)
    {
        CHECK(native_numeric_is_controlled());
        ++numeric_profile_callbacks;
    }
    CHECK(phase_count + 1 < sizeof(phase_trace));
    phase_trace[phase_count++] = value;
    phase_trace[phase_count] = 0;
}

static void clear_trace(void)
{
    phase_count = 0;
    phase_trace[0] = 0;
}

static void player_input_system_init(void);
static void inputrefresh_native(int playrecmode, int retain_native);
static void inputrefresh_game(int playrecmode, int retain_native);
static void player_input_session_source_block(e_input_replay_result result,
    const char *failure_message);
static int player_input_tick_context_valid(void);
void execute_keyscripts(void);
void execute_level_key_script(int index);
void execute_entity_key_script(entity *acting_entity);
void execute_key_script(int index);
void execute_key_script_all(int index);
void execute_updatelogicscripts(void);
void execute_updatedlogicscripts(void);
void update_scrolled_bg(void);
void updatestatus(void);
void update_ents(void);
static void update_entity_sort_ids(void);
static void expire_textobjs(void);

#include "input_tick_engine.inc"

static void fixture_reset(void)
{
    int index;
    memset(player, 0, sizeof(player));
    memset(fixture_controls, 0, sizeof(fixture_controls));
    memset(&fixture_recorder, 0, sizeof(fixture_recorder));
    memset(&fixture_level, 0, sizeof(fixture_level));
    memset(&fixture_entity, 0, sizeof(fixture_entity));
    memset(key_callback_count, 0, sizeof(key_callback_count));
    fixture_set.maxplayers = MAX_PLAYERS;
    current_set = 0;
    keyscriptrate = 1;
    for(index = 0; index < MAX_PLAYERS; ++index)
        playercontrolpointers[index] = &fixture_controls[index];
    level = &fixture_level;
    player[0].ent = &fixture_entity;
    fixture_entity.playerindex = 0;
    _time = 100;
    _pause = nopause = goto_mainmenu_flag = 0;
    screen_status = IN_SCREEN_NONE;
    currentScene = NULL;
    fixture_context = fixture_active = 0;
    fail_context = fail_capture = fail_apply = fail_finish = 0;
    playback_selected = playback_eof = eof_on_finish = 0;
    expect_shutdown = 0;
    shutdown_calls = 0;
    finished_outcome = 0;
    finished_time = 0;
    native_mode = legacy_mode = -1;
    native_retain = legacy_retain = -1;
    captures = applications = commits = native_calls = key_calls = 0;
    next_tick_id = context_id = application_time = 0;
    bothnewkeys = host_edges = captured_edges = host_held = 0;
    host_held = FLAG_MOVEUP;
    input_all_consume = key_script_consume = 0;
    cancel_phase = FIXTURE_PHASE_NONE;
    context_change = FIXTURE_CONTEXT_FENCE;
    cancel_key_stage = 0;
    player_input_legacy_draining = 0;
    fixture_execution_mode = INPUT_EXECUTION_FORWARD;
    execution_failures = 0;
    memset(world_calls, 0, sizeof(world_calls));
    memset(world_clocks, 0, sizeof(world_clocks));
    adjust_clock_phase = consume_start_phase = FIXTURE_PHASE_NONE;
    adjusted_clock = 0;
    consume_entity_input = consume_join_input = 0;
    numeric_profile_watch = numeric_profile_poison_finish = 0;
    numeric_profile_callbacks = 0;
    alwaysupdate = noshare = credits = 0;
    timeleft = 0;
    smartbomber = textbox = NULL;
    clear_trace();
}

e_input_execution_mode control_input_execution_mode(void)
{
    return fixture_execution_mode;
}

void control_input_execution_fail(void)
{
    CHECK(fixture_execution_mode == INPUT_EXECUTION_REPEAT);
    ++execution_failures;
}

static void player_input_system_init(void)
{
    phase('I');
}

void borShutdown(int status, const char *message, ...)
{
    (void)status;
    (void)message;
    ++shutdown_calls;
    CHECK(expect_shutdown);
}

/* This fixture keeps the pre-existing no-control-hook policy. The dedicated
 * session-engine fixture exercises creator callback recovery and rendering
 * cancellation with the production boundary helpers. */
static void player_input_session_source_block(e_input_replay_result result,
    const char *failure_message)
{
    if(result == INPUT_REPLAY_ERROR) borShutdown(1, "%s", failure_message);
}

void spriteq_clear(void)
{
}

int control_set_tick_context(int enabled)
{
    phase(enabled ? '+' : '-');
    if(fail_context) return 0;
    if(fixture_context != enabled)
    {
        ++context_id;
        captured_edges = 0;
        fixture_context = enabled;
    }
    return 1;
}

int control_tick_context_active(void)
{
    return fixture_context;
}

int control_input_playback_active(void)
{
    return playback_selected;
}

e_input_replay_result control_prepare_tick_input(s_playercontrols **controls, int count)
{
    if(playback_selected)
    {
        phase('P');
        CHECK(controls == playercontrolpointers && count == MAX_PLAYERS);
        if(fail_capture) return INPUT_REPLAY_ERROR;
        return playback_eof ? INPUT_REPLAY_EOF : INPUT_REPLAY_READY;
    }
    phase('C');
    ++captures;
    CHECK(controls == playercontrolpointers && count == MAX_PLAYERS);
    if(fail_capture) return INPUT_REPLAY_ERROR;
    captured_edges |= host_edges;
    host_edges = 0;
    return INPUT_REPLAY_READY;
}

static void invalidate_context(void)
{
    if(context_change == FIXTURE_CONTEXT_FENCE) player_input_end_tick_context();
    else if(context_change == FIXTURE_CONTEXT_PAUSE) _pause = 1;
    else currentScene = "fixture-scene";
}

static void cancel_at(e_fixture_phase current)
{
    if(cancel_phase == current)
    {
        /* Creator hooks can replace the world during admission. Fencing the
         * old context must not advance the replacement world's clock. */
        invalidate_context();
        _time = 0;
    }
}

e_input_replay_result control_begin_tick_input(s_playercontrols **controls, int count,
    uint64_t time, uint64_t *tick, uint64_t *context)
{
    phase('A');
    ++applications;
    CHECK(controls == playercontrolpointers && count == MAX_PLAYERS);
    if(fail_apply) return INPUT_REPLAY_ERROR;
    if(playback_selected && playback_eof) return INPUT_REPLAY_EOF;
    CHECK(fixture_context && !fixture_active);
    fixture_active = 1;
    *tick = next_tick_id;
    *context = context_id;
    application_time = time;
    fixture_controls[0].keyflags = host_held;
    fixture_controls[0].newkeyflags = captured_edges;
    captured_edges = 0;
    cancel_at(FIXTURE_PHASE_APPLY);
    return INPUT_REPLAY_READY;
}

int control_finish_tick_input(e_input_tick_outcome outcome, uint64_t time)
{
    phase('F');
    CHECK(fixture_active);
    fixture_active = 0;
    finished_outcome = outcome;
    finished_time = time;
    if(fail_finish) return 0;
    ++commits;
    ++next_tick_id;
    if(playback_selected && eof_on_finish) playback_eof = 1;
    if(numeric_profile_poison_finish)
    {
        /* Model a host completion service that reports success after control drift. */
        CHECK(fesetround(FE_UPWARD) == 0);
    }
    return 1;
}

static void inputrefresh_native(int playrecmode, int retain_native)
{
    phase('N');
    ++native_calls;
    native_mode = playrecmode;
    native_retain = retain_native;
    player[0].keys = fixture_controls[0].keyflags;
    player[0].newkeys = fixture_controls[0].newkeyflags;
    player[0].newkeys &= ~input_all_consume;
    player[0].playkeys = player[0].newkeys;
    bothnewkeys = player[0].newkeys;
    cancel_at(FIXTURE_PHASE_NATIVE);
}

static void inputrefresh_game(int playrecmode, int retain_native)
{
    int index;
    phase('R');
    legacy_mode = playrecmode;
    legacy_retain = retain_native;
    /* The real native refresh supplies this compatibility policy. Its
     * mask/recorder composition has a separate production integration test. */
    if(!retain_native)
        for(index = 0; index < MAX_PLAYERS; ++index)
            player_native_input_fence(&player[index]);
}

static void key_callback(int index, int stage)
{
    CHECK(index >= 0 && index < MAX_PLAYERS && stage >= 0 && stage < 4);
    ++key_callback_count[index][stage];
    if(stage == 0)
    {
        phase('K');
        ++key_calls;
        player[index].newkeys &= ~key_script_consume;
        player[index].playkeys &= ~key_script_consume;
        cancel_at(FIXTURE_PHASE_KEY_SCRIPT);
    }
    if(stage + 1 == cancel_key_stage) invalidate_context();
}

void execute_level_key_script(int index) { key_callback(index, 0); }
void execute_entity_key_script(entity *acting_entity)
{
    CHECK(acting_entity != NULL);
    key_callback(acting_entity->playerindex, 1);
}
void execute_key_script(int index) { key_callback(index, 2); }
void execute_key_script_all(int index) { key_callback(index, 3); }

/* Damon V. Caskey - 2026-12-02
 * Trace the world services called by the extracted production tick. These
 * stubs deliberately do no scheduling: admission, guards, clock advancement
 * and completion remain the engine's actual functions. */
static void world_phase(e_fixture_phase current, char symbol)
{
    phase(symbol);
    ++world_calls[current];
    world_clocks[current] = _time;
    if(adjust_clock_phase == current) _time = adjusted_clock;
    if(consume_start_phase == current) player[0].newkeys &= ~FLAG_START;
    cancel_at(current);
}

void execute_updatelogicscripts(void) { world_phase(FIXTURE_PHASE_PRE_LOGIC, 'L'); }
void execute_updatedlogicscripts(void) { world_phase(FIXTURE_PHASE_POST_LOGIC, 'D'); }
static void update_entity_sort_ids(void) { world_phase(FIXTURE_PHASE_SORT_IDS, 'U'); }
static void expire_textobjs(void) { world_phase(FIXTURE_PHASE_TEXT_EXPIRY, 'X'); }
void update_scroller(void) { world_phase(FIXTURE_PHASE_SCROLLER, 'S'); }
void update_scrolled_bg(void) { world_phase(FIXTURE_PHASE_BACKGROUND, 'B'); }
void time_over(void) { world_phase(FIXTURE_PHASE_TIMEOUT, 'O'); }
void updatestatus(void)
{
    int index;
    world_phase(FIXTURE_PHASE_STATUS, 'T');
    if(consume_join_input)
        for(index = 0; index < MAX_PLAYERS; ++index)
            if(!player[index].ent) player_native_input_finish(&player[index]);
}
void update_ents(void)
{
    world_phase(FIXTURE_PHASE_ENTITIES, 'E');
    if(consume_entity_input) player_native_input_finish(&player[0]);
}

static void policy_contract(void)
{
    int ingame, mode, paused, scene, has_level;
    for(ingame = 0; ingame <= 2; ++ingame)
        for(mode = A_REC_STOP; mode <= A_REC_PLAY; ++mode)
            for(paused = 0; paused <= 2; ++paused)
                for(scene = 0; scene <= 1; ++scene)
                    for(has_level = 0; has_level <= 1; ++has_level)
                    {
                        int expected = ingame == 1 && mode == A_REC_STOP
                            && !paused && !scene && has_level;
                        fixture_reset();
                        _pause = paused;
                        currentScene = scene ? "fixture-scene" : NULL;
                        level = has_level ? &fixture_level : NULL;
                        CHECK(player_input_tick_policy(ingame, mode) == expected);
                    }

    fixture_reset();
    CHECK(!player_input_tick_policy(1, A_REC_PLAY));
    player[0].native_input_pending.press = FLAG_ATTACK;
    CHECK(!player_input_tick_policy(1, A_REC_STOP));
    player[0].native_input_pending.press = 0;
    player[3].native_input_pending.release = FLAG_JUMP;
    CHECK(!player_input_tick_policy(1, A_REC_STOP));
    player[3].native_input_pending.release = 0;
    player[0].native_input_pending.charge_eligible = FLAG_ATTACK;
    CHECK(player_input_tick_policy(1, A_REC_STOP));
    CHECK(!player_input_legacy_draining);
}

static void screen_lifecycle_policy_contract(void)
{
    const e_screen_status gameplay_screens[] =
    {
        IN_SCREEN_MENU | IN_SCREEN_GAME_START_MENU,
        IN_SCREEN_MENU,
        IN_SCREEN_TITLE,
        IN_SCREEN_SHOW_GO_ARROW
    };
    s_player_input_update update, nested;
    size_t index;

    /* These are real flags retained by main-menu/choose-mode callers or set
     * by the in-level GO overlay. The legacy screen query remains true, but
     * a gameplay update must capture/admit ticks and retain native history. */
    for(index = 0; index < sizeof(gameplay_screens) / sizeof(gameplay_screens[0]); ++index)
    {
        fixture_reset();
        screen_status = gameplay_screens[index];
        CHECK(check_in_screen());
        CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
        CHECK(update.tick_driven && !update.applied && captures == 1 && legacy_retain == -1);
        CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
        CHECK(player_input_tick_context_valid() && native_retain == 1);
        screen_status ^= IN_SCREEN_SHOW_GO_ARROW;
        CHECK(player_input_tick_context_valid());
        CHECK(!player_input_end_changed_context(&update));
        ++_time;
        CHECK(player_input_commit_tick(&update, INPUT_TICK_ADVANCED) == INPUT_REPLAY_READY);
        CHECK(finished_outcome == INPUT_TICK_ADVANCED && commits == 1);

        fixture_reset();
        screen_status = gameplay_screens[index];
        playrecstatus->status = A_REC_REC;
        CHECK(player_input_prepare_update(&update, 1, A_REC_REC) == INPUT_REPLAY_READY);
        CHECK(!update.tick_driven && update.applied && legacy_retain == 1 && !captures);
    }

    /* Actual menu updates stay immediate even with a loaded level and the
     * same ambient ancestor flags. Their backend fence invalidates a parent
     * gameplay tick after the nested update has returned. */
    fixture_reset();
    screen_status = IN_SCREEN_MENU | IN_SCREEN_GAME_START_MENU;
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
    CHECK(player_input_prepare_update(&nested, 0, A_REC_STOP) == INPUT_REPLAY_READY);
    CHECK(!nested.tick_driven && nested.applied && legacy_retain == 0);
    CHECK(!player_input_tick_context_valid() && update.active_tick);
    CHECK(player_input_end_changed_context(&update));
    CHECK(finished_outcome == INPUT_TICK_CONTEXT_RETIRED && !fixture_active);

    /* Script-opened Options uses update(level != NULL) without necessarily
     * pausing. Its real active screen flag must still end gameplay input. */
    fixture_reset();
    screen_status = IN_SCREEN_MENU | IN_SCREEN_GAME_START_MENU;
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
    screen_status |= IN_SCREEN_OPTIONS_MENU;
    CHECK(check_in_screen() && !_pause);
    CHECK(!player_input_tick_context_valid());
    CHECK(player_input_end_changed_context(&update));
    CHECK(finished_outcome == INPUT_TICK_CONTEXT_RETIRED && !fixture_active);
    CHECK(player_input_prepare_update(&nested, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    CHECK(!nested.tick_driven && legacy_retain == 0 && !fixture_context);
}

static void capture_and_tick_contract(void)
{
    s_player_input_update update;
    s_player original;
    fixture_reset();
    player[0].keys = FLAG_MOVEUP;
    player[0].newkeys = FLAG_START;
    player[0].playkeys = FLAG_JUMP;
    original = player[0];
    host_edges = FLAG_ATTACK;
    bothnewkeys = FLAG_SCREENSHOT;
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    CHECK(strcmp(phase_trace, "I+C") == 0);
    CHECK(update.tick_driven && !update.applied && !update.active_tick);
    CHECK(!update.presentation_keys && !native_calls && !key_calls && !commits);
    CHECK(memcmp(&original, &player[0], sizeof(original)) == 0);

    /* Another rendered update without a tick only collects. Admission sees
     * the accumulated provider output at the first actual opportunity. */
    host_edges = FLAG_JUMP;
    clear_trace();
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    CHECK(strcmp(phase_trace, "I+C") == 0 && captures == 2);
    CHECK(!update.applied && !update.presentation_keys);
    CHECK(memcmp(&original, &player[0], sizeof(original)) == 0);
    clear_trace();
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
    CHECK(strcmp(phase_trace, "ANK") == 0);
    CHECK(update.applied && update.active_tick && update.tick_id == 0);
    CHECK(update.context_id == context_id && application_time == _time);
    CHECK(native_mode == A_REC_STOP && native_retain == 1);
    CHECK(player[0].newkeys == (FLAG_ATTACK | FLAG_JUMP));
    CHECK(update.presentation_keys == (FLAG_ATTACK | FLAG_JUMP));
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_ERROR && applications == 1);
    CHECK(!player_input_end_changed_context(&update));
    CHECK(player_input_commit_tick(&update, INPUT_TICK_ADVANCED) == INPUT_REPLAY_READY);
    CHECK(player_input_commit_tick(&update, INPUT_TICK_ADVANCED) == INPUT_REPLAY_READY);
    CHECK(strcmp(phase_trace, "ANKF") == 0 && commits == 1);
    CHECK(!update.active_tick);

    /* New host activity is unavailable to the remaining catch-up ticks.
     * Those calls must never capture again behind the engine's back. */
    host_edges = FLAG_SCREENSHOT;
    host_held = FLAG_MOVERIGHT;
    ++_time;
    clear_trace();
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
    CHECK(strcmp(phase_trace, "ANK") == 0 && captures == 2);
    CHECK(update.tick_id == 1 && application_time == _time);
    CHECK(player[0].keys == FLAG_MOVERIGHT && player[0].newkeys == 0);
    CHECK(player[0].playkeys == 0);
    CHECK(update.presentation_keys == (FLAG_ATTACK | FLAG_JUMP));
    CHECK(player_input_commit_tick(&update, INPUT_TICK_ADVANCED) == INPUT_REPLAY_READY);

    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    CHECK(!update.applied && !update.presentation_keys);
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
    CHECK(player[0].newkeys == FLAG_SCREENSHOT && update.tick_id == 2);
    CHECK(player_input_commit_tick(&update, INPUT_TICK_ADVANCED) == INPUT_REPLAY_READY);
    CHECK(captures == 3 && applications == 3 && commits == 3);
}

static void failure_contract(void)
{
    s_player_input_update update;
    fixture_reset();
    fail_context = 1;
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_ERROR);
    CHECK(strcmp(phase_trace, "I+") == 0 && !captures);
    CHECK(!update.applied && legacy_mode == -1);

    fixture_reset();
    fail_capture = 1;
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_ERROR);
    CHECK(strcmp(phase_trace, "I+C") == 0 && captures == 1);
    CHECK(!update.applied && legacy_mode == -1 && !native_calls);

    fixture_reset();
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    fail_apply = 1;
    clear_trace();
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_ERROR);
    CHECK(player_input_commit_tick(&update, INPUT_TICK_ADVANCED) == INPUT_REPLAY_READY);
    CHECK(strcmp(phase_trace, "A") == 0 && !native_calls && !key_calls);
    CHECK(!update.applied && !update.active_tick && !commits);
}

static void context_contract(void)
{
    s_player_input_update update;
    e_fixture_phase current;
    e_fixture_context_change change;
    int index;
    for(change = FIXTURE_CONTEXT_FENCE; change <= FIXTURE_CONTEXT_SCENE; ++change)
      for(current = FIXTURE_PHASE_APPLY; current <= FIXTURE_PHASE_KEY_SCRIPT; ++current)
    {
        fixture_reset();
        context_change = change;
        CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
        host_edges = FLAG_ATTACK;
        cancel_phase = current;
        clear_trace();
        CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
        CHECK(!player_input_tick_context_valid() && update.active_tick);
        CHECK(native_calls == (unsigned)(current != FIXTURE_PHASE_APPLY));
        CHECK(key_calls == (unsigned)(current == FIXTURE_PHASE_KEY_SCRIPT));
        CHECK(player_input_end_changed_context(&update));
        CHECK(!update.active_tick && !fixture_active && commits == 1);
        CHECK(next_tick_id == 1 && _time == 0);
        CHECK(finished_outcome == INPUT_TICK_CONTEXT_RETIRED && finished_time == 0);
    }

    /* Invalidating the world in an outer update script has no assigned tick
     * to commit, and UI compatibility refreshes do not use this guard. */
    fixture_reset();
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    _pause = 1;
    CHECK(player_input_end_changed_context(&update));
    CHECK(!applications && !commits && !fixture_context);
    update.tick_driven = 0;
    clear_trace();
    CHECK(!player_input_end_changed_context(&update) && phase_count == 0);

    fixture_reset();
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        player[index].keys = FLAG_MOVEUP;
        player[index].playkeys = FLAG_MOVEUP | FLAG_ATTACK;
        player[index].native_input_pending.press = FLAG_ATTACK;
        player[index].native_input_pending.release = FLAG_JUMP;
        player[index].native_input_pending.charge_eligible = FLAG_ATTACK;
        player[index].native_input_retaining = 1;
    }
    player_input_legacy_draining = 1;
    clear_trace();
    inputrefresh(A_REC_STOP);
    CHECK(strcmp(phase_trace, "-R") == 0 && !fixture_context);
    CHECK(legacy_retain == 0 && !player_input_legacy_draining);
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        CHECK(!player[index].native_input_pending.press);
        CHECK(!player[index].native_input_pending.release);
        CHECK(!player[index].native_input_pending.charge_eligible);
        CHECK(!player[index].native_input_retaining);
        CHECK(player[index].playkeys == FLAG_MOVEUP);
    }
}

static void recorder_transition_contract(void)
{
    s_player_input_update update;
    fixture_reset();
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    playrecstatus->status = A_REC_REC;
    clear_trace();
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
    CHECK(strcmp(phase_trace, "ANK") == 0 && native_mode == A_REC_STOP);
    CHECK(player_input_commit_tick(&update, INPUT_TICK_ADVANCED) == INPUT_REPLAY_READY);
    CHECK(player_input_prepare_update(&update, 1, A_REC_REC) == INPUT_REPLAY_READY);
    CHECK(!update.tick_driven && update.applied && legacy_mode == A_REC_REC);
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_ERROR);

    /* EOF may stop the recorder before prepare while the final decoded tap
     * still awaits a native thinker. Entry mode and the drain preserve it. */
    fixture_reset();
    player[0].native_input_pending.press = FLAG_ATTACK;
    player[0].native_input_pending.release = FLAG_ATTACK;
    player[0].playkeys = FLAG_ATTACK;
    CHECK(player_input_prepare_update(&update, 1, A_REC_PLAY) == INPUT_REPLAY_READY);
    CHECK(!update.tick_driven && legacy_mode == A_REC_STOP && legacy_retain);
    CHECK(player[0].native_input_pending.press == FLAG_ATTACK);
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    CHECK(!update.tick_driven && player_input_legacy_draining);
    CHECK(player[0].native_input_pending.release == FLAG_ATTACK);
    player_native_input_finish(&player[0]);
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    CHECK(update.tick_driven && !player_input_legacy_draining && captures == 1);

    /* UI entry overrides draining and the native compatibility retention. */
    fixture_reset();
    player_input_legacy_draining = 1;
    player[0].native_input_pending.press = FLAG_ATTACK;
    _pause = 2;
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    CHECK(!update.tick_driven && !legacy_retain && !player_input_legacy_draining);
    CHECK(!player[0].native_input_pending.press);
}

static void key_callback_cancellation_contract(void)
{
    entity second_entity = {0};
    int tick_context, cancel_stage, index, stage;
    e_fixture_context_change change;
    for(change = FIXTURE_CONTEXT_FENCE; change <= FIXTURE_CONTEXT_SCENE; ++change)
    for(tick_context = 0; tick_context <= 1; ++tick_context)
        for(cancel_stage = 1; cancel_stage <= 4; ++cancel_stage)
        {
            fixture_reset();
            context_change = change;
            fixture_context = tick_context;
            fixture_set.maxplayers = 2;
            second_entity.playerindex = 1;
            player[1].ent = &second_entity;
            player[0].newkeys = player[1].newkeys = FLAG_ATTACK;
            cancel_key_stage = cancel_stage;
            execute_keyscripts();
            for(index = 0; index < 2; ++index)
                for(stage = 0; stage < 4; ++stage)
                {
                    unsigned expected = tick_context ?
                        (index == 0 && stage < cancel_stage) :
                        (change != FIXTURE_CONTEXT_PAUSE || index == 0);
                    CHECK(key_callback_count[index][stage] == expected);
                }
            CHECK(!player_input_tick_context_valid());
        }
}

static void presentation_and_pause_contract(void)
{
    s_player_input_update update;
    fixture_reset();
    host_edges = FLAG_SCREENSHOT | FLAG_START | FLAG_ATTACK;
    input_all_consume = FLAG_ATTACK;
    key_script_consume = FLAG_START;
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
    CHECK(!(update.presentation_keys & FLAG_ATTACK));
    CHECK(update.presentation_keys & FLAG_SCREENSHOT);
    CHECK(!player_input_pause_requested());
    CHECK(player[0].playkeys == FLAG_SCREENSHOT);
    CHECK(player_input_commit_tick(&update, INPUT_TICK_ADVANCED) == INPUT_REPLAY_READY);
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
    CHECK(player[0].newkeys == 0 && player[0].playkeys == 0);
    CHECK(update.presentation_keys & FLAG_SCREENSHOT);
    CHECK(player_input_commit_tick(&update, INPUT_TICK_ADVANCED) == INPUT_REPLAY_READY);

    /* Rendering without another admitted tick cannot repeat an earlier
     * presentation request or overwrite the last completed tick's masks. */
    bothnewkeys = FLAG_SCREENSHOT;
    player[0].newkeys = FLAG_START;
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    CHECK(!update.applied && !update.presentation_keys);
    CHECK(player[0].newkeys == FLAG_START);

    CHECK(player_input_pause_requested());
    player[0].newkeys = 0;
    CHECK(!player_input_pause_requested());
    player[0].newkeys = FLAG_START;
    _pause = 1;
    CHECK(!player_input_pause_requested());
    _pause = 0;
    nopause = 1;
    CHECK(!player_input_pause_requested());
    nopause = 0;
    goto_mainmenu_flag = 1;
    CHECK(!player_input_pause_requested());
    goto_mainmenu_flag = 0;
    player[0].ent = NULL;
    CHECK(!player_input_pause_requested());
    player[3].ent = &fixture_entity;
    player[3].newkeys = FLAG_START;
    CHECK(player_input_pause_requested());
}

static void playback_boundary_contract(void)
{
    s_player_input_update update;
    fixture_reset();
    playback_selected = fixture_context = 1;
    next_tick_id = 71;
    context_id = 19;
    host_edges = FLAG_ATTACK;
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    CHECK(strcmp(phase_trace, "IP+") == 0 && !captures);
    CHECK(host_edges == FLAG_ATTACK && legacy_retain == -1 && legacy_mode == -1);
    clear_trace();
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
    CHECK(strcmp(phase_trace, "ANK") == 0);
    CHECK(update.tick_id == 71 && update.context_id == 19);
    ++_time;
    eof_on_finish = 1;
    player[0].native_input_pending.press = FLAG_ATTACK;
    player[0].native_input_pending.release = FLAG_ATTACK;
    clear_trace();
    CHECK(player_input_commit_tick(&update, INPUT_TICK_ADVANCED) == INPUT_REPLAY_EOF);
    CHECK(strcmp(phase_trace, "FP") == 0 && commits == 1);
    CHECK(finished_outcome == INPUT_TICK_ADVANCED && finished_time == 101);
    CHECK(next_tick_id == 72 && !update.active_tick && playback_selected);
    CHECK(player[0].native_input_pending.press == FLAG_ATTACK);
    CHECK(player[0].native_input_pending.release == FLAG_ATTACK);

    /* EOF is a source boundary, including the final tick of an outer update.
     * It cannot manufacture a neutral/drain tick, switch to the host, reset
     * the context, or invoke the legacy refresh when the world is paused. */
    _pause = 1;
    clear_trace();
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_EOF);
    CHECK(strcmp(phase_trace, "IP") == 0 && fixture_context);
    CHECK(!update.applied && !update.active_tick && !captures && commits == 1);
    CHECK(applications == 1 && native_calls == 1 && legacy_mode == -1);
    CHECK(host_edges == FLAG_ATTACK && !player_input_legacy_draining);
    CHECK(player[0].native_input_pending.press == FLAG_ATTACK);

    /* Standalone movie/menu callers bypass update(). Refuse their immediate
     * path before it clears pending native state or repeats InputAll. */
    expect_shutdown = 1;
    clear_trace();
    inputrefresh(A_REC_STOP);
    CHECK(shutdown_calls == 1 && phase_count == 0 && fixture_context);
    CHECK(native_calls == 1 && legacy_mode == -1 && playback_selected);
    CHECK(player[0].native_input_pending.press == FLAG_ATTACK);

    /* Empty segments take the same clean boundary before the first hook. */
    fixture_reset();
    playback_selected = playback_eof = 1;
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_EOF);
    CHECK(strcmp(phase_trace, "IP") == 0 && !fixture_context);
    CHECK(!captures && !applications && !native_calls && !key_calls && !commits);

    /* An active recorded source cannot be overlaid by INP10 or immediate UI
     * delivery. The caller must explicitly finish/switch the source first. */
    fixture_reset();
    playback_selected = fixture_context = 1;
    CHECK(player_input_prepare_update(&update, 1, A_REC_PLAY) == INPUT_REPLAY_ERROR);
    CHECK(strcmp(phase_trace, "IP") == 0 && legacy_mode == -1);
    CHECK(!captures && !applications && fixture_context);
    clear_trace();
    CHECK(player_input_prepare_update(&update, 0, A_REC_STOP) == INPUT_REPLAY_ERROR);
    CHECK(strcmp(phase_trace, "IP") == 0 && legacy_mode == -1);

    fixture_reset();
    playback_selected = fixture_context = 1;
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    playback_eof = 1;
    clear_trace();
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_EOF);
    CHECK(strcmp(phase_trace, "A") == 0 && !update.applied && !update.active_tick);
    CHECK(!native_calls && !key_calls && !commits);

    /* Completion divergence is terminal after effects: it cannot advance a
     * cursor or leave an active admission for the engine to commit again. */
    fixture_reset();
    playback_selected = fixture_context = 1;
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
    fail_finish = 1;
    clear_trace();
    CHECK(player_input_commit_tick(&update, INPUT_TICK_ADVANCED) == INPUT_REPLAY_ERROR);
    CHECK(strcmp(phase_trace, "F") == 0 && !commits && !update.active_tick);
    CHECK(!fixture_active && finished_time == _time);
    CHECK(player_input_commit_tick(&update, INPUT_TICK_ADVANCED) == INPUT_REPLAY_READY);
    CHECK(strcmp(phase_trace, "F") == 0 && !commits);

    fixture_reset();
    playback_selected = fixture_context = 1;
    eof_on_finish = 1;
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    cancel_phase = FIXTURE_PHASE_NATIVE;
    CHECK(player_input_begin_tick(&update) == INPUT_REPLAY_READY);
    CHECK(player_input_end_changed_context(&update));
    CHECK(finished_outcome == INPUT_TICK_CONTEXT_RETIRED && finished_time == 0);
    CHECK(commits == 1 && playback_eof && playback_selected && !fixture_context);
    clear_trace();
    CHECK(player_input_prepare_update(&update, 1, A_REC_STOP) == INPUT_REPLAY_EOF);
    CHECK(strcmp(phase_trace, "IP") == 0 && !fixture_context && commits == 1);
}

/* Damon V. Caskey - 2026-12-02
 * Standalone UI refreshes can bypass the mixed update loop. Repetition must
 * reject that path before it retires a source or consumes native input. */
static void repeated_immediate_refresh_contract(void)
{
    static s_player before[MAX_PLAYERS];
    fixture_reset();
    fixture_context = 1;
    context_id = 17;
    next_tick_id = 91;
    player_input_legacy_draining = 1;
    player[0].playkeys = FLAG_JUMP;
    player[0].native_input_pending.press = FLAG_ATTACK;
    player[0].native_input_pending.release = FLAG_JUMP;
    memcpy(before, player, sizeof(before));
    fixture_execution_mode = INPUT_EXECUTION_REPEAT;
    inputrefresh(A_REC_STOP);
    CHECK(execution_failures == 1 && fixture_execution_mode == INPUT_EXECUTION_REPEAT);
    CHECK(!phase_count && !shutdown_calls && fixture_context);
    CHECK(context_id == 17 && next_tick_id == 91 && player_input_legacy_draining);
    CHECK(memcmp(before, player, sizeof(before)) == 0);
    CHECK(!captures && !applications && !native_calls && !key_calls && !commits);

    /* Leaving the owner scope restores the ordinary UI policy. */
    fixture_execution_mode = INPUT_EXECUTION_FORWARD;
    inputrefresh(A_REC_STOP);
    CHECK(!fixture_context && legacy_mode == A_REC_STOP && legacy_retain == 0);
    CHECK(!player[0].native_input_pending.press && !player[0].native_input_pending.release);
}

static void simulation_step_order_contract(void)
{
    s_player_input_update input_update;
    e_input_replay_result source_result;
    int current;
    fixture_reset();
    host_edges = FLAG_ATTACK | FLAG_SCREENSHOT;
    CHECK(player_input_prepare_update(&input_update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    CHECK(captures == 1 && !applications && !world_calls[FIXTURE_PHASE_PRE_LOGIC]);
    clear_trace();
    CHECK(simulation_run_forward_tick(1, &input_update, &source_result) == SIMULATION_TICK_ADVANCED);
    CHECK(source_result == INPUT_REPLAY_READY);
    CHECK(strcmp(phase_trace, "ANKLSBTEDUXF") == 0);
    CHECK(application_time == 100 && _time == 101 && finished_time == 101);
    CHECK(commits == 1 && finished_outcome == INPUT_TICK_ADVANCED);
    CHECK(!input_update.active_tick && !fixture_active);
    for(current = FIXTURE_PHASE_PRE_LOGIC; current <= FIXTURE_PHASE_POST_LOGIC; ++current)
    {
        CHECK(world_calls[current] == 1);
        CHECK(world_clocks[current] == 100);
    }
    CHECK(world_calls[FIXTURE_PHASE_SORT_IDS] == 1 && world_calls[FIXTURE_PHASE_TEXT_EXPIRY] == 1);
    CHECK(world_clocks[FIXTURE_PHASE_SORT_IDS] == 101 && world_clocks[FIXTURE_PHASE_TEXT_EXPIRY] == 101);
    CHECK(input_update.presentation_keys == (FLAG_ATTACK | FLAG_SCREENSHOT));

    /* The same prepared outer-update owner feeds another actual step. New
     * host edges stay uncollected, while old edges do not become fresh again. */
    host_edges = FLAG_JUMP;
    clear_trace();
    CHECK(simulation_run_forward_tick(1, &input_update, &source_result) == SIMULATION_TICK_ADVANCED);
    CHECK(strcmp(phase_trace, "ANKLSBTEDUXF") == 0);
    CHECK(captures == 1 && applications == 2 && commits == 2);
    CHECK(input_update.tick_id == 1 && next_tick_id == 2);
    CHECK(_time == 102 && application_time == 101 && finished_time == 102);
    CHECK(world_calls[FIXTURE_PHASE_SORT_IDS] == 2 && world_calls[FIXTURE_PHASE_TEXT_EXPIRY] == 2);
    CHECK(world_clocks[FIXTURE_PHASE_SORT_IDS] == 102 && world_clocks[FIXTURE_PHASE_TEXT_EXPIRY] == 102);
    CHECK(host_edges == FLAG_JUMP && !player[0].newkeys);
    CHECK(input_update.presentation_keys == (FLAG_ATTACK | FLAG_SCREENSHOT));
}

static void simulation_step_source_contract(void)
{
    s_player_input_update input_update;
    e_input_replay_result source_result;
    int failure;
    fixture_reset();
    CHECK(player_input_prepare_update(&input_update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    fail_apply = 1;
    clear_trace();
    CHECK(simulation_run_forward_tick(1, &input_update, &source_result) == SIMULATION_TICK_INPUT_UNAVAILABLE);
    CHECK(source_result == INPUT_REPLAY_ERROR && strcmp(phase_trace, "A") == 0);
    CHECK(_time == 100 && !native_calls && !key_calls && !commits && !fixture_active);
    CHECK(!world_calls[FIXTURE_PHASE_PRE_LOGIC] && !shutdown_calls);
    CHECK(!world_calls[FIXTURE_PHASE_SORT_IDS] && !world_calls[FIXTURE_PHASE_TEXT_EXPIRY]);

    fixture_reset();
    playback_selected = fixture_context = 1;
    CHECK(player_input_prepare_update(&input_update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    playback_eof = 1;
    clear_trace();
    CHECK(simulation_run_forward_tick(1, &input_update, &source_result) == SIMULATION_TICK_INPUT_UNAVAILABLE);
    CHECK(source_result == INPUT_REPLAY_EOF && strcmp(phase_trace, "A") == 0);
    CHECK(_time == 100 && !commits && !world_calls[FIXTURE_PHASE_PRE_LOGIC]);
    CHECK(!world_calls[FIXTURE_PHASE_SORT_IDS] && !world_calls[FIXTURE_PHASE_TEXT_EXPIRY]);

    /* Completion failure and final-tick EOF happen after world effects and
     * clock advancement. Neither can be reported as an unexecuted step. */
    for(failure = 0; failure < 3; ++failure)
    {
        fixture_reset();
        playback_selected = fixture_context = 1;
        next_tick_id = 71;
        captured_edges = FLAG_START;
        CHECK(player_input_prepare_update(&input_update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
        fail_finish = failure == 0;
        eof_on_finish = failure == 1;
        fail_capture = failure == 2;
        clear_trace();
        CHECK(simulation_run_forward_tick(1, &input_update, &source_result) == SIMULATION_TICK_COMMIT_UNAVAILABLE);
        CHECK(source_result == (failure == 1 ? INPUT_REPLAY_EOF : INPUT_REPLAY_ERROR));
        CHECK(strcmp(phase_trace, failure == 0 ? "ANKLSBTEDUXF" : "ANKLSBTEDUXFP") == 0);
        CHECK(_time == 101 && finished_time == 101 && finished_outcome == INPUT_TICK_ADVANCED);
        CHECK(world_calls[FIXTURE_PHASE_ENTITIES] == 1 && world_calls[FIXTURE_PHASE_POST_LOGIC] == 1);
        CHECK(world_calls[FIXTURE_PHASE_SORT_IDS] == 1 && world_calls[FIXTURE_PHASE_TEXT_EXPIRY] == 1);
        CHECK(world_clocks[FIXTURE_PHASE_SORT_IDS] == 101 && world_clocks[FIXTURE_PHASE_TEXT_EXPIRY] == 101);
        CHECK(commits == (unsigned)(failure != 0) && !fixture_active && !input_update.active_tick);
        CHECK(next_tick_id == (uint64_t)(failure == 0 ? 71 : 72));
        CHECK(!shutdown_calls && !captures);
    }
}

static void simulation_step_context_contract(void)
{
    const e_fixture_phase endings[] = {FIXTURE_PHASE_APPLY, FIXTURE_PHASE_NATIVE,
        FIXTURE_PHASE_KEY_SCRIPT, FIXTURE_PHASE_PRE_LOGIC, FIXTURE_PHASE_POST_LOGIC};
    s_player_input_update input_update;
    e_input_replay_result source_result;
    e_fixture_context_change change;
    size_t index;
    for(change = FIXTURE_CONTEXT_FENCE; change <= FIXTURE_CONTEXT_SCENE; ++change)
        for(index = 0; index < sizeof(endings) / sizeof(endings[0]); ++index)
        {
            fixture_reset();
            context_change = change;
            cancel_phase = endings[index];
            CHECK(player_input_prepare_update(&input_update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
            clear_trace();
            CHECK(simulation_run_forward_tick(1, &input_update, &source_result) == SIMULATION_TICK_CONTEXT_CHANGED);
            CHECK(source_result == INPUT_REPLAY_READY);
            CHECK(_time == 0 && !commits && input_update.active_tick && fixture_active);
            CHECK(native_calls == (unsigned)(endings[index] != FIXTURE_PHASE_APPLY));
            CHECK(key_calls == (unsigned)(endings[index] >= FIXTURE_PHASE_KEY_SCRIPT));
            CHECK(world_calls[FIXTURE_PHASE_PRE_LOGIC] == (unsigned)(endings[index] >= FIXTURE_PHASE_PRE_LOGIC));
            CHECK(world_calls[FIXTURE_PHASE_SCROLLER] == (unsigned)(endings[index] == FIXTURE_PHASE_POST_LOGIC));
            CHECK(world_calls[FIXTURE_PHASE_ENTITIES] == (unsigned)(endings[index] == FIXTURE_PHASE_POST_LOGIC));
            CHECK(world_calls[FIXTURE_PHASE_POST_LOGIC] == (unsigned)(endings[index] == FIXTURE_PHASE_POST_LOGIC));
            CHECK(!world_calls[FIXTURE_PHASE_SORT_IDS] && !world_calls[FIXTURE_PHASE_TEXT_EXPIRY]);
            /* The outer owner, rather than the world core, retires the
             * assigned input exactly once using the replacement clock. */
            CHECK(player_input_end_changed_context(&input_update));
            CHECK(!input_update.active_tick && !fixture_active && commits == 1);
            CHECK(finished_outcome == INPUT_TICK_CONTEXT_RETIRED && finished_time == 0);
            CHECK(next_tick_id == 1 && _time == 0);
        }
}

static void simulation_step_pause_contract(void)
{
    s_player_input_update input_update;
    e_input_replay_result source_result;
    int consumption;
    for(consumption = 0; consumption < 5; ++consumption)
    {
        fixture_reset();
        host_edges = FLAG_START;
        if(consumption == 1) input_all_consume = FLAG_START;
        if(consumption == 2) key_script_consume = FLAG_START;
        if(consumption == 3) consume_start_phase = FIXTURE_PHASE_POST_LOGIC;
        if(consumption == 4) nopause = 1;
        CHECK(player_input_prepare_update(&input_update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
        clear_trace();
        CHECK(simulation_run_forward_tick(1, &input_update, &source_result) ==
            (consumption ? SIMULATION_TICK_ADVANCED : SIMULATION_TICK_PAUSE_REQUESTED));
        CHECK(source_result == INPUT_REPLAY_READY && strcmp(phase_trace, "ANKLSBTEDUXF") == 0);
        CHECK(commits == 1 && _time == 101 && !input_update.active_tick);
        CHECK(world_calls[FIXTURE_PHASE_SORT_IDS] == 1 && world_calls[FIXTURE_PHASE_TEXT_EXPIRY] == 1);
        CHECK(!_pause); /* The ordinary outer update still owns the menu. */
    }
}

static void simulation_step_compatibility_contract(void)
{
    const struct
    {
        int ingame, screen, always;
        const char *trace;
    } cases[] = {
        {0, 0, 0, ""}, {0, 1, 0, "EU"}, {0, 0, 1, "LD"},
        {0, 1, 1, "LEDU"}, {2, 0, 0, ""}, {2, 1, 1, "LEDU"}
    };
    s_player_input_update input_update;
    e_input_replay_result source_result;
    unsigned callbacks_before;
    size_t index;
    int mode, step;
    for(mode = A_REC_REC; mode <= A_REC_PLAY; ++mode)
    {
        fixture_reset();
        fixture_recorder.status = mode;
        CHECK(player_input_prepare_update(&input_update, 1, mode) == INPUT_REPLAY_READY);
        CHECK(!input_update.tick_driven && legacy_mode == mode);
        player[0].newkeys = FLAG_ATTACK;
        execute_keyscripts(); /* Existing compatibility owner calls once. */
        callbacks_before = key_calls;
        for(step = 0; step < 2; ++step)
        {
            clear_trace();
            CHECK(simulation_run_forward_tick(1, &input_update, &source_result) == SIMULATION_TICK_ADVANCED);
            CHECK(source_result == INPUT_REPLAY_READY && strcmp(phase_trace, "LSBTEDUX") == 0);
            CHECK(key_calls == callbacks_before && !native_calls && !applications && !captures && !commits);
        }
        CHECK(_time == 102);
    }
    for(index = 0; index < sizeof(cases) / sizeof(cases[0]); ++index)
    {
        fixture_reset();
        level = NULL;
        screen_status = cases[index].screen ? IN_SCREEN_OPTIONS_MENU : IN_SCREEN_NONE;
        alwaysupdate = cases[index].always;
        CHECK(player_input_prepare_update(&input_update, cases[index].ingame, A_REC_STOP) == INPUT_REPLAY_READY);
        CHECK(!input_update.tick_driven);
        clear_trace();
        CHECK(simulation_run_forward_tick(cases[index].ingame, &input_update, &source_result) == SIMULATION_TICK_ADVANCED);
        CHECK(source_result == INPUT_REPLAY_READY && strcmp(phase_trace, cases[index].trace) == 0);
        CHECK(_time == 101 && !applications && !commits && !native_calls && !key_calls);
        CHECK(world_calls[FIXTURE_PHASE_SORT_IDS] == (unsigned)cases[index].screen);
        CHECK(!world_calls[FIXTURE_PHASE_TEXT_EXPIRY]);
        if(cases[index].screen) CHECK(world_clocks[FIXTURE_PHASE_SORT_IDS] == 101);
    }
    fixture_reset();
    CHECK(player_input_prepare_update(&input_update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    fixture_recorder.status = A_REC_REC;
    CHECK(simulation_run_forward_tick(1, &input_update, &source_result) == SIMULATION_TICK_ADVANCED);
    CHECK(input_update.tick_driven && native_mode == A_REC_STOP && applications == 1 && commits == 1);
}

static void simulation_step_timer_contract(void)
{
    const struct
    {
        int timed, type, absent, joining, shared_credits, separate, player_credit, frozen;
        uint64_t before, after;
        unsigned timeouts, status;
    } cases[] = {
        /* Running timed level; timeout wins over remaining shared credits. */
        {1, 0, 0, 0, 0, 0, 0, 0, 3, 2, 0, 1},
        {1, 0, 0, 0, 5, 0, 0, 0, 0, 0, 1, 1},
        /* An active join postpones timeout; missing players can start the
         * ordinary level's untimed countdown, while a present player cannot. */
        {1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1},
        {0, 0, 1, 0, 0, 0, 0, 0, 3, 2, 0, 1},
        {0, 0, 0, 0, 0, 0, 0, 0, 3, 3, 0, 1},
        /* Type 2 skips status and untimed countdown, but permits settime. */
        {0, 2, 1, 0, 0, 0, 0, 0, 3, 3, 0, 0},
        {1, 2, 1, 0, 0, 0, 0, 0, 3, 2, 0, 0},
        /* Freeze affects the timer without suppressing other world phases. */
        {1, 0, 1, 0, 0, 0, 0, 1, 3, 3, 0, 1},
        /* Shared and individual credits use different exhaustion tests.
         * Put the remaining credit/join in the final slot to cover all players. */
        {0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1},
        {0, 0, 1, 0, 2, 0, 0, 0, 0, 0, 0, 1},
        {0, 0, 1, 0, 2, 1, 0, 0, 0, 0, 1, 1},
        {0, 0, 1, 0, 0, 1, 2, 0, 0, 0, 0, 1},
        {0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 1}
    };
    size_t index;
    int player_index;
    for(index = 0; index < sizeof(cases) / sizeof(cases[0]); ++index)
    {
        fixture_reset();
        fixture_level.settime = cases[index].timed;
        fixture_level.type = cases[index].type;
        if(cases[index].absent)
            for(player_index = 0; player_index < MAX_PLAYERS; ++player_index) player[player_index].ent = NULL;
        player[MAX_PLAYERS - 1].joining = cases[index].joining;
        player[MAX_PLAYERS - 1].credits = cases[index].player_credit;
        credits = cases[index].shared_credits;
        noshare = cases[index].separate;
        smartbomber = cases[index].frozen ? &fixture_entity : NULL;
        timeleft = cases[index].before;
        CHECK(simulation_advance_world_tick(1, 0));
        CHECK(timeleft == cases[index].after && _time == 101);
        CHECK(world_calls[FIXTURE_PHASE_TIMEOUT] == cases[index].timeouts);
        CHECK(world_calls[FIXTURE_PHASE_STATUS] == cases[index].status);
        CHECK(world_calls[FIXTURE_PHASE_SCROLLER] == 1 && world_calls[FIXTURE_PHASE_BACKGROUND] == 1);
        CHECK(world_calls[FIXTURE_PHASE_ENTITIES] == 1 && world_calls[FIXTURE_PHASE_POST_LOGIC] == 1);
        CHECK(!applications && !captures && !commits);
    }
}

static void simulation_step_clock_and_retention_contract(void)
{
    s_player_input_update input_update;
    e_input_replay_result source_result;
    int post;
    for(post = 0; post <= 1; ++post)
    {
        fixture_reset();
        adjust_clock_phase = post ? FIXTURE_PHASE_POST_LOGIC : FIXTURE_PHASE_PRE_LOGIC;
        adjusted_clock = post ? 0 : 800;
        CHECK(player_input_prepare_update(&input_update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
        CHECK(simulation_run_forward_tick(1, &input_update, &source_result) == SIMULATION_TICK_ADVANCED);
        CHECK(application_time == 100 && _time == adjusted_clock + 1);
        CHECK(finished_time == adjusted_clock + 1 && commits == 1);
        CHECK(world_clocks[FIXTURE_PHASE_PRE_LOGIC] == 100);
        CHECK(world_clocks[FIXTURE_PHASE_ENTITIES] == (uint64_t)(post ? 100 : 800));
        CHECK(world_clocks[FIXTURE_PHASE_SORT_IDS] == adjusted_clock + 1);
        CHECK(world_clocks[FIXTURE_PHASE_TEXT_EXPIRY] == adjusted_clock + 1);
    }

    /* The world-step boundary must not retire a native opportunity itself.
     * Only the controlled consumer service invokes the production finisher. */
    fixture_reset();
    player[0].playkeys = FLAG_ATTACK;
    player[0].native_input_pending.press = FLAG_ATTACK;
    player[0].native_input_pending.release = FLAG_ATTACK;
    CHECK(simulation_advance_world_tick(1, 0));
    CHECK(player[0].playkeys == FLAG_ATTACK && player[0].native_input_pending.press == FLAG_ATTACK);
    CHECK(player[0].native_input_pending.release == FLAG_ATTACK);
    consume_entity_input = 1;
    CHECK(simulation_advance_world_tick(1, 0));
    CHECK(!player[0].playkeys && !player[0].native_input_pending.press && !player[0].native_input_pending.release);

    fixture_reset();
    player[MAX_PLAYERS - 1].playkeys = FLAG_START;
    player[MAX_PLAYERS - 1].native_input_pending.press = FLAG_START;
    player[MAX_PLAYERS - 1].native_input_pending.release = FLAG_START;
    CHECK(simulation_advance_world_tick(1, 0));
    CHECK(player[MAX_PLAYERS - 1].native_input_pending.press == FLAG_START);
    consume_join_input = 1;
    CHECK(simulation_advance_world_tick(1, 0));
    CHECK(!player[MAX_PLAYERS - 1].playkeys && !player[MAX_PLAYERS - 1].native_input_pending.press);
}

static void simulation_step_repeat_guard_contract(void)
{
    s_player_input_update input_update, before;
    e_input_replay_result source_result = INPUT_REPLAY_READY;
    fixture_reset();
    CHECK(player_input_prepare_update(&input_update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
    before = input_update;
    fixture_execution_mode = INPUT_EXECUTION_REPEAT;
    clear_trace();
    CHECK(simulation_run_forward_tick(1, &input_update, &source_result) == SIMULATION_TICK_INPUT_UNAVAILABLE);
    CHECK(source_result == INPUT_REPLAY_ERROR && execution_failures == 1);
    CHECK(!phase_count && _time == 100 && !applications && !native_calls && !commits);
    CHECK(!world_calls[FIXTURE_PHASE_PRE_LOGIC] && fixture_context);
    CHECK(!world_calls[FIXTURE_PHASE_SORT_IDS] && !world_calls[FIXTURE_PHASE_TEXT_EXPIRY]);
    CHECK(memcmp(&before, &input_update, sizeof(before)) == 0);
    fixture_execution_mode = INPUT_EXECUTION_FORWARD;
    CHECK(simulation_run_forward_tick(1, &input_update, &source_result) == SIMULATION_TICK_ADVANCED);
    CHECK(_time == 101 && commits == 1);
}

/*
 * Function: dc_simulation_numeric_environment
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Enter the production forward adapter from one hostile host environment.
 * Parameters: None; the shared visitor selects rounding, flags, and subnormal modes.
 * Returns: Nothing; successful, rejected, retired, and drifted paths must restore it.
 */
static void dc_simulation_numeric_environment(void)
{
    enum
    {
        NUMERIC_TICK_SUCCESS,
        NUMERIC_TICK_INPUT_FAILURE,
        NUMERIC_TICK_CONTEXT_CHANGE,
        NUMERIC_TICK_CONTROL_DRIFT,
        NUMERIC_TICK_CASE_COUNT
    };
    const s_native_float_test_environment caller = dc_native_float_test_environment();
    unsigned scenario;

    /* Every case uses fresh world/input ownership while retaining the same host state. */
    for(scenario = 0; scenario < NUMERIC_TICK_CASE_COUNT; ++scenario)
    {
        s_player_input_update input_update;
        e_input_replay_result source_result = INPUT_REPLAY_ERROR;
        e_simulation_tick_result result;

        fixture_reset();
        host_edges = FLAG_ATTACK;
        CHECK(player_input_prepare_update(&input_update, 1, A_REC_STOP) == INPUT_REPLAY_READY);
        fail_apply = scenario == NUMERIC_TICK_INPUT_FAILURE;
        numeric_profile_poison_finish = scenario == NUMERIC_TICK_CONTROL_DRIFT;
        if(scenario == NUMERIC_TICK_CONTEXT_CHANGE)
        {
            cancel_phase = FIXTURE_PHASE_PRE_LOGIC;
        }
        clear_trace();
        numeric_profile_watch = 1;
        result = simulation_run_forward_tick(1, &input_update, &source_result);
        numeric_profile_watch = 0;

        /* Admission, creator callbacks, world work, and completion all use the profile. */
        CHECK(numeric_profile_callbacks != 0);
        dc_native_float_test_environment_unchanged(caller);
        if(scenario == NUMERIC_TICK_INPUT_FAILURE)
        {
            CHECK(result == SIMULATION_TICK_INPUT_UNAVAILABLE && source_result == INPUT_REPLAY_ERROR);
            CHECK(_time == 100 && !world_calls[FIXTURE_PHASE_ENTITIES] && !commits);
        }
        else if(scenario == NUMERIC_TICK_CONTEXT_CHANGE)
        {
            CHECK(result == SIMULATION_TICK_CONTEXT_CHANGED && source_result == INPUT_REPLAY_READY);
            CHECK(_time == 0 && !world_calls[FIXTURE_PHASE_ENTITIES] && !commits);
            CHECK(player_input_end_changed_context(&input_update));
        }
        else
        {
            CHECK(result == (scenario == NUMERIC_TICK_CONTROL_DRIFT
                ? SIMULATION_TICK_COMMIT_UNAVAILABLE : SIMULATION_TICK_ADVANCED));
            CHECK(source_result == (scenario == NUMERIC_TICK_CONTROL_DRIFT
                ? INPUT_REPLAY_ERROR : INPUT_REPLAY_READY));
            CHECK(world_calls[FIXTURE_PHASE_ENTITIES] == 1 && _time == 101 && commits == 1);
        }
        dc_native_float_test_environment_unchanged(caller);
    }
}

/*
 * Function: dc_simulation_numeric_contract
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Cover production forward ticks under every supported hostile environment.
 * Parameters: None.
 * Returns: Nothing; the shared visitor also restores the test process environment.
 */
static void dc_simulation_numeric_contract(void)
{
    /* The matrix includes independent FTZ/DAZ settings and preexisting sticky flags. */
    CHECK(dc_native_float_test_visit_environments(dc_simulation_numeric_environment) != 0);
}

int main(void)
{
    policy_contract();
    screen_lifecycle_policy_contract();
    capture_and_tick_contract();
    failure_contract();
    context_contract();
    recorder_transition_contract();
    key_callback_cancellation_contract();
    presentation_and_pause_contract();
    playback_boundary_contract();
    repeated_immediate_refresh_contract();
    simulation_step_order_contract();
    simulation_step_source_contract();
    simulation_step_context_contract();
    simulation_step_pause_contract();
    simulation_step_compatibility_contract();
    simulation_step_timer_contract();
    simulation_step_clock_and_retention_contract();
    simulation_step_repeat_guard_contract();
    dc_simulation_numeric_contract();
    printf("input tick engine checks passed: %u\n", checks);
    return 0;
}
