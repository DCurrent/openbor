/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-29
 * Exercise production control composition with SDL's virtual joysticks and
 * event queue. Keyboard snapshots stand in for a physical keyboard; touch
 * uses the Android production path compiled against the same SDL interface.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "openbor.h"
#include "input_recording_file.h"
#include "input_recording_session.h"

/* Damon V. Caskey - 2026-12-01
 * Fail only allocations inside an explicitly watched checkpoint operation.
 * Linking these seams also covers player queue copies in their own C file. */
static unsigned checkpoint_allocation_calls, checkpoint_allocation_failure;
static int checkpoint_allocations_watched;
void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *pointer, size_t size);
static int checkpoint_allocation_refused(void)
{
    if(!checkpoint_allocations_watched) return 0;
    return ++checkpoint_allocation_calls == checkpoint_allocation_failure;
}
void *__wrap_malloc(size_t size)
{
    if(checkpoint_allocation_refused()) return NULL;
    return __real_malloc(size);
}
void *__wrap_calloc(size_t count, size_t size)
{
    if(checkpoint_allocation_refused()) return NULL;
    return __real_calloc(count, size);
}
void *__wrap_realloc(void *pointer, size_t size)
{
    if(checkpoint_allocation_refused()) return NULL;
    return __real_realloc(pointer, size);
}

static Uint8 keyboard[SDL_NUM_SCANCODES];
static unsigned keyboard_reads, event_polls, joystick_polls, tick_reads;
static unsigned relative_calls, text_calls, cursor_calls;
static int relative_stub, relative_result, relative_enabled, recording_capture_failure;
static s_input_recording_session *recording_capture_stop_session;
static e_input_recording_session_result recording_capture_stop_result;
static int fixture_relative_mode(SDL_bool enabled)
{
    int result;
    ++relative_calls;
    result = relative_stub ? relative_result : SDL_SetRelativeMouseMode(enabled);
    if(result == 0) relative_enabled = enabled;
    return result;
}
static void fixture_start_text(void) { ++text_calls; SDL_StartTextInput(); }
static void fixture_stop_text(void) { ++text_calls; SDL_StopTextInput(); }
static int fixture_show_cursor(int visible) { ++cursor_calls; return SDL_ShowCursor(visible); }
static int fixture_recording_capture(s_input_recording *recording, const s_input_tick_view *view)
{
    int accepted = !recording_capture_failure && input_recording_capture(recording, view);
    if(accepted && recording_capture_stop_session)
        recording_capture_stop_result = input_recording_session_stop_recording(recording_capture_stop_session);
    return accepted;
}
static const Uint8 *fixture_keyboard(int *count)
{
    ++keyboard_reads;
    if(count) *count = SDL_NUM_SCANCODES;
    return keyboard;
}
static int fixture_poll_event(SDL_Event *event)
{
    ++event_polls;
    return SDL_PollEvent(event);
}
static void fixture_joystick_update(void)
{
    ++joystick_polls;
    SDL_JoystickUpdate();
}
static Uint32 fixture_ticks(void)
{
    ++tick_reads;
    return SDL_GetTicks();
}
#define SDL_GetKeyboardState fixture_keyboard
#define SDL_PollEvent fixture_poll_event
#define SDL_JoystickUpdate fixture_joystick_update
#define SDL_GetTicks fixture_ticks
#define SDL_SetRelativeMouseMode fixture_relative_mode
#define SDL_StartTextInput fixture_start_text
#define SDL_StopTextInput fixture_stop_text
#define SDL_ShowCursor fixture_show_cursor
#define input_recording_capture fixture_recording_capture
#include "../engine/sdl/control.c"
#undef SDL_GetKeyboardState
#undef SDL_PollEvent
#undef SDL_JoystickUpdate
#undef SDL_GetTicks
#undef SDL_SetRelativeMouseMode
#undef SDL_StartTextInput
#undef SDL_StopTextInput
#undef SDL_ShowCursor
#undef input_recording_capture
#undef main

int default_keys[MAX_BTN_NUM];
s_playercontrols default_control;
SDL_Window *window;
s_videomodes stored_videomodes;
int stretch;
static unsigned checks, shutdowns, fullscreen_flips;
static s_playercontrols controls[MAX_PLAYERS];
static s_playercontrols *pointers[MAX_PLAYERS];
#define CHECK(condition) do { ++checks; assert(condition); } while(0)

char *ob_gettrans(char *id) { return id; }
void video_fullscreen_flip(void) { ++fullscreen_flips; }
void borShutdown(int status, const char *message, ...)
{ (void)status; (void)message; ++shutdowns; }
void get_now_string(char buffer[], unsigned size, char *pattern)
{ (void)pattern; snprintf(buffer, size, "control-test"); }

#ifdef ANDROID
int nativeWidth = 800, nativeHeight = 480;
s_savedata savedata;
float bx[MAXTOUCHB], by[MAXTOUCHB], br[MAXTOUCHB];
unsigned touchstates[MAXTOUCHB];
unsigned timer_gettick(void) { return 0; }
void jniutils_vibrate_device(void) {}
void video_handle_event(const SDL_Event *event) { (void)event; }
#include "controls_touch_defaults.inc"
#endif

static void setup(void)
{
    int player, key;
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    CHECK(SDL_Init(SDL_INIT_JOYSTICK | SDL_INIT_EVENTS) == 0);
    memset(keyboard, 0, sizeof(keyboard));
    memset(controls, 0, sizeof(controls));
    memset(&default_control, 0, sizeof(default_control));
    for(player = 0; player < MAX_PLAYERS; ++player)
    {
        pointers[player] = &controls[player];
        for(key = 0; key < JOY_MAX_INPUTS; ++key)
            controls[player].settings[key] = CONTROL_NONE;
    }
    for(key = 0; key < JOY_MAX_INPUTS; ++key)
        default_control.settings[key] = CONTROL_NONE;
    control_init(0);
}

static void fixture_update(void)
{
    control_update(pointers, MAX_PLAYERS);
}

static void key_event(Uint32 type, SDL_Scancode key)
{
    SDL_Event event;
    memset(&event, 0, sizeof(event));
    event.type = type;
    event.key.keysym.scancode = key;
    keyboard[key] = type == SDL_KEYDOWN;
    CHECK(SDL_PushEvent(&event) == 1);
}

/* Damon V. Caskey - 2026-11-30: exercise the actual SDL collector, safe
 * dispatch boundary, and native mapping gate together. The standalone input
 * tests cover queue internals; these fixtures prove that device snapshots
 * cannot bypass creator consumption or re-enable-held suppression. */
static s_player_input player_inputs[MAX_PLAYERS];
static s_player_input_event normal_events[256];
static unsigned early_count, normal_count, toggle_count;
static unsigned normal_per_player[MAX_PLAYERS];
static int input_test_mode, normal_player;
static const s_input_frame *input_nested_frame;

static void early_input(s_player_input *input, s_player_input_event *event, void *context)
{
    (void)context;
    ++early_count;
    if(input_test_mode == 1 && event->type == INPUT_EVENT_CONTROLLER_PRESS && event->code == 0)
    {
        CHECK(player_input_set_processing(input, input->processing ^ INPUT_PROCESS_CONTROLLER));
        event->handled = 1;
        ++toggle_count;
    }
    if(input_test_mode == 2 && event->type == INPUT_EVENT_KEY_PRESS && event->code == SDL_SCANCODE_F10)
        event->handled = 1;
    if(input_test_mode == 4 && event->type == INPUT_EVENT_KEY_PRESS && event->code == SDL_SCANCODE_C)
        event->handled = 1;
    if(input_test_mode == 5 && event->type == INPUT_EVENT_KEY_RELEASE && event->code == SDL_SCANCODE_A)
        event->handled = 1;
    if(input_test_mode == 6 && event->type == INPUT_EVENT_CONTROLLER_RELEASE && event->code == 0)
        event->handled = 1;
    if(input_test_mode == 3 && event->type == INPUT_EVENT_KEY_PRESS && event->code == SDL_SCANCODE_X)
    {
        input_test_mode = 0;
        key_event(SDL_KEYDOWN, SDL_SCANCODE_Y);
    }
    if(input_test_mode == 7 && event->type == INPUT_EVENT_KEY_PRESS && event->code == SDL_SCANCODE_A)
    {
        /* Damon V. Caskey - 2026-11-30
         * Ownership changes during dispatch must block the accepted snapshot's
         * held keys, even if the physical keyboard changes inside this hook. */
        input_test_mode = 0;
        keyboard[SDL_SCANCODE_A] = 0;
        keyboard[SDL_SCANCODE_B] = 1;
        CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 1));
    }
    if(input_test_mode == 8 && event->type == INPUT_EVENT_KEY_HOLD && event->code == SDL_SCANCODE_A)
    {
        input_test_mode = 0;
        key_event(SDL_KEYUP, SDL_SCANCODE_A);
        fixture_update();
    }
    if(input_test_mode == 9 && event->type == INPUT_EVENT_KEY_PRESS && event->code == SDL_SCANCODE_X)
    {
        SDL_Event focus = {0};
        input_test_mode = 0;
        focus.type = SDL_WINDOWEVENT;
        focus.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
        CHECK(SDL_PushEvent(&focus) == 1);
        focus.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
        CHECK(SDL_PushEvent(&focus) == 1);
        fixture_update();
    }
    if(input_test_mode == 10 && input->player_index == 0 && event->type == INPUT_EVENT_CONTROLLER_PRESS)
    {
        input_test_mode = 0;
        key_event(SDL_KEYDOWN, SDL_SCANCODE_Y);
        fixture_update();
    }
    if(input_test_mode == 11 && input->player_index == 0 && event->type == INPUT_EVENT_CONTROLLER_PRESS)
    {
        input_test_mode = 0;
        CHECK(!control_apply_input(pointers, MAX_PLAYERS, input_nested_frame, 91));
        control_set_player_input(1, NULL);
    }
    if(input_test_mode == 12 && event->type == INPUT_EVENT_KEY_PRESS && event->code == SDL_SCANCODE_X)
    {
        input_test_mode = 0;
        CHECK(control_set_tick_context(0));
    }
    if(input_test_mode == 13 && event->type == INPUT_EVENT_KEY_PRESS && event->code == SDL_SCANCODE_A)
    {
        input_test_mode = 0;
        CHECK(control_input_set_processing(input->player_index,
            input->processing | INPUT_PROCESS_GAME));
    }
    if((input_test_mode == 14 || input_test_mode == 15) &&
       event->type == INPUT_EVENT_KEY_PRESS && event->code == SDL_SCANCODE_A)
    {
        int mode = input_test_mode;
        input_test_mode = 0;
        if(mode == 14)
        {
            key_event(SDL_KEYDOWN, SDL_SCANCODE_Y);
            key_event(SDL_KEYUP, SDL_SCANCODE_Y);
        }
        else
        {
            key_event(SDL_KEYUP, SDL_SCANCODE_A);
            key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
        }
        fixture_update();
        CHECK(control_input_set_processing(input->player_index,
            input->processing & ~INPUT_PROCESS_GAME));
        CHECK(control_input_set_processing(input->player_index,
            input->processing | INPUT_PROCESS_GAME));
        key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
        key_event(SDL_KEYUP, SDL_SCANCODE_B);
        fixture_update();
    }
}

static void normal_input(s_player_input *input, s_player_input_event *event, void *context)
{
    (void)context;
    CHECK(normal_count < sizeof(normal_events) / sizeof(normal_events[0]));
    normal_events[normal_count++] = *event;
    normal_player = input->player_index;
    ++normal_per_player[input->player_index];
}

static void input_setup(void)
{
    int player_index;
    for(player_index = 0; player_index < MAX_PLAYERS; ++player_index)
    {
        player_input_init(&player_inputs[player_index], player_index);
        control_set_player_input(player_index, &player_inputs[player_index]);
    }
    control_set_input_callbacks(early_input, normal_input, NULL);
}

static void input_update(void)
{
    static uint64_t time;
    control_update_input(pointers, MAX_PLAYERS, ++time);
}

static void input_cleanup(void)
{
    int player_index;
    control_set_input_callbacks(NULL, NULL, NULL);
    for(player_index = 0; player_index < MAX_PLAYERS; ++player_index)
    {
        control_set_player_input(player_index, NULL);
        player_input_free(&player_inputs[player_index]);
    }
}

static void text_event(const char *text)
{
    SDL_Event event = {0};
    event.type = SDL_TEXTINPUT;
    snprintf(event.text.text, sizeof(event.text.text), "%s", text);
    CHECK(SDL_PushEvent(&event) == 1);
}

static void mouse_motion_event(int x, int y, int dx, int dy)
{
    SDL_Event event = {0};
    event.type = SDL_MOUSEMOTION;
    event.motion.x = x;
    event.motion.y = y;
    event.motion.xrel = dx;
    event.motion.yrel = dy;
    CHECK(SDL_PushEvent(&event) == 1);
}

static void input_keyboard_contract(void)
{
    unsigned before;
    SDL_Event event = {0};
    s_player_input *input = &player_inputs[0];
    input_setup();
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&default_control, FLAG_JUMP, SDL_SCANCODE_C);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    fixture_update();
    CHECK(early_count == 0 && normal_count == 0);
    input_update();
    CHECK(early_count == 1 && normal_count == 0 && controls[0].keyflags == FLAG_ATTACK);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    input_update();
    CHECK(controls[0].keyflags == 0);

    CHECK(player_input_set_processing(input, INPUT_PROCESS_KEYBOARD_EVENTS));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_C);
    key_event(SDL_KEYUP, SDL_SCANCODE_C);
    input_update();
    CHECK(normal_count == 2 && controls[0].keyflags == 0);
    CHECK(normal_events[0].type == INPUT_EVENT_KEY_PRESS && normal_events[1].type == INPUT_EVENT_KEY_RELEASE);
    CHECK(input->keys[SDL_SCANCODE_C].pressed && input->keys[SDL_SCANCODE_C].released && !input->keys[SDL_SCANCODE_C].down);

    CHECK(control_input_set_text(0, 1));
    CHECK(control_input_get_text(0) && !control_input_set_text(1, 1));
    before = normal_count;
    text_event("H");
    key_event(SDL_KEYDOWN, SDL_SCANCODE_BACKSPACE);
    key_event(SDL_KEYUP, SDL_SCANCODE_BACKSPACE);
    text_event("\xc3\xa9");
    input_update();
    CHECK(normal_count == before + 4);
    CHECK(strcmp(normal_events[before].text, "H") == 0);
    CHECK(normal_events[before + 1].code == SDL_SCANCODE_BACKSPACE);
    CHECK(strcmp(normal_events[before + 3].text, "\xc3\xa9") == 0);

    CHECK(player_input_set_processing(input, INPUT_PROCESS_NONE));
    before = normal_count;
    key_event(SDL_KEYDOWN, SDL_SCANCODE_C);
    input_update();
    CHECK(normal_count == before && controls[0].keyflags == 0);
    CHECK(player_input_set_processing(input, INPUT_PROCESS_DEFAULT | INPUT_PROCESS_KEYBOARD_EVENTS));
    input_update();
    CHECK(controls[0].keyflags == 0 && normal_count == before);
    key_event(SDL_KEYUP, SDL_SCANCODE_C);
    input_update();
    key_event(SDL_KEYDOWN, SDL_SCANCODE_C);
    input_update();
    CHECK(controls[0].keyflags == FLAG_JUMP);
    key_event(SDL_KEYUP, SDL_SCANCODE_C);
    input_update();

    input_test_mode = 2;
    key_event(SDL_KEYDOWN, SDL_SCANCODE_F10);
    input_update();
    CHECK(shutdowns == 0);
    key_event(SDL_KEYUP, SDL_SCANCODE_F10);
    input_update();
    input_test_mode = 0;
    event.type = SDL_KEYDOWN;
    event.key.keysym.scancode = SDL_SCANCODE_RETURN;
    event.key.keysym.mod = KMOD_LALT;
    keyboard[SDL_SCANCODE_RETURN] = 1;
    CHECK(SDL_PushEvent(&event) == 1);
    input_update();
    CHECK(fullscreen_flips == 1 && keyboard[SDL_SCANCODE_RETURN] == 1);
    event.key.repeat = 1;
    CHECK(SDL_PushEvent(&event) == 1);
    input_update();
    CHECK(fullscreen_flips == 1);
    key_event(SDL_KEYUP, SDL_SCANCODE_RETURN);
    input_update();

    /* Damon V. Caskey - 2026-11-30
     * Dispatch follows collection. Both the event and its native binding
     * remain deferred when a creator injects a key during the callback. */
    control_setkey(&controls[0], FLAG_ATTACK2, SDL_SCANCODE_Y);
    input_test_mode = 3;
    key_event(SDL_KEYDOWN, SDL_SCANCODE_X);
    input_update();
    CHECK(SDL_HasEvent(SDL_KEYDOWN));
    CHECK(!input->keys[SDL_SCANCODE_Y].raw);
    CHECK(!(controls[0].keyflags & FLAG_ATTACK2));
    input_update();
    CHECK(input->keys[SDL_SCANCODE_Y].raw);
    CHECK(controls[0].keyflags & FLAG_ATTACK2);

    memset(&event, 0, sizeof(event));
    event.type = SDL_WINDOWEVENT;
    event.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
    CHECK(SDL_PushEvent(&event) == 1);
    input_update();
    CHECK(!input->keys[SDL_SCANCODE_Y].raw && controls[0].keyflags == 0);
    event.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
    CHECK(SDL_PushEvent(&event) == 1);
    input_update();
    CHECK(!player_input_keyboard_allowed(input, SDL_SCANCODE_Y));
    key_event(SDL_KEYUP, SDL_SCANCODE_X);
    key_event(SDL_KEYUP, SDL_SCANCODE_Y);
    input_update();
    CHECK(player_input_keyboard_allowed(input, SDL_SCANCODE_Y));

    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    input_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK);
    event.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
    CHECK(SDL_PushEvent(&event) == 1);
    event.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
    CHECK(SDL_PushEvent(&event) == 1);
    fixture_update();
    input_update();
    CHECK(controls[0].keyflags == 0 && !player_input_keyboard_allowed(input, SDL_SCANCODE_A));
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    input_update();

    input_test_mode = 4;
    key_event(SDL_KEYDOWN, SDL_SCANCODE_C);
    input_update();
    CHECK(controls[0].keyflags == 0);

    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 1));
    CHECK(control_input_get_owner(INPUT_DEVICE_KEYBOARD) == 1 && !control_input_get_text(0));
    CHECK(player_input_set_processing(&player_inputs[1], INPUT_PROCESS_KEYBOARD_EVENTS));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_Q);
    input_update();
    CHECK(normal_player == 1 && controls[0].keyflags == 0);
    key_event(SDL_KEYUP, SDL_SCANCODE_C);
    input_update();
    CHECK(player_input_keyboard_allowed(input, SDL_SCANCODE_C));
    input_cleanup();
}

static int attach(int axes, int buttons, int hats)
{
    int device = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, axes, buttons, hats);
    CHECK(device >= 0);
    return device;
}

static void input_controller_contract(void)
{
    unsigned before;
    s_player_input *input = &player_inputs[0];
    input_setup();
    attach(2, 8, 1);
    control_init(1);
    control_setkey(&controls[0], FLAG_ATTACK, JOY_LIST_FIRST + 1);
    control_setkey(&controls[0], FLAG_JUMP, JOY_LIST_FIRST + 2);
    input_update();
    CHECK(player_input_set_processing(input, INPUT_PROCESS_GAME | INPUT_PROCESS_KEYBOARD_BINDINGS));
    input_test_mode = 1;
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
    input_update();
    CHECK(toggle_count == 1 && (input->processing & INPUT_PROCESS_CONTROLLER));
    CHECK(controls[0].keyflags == 0 && normal_count == 0);
    input_update();
    CHECK(toggle_count == 1 && controls[0].keyflags == 0);
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 0) == 0);
    input_update();
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 1, 1) == 0);
    input_update();
    CHECK(controls[0].keyflags == FLAG_JUMP);
    CHECK(normal_events[normal_count - 1].type == INPUT_EVENT_CONTROLLER_PRESS);

    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
    input_update();
    CHECK(toggle_count == 2 && !(input->processing & INPUT_PROCESS_CONTROLLER));
    CHECK(controls[0].keyflags == 0);
    before = normal_count;
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 0) == 0);
    input_update();
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
    input_update();
    CHECK(toggle_count == 3 && (input->processing & INPUT_PROCESS_CONTROLLER));
    CHECK(controls[0].keyflags == 0 && normal_count == before);
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 0) == 0);
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 1, 0) == 0);
    input_update();
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 1, 1) == 0);
    input_update();
    CHECK(controls[0].keyflags == FLAG_JUMP);

    /* Explicit transitions survive an entire down/up pair in one poll. */
    before = normal_count;
    {
        SDL_Event event = {0};
        event.type = SDL_JOYBUTTONDOWN;
        event.jbutton.which = SDL_JoystickInstanceID(joystick[0]);
        event.jbutton.button = 2;
        CHECK(SDL_PushEvent(&event) == 1);
        event.type = SDL_JOYBUTTONUP;
        CHECK(SDL_PushEvent(&event) == 1);
    }
    input_update();
    CHECK(normal_events[before].type == INPUT_EVENT_CONTROLLER_PRESS && normal_events[before].code == 2);
    CHECK(normal_events[before + 1].type == INPUT_EVENT_CONTROLLER_RELEASE && normal_events[before + 1].code == 2);
    input_cleanup();
}

/*
 * Damon V. Caskey
 * 2026-11-30
 * Applying accepted values must not read host input again. Count the platform
 * entry points so native mapping and callback-driven config changes both use
 * the supplied snapshot and timestamp.
 */
static void apply_frame(const s_input_frame *frame, uint64_t time)
{
    unsigned reads = keyboard_reads, polls = event_polls;
    unsigned joys = joystick_polls, ticks = tick_reads;
    s_input_frame before;
    input_frame_init(&before);
    CHECK(input_frame_copy(&before, frame));
    CHECK(control_apply_input(pointers, MAX_PLAYERS, frame, time));
    CHECK(keyboard_reads == reads);
    CHECK(event_polls == polls && joystick_polls == joys);
    CHECK(tick_reads == ticks);
    CHECK(memcmp(&frame->devices, &before.devices, sizeof(before.devices)) == 0);
    CHECK(frame->event_count == before.event_count);
    if(frame->event_count)
        CHECK(memcmp(frame->events, before.events,
            frame->event_count * sizeof(*frame->events)) == 0);
    CHECK(frame->observation_count == before.observation_count);
    if(frame->observation_count)
        CHECK(memcmp(frame->observations, before.observations,
            frame->observation_count * sizeof(*frame->observations)) == 0);
    input_frame_free(&before);
}

static void input_snapshot_collect_contract(void)
{
    s_input_frame frame;
    uint64_t expected = FLAG_ATTACK | FLAG_JUMP;
    input_frame_init(&frame);
    input_setup();
    attach(0, 4, 0);
    control_init(1);
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    CHECK(player_input_set_processing(&player_inputs[1], INPUT_PROCESS_ALL));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[0], FLAG_JUMP, JOY_LIST_FIRST + 1);
    control_setkey(&controls[1], FLAG_ATTACK2, SDL_SCANCODE_A);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
#ifdef ANDROID
    touchstates[SDID_ATTACK5] = 1;
    expected |= FLAG_ATTACK5;
#endif
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    CHECK(frame.devices.keyboard[SDL_SCANCODE_A] && !frame.devices.keyboard[SDL_SCANCODE_B]);
    CHECK(frame.devices.controllers_enabled && frame.devices.controllers[0] == UINT64_C(1));
    CHECK(frame.devices.focused && !frame.devices.focus_regained);
    CHECK(frame.devices.touch == (expected & FLAG_ATTACK5));
    CHECK(early_count == 0 && normal_count == 0);
    CHECK(controls[0].keyflags == 0 && controls[1].keyflags == 0);

    /* Change every live source after collection. The stored keyboard must
     * also serve another player's native bindings without duplicating the
     * owner's raw key callbacks. */
    keyboard[SDL_SCANCODE_A] = 0;
    keyboard[SDL_SCANCODE_B] = 1;
    control_usejoy(0);
    joysticks[0].Data = UINT64_C(2);
#ifdef ANDROID
    touchstates[SDID_ATTACK5] = 0;
    touchstates[SDID_ATTACK6] = 1;
#endif
    apply_frame(&frame, 900);
    CHECK(controls[0].keyflags == expected && controls[0].newkeyflags == expected);
    CHECK(controls[1].keyflags == FLAG_ATTACK2);
    CHECK(normal_per_player[0] == 2 && normal_per_player[1] == 0);
    CHECK(player_inputs[0].keys[SDL_SCANCODE_A].raw);
    CHECK(!player_inputs[1].keys[SDL_SCANCODE_A].raw);
    CHECK(!player_inputs[0].keys[SDL_SCANCODE_B].raw);
    input_frame_free(&frame);
    input_cleanup();
}

