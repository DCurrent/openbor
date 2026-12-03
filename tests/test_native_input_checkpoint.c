/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Exercise the engine checkpoint and native continuation against the actual
 * input mapper, queue owner, timeline, and applied-state checkpoint. World and
 * script services remain controlled: this fixture does not claim a complete
 * entity simulation rewind or invoke native gameplay physics.
 */
#include "openbor.h"
#include "bitmask.h"
#include "native_numeric.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef printf

static unsigned checks, allocation_calls, allocation_failure;
static int watch_allocations;
#define CHECK(value) do { ++checks; assert(value); } while(0)
#define NATIVE_FLOAT_TEST_CHECK(value, label) CHECK(value)
#include "native_float_test_environment.h"
#undef NATIVE_FLOAT_TEST_CHECK
void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *pointer, size_t size);
static int refuse_allocation(void)
{
    return watch_allocations && ++allocation_calls == allocation_failure;
}
void *__wrap_malloc(size_t size)
{
    return refuse_allocation() ? NULL : __real_malloc(size);
}
void *__wrap_calloc(size_t count, size_t size)
{
    return refuse_allocation() ? NULL : __real_calloc(count, size);
}
void *__wrap_realloc(void *pointer, size_t size)
{
    return refuse_allocation() ? NULL : __real_realloc(pointer, size);
}

static Uint8 keyboard[SDL_NUM_SCANCODES];
static unsigned keyboard_reads, polls, joystick_polls, tick_reads;
static unsigned mode_calls, fullscreen_calls, shutdown_calls, callbacks, inputall_calls;
static unsigned video_events, vibrations, rumble_calls, keyscript_calls;
static unsigned repeat_policy_calls;
static int repeat_policy_enabled, repeat_inputall_update, repeat_keyscript_update;
static int repeat_early_violation, repeat_inputall_clock_change;
static int numeric_profile_watch, numeric_profile_poison_keyscript;
static unsigned numeric_profile_callbacks;
static key_mask_t keyscript_consumption;

/*
 * Function: dc_require_numeric_profile
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Observe the numeric profile at real callback and update boundaries.
 * Parameters: None; the surrounding contract enables observation for scoped entries.
 * Returns: Nothing; any callback reached with uncontrolled settings fails the test.
 */
static void dc_require_numeric_profile(void)
{
    /* Ordinary fixture setup remains outside the execution boundary being tested. */
    if(numeric_profile_watch)
    {
        CHECK(native_numeric_is_controlled());
        ++numeric_profile_callbacks;
    }
}

static const Uint8 *fixture_keyboard(int *count)
{
    ++keyboard_reads;
    if(count) *count = SDL_NUM_SCANCODES;
    return keyboard;
}
static int fixture_poll(SDL_Event *event) { ++polls; return SDL_PollEvent(event); }
static void fixture_joysticks(void) { ++joystick_polls; SDL_JoystickUpdate(); }
static Uint32 fixture_ticks(void) { ++tick_reads; return SDL_GetTicks(); }
static int fixture_relative(SDL_bool enable) { (void)enable; ++mode_calls; return 0; }
static void fixture_start_text(void) { ++mode_calls; }
static void fixture_stop_text(void) { ++mode_calls; }
static int fixture_cursor(int visible) { ++mode_calls; return visible; }
static int fixture_rumble(SDL_Haptic *haptic, float strength, Uint32 length)
{
    (void)haptic; (void)strength; (void)length;
    ++rumble_calls;
    return 0;
}
#define SDL_GetKeyboardState fixture_keyboard
#define SDL_PollEvent fixture_poll
#define SDL_JoystickUpdate fixture_joysticks
#define SDL_GetTicks fixture_ticks
#define SDL_SetRelativeMouseMode fixture_relative
#define SDL_StartTextInput fixture_start_text
#define SDL_StopTextInput fixture_stop_text
#define SDL_ShowCursor fixture_cursor
#define SDL_HapticRumblePlay fixture_rumble
#include "../engine/sdl/control.c"
#undef SDL_GetKeyboardState
#undef SDL_PollEvent
#undef SDL_JoystickUpdate
#undef SDL_GetTicks
#undef SDL_SetRelativeMouseMode
#undef SDL_StartTextInput
#undef SDL_StopTextInput
#undef SDL_ShowCursor
#undef SDL_HapticRumblePlay
#undef main

int default_keys[MAX_BTN_NUM];
s_playercontrols default_control;
SDL_Window *window;
s_videomodes stored_videomodes;
int stretch;
s_player player[MAX_PLAYERS];
static s_playercontrols controls[MAX_PLAYERS];
s_playercontrols *playercontrolpointers[MAX_PLAYERS];
static entity fixture_entities[MAX_PLAYERS];
static s_com hold_command;
static s_level fixture_level, other_level;
s_level *level;
static s_set_entry fixture_sets[2];
s_set_entry *levelsets = fixture_sets;
int current_set, _pause, endgame, goto_mainmenu_flag;
entity *smartbomber, *textbox;
uint64_t _time;
key_mask_t bothkeys, bothnewkeys;
e_screen_status screen_status;
char *currentScene;
static a_playrecstatus fixture_recorder;
a_playrecstatus *playrecstatus = &fixture_recorder;
Script *pcurrentscript;
static Script fixture_script;
s_global_config global_config;
static s_native_input_checkpoint *callback_checkpoint;
static unsigned callback_refusals, update_calls;
static key_mask_t inputall_consumption;
enum { EVENT_LIMIT = 256, QUEUE_LIMIT = 8, SUFFIX_COUNT = 3 };
static s_player_input_event delivered[EVENT_LIMIT];
static unsigned delivered_count;
static const uint64_t fixture_time = (UINT64_C(1) << 38) + 100;

char *ob_gettrans(char *id) { return id; }
void video_fullscreen_flip(void) { ++fullscreen_calls; }
void borShutdown(int status, const char *message, ...)
{
    (void)status; (void)message; ++shutdown_calls;
}
void get_now_string(char buffer[], unsigned size, char *pattern)
{
    (void)pattern; snprintf(buffer, size, "native-checkpoint-test");
}
#ifdef ANDROID
/* The Android backend uses the same checkpoint owner. Supply its host
 * services without requiring a device, and count those effects too so a
 * checkpoint cannot silently poll touch, vibrate, or dispatch video events. */
int nativeWidth = 800, nativeHeight = 480;
s_savedata savedata;
float bx[MAXTOUCHB], by[MAXTOUCHB], br[MAXTOUCHB];
unsigned touchstates[MAXTOUCHB];
unsigned timer_gettick(void) { ++tick_reads; return 0; }
void jniutils_vibrate_device(void) { ++vibrations; }
void video_handle_event(const SDL_Event *event) { (void)event; ++video_events; }
#endif
int is_frozen(entity *object) { (void)object; return 0; }
/* This fixture exercises the strict standalone input API. Coordinated entity
 * projection is covered with its production component in the simulation
 * suite; reaching either path here would weaken standalone world guards. */
int native_entity_checkpoint_validate(const s_native_entity_checkpoint_restore *plan)
{
    (void)plan; CHECK(0); return 0;
}
int native_entity_checkpoint_player_matches(const s_native_entity_checkpoint_restore *plan,
    const s_entity_reference *reference, int playerindex, int direction, uint64_t stalltime,
    uint64_t command_time)
{
    (void)plan; (void)reference; (void)playerindex; (void)direction; (void)stalltime; (void)command_time;
    CHECK(0); return 0;
}
int native_world_checkpoint_input_matches(const s_native_world_checkpoint_restore *plan,
    uint64_t time, const void *level_owner, int set)
{
    (void)plan; (void)time; (void)level_owner; (void)set;
    CHECK(0); return 0;
}
void execute_input_scripts(int index)
{
    dc_require_numeric_profile();
    ++inputall_calls;
    if(index == 0) player[index].playkeys &= ~inputall_consumption;
    if(index == 0 && repeat_inputall_update) update(1, 0);
    if(index == 0 && repeat_inputall_clock_change) ++_time;
}
void execute_keyscripts(void)
{
    dc_require_numeric_profile();
    ++keyscript_calls;
    CHECK(control_input_execution_mode() == INPUT_EXECUTION_REPEAT);
    player[0].playkeys &= ~keyscript_consumption;
    if(repeat_keyscript_update) update(1, 0);
    if(numeric_profile_poison_keyscript)
    {
        /* The enclosing repeat scope must refuse to certify changed controls. */
        CHECK(fesetround(FE_UPWARD) == 0);
    }
}
static void player_input_early_callback(s_player_input *input,
    s_player_input_event *event, void *context);
static void player_input_event_callback(s_player_input *input,
    s_player_input_event *event, void *context);
static void update_internal(int ingame, int usevwait);
static void repeat_policy_event(void);
#include "native_input_checkpoint.inc"

typedef struct s_host_counts
{
    unsigned keyboard, events, joysticks, ticks, modes, fullscreen, shutdown;
    unsigned callbacks, inputall, video_events, vibrations, rumble, keyscripts;
} s_host_counts;

static s_host_counts host_counts(void)
{
    s_host_counts result = {keyboard_reads, polls, joystick_polls, tick_reads,
        mode_calls, fullscreen_calls, shutdown_calls, callbacks, inputall_calls,
        video_events, vibrations, rumble_calls, keyscript_calls};
    return result;
}
static void host_unchanged(s_host_counts before)
{
    s_host_counts after = host_counts();
    CHECK(memcmp(&before, &after, sizeof(before)) == 0);
}

/* Repeated execution intentionally runs ordinary callbacks. Keep host effect
 * counters separate so those callbacks cannot hide a nested physical poll or
 * text/mouse mode change behind an otherwise deterministic input trace. */
static void host_effects_unchanged(s_host_counts before)
{
    s_host_counts after = host_counts();
    after.callbacks = before.callbacks;
    after.inputall = before.inputall;
    after.keyscripts = before.keyscripts;
    CHECK(memcmp(&before, &after, sizeof(after)) == 0);
}

/* Capture complete player/world structs as an independent observation. This
 * catches accidental restoration of non-input fields as well as omissions.
 * Queue ownership is normalized only for successful semantic comparisons;
 * refused operations must preserve the original pointers and capacities. */
typedef struct s_fixture_image
{
    s_player players[MAX_PLAYERS];
    entity entities[MAX_PLAYERS];
    s_player_input_event queued[MAX_PLAYERS][QUEUE_LIMIT];
    s_playercontrols controls[MAX_PLAYERS], defaults;
    s_input_device_state safe, last;
    s_input_native_sources native[MAX_PLAYERS], preview[MAX_PLAYERS];
    s_input_native_blocks blocks[MAX_PLAYERS], preview_blocks[MAX_PLAYERS];
    uint32_t previous[MAX_PLAYERS];
    unsigned char consumed_keys[MAX_PLAYERS][PLAYER_INPUT_KEY_COUNT];
    uint64_t consumed_controllers[MAX_PLAYERS][JOY_LIST_TOTAL];
    unsigned char shortcuts[PLAYER_INPUT_KEY_COUNT], safe_shortcuts[PLAYER_INPUT_KEY_COUNT];
    uint64_t world_time;
    key_mask_t keys, fresh;
    int keyboard_owner, mouse_owner;
} s_fixture_image;

