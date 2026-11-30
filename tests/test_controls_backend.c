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
static const Uint8 *fixture_keyboard(int *count)
{
    if(count) *count = SDL_NUM_SCANCODES;
    return keyboard;
}
#define SDL_GetKeyboardState fixture_keyboard
#include "../engine/sdl/control.c"
#undef SDL_GetKeyboardState
#undef main

int default_keys[MAX_BTN_NUM];
s_playercontrols default_control;
static unsigned checks, shutdowns;
static s_playercontrols controls[MAX_PLAYERS];
static s_playercontrols *pointers[MAX_PLAYERS];
#define CHECK(condition) do { ++checks; assert(condition); } while(0)

char *ob_gettrans(char *id) { return id; }
void video_fullscreen_flip(void) {}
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

static int attach(int axes, int buttons, int hats)
{
    int device = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, axes, buttons, hats);
    CHECK(device >= 0);
    return device;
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