static void input_snapshot_apply_contract(void)
{
    s_input_frame frame;
    s_player_input_event event = {0};
    input_frame_init(&frame);
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_Q);
    control_setkey(&controls[1], FLAG_SPECIAL, JOY_LIST_FIRST + JOY_MAX_INPUTS + 1);
    frame.devices.focused = frame.devices.controllers_enabled = 1;
    frame.devices.keyboard[SDL_SCANCODE_Q] = 1;
    frame.devices.controllers[1] = UINT64_C(1);
    frame.devices.touch = FLAG_ATTACK5;
    frame.devices.ticks = 1000;

    /* Damon V. Caskey - 2026-11-30
     * Store the transition with its device snapshot. Applying the owned frame
     * derives press and hold timing without consuming unrelated SDL events. */
    event.type = INPUT_EVENT_KEY_PRESS;
    event.device = INPUT_DEVICE_KEYBOARD;
    event.code = SDL_SCANCODE_Q;
    CHECK(input_frame_append(&frame, 0, &event));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_W);
    apply_frame(&frame, 91);
    CHECK(SDL_HasEvent(SDL_KEYDOWN));
    CHECK(controls[0].keyflags == (FLAG_ATTACK | FLAG_ATTACK5));
    CHECK(controls[1].keyflags == FLAG_SPECIAL);
    CHECK(normal_count == 1 && normal_events[0].ticks == 1000 && normal_events[0].time == 91);
    CHECK(!player_inputs[0].keys[SDL_SCANCODE_W].raw);

    frame.event_count = 0;
    frame.devices.ticks = 1250;
    apply_frame(&frame, 92);
    CHECK(normal_count == 2 && normal_events[1].type == INPUT_EVENT_KEY_HOLD);
    CHECK(normal_events[1].held_ticks == 250 && normal_events[1].ticks == 1250);
    CHECK(normal_events[1].time == 92 && controls[0].newkeyflags == 0);

    /* Physical release remains release even when host controller use is
     * disabled. Cancellation follows the accepted snapshot's config. */
    frame.devices.keyboard[SDL_SCANCODE_Q] = 0;
    frame.devices.controllers[1] = frame.devices.touch = 0;
    frame.devices.ticks = 1300;
    event.type = INPUT_EVENT_KEY_RELEASE;
    CHECK(input_frame_append(&frame, 0, &event));
    apply_frame(&frame, 93);
    CHECK(controls[0].keyflags == 0 && controls[1].keyflags == 0);
    CHECK(controls[0].cancelledkeyflags == 0 && controls[1].cancelledkeyflags == 0);
    CHECK(normal_count == 3 && normal_events[2].held_ticks == 300);

    frame.event_count = 0;
    control_usejoy(1);
    joysticks[1].Data = UINT64_C(1);
    frame.devices.controllers[1] = UINT64_C(1);
    frame.devices.controllers_enabled = 0;
    frame.devices.keyboard[SDL_SCANCODE_Q] = 1;
    frame.devices.touch = FLAG_ATTACK5;
    apply_frame(&frame, 94);
    CHECK(controls[0].keyflags == (FLAG_ATTACK | FLAG_ATTACK5) && controls[1].keyflags == 0);
    frame.devices.focused = 0;
    apply_frame(&frame, 95);
    CHECK(controls[0].keyflags == 0 && controls[1].keyflags == 0);
    CHECK(SDL_HasEvent(SDL_KEYDOWN));
    input_frame_free(&frame);
    input_cleanup();
}

static void input_snapshot_owner_contract(void)
{
    s_input_frame frame;
    s_player_input_event release = {0};
    unsigned reads;
    input_frame_init(&frame);
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    CHECK(player_input_set_processing(&player_inputs[1], INPUT_PROCESS_ALL));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[1], FLAG_JUMP, SDL_SCANCODE_A);
    input_test_mode = 7;
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    apply_frame(&frame, 501);
    CHECK(control_input_get_owner(INPUT_DEVICE_KEYBOARD) == 1);
    CHECK(controls[0].keyflags == 0 && controls[1].keyflags == 0);
    CHECK(normal_count == 0);
    CHECK(!player_input_keyboard_allowed(&player_inputs[0], SDL_SCANCODE_A));
    CHECK(!player_input_keyboard_allowed(&player_inputs[1], SDL_SCANCODE_A));
    CHECK(player_input_keyboard_allowed(&player_inputs[0], SDL_SCANCODE_B));
    CHECK(player_input_keyboard_allowed(&player_inputs[1], SDL_SCANCODE_B));

    /* Outside dispatch, ownership follows the last applied observation.
     * The caller may already have prepared a different future snapshot. */
    frame.devices.keyboard[SDL_SCANCODE_A] = 0;
    frame.devices.keyboard[SDL_SCANCODE_B] = 1;
    reads = keyboard_reads;
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 0));
    CHECK(keyboard_reads == reads);
    CHECK(!player_input_keyboard_allowed(&player_inputs[0], SDL_SCANCODE_A));
    CHECK(player_input_keyboard_allowed(&player_inputs[0], SDL_SCANCODE_B));

    frame.devices.keyboard[SDL_SCANCODE_B] = 0;
    frame.event_count = 0;
    release.type = INPUT_EVENT_KEY_RELEASE;
    release.device = INPUT_DEVICE_KEYBOARD;
    release.code = SDL_SCANCODE_A;
    CHECK(input_frame_append(&frame, 0, &release));
    apply_frame(&frame, 502);
    CHECK(player_input_keyboard_allowed(&player_inputs[0], SDL_SCANCODE_A));
    CHECK(player_input_keyboard_allowed(&player_inputs[1], SDL_SCANCODE_A));
    keyboard[SDL_SCANCODE_B] = 0;
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    apply_frame(&frame, 503);
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[1].keyflags == FLAG_JUMP);
    CHECK(normal_per_player[0] == 1 && normal_per_player[1] == 0);
    input_frame_free(&frame);
    input_cleanup();
}

/*
 * Damon V. Caskey
 * 2026-11-30
 * Loading polls reached from an input callback may collect future input,
 * but must not replace the action history of the enclosing application.
 * Focus regained during that poll survives until its queued reset is applied.
 */
static void input_snapshot_nested_contract(void)
{
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    input_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == FLAG_ATTACK);

    input_test_mode = 8;
    input_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == 0);
    CHECK(normal_events[normal_count - 1].type == INPUT_EVENT_KEY_HOLD);
    input_update();
    CHECK(controls[0].keyflags == 0 && controls[0].cancelledkeyflags == 0);
    CHECK(!player_inputs[0].keys[SDL_SCANCODE_A].raw);

    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    input_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK);
    input_test_mode = 9;
    key_event(SDL_KEYDOWN, SDL_SCANCODE_X);
    input_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK);
    input_update();
    CHECK(controls[0].keyflags == 0);
    CHECK(!player_input_keyboard_allowed(&player_inputs[0], SDL_SCANCODE_A));
    input_update();
    CHECK(controls[0].keyflags == 0);
    CHECK(!player_input_keyboard_allowed(&player_inputs[0], SDL_SCANCODE_A));
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    key_event(SDL_KEYUP, SDL_SCANCODE_X);
    input_update();
    CHECK(player_input_keyboard_allowed(&player_inputs[0], SDL_SCANCODE_A));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    input_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == FLAG_ATTACK);
    input_cleanup();
}

/* Damon V. Caskey - 2026-11-30
 * One player's callback cannot deliver freshly collected events to a later
 * player in the same application, even when that player has not run yet. */
static void input_snapshot_later_player_contract(void)
{
    input_setup();
    attach(0, 4, 0);
    control_init(1);
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    CHECK(player_input_set_processing(&player_inputs[1], INPUT_PROCESS_ALL));
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 1));
    control_setkey(&controls[0], FLAG_ATTACK, JOY_LIST_FIRST + 1);
    control_setkey(&controls[1], FLAG_JUMP, SDL_SCANCODE_Y);
    input_test_mode = 10;
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
    input_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[1].keyflags == 0);
    CHECK(normal_per_player[0] == 1 && normal_per_player[1] == 0);
    CHECK(!player_inputs[1].keys[SDL_SCANCODE_Y].raw);
    input_update();
    CHECK(controls[1].keyflags == FLAG_JUMP && controls[1].newkeyflags == FLAG_JUMP);
    CHECK(normal_per_player[1] == 1 && player_inputs[1].keys[SDL_SCANCODE_Y].raw);
    input_cleanup();
}

/*
 * Damon V. Caskey
 * 2026-11-30
 * Each capture owns its transitions as well as its held snapshot. Capturing
 * ahead must not let a later release change an earlier unapplied press.
 */
static void input_frame_independent_contract(void)
{
    s_input_frame first, second;
    input_frame_init(&first);
    input_frame_init(&second);
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[0], FLAG_JUMP, SDL_SCANCODE_B);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &first));
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &second));
    CHECK(first.event_count == 1 && second.event_count == 1);
    CHECK(first.events != second.events);
    CHECK(first.devices.keyboard[SDL_SCANCODE_A] && !second.devices.keyboard[SDL_SCANCODE_A]);
    CHECK(first.events[0].event.type == INPUT_EVENT_KEY_PRESS);
    CHECK(second.events[0].event.type == INPUT_EVENT_KEY_RELEASE);
    CHECK(early_count == 0 && normal_count == 0);
    apply_frame(&first, 10);
    CHECK(normal_count == 1 && normal_events[0].type == INPUT_EVENT_KEY_PRESS);
    CHECK(controls[0].keyflags == FLAG_ATTACK && player_inputs[0].keys[SDL_SCANCODE_A].down);
    apply_frame(&second, 11);
    CHECK(normal_count == 2 && normal_events[1].type == INPUT_EVENT_KEY_RELEASE);
    CHECK(controls[0].keyflags == 0 && !player_inputs[0].keys[SDL_SCANCODE_A].down);

    /* Reusing one destination replaces its prior batch without changing the
     * other owned frame. Holds are derived while applying an empty batch. */
    key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &first));
    CHECK(first.event_count == 1 && first.events[0].event.code == SDL_SCANCODE_B);
    CHECK(second.event_count == 1 && second.events[0].event.code == SDL_SCANCODE_A);
    apply_frame(&first, 12);
    CHECK(normal_count == 3 && controls[0].keyflags == FLAG_JUMP);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &first));
    CHECK(first.event_count == 0);
    apply_frame(&first, 13);
    CHECK(normal_count == 4 && normal_events[3].type == INPUT_EVENT_KEY_HOLD);
    input_frame_free(&first);
    input_frame_free(&second);
    input_cleanup();
}

/* Damon V. Caskey - 2026-11-30
 * Retain one source frame through consumption, teardown, and equivalent fresh
 * input state. Callback delivery fields must never become captured input. */
static void input_frame_replay_contract(void)
{
    s_input_frame frame;
    s_player_input_event delivered[4];
    SDL_Event wheel = {0};
    unsigned pass, index;
    input_frame_init(&frame);
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    CHECK(control_input_set_text(0, 1));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_Q);
    control_setkey(&controls[0], FLAG_JUMP, SDL_SCANCODE_C);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_Q);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_C);
    text_event("H\xc3\xa9");
    mouse_motion_event(42, 63, 5, -2);
    wheel.type = SDL_MOUSEWHEEL;
    wheel.wheel.x = -1;
    wheel.wheel.y = 2;
#if SDL_VERSION_ATLEAST(2, 0, 18)
    wheel.wheel.preciseX = -1;
    wheel.wheel.preciseY = 2;
#endif
    CHECK(SDL_PushEvent(&wheel) == 1);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    CHECK(frame.event_count == 5);
    CHECK(strcmp(frame.events[2].event.text, "H\xc3\xa9") == 0);
    CHECK(frame.events[3].event.x == 42 && frame.events[3].event.y == 63);
    CHECK(frame.events[4].event.dx == -1 && frame.events[4].event.dy == 2);

    memset(&wheel, 0x7F, sizeof(wheel));
    keyboard[SDL_SCANCODE_Q] = keyboard[SDL_SCANCODE_C] = 0;
    key_event(SDL_KEYDOWN, SDL_SCANCODE_W);
    for(pass = 0; pass < 2; ++pass)
    {
        if(pass)
        {
            input_cleanup();
            input_setup();
            CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
            CHECK(control_input_set_text(0, 1));
            control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_Q);
            control_setkey(&controls[0], FLAG_JUMP, SDL_SCANCODE_C);
            controls[0].cancelledkeyflags = 0;
            early_count = normal_count = 0;
            memset(normal_per_player, 0, sizeof(normal_per_player));
        }
        input_test_mode = 4;
        apply_frame(&frame, 77);
        CHECK(early_count == 5 && normal_count == 4);
        CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == FLAG_ATTACK);
        CHECK(player_inputs[0].keys[SDL_SCANCODE_Q].pressed);
        CHECK(!player_inputs[0].keys[SDL_SCANCODE_C].down);
        CHECK(player_inputs[0].mouse_dx == 5 && player_inputs[0].mouse_dy == -2);
        CHECK(player_inputs[0].wheel_x == -1 && player_inputs[0].wheel_y == 2);
        CHECK(SDL_HasEvent(SDL_KEYDOWN) && !player_inputs[0].keys[SDL_SCANCODE_W].raw);
        for(index = 0; index < frame.event_count; ++index)
            CHECK(frame.events[index].event.handled == 0
                && frame.events[index].event.time == 0
                && frame.events[index].event.sequence == 0
                && frame.events[index].event.held_ticks == 0);
        if(!pass) memcpy(delivered, normal_events, sizeof(delivered));
        else CHECK(memcmp(delivered, normal_events, sizeof(delivered)) == 0);
    }
    input_frame_free(&frame);
    input_cleanup();
}

/* Damon V. Caskey - 2026-11-30
 * Detached events keep their captured recipients. Resets from a callback
 * cancel working delivery for that device while preserving source history
 * and unrelated mouse events later in the same frame. */
static void input_frame_routing_contract(void)
{
    s_input_frame frame, empty;
    input_frame_init(&frame);
    input_frame_init(&empty);
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    CHECK(player_input_set_processing(&player_inputs[1], INPUT_PROCESS_ALL));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[0], FLAG_JUMP, SDL_SCANCODE_B);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
    mouse_motion_event(70, 90, 3, 4);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    CHECK(frame.event_count == 3);
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 1));
    apply_frame(&frame, 40);
    CHECK(normal_per_player[0] == 3 && normal_per_player[1] == 0);
    CHECK(player_inputs[0].keys[SDL_SCANCODE_A].raw);
    CHECK(!player_inputs[1].keys[SDL_SCANCODE_A].raw);

    input_cleanup();
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    CHECK(player_input_set_processing(&player_inputs[1], INPUT_PROCESS_ALL));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[0], FLAG_JUMP, SDL_SCANCODE_B);
    empty.devices.focused = 1;
    apply_frame(&empty, 41);
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 0));
    early_count = normal_count = 0;
    memset(normal_per_player, 0, sizeof(normal_per_player));
    input_test_mode = 7;
    apply_frame(&frame, 42);
    CHECK(control_input_get_owner(INPUT_DEVICE_KEYBOARD) == 1);
    CHECK(early_count == 2 && normal_count == 1);
    CHECK(normal_events[0].type == INPUT_EVENT_MOUSE_MOVE && normal_player == 0);
    CHECK(!player_inputs[0].keys[SDL_SCANCODE_B].raw);
    CHECK(!player_inputs[1].keys[SDL_SCANCODE_B].raw);
    CHECK(controls[0].keyflags == 0);
    input_frame_free(&empty);
    input_frame_free(&frame);
    input_cleanup();
}

/* Damon V. Caskey - 2026-11-30
 * Applying an explicit frame cannot absorb a future live batch's events or
 * focus observation, even when loading has already polled that batch. */
static void input_frame_pending_contract(void)
{
    s_input_frame frame, pending;
    s_player_input_event text = {0};
    SDL_Event focus = {0};
    size_t index;
    int found_reset = 0, found_key = 0;
    input_frame_init(&frame);
    input_frame_init(&pending);
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    CHECK(control_input_set_text(0, 1));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_V);
    frame.devices.focused = 1;
    frame.devices.keyboard[SDL_SCANCODE_V] = 1;
    frame.devices.ticks = 500;
    text.type = INPUT_EVENT_TEXT_INPUT;
    snprintf(text.text, sizeof(text.text), "%s", "owned");
    CHECK(input_frame_append(&frame, 0, &text));

    focus.type = SDL_WINDOWEVENT;
    focus.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
    CHECK(SDL_PushEvent(&focus) == 1);
    focus.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
    CHECK(SDL_PushEvent(&focus) == 1);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_Q);
    fixture_update();
    CHECK(early_count == 0 && normal_count == 0);
    apply_frame(&frame, 50);
    CHECK(early_count == 1 && normal_count == 1);
    CHECK(strcmp(normal_events[0].text, "owned") == 0);
    CHECK(controls[0].keyflags == FLAG_ATTACK);
    CHECK(!player_inputs[0].keys[SDL_SCANCODE_Q].raw);

    CHECK(control_collect_input(pointers, MAX_PLAYERS, &pending));
    CHECK(pending.devices.focus_regained);
    for(index = 0; index < pending.event_count; ++index)
    {
        const s_player_input_event *event = &pending.events[index].event;
        found_reset |= event->type == INPUT_EVENT_RESET;
        found_key |= event->type == INPUT_EVENT_KEY_PRESS && event->code == SDL_SCANCODE_Q;
        CHECK(event->type != INPUT_EVENT_TEXT_INPUT);
    }
    CHECK(found_reset && found_key);
    apply_frame(&pending, 51);
    CHECK(normal_count == 2 && normal_events[1].code == SDL_SCANCODE_Q);
    CHECK(player_inputs[0].keys[SDL_SCANCODE_Q].raw && controls[0].keyflags == 0);
    input_frame_free(&pending);
    input_frame_free(&frame);
    input_cleanup();
}

/* Damon V. Caskey - 2026-11-30
 * Loading retains ordered observations until a frame is detached. Ownership,
 * explicit device reset, and player replacement cancel only live staging. */
static void input_frame_loading_contract(void)
{
    s_input_frame frame;
    input_frame_init(&frame);
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    CHECK(player_input_set_processing(&player_inputs[1], INPUT_PROCESS_ALL));
    CHECK(control_input_set_text(0, 1));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    fixture_update();
    text_event("loading");
    fixture_update();
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    fixture_update();
    CHECK(early_count == 0 && normal_count == 0);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    CHECK(frame.event_count == 3);
    CHECK(frame.events[0].event.type == INPUT_EVENT_KEY_PRESS);
    CHECK(frame.events[1].event.type == INPUT_EVENT_TEXT_INPUT);
    CHECK(frame.events[2].event.type == INPUT_EVENT_KEY_RELEASE);
    apply_frame(&frame, 60);
    CHECK(normal_count == 3 && !player_inputs[0].keys[SDL_SCANCODE_A].raw);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    CHECK(frame.event_count == 0);

    key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
    text_event("discard");
    mouse_motion_event(10, 20, 1, 2);
    fixture_update();
    CHECK(normal_count == 3);
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 1));
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    CHECK(frame.event_count == 1 && frame.events[0].event.type == INPUT_EVENT_MOUSE_MOVE);
    CHECK(frame.events[0].player_index == 0);
    apply_frame(&frame, 61);
    CHECK(normal_count == 4 && normal_per_player[1] == 0);

    CHECK(control_input_set_text(1, 1));
    text_event("reset");
    fixture_update();
    control_reset_player_input(1, INPUT_DEVICE_KEYBOARD, -1);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    CHECK(frame.event_count == 0);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_Q);
    fixture_update();
    control_set_player_input(1, NULL);
    control_set_player_input(1, &player_inputs[1]);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    CHECK(frame.event_count == 0);
    apply_frame(&frame, 62);
    CHECK(normal_count == 4 && !player_inputs[1].keys[SDL_SCANCODE_Q].raw);
    input_frame_free(&frame);
    input_cleanup();
}

/* Damon V. Caskey - 2026-11-30
 * Host shortcuts without a raw owner belong to the captured device state.
 * Later shortcut capture or release cannot rewrite an older frame's Return. */
static void input_frame_shortcuts_contract(void)
{
    s_input_frame first, shortcut, released;
    SDL_Event alt_return = {0};
    input_frame_init(&first);
    input_frame_init(&shortcut);
    input_frame_init(&released);
    input_setup();
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, -1));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_RETURN);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_RETURN);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &first));
    key_event(SDL_KEYUP, SDL_SCANCODE_RETURN);
    alt_return.type = SDL_KEYDOWN;
    alt_return.key.keysym.scancode = SDL_SCANCODE_RETURN;
    alt_return.key.keysym.mod = KMOD_LALT;
    keyboard[SDL_SCANCODE_RETURN] = 1;
    CHECK(SDL_PushEvent(&alt_return) == 1);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &shortcut));
    CHECK(!first.devices.keyboard_suppressed[SDL_SCANCODE_RETURN]);
    CHECK(shortcut.devices.keyboard_suppressed[SDL_SCANCODE_RETURN]);

    key_event(SDL_KEYUP, SDL_SCANCODE_RETURN);
    keyboard[SDL_SCANCODE_RETURN] = 1;
    CHECK(SDL_PushEvent(&alt_return) == 1);
    key_event(SDL_KEYUP, SDL_SCANCODE_RETURN);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_RETURN);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &released));
    CHECK(!released.devices.keyboard_suppressed[SDL_SCANCODE_RETURN]);
    CHECK(fullscreen_flips == 2);
    apply_frame(&first, 70);
    CHECK(controls[0].keyflags == FLAG_ATTACK);
    apply_frame(&shortcut, 71);
    CHECK(controls[0].keyflags == 0);
    apply_frame(&released, 72);
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == FLAG_ATTACK);
    CHECK(normal_count == 0 && early_count == 0);
    input_frame_free(&released);
    input_frame_free(&shortcut);
    input_frame_free(&first);
    input_cleanup();
}

/* Damon V. Caskey - 2026-11-30
 * Unregistering a later recipient clears already-staged working records.
 * Registering that same object again must not resurrect the canceled batch. */
static void input_frame_registration_contract(void)
{
    s_input_frame frame, empty;
    s_player_input_event event = {0};
    input_frame_init(&frame);
    input_frame_init(&empty);
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    CHECK(player_input_set_processing(&player_inputs[1], INPUT_PROCESS_ALL));
    frame.devices.focused = frame.devices.controllers_enabled = 1;
    frame.devices.controllers[0] = 1;
    frame.devices.keyboard[SDL_SCANCODE_Y] = 1;
    event.type = INPUT_EVENT_CONTROLLER_PRESS;
    CHECK(input_frame_append(&frame, 0, &event));
    event.type = INPUT_EVENT_KEY_PRESS;
    event.code = SDL_SCANCODE_Y;
    CHECK(input_frame_append(&frame, 1, &event));
    input_test_mode = 11;
    input_nested_frame = &frame;
    apply_frame(&frame, 90);
    CHECK(normal_per_player[0] == 1 && normal_per_player[1] == 0);
    CHECK(!player_inputs[1].keys[SDL_SCANCODE_Y].raw);
    control_set_player_input(1, &player_inputs[1]);
    empty.devices.focused = 1;
    apply_frame(&empty, 92);
    CHECK(normal_per_player[1] == 0 && !player_inputs[1].keys[SDL_SCANCODE_Y].raw);
    input_nested_frame = NULL;
    input_frame_free(&empty);
    input_frame_free(&frame);
    input_cleanup();
}

/* Damon V. Caskey - 2026-11-30
 * Reject malformed storage or a bad recipient before polling or callbacks.
 * If a later event cannot be staged, earlier staged records must roll back. */
static void input_frame_validation_contract(void)
{
    s_input_frame frame, invalid;
    s_player_input_event event = {0};
    unsigned reads, polls, joys, ticks;
    uint64_t sequence;
    input_frame_init(&frame);
    input_frame_init(&invalid);
    input_setup();
    key_event(SDL_KEYDOWN, SDL_SCANCODE_W);
    reads = keyboard_reads;
    polls = event_polls;
    joys = joystick_polls;
    ticks = tick_reads;
    invalid.event_capacity = 1;
    CHECK(!control_collect_input(pointers, MAX_PLAYERS, &invalid));
    CHECK(!control_apply_input(pointers, MAX_PLAYERS, &invalid, 100));
    event.type = INPUT_EVENT_KEY_PRESS;
    event.code = SDL_SCANCODE_A;
    CHECK(input_frame_append(&frame, 0, &event));
    event.code = SDL_SCANCODE_B;
    CHECK(input_frame_append(&frame, MAX_PLAYERS, &event));
    sequence = player_inputs[0].next_queued_sequence;
    CHECK(!control_apply_input(pointers, MAX_PLAYERS, &frame, 100));
    frame.events[1].player_index = 1;
    control_set_player_input(1, NULL);
    CHECK(!control_apply_input(pointers, MAX_PLAYERS, &frame, 100));
    control_set_player_input(1, &player_inputs[1]);
    frame.events[1].event.type = INPUT_EVENT_END;
    CHECK(!control_apply_input(pointers, MAX_PLAYERS, &frame, 100));
    CHECK(early_count == 0 && normal_count == 0);
    CHECK(player_inputs[0].event_count == 0 && player_inputs[0].next_queued_sequence == sequence);
    CHECK(!player_inputs[0].keys[SDL_SCANCODE_A].raw && controls[0].keyflags == 0);
    CHECK(keyboard_reads == reads && event_polls == polls && joystick_polls == joys && tick_reads == ticks);
    CHECK(SDL_HasEvent(SDL_KEYDOWN));
    input_frame_free(&invalid);
    input_frame_free(&frame);
    input_cleanup();
}