static void image_capture(s_fixture_image *image, int normalize)
{
    int index;
    size_t event;
    memset(image, 0, sizeof(*image));
    memcpy(image->players, player, sizeof(player));
    memcpy(image->entities, fixture_entities, sizeof(fixture_entities));
    memcpy(image->controls, controls, sizeof(controls));
    image->defaults = default_control;
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        const s_player_input *input = &player[index].input;
        CHECK(input->event_count <= QUEUE_LIMIT);
        for(event = 0; event < input->event_count; ++event)
            image->queued[index][event] = input->events[
                (input->event_head + event) % input->event_capacity];
        if(normalize)
        {
            image->players[index].input.events = NULL;
            image->players[index].input.event_head = 0;
            image->players[index].input.event_capacity = 0;
        }
    }
    image->safe = input_safe_devices;
    image->last = input_last_devices;
    memcpy(image->native, input_native_sources, sizeof(image->native));
    memcpy(image->preview, input_preview_sources, sizeof(image->preview));
    memcpy(image->blocks, input_safe_blocks, sizeof(image->blocks));
    memcpy(image->preview_blocks, input_preview_blocks, sizeof(image->preview_blocks));
    memcpy(image->previous, input_previous_processing, sizeof(image->previous));
    memcpy(image->consumed_keys, input_consumed_keys, sizeof(image->consumed_keys));
    memcpy(image->consumed_controllers, input_consumed_controllers, sizeof(image->consumed_controllers));
    memcpy(image->shortcuts, input_shortcut_keys, sizeof(image->shortcuts));
    memcpy(image->safe_shortcuts, input_safe_shortcuts, sizeof(image->safe_shortcuts));
    image->world_time = _time;
    image->keys = bothkeys;
    image->fresh = bothnewkeys;
    image->keyboard_owner = input_keyboard_player;
    image->mouse_owner = input_mouse_player;
}
static void image_matches(const s_fixture_image *expected, int normalize)
{
    static s_fixture_image actual;
    image_capture(&actual, normalize);
    CHECK(memcmp(&actual, expected, sizeof(actual)) == 0);
}

static void player_input_early_callback(s_player_input *input,
    s_player_input_event *event, void *context)
{
    dc_require_numeric_profile();
    (void)context;
    ++callbacks;
    if(repeat_policy_enabled)
    {
        CHECK(control_input_execution_mode() == INPUT_EXECUTION_REPEAT);
        CHECK(player_input_event_is_current(input, event));
    }
    if(repeat_early_violation)
    {
        CHECK(control_input_execution_mode() == INPUT_EXECUTION_REPEAT);
        CHECK(!control_set_tick_context(0));
    }
    if(callback_checkpoint && event->type == INPUT_EVENT_KEY_PRESS)
    {
        s_native_input_checkpoint *owner = callback_checkpoint;
        CHECK(!native_input_checkpoint_capture(&callback_checkpoint));
        CHECK(callback_checkpoint == owner);
        CHECK(!native_input_checkpoint_restore(owner));
        CHECK(player_input_event_is_current(input, event));
        ++callback_refusals;
    }
}
static void player_input_event_callback(s_player_input *input,
    s_player_input_event *event, void *context)
{
    dc_require_numeric_profile();
    (void)input; (void)context;
    ++callbacks;
    CHECK(delivered_count < EVENT_LIMIT);
    delivered[delivered_count++] = *event;
    if(repeat_policy_enabled && event->type == INPUT_EVENT_KEY_PRESS &&
       event->code == SDL_SCANCODE_F6) repeat_policy_event();
}

/* This stand-in exercises the extracted public update wrapper, including a
 * recursive update and early return. The real implementation has several
 * exits; none may leak its depth or expose a checkpoint boundary inside it. */
static void update_internal(int ingame, int usevwait)
{
    s_native_input_checkpoint *owner = callback_checkpoint;
    dc_require_numeric_profile();
    (void)usevwait;
    ++update_calls;
    CHECK(native_input_update_depth == (unsigned)(ingame ? 1 : 2));
    CHECK(!native_input_checkpoint_capture(&callback_checkpoint));
    CHECK(callback_checkpoint == owner);
    CHECK(!native_input_checkpoint_restore(owner));
    if(ingame) update(0, 0);
}

static void setup(void)
{
    int index, key;
    CHECK(SDL_Init(SDL_INIT_EVENTS | SDL_INIT_JOYSTICK) == 0);
    control_init(0);
    memset(&hold_command, 0, sizeof(hold_command));
    hold_command.steps = 2;
    hold_command.input[0].hold_trigger = FLAG_ATTACK;
    hold_command.input[0].hold_time = 1;
    hold_command.input[1].hold_trigger = FLAG_ATTACK;
    hold_command.input[1].hold_time = 3;
    global_config.command_time = 100;
    fixture_sets[0].maxplayers = MAX_PLAYERS;
    fixture_sets[1].maxplayers = MAX_PLAYERS;
    _time = fixture_time;
    level = &fixture_level;
    CHECK(entity_pool_reserve(MAX_PLAYERS));
    for(key = 0; key < JOY_MAX_INPUTS; ++key) default_control.settings[key] = CONTROL_NONE;
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        entity *object = &fixture_entities[index];
        object->exists = 1;
        object->pool_id = (uint64_t)index;
        object->unique_id = (UINT64_C(1) << 40) + (uint64_t)index;
        object->playerindex = index;
        object->direction = DIRECTION_RIGHT;
        object->command_time = _time + 100;
        object->stalltime = _time - 100;
        object->position.x = 20.0f + index;
        object->energy_state.health_current = 100 + index;
        object->modeldata.special = &hold_command;
        object->modeldata.specials_loaded = 1;
        CHECK(entity_pool_set(index, object));
        CHECK(entity_pool_begin_lifetime(index, object, object->unique_id));
        player[index].ent = object;
        player[index].native_input_entity = object;
        player[index].score = 300 + index;
        player[index].lives = 5 + index;
        player_input_init(&player[index].input, index);
        CHECK(player_input_set_processing(&player[index].input, INPUT_PROCESS_ALL));
        control_set_player_input(index, &player[index].input);
        playercontrolpointers[index] = &controls[index];
        for(key = 0; key < JOY_MAX_INPUTS; ++key) controls[index].settings[key] = CONTROL_NONE;
        control_setkey(&controls[index], FLAG_ATTACK, SDL_SCANCODE_A);
        control_setkey(&controls[index], FLAG_JUMP, SDL_SCANCODE_B);
        control_setkey(&controls[index], FLAG_ATTACK2, SDL_SCANCODE_C);
        control_setkey(&controls[index], FLAG_MOVERIGHT, SDL_SCANCODE_RIGHT);
    }
    control_set_input_callbacks(player_input_early_callback, player_input_event_callback, NULL);
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 0));
    CHECK(control_input_set_owner(INPUT_DEVICE_MOUSE, 0));
    CHECK(control_reset_live_input_context(playercontrolpointers, MAX_PLAYERS, _time, 0));
}

static void cleanup(void)
{
    int index;
    callback_checkpoint = NULL;
    control_set_input_callbacks(NULL, NULL, NULL);
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        control_set_player_input(index, NULL);
        player_input_free(&player[index].input);
    }
    control_exit();
    entity_pool_reset();
    SDL_Quit();
}

static void queue_each(int value)
{
    int index;
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        s_player_input_event event = {0};
        event.type = INPUT_EVENT_TEXT_INPUT;
        event.ticks = (UINT64_C(1) << 35) + value;
        event.value = value + index;
        strcpy(event.text, "retained input");
        CHECK(player_input_enqueue(&player[index].input, &event));
    }
}

static void frame_init(s_input_frame *frame, const s_input_device_state *baseline)
{
    input_frame_init(frame);
    frame->devices = *baseline;
    frame->devices.focused = frame->devices.controllers_enabled = 1;
    frame->devices.focus_regained = 0;
    frame->devices.ticks = (UINT64_C(1) << 35) + 100;
}
static void frame_key(s_input_frame *frame, int code, int down)
{
    s_input_observation observation = {0};
    s_player_input_event *event = &observation.data.event;
    size_t origin;
    observation.type = INPUT_OBSERVATION_EVENT;
    observation.focused = 1;
    observation.ticks = ++frame->devices.ticks;
    event->type = down ? INPUT_EVENT_KEY_PRESS : INPUT_EVENT_KEY_RELEASE;
    event->device = INPUT_DEVICE_KEYBOARD;
    event->code = code;
    event->keycode = code + 1000;
    frame->devices.keyboard[code] = down != 0;
    CHECK(input_frame_append_observation(frame, &observation, &origin));
    CHECK(input_frame_append_linked(frame, 0, &frame->observations[origin].data.event, origin));
}
static void frame_end(s_input_frame *frame)
{
    s_input_observation observation = {0};
    observation.type = INPUT_OBSERVATION_SNAPSHOT;
    observation.focused = 1;
    observation.ticks = ++frame->devices.ticks;
    observation.data.snapshot = frame->devices;
    CHECK(input_frame_append_observation(frame, &observation, NULL));
}
static void apply_frame(const s_input_frame *frame, uint64_t time, uint64_t id)
{
    s_input_tick_view view = {0};
    _time = time;
    view.frame = frame;
    view.world_time = time;
    view.tick_id = id;
    view.context_id = input_tick_timeline.context_id;
    CHECK(control_apply_input_tick(playercontrolpointers, MAX_PLAYERS, &view));
    inputrefresh_native(A_REC_STOP, 1);
}

static void prime_native(void)
{
    s_input_frame frame;
    int index, entry;
    /* Retire the controlled-context reset before seeding an already-running
     * native history. The first admission otherwise intentionally cancels it. */
    inputrefresh_native(A_REC_STOP, 1);
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        /* Fill through a wrap so restore must preserve physical ring slots
         * and the cursor, not merely the recent events in display order. */
        for(entry = 0; entry < MAX_SPECIAL_INPUTS + 5; ++entry)
        {
            s_command_input_event event = {0};
            event.press = FLAG_ATTACK6;
            event.time = fixture_time - 1;
            event.ticks = (UINT64_C(1) << 34) + entry;
            command_input_history_push(&player[index], &event);
        }
        player[index].prevkeys = UINT64_C(1) << 63;
        player[index].disablekeys = UINT64_C(1) << 62;
        player[index].command_input_hold_start_time[63] = fixture_time - 20;
        player[index].command_input_hold_start_valid = UINT64_C(1) << 63;
        player[index].command_input_hold_trigger_time[63] = fixture_time - 10;
        player[index].command_input_hold_trigger_valid = UINT64_C(1) << 63;
    }
    frame_init(&frame, &input_safe_devices);
    frame_key(&frame, SDL_SCANCODE_A, 1);
    frame_key(&frame, SDL_SCANCODE_B, 1);
    frame_key(&frame, SDL_SCANCODE_B, 0);
    frame_key(&frame, SDL_SCANCODE_C, 1);
    frame_key(&frame, SDL_SCANCODE_C, 0);
    frame_key(&frame, SDL_SCANCODE_RIGHT, 1);
    frame_end(&frame);
    inputall_consumption = FLAG_ATTACK2;
    apply_frame(&frame, fixture_time, UINT64_C(1) << 40);
    CHECK(player[0].native_input_pending.press & FLAG_JUMP);
    CHECK(!(player[0].native_input_pending.press & FLAG_ATTACK2));
    CHECK(!(player[0].playkeys & FLAG_ATTACK2));
    CHECK(player[0].native_input_pending.release & FLAG_JUMP);
    CHECK(player[0].command_input_count == MAX_SPECIAL_INPUTS);
    CHECK(player[0].command_input_index == 6);
    player_native_input_charge_start(&player[0], player[0].ent);
    CHECK(player[0].native_input_pending.charge_eligible & FLAG_ATTACK);
    input_frame_free(&frame);
    _time = fixture_time + 1;
}

