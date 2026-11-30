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
#include <string.h>
#include "openbor.h"

static Uint8 keyboard[SDL_NUM_SCANCODES];
static unsigned keyboard_reads, event_polls, joystick_polls, tick_reads;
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
#include "../engine/sdl/control.c"
#undef SDL_GetKeyboardState
#undef SDL_PollEvent
#undef SDL_JoystickUpdate
#undef SDL_GetTicks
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
    CHECK(early_count == 0 && normal_count == 0 && input->event_count == 1);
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
static void apply_devices(const s_input_device_state *devices, uint64_t time)
{
    unsigned reads = keyboard_reads, polls = event_polls;
    unsigned joys = joystick_polls, ticks = tick_reads;
    s_input_device_state before;
    memcpy(&before, devices, sizeof(before));
    control_apply_input(pointers, MAX_PLAYERS, devices, time);
    CHECK(keyboard_reads == reads);
    CHECK(event_polls == polls && joystick_polls == joys);
    CHECK(tick_reads == ticks);
    CHECK(memcmp(devices, &before, sizeof(before)) == 0);
}

static void input_snapshot_collect_contract(void)
{
    s_input_device_state devices;
    uint64_t expected = FLAG_ATTACK | FLAG_JUMP;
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
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &devices));
    CHECK(devices.keyboard[SDL_SCANCODE_A] && !devices.keyboard[SDL_SCANCODE_B]);
    CHECK(devices.controllers_enabled && devices.controllers[0] == UINT64_C(1));
    CHECK(devices.focused && !devices.focus_regained);
    CHECK(devices.touch == (expected & FLAG_ATTACK5));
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
    apply_devices(&devices, 900);
    CHECK(controls[0].keyflags == expected && controls[0].newkeyflags == expected);
    CHECK(controls[1].keyflags == FLAG_ATTACK2);
    CHECK(normal_per_player[0] == 2 && normal_per_player[1] == 0);
    CHECK(player_inputs[0].keys[SDL_SCANCODE_A].raw);
    CHECK(!player_inputs[1].keys[SDL_SCANCODE_A].raw);
    CHECK(!player_inputs[0].keys[SDL_SCANCODE_B].raw);
    input_cleanup();
}

static void input_snapshot_apply_contract(void)
{
    s_input_device_state devices = {0};
    s_player_input_event event = {0};
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_Q);
    control_setkey(&controls[1], FLAG_SPECIAL, JOY_LIST_FIRST + JOY_MAX_INPUTS + 1);
    devices.focused = devices.controllers_enabled = 1;
    devices.keyboard[SDL_SCANCODE_Q] = 1;
    devices.controllers[1] = UINT64_C(1);
    devices.touch = FLAG_ATTACK5;
    devices.ticks = 1000;

    /* Device values do not include ordered events. Stage this transition
     * explicitly, then use the supplied timestamp for its press and hold.
     * Unrelated SDL events remain queued throughout application. */
    event.type = INPUT_EVENT_KEY_PRESS;
    event.device = INPUT_DEVICE_KEYBOARD;
    event.code = SDL_SCANCODE_Q;
    CHECK(player_input_enqueue(&player_inputs[0], &event));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_W);
    apply_devices(&devices, 91);
    CHECK(SDL_HasEvent(SDL_KEYDOWN));
    CHECK(controls[0].keyflags == (FLAG_ATTACK | FLAG_ATTACK5));
    CHECK(controls[1].keyflags == FLAG_SPECIAL);
    CHECK(normal_count == 1 && normal_events[0].ticks == 1000 && normal_events[0].time == 91);
    CHECK(!player_inputs[0].keys[SDL_SCANCODE_W].raw);

    devices.ticks = 1250;
    apply_devices(&devices, 92);
    CHECK(normal_count == 2 && normal_events[1].type == INPUT_EVENT_KEY_HOLD);
    CHECK(normal_events[1].held_ticks == 250 && normal_events[1].ticks == 1250);
    CHECK(normal_events[1].time == 92 && controls[0].newkeyflags == 0);

    /* Physical release remains release even when host controller use is
     * disabled. Cancellation follows the accepted snapshot's config. */
    devices.keyboard[SDL_SCANCODE_Q] = 0;
    devices.controllers[1] = devices.touch = 0;
    devices.ticks = 1300;
    event.type = INPUT_EVENT_KEY_RELEASE;
    CHECK(player_input_enqueue(&player_inputs[0], &event));
    apply_devices(&devices, 93);
    CHECK(controls[0].keyflags == 0 && controls[1].keyflags == 0);
    CHECK(controls[0].cancelledkeyflags == 0 && controls[1].cancelledkeyflags == 0);
    CHECK(normal_count == 3 && normal_events[2].held_ticks == 300);

    control_usejoy(1);
    joysticks[1].Data = UINT64_C(1);
    devices.controllers[1] = UINT64_C(1);
    devices.controllers_enabled = 0;
    devices.keyboard[SDL_SCANCODE_Q] = 1;
    devices.touch = FLAG_ATTACK5;
    apply_devices(&devices, 94);
    CHECK(controls[0].keyflags == (FLAG_ATTACK | FLAG_ATTACK5) && controls[1].keyflags == 0);
    devices.focused = 0;
    apply_devices(&devices, 95);
    CHECK(controls[0].keyflags == 0 && controls[1].keyflags == 0);
    CHECK(SDL_HasEvent(SDL_KEYDOWN));
    input_cleanup();
}