/* Damon V. Caskey - 2026-11-30
 * Native-capable source observations exist independently of creator routing.
 * Physical order and host shortcut suppression survive a final released key. */
static void input_observation_keyboard_contract(void)
{
    s_input_frame unowned, shared, shortcut;
    SDL_Event event = {0};
    size_t index;
    input_frame_init(&unowned);
    input_frame_init(&shared);
    input_frame_init(&shortcut);
    input_setup();
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, -1));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    text_event("unowned");
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &unowned));
    CHECK(input_frame_valid(&unowned));
    CHECK(unowned.event_count == 0 && unowned.observation_count == 4);
    CHECK(unowned.observations[0].type == INPUT_OBSERVATION_EVENT);
    CHECK(unowned.observations[0].data.event.type == INPUT_EVENT_KEY_PRESS);
    CHECK(unowned.observations[1].data.event.type == INPUT_EVENT_KEY_RELEASE);
    CHECK(unowned.observations[0].data.event.code == SDL_SCANCODE_A);
    CHECK(unowned.observations[1].data.event.code == SDL_SCANCODE_A);
    CHECK(unowned.observations[2].data.event.type == INPUT_EVENT_TEXT_INPUT);
    CHECK(strcmp(unowned.observations[2].data.event.text, "unowned") == 0);
    CHECK(unowned.observations[3].type == INPUT_OBSERVATION_SNAPSHOT);
    CHECK(!unowned.devices.keyboard[SDL_SCANCODE_A]);
    CHECK(early_count == 0 && normal_count == 0);

    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 0));
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    CHECK(player_input_set_processing(&player_inputs[1], INPUT_PROCESS_ALL));
    CHECK(control_input_set_text(0, 1));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[1], FLAG_JUMP, SDL_SCANCODE_A);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    text_event("owned");
    mouse_motion_event(20, 30, 2, 3);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &shared));
    CHECK(input_frame_valid(&shared));
    CHECK(shared.observation_count == 5 && shared.event_count == 4);
    for(index = 0; index < shared.event_count; ++index)
    {
        CHECK(shared.events[index].player_index == 0);
        CHECK(shared.events[index].observation_index == index);
        CHECK(shared.observations[index].type == INPUT_OBSERVATION_EVENT);
    }
    CHECK(shared.observations[1].data.event.type == INPUT_EVENT_TEXT_INPUT);
    CHECK(shared.observations[2].data.event.type == INPUT_EVENT_MOUSE_MOVE);
    apply_frame(&shared, 110);
    CHECK(normal_per_player[0] == 4 && normal_per_player[1] == 0);
    CHECK(controls[0].keyflags == 0 && controls[1].keyflags == 0);
    CHECK(unowned.observation_count == 4 && unowned.event_count == 0);
    CHECK(strcmp(unowned.observations[2].data.event.text, "unowned") == 0);

    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, -1));
    event.type = SDL_KEYDOWN;
    event.key.keysym.scancode = SDL_SCANCODE_RETURN;
    event.key.keysym.mod = KMOD_LALT;
    keyboard[SDL_SCANCODE_RETURN] = 1;
    CHECK(SDL_PushEvent(&event) == 1);
    event.key.repeat = 1;
    CHECK(SDL_PushEvent(&event) == 1);
    key_event(SDL_KEYUP, SDL_SCANCODE_RETURN);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_RETURN);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &shortcut));
    CHECK(input_frame_valid(&shortcut));
    CHECK(shortcut.event_count == 0 && shortcut.observation_count == 5);
    CHECK(shortcut.observations[0].host_suppressed);
    CHECK(shortcut.observations[1].host_suppressed);
    CHECK(shortcut.observations[1].data.event.type == INPUT_EVENT_KEY_REPEAT);
    CHECK(!shortcut.observations[2].host_suppressed);
    CHECK(shortcut.observations[2].data.event.type == INPUT_EVENT_KEY_RELEASE);
    CHECK(!shortcut.observations[3].host_suppressed);
    CHECK(shortcut.observations[3].data.event.type == INPUT_EVENT_KEY_PRESS);
    CHECK(!shortcut.devices.keyboard_suppressed[SDL_SCANCODE_RETURN]);
    CHECK(fullscreen_flips == 1);
    input_frame_free(&shortcut);
    input_frame_free(&shared);
    input_frame_free(&unowned);
    input_cleanup();
}

/* One normalized controller transition owns one observation even when
 * several players receive it. Axis/hat bit changes preserve source order. */
static void input_observation_controller_contract(void)
{
    static const int codes[] = {0, 0, 2, 2, 3, 3, 4, 5, 4, 5};
    static const e_input_event_type types[] = {
        INPUT_EVENT_CONTROLLER_PRESS, INPUT_EVENT_CONTROLLER_RELEASE,
        INPUT_EVENT_CONTROLLER_PRESS, INPUT_EVENT_CONTROLLER_RELEASE,
        INPUT_EVENT_CONTROLLER_PRESS, INPUT_EVENT_CONTROLLER_RELEASE,
        INPUT_EVENT_CONTROLLER_PRESS, INPUT_EVENT_CONTROLLER_PRESS,
        INPUT_EVENT_CONTROLLER_RELEASE, INPUT_EVENT_CONTROLLER_RELEASE
    };
    s_input_frame frame;
    SDL_Event event = {0};
    SDL_JoystickID instance;
    size_t index;
    size_t reset_index = SIZE_MAX;
    unsigned reset_observations = 0, reset_routes = 0;
    int device;
    input_frame_init(&frame);
    input_setup();
    device = attach(1, 2, 1);
    control_init(1);
    instance = SDL_JoystickInstanceID(joystick[0]);
    control_setkey(&controls[0], FLAG_ATTACK, JOY_LIST_FIRST + 1);
    control_setkey(&controls[1], FLAG_JUMP, JOY_LIST_FIRST + 1);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    input_frame_reset(&frame);
    event.type = SDL_JOYBUTTONDOWN;
    event.jbutton.which = instance;
    CHECK(SDL_PushEvent(&event) == 1);
    event.type = SDL_JOYBUTTONUP;
    CHECK(SDL_PushEvent(&event) == 1);
    memset(&event, 0, sizeof(event));
    event.type = SDL_JOYAXISMOTION;
    event.jaxis.which = instance;
    event.jaxis.value = -20000;
    CHECK(SDL_PushEvent(&event) == 1);
    event.jaxis.value = 20000;
    CHECK(SDL_PushEvent(&event) == 1);
    event.jaxis.value = 0;
    CHECK(SDL_PushEvent(&event) == 1);
    memset(&event, 0, sizeof(event));
    event.type = SDL_JOYHATMOTION;
    event.jhat.which = instance;
    event.jhat.value = SDL_HAT_UP | SDL_HAT_RIGHT;
    CHECK(SDL_PushEvent(&event) == 1);
    event.jhat.value = 0;
    CHECK(SDL_PushEvent(&event) == 1);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    CHECK(input_frame_valid(&frame));
    CHECK(frame.observation_count == 11 && frame.event_count == 20);
    for(index = 0; index < 10; ++index)
    {
        CHECK(frame.observations[index].type == INPUT_OBSERVATION_EVENT);
        CHECK(frame.observations[index].data.event.type == types[index]);
        CHECK(frame.observations[index].data.event.code == codes[index]);
        CHECK(frame.observations[index].data.event.device_index == 0);
        CHECK(frame.events[2 * index].observation_index == index);
        CHECK(frame.events[2 * index + 1].observation_index == index);
        CHECK(frame.events[2 * index].player_index == 0);
        CHECK(frame.events[2 * index + 1].player_index == 1);
    }
    CHECK(frame.observations[10].type == INPUT_OBSERVATION_SNAPSHOT);
    CHECK(frame.devices.controllers[0] == 0);
    apply_frame(&frame, 120);
    CHECK(normal_per_player[0] == 10 && normal_per_player[1] == 10);

    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    CHECK(frame.devices.controllers[0] == 1);
    CHECK(SDL_JoystickDetachVirtual(device) == 0);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    CHECK(input_frame_valid(&frame));
    for(index = 0; index < frame.observation_count; ++index)
        if(frame.observations[index].type == INPUT_OBSERVATION_EVENT &&
           frame.observations[index].data.event.type == INPUT_EVENT_RESET)
        {
            reset_index = index;
            ++reset_observations;
        }
    CHECK(reset_observations == 1);
    /* SDL may release the held button just before reporting removal. Both
     * forms have one shared reset followed by the final poll checkpoint. */
    CHECK(reset_index <= 1 && reset_index + 2 == frame.observation_count);
    CHECK(frame.observations[reset_index + 1].type == INPUT_OBSERVATION_SNAPSHOT);
    if(reset_index)
    {
        CHECK(frame.observations[0].type == INPUT_OBSERVATION_EVENT);
        CHECK(frame.observations[0].data.event.type == INPUT_EVENT_CONTROLLER_RELEASE);
        CHECK(frame.observations[0].data.event.code == 0);
        CHECK(frame.observations[0].data.event.device_index == 0);
    }
    CHECK(frame.observations[reset_index].data.event.device == INPUT_DEVICE_CONTROLLER);
    CHECK(frame.observations[reset_index].data.event.device_index == 0);
    CHECK(frame.event_count == 2 * (reset_index + 1));
    for(index = 0; index < frame.event_count; ++index)
    {
        CHECK(frame.events[index].player_index == (int)(index % 2));
        CHECK(frame.events[index].observation_index == index / 2);
        if(frame.events[index].event.type == INPUT_EVENT_RESET)
        {
            CHECK(frame.events[index].observation_index == reset_index);
            ++reset_routes;
        }
    }
    CHECK(reset_routes == 2);
    CHECK(frame.devices.controllers[0] == 0 && joystick[0] == NULL);
    input_frame_free(&frame);
    input_cleanup();
}

/* Focus transitions and physical changes while unfocused retain their order.
 * Only the existing focused routes and cancellation callback are delivered. */
static void input_observation_focus_contract(void)
{
    s_input_frame frame;
    SDL_Event event = {0};
    size_t index, loss = SIZE_MAX, regain = SIZE_MAX, reset = SIZE_MAX;
    size_t release = SIZE_MAX, controller_press = SIZE_MAX, controller_release = SIZE_MAX;
    unsigned reset_routes = 0;
    input_frame_init(&frame);
    input_setup();
    attach(0, 1, 0);
    control_init(1);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    input_frame_reset(&frame);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    event.type = SDL_WINDOWEVENT;
    event.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
    CHECK(SDL_PushEvent(&event) == 1);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    memset(&event, 0, sizeof(event));
    event.type = SDL_JOYBUTTONDOWN;
    event.jbutton.which = SDL_JoystickInstanceID(joystick[0]);
    CHECK(SDL_PushEvent(&event) == 1);
    event.type = SDL_JOYBUTTONUP;
    CHECK(SDL_PushEvent(&event) == 1);
    memset(&event, 0, sizeof(event));
    event.type = SDL_WINDOWEVENT;
    event.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
    CHECK(SDL_PushEvent(&event) == 1);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    CHECK(input_frame_valid(&frame));
    for(index = 0; index < frame.observation_count; ++index)
    {
        const s_input_observation *observation = &frame.observations[index];
        if(observation->type == INPUT_OBSERVATION_FOCUS)
        {
            if(observation->focused) regain = index;
            else loss = index;
        }
        else if(observation->type == INPUT_OBSERVATION_EVENT)
        {
            if(observation->data.event.type == INPUT_EVENT_RESET) reset = index;
            if(observation->data.event.type == INPUT_EVENT_KEY_RELEASE) release = index;
            if(observation->data.event.type == INPUT_EVENT_CONTROLLER_PRESS) controller_press = index;
            if(observation->data.event.type == INPUT_EVENT_CONTROLLER_RELEASE) controller_release = index;
        }
    }
    CHECK(regain < frame.observation_count);
    CHECK(loss < reset && reset < release && release < controller_press);
    CHECK(controller_press < controller_release && controller_release < regain);
    CHECK(!frame.observations[reset].focused && !frame.observations[release].focused);
    CHECK(!frame.observations[controller_press].focused && !frame.observations[controller_release].focused);
    CHECK(frame.devices.focused && frame.devices.focus_regained);
    CHECK(frame.observations[regain + 1].data.event.type == INPUT_EVENT_KEY_PRESS);
    CHECK(frame.observations[regain + 1].focused);
    for(index = 0; index < frame.event_count; ++index)
    {
        CHECK(frame.events[index].event.type != INPUT_EVENT_KEY_RELEASE);
        CHECK(frame.events[index].event.type != INPUT_EVENT_CONTROLLER_PRESS);
        CHECK(frame.events[index].event.type != INPUT_EVENT_CONTROLLER_RELEASE);
        if(frame.events[index].event.type == INPUT_EVENT_RESET)
        {
            CHECK(frame.events[index].observation_index == reset);
            ++reset_routes;
        }
    }
    CHECK(reset_routes == MAX_PLAYERS && frame.event_count == MAX_PLAYERS + 2);
    input_frame_free(&frame);
    input_cleanup();
}

/* Poll checkpoints preserve intermediate snapshot-only changes. Player route
 * resets discard delivery copies without removing the shared physical tape. */
static void input_observation_loading_contract(void)
{
    s_input_frame snapshots, filtered, unowned;
    size_t count, index;
    input_frame_init(&snapshots);
    input_frame_init(&filtered);
    input_frame_init(&unowned);
    input_setup();
    keyboard[SDL_SCANCODE_A] = 1;
    fixture_update();
    keyboard[SDL_SCANCODE_A] = 0;
    fixture_update();
    control_usejoy(1);
    fixture_update();
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &snapshots));
    CHECK(input_frame_valid(&snapshots));
    CHECK(snapshots.event_count == 0 && snapshots.observation_count == 4);
    for(index = 0; index < snapshots.observation_count; ++index)
        CHECK(snapshots.observations[index].type == INPUT_OBSERVATION_SNAPSHOT);
    CHECK(snapshots.observations[0].data.snapshot.keyboard[SDL_SCANCODE_A]);
    CHECK(!snapshots.observations[1].data.snapshot.keyboard[SDL_SCANCODE_A]);
    CHECK(!snapshots.observations[0].data.snapshot.controllers_enabled);
    CHECK(!snapshots.observations[1].data.snapshot.controllers_enabled);
    CHECK(snapshots.observations[2].data.snapshot.controllers_enabled);
    CHECK(early_count == 0 && normal_count == 0);

    key_event(SDL_KEYDOWN, SDL_SCANCODE_C);
    mouse_motion_event(15, 25, 1, 2);
    fixture_update();
    count = input_live_pending.observation_count;
    CHECK(count == 3 && input_live_pending.event_count == 2);
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 1));
    CHECK(input_live_pending.observation_count == count);
    CHECK(input_live_pending.event_count == 1);
    CHECK(input_live_pending.events[0].observation_index == 1);
    control_set_player_input(0, NULL);
    CHECK(input_live_pending.observation_count == count);
    CHECK(input_live_pending.event_count == 0);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &filtered));
    CHECK(input_frame_valid(&filtered));
    CHECK(filtered.event_count == 0 && filtered.observation_count == count + 1);
    CHECK(filtered.observations[0].data.event.code == SDL_SCANCODE_C);
    CHECK(filtered.observations[1].data.event.type == INPUT_EVENT_MOUSE_MOVE);
    CHECK(snapshots.observation_count == 4 && snapshots.devices.keyboard[SDL_SCANCODE_C] == 0);

    key_event(SDL_KEYDOWN, SDL_SCANCODE_Q);
    fixture_update();
    CHECK(input_live_pending.observation_count > 0);
    input_cleanup();
    CHECK(input_live_pending.observations == NULL && input_live_pending.events == NULL);
    CHECK(input_live_frame.observations == NULL && input_live_frame.events == NULL);
    CHECK(filtered.observations[0].data.event.code == SDL_SCANCODE_C);

    /* Native-only legacy polls use and release their trace. Explicit
     * collection without registered players still returns owned sources. */
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_D);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_D);
    fixture_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK);
    CHECK(input_live_pending.observations == NULL && input_live_pending.observation_count == 0);
    key_event(SDL_KEYUP, SDL_SCANCODE_D);
    for(index = 0; index < 3; ++index)
    {
        fixture_update();
        CHECK(input_live_pending.observations == NULL && input_live_pending.observation_count == 0);
    }
    CHECK(controls[0].keyflags == 0);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_E);
    key_event(SDL_KEYUP, SDL_SCANCODE_E);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &unowned));
    CHECK(input_frame_valid(&unowned));
    CHECK(unowned.event_count == 0 && unowned.observation_count == 3);
    CHECK(unowned.observations[0].data.event.type == INPUT_EVENT_KEY_PRESS);
    CHECK(unowned.observations[1].data.event.type == INPUT_EVENT_KEY_RELEASE);
    apply_frame(&unowned, 130);
    CHECK(early_count == 0 && normal_count == 0);

    attach(0, 1, 0);
    control_init(1);
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &snapshots));
    CHECK(snapshots.devices.controllers[0] == 1);
    control_exit();
    CHECK(input_live_pending.observations == NULL && input_live_pending.events == NULL);
    CHECK(input_live_frame.observations == NULL && input_live_frame.events == NULL);
    CHECK(snapshots.devices.controllers[0] == 1);
    input_frame_free(&unowned);
    input_frame_free(&filtered);
    input_frame_free(&snapshots);
}

/* A nested loading poll builds a later physical trace. Neither its source
 * values nor its routed callbacks can enter the detached active frame. */
static void input_observation_nested_contract(void)
{
    s_input_frame first, second, before;
    input_frame_init(&first);
    input_frame_init(&second);
    input_frame_init(&before);
    input_setup();
    attach(0, 1, 0);
    control_init(1);
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    CHECK(player_input_set_processing(&player_inputs[1], INPUT_PROCESS_ALL));
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 1));
    control_setkey(&controls[1], FLAG_JUMP, SDL_SCANCODE_Y);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &first));
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &first));
    CHECK(first.observation_count == 2 && first.event_count == 1);
    CHECK(input_frame_copy(&before, &first));
    input_test_mode = 10;
    CHECK(control_apply_input(pointers, MAX_PLAYERS, &first, 140));
    CHECK(normal_per_player[0] == 1 && normal_per_player[1] == 0);
    CHECK(!player_inputs[1].keys[SDL_SCANCODE_Y].raw && controls[1].keyflags == 0);
    CHECK(first.observation_count == before.observation_count);
    CHECK(memcmp(first.observations, before.observations,
        first.observation_count * sizeof(*first.observations)) == 0);
    CHECK(memcmp(first.events, before.events, first.event_count * sizeof(*first.events)) == 0);
    CHECK(memcmp(&first.devices, &before.devices, sizeof(first.devices)) == 0);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &second));
    CHECK(input_frame_valid(&second));
    CHECK(first.observations != second.observations);
    CHECK(second.observation_count == 3 && second.event_count == 1);
    CHECK(second.observations[0].data.event.type == INPUT_EVENT_KEY_PRESS);
    CHECK(second.observations[0].data.event.code == SDL_SCANCODE_Y);
    CHECK(second.events[0].player_index == 1 && second.events[0].observation_index == 0);
    CHECK(second.observations[1].type == INPUT_OBSERVATION_SNAPSHOT);
    CHECK(second.observations[2].type == INPUT_OBSERVATION_SNAPSHOT);
    apply_frame(&second, 141);
    CHECK(normal_per_player[1] == 1 && controls[1].keyflags == FLAG_JUMP);
    CHECK(first.observation_count == before.observation_count);
    CHECK(memcmp(first.observations, before.observations,
        first.observation_count * sizeof(*first.observations)) == 0);
    input_frame_free(&before);
    input_frame_free(&second);
    input_frame_free(&first);
    input_cleanup();
}

/* Invalid source values or links fail before staging any otherwise-valid
 * route, callback, or host poll. Restoring the source permits normal apply. */
static void input_observation_validation_contract(void)
{
    s_input_frame frame, invalid;
    s_input_observation source;
    s_input_frame_event route;
    unsigned reads, polls, joys, ticks;
    uint64_t sequence;
    input_frame_init(&frame);
    input_frame_init(&invalid);
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &frame));
    CHECK(frame.observation_count == 2 && frame.event_count == 1);
    source = frame.observations[0];
    route = frame.events[0];
    sequence = player_inputs[0].next_queued_sequence;
    reads = keyboard_reads;
    polls = event_polls;
    joys = joystick_polls;
    ticks = tick_reads;
    invalid.observation_capacity = 1;
    CHECK(!control_collect_input(pointers, MAX_PLAYERS, &invalid));
    CHECK(!control_apply_input(pointers, MAX_PLAYERS, &invalid, 150));
    frame.events[0].observation_index = frame.observation_count;
    CHECK(!control_apply_input(pointers, MAX_PLAYERS, &frame, 150));
    frame.events[0].observation_index = 1;
    CHECK(!control_apply_input(pointers, MAX_PLAYERS, &frame, 150));
    frame.events[0] = route;
    frame.events[0].event.code = SDL_SCANCODE_B;
    CHECK(!control_apply_input(pointers, MAX_PLAYERS, &frame, 150));
    frame.events[0] = route;
    frame.observations[0].type = INPUT_OBSERVATION_END;
    CHECK(!control_apply_input(pointers, MAX_PLAYERS, &frame, 150));
    frame.observations[0] = source;
    frame.observations[0].data.event.held_ticks = 1;
    CHECK(!control_apply_input(pointers, MAX_PLAYERS, &frame, 150));
    frame.observations[0] = source;
    frame.observations[0].host_suppressed = 2;
    CHECK(!control_apply_input(pointers, MAX_PLAYERS, &frame, 150));
    frame.observations[0] = source;
    CHECK(player_inputs[0].event_count == 0 && player_inputs[0].next_queued_sequence == sequence);
    CHECK(early_count == 0 && normal_count == 0);
    CHECK(keyboard_reads == reads && event_polls == polls && joystick_polls == joys && tick_reads == ticks);
    apply_frame(&frame, 151);
    CHECK(early_count == 1 && normal_count == 1);
    input_frame_free(&invalid);
    input_frame_free(&frame);
    input_cleanup();
}

/*
 * Damon V. Caskey
 * 2026-11-30
 * Native edges follow admitted physical observations even when a complete
 * press/release occurs before the final snapshot. These fixtures keep source
 * identities explicit and check the public pressed/released/held masks.
 */
enum native_edge_mode
{
    NATIVE_EDGE_RECORD,
    NATIVE_EDGE_CONSUME_KEY_PRESS,
    NATIVE_EDGE_CONSUME_KEY_RELEASE,
    NATIVE_EDGE_CONSUME_CONTROLLER_PRESS,
    NATIVE_EDGE_CONSUME_CONTROLLER_RELEASE,
    NATIVE_EDGE_CANCEL_KEYBOARD,
    NATIVE_EDGE_ENABLE_SHARED_KEYBOARD,
    NATIVE_EDGE_REINITIALIZE
};
static enum native_edge_mode native_edge_test_mode;

static void native_edge_early(s_player_input *input,
    s_player_input_event *event, void *context)
{
    early_input(input, event, context);
    if(native_edge_test_mode == NATIVE_EDGE_CANCEL_KEYBOARD
        && event->type == INPUT_EVENT_CONTROLLER_PRESS)
    {
        native_edge_test_mode = NATIVE_EDGE_RECORD;
        CHECK(player_input_set_processing(input,
            input->processing & ~INPUT_PROCESS_KEYBOARD_BINDINGS));
    }
    if(native_edge_test_mode == NATIVE_EDGE_ENABLE_SHARED_KEYBOARD
        && input->player_index == 0 && event->type == INPUT_EVENT_KEY_PRESS)
    {
        native_edge_test_mode = NATIVE_EDGE_RECORD;
        CHECK(player_input_set_processing(&player_inputs[1],
            player_inputs[1].processing | INPUT_PROCESS_KEYBOARD_BINDINGS));
    }
    if(native_edge_test_mode == NATIVE_EDGE_REINITIALIZE
        && event->type == INPUT_EVENT_KEY_PRESS
        && (event->code == SDL_SCANCODE_X || event->code == SDL_SCANCODE_RETURN))
    {
        int player_index = input->player_index;
        native_edge_test_mode = NATIVE_EDGE_RECORD;
        player_input_free(input);
        player_input_init(input, player_index);
        CHECK(player_input_set_processing(input, INPUT_PROCESS_ALL));
    }
}