static void compare_frame(const s_input_frame *left, const s_input_frame *right)
{
    CHECK(memcmp(&left->devices, &right->devices, sizeof(left->devices)) == 0);
    CHECK(left->event_count == right->event_count);
    CHECK(left->observation_count == right->observation_count);
    if(left->event_count)
        CHECK(memcmp(left->events, right->events, left->event_count * sizeof(*left->events)) == 0);
    if(left->observation_count)
        CHECK(memcmp(left->observations, right->observations,
            left->observation_count * sizeof(*left->observations)) == 0);
}

static void continuation_contract(void)
{
    s_native_input_checkpoint *checkpoint = NULL;
    s_input_frame suffix[SUFFIX_COUNT], originals[SUFFIX_COUNT];
    s_input_frame pending = {0}, future = {0};
    s_input_timeline timeline;
    s_input_device_state observed;
    static s_fixture_image captured, expected[SUFFIX_COUNT];
    s_player_input_event expected_delivery[EVENT_LIMIT];
    unsigned expected_count;
    uint64_t checkpoint_next_id, forward_id;
    s_host_counts host;
    int iteration, step, index;
    prime_native();
    queue_each(100);
    image_capture(&captured, 1);
    host = host_counts();
    CHECK(native_input_checkpoint_capture(&checkpoint));
    checkpoint_next_id = input_tick_timeline.next_tick_id;
    host_unchanged(host);
    image_matches(&captured, 1);
    for(step = 0; step < SUFFIX_COUNT; ++step)
    {
        frame_init(&suffix[step], step ? &suffix[step - 1].devices : &input_safe_devices);
        if(step == 1)
        {
            frame_key(&suffix[step], SDL_SCANCODE_B, 1);
            frame_key(&suffix[step], SDL_SCANCODE_B, 0);
            frame_key(&suffix[step], SDL_SCANCODE_C, 1);
            frame_key(&suffix[step], SDL_SCANCODE_C, 0);
        }
        if(step == 2)
        {
            frame_key(&suffix[step], SDL_SCANCODE_A, 0);
            frame_key(&suffix[step], SDL_SCANCODE_RIGHT, 0);
        }
        frame_end(&suffix[step]);
        input_frame_init(&originals[step]);
        CHECK(input_frame_copy(&originals[step], &suffix[step]));
    }
    expected_count = 0;
    for(iteration = 0; iteration < 2; ++iteration)
    {
        delivered_count = 0;
        for(step = 0; step < SUFFIX_COUNT; ++step)
        {
            apply_frame(&suffix[step], fixture_time + 1 + step,
                (UINT64_C(1) << 40) + 1 + step);
            CHECK(!(player[0].playkeys & FLAG_ATTACK2));
            if(step == 0)
            {
                uint64_t newest = (player[0].command_input_index - 1) & SPECIAL_INPUT_INDEX_MASK;
                CHECK(player[0].command_input_history[newest].hold == FLAG_ATTACK);
                CHECK(command_input_hold_trigger_collect(&player[0], FLAG_ATTACK, _time) == 0);
                command_input_history_consume_hold_trigger(&player[0], 0, FLAG_ATTACK);
                CHECK(player[0].playkeys & FLAG_JUMP);
            }
            if(step == 1)
            {
                CHECK(player[0].newkeys & FLAG_JUMP);
                command_input_history_consume_latest_press(&player[0]);
            }
            if(step == 2)
            {
                CHECK(player_native_input_charge_ready(&player[0], player[0].ent, 1));
                CHECK(player[0].native_input_pending.release & FLAG_ATTACK);
            }
            for(index = 0; index < MAX_PLAYERS; ++index) player_native_input_finish(&player[index]);
            CHECK(!(player[0].playkeys & FLAG_JUMP));
            CHECK(!player[0].native_input_pending.press && !player[0].native_input_pending.release);
            compare_frame(&suffix[step], &originals[step]);
            if(iteration) image_matches(&expected[step], 1);
            else image_capture(&expected[step], 1);
        }
        if(iteration)
        {
            CHECK(delivered_count == expected_count);
            CHECK(memcmp(delivered, expected_delivery, expected_count * sizeof(*delivered)) == 0);
            break;
        }
        expected_count = delivered_count;
        memcpy(expected_delivery, delivered, expected_count * sizeof(*delivered));
        /* Continue live collection while the input-only checkpoint waits.
         * Restore must not rewind that timeline or consume its future input. */
        CHECK(control_prepare_tick_input(playercontrolpointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
        CHECK(control_begin_tick_input(playercontrolpointers, MAX_PLAYERS,
            ++_time, &forward_id, NULL) == INPUT_REPLAY_READY);
        CHECK(forward_id == checkpoint_next_id);
        CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, ++_time));
        CHECK(input_tick_timeline.next_tick_id > checkpoint_next_id);
        keyboard[SDL_SCANCODE_P] = 1;
        CHECK(control_capture_tick_input(playercontrolpointers, MAX_PLAYERS));
        keyboard[SDL_SCANCODE_Q] = 1;
        control_update(playercontrolpointers, MAX_PLAYERS);
        timeline = input_tick_timeline;
        observed = input_observed_devices;
        CHECK(input_frame_copy(&pending, &input_tick_timeline.pending.frame));
        CHECK(input_frame_copy(&future, &input_tick_timeline.future.frame));
        _time = fixture_time + 1; /* The future world owner supplies this. */
        host = host_counts();
        CHECK(native_input_checkpoint_restore(checkpoint));
        host_unchanged(host);
        image_matches(&captured, 1);
        CHECK(memcmp(&timeline, &input_tick_timeline, sizeof(timeline)) == 0);
        CHECK(memcmp(&observed, &input_observed_devices, sizeof(observed)) == 0);
        compare_frame(&pending, &input_tick_timeline.pending.frame);
        compare_frame(&future, &input_tick_timeline.future.frame);
        CHECK(!input_context_fresh);
    }
    compare_frame(&pending, &input_tick_timeline.pending.frame);
    compare_frame(&future, &input_tick_timeline.future.frame);
    for(step = 0; step < SUFFIX_COUNT; ++step)
    {
        input_frame_free(&suffix[step]);
        input_frame_free(&originals[step]);
    }
    input_frame_free(&pending);
    input_frame_free(&future);
    native_input_checkpoint_free(&checkpoint);
    CHECK(checkpoint == NULL);
}

static void restore_refused(const s_native_input_checkpoint *checkpoint)
{
    static s_fixture_image before;
    s_host_counts host = host_counts();
    image_capture(&before, 0);
    CHECK(!native_input_checkpoint_restore(checkpoint));
    image_matches(&before, 0);
    host_unchanged(host);
}
static void both_refused_at(s_native_input_checkpoint **checkpoint, int line)
{
    static s_fixture_image before;
    s_native_input_checkpoint *owner = *checkpoint;
    s_host_counts host = host_counts();
    int captured;
    image_capture(&before, 0);
    captured = native_input_checkpoint_capture(checkpoint);
    if(captured) fprintf(stderr, "Unexpected capture at fixture line %d\n", line);
    CHECK(!captured);
    CHECK(*checkpoint == owner);
    CHECK(!native_input_checkpoint_restore(owner));
    image_matches(&before, 0);
    host_unchanged(host);
}
#define both_refused(checkpoint) both_refused_at(checkpoint, __LINE__)

static void world_guards_contract(void)
{
    s_native_input_checkpoint *checkpoint = NULL, *owner;
    s_native_input_checkpoint_restore *plan = NULL;
    entity *last = &fixture_entities[MAX_PLAYERS - 1];
    uint64_t original_id;
    prime_native();
    queue_each(200);
    CHECK(native_input_checkpoint_capture(&checkpoint));
    player[0].keys = FLAG_ATTACK6;
    controls[0].keyflags = FLAG_ATTACK6;
    ++_time; restore_refused(checkpoint); --_time;
    level = &other_level; restore_refused(checkpoint); level = &fixture_level;
    current_set = 1; restore_refused(checkpoint); current_set = 0;
    player[MAX_PLAYERS - 1].ent = NULL; restore_refused(checkpoint); player[MAX_PLAYERS - 1].ent = last;
    ++last->unique_id; restore_refused(checkpoint); --last->unique_id;
    ++last->pool_id; both_refused(&checkpoint); --last->pool_id;
    ++last->playerindex; both_refused(&checkpoint); --last->playerindex;
    last->exists = 0; both_refused(&checkpoint); last->exists = 1;
    last->direction = DIRECTION_LEFT; restore_refused(checkpoint); last->direction = DIRECTION_RIGHT;
    ++last->stalltime; restore_refused(checkpoint); --last->stalltime;
    original_id = last->unique_id;
    last->unique_id = ENTITY_UNIQUE_ID_NONE; both_refused(&checkpoint);
    last->unique_id = ENTITY_UNIQUE_ID_ALL; both_refused(&checkpoint);
    last->unique_id = original_id;
    /* Invalid/unregistered pointers must be rejected before dereference. */
    player[MAX_PLAYERS - 1].ent = (entity *)(uintptr_t)1;
    player[MAX_PLAYERS - 1].native_input_entity = player[MAX_PLAYERS - 1].ent;
    both_refused(&checkpoint);
    player[MAX_PLAYERS - 1].ent = last;
    player[MAX_PLAYERS - 1].native_input_entity = last;
    owner = checkpoint;
    player[MAX_PLAYERS - 1].native_input_entity = NULL;
    CHECK(!native_input_checkpoint_capture(&checkpoint) && checkpoint == owner);
    /* Restoration owns this association, so a separately restored world may
     * legitimately arrive before native input has synchronized its pointer. */
    CHECK(native_input_checkpoint_restore(checkpoint));
    CHECK(player[MAX_PLAYERS - 1].native_input_entity == last);
    CHECK(player[0].keys == (FLAG_ATTACK | FLAG_MOVERIGHT));
    player[0].score = 987654;
    player[0].lives = 42;
    fixture_entities[0].position.x = 1024.0f;
    fixture_entities[0].energy_state.health_current = 7;
    last->command_time = 0;
    CHECK(native_input_checkpoint_restore(checkpoint));
    CHECK(player[0].score == 987654 && player[0].lives == 42);
    CHECK(fixture_entities[0].position.x == 1024.0f);
    CHECK(fixture_entities[0].energy_state.health_current == 7);
    CHECK(last->command_time == fixture_time + 100);

    /* Damon V. Caskey - 2026-12-02
     * Reusing an allocation or re-enabling EXISTS cannot revive a saved
     * player's reference, even when pool ID and native spawn ID match. */
    CHECK(entity_pool_set(last->pool_id, NULL));
    both_refused(&checkpoint);
    CHECK(entity_pool_set(last->pool_id, last));
    CHECK(entity_pool_begin_lifetime(last->pool_id, last, last->unique_id));
    restore_refused(checkpoint);
    CHECK(native_input_checkpoint_capture(&checkpoint));
    CHECK(native_input_checkpoint_prepare(checkpoint, &plan));
    entity_pool_end_lifetime(last->pool_id, last);
    CHECK(entity_pool_begin_lifetime(last->pool_id, last, last->unique_id));
    CHECK(!native_input_checkpoint_validate(plan));
    native_input_checkpoint_discard(&plan);
    restore_refused(checkpoint);
    native_input_checkpoint_free(&checkpoint);
}