static void input_snapshot_owner_contract(void)
{
    s_input_device_state devices;
    s_player_input_event release = {0};
    unsigned reads;
    input_setup();
    CHECK(player_input_set_processing(&player_inputs[0], INPUT_PROCESS_ALL));
    CHECK(player_input_set_processing(&player_inputs[1], INPUT_PROCESS_ALL));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&controls[1], FLAG_JUMP, SDL_SCANCODE_A);
    input_test_mode = 7;
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &devices));
    apply_devices(&devices, 501);
    CHECK(control_input_get_owner(INPUT_DEVICE_KEYBOARD) == 1);
    CHECK(controls[0].keyflags == 0 && controls[1].keyflags == 0);
    CHECK(normal_count == 0);
    CHECK(!player_input_keyboard_allowed(&player_inputs[0], SDL_SCANCODE_A));
    CHECK(!player_input_keyboard_allowed(&player_inputs[1], SDL_SCANCODE_A));
    CHECK(player_input_keyboard_allowed(&player_inputs[0], SDL_SCANCODE_B));
    CHECK(player_input_keyboard_allowed(&player_inputs[1], SDL_SCANCODE_B));

    /* Outside dispatch, ownership follows the last applied observation.
     * The caller may already have prepared a different future snapshot. */
    devices.keyboard[SDL_SCANCODE_A] = 0;
    devices.keyboard[SDL_SCANCODE_B] = 1;
    reads = keyboard_reads;
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 0));
    CHECK(keyboard_reads == reads);
    CHECK(!player_input_keyboard_allowed(&player_inputs[0], SDL_SCANCODE_A));
    CHECK(player_input_keyboard_allowed(&player_inputs[0], SDL_SCANCODE_B));

    devices.keyboard[SDL_SCANCODE_B] = 0;
    release.type = INPUT_EVENT_KEY_RELEASE;
    release.device = INPUT_DEVICE_KEYBOARD;
    release.code = SDL_SCANCODE_A;
    CHECK(player_input_enqueue(&player_inputs[0], &release));
    apply_devices(&devices, 502);
    CHECK(player_input_keyboard_allowed(&player_inputs[0], SDL_SCANCODE_A));
    CHECK(player_input_keyboard_allowed(&player_inputs[1], SDL_SCANCODE_A));
    keyboard[SDL_SCANCODE_B] = 0;
    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    CHECK(control_collect_input(pointers, MAX_PLAYERS, &devices));
    apply_devices(&devices, 503);
    CHECK(controls[0].keyflags == FLAG_ATTACK && controls[1].keyflags == FLAG_JUMP);
    CHECK(normal_per_player[0] == 1 && normal_per_player[1] == 0);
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
    CHECK(player_inputs[0].event_count == 1);
    input_update();
    CHECK(controls[0].keyflags == 0 && controls[0].cancelledkeyflags == 0);
    CHECK(!player_inputs[0].keys[SDL_SCANCODE_A].raw);

    key_event(SDL_KEYDOWN, SDL_SCANCODE_A);
    input_update();
    CHECK(controls[0].keyflags == FLAG_ATTACK);
    input_test_mode = 9;
    key_event(SDL_KEYDOWN, SDL_SCANCODE_X);
    input_update();
    CHECK(player_inputs[0].event_count > 0);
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
    CHECK(player_inputs[1].event_count == 1);
    input_update();
    CHECK(controls[1].keyflags == FLAG_JUMP && controls[1].newkeyflags == FLAG_JUMP);
    CHECK(normal_per_player[1] == 1 && player_inputs[1].keys[SDL_SCANCODE_Y].raw);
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
    else if(strcmp(argv[1], "input_cancellation") == 0) input_cancellation_contract();
    else if(strcmp(argv[1], "input_mouse") == 0) input_mouse_contract();
    else if(strcmp(argv[1], "pointer") == 0) pointer_contract();
#ifdef ANDROID
    else if(strcmp(argv[1], "touch") == 0) touch_contract();
    else if(strcmp(argv[1], "layout") == 0) layout_contract();
#endif
    else CHECK(!"unknown control fixture");
    control_exit();
    SDL_Quit();
    printf("Control backend %s: %u checks passed.\n", argv[1], checks);
    return 0;
}