static void native_edge_normal(s_player_input *input,
    s_player_input_event *event, void *context)
{
    normal_input(input, event, context);
    if((native_edge_test_mode == NATIVE_EDGE_CONSUME_KEY_PRESS
            && event->type == INPUT_EVENT_KEY_PRESS)
        || (native_edge_test_mode == NATIVE_EDGE_CONSUME_KEY_RELEASE
            && event->type == INPUT_EVENT_KEY_RELEASE)
        || (native_edge_test_mode == NATIVE_EDGE_CONSUME_CONTROLLER_PRESS
            && event->type == INPUT_EVENT_CONTROLLER_PRESS)
        || (native_edge_test_mode == NATIVE_EDGE_CONSUME_CONTROLLER_RELEASE
            && event->type == INPUT_EVENT_CONTROLLER_RELEASE))
        event->handled = 1;
}

static void native_edge_frame_reset(s_input_frame *frame)
{
    input_frame_reset(frame);
    frame->devices.focused = 1;
    frame->devices.controllers_enabled = 1;
    frame->devices.ticks = 100;
}

static size_t native_edge_event(s_input_frame *frame,
    e_input_event_type type, e_input_device device, int slot, int code,
    int player_index)
{
    s_input_observation observation = {0};
    size_t index;
    observation.type = INPUT_OBSERVATION_EVENT;
    observation.focused = 1;
    observation.ticks = 100 + frame->observation_count;
    observation.data.event.type = type;
    observation.data.event.device = device;
    observation.data.event.device_index = slot;
    observation.data.event.code = code;
    CHECK(input_frame_append_observation(frame, &observation, &index));
    if(player_index >= 0)
        CHECK(input_frame_append_linked(frame, player_index,
            &frame->observations[index].data.event, index));
    return index;
}

static void native_edge_snapshot(s_input_frame *frame)
{
    s_input_observation observation = {0};
    observation.type = INPUT_OBSERVATION_SNAPSHOT;
    observation.focused = frame->devices.focused;
    observation.ticks = frame->devices.ticks = 100 + frame->observation_count;
    observation.data.snapshot = frame->devices;
    CHECK(input_frame_append_observation(frame, &observation, NULL));
}

static void native_edge_baseline(s_input_frame *frame)
{
    input_frame_init(frame);
    native_edge_frame_reset(frame);
    native_edge_snapshot(frame);
    apply_frame(frame, 200);
    native_edge_frame_reset(frame);
}

static void native_edge_taps_contract(void)
{
    s_input_frame frame;
    s_input_observation touch = {0};
    unsigned callbacks;
    input_setup();
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    input_update();
    CHECK(controls[0].keyflags == 0);
    CHECK(controls[0].newkeyflags == FLAG_ATTACK && controls[0].releasedkeyflags == FLAG_ATTACK);
    CHECK(controls[0].cancelledkeyflags == 0 && normal_count == 0 && early_count == 2);
    input_update();
    CHECK(!controls[0].newkeyflags && !controls[0].releasedkeyflags);

    native_edge_baseline(&frame);
    control_setkey(&controls[0], FLAG_ATTACK6, JOY_LIST_FIRST + 64);
    native_edge_event(&frame, INPUT_EVENT_CONTROLLER_PRESS, INPUT_DEVICE_CONTROLLER, 0, 63, 0);
    native_edge_event(&frame, INPUT_EVENT_CONTROLLER_RELEASE, INPUT_DEVICE_CONTROLLER, 0, 63, 0);
    native_edge_snapshot(&frame);
    apply_frame(&frame, 201);
    CHECK(!controls[0].keyflags && controls[0].newkeyflags == FLAG_ATTACK6);
    CHECK(controls[0].releasedkeyflags == FLAG_ATTACK6 && !controls[0].cancelledkeyflags);

    callbacks = early_count;
    native_edge_frame_reset(&frame);
    touch.type = INPUT_OBSERVATION_TOUCH;
    touch.focused = 1;
    touch.ticks = 120;
    touch.data.touch = FLAG_ATTACK2;
    CHECK(input_frame_append_observation(&frame, &touch, NULL));
    touch.ticks = 121;
    touch.data.touch = 0;
    CHECK(input_frame_append_observation(&frame, &touch, NULL));
    native_edge_snapshot(&frame);
    apply_frame(&frame, 202);
    CHECK(early_count == callbacks && !controls[0].keyflags);
    CHECK(controls[0].newkeyflags == FLAG_ATTACK2 && controls[0].releasedkeyflags == FLAG_ATTACK2);

    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, -1));
    control_setkey(&controls[1], FLAG_JUMP, SDL_SCANCODE_A);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    input_update();
    CHECK(early_count == callbacks);
    CHECK(controls[0].newkeyflags == FLAG_ATTACK && controls[0].releasedkeyflags == FLAG_ATTACK);
    CHECK(controls[1].newkeyflags == FLAG_JUMP && controls[1].releasedkeyflags == FLAG_JUMP);
    input_frame_free(&frame);
    input_cleanup();
}

static void native_edge_consumed_contract(void)
{
    s_input_frame frame;
    int controller;
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    control_set_input_callbacks(native_edge_early, native_edge_normal, NULL);
    native_edge_baseline(&frame);
    for(controller = 0; controller < 2; ++controller)
    {
        e_input_event_type press = controller ? INPUT_EVENT_CONTROLLER_PRESS : INPUT_EVENT_KEY_PRESS;
        e_input_event_type release = controller ? INPUT_EVENT_CONTROLLER_RELEASE : INPUT_EVENT_KEY_RELEASE;
        e_input_device device = controller ? INPUT_DEVICE_CONTROLLER : INPUT_DEVICE_KEYBOARD;
        int code = controller ? 0 : SDL_SCANCODE_A;
        control_setkey(&controls[0], FLAG_ATTACK, controller ? JOY_LIST_FIRST + 1 : SDL_SCANCODE_A);
        native_edge_test_mode = controller ? NATIVE_EDGE_CONSUME_CONTROLLER_PRESS : NATIVE_EDGE_CONSUME_KEY_PRESS;
        native_edge_frame_reset(&frame);
        native_edge_event(&frame, press, device, 0, code, 0);
        native_edge_event(&frame, release, device, 0, code, 0);
        native_edge_snapshot(&frame);
        apply_frame(&frame, 210 + controller * 3);
        CHECK(!controls[0].keyflags && !controls[0].newkeyflags && !controls[0].releasedkeyflags);

        native_edge_test_mode = NATIVE_EDGE_RECORD;
        native_edge_frame_reset(&frame);
        native_edge_event(&frame, press, device, 0, code, 0);
        if(controller) frame.devices.controllers[0] = 1;
        else frame.devices.keyboard[code] = 1;
        native_edge_snapshot(&frame);
        apply_frame(&frame, 211 + controller * 3);
        CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == FLAG_ATTACK);
        controls[0].cancelledkeyflags = 0;

        native_edge_test_mode = controller ? NATIVE_EDGE_CONSUME_CONTROLLER_RELEASE : NATIVE_EDGE_CONSUME_KEY_RELEASE;
        native_edge_frame_reset(&frame);
        native_edge_event(&frame, release, device, 0, code, 0);
        native_edge_snapshot(&frame);
        apply_frame(&frame, 212 + controller * 3);
        CHECK(!controls[0].keyflags && !controls[0].newkeyflags && !controls[0].releasedkeyflags);
        CHECK(controls[0].cancelledkeyflags == FLAG_ATTACK);
        controls[0].cancelledkeyflags = 0;
    }
    native_edge_test_mode = NATIVE_EDGE_RECORD;
    input_frame_free(&frame);
    input_cleanup();
}

static void native_edge_mixed_cancel_contract(void)
{
    s_input_frame frame;
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    control_set_input_callbacks(native_edge_early, native_edge_normal, NULL);
    control_setkey(&controls[0], FLAG_ATTACK, JOY_LIST_FIRST + 1);
    control_setkey(&default_control, FLAG_ATTACK, SDL_SCANCODE_C);
    native_edge_baseline(&frame);
    native_edge_test_mode = NATIVE_EDGE_CANCEL_KEYBOARD;
    native_edge_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_C, 0);
    native_edge_event(&frame, INPUT_EVENT_CONTROLLER_PRESS, INPUT_DEVICE_CONTROLLER, 0, 0, 0);
    native_edge_event(&frame, INPUT_EVENT_CONTROLLER_RELEASE, INPUT_DEVICE_CONTROLLER, 0, 0, 0);
    native_edge_event(&frame, INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_C, 0);
    native_edge_snapshot(&frame);
    apply_frame(&frame, 220);
    CHECK(!controls[0].keyflags && controls[0].newkeyflags == FLAG_ATTACK);
    CHECK(controls[0].releasedkeyflags == FLAG_ATTACK && !controls[0].cancelledkeyflags);
    CHECK(!(player_inputs[0].processing & INPUT_PROCESS_KEYBOARD_BINDINGS));
    input_frame_free(&frame);
    input_cleanup();
}

static void native_edge_reset_contract(void)
{
    s_input_frame frame;
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[0], FLAG_JUMP, SDL_SCANCODE_B);
    native_edge_baseline(&frame);
    native_edge_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_A, 0);
    native_edge_event(&frame, INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_A, 0);
    native_edge_event(&frame, INPUT_EVENT_RESET, INPUT_DEVICE_KEYBOARD, -1, 0, 0);
    native_edge_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_B, 0);
    native_edge_event(&frame, INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_B, 0);
    native_edge_snapshot(&frame);
    apply_frame(&frame, 230);
    CHECK(!controls[0].keyflags && controls[0].newkeyflags == FLAG_JUMP);
    CHECK(controls[0].releasedkeyflags == FLAG_JUMP);
    CHECK(controls[0].cancelledkeyflags == FLAG_ATTACK);

    native_edge_frame_reset(&frame);
    native_edge_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_A, 0);
    native_edge_event(&frame, INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_A, 0);
    native_edge_event(&frame, INPUT_EVENT_RESET, INPUT_DEVICE_KEYBOARD, -1, 0, 0);
    native_edge_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_A, 0);
    native_edge_event(&frame, INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_A, 0);
    native_edge_snapshot(&frame);
    apply_frame(&frame, 231);
    CHECK(!controls[0].keyflags && controls[0].newkeyflags == FLAG_ATTACK);
    CHECK(controls[0].releasedkeyflags == FLAG_ATTACK);
    CHECK(controls[0].cancelledkeyflags == 0);

    control_setkey(&controls[0], FLAG_ATTACK3, JOY_LIST_FIRST + 2);
    native_edge_frame_reset(&frame);
    native_edge_event(&frame, INPUT_EVENT_CONTROLLER_PRESS, INPUT_DEVICE_CONTROLLER, 0, 1, 0);
    native_edge_event(&frame, INPUT_EVENT_CONTROLLER_RELEASE, INPUT_DEVICE_CONTROLLER, 0, 1, 0);
    native_edge_event(&frame, INPUT_EVENT_RESET, INPUT_DEVICE_CONTROLLER, 0, 0, 0);
    native_edge_snapshot(&frame);
    apply_frame(&frame, 232);
    CHECK(controls[0].keyflags == 0 && controls[0].newkeyflags == 0);
    CHECK(controls[0].releasedkeyflags == 0 && controls[0].cancelledkeyflags == FLAG_ATTACK3);
    input_frame_free(&frame);
    input_cleanup();
}

static void native_edge_modified_key(Uint32 type, SDL_Scancode code, Uint16 modifiers)
{
    SDL_Event event = {0};
    event.type = type;
    event.key.keysym.scancode = code;
    event.key.keysym.mod = modifiers;
    keyboard[code] = type == SDL_KEYDOWN;
    CHECK(SDL_PushEvent(&event) == 1);
}

static void native_edge_shortcut_contract(void)
{
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    CHECK(player_input_set_processing(&player_inputs[1], INPUT_PROCESS_ALL));
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 1));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_RETURN);
    control_setkey(&controls[1], FLAG_ATTACK, SDL_SCANCODE_RETURN);
    control_setkey(&default_control, FLAG_JUMP, SDL_SCANCODE_A);

    /* Player 0's native projection must see a later owner's shortcut result.
     * Suppressed configured Return also cannot hide a fallback A tap. */
    native_edge_modified_key(SDL_KEYDOWN, SDL_SCANCODE_RETURN, KMOD_LALT);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    key_event(SDL_KEYUP, SDL_SCANCODE_RETURN);
    input_update();
    CHECK(fullscreen_flips == 1 && normal_per_player[0] == 0);
    CHECK(!controls[0].keyflags && controls[0].newkeyflags == FLAG_JUMP);
    CHECK(controls[0].releasedkeyflags == FLAG_JUMP);
    CHECK(!controls[1].newkeyflags && !controls[1].releasedkeyflags);

    /* Plain Return lifetimes surrounding the shortcut remain admitted even
     * though they share the same scancode and final released snapshot. */
    key_event(SDL_KEYDOWN, SDL_SCANCODE_RETURN);
    key_event(SDL_KEYUP, SDL_SCANCODE_RETURN);
    native_edge_modified_key(SDL_KEYDOWN, SDL_SCANCODE_RETURN, KMOD_RALT);
    key_event(SDL_KEYUP, SDL_SCANCODE_RETURN);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_RETURN);
    key_event(SDL_KEYUP, SDL_SCANCODE_RETURN);
    input_update();
    CHECK(fullscreen_flips == 2);
    CHECK(!controls[0].keyflags && controls[0].newkeyflags == FLAG_ATTACK);
    CHECK(controls[0].releasedkeyflags == FLAG_ATTACK);
    CHECK(controls[1].newkeyflags == FLAG_ATTACK && controls[1].releasedkeyflags == FLAG_ATTACK);
    input_cleanup();
}

static void native_edge_validation_contract(void)
{
    s_input_frame frame;
    s_input_frame_event temporary;
    uint64_t queue_sequence;
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    native_edge_baseline(&frame);
    native_edge_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_A, 0);
    native_edge_event(&frame, INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_A, 0);
    native_edge_snapshot(&frame);
    temporary = frame.events[0];
    frame.events[0] = frame.events[1];
    frame.events[1] = temporary;
    CHECK(input_frame_valid(&frame));
    queue_sequence = player_inputs[0].next_queued_sequence;
    CHECK(!control_apply_input(pointers, MAX_PLAYERS, &frame, 240));
    CHECK(!early_count && !normal_count && !player_inputs[0].event_count);
    CHECK(player_inputs[0].next_queued_sequence == queue_sequence);
    temporary = frame.events[0];
    frame.events[0] = frame.events[1];
    frame.events[1] = temporary;
    apply_frame(&frame, 240);
    CHECK(controls[0].newkeyflags == FLAG_ATTACK && controls[0].releasedkeyflags == FLAG_ATTACK);
    input_frame_free(&frame);
    input_cleanup();
}

static void native_edge_legacy_contract(void)
{
    s_input_frame frame;
    s_player_input_event event = {0};
    input_frame_init(&frame);
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    native_edge_frame_reset(&frame);
    event.type = INPUT_EVENT_KEY_PRESS;
    event.code = SDL_SCANCODE_A;
    CHECK(input_frame_append(&frame, 0, &event));
    event.type = INPUT_EVENT_KEY_RELEASE;
    CHECK(input_frame_append(&frame, 0, &event));
    apply_frame(&frame, 250);
    CHECK(normal_count == 2 && !frame.observation_count);
    CHECK(!controls[0].keyflags && !controls[0].newkeyflags && !controls[0].releasedkeyflags);
    native_edge_frame_reset(&frame);
    frame.devices.keyboard[SDL_SCANCODE_A] = 1;
    apply_frame(&frame, 251);
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == FLAG_ATTACK);
    native_edge_frame_reset(&frame);
    apply_frame(&frame, 252);
    CHECK(!controls[0].keyflags && !controls[0].newkeyflags && controls[0].releasedkeyflags == FLAG_ATTACK);
    input_frame_free(&frame);
    input_cleanup();
}

/* Damon V. Caskey - 2026-11-30
 * Safe admission commits the preview baseline as well as native held state.
 * Loading must not reinterpret a hook's completed processing change as a new
 * enable operation and block the fresh shared key admitted by that hook. */
static void native_edge_preview_contract(void)
{
    unsigned callbacks;
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    CHECK(player_input_set_processing(&player_inputs[1],
        INPUT_PROCESS_ALL & ~INPUT_PROCESS_KEYBOARD_BINDINGS));
    control_set_input_callbacks(native_edge_early, native_edge_normal, NULL);
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[1], FLAG_JUMP, SDL_SCANCODE_A);
    input_update();

    native_edge_test_mode = NATIVE_EDGE_ENABLE_SHARED_KEYBOARD;
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    input_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == FLAG_ATTACK);
    CHECK(controls[1].keyflags == FLAG_JUMP && controls[1].newkeyflags == FLAG_JUMP);
    CHECK(controls[1].releasedkeyflags == 0 && controls[1].cancelledkeyflags == 0);
    CHECK(player_inputs[1].processing & INPUT_PROCESS_KEYBOARD_BINDINGS);
    CHECK(normal_per_player[1] == 0);

    callbacks = early_count;
    fixture_update();
    CHECK(early_count == callbacks);
    CHECK(controls[1].keyflags == FLAG_JUMP && controls[1].newkeyflags == 0);
    CHECK(controls[1].releasedkeyflags == 0 && controls[1].cancelledkeyflags == 0);
    input_update();
    CHECK(controls[1].keyflags == FLAG_JUMP && controls[1].newkeyflags == 0);
    CHECK(controls[1].releasedkeyflags == 0 && controls[1].cancelledkeyflags == 0);
    CHECK(player_input_keyboard_allowed(&player_inputs[1], SDL_SCANCODE_A));

    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    input_update();
    CHECK(controls[1].keyflags == 0 && controls[1].newkeyflags == 0);
    CHECK(controls[1].releasedkeyflags == FLAG_JUMP && controls[1].cancelledkeyflags == 0);
    input_cleanup();
}

/* Damon V. Caskey - 2026-11-30
 * Reusing a player's address inside a hook ends the old admission lifetime.
 * Existing holds and later captured routes cannot reach the replacement. */
static void native_edge_lifecycle_contract(void)
{
    s_input_frame frame;
    s_input_observation shortcut = {0};
    size_t origin;
    unsigned callbacks, flips;
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    control_set_input_callbacks(native_edge_early, native_edge_normal, NULL);
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[0], FLAG_JUMP, JOY_LIST_FIRST + 1);
    control_setkey(&controls[0], FLAG_ATTACK2, SDL_SCANCODE_B);
    native_edge_baseline(&frame);
    native_edge_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_A, 0);
    native_edge_event(&frame, INPUT_EVENT_CONTROLLER_PRESS, INPUT_DEVICE_CONTROLLER, 0, 0, 0);
    frame.devices.keyboard[SDL_SCANCODE_A] = 1;
    frame.devices.controllers[0] = UINT64_C(1);
    native_edge_snapshot(&frame);
    apply_frame(&frame, 260);
    CHECK(controls[0].keyflags == (FLAG_ATTACK | FLAG_JUMP));
    CHECK(controls[0].newkeyflags == (FLAG_ATTACK | FLAG_JUMP));
    callbacks = normal_count;

    native_edge_frame_reset(&frame);
    native_edge_test_mode = NATIVE_EDGE_REINITIALIZE;
    native_edge_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_X, 0);
    native_edge_event(&frame, INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_A, 0);
    native_edge_event(&frame, INPUT_EVENT_CONTROLLER_RELEASE, INPUT_DEVICE_CONTROLLER, 0, 0, 0);
    native_edge_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_B, 0);
    native_edge_event(&frame, INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_B, 0);
    native_edge_event(&frame, INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_X, 0);
    native_edge_snapshot(&frame);
    apply_frame(&frame, 261);
    CHECK(normal_count == callbacks);
    CHECK(controls[0].keyflags == 0 && controls[0].newkeyflags == 0);
    CHECK(controls[0].releasedkeyflags == 0);
    CHECK(controls[0].cancelledkeyflags == (FLAG_ATTACK | FLAG_JUMP));
    CHECK(player_inputs[0].initialized && !player_inputs[0].dispatching);
    CHECK(player_inputs[0].event_count == 0 && !player_inputs[0].keys[SDL_SCANCODE_B].raw);

    /* The host shortcut wrapper is part of the old delivery too. It must
     * stop before applying Alt+Return after the external hook reinitializes. */
    native_edge_frame_reset(&frame);
    native_edge_test_mode = NATIVE_EDGE_REINITIALIZE;
    shortcut.type = INPUT_OBSERVATION_EVENT;
    shortcut.focused = 1;
    shortcut.ticks = 101;
    shortcut.data.event.type = INPUT_EVENT_KEY_PRESS;
    shortcut.data.event.device = INPUT_DEVICE_KEYBOARD;
    shortcut.data.event.code = SDL_SCANCODE_RETURN;
    shortcut.data.event.modifiers = KMOD_LALT;
    CHECK(input_frame_append_observation(&frame, &shortcut, &origin));
    CHECK(input_frame_append_linked(&frame, 0,
        &frame.observations[origin].data.event, origin));
    native_edge_event(&frame, INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_RETURN, 0);
    native_edge_snapshot(&frame);
    flips = fullscreen_flips;
    apply_frame(&frame, 262);
    CHECK(fullscreen_flips == flips && normal_count == callbacks);
    CHECK(controls[0].keyflags == 0 && controls[0].newkeyflags == 0);
    input_frame_free(&frame);
    input_cleanup();
}

/* Damon V. Caskey - 2026-11-30
 * Regain snapshots can reveal keys already held outside the window without
 * any key event. Those baselines stay blocked while a real post-regain press
 * in the same poll remains eligible for native controls. */
static void native_edge_focus_contract(void)
{
    SDL_Event focus = {0};
    SDL_Event repeat = {0};
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[0], FLAG_JUMP, SDL_SCANCODE_B);
    control_setkey(&controls[0], FLAG_SPECIAL, SDL_SCANCODE_C);
    control_setkey(&controls[1], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[1], FLAG_JUMP, SDL_SCANCODE_B);
    control_setkey(&controls[1], FLAG_SPECIAL, SDL_SCANCODE_C);
    input_update();

    focus.type = SDL_WINDOWEVENT;
    focus.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
    CHECK(SDL_PushEvent(&focus) == 1);
    input_update();
    keyboard[SDL_SCANCODE_A] = 1;
    focus.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
    CHECK(SDL_PushEvent(&focus) == 1);
    repeat.type = SDL_KEYDOWN;
    repeat.key.keysym.scancode = SDL_SCANCODE_C;
    repeat.key.repeat = 1;
    keyboard[SDL_SCANCODE_C] = 1;
    CHECK(SDL_PushEvent(&repeat) == 1);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
    input_update();
    CHECK(controls[0].keyflags == FLAG_JUMP && controls[0].newkeyflags == FLAG_JUMP);
    CHECK(controls[0].releasedkeyflags == 0 && controls[1].keyflags == FLAG_JUMP);
    CHECK(controls[1].newkeyflags == FLAG_JUMP && controls[1].releasedkeyflags == 0);
    input_update();
    CHECK(controls[0].keyflags == FLAG_JUMP && controls[0].newkeyflags == 0);
    CHECK(controls[1].keyflags == FLAG_JUMP && controls[1].newkeyflags == 0);

    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    key_event(SDL_KEYUP, SDL_SCANCODE_B);
    key_event(SDL_KEYUP, SDL_SCANCODE_C);
    input_update();
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    input_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == FLAG_ATTACK);
    CHECK(controls[1].keyflags == FLAG_ATTACK && controls[1].newkeyflags == FLAG_ATTACK);
    input_cleanup();
}

/* Damon V. Caskey - 2026-12-01
 * Exercise the production timeline boundary without a renderer or clock.
 * Captures can outnumber ticks; catch-up can outnumber captures. Neither
 * case may repeat source delivery or let a pending reset revive an old tap.
 */
static uint64_t input_tick_id, input_tick_context;

static void input_tick_setup(void)
{
    int player;
    input_setup();
    for(player = 0; player < MAX_PLAYERS; ++player)
        CHECK(control_input_set_processing(player, INPUT_PROCESS_ALL));
    CHECK(control_set_tick_context(1));
    CHECK(control_tick_context_active());
}