static void foreign_callback(s_player_input *input, s_player_input_event *event, void *context)
{
    (void)input; (void)event; (void)context;
}
static void registrations_contract(void)
{
    s_native_input_checkpoint *checkpoint = NULL;
    s_player_input foreign;
    s_playercontrols foreign_controls;
    s_player_input *inputs[MAX_PLAYERS];
    int index;
    CHECK(native_input_checkpoint_capture(&checkpoint));
    for(index = 0; index < MAX_PLAYERS; ++index) inputs[index] = &player[index].input;
    CHECK(control_input_registration_matches(inputs, MAX_PLAYERS,
        player_input_early_callback, player_input_event_callback, NULL));
    CHECK(!control_input_registration_matches(NULL, MAX_PLAYERS,
        player_input_early_callback, player_input_event_callback, NULL));
    CHECK(!control_input_registration_matches(inputs, MAX_PLAYERS - 1,
        player_input_early_callback, player_input_event_callback, NULL));
    player_input_init(&foreign, MAX_PLAYERS - 1);
    control_set_player_input(MAX_PLAYERS - 1, &foreign);
    both_refused(&checkpoint);
    control_set_player_input(MAX_PLAYERS - 1, &player[MAX_PLAYERS - 1].input);
    restore_refused(checkpoint); /* Same address, different registration lifetime. */
    player_input_free(&foreign);
    CHECK(native_input_checkpoint_capture(&checkpoint));
    control_set_input_callbacks(foreign_callback, player_input_event_callback, NULL);
    both_refused(&checkpoint);
    control_set_input_callbacks(player_input_early_callback, player_input_event_callback, NULL);
    restore_refused(checkpoint);
    CHECK(native_input_checkpoint_capture(&checkpoint));
    control_set_input_callbacks(player_input_early_callback, player_input_event_callback, &foreign);
    both_refused(&checkpoint);
    control_set_input_callbacks(player_input_early_callback, player_input_event_callback, NULL);
    restore_refused(checkpoint);
    CHECK(native_input_checkpoint_capture(&checkpoint));
    foreign_controls = controls[MAX_PLAYERS - 1];
    playercontrolpointers[MAX_PLAYERS - 1] = &foreign_controls;
    both_refused(&checkpoint);
    CHECK(control_capture_tick_input(playercontrolpointers, MAX_PLAYERS));
    playercontrolpointers[MAX_PLAYERS - 1] = &controls[MAX_PLAYERS - 1];
    CHECK(control_capture_tick_input(playercontrolpointers, MAX_PLAYERS));
    restore_refused(checkpoint);
    CHECK(native_input_checkpoint_capture(&checkpoint));
    CHECK(control_set_tick_context(0));
    both_refused(&checkpoint);
    CHECK(control_reset_live_input_context(playercontrolpointers, MAX_PLAYERS, _time, 0));
    restore_refused(checkpoint);
    CHECK(native_input_checkpoint_capture(&checkpoint));
    /* The checkpoint owns storage, not the backend's continued lifetime. */
    control_exit();
    restore_refused(checkpoint);
    control_set_input_callbacks(NULL, NULL, NULL);
    for(index = 0; index < MAX_PLAYERS; ++index) control_set_player_input(index, NULL);
    both_refused(&checkpoint);
    native_input_checkpoint_free(&checkpoint);
    CHECK(checkpoint == NULL);
    native_input_checkpoint_free(&checkpoint);
    native_input_checkpoint_free(NULL);
}

static void boundaries_contract(void)
{
    s_native_input_checkpoint *checkpoint = NULL;
    s_input_frame frame;
    s_input_recording recording;
    CHECK(native_input_checkpoint_capture(&checkpoint));
    _pause = 1; both_refused(&checkpoint); _pause = 0;
    currentScene = "fixture"; both_refused(&checkpoint); currentScene = NULL;
    screen_status = IN_SCREEN_OPTIONS_MENU; both_refused(&checkpoint); screen_status = IN_SCREEN_NONE;
    endgame = 1; both_refused(&checkpoint); endgame = 0;
    goto_mainmenu_flag = 1; both_refused(&checkpoint); goto_mainmenu_flag = 0;
    fixture_recorder.status = A_REC_REC; both_refused(&checkpoint);
    fixture_recorder.status = A_REC_PLAY; both_refused(&checkpoint); fixture_recorder.status = A_REC_STOP;
    playrecstatus = NULL; both_refused(&checkpoint); playrecstatus = &fixture_recorder;
    player_input_legacy_draining = 1; both_refused(&checkpoint); player_input_legacy_draining = 0;
    pcurrentscript = &fixture_script; both_refused(&checkpoint); pcurrentscript = NULL;
    input_session_control.active = 1; both_refused(&checkpoint); input_session_control.active = 0;
    input_session_control.blocked = 1; both_refused(&checkpoint); input_session_control.blocked = 0;
    player[MAX_PLAYERS - 1].command_input_count = MAX_SPECIAL_INPUTS + 1;
    both_refused(&checkpoint); player[MAX_PLAYERS - 1].command_input_count = 0;
    player[MAX_PLAYERS - 1].command_input_index = MAX_SPECIAL_INPUTS;
    both_refused(&checkpoint); player[MAX_PLAYERS - 1].command_input_index = 0;
    callback_checkpoint = checkpoint;
    update(1, 0);
    CHECK(update_calls == 2 && !native_input_update_depth);
    CHECK(callback_checkpoint == checkpoint);
    callback_checkpoint = NULL;
    screen_status = IN_SCREEN_MENU | IN_SCREEN_TITLE | IN_SCREEN_SHOW_GO_ARROW;
    CHECK(native_input_checkpoint_restore(checkpoint));
    CHECK(native_input_checkpoint_capture(&checkpoint));
    screen_status = IN_SCREEN_NONE;
    CHECK(control_begin_tick_input(playercontrolpointers, MAX_PLAYERS, _time, NULL, NULL) == INPUT_REPLAY_READY);
    both_refused(&checkpoint);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, _time + 1));
    frame_init(&frame, &input_safe_devices);
    frame_key(&frame, SDL_SCANCODE_A, 1);
    frame_end(&frame);
    callback_checkpoint = checkpoint;
    apply_frame(&frame, _time, UINT64_C(1) << 40);
    CHECK(callback_refusals == 1 && callback_checkpoint == checkpoint);
    callback_checkpoint = NULL;
    input_frame_free(&frame);
    CHECK(native_input_checkpoint_restore(checkpoint));
    CHECK(control_reset_live_input_context(playercontrolpointers, MAX_PLAYERS, _time, 0));
    CHECK(native_input_checkpoint_capture(&checkpoint));
    input_recording_init(&recording);
    CHECK(control_start_input_recording(&recording, playercontrolpointers, MAX_PLAYERS));
    both_refused(&checkpoint);
    CHECK(control_stop_input_recording());
    CHECK(control_start_input_playback(&recording, playercontrolpointers, MAX_PLAYERS, _time));
    both_refused(&checkpoint);
    CHECK(control_stop_input_playback());
    CHECK(control_reset_live_input_context(playercontrolpointers, MAX_PLAYERS, _time, 0));
    CHECK(native_input_checkpoint_capture(&checkpoint));
    input_source_failed = 1; both_refused(&checkpoint); input_source_failed = 0;
    input_collection_failed = 1; both_refused(&checkpoint); input_collection_failed = 0;
    native_input_checkpoint_free(&checkpoint);
    input_recording_free(&recording);
}

static void change_native(void)
{
    int index;
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        player[index].keys = FLAG_ATTACK6;
        player[index].newkeys = FLAG_JUMP;
        player[index].playkeys = FLAG_SPECIAL;
        player[index].releasekeys = FLAG_ATTACK5;
        player[index].prevkeys = FLAG_ATTACK4;
        player[index].disablekeys = FLAG_ATTACK3;
        memset(player[index].command_input_history, 0, sizeof(player[index].command_input_history));
        memset(player[index].command_input_hold_start_time, 0, sizeof(player[index].command_input_hold_start_time));
        memset(player[index].command_input_hold_trigger_time, 0, sizeof(player[index].command_input_hold_trigger_time));
        player[index].command_input_hold_start_valid = FLAG_ATTACK6;
        player[index].command_input_hold_trigger_valid = FLAG_JUMP;
        player[index].command_input_index = 1;
        player[index].command_input_count = 1;
        player[index].native_input_pending.press = FLAG_SPECIAL;
        player[index].native_input_pending.release = FLAG_ATTACK5;
        player[index].native_input_pending.charge_eligible = FLAG_ATTACK;
        player[index].native_input_retaining = 0;
        fixture_entities[index].command_time = fixture_time + 999;
        controls[index].keyflags = FLAG_ATTACK6;
        player[index].input.next_sequence += 20;
    }
    bothkeys = FLAG_ATTACK6;
    bothnewkeys = FLAG_JUMP;
}

static void allocations_contract(void)
{
    s_native_input_checkpoint *owner = NULL, *original, *first_owner = NULL, *changed = NULL;
    static s_fixture_image first, second, raw;
    s_host_counts host;
    unsigned failure, calls, rejected;
    int accepted, index;
    prime_native();
    queue_each(300);
    image_capture(&first, 1);
    CHECK(native_input_checkpoint_capture(&owner));
    CHECK(native_input_checkpoint_capture(&first_owner));
    original = owner;
    change_native();
    queue_each(400);
    image_capture(&second, 1);
    CHECK(native_input_checkpoint_capture(&changed));
    rejected = 0;
    for(failure = 1; failure < 32; ++failure)
    {
        image_capture(&raw, 0);
        host = host_counts();
        allocation_calls = 0; allocation_failure = failure; watch_allocations = 1;
        accepted = native_input_checkpoint_capture(&owner);
        calls = allocation_calls; watch_allocations = 0;
        host_unchanged(host);
        image_matches(&raw, 0);
        if(accepted)
        {
            CHECK(failure > calls && owner != original);
            break;
        }
        ++rejected;
        CHECK(calls == failure && owner == original);
        CHECK(native_input_checkpoint_restore(owner));
        image_matches(&first, 1);
        CHECK(native_input_checkpoint_restore(changed));
        image_matches(&second, 1);
    }
    CHECK(rejected >= MAX_PLAYERS + 2 && failure < 32);
    CHECK(native_input_checkpoint_restore(first_owner));
    CHECK(native_input_checkpoint_capture(&owner));
    CHECK(native_input_checkpoint_restore(changed));
    /* Release only test-owned queue storage, keeping registered objects and
     * their logical lifetimes intact. Force every later-player reservation. */
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        s_player_input *input = &player[index].input;
        (free)(input->events);
        input->events = NULL;
        input->event_count = input->event_head = input->event_capacity = 0;
    }
    image_capture(&raw, 0);
    rejected = 0;
    for(failure = 1; failure < 32; ++failure)
    {
        host = host_counts();
        allocation_calls = 0; allocation_failure = failure; watch_allocations = 1;
        accepted = native_input_checkpoint_restore(owner);
        calls = allocation_calls; watch_allocations = 0;
        host_unchanged(host);
        if(accepted)
        {
            CHECK(failure > calls);
            image_matches(&first, 1);
            break;
        }
        ++rejected;
        CHECK(calls == failure);
        image_matches(&raw, 0);
    }
    CHECK(rejected >= MAX_PLAYERS * 2 && failure < 32);
    image_capture(&raw, 0);
    allocation_calls = 0; allocation_failure = 1; watch_allocations = 1;
    CHECK(native_input_checkpoint_restore(owner));
    watch_allocations = 0;
    CHECK(allocation_calls == 0);
    image_matches(&raw, 0);
    native_input_checkpoint_free(&owner);
    native_input_checkpoint_free(&changed);
    native_input_checkpoint_free(&first_owner);
}

static void empty_players_contract(void)
{
    s_native_input_checkpoint *checkpoint = NULL;
    int index;
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        player[index].ent = NULL;
        player[index].native_input_entity = NULL;
    }
    CHECK(native_input_checkpoint_capture(&checkpoint));
    player[MAX_PLAYERS - 1].ent = &fixture_entities[MAX_PLAYERS - 1];
    restore_refused(checkpoint);
    player[MAX_PLAYERS - 1].ent = NULL;
    player[0].playkeys = FLAG_START;
    bothkeys = FLAG_START;
    CHECK(native_input_checkpoint_restore(checkpoint));
    CHECK(!player[0].playkeys && !bothkeys);
    native_input_checkpoint_free(&checkpoint);
    CHECK(!native_input_checkpoint_restore(NULL));
    CHECK(!native_input_checkpoint_capture(NULL));
}

/* Damon V. Caskey - 2026-12-02
 * Preparation must reserve every queue without publishing either layer.
 * Final validation catches a changed boundary, and commit cannot discover
 * allocation failure after another coordinated component has committed. */
static void plans_contract(void)
{
    s_native_input_checkpoint *checkpoint = NULL;
    s_native_input_checkpoint_restore *plan = NULL, *previous;
    static s_fixture_image saved, working;
    s_host_counts host;
    unsigned failure, calls, rejected = 0;
    int accepted, index;
    prime_native(); queue_each(300);
    image_capture(&saved, 1);
    CHECK(native_input_checkpoint_capture(&checkpoint));
    change_native();
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        s_player_input *input = &player[index].input;
        (free)(input->events);
        input->events = NULL;
        input->event_count = input->event_head = input->event_capacity = 0;
    }
    image_capture(&working, 0); host = host_counts();
    CHECK(native_input_checkpoint_prepare(checkpoint, &plan));
    CHECK(native_input_checkpoint_validate(plan));
    image_matches(&working, 0); host_unchanged(host);
    for(failure = 1; failure < 32; ++failure)
    {
        previous = plan;
        allocation_calls = 0; allocation_failure = failure; watch_allocations = 1;
        accepted = native_input_checkpoint_prepare(checkpoint, &plan);
        calls = allocation_calls; watch_allocations = 0;
        image_matches(&working, 0); host_unchanged(host);
        if(accepted)
        {
            CHECK(failure > calls && plan != previous);
            break;
        }
        ++rejected;
        CHECK(calls == failure && plan == previous);
        CHECK(native_input_checkpoint_validate(plan));
    }
    CHECK(rejected >= MAX_PLAYERS * 2 + 2 && failure < 32);
    ++_time; CHECK(!native_input_checkpoint_validate(plan)); --_time;
    pcurrentscript = &fixture_script;
    CHECK(!native_input_checkpoint_validate(plan)); pcurrentscript = NULL;
    ++native_input_update_depth;
    CHECK(!native_input_checkpoint_validate(plan)); --native_input_update_depth;
    playercontrolpointers[0] = &controls[1];
    CHECK(!native_input_checkpoint_validate(plan)); playercontrolpointers[0] = &controls[0];
    fixture_entities[0].direction = DIRECTION_LEFT;
    CHECK(!native_input_checkpoint_validate(plan)); fixture_entities[0].direction = DIRECTION_RIGHT;
    input_relative_mouse_supported ^= 1;
    CHECK(!native_input_checkpoint_validate(plan)); input_relative_mouse_supported ^= 1;
    image_matches(&working, 0); host_unchanged(host);
    allocation_calls = 0; allocation_failure = 1; watch_allocations = 1;
    CHECK(native_input_checkpoint_validate(plan));
    native_input_checkpoint_commit(&plan);
    watch_allocations = 0;
    CHECK(!plan && allocation_calls == 0);
    image_matches(&saved, 1); host_unchanged(host);

    /* Metadata is owned by the explicit plan; adequate live queue capacity
     * must still be retained, and publication must make no allocation. */
    image_capture(&working, 0);
    allocation_calls = 0; allocation_failure = 0; watch_allocations = 1;
    CHECK(native_input_checkpoint_prepare(checkpoint, &plan));
    watch_allocations = 0; CHECK(allocation_calls == 2);
    CHECK(native_input_checkpoint_validate(plan));
    allocation_calls = 0; allocation_failure = 1; watch_allocations = 1;
    native_input_checkpoint_commit(&plan);
    watch_allocations = 0; CHECK(!plan && allocation_calls == 0);
    image_matches(&working, 0); host_unchanged(host);

    CHECK(native_input_checkpoint_prepare(checkpoint, &plan));
    previous = plan;
    CHECK(!native_input_checkpoint_prepare(NULL, &plan) && plan == previous);
    CHECK(!native_input_checkpoint_prepare(checkpoint, NULL));
    CHECK(!native_input_checkpoint_validate(NULL));
    /* An owner can retain its registration while replacing its queue. Such
     * storage no longer matches this plan's prepared capacity decision. */
    {
        s_player_input *input = &player[0].input;
        s_player_input_event *events = (malloc)(input->event_capacity * sizeof(*events));
        CHECK(events);
        memcpy(events, input->events, input->event_capacity * sizeof(*events));
        (free)(input->events); input->events = events;
        CHECK(!native_input_checkpoint_validate(plan));
        native_input_checkpoint_discard(&plan); CHECK(!plan);
    }
    CHECK(native_input_checkpoint_prepare(checkpoint, &plan));
    control_set_player_input(0, NULL);
    player_input_free(&player[0].input);
    CHECK(!native_input_checkpoint_validate(plan));
    native_input_checkpoint_discard(&plan); CHECK(!plan);
    native_input_checkpoint_discard(&plan); native_input_checkpoint_discard(NULL);
    native_input_checkpoint_commit(&plan); native_input_checkpoint_commit(NULL);
    native_input_checkpoint_free(&checkpoint);
}

/* Damon V. Caskey - 2026-12-02
 * Keep an independent copy of forward source ownership, packet contents and
 * cancellation fences. Historical callbacks must never edit pending input
 * which belongs to a later, ordinary simulation update. */
enum { FORWARD_PACKET_COUNT = 3, FORWARD_FENCE_LIMIT = 16 };
typedef struct s_forward_image
{
    s_input_timeline timeline;
    s_input_frame packets[FORWARD_PACKET_COUNT], legacy, live;
    s_input_tick_fence fences[FORWARD_PACKET_COUNT][FORWARD_FENCE_LIMIT];
    s_input_device_state observed;
    s_input_source_status source;
    s_input_tick_view assigned;
    unsigned char shortcuts[PLAYER_INPUT_KEY_COUNT];
    uint64_t controllers[JOY_LIST_TOTAL], lifecycle, context_time;
    int observed_valid, focused, regained, tick_enabled, tick_applied;
    int assigned_active, controlled, fresh, collecting_failed, releasing;
} s_forward_image;

static const s_input_tick_packet *forward_packet(int index)
{
    if(index == 0) return &input_tick_timeline.pending;
    if(index == 1) return &input_tick_timeline.future;
    return &input_tick_timeline.active;
}

static void forward_capture(s_forward_image *image)
{
    int index;
    memset(image, 0, sizeof(*image));
    image->timeline = input_tick_timeline;
    for(index = 0; index < FORWARD_PACKET_COUNT; ++index)
    {
        const s_input_tick_packet *packet = forward_packet(index);
        CHECK(packet->fence_count <= FORWARD_FENCE_LIMIT);
        CHECK(input_frame_copy(&image->packets[index], &packet->frame));
        if(packet->fence_count) memcpy(image->fences[index], packet->fences,
            packet->fence_count * sizeof(*packet->fences));
    }
    CHECK(input_frame_copy(&image->legacy, &input_legacy_pending));
    CHECK(input_frame_copy(&image->live, &input_live_frame));
    image->observed = input_observed_devices;
    control_get_input_source_status(&image->source);
    image->assigned = input_assigned_view;
    memcpy(image->shortcuts, input_host_shortcut_keys, sizeof(image->shortcuts));
    memcpy(image->controllers, input_controller_physical, sizeof(image->controllers));
    image->lifecycle = input_checkpoint_lifecycle;
    image->context_time = input_context_world_time;
    image->observed_valid = input_have_observed_devices;
    image->focused = input_window_focused;
    image->regained = input_focus_regained;
    image->tick_enabled = input_tick_enabled;
    image->tick_applied = input_tick_applied;
    image->assigned_active = input_assigned_active;
    image->controlled = input_controlled_context;
    image->fresh = input_context_fresh;
    image->collecting_failed = input_collection_failed;
    image->releasing = input_release_pending;
}

static void forward_matches(const s_forward_image *image)
{
    s_input_source_status source;
    int index;
    CHECK(memcmp(&image->timeline, &input_tick_timeline, sizeof(image->timeline)) == 0);
    for(index = 0; index < FORWARD_PACKET_COUNT; ++index)
    {
        const s_input_tick_packet *packet = forward_packet(index);
        compare_frame(&image->packets[index], &packet->frame);
        if(packet->fence_count) CHECK(memcmp(image->fences[index], packet->fences,
            packet->fence_count * sizeof(*packet->fences)) == 0);
    }
    compare_frame(&image->legacy, &input_legacy_pending);
    compare_frame(&image->live, &input_live_frame);
    CHECK(memcmp(&image->observed, &input_observed_devices, sizeof(image->observed)) == 0);
    control_get_input_source_status(&source);
    CHECK(memcmp(&image->source, &source, sizeof(source)) == 0);
    CHECK(memcmp(&image->assigned, &input_assigned_view, sizeof(image->assigned)) == 0);
    CHECK(memcmp(image->shortcuts, input_host_shortcut_keys, sizeof(image->shortcuts)) == 0);
    CHECK(memcmp(image->controllers, input_controller_physical, sizeof(image->controllers)) == 0);
    CHECK(image->lifecycle == input_checkpoint_lifecycle);
    CHECK(image->context_time == input_context_world_time);
    CHECK(image->observed_valid == input_have_observed_devices);
    CHECK(image->focused == input_window_focused && image->regained == input_focus_regained);
    CHECK(image->tick_enabled == input_tick_enabled && image->tick_applied == input_tick_applied);
    CHECK(image->assigned_active == input_assigned_active);
    CHECK(image->controlled == input_controlled_context && image->fresh == input_context_fresh);
    CHECK(image->collecting_failed == input_collection_failed && image->releasing == input_release_pending);
}

static void forward_free(s_forward_image *image)
{
    int index;
    for(index = 0; index < FORWARD_PACKET_COUNT; ++index) input_frame_free(&image->packets[index]);
    input_frame_free(&image->legacy);
    input_frame_free(&image->live);
}

static void push_live_key(SDL_Scancode code)
{
    SDL_Event event = {0};
    event.type = SDL_KEYDOWN;
    event.key.keysym.scancode = code;
    keyboard[code] = 1;
    CHECK(SDL_PushEvent(&event) == 1);
}