static void input_tick_apply(uint64_t time)
{
    unsigned reads = keyboard_reads, polls = event_polls;
    unsigned joys = joystick_polls, ticks = tick_reads;
    CHECK(control_apply_tick_input(pointers, MAX_PLAYERS, time,
        &input_tick_id, &input_tick_context));
    CHECK(keyboard_reads == reads && event_polls == polls);
    CHECK(joystick_polls == joys && tick_reads == ticks);
    control_commit_tick_input();
}

static void input_tick_aggregate_contract(void)
{
    uint64_t first_id, context;
    s_input_frame saved = {0};
    size_t index;
    input_tick_setup();
    CHECK(control_input_set_text(0, 1));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[0], FLAG_JUMP, SDL_SCANCODE_B);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    text_event("tick");
    mouse_motion_event(40, 50, 4, 5);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    CHECK(early_count == 0 && normal_count == 0 && controls[0].newkeyflags == 0);
    CHECK(input_frame_copy(&saved, &input_tick_timeline.pending.frame));
    CHECK(saved.event_count == 5);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_C); /* New host input waits for capture. */
    {
        unsigned reads = keyboard_reads, polls = event_polls, ticks = tick_reads;
        CHECK(control_apply_tick_input(pointers, MAX_PLAYERS, 400, &first_id, &context));
        CHECK(keyboard_reads == reads && event_polls == polls && tick_reads == ticks);
        CHECK(!control_apply_tick_input(pointers, MAX_PLAYERS, 401, NULL, NULL));
        CHECK(!control_capture_tick_input(pointers, MAX_PLAYERS));
        CHECK(normal_count == 5 && SDL_HasEvent(SDL_KEYDOWN));
        CHECK(input_tick_timeline.active.frame.event_count == saved.event_count);
        CHECK(memcmp(input_tick_timeline.active.frame.events, saved.events,
            saved.event_count * sizeof(*saved.events)) == 0);
        CHECK(memcmp(input_tick_timeline.active.frame.observations, saved.observations,
            saved.observation_count * sizeof(*saved.observations)) == 0);
        control_commit_tick_input();
    }
    CHECK(controls[0].keyflags == FLAG_JUMP);
    CHECK(controls[0].newkeyflags == (FLAG_ATTACK | FLAG_JUMP));
    CHECK(controls[0].releasedkeyflags == FLAG_ATTACK);
    CHECK(player_inputs[0].mouse_dx == 4 && player_inputs[0].mouse_dy == 5);
    for(index = 0; index < normal_count; ++index) CHECK(normal_events[index].time == 400);
    input_tick_apply(401);
    CHECK(input_tick_id == first_id + 1 && input_tick_context == context);
    CHECK(normal_count == 6 && normal_events[5].type == INPUT_EVENT_KEY_HOLD);
    CHECK(normal_events[5].code == SDL_SCANCODE_B && normal_events[5].time == 401);
    CHECK(controls[0].keyflags == FLAG_JUMP && !controls[0].newkeyflags && !controls[0].releasedkeyflags);
    CHECK(player_inputs[0].mouse_dx == 0 && player_inputs[0].mouse_dy == 0);
    CHECK(!player_inputs[0].keys[SDL_SCANCODE_A].pressed && !player_inputs[0].keys[SDL_SCANCODE_A].released);
    input_tick_apply(402);
    CHECK(normal_count == 7 && normal_events[6].ticks == normal_events[5].ticks);
    CHECK(normal_events[6].held_ticks == normal_events[5].held_ticks);
    CHECK(!player_inputs[0].keys[SDL_SCANCODE_C].raw);
    input_frame_free(&saved);
    input_cleanup();
}

static void input_tick_nested_contract(void)
{
    unsigned callbacks;
    input_tick_setup();
    attach(0, 1, 0);
    control_init(1);
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 1));
    control_setkey(&controls[1], FLAG_JUMP, SDL_SCANCODE_Y);
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_test_mode = 10;
    CHECK(control_apply_tick_input(pointers, MAX_PLAYERS, 410, NULL, NULL));
    CHECK(normal_per_player[0] == 1 && normal_per_player[1] == 0);
    CHECK(input_tick_timeline.future.frame.event_count == 1);
    CHECK(!player_inputs[1].keys[SDL_SCANCODE_Y].raw && controls[1].keyflags == 0);
    control_commit_tick_input();
    callbacks = normal_per_player[1];
    input_tick_apply(411);
    CHECK(normal_per_player[1] == callbacks && controls[1].keyflags == 0);
    CHECK(input_tick_timeline.future.frame.event_count == 1);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(412);
    CHECK(normal_per_player[1] == callbacks + 1);
    CHECK(controls[1].keyflags == FLAG_JUMP && controls[1].newkeyflags == FLAG_JUMP);
    input_cleanup();
}

static void input_tick_fences_contract(void)
{
    int player;
    input_tick_setup();
    for(player = 0; player < 2; ++player)
    {
        control_setkey(&controls[player], FLAG_ATTACK, SDL_SCANCODE_A);
        control_setkey(&controls[player], FLAG_JUMP, SDL_SCANCODE_B);
        control_setkey(&controls[player], FLAG_SPECIAL, SDL_SCANCODE_C);
    }
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_C);
    key_event(SDL_KEYUP, SDL_SCANCODE_C);
    fixture_update(); /* Unpublished loading input has its own fence. */
    control_reset_player_input(0, INPUT_DEVICE_KEYBOARD, -1);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
    key_event(SDL_KEYUP, SDL_SCANCODE_B);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(420);
    CHECK(normal_count == 2 && normal_events[0].code == SDL_SCANCODE_B);
    CHECK(controls[0].newkeyflags == FLAG_JUMP && controls[0].releasedkeyflags == FLAG_JUMP);
    CHECK(controls[1].newkeyflags == (FLAG_ATTACK | FLAG_JUMP | FLAG_SPECIAL));
    CHECK(controls[1].releasedkeyflags == controls[1].newkeyflags);
    CHECK(controls[0].cancelledkeyflags == (FLAG_ATTACK | FLAG_SPECIAL));

    /* Policy fences retain creator routes while ending old native taps. */
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    CHECK(control_input_set_processing(0, INPUT_PROCESS_ALL & ~INPUT_PROCESS_GAME));
    CHECK(control_input_set_processing(0, INPUT_PROCESS_ALL));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
    key_event(SDL_KEYUP, SDL_SCANCODE_B);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(421);
    CHECK(normal_count == 6);
    CHECK(normal_events[2].code == SDL_SCANCODE_A && normal_events[4].code == SDL_SCANCODE_B);
    CHECK(controls[0].newkeyflags == FLAG_JUMP && controls[0].releasedkeyflags == FLAG_JUMP);
    CHECK(controls[1].newkeyflags == (FLAG_ATTACK | FLAG_JUMP));

    /* Held-at-fence state cannot reappear, but release then press can. */
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    control_reset_player_input(0, INPUT_DEVICE_KEYBOARD, -1);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(422);
    CHECK(controls[0].newkeyflags == FLAG_ATTACK && controls[0].releasedkeyflags == FLAG_ATTACK);
    CHECK(!(controls[0].cancelledkeyflags & FLAG_ATTACK));
    CHECK(controls[0].keyflags == 0 && normal_count == 8);
    input_cleanup();
}

static void input_tick_processing_contract(void)
{
    input_tick_setup();
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    CHECK(control_input_set_processing(0, INPUT_PROCESS_ALL & ~INPUT_PROCESS_GAME));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_test_mode = 13;
    input_tick_apply(430);
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == FLAG_ATTACK);
    input_tick_apply(431);
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == 0);
    CHECK(!player_inputs[0].keys[SDL_SCANCODE_A].game_blocked);
    input_cleanup();
}

/* A policy edit in a hook still cancels older observations collected by an
 * earlier nested poll. The currently self-enabled press keeps its admitted
 * physical lifetime only while that lifetime remains continuously held. */
static void input_tick_nested_policy_contract(void)
{
    int player;
    input_tick_setup();
    for(player = 0; player < 2; ++player)
    {
        control_setkey(&controls[player], FLAG_ATTACK, SDL_SCANCODE_A);
        control_setkey(&controls[player], FLAG_JUMP, SDL_SCANCODE_B);
        control_setkey(&controls[player], FLAG_SPECIAL, SDL_SCANCODE_Y);
    }
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_test_mode = 14;
    CHECK(control_apply_tick_input(pointers, MAX_PLAYERS, 434, NULL, NULL));
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == FLAG_ATTACK);
    control_commit_tick_input();
    input_tick_apply(435);
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == 0);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(436);
    CHECK(controls[0].newkeyflags == FLAG_JUMP && controls[0].releasedkeyflags == FLAG_JUMP);
    CHECK(controls[0].keyflags == FLAG_ATTACK && !player_inputs[0].keys[SDL_SCANCODE_A].game_blocked);
    CHECK(controls[0].cancelledkeyflags == FLAG_SPECIAL);
    CHECK(controls[1].newkeyflags == (FLAG_SPECIAL | FLAG_JUMP));
    CHECK(controls[1].releasedkeyflags == (FLAG_SPECIAL | FLAG_JUMP));
    CHECK(controls[1].keyflags == FLAG_ATTACK);
    controls[0].cancelledkeyflags = 0; /* Engine consumes this after admission. */

    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(437);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_test_mode = 15;
    CHECK(control_apply_tick_input(pointers, MAX_PLAYERS, 438, NULL, NULL));
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == FLAG_ATTACK);
    control_commit_tick_input();
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(439);
    CHECK(controls[0].keyflags == 0 && controls[0].newkeyflags == FLAG_JUMP);
    CHECK(controls[0].releasedkeyflags == FLAG_JUMP && controls[0].cancelledkeyflags == FLAG_ATTACK);
    CHECK(player_inputs[0].keys[SDL_SCANCODE_A].game_blocked);
    CHECK(controls[1].keyflags == FLAG_ATTACK && controls[1].newkeyflags == (FLAG_ATTACK | FLAG_JUMP));

    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(440);
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == FLAG_ATTACK);
    CHECK(!player_inputs[0].keys[SDL_SCANCODE_A].game_blocked);
    input_cleanup();
}

static void input_tick_context_contract(void)
{
    uint64_t tick, context;
    s_input_frame saved = {0};
    input_setup();
    CHECK(control_input_set_processing(0, INPUT_PROCESS_ALL));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[0], FLAG_JUMP, SDL_SCANCODE_B);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    input_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK);
    CHECK(control_set_tick_context(1));
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(440);
    tick = input_tick_id;
    context = input_tick_context;
    CHECK(controls[0].keyflags == 0 && controls[0].newkeyflags == 0);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(441);
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == FLAG_ATTACK);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
    key_event(SDL_KEYUP, SDL_SCANCODE_B);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    CHECK(control_set_tick_context(0));
    CHECK(!control_tick_context_active());
    input_update();
    CHECK(controls[0].keyflags == 0 && controls[0].newkeyflags == 0);
    CHECK(control_set_tick_context(1));
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(0); /* World time can restart; forward IDs cannot. */
    CHECK(input_tick_id > tick && input_tick_context > context);
    CHECK(controls[0].keyflags == 0 && controls[0].newkeyflags == 0);

    key_event(SDL_KEYDOWN, SDL_SCANCODE_X);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
    key_event(SDL_KEYUP, SDL_SCANCODE_B);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    CHECK(input_frame_copy(&saved, &input_tick_timeline.pending.frame));
    input_test_mode = 12;
    CHECK(control_apply_tick_input(pointers, MAX_PLAYERS, 1, NULL, NULL));
    CHECK(!control_tick_context_active() && controls[0].newkeyflags == 0);
    CHECK(input_tick_timeline.active.frame.event_count == saved.event_count);
    CHECK(memcmp(input_tick_timeline.active.frame.events, saved.events,
        saved.event_count * sizeof(*saved.events)) == 0);
    control_commit_tick_input();
    CHECK(!control_tick_context_active());
    key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
    key_event(SDL_KEYUP, SDL_SCANCODE_B);
    input_update();
    CHECK(controls[0].newkeyflags == FLAG_JUMP && controls[0].releasedkeyflags == FLAG_JUMP);
    input_frame_free(&saved);
    input_cleanup();
}

static void input_tick_focus_contract(void)
{
    SDL_Event focus = {0};
    input_tick_setup();
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[0], FLAG_JUMP, SDL_SCANCODE_B);
    control_setkey(&controls[1], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[1], FLAG_JUMP, SDL_SCANCODE_B);
    focus.type = SDL_WINDOWEVENT;
    focus.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
    CHECK(SDL_PushEvent(&focus) == 1);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    keyboard[SDL_SCANCODE_A] = 1;
    focus.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
    CHECK(SDL_PushEvent(&focus) == 1);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(450);
    CHECK(controls[0].keyflags == FLAG_JUMP && controls[1].keyflags == FLAG_JUMP);
    CHECK(controls[0].newkeyflags == FLAG_JUMP && controls[1].newkeyflags == FLAG_JUMP);
    input_tick_apply(451);
    CHECK(controls[0].keyflags == FLAG_JUMP && controls[1].keyflags == FLAG_JUMP);
    CHECK(controls[0].newkeyflags == 0 && controls[1].newkeyflags == 0);
    CHECK(!input_tick_timeline.baseline.focus_regained);
    input_cleanup();
}

static void input_tick_supplied_contract(void)
{
    s_input_frame frame, saved = {0};
    s_input_tick_fence fence = {0};
    s_input_tick_view view = {0};
    unsigned reads, polls, before;
    input_setup();
    CHECK(control_input_set_processing(0, INPUT_PROCESS_ALL));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[0], FLAG_JUMP, SDL_SCANCODE_B);
    control_setkey(&controls[1], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[1], FLAG_JUMP, SDL_SCANCODE_B);
    native_edge_baseline(&frame);
    native_edge_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_A, 0);
    native_edge_event(&frame, INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_A, 0);
    fence.observation_offset = frame.observation_count;
    fence.player_index = 0;
    fence.native_sources = INPUT_NATIVE_SOURCE_KEYBOARD;
    native_edge_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_B, 0);
    native_edge_event(&frame, INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_B, 0);
    native_edge_snapshot(&frame);
    view.frame = &frame;
    view.fences = &fence;
    view.fence_count = 1;
    view.world_time = 460;
    view.tick_id = 99;
    view.context_id = 7;
    CHECK(input_frame_copy(&saved, &frame));
    reads = keyboard_reads;
    polls = event_polls;
    CHECK(control_apply_input_tick(pointers, MAX_PLAYERS, &view));
    CHECK(keyboard_reads == reads && event_polls == polls);
    CHECK(normal_count == 4 && normal_events[0].time == 460);
    CHECK(controls[0].newkeyflags == FLAG_JUMP && controls[0].releasedkeyflags == FLAG_JUMP);
    CHECK(controls[1].newkeyflags == (FLAG_ATTACK | FLAG_JUMP));
    CHECK(memcmp(saved.events, frame.events, frame.event_count * sizeof(*frame.events)) == 0);
    CHECK(memcmp(saved.observations, frame.observations,
        frame.observation_count * sizeof(*frame.observations)) == 0);
    CHECK(fence.observation_offset == 2 && view.tick_id == 99 && view.context_id == 7);
    before = normal_count;
    fence.observation_offset = frame.observation_count + 1;
    CHECK(!control_apply_input_tick(pointers, MAX_PLAYERS, &view));
    fence.observation_offset = 2;
    fence.player_index = MAX_PLAYERS;
    CHECK(!control_apply_input_tick(pointers, MAX_PLAYERS, &view));
    CHECK(normal_count == before && keyboard_reads == reads && event_polls == polls);
    fence.player_index = 0;
    CHECK(player_input_enqueue(&player_inputs[0], &frame.events[0].event));
    {
        uint64_t sequence = player_inputs[0].next_queued_sequence;
        CHECK(!control_apply_input_tick(pointers, MAX_PLAYERS, &view));
        CHECK(player_inputs[0].event_count == 1 && player_inputs[0].next_queued_sequence == sequence);
        CHECK(normal_count == before && keyboard_reads == reads && event_polls == polls);
    }
    /* An ordinary focus cancellation coincident with a future-history fence
     * must still cancel the baseline hold, never report a genuine release. */
    player_input_reset(&player_inputs[0]);
    native_edge_frame_reset(&frame);
    native_edge_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_A, 0);
    frame.devices.keyboard[SDL_SCANCODE_A] = 1;
    native_edge_snapshot(&frame);
    apply_frame(&frame, 461);
    CHECK(controls[0].keyflags == FLAG_ATTACK);
    frame.event_count = frame.observation_count = 0;
    frame.devices.focused = 0;
    fence.observation_offset = 0;
    fence.preserve_baseline = 1;
    view.world_time = 462;
    CHECK(control_apply_input_tick(pointers, MAX_PLAYERS, &view));
    CHECK(controls[0].keyflags == 0 && controls[0].newkeyflags == 0);
    CHECK(controls[0].releasedkeyflags == 0 && controls[0].cancelledkeyflags == FLAG_ATTACK);
    input_frame_free(&saved);
    input_frame_free(&frame);
    input_cleanup();
}

static void input_tick_controller_contract(void)
{
    input_tick_setup();
    attach(0, 1, 0);
    control_init(1);
    control_setkey(&controls[0], FLAG_ATTACK, JOY_LIST_FIRST + 1);
    control_setkey(&controls[1], FLAG_JUMP, JOY_LIST_FIRST + 1);
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 0) == 0);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(470);
    CHECK(controls[0].newkeyflags == FLAG_ATTACK && controls[0].releasedkeyflags == FLAG_ATTACK);
    CHECK(controls[1].newkeyflags == FLAG_JUMP && controls[1].releasedkeyflags == FLAG_JUMP);
    CHECK(normal_per_player[0] == 2 && normal_per_player[1] == 2);
    input_tick_apply(471);
    CHECK(normal_count == 4 && controls[0].newkeyflags == 0 && controls[1].newkeyflags == 0);
    input_cleanup();
}

static void input_tick_shortcut_contract(void)
{
    input_tick_setup();
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_RETURN);
    native_edge_modified_key(SDL_KEYDOWN, SDL_SCANCODE_RETURN, KMOD_LALT);
    key_event(SDL_KEYUP, SDL_SCANCODE_RETURN);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    CHECK(fullscreen_flips == 0);
    input_tick_apply(480);
    CHECK(fullscreen_flips == 1 && controls[0].newkeyflags == 0);
    input_tick_apply(481);
    CHECK(fullscreen_flips == 1 && controls[0].releasedkeyflags == 0);
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, -1));
    native_edge_modified_key(SDL_KEYDOWN, SDL_SCANCODE_RETURN, KMOD_RALT);
    key_event(SDL_KEYUP, SDL_SCANCODE_RETURN);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    CHECK(fullscreen_flips == 2); /* Unowned host handling remains immediate. */
    input_tick_apply(482);
    CHECK(fullscreen_flips == 2 && controls[0].newkeyflags == 0);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_RETURN);
    key_event(SDL_KEYUP, SDL_SCANCODE_RETURN);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(483);
    CHECK(fullscreen_flips == 2 && controls[0].newkeyflags == FLAG_ATTACK);
    CHECK(controls[0].releasedkeyflags == FLAG_ATTACK);
    input_cleanup();
}

/* Damon V. Caskey - 2026-12-01
 * Record the assigned source before hooks, then replay from its controlled
 * input baseline while unrelated host input remains pending. Native masks
 * and complete callback values must match; no platform read belongs to replay.
 */
typedef struct s_recording_native_result
{
    uint64_t held, pressed, released, cancelled;
} s_recording_native_result;

static void recording_native_result(s_recording_native_result *result, int compare)
{
    int player;
    for(player = 0; player < MAX_PLAYERS; ++player)
    {
        s_recording_native_result current = {
            controls[player].keyflags, controls[player].newkeyflags,
            controls[player].releasedkeyflags, controls[player].cancelledkeyflags
        };
        if(compare) CHECK(memcmp(&result[player], &current, sizeof(current)) == 0);
        else result[player] = current;
        controls[player].cancelledkeyflags = 0; /* Engine consumes cancellation at admission. */
    }
}

static void recording_reset_delivery(void)
{
    early_count = normal_count = 0;
    memset(normal_per_player, 0, sizeof(normal_per_player));
    memset(normal_events, 0, sizeof(normal_events));
}

static void recording_setup(void)
{
    int player;
    input_setup();
    for(player = 0; player < MAX_PLAYERS; ++player)
        CHECK(control_input_set_processing(player, INPUT_PROCESS_ALL));
}

static void input_recording_roundtrip_contract(void)
{
    s_input_recording recording = {0}, stored = {0}, copy = {0};
    s_recording_native_result expected[2][MAX_PLAYERS];
    s_player_input_event delivered[256];
    s_input_tick_view foreign = {0};
    unsigned delivered_count, reads, polls, joys, ticks;
    uint64_t first_id, context, replay_id, replay_context;
    SDL_Event focus = {0};
    FILE *recording_file;
    recording_setup();
    input_recording_init(&recording);
    input_recording_init(&stored);
    input_recording_init(&copy);
    CHECK(control_input_set_text(0, 1));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[1], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[0], FLAG_JUMP, SDL_SCANCODE_B);
    control_setkey(&default_control, FLAG_SPECIAL, SDL_SCANCODE_C);
    CHECK(control_reset_live_input_context(pointers, MAX_PLAYERS, 500, 0));
    reads = keyboard_reads; polls = event_polls; ticks = tick_reads;
    CHECK(control_start_input_recording(&recording, pointers, MAX_PLAYERS));
    CHECK(keyboard_reads == reads && event_polls == polls && tick_reads == ticks);
    CHECK(recording.record_count == 0 && !recording.staged_valid);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    text_event("owned \xc3\xa9");
    mouse_motion_event(70, 90, 3, 4);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    CHECK(!recording.record_count && !normal_count);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 500, &first_id, &context) == INPUT_REPLAY_READY);
    CHECK(recording.staged_valid && !recording.record_count);
    CHECK(recording.staged.packet.frame.events != input_assigned_view.frame->events);
    CHECK(recording.staged.packet.frame.observations != input_assigned_view.frame->observations);
    CHECK(controls[0].newkeyflags == (FLAG_ATTACK | FLAG_JUMP));
    CHECK(controls[0].releasedkeyflags == FLAG_ATTACK && controls[0].keyflags == FLAG_JUMP);
    recording_native_result(expected[0], 0);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 501));
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 501, NULL, NULL) == INPUT_REPLAY_READY);
    CHECK(normal_events[normal_count - 1].type == INPUT_EVENT_KEY_HOLD);
    recording_native_result(expected[1], 0);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 502));
    CHECK(control_stop_input_recording());
    CHECK(recording.state == INPUT_RECORDING_STOPPED && recording.record_count == 2);
    CHECK(recording.records[0].packet.frame.event_count == 5);
    CHECK(recording.records[1].packet.frame.event_count == 0);
    delivered_count = normal_count;
    memcpy(delivered, normal_events, sizeof(delivered));

    /* Damon V. Caskey - 2026-12-01
     * Exercise the portable container through the real admission path. The
     * original owner is gone before loading, so replay cannot borrow its
     * source storage or quietly bypass the serialized representation. */
    reads = keyboard_reads; polls = event_polls; ticks = tick_reads;
    recording_file = tmpfile();
    CHECK(recording_file != NULL);
    CHECK(input_recording_file_write(recording_file, &recording) == INPUT_RECORDING_FILE_OK);
    input_recording_free(&recording);
    CHECK(fseek(recording_file, 0, SEEK_SET) == 0);
    CHECK(input_recording_file_read(recording_file, &stored) == INPUT_RECORDING_FILE_OK);
    CHECK(fclose(recording_file) == 0);
    CHECK(stored.state == INPUT_RECORDING_STOPPED && stored.record_count == 2);
    CHECK(stored.records[0].packet.frame.event_count == 5);
    CHECK(stored.records[1].packet.frame.event_count == 0);
    CHECK(keyboard_reads == reads && event_polls == polls && tick_reads == ticks);
    CHECK(normal_count == delivered_count);

    /* Dirty local state/configuration cannot become the replay baseline. */
    key_event(SDL_KEYUP, SDL_SCANCODE_B);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_C);
    focus.type = SDL_WINDOWEVENT;
    focus.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
    CHECK(SDL_PushEvent(&focus) == 1);
    fixture_update();
    CHECK(!input_observed_devices.focused);
    control_setkey(&controls[0], FLAG_JUMP, SDL_SCANCODE_Z);
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 1));
    recording_reset_delivery();
    reads = keyboard_reads; polls = event_polls; joys = joystick_polls; ticks = tick_reads;
    CHECK(control_start_input_playback(&stored, pointers, MAX_PLAYERS, 500));
    CHECK(control_input_playback_active() && control_input_get_owner(INPUT_DEVICE_KEYBOARD) == 0);
    CHECK(controls[0].settings[flag_to_index(FLAG_JUMP)] == SDL_SCANCODE_B);
    CHECK(input_safe_devices.focused && !input_safe_devices.keyboard[SDL_SCANCODE_C]);
    CHECK(control_start_input_recording(&copy, pointers, MAX_PLAYERS));
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 500, &replay_id, &replay_context) == INPUT_REPLAY_READY);
    CHECK(replay_id == first_id && replay_context == context);
    recording_native_result(expected[0], 1);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 501));
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 501, NULL, NULL) == INPUT_REPLAY_READY);
    recording_native_result(expected[1], 1);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 502));
    CHECK(control_stop_input_recording());
    CHECK(copy.record_count == stored.record_count && copy.state == INPUT_RECORDING_STOPPED);
    CHECK(copy.records[0].packet.frame.events != stored.records[0].packet.frame.events);
    CHECK(normal_count == delivered_count && memcmp(delivered, normal_events,
        delivered_count * sizeof(*delivered)) == 0);

    foreign.frame = &stored.records[0].packet.frame;
    foreign.world_time = 500;
    CHECK(!control_apply_input(pointers, MAX_PLAYERS, foreign.frame, 500));
    CHECK(!control_apply_input_tick(pointers, MAX_PLAYERS, &foreign));
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_EOF);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 502, NULL, NULL) == INPUT_REPLAY_EOF);
    fixture_update();
    input_update();
    CHECK(keyboard_reads == reads && event_polls == polls && joystick_polls == joys && tick_reads == ticks);
    CHECK(normal_count == delivered_count && controls[0].keyflags == FLAG_JUMP);
    CHECK(control_input_playback_active());
    CHECK(control_stop_input_playback());
    CHECK(!control_input_playback_active() && !controls[0].keyflags);
    input_cleanup();
    input_recording_free(&copy);
    input_recording_free(&stored);
}