static void seed_forward_input(void)
{
    SDL_Event event = {0};
    CHECK(control_input_set_text(0, 1));
    push_live_key(SDL_SCANCODE_P);
    event.type = SDL_TEXTINPUT;
    strcpy(event.text.text, "forward text");
    CHECK(SDL_PushEvent(&event) == 1);
    CHECK(control_capture_tick_input(playercontrolpointers, MAX_PLAYERS));
    push_live_key(SDL_SCANCODE_Q);
    memset(&event, 0, sizeof(event));
    event.type = SDL_MOUSEMOTION;
    event.motion.x = 123; event.motion.y = 45;
    event.motion.xrel = 7; event.motion.yrel = -3;
    CHECK(SDL_PushEvent(&event) == 1);
    control_update(playercontrolpointers, MAX_PLAYERS);
    CHECK(input_timeline_cancel_native(&input_tick_timeline, 2, INPUT_NATIVE_SOURCE_KEYBOARD));
    CHECK(input_tick_timeline.pending.frame.event_count > 0);
    CHECK(input_tick_timeline.future.frame.event_count > 0);
    CHECK(input_tick_timeline.pending.fence_count > 0);
    CHECK(input_tick_timeline.future.fence_count > 0);
}

static void repeat_policy_event(void)
{
    s_input_source_status status;
    ++repeat_policy_calls;
    CHECK(control_input_execution_mode() == INPUT_EXECUTION_REPEAT);
    control_get_input_source_status(&status);
    CHECK(!status.idle && !status.source_failed);
    CHECK(control_input_set_processing(1, INPUT_PROCESS_ALL &
        ~(INPUT_PROCESS_GAME | INPUT_PROCESS_KEYBOARD_BINDINGS | INPUT_PROCESS_CONTROLLER)));
    CHECK(control_input_set_processing(1, INPUT_PROCESS_ALL));
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 1));
    CHECK(control_input_get_owner(INPUT_DEVICE_KEYBOARD) == 1);
    CHECK(control_input_set_text(1, 1) && control_input_get_text(1));
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 0));
    CHECK(control_input_set_text(0, 1) && control_input_get_text(0));
    CHECK(control_input_set_owner(INPUT_DEVICE_MOUSE, 1));
    CHECK(control_input_set_mouse_mode(1, 1) && control_input_get_mouse_mode(1));
    CHECK(control_input_set_cursor(1, 1) && control_input_get_cursor(1));
    CHECK(control_input_set_owner(INPUT_DEVICE_MOUSE, 0));
    CHECK(control_input_set_mouse_mode(0, 1) && control_input_get_mouse_mode(0));
    CHECK(control_input_set_cursor(0, 1) && control_input_get_cursor(0));
    CHECK(control_input_set_mouse_mode(0, 0) && !control_input_get_mouse_mode(0));
    control_reset_player_input(2, INPUT_DEVICE_KEYBOARD, -1);
    control_setkey(&controls[1], FLAG_ATTACK4, SDL_SCANCODE_V);
    control_setkey(&default_control, FLAG_ATTACK5, SDL_SCANCODE_N);
    CHECK(controls[1].settings[flag_to_index(FLAG_ATTACK4)] == SDL_SCANCODE_V);
    CHECK(default_control.settings[flag_to_index(FLAG_ATTACK5)] == SDL_SCANCODE_N);
    control_update(playercontrolpointers, MAX_PLAYERS);
    control_update_input(playercontrolpointers, MAX_PLAYERS, _time);
    joystick[0] = (SDL_Joystick *)(uintptr_t)1;
    joystick_haptic[0] = (SDL_Haptic *)(uintptr_t)1;
    control_rumble(0, 1, 25);
    joystick[0] = NULL;
    joystick_haptic[0] = NULL;
    CHECK(!control_input_execution_failed());
}

static void repeat_continuation_contract(void)
{
    s_native_input_checkpoint *checkpoint = NULL;
    s_input_frame suffix[SUFFIX_COUNT], originals[SUFFIX_COUNT];
    static s_fixture_image expected[SUFFIX_COUNT];
    static s_forward_image forward;
    s_player_input_event expected_delivery[EVENT_LIMIT];
    unsigned expected_count = 0, key_calls;
    int iteration, step, index;
    CHECK(control_reset_live_input_context(playercontrolpointers, MAX_PLAYERS, _time, 1));
    prime_native();
    CHECK(native_input_checkpoint_capture(&checkpoint));
    for(step = 0; step < SUFFIX_COUNT; ++step)
    {
        frame_init(&suffix[step], step ? &suffix[step - 1].devices : &input_safe_devices);
        if(step == 1)
        {
            frame_key(&suffix[step], SDL_SCANCODE_B, 1);
            frame_key(&suffix[step], SDL_SCANCODE_B, 0);
            frame_key(&suffix[step], SDL_SCANCODE_F6, 1);
            frame_key(&suffix[step], SDL_SCANCODE_F6, 0);
        }
        if(step == 2)
        {
            frame_key(&suffix[step], SDL_SCANCODE_A, 0);
            frame_key(&suffix[step], SDL_SCANCODE_RIGHT, 0);
        }
        frame_end(&suffix[step]);
        input_frame_init(&originals[step]);
        CHECK(input_frame_copy(&originals[step], &suffix[step]));
    }
    seed_forward_input();
    CHECK(native_input_checkpoint_restore(checkpoint));
    forward_capture(&forward);
    push_live_key(SDL_SCANCODE_Z); /* Nested polling must leave this in SDL. */
    repeat_policy_enabled = 1;
    keyscript_consumption = FLAG_ATTACK2;
    for(iteration = 0; iteration < 2; ++iteration)
    {
        delivered_count = 0;
        for(step = 0; step < SUFFIX_COUNT; ++step)
        {
            s_input_tick_view view = {0}, original;
            s_host_counts host = host_counts();
            _time = fixture_time + 1 + step;
            view.frame = &suffix[step]; view.world_time = _time;
            view.tick_id = (UINT64_C(1) << 45) + step;
            view.context_id = input_tick_timeline.context_id;
            original = view;
            key_calls = keyscript_calls;
            CHECK(native_input_repeat_tick(&view));
            CHECK(keyscript_calls == key_calls + 1);
            CHECK(_time == view.world_time);
            CHECK(control_input_execution_mode() == INPUT_EXECUTION_FORWARD);
            CHECK(!control_input_execution_failed());
            CHECK(!(player[0].playkeys & FLAG_ATTACK2));
            CHECK(memcmp(&view, &original, sizeof(view)) == 0);
            host_effects_unchanged(host);
            forward_matches(&forward);
            compare_frame(&suffix[step], &originals[step]);
            for(index = 0; index < MAX_PLAYERS; ++index) player_native_input_finish(&player[index]);
            if(iteration) image_matches(&expected[step], 1);
            else image_capture(&expected[step], 1);
        }
        if(iteration)
        {
            CHECK(delivered_count == expected_count);
            CHECK(memcmp(delivered, expected_delivery, expected_count * sizeof(*delivered)) == 0);
        }
        else
        {
            expected_count = delivered_count;
            memcpy(expected_delivery, delivered, expected_count * sizeof(*delivered));
            _time = fixture_time + 1;
            CHECK(native_input_checkpoint_restore(checkpoint));
        }
    }
    CHECK(repeat_policy_calls == 2);
    CHECK(SDL_HasEvent(SDL_KEYDOWN));
    repeat_policy_enabled = 0;
    for(step = 0; step < SUFFIX_COUNT; ++step)
    {
        input_frame_free(&suffix[step]);
        input_frame_free(&originals[step]);
    }
    forward_free(&forward);
    native_input_checkpoint_free(&checkpoint);
}

typedef enum e_repeat_operation
{
    REPEAT_EMPTY, REPEAT_FALSE, REPEAT_EXPLICIT_FAILURE, REPEAT_NESTED,
    REPEAT_COLLECT, REPEAT_CAPTURE, REPEAT_PREPARE, REPEAT_BEGIN, REPEAT_FINISH,
    REPEAT_COMMIT, REPEAT_RESET_CONTEXT, REPEAT_CHANGE_CONTEXT,
    REPEAT_RECORD_START, REPEAT_RECORD_STOP, REPEAT_PLAY_START, REPEAT_PLAY_STOP,
    REPEAT_REGISTER, REPEAT_CALLBACKS, REPEAT_EXIT, REPEAT_INIT, REPEAT_USEJOY,
    REPEAT_SCAN, REPEAT_FOREIGN_BINDING, REPEAT_BARE_APPLY, REPEAT_BAD_VIEW,
    REPEAT_FOREIGN_CONTEXT, REPEAT_FOREIGN_CONTROLS, REPEAT_ENGINE_NESTED,
    REPEAT_UPDATE, REPEAT_NATIVE_CAPTURE, REPEAT_NATIVE_RESTORE,
    REPEAT_APPLIED_CAPTURE, REPEAT_APPLIED_RESTORE,
    REPEAT_NATIVE_CAPTURE_NULL, REPEAT_NATIVE_RESTORE_NULL,
    REPEAT_APPLIED_CAPTURE_NULL, REPEAT_APPLIED_RESTORE_NULL,
    REPEAT_NATIVE_PLAN, REPEAT_NATIVE_VALIDATE, REPEAT_APPLIED_PLAN, REPEAT_APPLIED_VALIDATE,
    REPEAT_NATIVE_PLAN_NULL, REPEAT_NATIVE_VALIDATE_NULL,
    REPEAT_APPLIED_PLAN_NULL, REPEAT_APPLIED_VALIDATE_NULL,
    REPEAT_NATIVE_SIMULATION_PLAN_NULL,
    REPEAT_OPERATION_COUNT
} e_repeat_operation;

typedef struct s_repeat_request
{
    e_repeat_operation operation;
    s_input_tick_view view;
    s_input_recording recording;
    s_player_input foreign_input;
    s_playercontrols foreign_controls;
    s_native_input_checkpoint *native;
    s_input_applied_checkpoint *applied;
    s_native_input_checkpoint_restore *native_plan;
    s_input_applied_checkpoint_restore *applied_plan;
    unsigned calls;
} s_repeat_request;