static void input_recording_fences_contract(void)
{
    s_input_recording recording = {0};
    s_recording_native_result expected[3][MAX_PLAYERS];
    s_player_input_event delivered[256];
    unsigned delivered_count, reads, polls, joys, ticks;
    int player, iteration;
    recording_setup();
    input_recording_init(&recording);
    for(player = 0; player < 2; ++player)
    {
        control_setkey(&controls[player], FLAG_ATTACK, SDL_SCANCODE_A);
        control_setkey(&controls[player], FLAG_JUMP, SDL_SCANCODE_B);
        control_setkey(&controls[player], FLAG_SPECIAL, SDL_SCANCODE_Y);
    }
    CHECK(control_reset_live_input_context(pointers, MAX_PLAYERS, 600, 0));
    CHECK(control_start_input_recording(&recording, pointers, MAX_PLAYERS));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    input_test_mode = 14;
    for(iteration = 0; iteration < 3; ++iteration)
    {
        if(iteration == 2)
            CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
        CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 600 + iteration, NULL, NULL) == INPUT_REPLAY_READY);
        recording_native_result(expected[iteration], 0);
        CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 601 + iteration));
    }
    CHECK(expected[2][0].held == FLAG_ATTACK && expected[2][0].pressed == FLAG_JUMP);
    CHECK(expected[2][0].cancelled == FLAG_SPECIAL);
    CHECK(expected[2][1].pressed == (FLAG_SPECIAL | FLAG_JUMP));
    CHECK(control_stop_input_recording());
    CHECK(recording.records[2].packet.fence_count == 2);
    CHECK(recording.records[2].packet.fences[0].preserve_baseline == 1);
    delivered_count = normal_count;
    memcpy(delivered, normal_events, sizeof(delivered));
    recording_reset_delivery();
    memset(keyboard, 1, sizeof(keyboard));
    reads = keyboard_reads; polls = event_polls; joys = joystick_polls; ticks = tick_reads;
    CHECK(control_start_input_playback(&recording, pointers, MAX_PLAYERS, 600));
    input_test_mode = 14; /* Same hooks attempt the same nested loading polls. */
    for(iteration = 0; iteration < 3; ++iteration)
    {
        CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
        CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 600 + iteration, NULL, NULL) == INPUT_REPLAY_READY);
        recording_native_result(expected[iteration], 1);
        CHECK(!input_tick_timeline.future.frame.event_count &&
              !input_tick_timeline.future.frame.observation_count && !input_tick_timeline.future.fence_count);
        CHECK(!input_tick_timeline.pending.frame.observation_count && !input_tick_timeline.pending.fence_count);
        CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 601 + iteration));
    }
    CHECK(normal_count == delivered_count && memcmp(delivered, normal_events,
        delivered_count * sizeof(*delivered)) == 0);
    CHECK(keyboard_reads == reads && event_polls == polls && joystick_polls == joys && tick_reads == ticks);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_EOF);
    CHECK(control_stop_input_playback());
    input_cleanup();
    input_recording_free(&recording);
}

static int recording_mode_results[4], recording_mode_count;
static const s_input_recording *recording_callback_source;

static void recording_modes_hook(s_player_input *input, s_player_input_event *event, void *context)
{
    early_input(input, event, context);
    if(event->type != INPUT_EVENT_KEY_PRESS || event->code != SDL_SCANCODE_X) return;
    recording_mode_results[0] = control_input_set_text(0, 1);
    recording_mode_results[1] = control_input_set_cursor(0, 1);
    recording_mode_results[2] = control_input_set_mouse_mode(0, 1);
    recording_mode_results[3] = control_input_set_mouse_mode(0, 0);
    ++recording_mode_count;
}

static void recording_lifecycle_hook(s_player_input *input, s_player_input_event *event, void *context)
{
    early_input(input, event, context);
    if(event->type != INPUT_EVENT_KEY_PRESS) return;
    CHECK(!control_reset_live_input_context(pointers, MAX_PLAYERS, 700, 0));
    CHECK(!control_start_input_playback(recording_callback_source, pointers, MAX_PLAYERS, 700));
    CHECK(!control_stop_input_playback());
}

static void input_recording_modes_contract(void)
{
    s_input_recording recording = {0};
    s_input_frame empty = {0};
    s_input_tick_view view = {0};
    SDL_Event shortcut = {0};
    unsigned host_relative, host_text, host_cursor, flips, exits;
    int supported, expected[4];
    recording_setup();
    input_recording_init(&recording);
    control_set_input_callbacks(recording_modes_hook, normal_input, NULL);
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_RETURN);
    relative_stub = 1;
    for(supported = 0; supported <= 1; ++supported)
    {
        relative_result = 0;
        CHECK(control_input_set_text(0, 0));
        CHECK(control_input_set_cursor(0, 0));
        CHECK(control_reset_live_input_context(pointers, MAX_PLAYERS, 650, supported));
        CHECK(control_start_input_recording(&recording, pointers, MAX_PLAYERS));
        shortcut.type = SDL_KEYDOWN;
        shortcut.key.keysym.scancode = SDL_SCANCODE_RETURN;
        shortcut.key.keysym.mod = KMOD_LALT;
        CHECK(SDL_PushEvent(&shortcut) == 1);
        key_event(SDL_KEYUP, SDL_SCANCODE_RETURN);
        key_event(SDL_KEYDOWN, SDL_SCANCODE_F10);
        key_event(SDL_KEYUP, SDL_SCANCODE_F10);
        key_event(SDL_KEYDOWN, SDL_SCANCODE_X);
        key_event(SDL_KEYUP, SDL_SCANCODE_X);
        flips = fullscreen_flips; exits = shutdowns;
        CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
        CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 650, NULL, NULL) == INPUT_REPLAY_READY);
        CHECK(fullscreen_flips == flips + 1 && shutdowns == exits + 1);
        CHECK(!controls[0].newkeyflags && !controls[0].releasedkeyflags);
        CHECK(recording_mode_results[0] && recording_mode_results[1] && recording_mode_results[3]);
        CHECK(recording_mode_results[2] == supported);
        memcpy(expected, recording_mode_results, sizeof(expected));
        CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 651));
        CHECK(control_stop_input_recording());
        CHECK(recording.state == INPUT_RECORDING_STOPPED);
        CHECK(fixture_relative_mode(SDL_TRUE) == 0); /* Host mode differs from descriptor. */
        flips = fullscreen_flips; exits = shutdowns;
        host_relative = relative_calls; host_text = text_calls; host_cursor = cursor_calls;
        relative_result = -1; /* Replay must not ask this changed host capability. */
        CHECK(control_start_input_playback(&recording, pointers, MAX_PLAYERS, 650));
        CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 650, NULL, NULL) == INPUT_REPLAY_READY);
        CHECK(memcmp(expected, recording_mode_results, sizeof(expected)) == 0);
        CHECK(fullscreen_flips == flips && shutdowns == exits);
        CHECK(relative_calls == host_relative && text_calls == host_text && cursor_calls == host_cursor);
        CHECK(!controls[0].newkeyflags && !controls[0].releasedkeyflags);
        CHECK(!input_tick_timeline.future.fence_count && !input_tick_timeline.pending.fence_count);
        CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 651));
        relative_result = 0;
        CHECK(control_stop_input_playback());
        CHECK(relative_enabled == SDL_FALSE && relative_calls == host_relative + 1);
    }
    CHECK(recording_mode_count == 4);
    CHECK(control_start_input_playback(&recording, pointers, MAX_PLAYERS, 650));
    relative_result = -1;
    CHECK(!control_stop_input_playback() && input_source_failed);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_X);
    {
        unsigned reads = keyboard_reads, polls = event_polls, callbacks = normal_count;
        empty.devices.focused = 1;
        view.frame = &empty;
        fixture_update();
        input_update();
        CHECK(!control_collect_input(pointers, MAX_PLAYERS, &empty));
        CHECK(!control_apply_input(pointers, MAX_PLAYERS, &empty, 660));
        CHECK(!control_apply_input_tick(pointers, MAX_PLAYERS, &view));
        CHECK(!control_set_tick_context(1));
        CHECK(keyboard_reads == reads && event_polls == polls && normal_count == callbacks);
    }
    CHECK(!control_reset_live_input_context(pointers, MAX_PLAYERS, 660, 1));
    CHECK(input_source_failed);
    relative_result = 0;
    control_setkey(&controls[0], FLAG_JUMP, SDL_SCANCODE_X);
    CHECK(control_reset_live_input_context(pointers, MAX_PLAYERS, 660, 1));
    key_event(SDL_KEYUP, SDL_SCANCODE_X);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_X);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 660, NULL, NULL) == INPUT_REPLAY_READY);
    CHECK(controls[0].newkeyflags == FLAG_JUMP);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 661));
    input_frame_free(&empty);
    relative_stub = 0;
    input_cleanup();
    input_recording_free(&recording);
}

static void input_recording_lifecycle_contract(void)
{
    s_input_recording recording = {0}, empty = {0};
    s_input_frame frame = {0};
    unsigned before, reads, polls;
    uint64_t next_sequence;
    recording_setup();
    input_recording_init(&recording);
    input_recording_init(&empty);
    CHECK(!control_start_input_recording(&recording, pointers, MAX_PLAYERS));
    CHECK(control_reset_live_input_context(pointers, MAX_PLAYERS, 700, 0));
    control_reset_player_input(0, INPUT_DEVICE_KEYBOARD, -1);
    CHECK(!control_start_input_recording(&recording, pointers, MAX_PLAYERS));
    CHECK(control_reset_live_input_context(pointers, MAX_PLAYERS, 700, 0));
    frame.devices.focused = 1;
    CHECK(control_apply_input(pointers, MAX_PLAYERS, &frame, 700));
    CHECK(!control_start_input_recording(&recording, pointers, MAX_PLAYERS));
    CHECK(control_reset_live_input_context(pointers, MAX_PLAYERS, 700, 0));
    CHECK(control_start_input_recording(&recording, pointers, MAX_PLAYERS));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_X);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    input_test_mode = 12;
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 700, NULL, NULL) == INPUT_REPLAY_READY);
    CHECK(!control_tick_context_active() && recording.staged_valid && recording.stop_requested);
    before = shutdowns;
    control_commit_tick_input();
    CHECK(shutdowns == before + 1 && recording.staged_valid && !recording.record_count);
    CHECK(control_finish_tick_input(INPUT_TICK_CONTEXT_RETIRED, 700));
    CHECK(recording.state == INPUT_RECORDING_STOPPED && recording.record_count == 1);
    CHECK(recording.records[0].completion.outcome == INPUT_TICK_CONTEXT_RETIRED);
    CHECK(!control_start_input_playback(&recording, pointers, MAX_PLAYERS, 701));
    recording_callback_source = &recording;
    control_set_input_callbacks(recording_lifecycle_hook, normal_input, NULL);
    reads = keyboard_reads; polls = event_polls;
    CHECK(control_start_input_playback(&recording, pointers, MAX_PLAYERS, 700));
    input_test_mode = 12;
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 700, NULL, NULL) == INPUT_REPLAY_READY);
    CHECK(control_finish_tick_input(INPUT_TICK_CONTEXT_RETIRED, 700));
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_EOF);
    CHECK(keyboard_reads == reads && event_polls == polls && control_input_playback_active());

    /* Wrong completion is terminal; it cannot advance or select live input. */
    CHECK(control_start_input_playback(&recording, pointers, MAX_PLAYERS, 700));
    input_test_mode = 12;
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 700, NULL, NULL) == INPUT_REPLAY_READY);
    CHECK(!control_finish_tick_input(INPUT_TICK_ADVANCED, 701));
    CHECK(input_replay.index == 0 && control_input_playback_active());
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_ERROR);
    CHECK(control_stop_input_playback());
    control_set_input_callbacks(early_input, normal_input, NULL);

    /* A failed passive observer leaves the original live admission intact. */
    key_event(SDL_KEYUP, SDL_SCANCODE_X);
    CHECK(control_reset_live_input_context(pointers, MAX_PLAYERS, 710, 0));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    CHECK(control_start_input_recording(&empty, pointers, MAX_PLAYERS));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    recording_capture_failure = 1;
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 710, NULL, NULL) == INPUT_REPLAY_READY);
    recording_capture_failure = 0;
    CHECK(empty.state == INPUT_RECORDING_FAILED && !input_recording);
    CHECK(controls[0].newkeyflags == FLAG_ATTACK && controls[0].releasedkeyflags == FLAG_ATTACK);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 711));
    CHECK(control_tick_context_active());
    CHECK(!control_start_input_playback(&empty, pointers, MAX_PLAYERS, 710));

    CHECK(control_reset_live_input_context(pointers, MAX_PLAYERS, 720, 0));
    CHECK(control_start_input_recording(&empty, pointers, MAX_PLAYERS));
    CHECK(control_stop_input_recording());
    CHECK(empty.state == INPUT_RECORDING_STOPPED && empty.record_count == 0);
    before = normal_count;
    reads = keyboard_reads; polls = event_polls;
    CHECK(control_start_input_playback(&empty, pointers, MAX_PLAYERS, 720));
    next_sequence = player_inputs[0].next_sequence;
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_EOF);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 720, NULL, NULL) == INPUT_REPLAY_EOF);
    CHECK(normal_count == before && player_inputs[0].next_sequence == next_sequence);
    CHECK(keyboard_reads == reads && event_polls == polls);
    CHECK(control_stop_input_playback());
    input_frame_free(&frame);
    input_cleanup();
    input_recording_free(&empty);
    input_recording_free(&recording);
}

static void input_recording_ownership_contract(void)
{
    s_input_recording recording = {0};
    s_recording_native_result expected[2][MAX_PLAYERS];
    s_player_input_event delivered[256];
    unsigned delivered_count;
    int iteration;
    recording_setup();
    input_recording_init(&recording);
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[1], FLAG_ATTACK, SDL_SCANCODE_A);
    CHECK(control_reset_live_input_context(pointers, MAX_PLAYERS, 750, 0));
    CHECK(control_start_input_recording(&recording, pointers, MAX_PLAYERS));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
    mouse_motion_event(40, 50, 4, 5);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    input_test_mode = 7;
    for(iteration = 0; iteration < 2; ++iteration)
    {
        CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 750 + iteration, NULL, NULL) == INPUT_REPLAY_READY);
        recording_native_result(expected[iteration], 0);
        CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 751 + iteration));
    }
    CHECK(control_input_get_owner(INPUT_DEVICE_KEYBOARD) == 1);
    CHECK(normal_count == 1 && normal_events[0].type == INPUT_EVENT_MOUSE_MOVE);
    CHECK(control_stop_input_recording());
    CHECK(recording.records[0].packet.frame.event_count == 3);
    CHECK(recording.records[0].packet.frame.events[0].event.handled == 0);
    CHECK(recording.records[1].packet.fence_count == 2);
    delivered_count = normal_count;
    memcpy(delivered, normal_events, sizeof(delivered));
    recording_reset_delivery();
    CHECK(control_start_input_playback(&recording, pointers, MAX_PLAYERS, 750));
    CHECK(control_input_get_owner(INPUT_DEVICE_KEYBOARD) == 0);
    input_test_mode = 7;
    for(iteration = 0; iteration < 2; ++iteration)
    {
        CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 750 + iteration, NULL, NULL) == INPUT_REPLAY_READY);
        recording_native_result(expected[iteration], 1);
        CHECK(!input_tick_timeline.future.fence_count && !input_tick_timeline.pending.fence_count);
        CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 751 + iteration));
    }
    CHECK(control_input_get_owner(INPUT_DEVICE_KEYBOARD) == 1);
    CHECK(normal_count == delivered_count && memcmp(delivered, normal_events,
        delivered_count * sizeof(*delivered)) == 0);
    CHECK(control_stop_input_playback());
    input_cleanup();
    input_recording_free(&recording);
}

static void recording_teardown_hook(s_player_input *input, s_player_input_event *event, void *context)
{
    int player;
    (void)input;
    (void)context;
    if(event->type != INPUT_EVENT_KEY_PRESS) return;
    for(player = 0; player < MAX_PLAYERS; ++player)
        control_set_player_input(player, NULL);
    CHECK(input_assigned_active && input_release_pending);
    CHECK(input_assigned_view.frame && input_assigned_view.frame->event_count == 2);
}

static void input_recording_teardown_contract(void)
{
    s_input_recording recording = {0};
    unsigned reads, polls;
    recording_setup();
    input_recording_init(&recording);
    CHECK(control_reset_live_input_context(pointers, MAX_PLAYERS, 780, 0));
    CHECK(control_start_input_recording(&recording, pointers, MAX_PLAYERS));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    control_set_input_callbacks(recording_teardown_hook, normal_input, NULL);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 780, NULL, NULL) == INPUT_REPLAY_READY);
    CHECK(recording.staged_valid && !normal_count && input_release_pending);
    CHECK(control_finish_tick_input(INPUT_TICK_CONTEXT_RETIRED, 780));
    CHECK(recording.state == INPUT_RECORDING_STOPPED && recording.record_count == 1);
    CHECK(!input_tick_timeline.initialized && !input_release_pending && !input_recording);
    input_cleanup();
    recording_setup();
    control_set_input_callbacks(recording_teardown_hook, normal_input, NULL);
    reads = keyboard_reads; polls = event_polls;
    CHECK(control_start_input_playback(&recording, pointers, MAX_PLAYERS, 780));
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 780, NULL, NULL) == INPUT_REPLAY_READY);
    CHECK(control_input_playback_active() && input_release_pending && !normal_count);
    CHECK(control_finish_tick_input(INPUT_TICK_CONTEXT_RETIRED, 780));
    CHECK(!control_input_playback_active() && !input_release_pending);
    CHECK(keyboard_reads == reads && event_polls == polls);
    CHECK(recording.record_count == 1 && recording.records[0].packet.frame.event_count == 2);
    input_cleanup();
    input_recording_free(&recording);
}

/* Damon V. Caskey - 2026-12-01
 * Drive the opaque session owner through the actual backend. Status queries
 * must stay observational even from callbacks; session/file operations must
 * never release another source's recording or turn EOF into live input.
 */
static s_input_recording_session_status session_status_without_effects(
    s_input_recording_session *session)
{
    s_input_recording_session_status status;
    s_input_source_status before, after;
    unsigned reads = keyboard_reads, polls = event_polls, joys = joystick_polls, ticks = tick_reads;
    unsigned relative = relative_calls, text = text_calls, cursor = cursor_calls;
    unsigned early = early_count, normal = normal_count;
    control_get_input_source_status(&before);
    CHECK(input_recording_session_get_status(session, &status) == INPUT_SESSION_OK);
    control_get_input_source_status(&after);
    CHECK(memcmp(&before, &after, sizeof(before)) == 0);
    CHECK(keyboard_reads == reads && event_polls == polls && joystick_polls == joys && tick_reads == ticks);
    CHECK(relative_calls == relative && text_calls == text && cursor_calls == cursor);
    CHECK(early_count == early && normal_count == normal);
    return status;
}

static s_input_recording_session *session_callback_owner;
static unsigned session_stop_hooks;

static void session_stop_hook(s_player_input *input, s_player_input_event *event, void *context)
{
    s_input_recording_session_status status;
    s_input_source_status source;
    s_input_recording_session *owner = session_callback_owner;
    early_input(input, event, context);
    if(event->type != INPUT_EVENT_KEY_PRESS || input->player_index != 0) return;
    ++session_stop_hooks;
    control_get_input_source_status(NULL);
    control_get_input_source_status(&source);
    CHECK(!source.idle && source.recording && !source.playback_selected);
    status = session_status_without_effects(owner);
    CHECK(status.mode == INPUT_SESSION_RECORDING && status.backend_busy && !status.record_count);
    CHECK(input_recording_session_stop_recording(owner) == INPUT_SESSION_PENDING);
    status = session_status_without_effects(owner);
    CHECK(status.mode == INPUT_SESSION_STOPPING && status.last_result == INPUT_SESSION_PENDING);
    CHECK(input_recording_session_destroy(&session_callback_owner) == INPUT_SESSION_BUSY);
    CHECK(session_callback_owner == owner);
    status = session_status_without_effects(owner);
    CHECK(status.last_result == INPUT_SESSION_BUSY && status.mode == INPUT_SESSION_STOPPING);
}

static void input_session_lifecycle_contract(void)
{
    s_input_recording_session_status status;
    unsigned reads, polls, ticks;
    recording_setup();
    session_callback_owner = input_recording_session_create();
    CHECK(session_callback_owner != NULL);
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    CHECK(input_recording_session_reset_live(session_callback_owner, pointers, MAX_PLAYERS, 800, 0) == INPUT_SESSION_OK);
    reads = keyboard_reads; polls = event_polls; ticks = tick_reads;
    CHECK(input_recording_session_start_recording(session_callback_owner, pointers, MAX_PLAYERS) == INPUT_SESSION_OK);
    CHECK(keyboard_reads == reads && event_polls == polls && tick_reads == ticks);
    control_set_input_callbacks(session_stop_hook, normal_input, NULL);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 800, NULL, NULL) == INPUT_REPLAY_READY);
    CHECK(session_stop_hooks == 1 && normal_count == 2);
    CHECK(controls[0].newkeyflags == FLAG_ATTACK && controls[0].releasedkeyflags == FLAG_ATTACK);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 801));
    status = session_status_without_effects(session_callback_owner);
    CHECK(status.mode == INPUT_SESSION_IDLE && !status.backend_busy);
    CHECK(status.recording_state == INPUT_RECORDING_STOPPED && status.record_count == 1);
    CHECK(status.completion == INPUT_SESSION_COMPLETION_STOPPED);
    CHECK(status.last_result == INPUT_SESSION_BUSY); /* Completion does not erase a command result. */
    CHECK(input_recording_session_destroy(&session_callback_owner) == INPUT_SESSION_OK);
    CHECK(session_callback_owner == NULL);
    input_cleanup();
}

static void input_session_abort_contract(void)
{
    s_input_recording_session *session;
    s_input_recording_session_status status;
    s_input_source_status source;
    unsigned callbacks;
    recording_setup();
    session = input_recording_session_create();
    CHECK(session != NULL);
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    CHECK(input_recording_session_reset_live(session, pointers, MAX_PLAYERS, 850, 0) == INPUT_SESSION_OK);
    CHECK(input_recording_session_start_recording(session, pointers, MAX_PLAYERS) == INPUT_SESSION_OK);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    callbacks = early_count + normal_count;
    recording_capture_stop_session = session;
    recording_capture_stop_result = INPUT_SESSION_INVALID_STATE;
    /* Capture succeeds and requests a deferred stop. Invalid application
     * arguments then reject admission before hooks/native effects, forcing
     * the real backend's abort path to finish and release that stopped owner. */
    CHECK(control_begin_tick_input(NULL, MAX_PLAYERS, 850, NULL, NULL) == INPUT_REPLAY_ERROR);
    recording_capture_stop_session = NULL;
    CHECK(recording_capture_stop_result == INPUT_SESSION_PENDING);
    control_get_input_source_status(&source);
    CHECK(source.idle && !source.recording && !source.source_failed && !source.playback_selected);
    CHECK(early_count + normal_count == callbacks);
    CHECK(!controls[0].keyflags && !controls[0].newkeyflags && !controls[0].releasedkeyflags &&
        !controls[0].cancelledkeyflags);
    status = session_status_without_effects(session);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.recording_state == INPUT_RECORDING_STOPPED);
    CHECK(status.completion == INPUT_SESSION_COMPLETION_STOPPED && !status.record_count);
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_OK && !session);
    /* The rejected live packet is still available. Retrying after disposing
     * the recorder must neither publish the aborted tick nor touch its owner. */
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 850, NULL, NULL) == INPUT_REPLAY_READY);
    CHECK(normal_count == 2 && controls[0].newkeyflags == FLAG_ATTACK);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 851));
    input_cleanup();
}

static void input_session_roundtrip_contract(void)
{
    s_input_recording_session *session, *observer;
    s_input_recording_session_status status, original;
    s_input_source_status before, after;
    s_recording_native_result expected[2][MAX_PLAYERS];
    s_player_input_event delivered[256];
    char path[] = "/tmp/openbor-session.XXXXXX";
    unsigned delivered_count, reads, polls, joys, ticks;
    uint64_t id, context;
    int handle;
    recording_setup();
    session = input_recording_session_create();
    observer = input_recording_session_create();
    CHECK(session && observer);
    handle = mkstemp(path);
    CHECK(handle >= 0 && close(handle) == 0);
    CHECK(control_input_set_text(0, 1));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[0], FLAG_JUMP, SDL_SCANCODE_B);
    CHECK(input_recording_session_reset_live(session, pointers, MAX_PLAYERS, 900, 0) == INPUT_SESSION_OK);
    CHECK(input_recording_session_start_recording(session, pointers, MAX_PLAYERS) == INPUT_SESSION_OK);
    control_get_input_source_status(&before);
    CHECK(input_recording_session_stop_recording(observer) == INPUT_SESSION_BUSY);
    control_get_input_source_status(&after);
    CHECK(memcmp(&before, &after, sizeof(before)) == 0);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    text_event("session \xc3\xa9");
    mouse_motion_event(45, 70, 2, -3);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 900, NULL, NULL) == INPUT_REPLAY_READY);
    recording_native_result(expected[0], 0);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 901));
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_B);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 901, NULL, NULL) == INPUT_REPLAY_READY);
    recording_native_result(expected[1], 0);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 902));
    CHECK(input_recording_session_stop_recording(session) == INPUT_SESSION_OK);
    original = session_status_without_effects(session);
    CHECK(original.record_count == 2 && original.world_time == 900);
    delivered_count = normal_count;
    memcpy(delivered, normal_events, sizeof(delivered));
    reads = keyboard_reads; polls = event_polls; ticks = tick_reads;
    CHECK(input_recording_session_save(session, path) == INPUT_SESSION_OK);
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_OK && !session);
    session = input_recording_session_create();
    CHECK(session != NULL);
    CHECK(input_recording_session_load(session, path) == INPUT_SESSION_OK);
    CHECK(keyboard_reads == reads && event_polls == polls && tick_reads == ticks);
    status = session_status_without_effects(session);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.recording_state == INPUT_RECORDING_STOPPED);
    CHECK(status.record_count == original.record_count && status.first_tick_id == original.first_tick_id);
    CHECK(status.context_id == original.context_id && status.world_time == original.world_time);
    CHECK(status.player_count == MAX_PLAYERS && !status.relative_mouse_supported);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_C); /* This host input must wait until explicit live return. */
    recording_reset_delivery();
    reads = keyboard_reads; polls = event_polls; joys = joystick_polls; ticks = tick_reads;
    CHECK(input_recording_session_start_playback(session, pointers, MAX_PLAYERS, 900) == INPUT_SESSION_OK);
    CHECK(input_recording_session_stop_playback(observer) == INPUT_SESSION_BUSY);
    CHECK(input_recording_session_start_recording(observer, pointers, MAX_PLAYERS) == INPUT_SESSION_OK);
    CHECK(input_recording_session_load(session, path) == INPUT_SESSION_BUSY);
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_BUSY && session);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 900, &id, &context) == INPUT_REPLAY_READY);
    CHECK(id == original.first_tick_id && context == original.context_id);
    recording_native_result(expected[0], 1);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 901));
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 901, NULL, NULL) == INPUT_REPLAY_READY);
    recording_native_result(expected[1], 1);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 902));
    status = session_status_without_effects(session);
    CHECK(status.mode == INPUT_SESSION_PLAYBACK && status.playback_result == INPUT_REPLAY_EOF);
    CHECK(status.completion == INPUT_SESSION_COMPLETION_EOF && status.playback_index == 2);
    CHECK(control_input_playback_active());
    CHECK(input_recording_session_stop_playback(session) == INPUT_SESSION_BUSY); /* End the observer before returning the source to live. */
    CHECK(input_recording_session_stop_recording(observer) == INPUT_SESSION_OK);
    status = session_status_without_effects(observer);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.record_count == 2);
    CHECK(status.first_tick_id == original.first_tick_id && status.context_id == original.context_id);
    CHECK(normal_count == delivered_count && memcmp(normal_events, delivered,
        delivered_count * sizeof(*delivered)) == 0);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_EOF);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 902, NULL, NULL) == INPUT_REPLAY_EOF);
    CHECK(input_recording_session_load(session, path) == INPUT_SESSION_BUSY);
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_BUSY && session);
    control_get_input_source_status(&before);
    CHECK(input_recording_session_load(observer, path) == INPUT_SESSION_OK);
    CHECK(input_recording_session_stop_playback(observer) == INPUT_SESSION_BUSY);
    CHECK(input_recording_session_destroy(&observer) == INPUT_SESSION_OK && !observer);
    control_get_input_source_status(&after);
    CHECK(memcmp(&before, &after, sizeof(before)) == 0);
    CHECK(keyboard_reads == reads && event_polls == polls && joystick_polls == joys && tick_reads == ticks);
    CHECK(normal_count == delivered_count && controls[0].keyflags == FLAG_JUMP);
    CHECK(input_recording_session_stop_playback(session) == INPUT_SESSION_OK);
    status = session_status_without_effects(session);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.completion == INPUT_SESSION_COMPLETION_EOF);
    CHECK(!control_input_playback_active() && !controls[0].keyflags && normal_count == delivered_count);
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_OK && !session);
    CHECK(remove(path) == 0);
    input_cleanup();
}

static void input_session_recovery_contract(void)
{
    s_input_recording_session *session;
    s_input_recording_session_status status;
    unsigned reads, polls, relative;
    recording_setup();
    relative_stub = 1;
    relative_result = 0;
    session = input_recording_session_create();
    CHECK(session != NULL);
    CHECK(input_recording_session_reset_live(session, pointers, MAX_PLAYERS, 1000, 1) == INPUT_SESSION_OK);
    CHECK(input_recording_session_start_recording(session, pointers, MAX_PLAYERS) == INPUT_SESSION_OK);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_X);
    key_event(SDL_KEYUP, SDL_SCANCODE_X);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 1000, NULL, NULL) == INPUT_REPLAY_READY);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 1001));
    CHECK(input_recording_session_stop_recording(session) == INPUT_SESSION_OK);
    CHECK(input_recording_session_start_playback(session, pointers, MAX_PLAYERS, 1000) == INPUT_SESSION_OK);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 1005, NULL, NULL) == INPUT_REPLAY_ERROR);
    status = session_status_without_effects(session);
    CHECK(status.mode == INPUT_SESSION_PLAYBACK && status.playback_result == INPUT_REPLAY_ERROR);
    CHECK(status.completion == INPUT_SESSION_COMPLETION_FAILED && control_input_playback_active());
    relative_result = -1;
    CHECK(input_recording_session_stop_playback(session) == INPUT_SESSION_BACKEND_ERROR);
    status = session_status_without_effects(session);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.recovery_required && !control_input_playback_active());
    CHECK(status.last_result == INPUT_SESSION_BACKEND_ERROR && status.record_count == 1);
    reads = keyboard_reads; polls = event_polls; relative = relative_calls;
    relative_result = 0;
    CHECK(input_recording_session_stop_playback(session) == INPUT_SESSION_BACKEND_ERROR);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_ERROR);
    CHECK(keyboard_reads == reads && event_polls == polls && relative_calls == relative);
    CHECK(input_recording_session_reset_live(session, pointers, MAX_PLAYERS, 1010, 1) == INPUT_SESSION_OK);
    status = session_status_without_effects(session);
    CHECK(!status.recovery_required && status.record_count == 1 && status.world_time == 1000);
    CHECK(!input_source_failed && input_tick_enabled);
    CHECK(input_recording_session_start_playback(session, pointers, MAX_PLAYERS, 1000) == INPUT_SESSION_OK);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 1000, NULL, NULL) == INPUT_REPLAY_READY);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 1001));
    status = session_status_without_effects(session);
    CHECK(status.completion == INPUT_SESSION_COMPLETION_EOF && status.playback_result == INPUT_REPLAY_EOF);
    /* Playback completed successfully. A later host-mode failure belongs to
     * the stop command and must not rewrite that observed source outcome. */
    relative_result = -1;
    CHECK(input_recording_session_stop_playback(session) == INPUT_SESSION_BACKEND_ERROR);
    status = session_status_without_effects(session);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.recovery_required);
    CHECK(status.completion == INPUT_SESSION_COMPLETION_EOF && status.last_result == INPUT_SESSION_BACKEND_ERROR);
    relative_result = 0;
    CHECK(input_recording_session_reset_live(session, pointers, MAX_PLAYERS, 1015, 1) == INPUT_SESSION_OK);
    status = session_status_without_effects(session);
    CHECK(!status.recovery_required && status.completion == INPUT_SESSION_COMPLETION_EOF);
    CHECK(status.last_result == INPUT_SESSION_OK && status.record_count == 1);
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_OK && !session);
    relative_stub = 0;
    input_cleanup();
}

static void input_session_teardown_contract(void)
{
    s_input_recording_session *session;
    s_input_recording_session_status status;
    unsigned reads, polls;
    recording_setup();
    session = input_recording_session_create();
    CHECK(session != NULL);
    CHECK(input_recording_session_reset_live(session, pointers, MAX_PLAYERS, 1100, 0) == INPUT_SESSION_OK);
    CHECK(input_recording_session_start_recording(session, pointers, MAX_PLAYERS) == INPUT_SESSION_OK);
    control_set_input_callbacks(recording_teardown_hook, normal_input, NULL);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 1100, NULL, NULL) == INPUT_REPLAY_READY);
    status = session_status_without_effects(session);
    CHECK(status.mode == INPUT_SESSION_RECORDING && status.backend_busy);
    CHECK(control_finish_tick_input(INPUT_TICK_CONTEXT_RETIRED, 1100));
    status = session_status_without_effects(session);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.record_count == 1);
    CHECK(status.recording_state == INPUT_RECORDING_STOPPED);
    input_cleanup();
    recording_setup();
    control_set_input_callbacks(recording_teardown_hook, normal_input, NULL);
    reads = keyboard_reads; polls = event_polls;
    CHECK(input_recording_session_start_playback(session, pointers, MAX_PLAYERS, 1100) == INPUT_SESSION_OK);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 1100, NULL, NULL) == INPUT_REPLAY_READY);
    CHECK(control_finish_tick_input(INPUT_TICK_CONTEXT_RETIRED, 1100));
    /* The backend erased its final cursor during teardown before a session
     * query could observe EOF. Report interruption, never invent completion. */
    status = session_status_without_effects(session);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.completion == INPUT_SESSION_COMPLETION_INTERRUPTED);
    CHECK(!control_input_playback_active() && !status.backend_busy && status.record_count == 1);
    CHECK(keyboard_reads == reads && event_polls == polls);
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_OK && !session);
    input_cleanup();
}

static void input_cancellation_contract(void)
{
    s_player_input *input = &player_inputs[0];
    input_setup();
    attach(0, 4, 0);
    control_init(1);
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[0], FLAG_JUMP, JOY_LIST_FIRST + 1);
    input_update();
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
    input_update();
    CHECK(controls[0].keyflags == (FLAG_ATTACK | FLAG_JUMP));
    CHECK(player_input_set_processing(input, INPUT_PROCESS_GAME | INPUT_PROCESS_CONTROLLER));
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 0) == 0);
    input_update();
    CHECK(controls[0].keyflags == 0);
    CHECK(controls[0].cancelledkeyflags == FLAG_ATTACK);
    controls[0].cancelledkeyflags = 0; /* Engine consumes this at inputrefresh. */
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    input_update();

    CHECK(player_input_set_processing(input, INPUT_PROCESS_DEFAULT));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
    input_update();
    CHECK(controls[0].keyflags == (FLAG_ATTACK | FLAG_JUMP));
    CHECK(player_input_set_processing(input, INPUT_PROCESS_GAME | INPUT_PROCESS_KEYBOARD_BINDINGS));
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    input_update();
    CHECK(controls[0].keyflags == 0 && controls[0].cancelledkeyflags == FLAG_JUMP);
    controls[0].cancelledkeyflags = 0;
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 0) == 0);
    input_update();

    /* The same action is held by a fallback keyboard key and controller.
     * A real release of the surviving route must not be swallowed when the
     * other route is disabled in the same refresh. Test both directions. */
    control_setkey(&default_control, FLAG_JUMP, SDL_SCANCODE_C);
    CHECK(player_input_set_processing(input, INPUT_PROCESS_DEFAULT));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_C);
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
    input_update();
    CHECK(controls[0].keyflags == FLAG_JUMP);
    CHECK(player_input_set_processing(input, INPUT_PROCESS_GAME | INPUT_PROCESS_CONTROLLER));
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 0) == 0);
    input_update();
    CHECK(controls[0].keyflags == 0 && controls[0].cancelledkeyflags == 0);
    key_event(SDL_KEYUP, SDL_SCANCODE_C);
    input_update();
    CHECK(player_input_set_processing(input, INPUT_PROCESS_DEFAULT));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_C);
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
    input_update();
    CHECK(controls[0].keyflags == FLAG_JUMP);
    CHECK(player_input_set_processing(input, INPUT_PROCESS_GAME | INPUT_PROCESS_KEYBOARD_BINDINGS));
    key_event(SDL_KEYUP, SDL_SCANCODE_C);
    input_update();
    CHECK(controls[0].keyflags == 0 && controls[0].cancelledkeyflags == 0);
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 0) == 0);
    input_update();

    CHECK(player_input_set_processing(input, INPUT_PROCESS_DEFAULT));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    input_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK);
    input_test_mode = 5;
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    input_update();
    CHECK(controls[0].keyflags == 0 && controls[0].cancelledkeyflags == FLAG_ATTACK);
    controls[0].cancelledkeyflags = 0;
    input_test_mode = 0;
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
    input_update();
    CHECK(controls[0].keyflags == FLAG_JUMP);
    input_test_mode = 6;
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 0) == 0);
    input_update();
    CHECK(controls[0].keyflags == 0 && controls[0].cancelledkeyflags == FLAG_JUMP);
    controls[0].cancelledkeyflags = 0;
    input_test_mode = 0;

    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    input_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK);
    CHECK(player_input_set_processing(input, INPUT_PROCESS_GAME | INPUT_PROCESS_CONTROLLER));
    fixture_update();
    CHECK(controls[0].cancelledkeyflags == FLAG_ATTACK);
    fixture_update();
    input_update();
    CHECK(controls[0].keyflags == 0 && controls[0].cancelledkeyflags == FLAG_ATTACK);
    input_cleanup();
}

static void input_mouse_contract(void)
{
    unsigned before;
    SDL_Event event = {0};
    input_setup();
    event.type = SDL_MOUSEBUTTONDOWN;
    event.button.button = SDL_BUTTON_LEFT;
    event.button.x = 40;
    event.button.y = 50;
    CHECK(SDL_PushEvent(&event) == 1);
    input_update();
    CHECK(early_count == 1 && normal_count == 0);
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_MOUSE));
    input_update();
    CHECK(normal_count == 0);
    event.type = SDL_MOUSEBUTTONUP;
    CHECK(SDL_PushEvent(&event) == 1);
    input_update();
    event.type = SDL_MOUSEBUTTONDOWN;
    CHECK(SDL_PushEvent(&event) == 1);
    event.type = SDL_MOUSEMOTION;
    event.motion.x = 80;
    event.motion.y = 90;
    event.motion.xrel = 40;
    event.motion.yrel = 40;
    event.motion.which = 0;
    CHECK(SDL_PushEvent(&event) == 1);
    input_update();
    CHECK(normal_events[0].type == INPUT_EVENT_MOUSE_BUTTON_PRESS);
    CHECK(normal_events[0].x == 40 && normal_events[0].y == 50);
    CHECK(normal_events[1].type == INPUT_EVENT_MOUSE_MOVE && normal_events[1].x == 80);
    before = early_count;
    event.motion.which = SDL_TOUCH_MOUSEID;
    CHECK(SDL_PushEvent(&event) == 1);
    input_update();
    /* Only the already-held physical button produces a hold observation. */
    CHECK(early_count == before + 1);
    CHECK(control_input_set_cursor(0, 1) && control_input_get_cursor(0));
    CHECK(!control_input_set_cursor(1, 1));
    CHECK(control_input_set_owner(INPUT_DEVICE_MOUSE, 1));
    CHECK(control_input_get_owner(INPUT_DEVICE_MOUSE) == 1);
    CHECK(!player_inputs[0].mouse_buttons[SDL_BUTTON_LEFT].raw);
    CHECK(player_input_set_processing(&player_inputs[1], INPUT_PROCESS_MOUSE));
    event.motion.which = 0;
    CHECK(SDL_PushEvent(&event) == 1);
    input_update();
    CHECK(normal_player == 1);
    input_cleanup();
}

static void pointer_contract(void)
{
    s_video_scene_rectangle rectangle;
    double x, y, dx, dy;
    CHECK(video_scene_rectangle(640, 360, 800, 600, 0, 0, 0, &rectangle));
    CHECK(rectangle.x == 0 && rectangle.y == 75 && rectangle.width == 800 && rectangle.height == 450);
    CHECK(video_pointer_coordinates(&rectangle, 640, 360, 400, 300, 800, 600,
        200, 150, 5, 10, &x, &y, &dx, &dy));
    CHECK(x == 320 && y == 180 && dx == 8 && dy == 16);
    CHECK(!video_pointer_coordinates(&rectangle, 640, 360, 400, 300, 800, 600,
        200, 10, 0, 0, &x, &y, &dx, &dy));
    CHECK(y < 0);
    CHECK(video_scene_rectangle(640, 360, 800, 600, 1, 0, 0, &rectangle));
    CHECK(video_pointer_coordinates(&rectangle, 640, 360, 400, 300, 800, 600,
        0, 0, 0, 0, &x, &y, &dx, &dy));
    CHECK(x == 0 && y == 0);
    CHECK(video_scene_rectangle(640, 360, 1920, 1080, 0, 1, 2, &rectangle));
    CHECK(rectangle.x == 320 && rectangle.y == 180 && rectangle.width == 1280 && rectangle.height == 720);
    CHECK(video_pointer_coordinates(&rectangle, 640, 360, 960, 540, 1920, 1080,
        480, 270, 0, 0, &x, &y, &dx, &dy));
    CHECK(x == 320 && y == 180);
    CHECK(video_scene_rectangle(640, 360, 1920, 1080, 0, 1, 4, &rectangle));
    CHECK(rectangle.x == -320 && rectangle.y == -180);
    CHECK(video_pointer_coordinates(&rectangle, 640, 360, 960, 540, 1920, 1080,
        0, 0, 0, 0, &x, &y, &dx, &dy));
    CHECK(x == 80 && y == 45);
    CHECK(!video_pointer_coordinates(&rectangle, 640, 360, 960, 540, 1920, 1080,
        -1, 0, 0, 0, &x, &y, &dx, &dy));
    CHECK(video_scene_rectangle(640, 360, 801, 601, 0, 0, 0, &rectangle));
    CHECK(rectangle.y == 76 && rectangle.height == 450);
    CHECK(601 - rectangle.y - rectangle.height == 75);
}

static void keyboard_contract(void)
{
    s_playercontrols before;
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_K);
    control_setkey(&controls[1], FLAG_ATTACK, SDL_SCANCODE_L);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_K);
    fixture_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == FLAG_ATTACK);
    CHECK(controls[1].keyflags == 0);
    CHECK(keyboard_getlastkey() == SDL_SCANCODE_K);
    fixture_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[0].newkeyflags == 0);
    key_event(SDL_KEYUP, SDL_SCANCODE_K);
    fixture_update();
    CHECK(controls[0].keyflags == 0 && controls[0].newkeyflags == 0);

    control_setkey(&default_control, FLAG_JUMP, SDL_SCANCODE_A);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    fixture_update();
    CHECK(controls[0].keyflags == FLAG_JUMP && controls[1].keyflags == 0);
    key_event(SDL_KEYUP, SDL_SCANCODE_A);
    fixture_update();

    /* Damon V. Caskey - 2026-11-29: new actions are independently bindable;
     * their presses and releases compose with an already-held action. */
    control_setkey(&controls[0], FLAG_ATTACK5, SDL_SCANCODE_C);
    control_setkey(&controls[0], FLAG_ATTACK6, SDL_SCANCODE_V);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_C);
    fixture_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK5 && controls[0].newkeyflags == FLAG_ATTACK5);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_V);
    fixture_update();
    CHECK(controls[0].keyflags == (FLAG_ATTACK5 | FLAG_ATTACK6));
    CHECK(controls[0].newkeyflags == FLAG_ATTACK6 && controls[1].keyflags == 0);
    key_event(SDL_KEYUP, SDL_SCANCODE_C);
    fixture_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK6 && controls[0].newkeyflags == 0);
    key_event(SDL_KEYUP, SDL_SCANCODE_V);
    fixture_update();
    CHECK(controls[0].keyflags == 0);

    control_setkey(&controls[0], UINT64_C(1) << 63, SDL_SCANCODE_Q);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_Q);
    fixture_update();
    CHECK(controls[0].keyflags == (UINT64_C(1) << 63));
    before = controls[0];
    control_setkey(&controls[0], 0, SDL_SCANCODE_Z);
    control_setkey(&controls[0], FLAG_ATTACK | FLAG_JUMP, SDL_SCANCODE_Z);
    CHECK(memcmp(&before, &controls[0], sizeof(before)) == 0);
    control_setkey(&controls[0], UINT64_C(1) << 63, CONTROL_NONE);
    fixture_update();
    CHECK(controls[0].keyflags == 0);
    key_event(SDL_KEYUP, SDL_SCANCODE_Q);

    control_setkey(&controls[0], FLAG_ATTACK, JOY_LIST_FIRST);
    control_usejoy(1);
    fixture_update();
    CHECK(controls[0].keyflags == 0);
    control_rumble(-1, 0, 0);
    control_rumble(JOY_LIST_TOTAL, 0, 0);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_F10);
    fixture_update();
    CHECK(shutdowns == 1);
}

static void joystick_contract(void)
{
    int slot, replacement;
    SDL_JoystickID identities[JOY_LIST_TOTAL];
    for(slot = 0; slot <= JOY_LIST_TOTAL; ++slot) CHECK(attach(2, 8, 1) == slot);
    control_init(1);
    fixture_update(); /* Also processes startup add events for already opened devices. */

    /* Damon V. Caskey - 2026-11-29
     * Entering input options while gamepads are disabled closes the handles.
     * Enabling afterward must discover attached pads without new add events. */
    control_init(0);
    fixture_update();
    CHECK(!control_getjoyenabled());
    CHECK(!SDL_HasEvent(SDL_JOYDEVICEADDED));
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
        CHECK(joystick[slot] == NULL);
    control_usejoy(1);
    fixture_update();
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
    {
        CHECK(joystick[slot] != NULL);
        identities[slot] = SDL_JoystickInstanceID(joystick[slot]);
        CHECK(identities[slot] == SDL_JoystickGetDeviceInstanceID(slot));
        control_setkey(&controls[slot], FLAG_ATTACK, JOY_LIST_FIRST + 1 + slot * JOY_MAX_INPUTS);
    }
    CHECK(SDL_JoystickSetVirtualButton(joystick[1], 0, 1) == 0);
    fixture_update();
    CHECK(controls[0].keyflags == 0 && controls[1].keyflags == FLAG_ATTACK);
    CHECK(controls[1].newkeyflags == FLAG_ATTACK && controls[2].keyflags == 0);
    fixture_update();
    CHECK(controls[1].keyflags == FLAG_ATTACK && controls[1].newkeyflags == 0);
    CHECK(SDL_JoystickSetVirtualButton(joystick[1], 0, 0) == 0);
    fixture_update();
    CHECK(controls[1].keyflags == 0);

    control_setkey(&controls[0], FLAG_MOVELEFT, JOY_LIST_FIRST + 1 + 8);
    CHECK(SDL_JoystickSetVirtualAxis(joystick[0], 0, -20000) == 0);
    fixture_update();
    CHECK(controls[0].keyflags == FLAG_MOVELEFT);
    CHECK(SDL_JoystickSetVirtualAxis(joystick[0], 0, 0) == 0);
    fixture_update();
    CHECK(controls[0].keyflags == 0);

    CHECK(SDL_JoystickSetVirtualButton(joystick[1], 0, 1) == 0);
    fixture_update();
    CHECK(SDL_JoystickDetachVirtual(0) == 0);
    fixture_update();
    CHECK(joystick[0] == NULL && joysticks[0].Data == 0);
    CHECK(SDL_JoystickInstanceID(joystick[1]) == identities[1]);
    CHECK(controls[1].keyflags == FLAG_ATTACK && controls[1].newkeyflags == 0);
    replacement = attach(2, 8, 1); /* Device index 4 is valid for free logical slot 0. */
    CHECK(replacement == 4);
    fixture_update();
    CHECK(SDL_JoystickGetAttached(joystick[0]));
    CHECK(SDL_JoystickInstanceID(joystick[0]) == SDL_JoystickGetDeviceInstanceID(replacement));
    CHECK(SDL_JoystickInstanceID(joystick[1]) == identities[1]);
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 0, 1) == 0);
    fixture_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[1].keyflags == FLAG_ATTACK);

    control_usejoy(0);
    fixture_update();
    CHECK(controls[0].keyflags == 0 && controls[1].keyflags == 0);
    control_usejoy(1);
    fixture_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[1].keyflags == FLAG_ATTACK);
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
        identities[slot] = SDL_JoystickInstanceID(joystick[slot]);
    control_exit();
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
    {
        CHECK(joystick[slot] == NULL && joysticks[slot].Data == 0);
        CHECK(SDL_JoystickFromInstanceID(identities[slot]) == NULL);
    }
}