static int repeat_operation(void *context)
{
    s_repeat_request *request = context;
    s_input_source_status status;
    s_playercontrols *layout[MAX_PLAYERS];
    s_input_frame collected = {0};
    s_input_tick_view view = request->view;
    int index;
    ++request->calls;
    CHECK(control_input_execution_mode() == INPUT_EXECUTION_REPEAT);
    CHECK(!control_input_execution_failed());
    control_get_input_source_status(&status);
    CHECK(!status.idle && !status.source_failed);
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        layout[index] = playercontrolpointers[index];
        control_set_player_input(index, &player[index].input);
    }
    control_set_input_callbacks(player_input_early_callback, player_input_event_callback, NULL);
    CHECK(!control_input_execution_failed());
    switch(request->operation)
    {
        case REPEAT_EMPTY: return 1;
        case REPEAT_FALSE:
            CHECK(control_input_set_text(0, 1));
            return 0;
        case REPEAT_EXPLICIT_FAILURE: control_input_execution_fail(); break;
        case REPEAT_NESTED:
            CHECK(!control_input_run_repeat(playercontrolpointers, MAX_PLAYERS, repeat_operation, context)); break;
        case REPEAT_COLLECT:
            CHECK(!control_collect_input(playercontrolpointers, MAX_PLAYERS, &collected)); break;
        case REPEAT_CAPTURE:
            CHECK(!control_capture_tick_input(playercontrolpointers, MAX_PLAYERS)); break;
        case REPEAT_PREPARE:
            CHECK(control_prepare_tick_input(playercontrolpointers, MAX_PLAYERS) == INPUT_REPLAY_ERROR); break;
        case REPEAT_BEGIN:
            CHECK(control_begin_tick_input(playercontrolpointers, MAX_PLAYERS, _time, NULL, NULL) == INPUT_REPLAY_ERROR); break;
        case REPEAT_FINISH: CHECK(!control_finish_tick_input(INPUT_TICK_ADVANCED, _time)); break;
        case REPEAT_COMMIT: control_commit_tick_input(); break;
        case REPEAT_RESET_CONTEXT:
            CHECK(!control_reset_live_input_context(playercontrolpointers, MAX_PLAYERS, _time, 0)); break;
        case REPEAT_CHANGE_CONTEXT: CHECK(!control_set_tick_context(0)); break;
        case REPEAT_RECORD_START:
            CHECK(!control_start_input_recording(&request->recording, playercontrolpointers, MAX_PLAYERS)); break;
        case REPEAT_RECORD_STOP: CHECK(!control_stop_input_recording()); break;
        case REPEAT_PLAY_START:
            CHECK(!control_start_input_playback(&request->recording, playercontrolpointers, MAX_PLAYERS, _time)); break;
        case REPEAT_PLAY_STOP: CHECK(!control_stop_input_playback()); break;
        case REPEAT_REGISTER: control_set_player_input(MAX_PLAYERS - 1, &request->foreign_input); break;
        case REPEAT_CALLBACKS: control_set_input_callbacks(foreign_callback, player_input_event_callback, NULL); break;
        case REPEAT_EXIT: control_exit(); break;
        case REPEAT_INIT: control_init(1); break;
        case REPEAT_USEJOY: control_usejoy(!control_getjoyenabled()); break;
        case REPEAT_SCAN: control_scankey(); break;
        case REPEAT_FOREIGN_BINDING:
            control_setkey(&request->foreign_controls, FLAG_ATTACK, SDL_SCANCODE_B); break;
        case REPEAT_BARE_APPLY:
            CHECK(!control_apply_input(playercontrolpointers, MAX_PLAYERS, view.frame, _time)); break;
        case REPEAT_BAD_VIEW:
            view.frame = NULL;
            CHECK(!control_apply_input_tick(playercontrolpointers, MAX_PLAYERS, &view)); break;
        case REPEAT_FOREIGN_CONTEXT:
            ++view.context_id;
            CHECK(!control_apply_input_tick(playercontrolpointers, MAX_PLAYERS, &view)); break;
        case REPEAT_FOREIGN_CONTROLS:
            layout[MAX_PLAYERS - 1] = &request->foreign_controls;
            CHECK(!control_apply_input_tick(layout, MAX_PLAYERS, &view)); break;
        case REPEAT_ENGINE_NESTED: CHECK(!native_input_repeat_tick(&view)); break;
        case REPEAT_UPDATE: update(1, 0); break;
        case REPEAT_NATIVE_CAPTURE: CHECK(!native_input_checkpoint_capture(&request->native)); break;
        case REPEAT_NATIVE_RESTORE: CHECK(!native_input_checkpoint_restore(request->native)); break;
        case REPEAT_APPLIED_CAPTURE:
            CHECK(!control_input_checkpoint_capture(&request->applied, playercontrolpointers, MAX_PLAYERS)); break;
        case REPEAT_APPLIED_RESTORE:
            CHECK(!control_input_checkpoint_restore(request->applied, playercontrolpointers, MAX_PLAYERS)); break;
        case REPEAT_NATIVE_CAPTURE_NULL: CHECK(!native_input_checkpoint_capture(NULL)); break;
        case REPEAT_NATIVE_RESTORE_NULL: CHECK(!native_input_checkpoint_restore(NULL)); break;
        case REPEAT_APPLIED_CAPTURE_NULL:
            CHECK(!control_input_checkpoint_capture(NULL, playercontrolpointers, MAX_PLAYERS)); break;
        case REPEAT_APPLIED_RESTORE_NULL:
            CHECK(!control_input_checkpoint_restore(NULL, playercontrolpointers, MAX_PLAYERS)); break;
        case REPEAT_NATIVE_PLAN:
            CHECK(!native_input_checkpoint_prepare(request->native, &request->native_plan)); break;
        case REPEAT_NATIVE_VALIDATE:
            CHECK(!native_input_checkpoint_validate(request->native_plan)); break;
        case REPEAT_APPLIED_PLAN:
            CHECK(!control_input_checkpoint_prepare(request->applied, playercontrolpointers,
                MAX_PLAYERS, &request->applied_plan)); break;
        case REPEAT_APPLIED_VALIDATE:
            CHECK(!control_input_checkpoint_validate(request->applied_plan)); break;
        case REPEAT_NATIVE_PLAN_NULL: CHECK(!native_input_checkpoint_prepare(NULL, NULL)); break;
        case REPEAT_NATIVE_VALIDATE_NULL: CHECK(!native_input_checkpoint_validate(NULL)); break;
        case REPEAT_APPLIED_PLAN_NULL:
            CHECK(!control_input_checkpoint_prepare(NULL, NULL, 0, NULL)); break;
        case REPEAT_APPLIED_VALIDATE_NULL: CHECK(!control_input_checkpoint_validate(NULL)); break;
        case REPEAT_NATIVE_SIMULATION_PLAN_NULL:
            CHECK(!native_input_checkpoint_prepare_simulation(request->native, NULL, NULL,
                &request->native_plan)); break;
        default: CHECK(0);
    }
    CHECK(control_input_execution_failed());
    CHECK(!control_apply_input_tick(playercontrolpointers, MAX_PLAYERS, &request->view));
    CHECK(!collected.event_count && !collected.observation_count);
    input_frame_free(&collected);
    return 1; /* A callback cannot erase an earlier execution violation. */
}

static void repeat_guards_contract(void)
{
    s_repeat_request request = {0};
    s_input_frame frame;
    static s_forward_image forward;
    static s_fixture_image before;
    s_playercontrols foreign_before;
    s_native_input_checkpoint *native_owner;
    s_input_applied_checkpoint *applied_owner;
    s_native_input_checkpoint_restore *native_plan;
    s_input_applied_checkpoint_restore *applied_plan;
    int operation, joy;
    frame_init(&frame, &input_safe_devices);
    frame_end(&frame);
    request.view.frame = &frame;
    request.view.context_id = input_tick_timeline.context_id;
    request.view.world_time = _time;
    input_recording_init(&request.recording);
    player_input_init(&request.foreign_input, MAX_PLAYERS - 1);
    foreign_before = request.foreign_controls;
    CHECK(control_input_execution_mode() == INPUT_EXECUTION_FORWARD);
    control_input_execution_fail();
    CHECK(!control_input_execution_failed());
    CHECK(!control_input_run_repeat(playercontrolpointers, MAX_PLAYERS, NULL, &request));
    CHECK(!request.calls);
    request.operation = REPEAT_EMPTY;
    CHECK(control_input_run_repeat(playercontrolpointers, MAX_PLAYERS, repeat_operation, &request));
    request.operation = REPEAT_FALSE;
    CHECK(!control_input_run_repeat(playercontrolpointers, MAX_PLAYERS, repeat_operation, &request));
    CHECK(control_input_get_text(0)); /* Scope exit does not roll back logical writes. */
    CHECK(control_input_set_text(0, 0));
    CHECK(native_input_checkpoint_capture(&request.native));
    CHECK(control_input_checkpoint_capture(&request.applied, playercontrolpointers, MAX_PLAYERS));
    native_owner = request.native;
    applied_owner = request.applied;
    CHECK(native_input_checkpoint_prepare(request.native, &request.native_plan));
    CHECK(control_input_checkpoint_prepare(request.applied, playercontrolpointers,
        MAX_PLAYERS, &request.applied_plan));
    native_plan = request.native_plan;
    applied_plan = request.applied_plan;
    seed_forward_input();
    forward_capture(&forward);
    joy = control_getjoyenabled();
    for(operation = REPEAT_EXPLICIT_FAILURE; operation < REPEAT_OPERATION_COUNT; ++operation)
    {
        s_host_counts host = host_counts();
        unsigned called = request.calls;
        request.operation = (e_repeat_operation)operation;
        image_capture(&before, 0);
        allocation_calls = 0;
        allocation_failure = 1;
        watch_allocations = operation >= REPEAT_NATIVE_CAPTURE;
        CHECK(!control_input_run_repeat(playercontrolpointers, MAX_PLAYERS, repeat_operation, &request));
        watch_allocations = 0;
        if(operation >= REPEAT_NATIVE_CAPTURE) CHECK(allocation_calls == 0);
        CHECK(request.native == native_owner && request.applied == applied_owner);
        CHECK(request.native_plan == native_plan && request.applied_plan == applied_plan);
        CHECK(request.calls == called + 1);
        CHECK(control_input_execution_mode() == INPUT_EXECUTION_FORWARD);
        CHECK(!control_input_execution_failed());
        CHECK(control_getjoyenabled() == joy);
        CHECK(memcmp(&request.foreign_controls, &foreign_before, sizeof(foreign_before)) == 0);
        host_unchanged(host);
        image_matches(&before, 0);
        forward_matches(&forward);
        request.operation = REPEAT_EMPTY;
        CHECK(control_input_run_repeat(playercontrolpointers, MAX_PLAYERS, repeat_operation, &request));
    }
    forward_free(&forward);
    /* Rejected entry never invokes the callback or borrows an attached
     * recording, and leaves the next ordinary source operation available. */
    {
        unsigned called = request.calls;
        s_playercontrols *layout[MAX_PLAYERS];
        int index;
        for(index = 0; index < MAX_PLAYERS; ++index) layout[index] = playercontrolpointers[index];
        layout[MAX_PLAYERS - 1] = &request.foreign_controls;
        CHECK(!control_input_run_repeat(layout, MAX_PLAYERS, repeat_operation, &request));
        CHECK(control_reset_live_input_context(playercontrolpointers, MAX_PLAYERS, _time, 0));
        CHECK(control_start_input_recording(&request.recording, playercontrolpointers, MAX_PLAYERS));
        CHECK(!control_input_run_repeat(playercontrolpointers, MAX_PLAYERS, repeat_operation, &request));
        CHECK(control_stop_input_recording());
        CHECK(control_start_input_playback(&request.recording, playercontrolpointers, MAX_PLAYERS, _time));
        CHECK(!control_input_run_repeat(playercontrolpointers, MAX_PLAYERS, repeat_operation, &request));
        CHECK(control_stop_input_playback());
        CHECK(control_reset_live_input_context(playercontrolpointers, MAX_PLAYERS, _time, 0));
        CHECK(control_set_tick_context(0));
        CHECK(!control_input_run_repeat(playercontrolpointers, MAX_PLAYERS, repeat_operation, &request));
        CHECK(control_reset_live_input_context(playercontrolpointers, MAX_PLAYERS, _time, 0));
        CHECK(control_begin_tick_input(playercontrolpointers, MAX_PLAYERS, _time, NULL, NULL) == INPUT_REPLAY_READY);
        CHECK(!control_input_run_repeat(playercontrolpointers, MAX_PLAYERS, repeat_operation, &request));
        CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, _time + 1));
        CHECK(request.calls == called);
        CHECK(control_input_execution_mode() == INPUT_EXECUTION_FORWARD);
        CHECK(!control_input_execution_failed());
        CHECK(control_input_run_repeat(playercontrolpointers, MAX_PLAYERS, repeat_operation, &request));
    }
    native_input_checkpoint_free(&request.native);
    control_input_checkpoint_free(&request.applied);
    native_input_checkpoint_discard(&request.native_plan);
    control_input_checkpoint_discard(&request.applied_plan);
    input_recording_free(&request.recording);
    player_input_free(&request.foreign_input);
    input_frame_free(&frame);
}