static void capacity_contract(void)
{
    int slot, axis;
    const u64 high = UINT64_C(1) << 63;
    const u64 combined = (UINT64_C(1) << 32) | (UINT64_C(1) << 37) | (UINT64_C(1) << 41);
    attach(2, 36, 1);
    attach(4, 70, 1);
    attach(40, 0, 2);
    attach(0, 0, 20);
    control_init(1);
    fixture_update();
    /* SDL game-controller trigger axes start at their released endpoint.
     * This fixture supplies a neutral axis snapshot before selecting one. */
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
        for(axis = 0; axis < SDL_JoystickNumAxes(joystick[slot]); ++axis)
            CHECK(SDL_JoystickSetVirtualAxis(joystick[slot], axis, 0) == 0);
    CHECK(SDL_JoystickSetVirtualButton(joystick[0], 32, 1) == 0);
    CHECK(SDL_JoystickSetVirtualAxis(joystick[0], 0, 20000) == 0);
    CHECK(SDL_JoystickSetVirtualHat(joystick[0], 0, SDL_HAT_RIGHT) == 0);
    control_setkey(&controls[0], FLAG_ATTACK, JOY_LIST_FIRST + 1 + 32);
    control_setkey(&controls[0], FLAG_ATTACK2, JOY_LIST_FIRST + 1 + 37);
    control_setkey(&controls[0], FLAG_ATTACK3, JOY_LIST_FIRST + 1 + 41);
    CHECK(joysticks[1].NumButtons == 64 && joysticks[1].NumAxes == 0 && joysticks[1].NumHats == 0);
    CHECK(joysticks[2].NumAxes == 32 && joysticks[2].NumHats == 0);
    CHECK(joysticks[3].NumHats == 16);
    CHECK(SDL_JoystickSetVirtualButton(joystick[1], 63, 1) == 0);
    CHECK(SDL_JoystickSetVirtualAxis(joystick[2], 31, 20000) == 0);
    CHECK(SDL_JoystickSetVirtualHat(joystick[3], 15, SDL_HAT_LEFT) == 0);
    for(slot = 1; slot < JOY_LIST_TOTAL; ++slot)
        control_setkey(&controls[slot], high, JOY_LIST_FIRST + slot * JOY_MAX_INPUTS + 64);
    fixture_update();
    CHECK(joysticks[0].Data == combined);
    CHECK(controls[0].keyflags == (FLAG_ATTACK | FLAG_ATTACK2 | FLAG_ATTACK3));
    for(slot = 1; slot < JOY_LIST_TOTAL; ++slot)
    {
        CHECK(joysticks[slot].Data == high);
        CHECK(controls[slot].keyflags == high && controls[slot].newkeyflags == high);
    }
    CHECK(SDL_JoystickSetVirtualButton(joystick[1], 69, 1) == 0);
    CHECK(SDL_JoystickSetVirtualAxis(joystick[2], 39, -20000) == 0);
    CHECK(SDL_JoystickSetVirtualHat(joystick[3], 19, SDL_HAT_UP) == 0);
    fixture_update();
    for(slot = 1; slot < JOY_LIST_TOTAL; ++slot)
        CHECK(joysticks[slot].Data == high && controls[slot].newkeyflags == 0);
}

#ifdef ANDROID
static void finger(Uint32 type, SDL_FingerID id, int button)
{
    SDL_Event event;
    memset(&event, 0, sizeof(event));
    event.type = type;
    event.tfinger.fingerId = id;
    event.tfinger.x = bx[button] / nativeWidth;
    event.tfinger.y = by[button] / nativeHeight;
    CHECK(SDL_PushEvent(&event) == 1);
}

/* Damon V. Caskey - 2026-11-30
 * Hit testing emits a complete tap even when no touch remains at poll end. */
static void native_edge_touch_contract(void)
{
    SDL_Event focus = {0};
    input_setup();
    setup_touch_default();
    finger(SDL_FINGERDOWN, 41, SDID_ATTACK5);
    finger(SDL_FINGERUP, 41, SDID_ATTACK5);
    input_update();
    CHECK(!controls[0].keyflags && controls[0].newkeyflags == FLAG_ATTACK5);
    CHECK(controls[0].releasedkeyflags == FLAG_ATTACK5);
    CHECK(!controls[1].newkeyflags && !controls[1].releasedkeyflags);
    finger(SDL_FINGERDOWN, 42, SDID_ATTACK);
    focus.type = SDL_WINDOWEVENT;
    focus.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
    CHECK(SDL_PushEvent(&focus) == 1);
    input_update();
    CHECK(!controls[0].keyflags && !controls[0].newkeyflags && !controls[0].releasedkeyflags);
    focus.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
    CHECK(SDL_PushEvent(&focus) == 1);
    finger(SDL_FINGERDOWN, 43, SDID_ATTACK2);
    finger(SDL_FINGERUP, 43, SDID_ATTACK2);
    input_update();
    CHECK(controls[0].newkeyflags == FLAG_ATTACK2 && controls[0].releasedkeyflags == FLAG_ATTACK2);
    input_cleanup();
}

/* Damon V. Caskey - 2026-11-30
 * Android hit testing contributes ordered logical masks, including a tap or
 * movement between buttons that completes before the final device snapshot. */
static void input_tick_touch_contract(void)
{
    input_tick_setup();
    setup_touch_default();
    finger(SDL_FINGERDOWN, 20, SDID_ATTACK);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    finger(SDL_FINGERUP, 20, SDID_ATTACK);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(490);
    CHECK(controls[0].newkeyflags == FLAG_ATTACK && controls[0].releasedkeyflags == FLAG_ATTACK);
    CHECK(controls[0].keyflags == 0 && normal_count == 0);
    input_tick_apply(491);
    CHECK(controls[0].newkeyflags == 0 && controls[0].releasedkeyflags == 0);
    finger(SDL_FINGERDOWN, 20, SDID_ATTACK);
    finger(SDL_FINGERUP, 20, SDID_ATTACK);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    control_reset_player_input(0, INPUT_DEVICE_NONE, -1);
    finger(SDL_FINGERDOWN, 20, SDID_ATTACK2);
    finger(SDL_FINGERUP, 20, SDID_ATTACK2);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    input_tick_apply(492);
    CHECK(controls[0].newkeyflags == FLAG_ATTACK2 && controls[0].releasedkeyflags == FLAG_ATTACK2);
    CHECK(controls[0].cancelledkeyflags == FLAG_ATTACK);
    input_cleanup();
}

static void input_observation_touch_contract(void)
{
    s_input_frame first, second;
    SDL_Event focus = {0};
    size_t index, loss = SIZE_MAX, clear = SIZE_MAX;
    input_frame_init(&first);
    input_frame_init(&second);
    input_setup();
    setup_touch_default();
    key_event(SDL_KEYDOWN, SDL_SCANCODE_K);
    finger(SDL_FINGERDOWN, 11, SDID_ATTACK);
    key_event(SDL_KEYUP, SDL_SCANCODE_K);
    finger(SDL_FINGERMOTION, 11, SDID_ATTACK2);
    finger(SDL_FINGERUP, 11, SDID_ATTACK2);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &first));
    CHECK(input_frame_valid(&first));
    CHECK(first.observation_count == 6 && first.event_count == 2);
    CHECK(first.observations[0].data.event.type == INPUT_EVENT_KEY_PRESS);
    CHECK(first.observations[1].type == INPUT_OBSERVATION_TOUCH);
    CHECK(first.observations[1].data.touch == FLAG_ATTACK);
    CHECK(first.observations[2].data.event.type == INPUT_EVENT_KEY_RELEASE);
    CHECK(first.observations[3].type == INPUT_OBSERVATION_TOUCH);
    CHECK(first.observations[3].data.touch == FLAG_ATTACK2);
    CHECK(first.observations[4].type == INPUT_OBSERVATION_TOUCH);
    CHECK(first.observations[4].data.touch == 0 && first.devices.touch == 0);
    CHECK(first.observations[5].type == INPUT_OBSERVATION_SNAPSHOT);
    CHECK(first.events[0].observation_index == 0 && first.events[1].observation_index == 2);
    apply_frame(&first, 160);
    CHECK(early_count == 2 && normal_count == 0 && controls[0].keyflags == 0);

    finger(SDL_FINGERDOWN, 11, SDID_ATTACK5);
    finger(SDL_FINGERDOWN, 12, SDID_ATTACK6);
    finger(SDL_FINGERUP, 11, SDID_ATTACK5);
    finger(SDL_FINGERUP, 12, SDID_ATTACK6);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &second));
    CHECK(input_frame_valid(&second));
    CHECK(second.observation_count == 5 && second.event_count == 0);
    CHECK(second.observations[0].data.touch == FLAG_ATTACK5);
    CHECK(second.observations[1].data.touch == (FLAG_ATTACK5 | FLAG_ATTACK6));
    CHECK(second.observations[2].data.touch == FLAG_ATTACK6);
    CHECK(second.observations[3].data.touch == 0);
    apply_frame(&second, 161);
    CHECK(early_count == 2 && normal_count == 0);
    CHECK(first.observations[1].data.touch == FLAG_ATTACK);

    finger(SDL_FINGERDOWN, 13, SDID_ATTACK);
    focus.type = SDL_WINDOWEVENT;
    focus.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
    CHECK(SDL_PushEvent(&focus) == 1);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &second));
    CHECK(input_frame_valid(&second));
    for(index = 0; index < second.observation_count; ++index)
    {
        const s_input_observation *observation = &second.observations[index];
        if(observation->type == INPUT_OBSERVATION_FOCUS && !observation->focused)
            loss = index;
        if(observation->type == INPUT_OBSERVATION_TOUCH && !observation->data.touch)
            clear = index;
    }
    CHECK(clear < second.observation_count && loss < clear);
    CHECK(!second.observations[clear].focused && second.devices.touch == 0);
    CHECK(first.observations[1].data.touch == FLAG_ATTACK && first.devices.focused);
    input_frame_free(&second);
    input_frame_free(&first);
    input_cleanup();
}

static void touch_contract(void)
{
    int button;
    SDL_Event event;
    Uint8 snapshot[SDL_NUM_SCANCODES];
    for(button = 0; button < MAXTOUCHB; ++button)
    {
        bx[button] = 400 + button * 20;
        by[button] = 100;
        br[button] = 6;
        savedata.keys[0][button] = button % 2 ? CONTROL_NONE : JOY_LIST_FIRST + 1;
    }
    bx[SDID_MOVELEFT] = 100; bx[SDID_MOVERIGHT] = 200;
    by[SDID_MOVEUP] = 250; by[SDID_MOVEDOWN] = 350;
    br[SDID_MOVEUP] = 20;
    control_setkey(&controls[0], FLAG_MOVELEFT, SDL_SCANCODE_K);
    control_setkey(&controls[0], FLAG_ATTACK, JOY_LIST_FIRST + 1);
    key_event(SDL_KEYDOWN, SDL_SCANCODE_K);
    memcpy(snapshot, keyboard, sizeof(snapshot));
    finger(SDL_FINGERDOWN, 0, SDID_ATTACK);
    fixture_update();
    CHECK(controls[0].keyflags == (FLAG_MOVELEFT | FLAG_ATTACK));
    CHECK(controls[1].keyflags == 0);
    CHECK(memcmp(snapshot, keyboard, sizeof(snapshot)) == 0);
    fixture_update();
    CHECK(controls[0].newkeyflags == 0);
    key_event(SDL_KEYUP, SDL_SCANCODE_K);
    fixture_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK);
    finger(SDL_FINGERUP, 0, SDID_ATTACK);
    fixture_update();
    CHECK(controls[0].keyflags == 0);

    control_setkey(&controls[0], FLAG_ATTACK, CONTROL_NONE);
    for(button = SDID_ATTACK; button < MAXTOUCHB; ++button)
    {
        finger(SDL_FINGERDOWN, 0, button);
        fixture_update();
        CHECK(controls[0].keyflags == (UINT64_C(1) << button));
        finger(SDL_FINGERUP, 0, button);
        fixture_update();
        CHECK(controls[0].keyflags == 0);
    }
    /* Two fingers retain independent held/new/released state. No keyboard
     * binding is needed for either logical touch action. */
    finger(SDL_FINGERDOWN, 11, SDID_ATTACK5);
    finger(SDL_FINGERDOWN, 12, SDID_ATTACK6);
    fixture_update();
    CHECK(controls[0].keyflags == (FLAG_ATTACK5 | FLAG_ATTACK6));
    CHECK(controls[0].newkeyflags == (FLAG_ATTACK5 | FLAG_ATTACK6));
    CHECK(controls[1].keyflags == 0 && controls[2].keyflags == 0 && controls[3].keyflags == 0);
    fixture_update();
    CHECK(controls[0].newkeyflags == 0);
    finger(SDL_FINGERUP, 11, SDID_ATTACK5);
    fixture_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK6 && controls[0].newkeyflags == 0);
    finger(SDL_FINGERUP, 12, SDID_ATTACK6);
    fixture_update();
    CHECK(controls[0].keyflags == 0);
    pointers[0] = &default_control;
    finger(SDL_FINGERDOWN, 0, SDID_ATTACK);
    fixture_update();
    CHECK(default_control.keyflags == FLAG_ATTACK);
    memset(&event, 0, sizeof(event));
    event.type = SDL_WINDOWEVENT;
    event.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
    CHECK(SDL_PushEvent(&event) == 1);
    fixture_update();
    CHECK(default_control.keyflags == 0);
    finger(SDL_FINGERMOTION, 0, SDID_ATTACK);
    fixture_update();
    CHECK(default_control.keyflags == 0);
    event.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
    CHECK(SDL_PushEvent(&event) == 1);
    finger(SDL_FINGERDOWN, 1, SDID_ATTACK);
    fixture_update();
    CHECK(default_control.keyflags == FLAG_ATTACK);
    memset(&event, 0, sizeof(event));
    event.type = SDL_APP_WILLENTERBACKGROUND;
    CHECK(SDL_PushEvent(&event) == 1);
    fixture_update();
    CHECK(default_control.keyflags == 0);
    CHECK(memcmp(keyboard, (Uint8[SDL_NUM_SCANCODES]){0}, sizeof(keyboard)) == 0);
}

/* Damon V. Caskey - 2026-11-29: exercise the shipped touch geometry against
 * production hit testing at common landscape aspect ratios. */
static void layout_contract(void)
{
    static const int sizes[][2] = {
        {640, 480}, {800, 480}, {1280, 720}, {2340, 1080}
    };
    static const float offsets[][2] = {
        {0, 0}, {-1, 0}, {1, 0}, {0, -1}, {0, 1},
        {-0.7f, -0.7f}, {0.7f, -0.7f}, {-0.7f, 0.7f}, {0.7f, 0.7f}
    };
    TouchStatus touch = {0};
    unsigned size, point;
    int button, action;
    CHECK(MAXTOUCHB == MAX_BTN_NUM);
    for(size = 0; size < sizeof(sizes) / sizeof(sizes[0]); ++size)
    {
        nativeWidth = sizes[size][0];
        nativeHeight = sizes[size][1];
        setup_touch_default();
        CHECK(screendocking == DOCKTOP);
        for(button = 0; button < MAXTOUCHB; ++button)
        {
            CHECK(br[button] > 0);
            CHECK(bx[button] - br[button] >= 0 && bx[button] + br[button] <= nativeWidth);
            CHECK(by[button] - br[button] >= 0 && by[button] + br[button] <= nativeHeight);
        }
        CHECK(by[SDID_ATTACK5] < by[SDID_ATTACK3]);
        CHECK(by[SDID_ATTACK6] < by[SDID_ATTACK4]);
        for(action = SDID_ATTACK5; action <= SDID_ATTACK6; ++action)
            for(point = 0; point < sizeof(offsets) / sizeof(offsets[0]); ++point)
            {
                float reach = br[action] * 1.49f;
                touch.pstatus[0] = TOUCH_STATUS_DOWN;
                touch.px[0] = bx[action] + offsets[point][0] * reach;
                touch.py[0] = by[action] + offsets[point][1] * reach;
                control_update_android_touch(&touch, MAX_POINTERS, keyboard, keyboard);
                for(button = 0; button < MAXTOUCHB; ++button)
                    CHECK(touchstates[button] == (unsigned)(button == action));
            }
    }
}
#endif

#include "test_input_applied_checkpoint.inc"

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    setup();
    if(strcmp(argv[1], "keyboard") == 0) keyboard_contract();
    else if(strcmp(argv[1], "joysticks") == 0) joystick_contract();
    else if(strcmp(argv[1], "capacity") == 0) capacity_contract();
    else if(strcmp(argv[1], "input_keyboard") == 0) input_keyboard_contract();
    else if(strcmp(argv[1], "input_controller") == 0) input_controller_contract();
    else if(strcmp(argv[1], "input_snapshot_collect") == 0) input_snapshot_collect_contract();
    else if(strcmp(argv[1], "input_snapshot_apply") == 0) input_snapshot_apply_contract();
    else if(strcmp(argv[1], "input_snapshot_owner") == 0) input_snapshot_owner_contract();
    else if(strcmp(argv[1], "input_snapshot_nested") == 0) input_snapshot_nested_contract();
    else if(strcmp(argv[1], "input_snapshot_later_player") == 0) input_snapshot_later_player_contract();
    else if(strcmp(argv[1], "input_frame_independent") == 0) input_frame_independent_contract();
    else if(strcmp(argv[1], "input_frame_replay") == 0) input_frame_replay_contract();
    else if(strcmp(argv[1], "input_frame_routing") == 0) input_frame_routing_contract();
    else if(strcmp(argv[1], "input_frame_pending") == 0) input_frame_pending_contract();
    else if(strcmp(argv[1], "input_frame_loading") == 0) input_frame_loading_contract();
    else if(strcmp(argv[1], "input_frame_shortcuts") == 0) input_frame_shortcuts_contract();
    else if(strcmp(argv[1], "input_frame_registration") == 0) input_frame_registration_contract();
    else if(strcmp(argv[1], "input_frame_validation") == 0) input_frame_validation_contract();
    else if(strcmp(argv[1], "input_observation_keyboard") == 0) input_observation_keyboard_contract();
    else if(strcmp(argv[1], "input_observation_controller") == 0) input_observation_controller_contract();
    else if(strcmp(argv[1], "input_observation_focus") == 0) input_observation_focus_contract();
    else if(strcmp(argv[1], "input_observation_loading") == 0) input_observation_loading_contract();
    else if(strcmp(argv[1], "input_observation_nested") == 0) input_observation_nested_contract();
    else if(strcmp(argv[1], "input_observation_validation") == 0) input_observation_validation_contract();
    else if(strcmp(argv[1], "native_edge_taps") == 0) native_edge_taps_contract();
    else if(strcmp(argv[1], "native_edge_consumed") == 0) native_edge_consumed_contract();
    else if(strcmp(argv[1], "native_edge_mixed_cancel") == 0) native_edge_mixed_cancel_contract();
    else if(strcmp(argv[1], "native_edge_reset") == 0) native_edge_reset_contract();
    else if(strcmp(argv[1], "native_edge_shortcut") == 0) native_edge_shortcut_contract();
    else if(strcmp(argv[1], "native_edge_validation") == 0) native_edge_validation_contract();
    else if(strcmp(argv[1], "native_edge_legacy") == 0) native_edge_legacy_contract();
    else if(strcmp(argv[1], "native_edge_preview") == 0) native_edge_preview_contract();
    else if(strcmp(argv[1], "native_edge_lifecycle") == 0) native_edge_lifecycle_contract();
    else if(strcmp(argv[1], "native_edge_focus") == 0) native_edge_focus_contract();
    else if(strcmp(argv[1], "input_tick_aggregate") == 0) input_tick_aggregate_contract();
    else if(strcmp(argv[1], "input_tick_nested") == 0) input_tick_nested_contract();
    else if(strcmp(argv[1], "input_tick_fences") == 0) input_tick_fences_contract();
    else if(strcmp(argv[1], "input_tick_processing") == 0) input_tick_processing_contract();
    else if(strcmp(argv[1], "input_tick_nested_policy") == 0) input_tick_nested_policy_contract();
    else if(strcmp(argv[1], "input_tick_context") == 0) input_tick_context_contract();
    else if(strcmp(argv[1], "input_tick_focus") == 0) input_tick_focus_contract();
    else if(strcmp(argv[1], "input_tick_supplied") == 0) input_tick_supplied_contract();
    else if(strcmp(argv[1], "input_tick_controller") == 0) input_tick_controller_contract();
    else if(strcmp(argv[1], "input_tick_shortcut") == 0) input_tick_shortcut_contract();
    else if(strcmp(argv[1], "input_recording_roundtrip") == 0) input_recording_roundtrip_contract();
    else if(strcmp(argv[1], "input_recording_fences") == 0) input_recording_fences_contract();
    else if(strcmp(argv[1], "input_recording_modes") == 0) input_recording_modes_contract();
    else if(strcmp(argv[1], "input_recording_lifecycle") == 0) input_recording_lifecycle_contract();
    else if(strcmp(argv[1], "input_recording_ownership") == 0) input_recording_ownership_contract();
    else if(strcmp(argv[1], "input_recording_teardown") == 0) input_recording_teardown_contract();
    else if(strcmp(argv[1], "input_session_lifecycle") == 0) input_session_lifecycle_contract();
    else if(strcmp(argv[1], "input_session_abort") == 0) input_session_abort_contract();
    else if(strcmp(argv[1], "input_session_roundtrip") == 0) input_session_roundtrip_contract();
    else if(strcmp(argv[1], "input_session_recovery") == 0) input_session_recovery_contract();
    else if(strcmp(argv[1], "input_session_teardown") == 0) input_session_teardown_contract();
    else if(strcmp(argv[1], "input_checkpoint_roundtrip") == 0) input_checkpoint_roundtrip_contract();
    else if(strcmp(argv[1], "input_checkpoint_guards") == 0) input_checkpoint_guards_contract();
    else if(strcmp(argv[1], "input_checkpoint_attachments") == 0) input_checkpoint_attachments_contract();
    else if(strcmp(argv[1], "input_checkpoint_allocations") == 0) input_checkpoint_allocations_contract();
    else if(strcmp(argv[1], "input_cancellation") == 0) input_cancellation_contract();
    else if(strcmp(argv[1], "input_mouse") == 0) input_mouse_contract();
    else if(strcmp(argv[1], "pointer") == 0) pointer_contract();
#ifdef ANDROID
    else if(strcmp(argv[1], "native_edge_touch") == 0) native_edge_touch_contract();
    else if(strcmp(argv[1], "input_tick_touch") == 0) input_tick_touch_contract();
    else if(strcmp(argv[1], "input_observation_touch") == 0) input_observation_touch_contract();
    else if(strcmp(argv[1], "touch") == 0) touch_contract();
    else if(strcmp(argv[1], "layout") == 0) layout_contract();
#endif
    else CHECK(!"unknown control fixture");
    control_exit();
    SDL_Quit();
    printf("Control backend %s: %u checks passed.\n", argv[1], checks);
    return 0;
}