static int repeat_apply(void *context)
{
    const s_input_tick_view *view = context;
    CHECK(control_input_execution_mode() == INPUT_EXECUTION_REPEAT);
    return control_apply_input_tick(playercontrolpointers, MAX_PLAYERS, view);
}

static void repeat_allocations_contract(void)
{
    s_input_frame frame;
    s_input_tick_view view = {0};
    s_native_input_checkpoint *checkpoint = NULL;
    static s_forward_image forward;
    static s_fixture_image before;
    unsigned failure, rejected = 0, calls;
    int index, accepted;
    frame_init(&frame, &input_safe_devices);
    for(index = 0; index < 32; ++index)
    {
        frame_key(&frame, SDL_SCANCODE_A, 1);
        frame_key(&frame, SDL_SCANCODE_A, 0);
    }
    frame_end(&frame);
    view.frame = &frame; view.world_time = _time;
    view.context_id = input_tick_timeline.context_id;
    CHECK(native_input_checkpoint_capture(&checkpoint));
    seed_forward_input();
    CHECK(native_input_checkpoint_restore(checkpoint));
    forward_capture(&forward);
    for(failure = 1; failure < 32; ++failure)
    {
        s_host_counts host = host_counts();
        image_capture(&before, 1);
        allocation_calls = 0; allocation_failure = failure; watch_allocations = 1;
        accepted = control_input_run_repeat(playercontrolpointers, MAX_PLAYERS, repeat_apply, &view);
        calls = allocation_calls; watch_allocations = 0;
        CHECK(control_input_execution_mode() == INPUT_EXECUTION_FORWARD);
        CHECK(!control_input_execution_failed());
        host_effects_unchanged(host);
        forward_matches(&forward);
        if(accepted)
        {
            CHECK(failure > calls);
            break;
        }
        ++rejected;
        CHECK(calls >= failure);
        CHECK(callbacks == host.callbacks && inputall_calls == host.inputall);
        image_matches(&before, 1);
        CHECK(native_input_checkpoint_restore(checkpoint));
    }
    CHECK(rejected > 0 && failure < 32);
    CHECK(native_input_checkpoint_restore(checkpoint));
    forward_free(&forward);
    input_frame_free(&frame);
    native_input_checkpoint_free(&checkpoint);
}

/*
 * Function: dc_repeat_numeric_environment
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Exercise repeat admission and recursive update in one hostile environment.
 * Parameters: None; the shared visitor supplies the caller's controls and flags.
 * Returns: Nothing; every return must restore the caller, including rejected drift.
 */
static void dc_repeat_numeric_environment(void)
{
    const s_native_float_test_environment caller = dc_native_float_test_environment();
    s_native_input_checkpoint *checkpoint = NULL;
    s_input_frame frame;
    s_input_tick_view view = {0};
    s_host_counts host;
    unsigned outer_updates;

    /* Freeze one coherent input baseline so every callback sees the same history. */
    frame_init(&frame, &input_safe_devices);
    frame_key(&frame, SDL_SCANCODE_A, 1);
    frame_key(&frame, SDL_SCANCODE_B, 1);
    frame_key(&frame, SDL_SCANCODE_B, 0);
    frame_end(&frame);
    view.frame = &frame;
    view.world_time = _time;
    view.context_id = input_tick_timeline.context_id;
    view.tick_id = UINT64_C(1) << 48;
    CHECK(native_input_checkpoint_capture(&checkpoint));
    host = host_counts();
    numeric_profile_callbacks = 0;
    numeric_profile_watch = 1;

    /* Eligibility rejection must balance a scope even though no callback is reached. */
    CHECK(!native_input_repeat_tick(NULL));
    CHECK(!numeric_profile_callbacks);
    dc_native_float_test_environment_unchanged(caller);
    host_unchanged(host);

    /* The actual update wrapper also balances nested normal and early-return paths. */
    outer_updates = update_calls;
    update(1, 0);
    CHECK(update_calls == outer_updates + 2);
    CHECK(numeric_profile_callbacks == 2);
    CHECK(!native_input_update_depth);
    dc_native_float_test_environment_unchanged(caller);
    host_unchanged(host);

    /* Historical callbacks must run under canonical controls, then restore the host. */
    numeric_profile_callbacks = 0;
    delivered_count = 0;
    CHECK(native_input_repeat_tick(&view));
    CHECK(numeric_profile_callbacks > MAX_PLAYERS);
    CHECK(keyscript_calls == host.keyscripts + 1);
    CHECK(_time == view.world_time);
    dc_native_float_test_environment_unchanged(caller);
    host_effects_unchanged(host);
    CHECK(native_input_checkpoint_restore(checkpoint));

    /* Deliberate late drift is failure, even when all logical callbacks completed. */
    delivered_count = 0;
    numeric_profile_poison_keyscript = 1;
    CHECK(!native_input_repeat_tick(&view));
    numeric_profile_poison_keyscript = 0;
    CHECK(control_input_execution_mode() == INPUT_EXECUTION_FORWARD);
    CHECK(!control_input_execution_failed());
    dc_native_float_test_environment_unchanged(caller);
    host_effects_unchanged(host);
    numeric_profile_watch = 0;

    /* Return the fixture to its original history without altering caller controls. */
    CHECK(native_input_checkpoint_restore(checkpoint));
    native_input_checkpoint_free(&checkpoint);
    input_frame_free(&frame);
    delivered_count = 0;
    dc_native_float_test_environment_unchanged(caller);
}

static void repeat_engine_contract(void)
{
    s_native_input_checkpoint *checkpoint = NULL;
    s_input_frame frame;
    s_input_tick_view view = {0};
    static s_fixture_image before;
    s_host_counts host;
    unsigned key_calls, native_calls, outer_updates;
    frame_init(&frame, &input_safe_devices);
    frame_key(&frame, SDL_SCANCODE_A, 1);
    frame_key(&frame, SDL_SCANCODE_B, 1);
    frame_key(&frame, SDL_SCANCODE_B, 0);
    frame_end(&frame);
    view.frame = &frame; view.world_time = _time;
    view.context_id = input_tick_timeline.context_id;
    view.tick_id = UINT64_C(1) << 48;
    CHECK(native_input_checkpoint_capture(&checkpoint));
    image_capture(&before, 0);
    host = host_counts();
    CHECK(!native_input_repeat_tick(NULL));
    ++view.world_time;
    CHECK(!native_input_repeat_tick(&view));
    --view.world_time;
    pcurrentscript = &fixture_script;
    CHECK(!native_input_repeat_tick(&view));
    pcurrentscript = NULL;
    _pause = 1; CHECK(!native_input_repeat_tick(&view)); _pause = 0;
    player[0].native_input_entity = NULL;
    CHECK(!native_input_repeat_tick(&view));
    player[0].native_input_entity = player[0].ent;
    image_matches(&before, 0);
    host_unchanged(host);
    keyscript_consumption = FLAG_ATTACK;
    key_calls = keyscript_calls;
    CHECK(native_input_repeat_tick(&view));
    CHECK(keyscript_calls == key_calls + 1);
    CHECK(!(player[0].playkeys & FLAG_ATTACK));
    CHECK(player[0].keys & FLAG_ATTACK);
    CHECK(_time == view.world_time);
    CHECK(native_input_checkpoint_restore(checkpoint));
    delivered_count = 0;
    key_calls = keyscript_calls;
    native_calls = inputall_calls;
    repeat_early_violation = 1;
    CHECK(!native_input_repeat_tick(&view));
    repeat_early_violation = 0;
    CHECK(!delivered_count && inputall_calls == native_calls && keyscript_calls == key_calls);
    CHECK(control_input_execution_mode() == INPUT_EXECUTION_FORWARD);
    CHECK(!control_input_execution_failed());
    CHECK(native_input_checkpoint_restore(checkpoint));
    key_calls = keyscript_calls;
    native_calls = inputall_calls;
    outer_updates = update_calls;
    repeat_inputall_update = 1;
    CHECK(!native_input_repeat_tick(&view));
    repeat_inputall_update = 0;
    CHECK(inputall_calls > native_calls && keyscript_calls == key_calls);
    CHECK(update_calls == outer_updates);
    CHECK(control_input_execution_mode() == INPUT_EXECUTION_FORWARD);
    CHECK(!control_input_execution_failed());
    CHECK(native_input_checkpoint_restore(checkpoint));
    repeat_keyscript_update = 1;
    CHECK(!native_input_repeat_tick(&view));
    repeat_keyscript_update = 0;
    CHECK(keyscript_calls == key_calls + 1 && update_calls == outer_updates);
    CHECK(control_input_execution_mode() == INPUT_EXECUTION_FORWARD);
    CHECK(!control_input_execution_failed());
    CHECK(native_input_checkpoint_restore(checkpoint));
    repeat_inputall_clock_change = 1;
    CHECK(!native_input_repeat_tick(&view));
    repeat_inputall_clock_change = 0;
    CHECK(_time == view.world_time + 1 && keyscript_calls == key_calls + 1);
    CHECK(control_input_execution_mode() == INPUT_EXECUTION_FORWARD);
    CHECK(!control_input_execution_failed());
    _time = view.world_time; /* Input execution never repairs world mutations. */
    CHECK(native_input_checkpoint_restore(checkpoint));
    input_frame_reset(&frame);
    frame.devices = input_safe_devices;
    view.frame = &frame;
    CHECK(native_input_repeat_tick(&view)); /* Held-only/empty continuation is legal. */
    host_effects_unchanged(host);
    native_input_checkpoint_free(&checkpoint);
    input_frame_free(&frame);
    CHECK(dc_native_float_test_visit_environments(dc_repeat_numeric_environment) != 0);
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    setup();
    if(!strcmp(argv[1], "continuation")) continuation_contract();
    else if(!strcmp(argv[1], "world_guards")) world_guards_contract();
    else if(!strcmp(argv[1], "registrations")) registrations_contract();
    else if(!strcmp(argv[1], "boundaries")) boundaries_contract();
    else if(!strcmp(argv[1], "allocations")) allocations_contract();
    else if(!strcmp(argv[1], "plans")) plans_contract();
    else if(!strcmp(argv[1], "empty_players")) empty_players_contract();
    else if(!strcmp(argv[1], "repeat_continuation")) repeat_continuation_contract();
    else if(!strcmp(argv[1], "repeat_guards")) repeat_guards_contract();
    else if(!strcmp(argv[1], "repeat_allocations")) repeat_allocations_contract();
    else if(!strcmp(argv[1], "repeat_engine")) repeat_engine_contract();
    else CHECK(0);
    cleanup();
    CHECK(shutdown_calls == 0);
    printf("Native input checkpoint %s: %u checks passed\n", argv[1], checks);
    return 0;
}
