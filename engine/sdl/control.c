/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

// Generic control stuff (keyboard+joystick)

#include "video.h"
#include "globals.h"
#include "control.h"
#include "stristr.h"
#include "sblaster.h"
#include "joysticks.h"
#include "openbor.h"
#include "video_pointer.h"

#define T_AXIS 7000

/* Named script keys must identify the same physical positions as SDL. */
typedef char input_key_contract[(PLAYER_INPUT_KEY_COUNT == SDL_NUM_SCANCODES &&
    (int)INPUT_KEY_A == (int)SDL_SCANCODE_A &&
    (int)INPUT_KEY_RETURN == (int)SDL_SCANCODE_RETURN &&
    (int)INPUT_KEY_F10 == (int)SDL_SCANCODE_F10 &&
    (int)INPUT_KEY_LSHIFT == (int)SDL_SCANCODE_LSHIFT &&
    (int)INPUT_KEY_RGUI == (int)SDL_SCANCODE_RGUI &&
    (int)INPUT_KEY_MODE == (int)SDL_SCANCODE_MODE) ? 1 : -1];
typedef char input_device_layout_contract[
    (PLAYER_INPUT_CONTROLLER_COUNT == JOY_LIST_TOTAL &&
     PLAYER_INPUT_CONTROLLER_BUTTON_COUNT == JOY_MAX_INPUTS) ? 1 : -1];

#ifdef ANDROID
#include "jniutils.h"
#endif

SDL_Joystick *joystick[JOY_LIST_TOTAL];         // SDL struct for joysticks
SDL_Haptic *joystick_haptic[JOY_LIST_TOTAL];   // SDL haptic for joysticks
static int usejoy;						        // To be or Not to be used?
static int numjoy;						        // Number of Joy(s) found
static int lastkey;						        // Last keyboard key Pressed
static int lastjoy;                             // Last joystick button/axis/hat input

/*
 * Damon V. Caskey
 * 2026-11-30
 * Device collection never executes creator code. The live frame builder owns
 * pending observations until the safe boundary detaches a complete frame.
 * Player queues hold working copies only while that frame is being applied.
 */
static s_player_input *input_players[MAX_PLAYERS];
static s_playercontrols *input_bindings[MAX_PLAYERS];
static uint32_t input_previous_processing[MAX_PLAYERS];
static player_input_callback input_early_callback, input_normal_callback;
static void *input_callback_context;
/* Damon V. Caskey - 2026-12-01
 * Checkpoints borrow registered object identities, never their lifetimes.
 * Keep this serial across teardown so reused addresses cannot revive an old
 * checkpoint. Exhaustion disables checkpoints without affecting live input.
 */
static uint64_t input_checkpoint_lifecycle;
static int input_checkpoint_lifecycle_exhausted;
static int input_keyboard_player, input_mouse_player;
static int input_window_focused = 1;
static int input_focus_regained;
/* Device observation and application have separate ownership. Loading polls
 * may build another frame while a previous frame is being dispatched.
 * Ownership changes use the active snapshot, including inside creator hooks,
 * rather than asking the platform for a newer keyboard state. */
static s_input_frame input_legacy_pending, input_live_frame;
static s_input_timeline input_tick_timeline;
static int input_tick_enabled, input_tick_applied;
/* Damon V. Caskey - 2026-12-01
 * Playback borrows an immutable completed segment. Recording is an optional
 * observer of either source and owns its pre-hook copy independently. */
static s_input_recording *input_recording;
static s_input_replay input_replay;
static s_input_tick_view input_assigned_view;
static int input_playback_selected, input_playback_context_current;
static int input_assigned_active, input_source_failed;
static int input_controlled_context, input_context_fresh;
static int input_relative_mouse_supported;
static uint64_t input_context_world_time;

/* Damon V. Caskey - 2026-12-02
 * Historical execution borrows the existing application owners without
 * selecting a different source. Retain these identities only while the
 * synchronous callback runs; neither entry nor exit changes live input.
 */
static e_input_execution_mode input_execution = INPUT_EXECUTION_FORWARD;
static int input_execution_violation;
static int input_execution_player_count;
static s_playercontrols *input_execution_controls[MAX_PLAYERS];
static s_player_input *input_execution_players[MAX_PLAYERS];
static uint64_t input_execution_context_id;

e_input_execution_mode control_input_execution_mode(void)
{
    return input_execution;
}

int control_input_execution_failed(void)
{
    return input_execution == INPUT_EXECUTION_REPEAT && input_execution_violation;
}

void control_input_execution_fail(void)
{
    if(input_execution == INPUT_EXECUTION_REPEAT) input_execution_violation = 1;
}

/* Void lifecycle operations still make their enclosing repetition fail.
 * Polling and haptics have separate neutral suppression paths below. */
static int input_execution_reject(void)
{
    if(input_execution != INPUT_EXECUTION_REPEAT) return 0;
    control_input_execution_fail();
    return 1;
}

static int input_host_effects_allowed(void)
{
    return !input_playback_selected && input_execution != INPUT_EXECUTION_REPEAT;
}

/* The live collector has one owner in either cadence. Tick packets retain
 * cancellation metadata beside the frame; explicit legacy collection keeps
 * its original independent-frame contract. */
static s_input_frame *input_live_builder(void)
{
    return input_tick_enabled ? &input_tick_timeline.future.frame : &input_legacy_pending;
}
#define input_live_pending (*input_live_builder())
static int input_collection_failed;
static int input_release_pending;
static s_input_device_state input_last_devices;
static s_input_device_state input_observed_devices;
static int input_have_observed_devices;
static const s_input_device_state *input_active_devices;
static const s_input_frame *input_active_frame;
static unsigned char input_shortcut_keys[PLAYER_INPUT_KEY_COUNT];
static unsigned char input_host_shortcut_keys[PLAYER_INPUT_KEY_COUNT];
static uint64_t input_controller_physical[JOY_LIST_TOTAL];
static unsigned char input_consumed_keys[MAX_PLAYERS][PLAYER_INPUT_KEY_COUNT];
static uint64_t input_consumed_controllers[MAX_PLAYERS][JOY_LIST_TOTAL];

typedef struct s_input_native_sources
{
    s_playercontrols *controls;
    uint64_t keyboard, controllers[JOY_LIST_TOTAL], touch;
    int keyboard_codes[JOY_MAX_INPUTS];
    int controller_codes[JOY_MAX_INPUTS];
} s_input_native_sources;
static s_input_native_sources input_native_sources[MAX_PLAYERS];

/* Damon V. Caskey - 2026-11-30
 * Loading may preview native held controls without admitting creator input.
 * Safe application keeps its own baseline and captures native candidates
 * while callbacks run. Projection waits until every player's hooks finish,
 * including a later keyboard owner's decision about a global shortcut.
 */
typedef struct s_input_native_blocks
{
    unsigned char keyboard[PLAYER_INPUT_KEY_COUNT];
    uint64_t controllers[JOY_LIST_TOTAL], touch;
} s_input_native_blocks;

typedef struct s_input_native_candidates
{
    s_input_native_sources configured;
    uint64_t fallback;
    int fallback_codes[JOY_MAX_INPUTS];
} s_input_native_candidates;

typedef struct s_input_native_lifetimes
{
    uint64_t keyboard[PLAYER_INPUT_KEY_COUNT / 64];
    uint64_t controllers[JOY_LIST_TOTAL], touch;
} s_input_native_lifetimes;

typedef struct s_input_native_sample
{
    s_input_native_candidates candidates;
    size_t observation_index;
    uint32_t cancelled_sources;
    s_input_native_lifetimes preserved;
    uint64_t consumed_keyboard[PLAYER_INPUT_KEY_COUNT / 64];
    uint64_t consumed_controllers[JOY_LIST_TOTAL];
    uint64_t closed_keyboard[PLAYER_INPUT_KEY_COUNT / 64];
    uint64_t closed_controllers[JOY_LIST_TOTAL], closed_touch;
} s_input_native_sample;

typedef struct s_input_native_walk
{
    int player_index, compatibility, saw_focus_regain, focus_regain_pending;
    s_playercontrols *controls;
    s_player_input *input;
    s_input_device_state devices;
    s_input_native_blocks blocked;
    s_input_native_sample *samples;
    size_t sample_count, sample_capacity, observation_index;
    uint32_t pending_cancel, discarded_sources;
    uint32_t preserve_cancel_sources;
    s_input_native_lifetimes baseline_lifetimes;
    unsigned observed_routes;
    uint64_t first_route_sequence, boundary;
    uint64_t closed_keyboard[PLAYER_INPUT_KEY_COUNT / 64];
    uint64_t closed_controllers[JOY_LIST_TOTAL], closed_touch;
    uint64_t fresh_keyboard[PLAYER_INPUT_KEY_COUNT / 64];
    uint64_t fresh_controllers[JOY_LIST_TOTAL], fresh_touch;
} s_input_native_walk;

#define INPUT_NATIVE_BASELINE (SIZE_MAX - 1)
#define INPUT_NATIVE_KEY_WORDS (PLAYER_INPUT_KEY_COUNT / 64)

typedef struct s_input_native_edges
{
    uint64_t keyboard_pressed[PLAYER_INPUT_KEY_COUNT];
    uint64_t keyboard_released[PLAYER_INPUT_KEY_COUNT];
    uint64_t controller_pressed[JOY_LIST_TOTAL][JOY_MAX_INPUTS];
    uint64_t controller_released[JOY_LIST_TOTAL][JOY_MAX_INPUTS];
    uint64_t touch_pressed, touch_released;
} s_input_native_edges;

static s_input_device_state input_safe_devices;
static s_input_native_blocks input_safe_blocks[MAX_PLAYERS];
static s_input_native_sources input_preview_sources[MAX_PLAYERS];
static s_input_native_blocks input_preview_blocks[MAX_PLAYERS];
static s_input_native_walk input_native_walks[MAX_PLAYERS];
static int input_native_walk_active;
static unsigned char input_safe_shortcuts[PLAYER_INPUT_KEY_COUNT];
static unsigned char *input_observation_shortcuts;
static uint64_t *input_projected_shortcuts;
static size_t input_shortcut_capacity;

static void input_cancel_active_native(int player_index, e_input_device device,
                                      int slot);
static uint32_t input_native_device_sources(e_input_device device, int slot);
static void input_fail_recording(void);

static void input_checkpoint_invalidate_lifecycle(void)
{
    if(input_checkpoint_lifecycle == UINT64_MAX)
        input_checkpoint_lifecycle_exhausted = 1;
    else
        ++input_checkpoint_lifecycle;
}

static void input_checkpoint_bind_controls(int player_index,
    s_playercontrols *controls)
{
    if(input_bindings[player_index] != controls)
    {
        input_checkpoint_invalidate_lifecycle();
        input_bindings[player_index] = controls;
    }
}

static int input_cancel_pending_device(int player_index, e_input_device device,
                                       int slot)
{
    /* Repeated policy edits cancel the applied player's state below, never
     * observations waiting for the next real forward admission. */
    if(input_execution == INPUT_EXECUTION_REPEAT) return 1;
    if(input_tick_enabled && !input_playback_selected &&
       !input_timeline_cancel_device(&input_tick_timeline, player_index, device, slot))
        return 0;
    input_frame_discard_device(&input_legacy_pending, player_index, device, slot);
    return 1;
}

extern SDL_Window *window;
extern s_videomodes stored_videomodes;
extern int stretch;

/* Damon V. Caskey - 2026-11-30
 * Physical observations precede creator routing. Several routed copies may
 * refer to one observation, and an unowned source still has a complete trace.
 */
static size_t input_observe(const s_input_observation *observation)
{
    size_t index = INPUT_FRAME_OBSERVATION_NONE;
    if(input_playback_selected) return index;
    input_context_fresh = 0;
    if(!input_collection_failed &&
       !input_frame_append_observation(&input_live_pending, observation, &index))
    {
        input_collection_failed = 1;
        borShutdown(1, "Unable to collect player input observation.");
    }
    return index;
}

static size_t input_observe_event(const s_player_input_event *event,
                                  int host_suppressed)
{
    s_input_observation observation = {0};
    observation.type = INPUT_OBSERVATION_EVENT;
    observation.ticks = event->ticks;
    observation.focused = input_window_focused;
    observation.host_suppressed = host_suppressed != 0;
    observation.data.event = *event;
    return input_observe(&observation);
}

static void input_observe_focus(uint64_t ticks)
{
    s_input_observation observation = {0};
    observation.type = INPUT_OBSERVATION_FOCUS;
    observation.ticks = ticks;
    observation.focused = input_window_focused;
    input_observe(&observation);
}

static void input_append(s_player_input *input, const s_player_input_event *event,
                         size_t observation_index)
{
    if(input_playback_selected) return;
    if(input && !input_collection_failed &&
       !input_frame_append_linked(&input_live_pending, input->player_index,
                                 event, observation_index))
    {
        input_collection_failed = 1;
        borShutdown(1, "Unable to collect player input frame.");
    }
}

/* Release the backend's retained frame buffers after the final player leaves.
 * Detached caller-owned frames have independent lifetimes. Teardown requested
 * from a callback waits until its active frame finishes application. */
static void input_release_unused_frames(void)
{
    int player_index;
    for(player_index = 0; player_index < MAX_PLAYERS; ++player_index)
        if(input_players[player_index])
        {
            input_release_pending = 0;
            return;
        }
    if(input_active_devices || input_active_frame || input_tick_timeline.active_valid ||
       input_assigned_active)
    {
        input_release_pending = 1;
        return;
    }
    input_frame_free(&input_legacy_pending);
    input_frame_free(&input_live_frame);
    input_timeline_free(&input_tick_timeline);
    input_tick_enabled = input_tick_applied = 0;
    if(input_recording) input_recording_stop(input_recording);
    input_recording = NULL;
    input_replay_stop(&input_replay);
    input_playback_selected = input_playback_context_current = 0;
    input_assigned_active = input_source_failed = 0;
    input_controlled_context = input_context_fresh = 0;
    for(player_index = 0; player_index < MAX_PLAYERS; ++player_index)
    {
        (free)(input_native_walks[player_index].samples);
        input_native_walks[player_index].samples = NULL;
        input_native_walks[player_index].sample_capacity = 0;
    }
    (free)(input_observation_shortcuts);
    (free)(input_projected_shortcuts);
    input_observation_shortcuts = NULL;
    input_projected_shortcuts = NULL;
    input_shortcut_capacity = 0;
    input_collection_failed = 0;
    input_release_pending = 0;
}

/*
 * Damon V. Caskey
 * 2026-11-30
 * Explicit player/device resets cancel both mutable delivery state and live
 * observations which have not yet become a detached source frame. Historical
 * frames remain intact and keep their original destination player indexes.
 */
void control_reset_player_input(int player_index, e_input_device device, int slot)
{
    if(player_index < 0 || player_index >= MAX_PLAYERS) return;
    if(!input_cancel_pending_device(player_index, device, slot))
    {
        borShutdown(1, "Unable to cancel pending player input.");
        return;
    }
    input_context_fresh = 0;
    player_input_reset_device(input_players[player_index], device, slot);
    input_cancel_active_native(player_index, device, slot);
}

void control_set_player_input(int player_index, s_player_input *input)
{
    if(player_index < 0 || player_index >= MAX_PLAYERS) return;
    if(input_players[player_index] == input) return;
    if(input_execution_reject()) return;
    if(!input_cancel_pending_device(player_index, INPUT_DEVICE_NONE, -1))
    {
        borShutdown(1, "Unable to replace pending player input.");
        return;
    }
    input_context_fresh = 0;
    /* Replacement can occur before a later player's staged batch is visited.
     * Cancel that old object's working events as well as its live observations,
     * so registering the object again cannot resurrect an obsolete batch. */
    player_input_reset(input_players[player_index]);
    input_cancel_active_native(player_index, INPUT_DEVICE_NONE, -1);
    input_checkpoint_invalidate_lifecycle();
    input_players[player_index] = input;
    if(!input) input_checkpoint_bind_controls(player_index, NULL);
    memset(&input_native_sources[player_index], 0, sizeof(input_native_sources[player_index]));
    memset(&input_preview_sources[player_index], 0, sizeof(input_preview_sources[player_index]));
    memset(&input_safe_blocks[player_index], 0, sizeof(input_safe_blocks[player_index]));
    memset(&input_preview_blocks[player_index], 0, sizeof(input_preview_blocks[player_index]));
    memset(input_consumed_keys[player_index], 0, sizeof(input_consumed_keys[player_index]));
    memset(input_consumed_controllers[player_index], 0, sizeof(input_consumed_controllers[player_index]));
    input_previous_processing[player_index] = input ? input->processing : 0;
    if(input_host_effects_allowed() && input && player_index == input_keyboard_player && !input->text_active)
        SDL_StopTextInput();
    if(!input)
    {
        if(input_host_effects_allowed() && player_index == input_keyboard_player) SDL_StopTextInput();
        if(input_host_effects_allowed() && player_index == input_mouse_player)
        {
            SDL_SetRelativeMouseMode(SDL_FALSE);
            SDL_ShowCursor(SDL_DISABLE);
        }
        input_release_unused_frames();
    }
}

void control_set_input_callbacks(player_input_callback early,
                                 player_input_callback normal, void *context)
{
    if(input_early_callback == early && input_normal_callback == normal &&
       input_callback_context == context) return;
    if(input_execution_reject()) return;
    if(input_early_callback != early || input_normal_callback != normal ||
       input_callback_context != context)
        input_checkpoint_invalidate_lifecycle();
    input_early_callback = early;
    input_normal_callback = normal;
    input_callback_context = context;
}

/* Damon V. Caskey - 2026-12-01
 * Composing native and applied checkpoints requires the same player owners.
 * Report mismatches without invoking the registration setters: repairing an
 * owner here would discard input and invalidate the very state being saved.
 */
int control_input_registration_matches(s_player_input *const *players,
    int numplayers, player_input_callback early, player_input_callback normal,
    void *context)
{
    int index;
    if(numplayers < 0 || numplayers > MAX_PLAYERS ||
       (numplayers && !players) || input_early_callback != early ||
       input_normal_callback != normal || input_callback_context != context)
        return 0;
    for(index = 0; index < MAX_PLAYERS; ++index)
        if(input_players[index] != (index < numplayers ? players[index] : NULL))
            return 0;
    return 1;
}

int control_input_get_owner(int device)
{
    if(device == INPUT_DEVICE_KEYBOARD) return input_keyboard_player;
    if(device == INPUT_DEVICE_MOUSE) return input_mouse_player;
    return -1;
}

/* Damon V. Caskey - 2026-12-01
 * Policy edits between simulation ticks must cancel older queued native
 * lifetimes, including completed taps, while retaining raw creator routes.
 * During admission the observer handles the active event. Nested polls can
 * still have collected older future input, which needs its own fence without
 * invalidating a continuously held source admitted by the current tick.
 */
int control_input_set_processing(int player_index, uint32_t processing)
{
    s_player_input *input;
    uint32_t changed, sources = 0;
    if(player_index < 0 || player_index >= MAX_PLAYERS ||
       !(input = input_players[player_index]) || !input->initialized ||
       (processing & ~((uint32_t)INPUT_PROCESS_ALL))) return 0;
    changed = input->processing ^ processing;
    if(changed & INPUT_PROCESS_GAME) sources |= INPUT_NATIVE_SOURCE_ALL;
    if(changed & INPUT_PROCESS_KEYBOARD_BINDINGS) sources |= INPUT_NATIVE_SOURCE_KEYBOARD;
    if(changed & INPUT_PROCESS_CONTROLLER)
        sources |= input_native_device_sources(INPUT_DEVICE_CONTROLLER, -1);
    if(sources && input_tick_enabled && !input_playback_selected &&
       input_execution != INPUT_EXECUTION_REPEAT)
    {
        int accepted = input_native_walk_active ?
            input_timeline_cancel_future_native(&input_tick_timeline, player_index, sources) :
            input_timeline_cancel_native(&input_tick_timeline, player_index, sources);
        if(!accepted) return 0;
    }
    if(changed) input_context_fresh = 0;
    return player_input_set_processing(input, processing);
}

static void input_block_held_keyboard(s_player_input *input)
{
    const s_input_device_state *devices = input_active_devices ?
        input_active_devices : &input_last_devices;
    int code;
    if(!input) return;
    for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code)
        if(devices->keyboard[code]) input->keys[code].game_blocked = 1;
}

int control_input_set_owner(int device, int player_index)
{
    int previous;
    if(player_index < -1 || player_index >= MAX_PLAYERS ||
       (player_index >= 0 && !input_players[player_index])) return 0;
    if(device != INPUT_DEVICE_KEYBOARD && device != INPUT_DEVICE_MOUSE) return 0;
    previous = control_input_get_owner(device);
    if(previous == player_index) return 1;
    if(previous >= 0 && input_players[previous])
    {
        control_reset_player_input(previous, device, -1);
        if(device == INPUT_DEVICE_KEYBOARD)
        {
            input_players[previous]->text_active = 0;
            input_block_held_keyboard(input_players[previous]);
        }
        else input_players[previous]->mouse_relative = 0;
    }
    if(device == INPUT_DEVICE_KEYBOARD)
    {
        if(input_host_effects_allowed()) SDL_StopTextInput();
        input_keyboard_player = player_index;
    }
    else
    {
        if(input_host_effects_allowed()) SDL_SetRelativeMouseMode(SDL_FALSE);
        input_mouse_player = player_index;
    }
    if(player_index >= 0)
    {
        control_reset_player_input(player_index, device, -1);
        if(device == INPUT_DEVICE_KEYBOARD)
        {
            input_players[player_index]->text_active = 0;
            input_block_held_keyboard(input_players[player_index]);
        }
        else
        {
            input_players[player_index]->mouse_relative = 0;
            if(input_host_effects_allowed())
                SDL_ShowCursor(input_players[player_index]->cursor_visible ? SDL_ENABLE : SDL_DISABLE);
        }
    }
    else if(device == INPUT_DEVICE_MOUSE && input_host_effects_allowed()) SDL_ShowCursor(SDL_DISABLE);
    return 1;
}

int control_input_set_text(int player_index, int enable)
{
    s_player_input *input;
    if(player_index < 0 || player_index >= MAX_PLAYERS ||
       player_index != input_keyboard_player || !(input = input_players[player_index])) return 0;
    input->text_active = enable != 0;
    if(input_host_effects_allowed())
    {
        if(input->text_active && input_window_focused) SDL_StartTextInput();
        else SDL_StopTextInput();
    }
    return 1;
}

int control_input_get_text(int player_index)
{
    return player_index >= 0 && player_index < MAX_PLAYERS &&
        player_index == input_keyboard_player && input_players[player_index] &&
        input_players[player_index]->text_active;
}

int control_input_set_mouse_mode(int player_index, int relative)
{
    s_player_input *input;
    if(player_index < 0 || player_index >= MAX_PLAYERS ||
       player_index != input_mouse_player || !(input = input_players[player_index])) return 0;
    if(input_controlled_context && relative && !input_relative_mouse_supported) return 0;
    if(input_host_effects_allowed() && SDL_SetRelativeMouseMode(relative ? SDL_TRUE : SDL_FALSE) < 0)
    {
        /* A live capability change cannot be reproduced by the descriptor's
         * fixed logical policy. Preserve gameplay, but fail its observer. */
        if(input_controlled_context) input_fail_recording();
        return 0;
    }
    control_reset_player_input(player_index, INPUT_DEVICE_MOUSE, -1);
    input->mouse_relative = relative != 0;
    if(!relative && input_host_effects_allowed())
        SDL_ShowCursor(input->cursor_visible ? SDL_ENABLE : SDL_DISABLE);
    return 1;
}

int control_input_get_mouse_mode(int player_index)
{
    return player_index >= 0 && player_index < MAX_PLAYERS &&
        player_index == input_mouse_player && input_players[player_index] &&
        input_players[player_index]->mouse_relative;
}

int control_input_set_cursor(int player_index, int visible)
{
    s_player_input *input;
    if(player_index < 0 || player_index >= MAX_PLAYERS ||
       player_index != input_mouse_player || !(input = input_players[player_index])) return 0;
    input->cursor_visible = visible != 0;
    if(!input->mouse_relative && input_host_effects_allowed())
        SDL_ShowCursor(visible ? SDL_ENABLE : SDL_DISABLE);
    return 1;
}

int control_input_get_cursor(int player_index)
{
    return player_index >= 0 && player_index < MAX_PLAYERS &&
        player_index == input_mouse_player && input_players[player_index] &&
        input_players[player_index]->cursor_visible;
}

/* Controllers follow existing configured device assignments. A player with
 * keyboard-only bindings may still use its corresponding controller slot in
 * a custom input script, before assigning any native game actions. */
static int input_controller_player(int slot, int player_index)
{
    int index, has_controller = 0;
    s_playercontrols *bindings = input_bindings[player_index];
    if(bindings)
        for(index = 0; index < JOY_MAX_INPUTS; ++index)
        {
            int code = bindings->settings[index];
            if(code > JOY_LIST_FIRST && code <= JOY_LIST_LAST)
            {
                has_controller = 1;
                if((code - JOY_LIST_FIRST - 1) / JOY_MAX_INPUTS == slot) return 1;
            }
        }
    return !has_controller && slot == player_index;
}

static void input_controller_change(int slot, uint64_t next, uint64_t ticks)
{
    uint64_t changed;
    int code, player_index;
    if(slot < 0 || slot >= JOY_LIST_TOTAL) return;
    changed = input_controller_physical[slot] ^ next;
    input_controller_physical[slot] = next;
    for(code = 0; code < JOY_MAX_INPUTS; ++code)
        if(changed & (UINT64_C(1) << code))
        {
            s_player_input_event event = {0};
            size_t observation_index;
            event.device = INPUT_DEVICE_CONTROLLER;
            event.device_index = slot;
            event.code = code;
            event.type = next & (UINT64_C(1) << code) ?
                INPUT_EVENT_CONTROLLER_PRESS : INPUT_EVENT_CONTROLLER_RELEASE;
            event.ticks = ticks;
            observation_index = input_observe_event(&event, 0);
            if(!input_window_focused) continue;
            for(player_index = 0; player_index < MAX_PLAYERS; ++player_index)
                if(input_controller_player(slot, player_index))
                    input_append(input_players[player_index], &event, observation_index);
        }
}

static void input_reset_event(int device, int slot, uint64_t ticks)
{
    int player_index;
    s_player_input_event event = {0};
    size_t observation_index;
    event.type = INPUT_EVENT_RESET;
    event.device = device;
    event.device_index = slot;
    event.ticks = ticks;
    observation_index = input_observe_event(&event, 0);
    for(player_index = 0; player_index < MAX_PLAYERS; ++player_index)
        if(device != INPUT_DEVICE_CONTROLLER || input_controller_player(slot, player_index))
            input_append(input_players[player_index], &event, observation_index);
}

/* Map absolute coordinates and motion through the same scene rectangle used
 * to draw the game. SDL positions use window units, which may differ from the
 * drawable pixels on a HiDPI display. Outside clicks retain their coordinates. */
static void input_pointer_position(s_player_input_event *event,
                                   double x, double y, double dx, double dy)
{
    int width = 0, height = 0, drawable_width = 0, drawable_height = 0;
    s_video_scene_rectangle rectangle;
    event->x = x;
    event->y = y;
    event->dx = dx;
    event->dy = dy;
    event->inside = 0;
    if(!window) return;
    SDL_GetWindowSize(window, &width, &height);
    SDL_GL_GetDrawableSize(window, &drawable_width, &drawable_height);
    if(video_scene_rectangle(stored_videomodes.hRes, stored_videomodes.vRes,
            drawable_width, drawable_height, stretch,
#ifdef ANDROID
            1, savedata.hwscale,
#else
            0, 0.0,
#endif
            &rectangle))
        event->inside = video_pointer_coordinates(&rectangle,
            stored_videomodes.hRes, stored_videomodes.vRes, width, height,
            drawable_width, drawable_height, x, y, dx, dy,
            &event->x, &event->y, &event->dx, &event->dy);
}

static int input_native_shortcut(const s_player_input_event *event,
                                unsigned char *shortcut_keys)
{
    if(event->type != INPUT_EVENT_KEY_PRESS) return 0;
    if(event->code == SDL_SCANCODE_RETURN &&
       (event->modifiers & (KMOD_LALT | KMOD_RALT)))
    {
        shortcut_keys[event->code] = 1;
        if(input_host_effects_allowed()) video_fullscreen_flip();
        return 1;
    }
    if(event->code == SDL_SCANCODE_F10)
    {
        if(input_host_effects_allowed()) borShutdown(0, DEFAULT_SHUTDOWN_MESSAGE);
        return 1;
    }
    return 0;
}

static void input_record_consumed(s_player_input *input, const s_player_input_event *event)
{
    int index = input->player_index;
    if(!event->handled || index < 0 || index >= MAX_PLAYERS) return;
    if(event->type >= INPUT_EVENT_KEY_PRESS && event->type <= INPUT_EVENT_KEY_REPEAT &&
       event->code >= 0 && event->code < PLAYER_INPUT_KEY_COUNT)
        input_consumed_keys[index][event->code] = 1;
    if(event->type >= INPUT_EVENT_CONTROLLER_PRESS && event->type <= INPUT_EVENT_CONTROLLER_HOLD &&
       event->device_index >= 0 && event->device_index < JOY_LIST_TOTAL &&
       event->code >= 0 && event->code < JOY_MAX_INPUTS)
        input_consumed_controllers[index][event->device_index] |= UINT64_C(1) << event->code;
}

static void input_dispatch_early(s_player_input *input,
                                s_player_input_event *event, void *context)
{
    int player_index = input->player_index;
    e_input_device device = event->device;
    uint64_t generation = input->device_generation[device];
    (void)context;
    if(control_input_execution_failed())
    {
        event->handled = 1;
        return;
    }
    if(event->type == INPUT_EVENT_KEY_RELEASE &&
       event->code >= 0 && event->code < PLAYER_INPUT_KEY_COUNT)
        input_shortcut_keys[event->code] = 0;
    if(input_early_callback) input_early_callback(input, event, input_callback_context);
    /* Hooks can replace/reset this delivery before the core resumes. Check
     * its original identity now so an obsolete event cannot execute a host
     * shortcut or record consumption against the replacement player. */
    if(control_input_execution_failed() ||
       !input->initialized || !input->dispatching || input->current_event != event ||
       input->player_index != player_index || player_index < 0 || player_index >= MAX_PLAYERS ||
       input_players[player_index] != input || input->device_generation[device] != generation)
    {
        event->handled = 1;
        return;
    }
    if(!event->handled && event->device == INPUT_DEVICE_KEYBOARD &&
       player_input_keyboard_allowed(input, event->code) &&
       input_native_shortcut(event, input_shortcut_keys))
    {
        event->handled = 1;
        if(input_native_walk_active && event->code == SDL_SCANCODE_RETURN)
        {
            size_t index = input_native_walks[input->player_index].observation_index;
            if(input_active_frame && index < input_active_frame->observation_count)
                input_observation_shortcuts[index] = 1;
        }
    }
    input_record_consumed(input, event);
}

static void input_dispatch_normal(s_player_input *input,
                                 s_player_input_event *event, void *context)
{
    int player_index = input->player_index;
    e_input_device device = event->device;
    uint64_t generation = input->device_generation[device];
    (void)context;
    if(control_input_execution_failed())
    {
        event->handled = 1;
        return;
    }
    if(input_normal_callback) input_normal_callback(input, event, input_callback_context);
    if(control_input_execution_failed() ||
       !input->initialized || !input->dispatching || input->current_event != event ||
       input->player_index != player_index || player_index < 0 || player_index >= MAX_PLAYERS ||
       input_players[player_index] != input || input->device_generation[device] != generation)
    {
        event->handled = 1;
        return;
    }
    input_record_consumed(input, event);
}

/* Damon V. Caskey - 2026-11-29
 * SDL device indices change as pads disconnect; instance IDs identify events.
 * Keep connected pads in their existing OpenBOR slots and reuse only free slots.
 */
static int joystick_slot_for_instance(SDL_JoystickID instance)
{
    int slot;
    if(instance < 0) return -1;
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
    {
        if(joystick[slot] && SDL_JoystickInstanceID(joystick[slot]) == instance)
            return slot;
    }
    return -1;
}

static int open_joystick_device(int device_index);

static void input_collect_sdl_event(const SDL_Event *source)
{
    s_player_input_event event = {0};
    s_player_input *owner = NULL;
    int slot, bit, host_suppressed = 0;
    size_t observation_index;
    uint64_t next;
    event.ticks = source->common.timestamp;
    if(source->type == SDL_WINDOWEVENT)
    {
        if(source->window.event == SDL_WINDOWEVENT_FOCUS_LOST)
        {
            input_window_focused = 0;
            input_observe_focus(event.ticks);
            SDL_StopTextInput();
            SDL_SetRelativeMouseMode(SDL_FALSE);
            input_reset_event(INPUT_DEVICE_NONE, -1, event.ticks);
        }
        else if(source->window.event == SDL_WINDOWEVENT_FOCUS_GAINED)
        {
            input_window_focused = 1;
            input_focus_regained = 1;
            input_observe_focus(event.ticks);
            if(control_input_get_text(input_keyboard_player)) SDL_StartTextInput();
            if(control_input_get_mouse_mode(input_mouse_player))
                SDL_SetRelativeMouseMode(SDL_TRUE);
        }
        return;
    }
    switch(source->type)
    {
        case SDL_KEYDOWN:
        case SDL_KEYUP:
            event.device = INPUT_DEVICE_KEYBOARD;
            event.code = source->key.keysym.scancode;
            event.keycode = source->key.keysym.sym;
            event.modifiers = source->key.keysym.mod;
            event.type = source->type == SDL_KEYUP ? INPUT_EVENT_KEY_RELEASE :
                source->key.repeat ? INPUT_EVENT_KEY_REPEAT : INPUT_EVENT_KEY_PRESS;
            if(event.code < 0 || event.code >= PLAYER_INPUT_KEY_COUNT) return;
            if(source->type == SDL_KEYUP) input_host_shortcut_keys[event.code] = 0;
            if(input_keyboard_player >= 0) owner = input_players[input_keyboard_player];
            if(!owner)
                host_suppressed = input_native_shortcut(&event, input_host_shortcut_keys);
            host_suppressed |= input_host_shortcut_keys[event.code] != 0;
            break;

        case SDL_TEXTINPUT:
        case SDL_TEXTEDITING:
            if(control_input_get_text(input_keyboard_player))
                owner = input_players[input_keyboard_player];
            event.device = INPUT_DEVICE_KEYBOARD;
            event.type = source->type == SDL_TEXTINPUT ?
                INPUT_EVENT_TEXT_INPUT : INPUT_EVENT_TEXT_EDITING;
            if(source->type == SDL_TEXTINPUT)
                memcpy(event.text, source->text.text, sizeof(event.text));
            else
            {
                memcpy(event.text, source->edit.text, sizeof(event.text));
                event.value = source->edit.start;
                event.length = source->edit.length;
            }
            event.text[sizeof(event.text) - 1] = '\0';
            break;

        case SDL_MOUSEMOTION:
            if(source->motion.which == SDL_TOUCH_MOUSEID) return;
            event.device = INPUT_DEVICE_MOUSE;
            event.type = INPUT_EVENT_MOUSE_MOVE;
            input_pointer_position(&event, source->motion.x, source->motion.y,
                                   source->motion.xrel, source->motion.yrel);
            if(input_mouse_player >= 0) owner = input_players[input_mouse_player];
            if(owner && owner->mouse_relative)
            {
                /* Camera motion uses device units independent of window
                 * scale; absolute cursor motion uses game-screen units. */
                event.dx = source->motion.xrel;
                event.dy = source->motion.yrel;
            }
            break;

        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            if(source->button.which == SDL_TOUCH_MOUSEID) return;
            event.device = INPUT_DEVICE_MOUSE;
            event.code = source->button.button;
            if(event.code < 1 || event.code >= PLAYER_INPUT_MOUSE_BUTTON_COUNT) return;
            event.type = source->type == SDL_MOUSEBUTTONDOWN ?
                INPUT_EVENT_MOUSE_BUTTON_PRESS : INPUT_EVENT_MOUSE_BUTTON_RELEASE;
            event.value = source->button.clicks;
            input_pointer_position(&event, source->button.x, source->button.y, 0.0, 0.0);
            if(input_mouse_player >= 0) owner = input_players[input_mouse_player];
            break;

        case SDL_MOUSEWHEEL:
        {
            int x, y;
            if(source->wheel.which == SDL_TOUCH_MOUSEID) return;
            event.device = INPUT_DEVICE_MOUSE;
            event.type = INPUT_EVENT_MOUSE_WHEEL;
            SDL_GetMouseState(&x, &y);
#if SDL_VERSION_ATLEAST(2, 26, 0)
            x = source->wheel.mouseX;
            y = source->wheel.mouseY;
#endif
            input_pointer_position(&event, x, y, 0.0, 0.0);
#if SDL_VERSION_ATLEAST(2, 0, 18)
            event.dx = source->wheel.preciseX;
            event.dy = source->wheel.preciseY;
#else
            event.dx = source->wheel.x;
            event.dy = source->wheel.y;
#endif
            if(source->wheel.direction == SDL_MOUSEWHEEL_FLIPPED)
            {
                event.dx = -event.dx;
                event.dy = -event.dy;
            }
            if(input_mouse_player >= 0) owner = input_players[input_mouse_player];
            break;
        }

        case SDL_JOYBUTTONDOWN:
        case SDL_JOYBUTTONUP:
            slot = joystick_slot_for_instance(source->jbutton.which);
            if(slot < 0 || source->jbutton.button >= joysticks[slot].NumButtons) return;
            bit = source->jbutton.button;
            next = input_controller_physical[slot] & ~(UINT64_C(1) << bit);
            if(source->type == SDL_JOYBUTTONDOWN) next |= UINT64_C(1) << bit;
            input_controller_change(slot, next, event.ticks);
            return;

        case SDL_JOYAXISMOTION:
            slot = joystick_slot_for_instance(source->jaxis.which);
            if(slot < 0 || source->jaxis.axis >= joysticks[slot].NumAxes) return;
            bit = joysticks[slot].NumButtons + 2 * source->jaxis.axis;
            next = input_controller_physical[slot] & ~(UINT64_C(3) << bit);
            if(source->jaxis.value < -T_AXIS) next |= UINT64_C(1) << bit;
            if(source->jaxis.value > T_AXIS) next |= UINT64_C(2) << bit;
            input_controller_change(slot, next, event.ticks);
            return;

        case SDL_JOYHATMOTION:
            slot = joystick_slot_for_instance(source->jhat.which);
            if(slot < 0 || source->jhat.hat >= joysticks[slot].NumHats) return;
            bit = joysticks[slot].NumButtons + 2 * joysticks[slot].NumAxes + 4 * source->jhat.hat;
            next = input_controller_physical[slot] & ~(UINT64_C(15) << bit);
            next |= (uint64_t)(source->jhat.value & 15) << bit;
            input_controller_change(slot, next, event.ticks);
            return;

        case SDL_JOYDEVICEREMOVED:
            slot = joystick_slot_for_instance(source->jdevice.which);
            if(slot >= 0)
            {
                input_reset_event(INPUT_DEVICE_CONTROLLER, slot, event.ticks);
                input_controller_physical[slot] = 0;
            }
            return;

        case SDL_APP_WILLENTERBACKGROUND:
            input_window_focused = 0;
            input_observe_focus(event.ticks);
            SDL_StopTextInput();
            SDL_SetRelativeMouseMode(SDL_FALSE);
            input_reset_event(INPUT_DEVICE_NONE, -1, event.ticks);
            return;
        default:
            return;
    }
    observation_index = input_observe_event(&event, host_suppressed);
    if(input_window_focused) input_append(owner, &event, observation_index);
}

int sdl_game_started  = 0;

extern int default_keys[MAX_BTN_NUM];
extern s_playercontrols default_control;

#ifdef ANDROID
extern int nativeWidth;
extern int nativeHeight;
static TouchStatus touch_info;
extern unsigned touchstates[MAXTOUCHB];

static void clear_android_touch(void)
{
    memset(&touch_info, 0, sizeof(touch_info));
    memset(touchstates, 0, sizeof(unsigned) * MAXTOUCHB);
}

/* Capture the logical mask immediately after each Android finger event.
 * Final snapshots alone cannot retain a tap released during the same poll. */
static void input_observe_touch(uint64_t ticks)
{
    s_input_observation observation = {0};
    int button;
    observation.type = INPUT_OBSERVATION_TOUCH;
    observation.ticks = ticks;
    observation.focused = input_window_focused;
    for(button = 0; button < MAXTOUCHB && button < JOY_MAX_INPUTS; ++button)
        if(touchstates[button]) observation.data.touch |= UINT64_C(1) << button;
    input_observe(&observation);
}
#endif

/*
Here is where we aquiring all joystick events
and map them to BOR's layout.  Currently support
up to 4 controllers.
*/
static void getPads(void)
{
	int i, j, x, axis;
	SDL_Event ev;
    if(input_execution == INPUT_EXECUTION_REPEAT) return;
	while(SDL_PollEvent(&ev))
	{
        input_collect_sdl_event(&ev);
#ifdef ANDROID
        /* Damon V. Caskey - 2026-11-20
         * Preserve native screen contents on the rendering thread before SDL
         * suspends the Android surface, and restore presentation on resume. */
        video_handle_event(&ev);
#endif
		switch(ev.type)
		{
			case SDL_KEYDOWN:
				lastkey = ev.key.keysym.scancode;
				break;
#ifdef ANDROID
			case SDL_APP_WILLENTERBACKGROUND:
				clear_android_touch();
				input_observe_touch(ev.common.timestamp);
				break;
			case SDL_WINDOWEVENT:
				if(ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
				{
					clear_android_touch();
					input_observe_touch(ev.common.timestamp);
				}
				break;
			case SDL_FINGERDOWN:
			{
				for(i=0; i<MAX_POINTERS; i++)
				{
					if(touch_info.pstatus[i] == TOUCH_STATUS_UP)
					{
						touch_info.pid[i] = ev.tfinger.fingerId;
						touch_info.px[i] = ev.tfinger.x*nativeWidth;
						touch_info.py[i] = ev.tfinger.y*nativeHeight;
						touch_info.pstatus[i] = TOUCH_STATUS_DOWN;

            // migration for White Dragon's vibration logic from SDLActivity.java
            if (is_touchpad_vibration_enabled() &&
                is_touch_area(touch_info.px[i], touch_info.py[i]))
            {
              jniutils_vibrate_device();
            }

						break;
					}
				}
				control_update_android_touch(&touch_info, MAX_POINTERS, NULL, NULL);
				input_observe_touch(ev.common.timestamp);
			}
				break;
			case SDL_FINGERUP:
			{
				for(i=0; i<MAX_POINTERS; i++)
				{
					if(touch_info.pstatus[i] == TOUCH_STATUS_DOWN
					   && touch_info.pid[i] == ev.tfinger.fingerId)
					{
						touch_info.pstatus[i] = TOUCH_STATUS_UP;
						break;
					}
				}
				control_update_android_touch(&touch_info, MAX_POINTERS, NULL, NULL);
				input_observe_touch(ev.common.timestamp);
			}
				break;
			case SDL_FINGERMOTION:
			{
				for(i=0; i<MAX_POINTERS; i++)
				{
					if(touch_info.pstatus[i] == TOUCH_STATUS_DOWN
					   && touch_info.pid[i] == ev.tfinger.fingerId)
					{
						touch_info.px[i] = ev.tfinger.x*nativeWidth;
						touch_info.py[i] = ev.tfinger.y*nativeHeight;
						touch_info.pstatus[i] = TOUCH_STATUS_DOWN;
						break;
					}
				}
				control_update_android_touch(&touch_info, MAX_POINTERS, NULL, NULL);
				input_observe_touch(ev.common.timestamp);
			}
				break;
#endif
			case SDL_QUIT:
				borShutdown(0, DEFAULT_SHUTDOWN_MESSAGE);
				break;

			case SDL_JOYBUTTONUP:
				for(i=0; i<JOY_LIST_TOTAL; i++)
				{
					if(joystick[i] && SDL_JoystickInstanceID(joystick[i]) == ev.jbutton.which)
					{
						if(joysticks[i].Type == JOY_TYPE_GAMEPARK)
						{
							if(ev.jbutton.button == 0 || ev.jbutton.button == 7 || ev.jbutton.button == 1) joysticks[i].Hats &= ~(JoystickBits[1]);
							if(ev.jbutton.button == 6 || ev.jbutton.button == 5 || ev.jbutton.button == 7) joysticks[i].Hats &= ~(JoystickBits[2]);
							if(ev.jbutton.button == 4 || ev.jbutton.button == 3 || ev.jbutton.button == 5) joysticks[i].Hats &= ~(JoystickBits[3]);
							if(ev.jbutton.button == 2 || ev.jbutton.button == 1 || ev.jbutton.button == 3) joysticks[i].Hats &= ~(JoystickBits[4]);
							if(ev.jbutton.button >= 8 && ev.jbutton.button <= 18) joysticks[i].Buttons &= ~(JoystickBits[ev.jbutton.button - 3]);
						}
						/*else
                        {
                            // add key flag from event
                            #ifdef ANDROID
                            joysticks[i].Buttons &= 0x00 << ev.jbutton.button;
                            #endif
                        }*/
					}
				}
				break;

			case SDL_JOYBUTTONDOWN:
				for(i=0; i<JOY_LIST_TOTAL; i++)
				{
					if (joystick[i] && SDL_JoystickInstanceID(joystick[i]) == ev.jbutton.which
					    && ev.jbutton.button < joysticks[i].NumButtons)
					{
						//printf("Button down: controller %i, button %i\n", i, ev.jbutton.button);
						lastjoy = 1 + i * JOY_MAX_INPUTS + ev.jbutton.button;

						// add key flag from event
						/*#ifdef ANDROID
						joysticks[i].Buttons |= 0x01 << ev.jbutton.button;
						#endif*/
					}
				}
				break;

			case SDL_JOYHATMOTION:
				for(i=0; i<JOY_LIST_TOTAL; i++)
				{
					if (joystick[i] && SDL_JoystickInstanceID(joystick[i]) == ev.jhat.which
					    && ev.jhat.hat < joysticks[i].NumHats)
					{
						int hatfirst = 1 + i * JOY_MAX_INPUTS + joysticks[i].NumButtons + 2*joysticks[i].NumAxes + 4*ev.jhat.hat;
						x = (joysticks[i].Hats >> (4*ev.jhat.hat)) & 0x0F; // hat's previous state
						if(ev.jhat.value & SDL_HAT_UP       && !(x & SDL_HAT_UP))       lastjoy = hatfirst;
						if(ev.jhat.value & SDL_HAT_RIGHT    && !(x & SDL_HAT_RIGHT))	lastjoy = hatfirst + 1;
						if(ev.jhat.value & SDL_HAT_DOWN     && !(x & SDL_HAT_DOWN))	    lastjoy = hatfirst + 2;
						if(ev.jhat.value & SDL_HAT_LEFT     && !(x & SDL_HAT_LEFT))	    lastjoy = hatfirst + 3;
						//if(lastjoy) fprintf(stderr, "SDL_JOYHATMOTION - Joystick %i Hat %i (Index %i)\n", i, ev.jhat.hat, lastjoy);

						// add key flag from event (0x01 0x02 0x04 0x08)
						#ifdef ANDROID
						if(ev.jhat.value & SDL_HAT_UP)      joysticks[i].Hats |= (u64)SDL_HAT_UP         << (ev.jhat.hat*4);
						if(ev.jhat.value & SDL_HAT_RIGHT)   joysticks[i].Hats |= (u64)SDL_HAT_RIGHT      << (ev.jhat.hat*4);
						if(ev.jhat.value & SDL_HAT_DOWN)    joysticks[i].Hats |= (u64)SDL_HAT_DOWN       << (ev.jhat.hat*4);
						if(ev.jhat.value & SDL_HAT_LEFT)    joysticks[i].Hats |= (u64)SDL_HAT_LEFT       << (ev.jhat.hat*4);
						#endif
					}
				}
				break;

			case SDL_JOYAXISMOTION:
				for(i=0; i<JOY_LIST_TOTAL; i++)
				{
					if (joystick[i] && SDL_JoystickInstanceID(joystick[i]) == ev.jaxis.which
					    && ev.jaxis.axis < joysticks[i].NumAxes)
					{
						int axisfirst = 1 + i * JOY_MAX_INPUTS + joysticks[i].NumButtons + 2*ev.jaxis.axis;
						x = (joysticks[i].Axes >> (2*ev.jaxis.axis)) & 0x03; // previous state of axis
						if(ev.jaxis.value <  -1*T_AXIS && !(x & 0x01))		lastjoy = axisfirst;
						if(ev.jaxis.value >     T_AXIS && !(x & 0x02))		lastjoy = axisfirst + 1;
						//if(lastjoy) fprintf(stderr, "SDL_JOYAXISMOTION - Joystick %i Axis %i = Position %i (Index %i)\n", i, ev.jaxis.axis, ev.jaxis.value, lastjoy);

						// add key flag from event
						#ifdef ANDROID
                        if(ev.jaxis.value < -1*T_AXIS)  { joysticks[i].Axes |= UINT64_C(1) << (ev.jaxis.axis*2); }
                        if(ev.jaxis.value >    T_AXIS)  { joysticks[i].Axes |= UINT64_C(2) << (ev.jaxis.axis*2); }
                        #endif
					}
				}
				break;

            // PLUG AND PLAY
            case SDL_JOYDEVICEADDED:
                {
                    int slot = open_joystick_device(ev.jdevice.which);
                    char buffer[MAX_BUFFER_LEN];
                    if(slot < 0) break;
                    get_now_string(buffer, MAX_BUFFER_LEN, TIMESTAMP_PATTERN);
                    numjoy = SDL_NumJoysticks();
                    printf("Joystick: \"%s\" connected at port: %d at %s\n",
                           get_joystick_name(joysticks[slot].Name), slot, buffer);
                }
                break;

            case SDL_JOYDEVICEREMOVED:
                {
                    int slot = joystick_slot_for_instance(ev.jdevice.which);
                    if(slot >= 0)
                    {
                        char buffer[MAX_BUFFER_LEN];
                        get_now_string(buffer, MAX_BUFFER_LEN, TIMESTAMP_PATTERN);
                        printf("Joystick: \"%s\" disconnected from port: %d at %s\n",
                               get_joystick_name(joysticks[slot].Name), slot, buffer);
                        close_joystick(slot);
                        numjoy = SDL_NumJoysticks();
                    }
                }
                break;

            default:
                break;
		}

	}

	if(joysticks[0].Type != JOY_TYPE_GAMEPARK)
	{
		// new PC joystick code - forget about SDL joystick events, just do a state check
		SDL_JoystickUpdate();
		for(i = 0; i < JOY_LIST_TOTAL; i++)
		{
			// reset state
			joysticks[i].Axes = joysticks[i].Hats = joysticks[i].Buttons = 0;
			if (joystick[i] == NULL) continue;

			// check buttons
			for(j = 0; j < joysticks[i].NumButtons; j++)
            {
                joysticks[i].Buttons |= (u64)SDL_JoystickGetButton(joystick[i], j) << j;
            }

			// check axes
			for(j = 0; j < joysticks[i].NumAxes; j++)
			{
				axis = SDL_JoystickGetAxis(joystick[i], j);
				if(axis < -1*T_AXIS)  { joysticks[i].Axes |= UINT64_C(1) << (j*2); }
				if(axis >    T_AXIS)  { joysticks[i].Axes |= UINT64_C(2) << (j*2); }
			}

			// check hats
			for(j = 0; j < joysticks[i].NumHats; j++)
            {
                //joysticks[i].Hats |= SDL_JoystickGetHat(joystick[i], j) << (j*4);

                Uint8 hat_value = SDL_JoystickGetHat(joystick[i], j);
                if(hat_value & SDL_HAT_UP)      joysticks[i].Hats |= (u64)SDL_HAT_UP     << (j*4);
                if(hat_value & SDL_HAT_RIGHT)   joysticks[i].Hats |= (u64)SDL_HAT_RIGHT  << (j*4);
                if(hat_value & SDL_HAT_DOWN)    joysticks[i].Hats |= (u64)SDL_HAT_DOWN   << (j*4);
                if(hat_value & SDL_HAT_LEFT)    joysticks[i].Hats |= (u64)SDL_HAT_LEFT   << (j*4);
            }

			// combine axis, hat, and button state into a single value
			joysticks[i].Data = joysticks[i].Buttons;
			if(joysticks[i].NumAxes)
				joysticks[i].Data |= joysticks[i].Axes << joysticks[i].NumButtons;
			if(joysticks[i].NumHats)
				joysticks[i].Data |= joysticks[i].Hats << (joysticks[i].NumButtons + 2*joysticks[i].NumAxes);

            /* Startup/virtual-device snapshots can change without a queued
             * transition. Reconcile after recording every explicit event so
             * fast down/up pairs retain their original order. */
            input_controller_change(i, joysticks[i].Data, SDL_GetTicks());
		}
	}

}

/*
Convert binary masked data to indexes
*/
static int flag_to_index(u64 flag)
{
	int index = 0;
	u64 bit = 1;
	while(!((bit<<index)&flag) && index<JOY_MAX_INPUTS-1) ++index;
	return index;
}

char* get_joystick_name(const char* name)
{
    if(!name || !*name) return JOY_UNKNOWN_NAME;
    return (char*)name;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Open a device index in a free logical slot. SDL startup events can repeat
 * a device already opened by a scan, so identify it before acquiring handles.
 * The packed input bank contains at most 64 bits: buttons, axes, then hats.
 */
static int open_joystick_device(int device_index)
{
    int slot, j, remaining;
    const char *name;
    SDL_Joystick *handle;
    SDL_JoystickID instance;

    if(input_execution_reject()) return -1;
    if(device_index < 0 || device_index >= SDL_NumJoysticks()) return -1;
    name = SDL_JoystickNameForIndex(device_index);
    if(name && strcmp(name, "Android Accelerometer") == 0) return -1;
    instance = SDL_JoystickGetDeviceInstanceID(device_index);
    if(instance < 0 || joystick_slot_for_instance(instance) >= 0) return -1;
    for(slot = 0; slot < JOY_LIST_TOTAL && joystick[slot]; ++slot) {}
    if(slot == JOY_LIST_TOTAL) return -1;

    handle = SDL_JoystickOpen(device_index);
    if(!handle)
    {
        printf("\nWarning: Unable to initialize joystick device %d! SDL Error: %s\n",
               device_index, SDL_GetError());
        return -1;
    }
    joystick[slot] = handle;
    reset_joystick_map(slot);
    joysticks[slot].NumButtons = MIN(MAX(SDL_JoystickNumButtons(handle), 0), JOY_MAX_INPUTS);
    remaining = JOY_MAX_INPUTS - joysticks[slot].NumButtons;
    joysticks[slot].NumAxes = MIN(MAX(SDL_JoystickNumAxes(handle), 0), remaining / 2);
    remaining -= 2 * joysticks[slot].NumAxes;
    joysticks[slot].NumHats = MIN(MAX(SDL_JoystickNumHats(handle), 0), remaining / 4);
    snprintf(joysticks[slot].Name, sizeof(joysticks[slot].Name), "%s", get_joystick_name(name));

    joystick_haptic[slot] = SDL_HapticOpenFromJoystick(handle);
    if(joystick_haptic[slot] && SDL_HapticRumbleInit(joystick_haptic[slot]) < 0)
    {
        printf("\nWarning: Unable to initialize rumble for joystick: %s in port: %d! SDL Error: %s\n",
               joysticks[slot].Name, slot, SDL_GetError());
    }
    for(j = 1; j <= JOY_MAX_INPUTS; ++j)
    {
        snprintf(joysticks[slot].KeyName[j], sizeof(joysticks[slot].KeyName[j]),
                 "%s", PC_GetJoystickKeyName(slot, j));
    }
    return slot;
}

void open_joystick(int device_index)
{
    open_joystick_device(device_index);
}

/* Scan physical indices without using them as logical player slots. */
void joystick_scan(int scan)
{
    int device_index, count = 0;
    if(!scan) return;
    if(input_execution_reject()) return;
    numjoy = SDL_NumJoysticks();
    for(device_index = 0; device_index < numjoy; ++device_index)
    {
        int slot = open_joystick_device(device_index);
        if(slot < 0) continue;
        ++count;
        if(scan != 2)
        {
            int rumble = joystick_haptic[slot] && SDL_HapticRumbleSupported(joystick_haptic[slot]);
            printf("%d. %s - %d axes, %d buttons, %d hat(s), rumble support: %s\n",
                   slot + 1, get_joystick_name(joysticks[slot].Name),
                   joysticks[slot].NumAxes, joysticks[slot].NumButtons,
                   joysticks[slot].NumHats, rumble ? "yes" : "no");
        }
    }
    if(scan != 2 && !count) printf("No Joystick(s) Found!\n");
}

void reset_joystick_map(int i)
{
    if(input_execution_reject()) return;
	memset(joysticks[i].Name,0,sizeof(joysticks[i].Name));
	memset(joysticks[i].KeyName,0,sizeof(joysticks[i].KeyName));
	joysticks[i].Type = 0;
	joysticks[i].NumHats = 0;
	joysticks[i].NumAxes = 0;
	joysticks[i].NumButtons = 0;
	joysticks[i].Hats = 0;
	joysticks[i].Axes = 0;
	joysticks[i].Buttons = 0;
	joysticks[i].Data = 0;
    set_default_joystick_keynames(i);
}

/*
Reset All data back to Zero and
destroy all SDL Joystick data.
*/
void control_exit()
{
	int i;

    if(input_execution_reject()) return;
    input_checkpoint_invalidate_lifecycle();
	for(i = 0; i < JOY_LIST_TOTAL; i++)
    {
		close_joystick(i);
	}
	usejoy = 0;
	numjoy = 0;
#ifdef ANDROID
	clear_android_touch();
#endif
    /* Teardown can follow the final player unregister. Closing a held pad
     * records its reset first, then releases unused native-only trace data. */
    input_release_unused_frames();
}

/*
Reset single joystick
*/
void close_joystick(int i)
{
	if(i < 0 || i >= JOY_LIST_TOTAL) return;
    if(input_execution_reject()) return;
	if(input_controller_physical[i])
        input_reset_event(INPUT_DEVICE_CONTROLLER, i, SDL_GetTicks());
    input_controller_physical[i] = 0;
	if(joystick_haptic[i] != NULL) SDL_HapticClose(joystick_haptic[i]);
	if(joystick[i] != NULL) SDL_JoystickClose(joystick[i]);
	joystick[i] = NULL;
	joystick_haptic[i] = NULL;
	reset_joystick_map(i);
}

/*
Create default values for joysticks if enabled.
Then scan for joysticks and update their data.
*/
void control_init(int joy_enable)
{
	int i;

	if(input_execution_reject()) return;
	control_exit();
	usejoy = joy_enable;

	//memset(joysticks, 0, sizeof(s_joysticks) * JOY_LIST_TOTAL);
	for(i = 0; i < JOY_LIST_TOTAL; i++)
	{
        joystick[i] = NULL;
        joystick_haptic[i] = NULL;
		reset_joystick_map(i);
	}
	joystick_scan(usejoy);

#ifdef ANDROID
	clear_android_touch();
#endif
}

void set_default_joystick_keynames(int i)
{
	int j;
	if(input_execution_reject()) return;
	for(j = 0; j < JOY_MAX_INPUTS + 1; j++)
	{
		// Kratus (20-04-21) rename all keys when disconnected
		// Kratus (10-2021) Added constants and automatic translation for some Joystick status
		if(j) strcpy(joysticks[i].KeyName[j], JOY_DISCONNECTED_NAME);
	}
}

char *control_getkeyname(unsigned int keycode)
{
	int i;
	for(i = 0; i < JOY_LIST_TOTAL; i++)
	{
		if((keycode >= (JOY_LIST_FIRST + 1 + (i * JOY_MAX_INPUTS))) && (keycode <= JOY_LIST_FIRST + JOY_MAX_INPUTS + (i * JOY_MAX_INPUTS)))
			return (char*)joysticks[i].KeyName[keycode - (JOY_LIST_FIRST + (i * JOY_MAX_INPUTS))];
	}

	if(keycode > SDLK_FIRST && keycode < SDLK_LAST)
		return JOY_GetKeyName(keycode);
	else
	if(keycode == CONTROL_NONE) // Kratus (20-04-21) value used to clear all keys
		return JOY_NONE_NAME; // Kratus (10-2021) Added constants and automatic translation for some Joystick status
	else
		return "...";
}

/*
Set global variable, which is used for
enabling and disabling all joysticks.
*/
int control_usejoy(int enable)
{
	if(input_execution_reject()) return -1;
	usejoy = enable;
	/* Damon V. Caskey - 2026-11-29
	 * The input menu may have initialized with pads disabled after their add
	 * events were consumed. Open missing devices while keeping occupied slots. */
	if(usejoy) joystick_scan(2);
	return 0;
}

#if ANDROID
/*
Get if touchscreen vibration is active
*/
int is_touchpad_vibration_enabled()
{
	return savedata.is_touchpad_vibration_enabled;
}
#endif

/*
Only used in openbor.c to get current status
of joystick usage.
*/
int control_getjoyenabled()
{
    if(input_execution == INPUT_EXECUTION_REPEAT)
    {
        return input_active_devices ? input_active_devices->controllers_enabled :
            input_safe_devices.controllers_enabled;
    }
    return usejoy;
}


void control_setkey(s_playercontrols * pcontrols, u64 flag, int key)
{
	int index;
	/* Damon V. Caskey - 2026-11-29: one binding addresses one logical bit. */
	if(!pcontrols || !flag || (flag & (flag - 1))) return;
    if(input_execution == INPUT_EXECUTION_REPEAT && pcontrols != &default_control)
    {
        for(index = 0; index < input_execution_player_count; ++index)
            if(pcontrols == input_execution_controls[index]) break;
        if(index == input_execution_player_count)
        {
            control_input_execution_fail();
            return;
        }
    }
	pcontrols->settings[flag_to_index(flag)] = key;
	pcontrols->keyflags = pcontrols->newkeyflags = 0;
    pcontrols->releasedkeyflags = pcontrols->cancelledkeyflags = 0;
}

#if ANDROID
/*
Android touch logic, the rest of the code is in android/jni/video.c,
maybe they'll be merged someday.
*/
extern float bx[MAXTOUCHB];
extern float by[MAXTOUCHB];
extern float br[MAXTOUCHB];
extern unsigned touchstates[MAXTOUCHB];
int hide_t = 5000;
void control_update_android_touch(TouchStatus *touch_info, int maxp, Uint8* keystate, Uint8* keystate_def)
{
	int i, j;
	float tx, ty, tr;
	float r[MAXTOUCHB];
	float dirx, diry, circlea, circleb, tan;

    if(input_execution_reject()) return;
	/* Touch input is composed as logical actions below, independently of
	 * saved keyboard/joystick bindings and SDL's read-only keyboard state.
	 * Damon V. Caskey - 2026-11-29 */
	(void)keystate;
	(void)keystate_def;
	if(!touch_info) return;
	maxp = MIN(MAX(maxp, 0), MAX_POINTERS);

	memset(touchstates, 0, sizeof(touchstates));

	for(j=0; j<MAXTOUCHB; j++)
	{
		r[j] = br[j]*br[j]*(1.5*1.5);
	}
	dirx = (bx[SDID_MOVERIGHT]+bx[SDID_MOVELEFT])/2.0;
	diry = (by[SDID_MOVEUP]+by[SDID_MOVEDOWN])/2.0;
	circlea = bx[SDID_MOVERIGHT]-dirx-br[SDID_MOVEUP];
	circleb = bx[SDID_MOVERIGHT]-dirx+br[SDID_MOVEUP]*1.5;
	circlea *= circlea;
	circleb *= circleb;
	#define tana 0.577350f
	#define tanb 1.732051f
	for (i=0; i<maxp; i++)
	{
		if(touch_info->pstatus[i] == TOUCH_STATUS_UP) continue;
		tx = touch_info->px[i]-dirx;
		ty = touch_info->py[i]-diry;
		tr = tx*tx + ty*ty;
		//direction button logic is different, check a ring instead of individual buttons
		if(tr>circlea && tr<=circleb)
		{
			if(tx<0)
			{
				tan = ty/tx;
				if(tan>=-tana && tan<=tana)
                {
					touchstates[SDID_MOVELEFT] = 1;
				}
				else if(tan<-tanb)
                {
					touchstates[SDID_MOVEDOWN] = 1;
				}
				else if(tan>tanb)
				{
					touchstates[SDID_MOVEUP] = 1;
				}
				else if(ty<0)
				{
					touchstates[SDID_MOVEUP] = touchstates[SDID_MOVELEFT] = 1;
				}
				else
				{
					touchstates[SDID_MOVELEFT] = touchstates[SDID_MOVEDOWN] = 1;
                }
			}
			else if(tx>0)
			{
				tan = ty/tx;
				if(tan>=-tana && tan<=tana)
                {
					touchstates[SDID_MOVERIGHT] = 1;
				}
				else if(tan<-tanb)
				{
					touchstates[SDID_MOVEUP] = 1;
				}
				else if(tan>tanb)
                {
					touchstates[SDID_MOVEDOWN] = 1;
				}
				else if(ty<0)
                {
					touchstates[SDID_MOVEUP] = touchstates[SDID_MOVERIGHT] = 1;
				}
				else
                {
					touchstates[SDID_MOVERIGHT] = touchstates[SDID_MOVEDOWN] = 1;
                }
			}
			else
			{
				if(ty>0)
				{
                    touchstates[SDID_MOVEDOWN] = 1;
				}
				else
				{
				    touchstates[SDID_MOVEUP] = 1;
                }
			}
		}
		//rest buttons
		for(j=0; j<MAXTOUCHB; j++)
		{
			if(j==SDID_MOVERIGHT || j==SDID_MOVEUP ||
				j==SDID_MOVELEFT || j==SDID_MOVEDOWN)
				continue;
			tx = touch_info->px[i]-bx[j];
			ty = touch_info->py[i]-by[j];
			tr = tx*tx + ty*ty;
			if(tr<=r[j])
            {
                touchstates[j] = 1;
            }
		}
	}
	#undef tana
	#undef tanb

	hide_t = timer_gettick() + 5000;


    return;
}

int is_touch_area(float x, float y)
{
	int j;
	float tx, ty, tr;
	float r[MAXTOUCHB];
	float dirx, diry, circlea, circleb, tan;

	for(j=0; j<MAXTOUCHB; j++)
	{
		r[j] = br[j]*br[j]*(1.5*1.5);
	}
	dirx = (bx[SDID_MOVERIGHT]+bx[SDID_MOVELEFT])/2.0;
	diry = (by[SDID_MOVEUP]+by[SDID_MOVEDOWN])/2.0;
	circlea = bx[SDID_MOVERIGHT]-dirx-br[SDID_MOVEUP];
	circleb = bx[SDID_MOVERIGHT]-dirx+br[SDID_MOVEUP]*1.5;
	circlea *= circlea;
	circleb *= circleb;
	#define tana 0.577350f
	#define tanb 1.732051f
    tx = x-dirx;
    ty = y-diry;
    tr = tx*tx + ty*ty;
    //direction button logic is different, check a ring instead of individual buttons
    if(tr>circlea && tr<=circleb)
    {
        if(tx<0)
        {
            tan = ty/tx;
            if(tan>=-tana && tan<=tana)
            {
                return 1;
            }
            else if(tan<-tanb)
            {
                return 1;
            }
            else if(tan>tanb)
            {
                return 1;
            }
            else if(ty<0)
            {
                return 1;
            }
            else
            {
                return 1;
            }
        }
        else if(tx>0)
        {
            tan = ty/tx;
            if(tan>=-tana && tan<=tana)
            {
                return 1;
            }
            else if(tan<-tanb)
            {
                return 1;
            }
            else if(tan>tanb)
            {
                return 1;
            }
            else if(ty<0)
            {
                return 1;
            }
            else
            {
                return 1;
            }
        }
        else
        {
            if(ty>0)
            {
                return 1;
            }
            else
            {
                return 1;
            }
        }
    }
    //rest buttons
    for(j=0; j<MAXTOUCHB; j++)
    {
        if(j==SDID_MOVERIGHT || j==SDID_MOVEUP ||
            j==SDID_MOVELEFT || j==SDID_MOVEDOWN)
            continue;
        tx = x-bx[j];
        ty = y-by[j];
        tr = tx*tx + ty*ty;
        if(tr<=r[j])
        {
            return 1;
        }
    }
	#undef tana
	#undef tanb

	return 0;
}
#endif

int keyboard_getlastkey()
{
		int i, ret;
		if(input_execution_reject()) return 0;
		ret = lastkey;
		lastkey = 0;
		for(i = 0; i < JOY_LIST_TOTAL; i++) joysticks[i].Buttons = 0;
		return ret;
}


// Scan input for newly-pressed keys.
// Return value:
// 0  = no key was pressed
// >0 = key code for pressed key
// <0 = error
int control_scankey()
{
	static unsigned ready = 0;
	unsigned k = 0, j = 0;

	if(input_execution_reject()) return -1;
	k = keyboard_getlastkey();
	j = lastjoy;
	lastjoy = 0;

	if(ready && (k || j))
	{
		ready = 0;
		if(k) return k;
		if(j) return JOY_LIST_FIRST+j;
		else return -1;
	}
	ready = (!k || !j);
	return 0;
}

/*
 * Damon V. Caskey
 * 2026-11-30
 * A native action may be supported by a fallback key and a controller or
 * touch button at the same time. Track those contributions separately so
 * cancelling one source cannot erase another source's genuine release.
 * Cancellation survives loading polls until inputrefresh consumes it.
 */
static uint32_t input_native_device_sources(e_input_device device, int slot)
{
    if(device == INPUT_DEVICE_NONE) return INPUT_NATIVE_SOURCE_ALL;
    if(device == INPUT_DEVICE_KEYBOARD) return INPUT_NATIVE_SOURCE_KEYBOARD;
    if(device == INPUT_DEVICE_CONTROLLER)
    {
        uint32_t sources = 0;
        int first = slot < 0 ? 0 : slot;
        int last = slot < 0 ? JOY_LIST_TOTAL : slot + 1;
        for(; first < last && first < JOY_LIST_TOTAL; ++first)
            if(first >= 0) sources |= INPUT_NATIVE_SOURCE_CONTROLLER(first);
        return sources;
    }
    return 0;
}

static uint64_t input_native_combined(const s_input_native_sources *sources)
{
    uint64_t combined = sources->keyboard | sources->touch;
    int slot;
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot) combined |= sources->controllers[slot];
    return combined;
}

static void input_block_native_sources(s_input_native_walk *walk,
    uint32_t sources, const s_player_input_event *fresh,
    const s_input_native_lifetimes *preserved)
{
    s_player_input *input = input_players[walk->player_index];
    int code, slot;
    if(sources & INPUT_NATIVE_SOURCE_KEYBOARD)
        for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code)
            if(walk->devices.keyboard[code] &&
               !(preserved && (preserved->keyboard[code / 64] & (UINT64_C(1) << (code % 64)))) &&
               !(fresh && fresh->type == INPUT_EVENT_KEY_PRESS && fresh->code == code) &&
               !(walk->compatibility && input && input->keys[code].raw_pressed &&
                 player_input_keyboard_allowed(input, code)))
            {
                walk->blocked.keyboard[code] = 1;
                if(input_native_walk_active && input) input->keys[code].game_blocked = 1;
            }
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
        if(sources & INPUT_NATIVE_SOURCE_CONTROLLER(slot))
        {
            uint64_t held = walk->devices.controllers[slot];
            if(preserved) held &= ~preserved->controllers[slot];
            if(fresh && fresh->type == INPUT_EVENT_CONTROLLER_PRESS &&
               fresh->device_index == slot)
                held &= ~(UINT64_C(1) << fresh->code);
            if(walk->compatibility && input)
            {
                uint64_t allowed = player_input_controller_allowed(input, slot);
                for(code = 0; code < JOY_MAX_INPUTS; ++code)
                    if(input->controllers[slot][code].raw_pressed &&
                       (allowed & (UINT64_C(1) << code)))
                        held &= ~(UINT64_C(1) << code);
            }
            walk->blocked.controllers[slot] |= held;
            if(input_native_walk_active && input)
                for(code = 0; code < JOY_MAX_INPUTS; ++code)
                    if(held & (UINT64_C(1) << code)) input->controllers[slot][code].game_blocked = 1;
        }
    if(sources & INPUT_NATIVE_SOURCE_TOUCH)
        walk->blocked.touch |= walk->devices.touch & ~(preserved ? preserved->touch : 0);
}

static void input_cancel_active_native(int player_index, e_input_device device,
                                      int slot)
{
    s_input_native_walk *walk;
    uint32_t sources;
    if(!input_native_walk_active || player_index < 0 || player_index >= MAX_PLAYERS)
        return;
    walk = &input_native_walks[player_index];
    sources = input_native_device_sources(device, slot);
    walk->pending_cancel |= sources;
    walk->discarded_sources |= sources;
    input_block_native_sources(walk, sources, NULL, NULL);
}

static int input_native_key_allowed(const s_input_native_walk *walk,
                                    const s_player_input *input, int code)
{
    return code >= SDLK_FIRST && code < SDLK_LAST &&
        !(walk->discarded_sources & INPUT_NATIVE_SOURCE_KEYBOARD) &&
        !walk->blocked.keyboard[code] && !walk->devices.keyboard_suppressed[code] &&
        (!input || player_input_keyboard_allowed(input, code));
}

/* Keep configured and fallback candidates separate until projection. A later
 * raw owner's shortcut can remove a configured key and expose a fallback. */
static void input_native_candidates(s_input_native_walk *walk,
                                    s_input_native_candidates *candidates)
{
    s_player_input *input = input_players[walk->player_index];
    s_playercontrols *controls = walk->controls;
    int action, slot, code;
    memset(candidates, 0, sizeof(*candidates));
    if(!controls || !walk->devices.focused) return;
    for(action = 0; action < JOY_MAX_INPUTS; ++action)
    {
        uint64_t flag = UINT64_C(1) << action;
        code = controls->settings[action];
        if(input_native_key_allowed(walk, input, code) && walk->devices.keyboard[code])
        {
            candidates->configured.keyboard |= flag;
            candidates->configured.keyboard_codes[action] = code;
        }
        if(walk->player_index == 0)
        {
            code = default_control.settings[action];
            if(input_native_key_allowed(walk, input, code) && walk->devices.keyboard[code])
            {
                candidates->fallback |= flag;
                candidates->fallback_codes[action] = code;
            }
        }
    }
    if(walk->devices.controllers_enabled)
        for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
        {
            uint64_t allowed = input ? player_input_controller_allowed(input, slot) : UINT64_MAX;
            uint64_t held = walk->devices.controllers[slot] & allowed &
                ~walk->blocked.controllers[slot];
            if(walk->discarded_sources & INPUT_NATIVE_SOURCE_CONTROLLER(slot)) held = 0;
            for(action = 0; action < JOY_MAX_INPUTS; ++action)
            {
                if(controls->settings[action] > JOY_LIST_FIRST &&
                   controls->settings[action] <= JOY_LIST_LAST)
                {
                    code = controls->settings[action] - JOY_LIST_FIRST - 1;
                    if(code / JOY_MAX_INPUTS == slot && (held & (UINT64_C(1) << (code % JOY_MAX_INPUTS))))
                    {
                        candidates->configured.controllers[slot] |= UINT64_C(1) << action;
                        candidates->configured.controller_codes[action] = code;
                    }
                }
            }
        }
    if(walk->player_index == 0 && !(walk->discarded_sources & INPUT_NATIVE_SOURCE_TOUCH) &&
       (!input || (input->processing & INPUT_PROCESS_GAME)))
        candidates->configured.touch = walk->devices.touch & ~walk->blocked.touch;
}

static int input_native_reserve_samples(s_input_native_walk *walk, size_t count)
{
    s_input_native_sample *grown;
    size_t capacity = walk->sample_capacity ? walk->sample_capacity : 8;
    if(count > SIZE_MAX / sizeof(*grown)) return 0;
    if(count <= walk->sample_capacity) return 1;
    while(capacity < count)
    {
        if(capacity > SIZE_MAX / sizeof(*grown) / 2)
        {
            capacity = count;
            break;
        }
        capacity *= 2;
    }
    grown = (realloc)(walk->samples, capacity * sizeof(*grown));
    if(!grown) return 0;
    walk->samples = grown;
    walk->sample_capacity = capacity;
    return 1;
}

static void input_native_capture(s_input_native_walk *walk,
    const s_player_input_event *event, const s_player_input_dispatch_result *result)
{
    s_input_native_sample *sample;
    s_player_input *input = input_players[walk->player_index];
    const s_player_input_event *fresh = result && result->native_admitted ? event : NULL;
    int code, slot;
    uint32_t cancelled = walk->pending_cancel | (input ? input->native_cancel_sources : 0);
    if(walk->sample_count >= walk->sample_capacity)
    {
        borShutdown(1, "Unable to retain native input admission.");
        return;
    }
    sample = &walk->samples[walk->sample_count++];
    memset(sample, 0, sizeof(*sample));
    sample->observation_index = walk->observation_index;
    sample->cancelled_sources = cancelled;
    if(walk->preserve_cancel_sources & INPUT_NATIVE_SOURCE_KEYBOARD)
        memcpy(sample->preserved.keyboard, walk->baseline_lifetimes.keyboard,
               sizeof(sample->preserved.keyboard));
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
        if(walk->preserve_cancel_sources & INPUT_NATIVE_SOURCE_CONTROLLER(slot))
            sample->preserved.controllers[slot] = walk->baseline_lifetimes.controllers[slot];
    if(walk->preserve_cancel_sources & INPUT_NATIVE_SOURCE_TOUCH)
        sample->preserved.touch = walk->baseline_lifetimes.touch;
    walk->preserve_cancel_sources = 0;
    walk->pending_cancel = 0;
    if(input) input->native_cancel_sources = 0;
    input_block_native_sources(walk, cancelled, fresh, &sample->preserved);
    if(event && result && !result->native_admitted)
    {
        if(event->device == INPUT_DEVICE_KEYBOARD && event->type >= INPUT_EVENT_KEY_PRESS &&
           event->type <= INPUT_EVENT_KEY_REPEAT)
            input_consumed_keys[walk->player_index][event->code] = 1;
        if(event->device == INPUT_DEVICE_CONTROLLER && event->type >= INPUT_EVENT_CONTROLLER_PRESS &&
           event->type <= INPUT_EVENT_CONTROLLER_HOLD)
            input_consumed_controllers[walk->player_index][event->device_index] |= UINT64_C(1) << event->code;
    }
    for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code)
    {
        uint64_t flag = UINT64_C(1) << (code % 64);
        if((cancelled & INPUT_NATIVE_SOURCE_KEYBOARD) &&
           !(sample->preserved.keyboard[code / 64] & flag))
            walk->baseline_lifetimes.keyboard[code / 64] &= ~flag;
        if(input_consumed_keys[walk->player_index][code])
        {
            sample->consumed_keyboard[code / 64] |= flag;
            walk->baseline_lifetimes.keyboard[code / 64] &= ~flag;
            walk->blocked.keyboard[code] = walk->devices.keyboard[code] != 0;
        }
        if(!walk->devices.keyboard[code])
        {
            walk->baseline_lifetimes.keyboard[code / 64] &= ~flag;
            walk->blocked.keyboard[code] = 0;
            if(input)
                input->keys[code].blocked = input->keys[code].game_blocked = 0;
        }
    }
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
    {
        sample->consumed_controllers[slot] = input_consumed_controllers[walk->player_index][slot];
        if(cancelled & INPUT_NATIVE_SOURCE_CONTROLLER(slot))
            walk->baseline_lifetimes.controllers[slot] &= sample->preserved.controllers[slot];
        walk->baseline_lifetimes.controllers[slot] &=
            walk->devices.controllers[slot] & ~sample->consumed_controllers[slot];
        walk->blocked.controllers[slot] |= sample->consumed_controllers[slot] & walk->devices.controllers[slot];
        walk->blocked.controllers[slot] &= walk->devices.controllers[slot];
        if(input)
            for(code = 0; code < JOY_MAX_INPUTS; ++code)
                if(!(walk->devices.controllers[slot] & (UINT64_C(1) << code)))
                    input->controllers[slot][code].blocked = input->controllers[slot][code].game_blocked = 0;
    }
    walk->blocked.touch &= walk->devices.touch;
    if(cancelled & INPUT_NATIVE_SOURCE_TOUCH)
        walk->baseline_lifetimes.touch &= sample->preserved.touch;
    walk->baseline_lifetimes.touch &= walk->devices.touch;
    memset(input_consumed_keys[walk->player_index], 0, sizeof(input_consumed_keys[walk->player_index]));
    memset(input_consumed_controllers[walk->player_index], 0, sizeof(input_consumed_controllers[walk->player_index]));
    input_native_candidates(walk, &sample->candidates);
}

static void input_native_observer(s_player_input *input,
    const s_player_input_event *event, const s_player_input_dispatch_result *result,
    void *context)
{
    s_input_native_walk *walk = context;
    ++walk->observed_routes;
    if(!input->initialized || !input->dispatching || input->current_event != event ||
       input->player_index != walk->player_index || input_players[walk->player_index] != input)
    {
        input_cancel_active_native(walk->player_index, INPUT_DEVICE_NONE, -1);
        return;
    }
    if(walk->compatibility)
    {
        if(event->handled || result->cancelled) input_record_consumed(input, event);
        return;
    }
    input_native_capture(walk, event, result);
}

static void input_native_close_observation(s_input_native_walk *walk)
{
    s_input_native_sample *sample;
    input_native_capture(walk, NULL, NULL);
    sample = &walk->samples[walk->sample_count - 1];
    memcpy(sample->closed_keyboard, walk->closed_keyboard, sizeof(sample->closed_keyboard));
    memcpy(sample->closed_controllers, walk->closed_controllers, sizeof(sample->closed_controllers));
    sample->closed_touch = walk->closed_touch;
    memset(walk->closed_keyboard, 0, sizeof(walk->closed_keyboard));
    memset(walk->closed_controllers, 0, sizeof(walk->closed_controllers));
    walk->closed_touch = 0;
}

static void input_native_capture_baseline(s_input_native_walk *walk)
{
    const s_input_native_sources *previous = &input_native_sources[walk->player_index];
    s_input_native_candidates *candidates;
    int action, slot;
    input_native_capture(walk, NULL, NULL);
    candidates = &walk->samples[walk->sample_count - 1].candidates;
    /* Process preexisting cancellation before a fresh unowned source arrives.
     * Baseline reconciliation cannot invent a press for a new player/binding
     * from a physical hold which has not yet been observed in this frame. */
    for(action = 0; action < JOY_MAX_INPUTS; ++action)
    {
        uint64_t flag = UINT64_C(1) << action;
        if(previous->controls != walk->controls || !(previous->keyboard & flag) ||
           previous->keyboard_codes[action] != candidates->configured.keyboard_codes[action])
            candidates->configured.keyboard &= ~flag;
        if(previous->controls != walk->controls || !(previous->keyboard & flag) ||
           previous->keyboard_codes[action] != candidates->fallback_codes[action])
            candidates->fallback &= ~flag;
        for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
            if(previous->controls != walk->controls || !(previous->controllers[slot] & flag) ||
               previous->controller_codes[action] != candidates->configured.controller_codes[action])
                candidates->configured.controllers[slot] &= ~flag;
    }
    candidates->configured.touch &= previous->controls == walk->controls ? previous->touch : 0;
}

static int input_native_reserve_shortcuts(size_t observations)
{
    unsigned char *marks;
    uint64_t *projected;
    size_t count;
    if(observations > SIZE_MAX - 2) return 0;
    count = observations + 2;
    if(count > SIZE_MAX / (INPUT_NATIVE_KEY_WORDS * sizeof(*projected))) return 0;
    if(count > input_shortcut_capacity)
    {
        marks = (realloc)(input_observation_shortcuts, count * sizeof(*marks));
        if(!marks) return 0;
        input_observation_shortcuts = marks;
        projected = (realloc)(input_projected_shortcuts,
            count * INPUT_NATIVE_KEY_WORDS * sizeof(*projected));
        if(!projected) return 0;
        input_projected_shortcuts = projected;
        input_shortcut_capacity = count;
    }
    memset(input_observation_shortcuts, 0, count * sizeof(*marks));
    return 1;
}

/* Native Alt+Return handling is decided by the captured keyboard owner.
 * Build its physical lifetime after all hooks, so a later owner cannot
 * invalidate an earlier player's separate plain Return tap or fallback key. */
static void input_native_project_shortcuts(const s_input_frame *frame)
{
    uint64_t current[INPUT_NATIVE_KEY_WORDS] = {0};
    size_t index;
    int code;
    for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code)
        if(input_safe_shortcuts[code]) current[code / 64] |= UINT64_C(1) << (code % 64);
    memcpy(input_projected_shortcuts + frame->observation_count * INPUT_NATIVE_KEY_WORDS,
           current, sizeof(current));
    for(index = 0; index < frame->observation_count; ++index)
    {
        const s_input_observation *observation = &frame->observations[index];
        if(observation->type == INPUT_OBSERVATION_EVENT)
        {
            const s_player_input_event *event = &observation->data.event;
            if(event->type == INPUT_EVENT_KEY_RELEASE)
                current[event->code / 64] &= ~(UINT64_C(1) << (event->code % 64));
            else if(input_observation_shortcuts[index])
                current[event->code / 64] |= UINT64_C(1) << (event->code % 64);
        }
        else if(observation->type == INPUT_OBSERVATION_SNAPSHOT)
            for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code)
                if(!observation->data.snapshot.keyboard[code])
                    current[code / 64] &= ~(UINT64_C(1) << (code % 64));
        memcpy(input_projected_shortcuts + index * INPUT_NATIVE_KEY_WORDS,
               current, sizeof(current));
    }
    memset(current, 0, sizeof(current));
    for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code)
    {
        if(!frame->devices.keyboard[code]) input_shortcut_keys[code] = 0;
        input_safe_shortcuts[code] = input_shortcut_keys[code];
        if(input_shortcut_keys[code]) current[code / 64] |= UINT64_C(1) << (code % 64);
    }
    memcpy(input_projected_shortcuts + (frame->observation_count + 1) * INPUT_NATIVE_KEY_WORDS,
           current, sizeof(current));
}

static void input_native_select(const s_input_native_walk *walk,
    const s_input_native_sample *sample, const uint64_t *shortcuts,
    s_input_native_sources *sources)
{
    uint64_t fallback = sample->candidates.fallback;
    int action, code;
    *sources = sample->candidates.configured;
    for(action = 0; action < JOY_MAX_INPUTS; ++action)
    {
        uint64_t flag = UINT64_C(1) << action;
        code = sources->keyboard_codes[action];
        if((sources->keyboard & flag) && (shortcuts[code / 64] & (UINT64_C(1) << (code % 64))))
            sources->keyboard &= ~flag;
        code = sample->candidates.fallback_codes[action];
        if((fallback & flag) && (shortcuts[code / 64] & (UINT64_C(1) << (code % 64))))
            fallback &= ~flag;
    }
    if(walk->player_index == 0 && !sources->keyboard)
    {
        sources->keyboard = fallback;
        memcpy(sources->keyboard_codes, sample->candidates.fallback_codes,
               sizeof(sources->keyboard_codes));
    }
    sources->controls = walk->controls;
}

static uint64_t input_native_edge_mask(const s_input_native_edges *edges, int released)
{
    uint64_t mask = released ? edges->touch_released : edges->touch_pressed;
    int code, slot;
    for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code)
        mask |= released ? edges->keyboard_released[code] : edges->keyboard_pressed[code];
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
        for(code = 0; code < JOY_MAX_INPUTS; ++code)
            mask |= released ? edges->controller_released[slot][code] : edges->controller_pressed[slot][code];
    return mask;
}

/* Interception cancels the active physical lifetime. Device/route resets
 * also discard completed taps from that source. An earlier completed tap
 * of the same key survives interception of a separate later press. */
static uint64_t input_native_cancel_sample(const s_input_native_sample *sample,
    s_input_native_sources *previous, s_input_native_edges *active,
    s_input_native_edges *completed)
{
    uint64_t discarded = 0;
    int action, code, slot;
    for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code)
    {
        int reset = (sample->cancelled_sources & INPUT_NATIVE_SOURCE_KEYBOARD) &&
            !(sample->preserved.keyboard[code / 64] & (UINT64_C(1) << (code % 64)));
        if(reset || (sample->consumed_keyboard[code / 64] & (UINT64_C(1) << (code % 64))))
        {
            discarded |= active->keyboard_pressed[code] | active->keyboard_released[code];
            active->keyboard_pressed[code] = active->keyboard_released[code] = 0;
            if(reset)
            {
                discarded |= completed->keyboard_pressed[code] | completed->keyboard_released[code];
                completed->keyboard_pressed[code] = completed->keyboard_released[code] = 0;
            }
            for(action = 0; action < JOY_MAX_INPUTS; ++action)
                if(previous->keyboard_codes[action] == code)
                    previous->keyboard &= ~(UINT64_C(1) << action);
        }
    }
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
        for(code = 0; code < JOY_MAX_INPUTS; ++code)
        {
            int reset = (sample->cancelled_sources & INPUT_NATIVE_SOURCE_CONTROLLER(slot)) &&
                !(sample->preserved.controllers[slot] & (UINT64_C(1) << code));
            if(reset || (sample->consumed_controllers[slot] & (UINT64_C(1) << code)))
            {
                discarded |= active->controller_pressed[slot][code] | active->controller_released[slot][code];
                active->controller_pressed[slot][code] = active->controller_released[slot][code] = 0;
                if(reset)
                {
                    discarded |= completed->controller_pressed[slot][code] | completed->controller_released[slot][code];
                    completed->controller_pressed[slot][code] = completed->controller_released[slot][code] = 0;
                }
                for(action = 0; action < JOY_MAX_INPUTS; ++action)
                    if(previous->controller_codes[action] == slot * JOY_MAX_INPUTS + code)
                        previous->controllers[slot] &= ~(UINT64_C(1) << action);
            }
        }
    if(sample->cancelled_sources & INPUT_NATIVE_SOURCE_TOUCH)
    {
        uint64_t retained = sample->preserved.touch;
        discarded |= (active->touch_pressed | active->touch_released |
            completed->touch_pressed | completed->touch_released) & ~retained;
        previous->touch &= retained;
        active->touch_pressed &= retained;
        active->touch_released &= retained;
        completed->touch_pressed &= retained;
        completed->touch_released &= retained;
    }
    return discarded;
}

static void input_native_close_lifetimes(const s_input_native_sample *sample,
    s_input_native_edges *active, s_input_native_edges *completed)
{
    int code, slot;
    for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code)
        if(sample->closed_keyboard[code / 64] & (UINT64_C(1) << (code % 64)))
        {
            completed->keyboard_pressed[code] |= active->keyboard_pressed[code];
            completed->keyboard_released[code] |= active->keyboard_released[code];
            active->keyboard_pressed[code] = active->keyboard_released[code] = 0;
        }
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
        for(code = 0; code < JOY_MAX_INPUTS; ++code)
            if(sample->closed_controllers[slot] & (UINT64_C(1) << code))
            {
                completed->controller_pressed[slot][code] |= active->controller_pressed[slot][code];
                completed->controller_released[slot][code] |= active->controller_released[slot][code];
                active->controller_pressed[slot][code] = active->controller_released[slot][code] = 0;
            }
    completed->touch_pressed |= active->touch_pressed & sample->closed_touch;
    completed->touch_released |= active->touch_released & sample->closed_touch;
    active->touch_pressed &= ~sample->closed_touch;
    active->touch_released &= ~sample->closed_touch;
}

static void input_native_project(s_input_native_walk *walk, size_t observations)
{
    s_input_native_sources previous = input_native_sources[walk->player_index];
    s_input_native_edges active = {0}, completed = {0};
    uint64_t cancelled = walk->controls ? walk->controls->cancelledkeyflags : 0;
    size_t index;
    int action, slot, code;
    if(!walk->controls) return;
    if(previous.controls != walk->controls) memset(&previous, 0, sizeof(previous));
    for(index = 0; index < walk->sample_count; ++index)
    {
        const s_input_native_sample *sample = &walk->samples[index];
        size_t origin = sample->observation_index;
        s_input_native_sources next;
        uint64_t old = input_native_combined(&previous), combined, rise, fall, pending;
        if(origin == INPUT_NATIVE_BASELINE) origin = observations;
        else if(origin == INPUT_FRAME_OBSERVATION_NONE) origin = observations + 1;
        cancelled |= input_native_cancel_sample(sample, &previous, &active, &completed);
        cancelled |= old & ~input_native_combined(&previous);
        old = input_native_combined(&previous);
        input_native_select(walk, sample,
            input_projected_shortcuts + origin * INPUT_NATIVE_KEY_WORDS, &next);
        combined = input_native_combined(&next);
        rise = combined & ~old;
        fall = old & ~combined;
        pending = input_native_edge_mask(&active, 0) | input_native_edge_mask(&completed, 0);
        for(action = 0; action < JOY_MAX_INPUTS; ++action)
        {
            uint64_t flag = UINT64_C(1) << action;
            if(next.keyboard & flag)
            {
                code = next.keyboard_codes[action];
                if(!(previous.keyboard & flag) || previous.keyboard_codes[action] != code)
                    active.keyboard_pressed[code] |= flag & (rise | pending);
            }
            if((previous.keyboard & flag) && (fall & flag))
                active.keyboard_released[previous.keyboard_codes[action]] |= flag;
            for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
            {
                if(next.controllers[slot] & flag)
                {
                    code = next.controller_codes[action] % JOY_MAX_INPUTS;
                    if(!(previous.controllers[slot] & flag) ||
                       previous.controller_codes[action] != next.controller_codes[action])
                        active.controller_pressed[slot][code] |= flag & (rise | pending);
                }
                if((previous.controllers[slot] & flag) && (fall & flag))
                    active.controller_released[slot][previous.controller_codes[action] % JOY_MAX_INPUTS] |= flag;
            }
        }
        active.touch_pressed |= next.touch & ~previous.touch & (rise | pending);
        active.touch_released |= previous.touch & fall;
        previous = next;
        input_native_close_lifetimes(sample, &active, &completed);
    }
    walk->controls->keyflags = input_native_combined(&previous);
    walk->controls->newkeyflags = input_native_edge_mask(&active, 0) | input_native_edge_mask(&completed, 0);
    walk->controls->releasedkeyflags = input_native_edge_mask(&active, 1) | input_native_edge_mask(&completed, 1);
    walk->controls->cancelledkeyflags = cancelled & ~walk->controls->keyflags & ~walk->controls->releasedkeyflags;
    walk->controls->kb_break = 0;
    input_native_sources[walk->player_index] = previous;
    input_preview_sources[walk->player_index] = previous;
    input_safe_blocks[walk->player_index] = walk->blocked;
    input_preview_blocks[walk->player_index] = walk->blocked;
    input_previous_processing[walk->player_index] = input_players[walk->player_index] ?
        input_players[walk->player_index]->processing : 0;
}

static void input_native_focus(s_input_native_walk *walk, int focused)
{
    if(walk->devices.focused && !focused)
    {
        walk->pending_cancel |= INPUT_NATIVE_SOURCE_ALL;
        memset(walk->fresh_keyboard, 0, sizeof(walk->fresh_keyboard));
        memset(walk->fresh_controllers, 0, sizeof(walk->fresh_controllers));
        walk->fresh_touch = 0;
    }
    if(!walk->devices.focused && focused)
        input_block_native_sources(walk, INPUT_NATIVE_SOURCE_ALL, NULL, NULL);
    walk->devices.focused = focused;
}

static void input_native_controller_policy(s_input_native_walk *walk, int enabled)
{
    if(walk->devices.controllers_enabled && !enabled)
        walk->pending_cancel |= INPUT_NATIVE_SOURCE_ALL &
            ~(INPUT_NATIVE_SOURCE_KEYBOARD | INPUT_NATIVE_SOURCE_TOUCH);
    walk->devices.controllers_enabled = enabled;
}

static void input_native_snapshot(s_input_native_walk *walk,
                                  const s_input_device_state *devices)
{
    s_player_input *input = input_players[walk->player_index];
    int code, slot;
    input_native_focus(walk, devices->focused);
    input_native_controller_policy(walk, devices->controllers_enabled);
    for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code)
        if(walk->devices.keyboard[code] && !devices->keyboard[code])
            walk->closed_keyboard[code / 64] |= UINT64_C(1) << (code % 64);
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
        walk->closed_controllers[slot] |= walk->devices.controllers[slot] & ~devices->controllers[slot];
    walk->closed_touch |= walk->devices.touch & ~devices->touch;
    walk->devices = *devices;
    if(devices->focus_regained && !walk->saw_focus_regain)
        walk->focus_regain_pending = 1;
    if(walk->focus_regain_pending)
    {
        for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code)
            if(devices->keyboard[code] &&
               !(walk->fresh_keyboard[code / 64] & (UINT64_C(1) << (code % 64))) &&
               !(walk->compatibility && input && input->keys[code].raw_pressed))
            {
                walk->blocked.keyboard[code] = 1;
                if(input) input->keys[code].game_blocked = 1;
                input_consumed_keys[walk->player_index][code] = 1;
            }
        for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
            for(code = 0; code < JOY_MAX_INPUTS; ++code)
                if((devices->controllers[slot] & (UINT64_C(1) << code)) &&
                   !(walk->fresh_controllers[slot] & (UINT64_C(1) << code)) &&
                   !(walk->compatibility && input && input->controllers[slot][code].raw_pressed))
                {
                    walk->blocked.controllers[slot] |= UINT64_C(1) << code;
                    if(input) input->controllers[slot][code].game_blocked = 1;
                    input_consumed_controllers[walk->player_index][slot] |= UINT64_C(1) << code;
                }
        walk->blocked.touch |= devices->touch & ~walk->fresh_touch;
        walk->saw_focus_regain = 1;
        walk->focus_regain_pending = 0;
    }
    input_block_native_sources(walk, walk->discarded_sources, NULL, NULL);
}

static void input_native_observation(s_input_native_walk *walk,
    const s_input_observation *observation, int controllers_enabled)
{
    const s_player_input_event *event;
    uint64_t flag;
    int slot;
    input_native_controller_policy(walk, controllers_enabled);
    input_native_focus(walk, observation->focused);
    walk->devices.ticks = observation->ticks;
    switch(observation->type)
    {
        case INPUT_OBSERVATION_EVENT:
            event = &observation->data.event;
            if(event->type == INPUT_EVENT_KEY_PRESS || event->type == INPUT_EVENT_KEY_REPEAT)
            {
                if(event->type == INPUT_EVENT_KEY_PRESS && observation->focused)
                    walk->fresh_keyboard[event->code / 64] |= UINT64_C(1) << (event->code % 64);
                else if(event->type == INPUT_EVENT_KEY_REPEAT && walk->focus_regain_pending &&
                        !(walk->fresh_keyboard[event->code / 64] & (UINT64_C(1) << (event->code % 64))))
                {
                    walk->blocked.keyboard[event->code] = 1;
                    if(input_players[walk->player_index])
                        input_players[walk->player_index]->keys[event->code].game_blocked = 1;
                }
                walk->devices.keyboard[event->code] = 1;
                walk->devices.keyboard_suppressed[event->code] = observation->host_suppressed;
            }
            else if(event->type == INPUT_EVENT_KEY_RELEASE)
            {
                if(walk->devices.keyboard[event->code])
                    walk->closed_keyboard[event->code / 64] |= UINT64_C(1) << (event->code % 64);
                walk->devices.keyboard[event->code] = 0;
                walk->devices.keyboard_suppressed[event->code] = 0;
            }
            else if(event->type == INPUT_EVENT_CONTROLLER_PRESS)
            {
                walk->devices.controllers[event->device_index] |= UINT64_C(1) << event->code;
                if(observation->focused)
                    walk->fresh_controllers[event->device_index] |= UINT64_C(1) << event->code;
            }
            else if(event->type == INPUT_EVENT_CONTROLLER_RELEASE)
            {
                flag = UINT64_C(1) << event->code;
                walk->closed_controllers[event->device_index] |= walk->devices.controllers[event->device_index] & flag;
                walk->devices.controllers[event->device_index] &= ~flag;
            }
            else if(event->type == INPUT_EVENT_RESET)
            {
                walk->pending_cancel |= input_native_device_sources(event->device, event->device_index);
                if(event->device == INPUT_DEVICE_CONTROLLER)
                    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
                        if(event->device_index < 0 || slot == event->device_index)
                        {
                            walk->closed_controllers[slot] |= walk->devices.controllers[slot];
                            walk->devices.controllers[slot] = 0;
                        }
            }
            break;
        case INPUT_OBSERVATION_TOUCH:
            if(observation->focused)
                walk->fresh_touch |= observation->data.touch & ~walk->devices.touch;
            walk->closed_touch |= walk->devices.touch & ~observation->data.touch;
            walk->devices.touch = observation->data.touch;
            break;
        case INPUT_OBSERVATION_SNAPSHOT:
            input_native_snapshot(walk, &observation->data.snapshot);
            break;
        case INPUT_OBSERVATION_FOCUS:
            if(observation->focused)
            {
                walk->saw_focus_regain = walk->focus_regain_pending = 1;
                memset(walk->fresh_keyboard, 0, sizeof(walk->fresh_keyboard));
                memset(walk->fresh_controllers, 0, sizeof(walk->fresh_controllers));
                walk->fresh_touch = 0;
            }
            break;
        default:
            break;
    }
    input_block_native_sources(walk, walk->discarded_sources, NULL, NULL);
}

static size_t input_native_raw_holds(const s_player_input *input)
{
    size_t held = 0;
    int code, slot;
    if(!input) return 0;
    for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code) held += input->keys[code].raw != 0;
    for(code = 1; code < PLAYER_INPUT_MOUSE_BUTTON_COUNT; ++code) held += input->mouse_buttons[code].raw != 0;
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
        for(code = 0; code < JOY_MAX_INPUTS; ++code) held += input->controllers[slot][code].raw != 0;
    return held;
}

static int input_native_prepare(s_playercontrols **controls, int numplayers,
    const s_input_frame *frame, const s_input_tick_fence *fences, size_t fence_count)
{
    size_t routes[MAX_PLAYERS] = {0}, last[MAX_PLAYERS];
    int compatibility[MAX_PLAYERS] = {0};
    size_t index;
    int player;
    for(player = 0; player < MAX_PLAYERS; ++player) last[player] = INPUT_FRAME_OBSERVATION_NONE;
    for(index = 0; index < frame->event_count; ++index)
    {
        const s_input_frame_event *record = &frame->events[index];
        player = record->player_index;
        ++routes[player];
        if(record->observation_index == INPUT_FRAME_OBSERVATION_NONE)
            compatibility[player] = 1;
        else
        {
            if(last[player] != INPUT_FRAME_OBSERVATION_NONE && record->observation_index < last[player])
                return 0;
            last[player] = record->observation_index;
        }
    }
    if(!input_native_reserve_shortcuts(frame->observation_count)) return 0;
    for(player = 0; player < MAX_PLAYERS; ++player)
    {
        s_input_native_walk *walk = &input_native_walks[player];
        const s_input_native_sources *previous = &input_native_sources[player];
        s_input_native_sample *samples = walk->samples;
        size_t capacity = walk->sample_capacity, count = input_native_raw_holds(input_players[player]);
        int action, slot;
        if(routes[player] > (SIZE_MAX - count - 5) / 2) return 0;
        count += routes[player] * 2 + 5;
        if(frame->observation_count > SIZE_MAX - count) return 0;
        count += frame->observation_count;
        for(index = 0; index < fence_count; ++index)
            if(fences[index].player_index == player)
            {
                if(count == SIZE_MAX) return 0;
                ++count;
            }
        memset(walk, 0, sizeof(*walk));
        walk->samples = samples;
        walk->sample_capacity = capacity;
        if(!input_native_reserve_samples(walk, count)) return 0;
        walk->player_index = player;
        walk->controls = player < numplayers ? controls[player] : NULL;
        walk->input = input_players[player];
        walk->devices = input_safe_devices;
        walk->blocked = input_safe_blocks[player];
        walk->first_route_sequence = walk->input ? walk->input->next_queued_sequence : 0;
        walk->compatibility = compatibility[player] || !frame->observation_count ||
            (walk->input && walk->input->event_count != 0);
        walk->observation_index = INPUT_NATIVE_BASELINE;
        if(previous->controls == walk->controls)
        {
            walk->baseline_lifetimes.touch = previous->touch;
            for(action = 0; action < JOY_MAX_INPUTS; ++action)
            {
                uint64_t flag = UINT64_C(1) << action;
                int code = previous->keyboard_codes[action];
                if(previous->keyboard & flag)
                    walk->baseline_lifetimes.keyboard[code / 64] |= UINT64_C(1) << (code % 64);
                code = previous->controller_codes[action] % JOY_MAX_INPUTS;
                for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
                    if(previous->controllers[slot] & flag)
                        walk->baseline_lifetimes.controllers[slot] |= UINT64_C(1) << code;
            }
        }
    }
    return 1;
}

/* Pending timeline fences cancel only the history before their source
 * boundary. Unlike an explicit reset inside a running callback, they must
 * leave later fresh physical observations eligible in this same tick. */
static void input_native_queue_fence(s_input_native_walk *walk,
                                    const s_input_tick_fence *fence)
{
    s_player_input *input = input_players[walk->player_index];
    uint32_t ordinary = walk->pending_cancel | (input ? input->native_cancel_sources : 0);
    /* Preservation belongs only to this future-history fence. Focus, device,
     * or creator cancellation already pending at the boundary takes priority. */
    walk->preserve_cancel_sources = fence->preserve_baseline ?
        fence->native_sources & ~ordinary : 0;
    walk->pending_cancel |= fence->native_sources;
}

static void input_native_apply_fences(s_input_native_walk *walk,
    const s_input_tick_fence *fences, size_t fence_count, size_t *cursor, size_t offset)
{
    while(*cursor < fence_count && fences[*cursor].observation_offset <= offset)
    {
        const s_input_tick_fence *fence = &fences[(*cursor)++];
        if(fence->player_index == walk->player_index)
        {
            input_native_queue_fence(walk, fence);
            walk->observation_index = offset ? offset - 1 : INPUT_NATIVE_BASELINE;
            input_native_capture(walk, NULL, NULL);
        }
    }
}

static void input_apply_native_frame(const s_input_frame *frame, uint64_t time,
    const s_input_tick_fence *fences, size_t fence_count)
{
    s_input_device_state current = frame->devices;
    int player;
    input_active_devices = &current;
    input_native_walk_active = 1;
    for(player = 0; player < MAX_PLAYERS; ++player)
        input_native_walks[player].boundary = input_native_walks[player].input ?
            input_native_walks[player].input->next_queued_sequence : 0;
    for(player = 0; player < MAX_PLAYERS; ++player)
    {
        s_input_native_walk *walk = &input_native_walks[player];
        size_t index, route = 0, checkpoint = 0, fence_cursor = 0;
        uint64_t sequence = walk->first_route_sequence;
        int dispatch = walk->input && input_players[player] == walk->input &&
            player_input_dispatch_begin(walk->input, walk->boundary, time, current.ticks);
        input_block_native_sources(walk,
            walk->pending_cancel | (input_players[player] ? input_players[player]->native_cancel_sources : 0), NULL, NULL);
        input_native_capture_baseline(walk);
        if(walk->compatibility)
        {
            walk->observation_index = INPUT_FRAME_OBSERVATION_NONE;
            if(dispatch)
                player_input_dispatch_step(walk->input, walk->boundary,
                    input_dispatch_early, input_dispatch_normal, input_native_observer, walk);
        }
        else for(index = 0; index < frame->observation_count; ++index)
        {
            size_t expected = 0;
            int enabled;
            const s_input_observation *observation = &frame->observations[index];
            input_native_apply_fences(walk, fences, fence_count, &fence_cursor, index);
            while(checkpoint < frame->observation_count &&
                  (checkpoint < index || frame->observations[checkpoint].type != INPUT_OBSERVATION_SNAPSHOT))
                ++checkpoint;
            enabled = checkpoint < frame->observation_count ?
                frame->observations[checkpoint].data.snapshot.controllers_enabled : current.controllers_enabled;
            walk->observation_index = index;
            walk->observed_routes = 0;
            input_native_observation(walk, observation, enabled);
            while(route < frame->event_count)
            {
                const s_input_frame_event *record = &frame->events[route];
                if(record->player_index != player) { ++route; continue; }
                if(record->observation_index != index) break;
                ++expected;
                ++sequence;
                ++route;
            }
            if(expected && dispatch && input_players[player] == walk->input)
                player_input_dispatch_step(walk->input, sequence,
                    input_dispatch_early, input_dispatch_normal, input_native_observer, walk);
            if(expected && !walk->observed_routes && observation->type == INPUT_OBSERVATION_EVENT)
            {
                s_player_input_dispatch_result cancelled = {0};
                cancelled.cancelled = 1;
                input_native_capture(walk, &observation->data.event, &cancelled);
            }
            input_native_close_observation(walk);
        }
        if(!walk->compatibility)
            input_native_apply_fences(walk, fences, fence_count, &fence_cursor, frame->observation_count);
        walk->observation_index = INPUT_FRAME_OBSERVATION_NONE;
        input_native_snapshot(walk, &current);
        if(walk->compatibility)
        {
            /* Empty continuation has no source chronology to walk. Its
             * boundary fences block the carried held state before HOLD. */
            for(index = 0; index < fence_count; ++index)
                if(fences[index].player_index == player)
                {
                    input_native_queue_fence(walk, &fences[index]);
                    input_native_capture(walk, NULL, NULL);
                }
        }
        if(dispatch)
            player_input_dispatch_end(walk->input,
                input_dispatch_early, input_dispatch_normal, input_native_observer, walk);
        input_native_close_observation(walk);
    }
    /* A later player's hook may cancel an earlier player's accepted sources.
     * Capture those final policy changes before publishing any native masks. */
    for(player = 0; player < MAX_PLAYERS; ++player)
    {
        s_input_native_walk *walk = &input_native_walks[player];
        walk->observation_index = INPUT_FRAME_OBSERVATION_NONE;
        input_native_capture(walk, NULL, NULL);
    }
    input_native_project_shortcuts(frame);
    for(player = 0; player < MAX_PLAYERS; ++player)
        input_native_project(&input_native_walks[player], frame->observation_count);
    input_safe_devices = current;
    input_last_devices = current;
    input_native_walk_active = 0;
    input_active_devices = NULL;
}

static void input_finish_native(int player_index, s_playercontrols *controls,
    s_player_input *input, const s_input_native_sources *next, uint64_t combined,
    const uint64_t controller_allowed[JOY_LIST_TOTAL],
    const s_input_device_state *devices, const s_input_native_blocks *blocked)
{
    s_input_native_sources *previous = &input_preview_sources[player_index];
    uint64_t valid_releases = 0, old = previous->keyboard | previous->touch;
    uint64_t cancelled_sources = input ? input->native_cancel_sources : 0;
    int action, slot;
    if(previous->controls != controls)
    {
        memset(previous, 0, sizeof(*previous));
        old = 0;
    }
    for(slot = 0; slot < JOY_LIST_TOTAL; ++slot) old |= previous->controllers[slot];
    for(action = 0; action < JOY_MAX_INPUTS; ++action)
    {
        uint64_t flag = UINT64_C(1) << action;
        int code = previous->keyboard_codes[action];
        if((previous->keyboard & flag) && !(next->keyboard & flag) &&
           devices->focused && !(cancelled_sources & INPUT_NATIVE_SOURCE_KEYBOARD) &&
           code >= 0 && code < PLAYER_INPUT_KEY_COUNT &&
           !input_consumed_keys[player_index][code] && !input_shortcut_keys[code] &&
           !devices->keyboard_suppressed[code] && !blocked->keyboard[code] &&
           (!input || player_input_keyboard_allowed(input, code)))
            valid_releases |= flag;
        for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
        {
            code = previous->controller_codes[action] % JOY_MAX_INPUTS;
            if((previous->controllers[slot] & flag) && !(next->controllers[slot] & flag) &&
               devices->focused && devices->controllers_enabled &&
               !(cancelled_sources & INPUT_NATIVE_SOURCE_CONTROLLER(slot)) &&
               !(input_consumed_controllers[player_index][slot] & (UINT64_C(1) << code)) &&
               (controller_allowed[slot] & (UINT64_C(1) << code)))
                valid_releases |= flag;
        }
        if((previous->touch & flag) && !(next->touch & flag) && devices->focused &&
           !(cancelled_sources & INPUT_NATIVE_SOURCE_TOUCH) &&
           !(blocked->touch & flag) &&
           (!input || (input->processing & INPUT_PROCESS_GAME)))
            valid_releases |= flag;
    }
    controls->cancelledkeyflags =
        (controls->cancelledkeyflags | (old & ~combined & ~valid_releases)) &
        ~combined & ~valid_releases;
    controls->releasedkeyflags = old & ~combined & valid_releases;
    *previous = *next;
    previous->controls = controls;
    /* Preview must not consume safe admission's cancellation or history. */
}

/*
 * Damon V. Caskey
 * 2026-11-30
 * Freeze platform state after pumping all pending events and before creator
 * code can run. SDL's keyboard pointer aliases mutable platform storage; even
 * a callback which causes another poll must not change the native device state
 * being applied. The live builder retains every normalized source observation
 * and its original recipient until a complete frame takes ownership of them.
 */
static int input_collect_live(s_playercontrols **playercontrols, int numplayers)
{
    const Uint8 *keyboard;
    s_input_device_state *devices = &input_live_pending.devices;
    s_input_observation observation = {0};
    int focus_regained = devices->focus_regained;
    int player, slot, count = 0;
    if(input_execution_reject()) return 0;
    if(input_playback_selected || !playercontrols || numplayers < 1 ||
       numplayers > MAX_PLAYERS || input_collection_failed)
        return 0;

    for(player = 0; player < numplayers; ++player)
        input_checkpoint_bind_controls(player, playercontrols[player]);

    getPads();
    if(input_collection_failed) return 0;
    memset(devices, 0, sizeof(*devices));
    keyboard = SDL_GetKeyboardState(&count);
    if(keyboard && count > 0)
    {
        if(count > PLAYER_INPUT_KEY_COUNT) count = PLAYER_INPUT_KEY_COUNT;
        memcpy(devices->keyboard, keyboard, (size_t)count);
    }
    for(slot = 0; slot < PLAYER_INPUT_KEY_COUNT; ++slot)
        if(!devices->keyboard[slot]) input_host_shortcut_keys[slot] = 0;
    memcpy(devices->keyboard_suppressed, input_host_shortcut_keys,
           sizeof(devices->keyboard_suppressed));
    for(slot = 0; slot < PLAYER_INPUT_CONTROLLER_COUNT; ++slot)
        devices->controllers[slot] = joysticks[slot].Data;
#ifdef ANDROID
    for(slot = 0; slot < MAXTOUCHB && slot < JOY_MAX_INPUTS; ++slot)
        if(touchstates[slot]) devices->touch |= UINT64_C(1) << slot;
#endif
    devices->ticks = SDL_GetTicks();
    devices->focused = input_window_focused;
    devices->focus_regained = focus_regained || input_focus_regained;
    devices->controllers_enabled = usejoy;

    /* Loading polls retain regain in the builder with its queued RESET.
     * Explicit application must never inherit a newer live focus observation. */
    input_focus_regained = 0;
    /* Each completed poll keeps its own value checkpoint. Loading can poll
     * several times before delivery, including changes with no SDL event. */
    observation.type = INPUT_OBSERVATION_SNAPSHOT;
    observation.ticks = devices->ticks;
    observation.focused = devices->focused;
    observation.data.snapshot = *devices;
    input_observe(&observation);
    input_observed_devices = *devices;
    input_have_observed_devices = 1;
    input_context_fresh = 0;
    return !input_collection_failed;
}

int control_collect_input(s_playercontrols **playercontrols, int numplayers,
                          s_input_frame *frame)
{
    if(input_execution_reject()) return 0;
    if(input_source_failed || input_playback_selected || input_tick_enabled ||
       !input_frame_valid_storage(frame) || frame == input_active_frame ||
       frame == &input_live_pending)
        return 0;
    if(!input_collect_live(playercontrols, numplayers)) return 0;

    /* Ownership exchange keeps the output independent without another event
     * copy. Reuse the caller's previous allocation as the empty live builder. */
    input_frame_swap(frame, &input_live_pending);
    input_frame_reset(&input_live_pending);
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-30
 * Legacy loading previews use only the latest held snapshot and never run
 * creator hooks. Their source/block history is separate from safe admission,
 * so repeated polls cannot consume a future batch's presses or cancellation.
 * The public frame path above handles ordered observations and native edges.
 */
static void control_apply_input_common(s_playercontrols **playercontrols,
    int numplayers, const s_input_device_state *devices)
{
    s_input_device_state current;
    uint64_t shortcuts[INPUT_NATIVE_KEY_WORDS] = {0};
    int player, code, slot;
    if(!playercontrols || numplayers < 1 || numplayers > MAX_PLAYERS || !devices ||
       input_active_devices) return;
    current = *devices;
    input_active_devices = &current;
    for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code)
    {
        if(!current.keyboard[code]) input_shortcut_keys[code] = 0;
        if(input_shortcut_keys[code]) shortcuts[code / 64] |= UINT64_C(1) << (code % 64);
    }
    for(player = 0; player < numplayers; ++player)
    {
        s_player_input *input = input_players[player];
        s_playercontrols *controls = playercontrols[player];
        s_input_native_walk walk = {0};
        s_input_native_sample sample = {0};
        s_input_native_sources sources;
        uint64_t controller_allowed[JOY_LIST_TOTAL], combined;
        uint32_t changed = input ? input_previous_processing[player] ^ input->processing : 0;
        if(!controls) continue;
        walk.player_index = player;
        walk.controls = controls;
        walk.devices = current;
        walk.blocked = input_preview_blocks[player];
        for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code)
        {
            if(!current.keyboard[code]) walk.blocked.keyboard[code] = 0;
            else if(input && (current.focus_regained ||
                    (player != input_keyboard_player &&
                     (changed & (INPUT_PROCESS_GAME | INPUT_PROCESS_KEYBOARD_BINDINGS)))))
                walk.blocked.keyboard[code] = 1;
        }
        for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
        {
            walk.blocked.controllers[slot] &= current.controllers[slot];
            if(input && current.focus_regained)
                walk.blocked.controllers[slot] |= current.controllers[slot];
        }
        walk.blocked.touch &= current.touch;
        if(input)
        {
            input_previous_processing[player] = input->processing;
            input_block_native_sources(&walk, input->native_cancel_sources, NULL, NULL);
        }
        input_native_candidates(&walk, &sample.candidates);
        input_native_select(&walk, &sample, shortcuts, &sources);
        for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
            controller_allowed[slot] = (input ? player_input_controller_allowed(input, slot) : UINT64_MAX)
                & ~walk.blocked.controllers[slot];
        combined = input_native_combined(&sources);
        input_finish_native(player, controls, input, &sources, combined,
            controller_allowed, &current, &walk.blocked);
        controls->newkeyflags = combined & ~controls->keyflags;
        controls->keyflags = combined;
        controls->kb_break = 0;
        input_preview_blocks[player] = walk.blocked;
    }
    input_last_devices = current;
    input_active_devices = NULL;
}

/*
 * Damon V. Caskey
 * 2026-11-30
 * Validate and stage the entire frame before any callback can consume or
 * cancel its working records. Input hooks only mutate those player queues;
 * the source remains reusable after restoring an equivalent application state.
 * Failed staging rolls back logical queue contents and sequence counters.
 */
static int input_apply_frame(s_playercontrols **playercontrols, int numplayers,
    const s_input_frame *frame, uint64_t time,
    const s_input_tick_fence *fences, size_t fence_count)
{
    struct
    {
        size_t event_count;
        uint64_t next_sequence;
    } previous[MAX_PLAYERS];
    size_t index;
    int player_index;
    if(input_source_failed || !playercontrols || numplayers < 1 || numplayers > MAX_PLAYERS ||
       !input_frame_valid(frame) || input_active_devices || input_active_frame || input_tick_applied)
        return 0;

    for(index = 0; index < frame->event_count; ++index)
    {
        const s_input_frame_event *record = &frame->events[index];
        e_input_event_type type = record->event.type;
        player_index = record->player_index;
        if(player_index < 0 || player_index >= MAX_PLAYERS ||
           !input_players[player_index] || !input_players[player_index]->initialized ||
           type == INPUT_EVENT_KEY_HOLD || type == INPUT_EVENT_MOUSE_BUTTON_HOLD ||
           type == INPUT_EVENT_CONTROLLER_HOLD) return 0;
    }
    for(index = 0; index < fence_count; ++index)
    {
        player_index = fences[index].player_index;
        if(player_index < 0 || player_index >= MAX_PLAYERS ||
           (input_players[player_index] && input_players[player_index]->event_count))
            return 0;
    }
    if(fence_count)
        for(index = 0; index < frame->event_count; ++index)
            if(frame->events[index].observation_index == INPUT_FRAME_OBSERVATION_NONE)
                return 0;
    if(!input_native_prepare(playercontrols, numplayers, frame, fences, fence_count)) return 0;
    for(player_index = 0; player_index < MAX_PLAYERS; ++player_index)
        if(input_players[player_index])
        {
            previous[player_index].event_count = input_players[player_index]->event_count;
            previous[player_index].next_sequence = input_players[player_index]->next_queued_sequence;
        }
    for(index = 0; index < frame->event_count; ++index)
    {
        const s_input_frame_event *record = &frame->events[index];
        if(!player_input_enqueue(input_players[record->player_index], &record->event))
        {
            for(player_index = 0; player_index < MAX_PLAYERS; ++player_index)
                if(input_players[player_index])
                {
                    s_player_input *input = input_players[player_index];
                    input->event_count = previous[player_index].event_count;
                    input->next_queued_sequence = previous[player_index].next_sequence;
                    if(!input->event_count) input->event_head = 0;
                }
            return 0;
        }
    }
    /* Supplied frames may use another control object without going through
     * live collection. Fence that identity change too, even if a later frame
     * returns to the original address and registered controls table. */
    for(player_index = 0; player_index < numplayers; ++player_index)
        if(input_bindings[player_index] != playercontrols[player_index] ||
           (input_native_sources[player_index].controls &&
            input_native_sources[player_index].controls != playercontrols[player_index]) ||
           (input_preview_sources[player_index].controls &&
            input_preview_sources[player_index].controls != playercontrols[player_index]))
        {
            input_checkpoint_invalidate_lifecycle();
            break;
        }
    if(input_recording && !input_assigned_active) input_fail_recording();
    input_context_fresh = 0;
    input_active_frame = frame;
    input_apply_native_frame(frame, time, fences, fence_count);
    input_active_frame = NULL;
    if(input_release_pending) input_release_unused_frames();
    return 1;
}

int control_apply_input(s_playercontrols **playercontrols, int numplayers,
                        const s_input_frame *frame, uint64_t time)
{
    if(input_execution_reject()) return 0;
    if(input_playback_selected) return 0;
    return input_apply_frame(playercontrols, numplayers, frame, time, NULL, 0);
}

int control_apply_input_tick(s_playercontrols **playercontrols, int numplayers,
                            const s_input_tick_view *view)
{
    int index, accepted;
    if(input_execution == INPUT_EXECUTION_REPEAT)
    {
        if(control_input_execution_failed() || !view ||
           !playercontrols || numplayers != input_execution_player_count ||
           view->context_id != input_execution_context_id ||
           input_tick_timeline.context_id != input_execution_context_id)
        {
            control_input_execution_fail();
            return 0;
        }
        for(index = 0; index < MAX_PLAYERS; ++index)
            if(input_players[index] != input_execution_players[index] ||
               (index < numplayers &&
                (playercontrols[index] != input_execution_controls[index] ||
                 input_bindings[index] != input_execution_controls[index])))
            {
                control_input_execution_fail();
                return 0;
            }
    }
    if(input_source_failed || !input_tick_view_valid(view))
    {
        control_input_execution_fail();
        return 0;
    }
    if(input_playback_selected && (!input_assigned_active ||
       view->frame != input_assigned_view.frame || view->fences != input_assigned_view.fences ||
       view->fence_count != input_assigned_view.fence_count ||
       view->tick_id != input_assigned_view.tick_id || view->context_id != input_assigned_view.context_id ||
       view->world_time != input_assigned_view.world_time)) return 0;
    accepted = input_apply_frame(playercontrols, numplayers, view->frame,
        view->world_time, view->fences, view->fence_count);
    if(!accepted) control_input_execution_fail();
    return accepted && !control_input_execution_failed();
}

static void input_fail_recording(void)
{
    if(input_recording) input_recording_fail(input_recording);
    input_recording = NULL;
    input_context_fresh = 0;
}

/* Controlled starts require stable, registered player slots. This also
 * prevents a partial controls array from silently leaving another player's
 * raw callback state outside the recorded descriptor. */
static int input_source_players_valid(s_playercontrols **controls, int count)
{
    int player;
    if(!controls || count < 1 || count > MAX_PLAYERS ||
       JOY_MAX_INPUTS != INPUT_RECORDING_BINDING_COUNT) return 0;
    for(player = 0; player < MAX_PLAYERS; ++player)
    {
        s_player_input *input = input_players[player];
        if(player >= count)
        {
            if(input) return 0;
            continue;
        }
        if(!controls[player] || !input || !input->initialized || input->dispatching ||
           input->player_index != player) return 0;
    }
    return input_keyboard_player < count && input_mouse_player < count;
}

static int input_source_idle(void)
{
    int player;
    if(input_execution == INPUT_EXECUTION_REPEAT ||
       input_assigned_active || input_tick_applied || input_tick_timeline.active_valid ||
       input_active_devices || input_active_frame || input_native_walk_active) return 0;
    for(player = 0; player < MAX_PLAYERS; ++player)
        if(input_players[player] && input_players[player]->dispatching) return 0;
    return 1;
}

/* Damon V. Caskey - 2026-12-01
 * Session ownership checks must not collect input or peek a replay cursor.
 * Copy the retained identities and state even during a callback so a caller
 * can see why a destructive transition must wait for the assigned tick.
 */
void control_get_input_source_status(s_input_source_status *status)
{
    if(!status) return;
    memset(status, 0, sizeof(*status));
    status->recording = input_recording;
    status->playback = input_replay.recording;
    status->playback_generation = input_replay.generation;
    status->playback_index = input_replay.index;
    status->playback_state = input_replay.state;
    status->playback_selected = input_playback_selected;
    status->playback_context_current = input_playback_context_current;
    status->source_failed = input_source_failed;
    status->idle = input_source_idle();
}

/* Damon V. Caskey - 2026-12-01
 * Own only the logical application layer. Device collection and the forward
 * timeline continue to belong to their current owners while a caller repeats
 * supplied input. Pointer fields below identify registered owners; the copied
 * player queues are the only allocations this checkpoint owns.
 */
struct s_input_applied_checkpoint
{
    uint64_t lifecycle, context_id;
    int player_count, relative_mouse_supported;
    s_player_input *registered_players[MAX_PLAYERS];
    s_playercontrols *registered_controls[MAX_PLAYERS];
    s_player_input players[MAX_PLAYERS];
    s_playercontrols controls[MAX_PLAYERS];
    s_input_device_state safe_devices, last_devices;
    s_input_native_sources native_sources[MAX_PLAYERS];
    s_input_native_sources preview_sources[MAX_PLAYERS];
    s_input_native_blocks safe_blocks[MAX_PLAYERS];
    s_input_native_blocks preview_blocks[MAX_PLAYERS];
    uint32_t previous_processing[MAX_PLAYERS];
    unsigned char consumed_keys[MAX_PLAYERS][PLAYER_INPUT_KEY_COUNT];
    uint64_t consumed_controllers[MAX_PLAYERS][JOY_LIST_TOTAL];
    unsigned char shortcut_keys[PLAYER_INPUT_KEY_COUNT];
    unsigned char safe_shortcuts[PLAYER_INPUT_KEY_COUNT];
    int keyboard_owner, mouse_owner;
    int default_settings[JOY_MAX_INPUTS];
};

/* Damon V. Caskey - 2026-12-02
 * Checkpoint values remain immutable and borrowed for this short transaction.
 * Only growth queues are owned by the plan. Save the working allocation shape
 * so final validation cannot publish through storage replaced after prepare.
 */
struct s_input_applied_checkpoint_restore
{
    const s_input_applied_checkpoint *checkpoint;
    s_playercontrols *controls[MAX_PLAYERS];
    s_player_input *grown[MAX_PLAYERS];
    s_player_input_event *working_events[MAX_PLAYERS];
    size_t working_capacity[MAX_PLAYERS];
    int player_count;
};

static int input_checkpoint_boundary(s_playercontrols **controls, int count)
{
    int player, previous;
    if(input_checkpoint_lifecycle_exhausted || !input_tick_enabled ||
       !input_tick_timeline.initialized || !input_controlled_context ||
       input_source_failed || input_collection_failed || input_release_pending ||
       input_recording || input_playback_selected || input_replay.recording ||
       !input_source_idle() || !input_source_players_valid(controls, count) ||
       input_keyboard_player < -1 || input_mouse_player < -1) return 0;
    for(player = 0; player < count; ++player)
    {
        s_player_input *input = input_players[player];
        /* Valid self-copy checks queue metadata and the entire idle dispatch
         * lifetime without allocation or changing either logical values or
         * retained capacity. No other player may share this owning queue. */
        if(!player_input_copy(input, input) || input_bindings[player] != controls[player] ||
           (input_native_sources[player].controls &&
            input_native_sources[player].controls != controls[player]) ||
           (input_preview_sources[player].controls &&
            input_preview_sources[player].controls != controls[player])) return 0;
        for(previous = 0; previous < player; ++previous)
            if(controls[player] == controls[previous] ||
               (input->events && input->events == input_players[previous]->events))
                return 0;
    }
    return 1;
}

/* Damon V. Caskey - 2026-12-02
 * Scope cleanup belongs to this synchronous owner rather than a public end
 * operation which a nested callback could close prematurely. The caller's
 * world and logical input may advance; no source or host state is swapped.
 */
int control_input_run_repeat(s_playercontrols **controls, int count,
    input_execution_callback callback, void *context)
{
    int index, accepted;
    if(input_execution_reject()) return 0;
    if(!callback || !input_checkpoint_boundary(controls, count)) return 0;
    input_execution_player_count = count;
    input_execution_context_id = input_tick_timeline.context_id;
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        input_execution_players[index] = input_players[index];
        input_execution_controls[index] = index < count ? controls[index] : NULL;
    }
    input_execution_violation = 0;
    input_execution = INPUT_EXECUTION_REPEAT;
    accepted = callback(context) != 0;
    accepted = accepted && !input_execution_violation;
    input_execution = INPUT_EXECUTION_FORWARD;
    input_execution_violation = 0;
    input_execution_player_count = 0;
    input_execution_context_id = 0;
    memset(input_execution_players, 0, sizeof(input_execution_players));
    memset(input_execution_controls, 0, sizeof(input_execution_controls));
    return accepted;
}

void control_input_checkpoint_free(s_input_applied_checkpoint **checkpoint)
{
    int player;
    s_input_applied_checkpoint *owned;
    if(!checkpoint || !(owned = *checkpoint)) return;
    for(player = 0; player < MAX_PLAYERS; ++player)
        player_input_free(&owned->players[player]);
    (free)(owned);
    *checkpoint = NULL;
}

int control_input_checkpoint_capture(s_input_applied_checkpoint **checkpoint,
    s_playercontrols **controls, int count)
{
    s_input_applied_checkpoint *captured;
    int player;
    if(input_execution_reject()) return 0;
    if(!checkpoint || !input_checkpoint_boundary(controls, count)) return 0;
    captured = (calloc)(1, sizeof(*captured));
    if(!captured) return 0;
    for(player = 0; player < count; ++player)
    {
        player_input_init(&captured->players[player], player);
        if(!player_input_copy(&captured->players[player], input_players[player]))
        {
            control_input_checkpoint_free(&captured);
            return 0;
        }
        captured->registered_players[player] = input_players[player];
        captured->registered_controls[player] = controls[player];
        captured->controls[player] = *controls[player];
    }
    captured->lifecycle = input_checkpoint_lifecycle;
    captured->context_id = input_tick_timeline.context_id;
    captured->player_count = count;
    captured->relative_mouse_supported = input_relative_mouse_supported;
    captured->safe_devices = input_safe_devices;
    captured->last_devices = input_last_devices;
    captured->keyboard_owner = input_keyboard_player;
    captured->mouse_owner = input_mouse_player;
    memcpy(captured->native_sources, input_native_sources, sizeof(input_native_sources));
    memcpy(captured->preview_sources, input_preview_sources, sizeof(input_preview_sources));
    memcpy(captured->safe_blocks, input_safe_blocks, sizeof(input_safe_blocks));
    memcpy(captured->preview_blocks, input_preview_blocks, sizeof(input_preview_blocks));
    memcpy(captured->previous_processing, input_previous_processing, sizeof(input_previous_processing));
    memcpy(captured->consumed_keys, input_consumed_keys, sizeof(input_consumed_keys));
    memcpy(captured->consumed_controllers, input_consumed_controllers, sizeof(input_consumed_controllers));
    memcpy(captured->shortcut_keys, input_shortcut_keys, sizeof(input_shortcut_keys));
    memcpy(captured->safe_shortcuts, input_safe_shortcuts, sizeof(input_safe_shortcuts));
    memcpy(captured->default_settings, default_control.settings, sizeof(default_control.settings));
    control_input_checkpoint_free(checkpoint);
    *checkpoint = captured;
    return 1;
}

static int input_checkpoint_restore_matches(const s_input_applied_checkpoint *checkpoint,
    s_playercontrols **controls, int count)
{
    int player, saved;
    if(!checkpoint || !input_checkpoint_boundary(controls, count) ||
       checkpoint->player_count != count ||
       checkpoint->lifecycle != input_checkpoint_lifecycle ||
       checkpoint->context_id != input_tick_timeline.context_id ||
       checkpoint->relative_mouse_supported != input_relative_mouse_supported) return 0;
    for(player = 0; player < count; ++player)
    {
        if(checkpoint->registered_players[player] != input_players[player] ||
           checkpoint->registered_controls[player] != controls[player]) return 0;
        /* Checkpoint storage is independent. Reject a malformed live owner
         * that borrowed any saved queue before a later commit could free it. */
        for(saved = 0; saved < count; ++saved)
            if(input_players[player]->events &&
               input_players[player]->events == checkpoint->players[saved].events)
                return 0;
    }
    return 1;
}

static void input_checkpoint_discard_storage(s_input_applied_checkpoint_restore *plan)
{
    int player;
    for(player = 0; player < MAX_PLAYERS; ++player)
        if(plan->grown[player])
        {
            player_input_free(plan->grown[player]);
            (free)(plan->grown[player]);
            plan->grown[player] = NULL;
        }
}

static int input_checkpoint_prepare_storage(s_input_applied_checkpoint_restore *plan,
    const s_input_applied_checkpoint *checkpoint, s_playercontrols **controls, int count)
{
    int player;
    plan->checkpoint = checkpoint;
    plan->player_count = count;
    for(player = 0; player < count; ++player)
    {
        plan->controls[player] = controls[player];
        plan->working_events[player] = input_players[player]->events;
        plan->working_capacity[player] = input_players[player]->event_capacity;
    }
    /* Most completed ticks have no queued routes and need no allocation.
     * Prepare every required growth separately before changing any player,
     * so failure for a later player cannot leave an earlier one rewound. */
    for(player = 0; player < count; ++player)
        if(input_players[player]->event_capacity < checkpoint->players[player].event_count)
        {
            plan->grown[player] = (calloc)(1, sizeof(*plan->grown[player]));
            if(!plan->grown[player]) goto failed;
            player_input_init(plan->grown[player], player);
            if(!player_input_copy(plan->grown[player], &checkpoint->players[player])) goto failed;
        }
    return 1;
failed:
    input_checkpoint_discard_storage(plan);
    return 0;
}

int control_input_checkpoint_validate(const s_input_applied_checkpoint_restore *plan)
{
    s_playercontrols *controls[MAX_PLAYERS];
    int player;
    if(input_execution_reject()) return 0;
    if(!plan) return 0;
    memcpy(controls, plan->controls, sizeof(controls));
    if(!input_checkpoint_restore_matches(plan->checkpoint, controls, plan->player_count)) return 0;
    for(player = 0; player < plan->player_count; ++player)
        if(input_players[player]->events != plan->working_events[player] ||
           input_players[player]->event_capacity != plan->working_capacity[player])
            return 0;
    return 1;
}

static void input_checkpoint_commit_storage(s_input_applied_checkpoint_restore *plan)
{
    const s_input_applied_checkpoint *checkpoint = plan->checkpoint;
    int player;

    /* All fallible work is complete. Publish into the existing registered
     * player addresses without callbacks, allocation, or registration changes.
     * Capture canonicalized each saved queue into one chronological span. */
    for(player = 0; player < plan->player_count; ++player)
    {
        s_player_input *input = input_players[player];
        s_player_input_event *events = input->events;
        size_t capacity = input->event_capacity;
        if(plan->grown[player])
        {
            *input = *plan->grown[player];
            (free)(plan->grown[player]);
            plan->grown[player] = NULL;
            (free)(events);
        }
        else
        {
            *input = checkpoint->players[player];
            input->events = events;
            input->event_capacity = capacity;
            if(input->event_count)
                memcpy(events, checkpoint->players[player].events,
                    input->event_count * sizeof(*events));
        }
        *plan->controls[player] = checkpoint->controls[player];
    }
    input_safe_devices = checkpoint->safe_devices;
    input_last_devices = checkpoint->last_devices;
    input_keyboard_player = checkpoint->keyboard_owner;
    input_mouse_player = checkpoint->mouse_owner;
    memcpy(input_native_sources, checkpoint->native_sources, sizeof(input_native_sources));
    memcpy(input_preview_sources, checkpoint->preview_sources, sizeof(input_preview_sources));
    memcpy(input_safe_blocks, checkpoint->safe_blocks, sizeof(input_safe_blocks));
    memcpy(input_preview_blocks, checkpoint->preview_blocks, sizeof(input_preview_blocks));
    memcpy(input_previous_processing, checkpoint->previous_processing, sizeof(input_previous_processing));
    memcpy(input_consumed_keys, checkpoint->consumed_keys, sizeof(input_consumed_keys));
    memcpy(input_consumed_controllers, checkpoint->consumed_controllers, sizeof(input_consumed_controllers));
    memcpy(input_shortcut_keys, checkpoint->shortcut_keys, sizeof(input_shortcut_keys));
    memcpy(input_safe_shortcuts, checkpoint->safe_shortcuts, sizeof(input_safe_shortcuts));
    memcpy(default_control.settings, checkpoint->default_settings, sizeof(default_control.settings));
    input_context_fresh = 0;
}

void control_input_checkpoint_discard(s_input_applied_checkpoint_restore **owner)
{
    s_input_applied_checkpoint_restore *plan;
    if(!owner || !(plan = *owner)) return;
    input_checkpoint_discard_storage(plan);
    (free)(plan);
    *owner = NULL;
}

int control_input_checkpoint_prepare(const s_input_applied_checkpoint *checkpoint,
    s_playercontrols **controls, int count, s_input_applied_checkpoint_restore **owner)
{
    s_input_applied_checkpoint_restore *plan;
    if(input_execution_reject()) return 0;
    if(!owner || !input_checkpoint_restore_matches(checkpoint, controls, count)) return 0;
    plan = (calloc)(1, sizeof(*plan));
    if(!plan) return 0;
    if(!input_checkpoint_prepare_storage(plan, checkpoint, controls, count))
    {
        control_input_checkpoint_discard(&plan);
        return 0;
    }
    control_input_checkpoint_discard(owner);
    *owner = plan;
    return 1;
}

void control_input_checkpoint_commit(s_input_applied_checkpoint_restore **owner)
{
    if(!owner || !*owner) return;
    input_checkpoint_commit_storage(*owner);
    control_input_checkpoint_discard(owner);
}

int control_input_checkpoint_restore(const s_input_applied_checkpoint *checkpoint,
    s_playercontrols **controls, int count)
{
    s_input_applied_checkpoint_restore plan = {0};
    if(input_execution_reject()) return 0;
    if(!input_checkpoint_restore_matches(checkpoint, controls, count) ||
       !input_checkpoint_prepare_storage(&plan, checkpoint, controls, count)) return 0;
    if(!control_input_checkpoint_validate(&plan))
    {
        input_checkpoint_discard_storage(&plan);
        return 0;
    }
    /* Stack storage preserves the existing allocation-free restore when the
     * working queues fit. Coordinator plans use these same preparation,
     * validation and publication functions with an independently owned plan. */
    input_checkpoint_commit_storage(&plan);
    input_checkpoint_discard_storage(&plan);
    return 1;
}

/* Logical modes may have changed while replay deliberately skipped SDL.
 * Recovery from a failed live return must retry the same reconciliation. */
static int input_source_sync_host_modes(void)
{
    int relative = control_input_get_mouse_mode(input_mouse_player) && input_window_focused;
    if(control_input_get_text(input_keyboard_player) && input_window_focused)
        SDL_StartTextInput();
    else SDL_StopTextInput();
    if(SDL_SetRelativeMouseMode(relative ? SDL_TRUE : SDL_FALSE) < 0)
    {
        input_source_failed = 1;
        return 0;
    }
    if(!relative)
        SDL_ShowCursor(control_input_get_cursor(input_mouse_player) ? SDL_ENABLE : SDL_DISABLE);
    return 1;
}

/* Reset only input application state. The caller has an equivalent initial
 * game world. Preserve queue allocations and the containing player object;
 * script handle token generation belongs to the engine and is untouched. */
static void input_source_reset_application(s_playercontrols **controls, int count,
    const s_input_device_state *baseline, const s_input_recording_descriptor *descriptor)
{
    int player, code, slot;
    input_safe_devices = input_last_devices = *baseline;
    memset(input_native_sources, 0, sizeof(input_native_sources));
    memset(input_preview_sources, 0, sizeof(input_preview_sources));
    memset(input_safe_blocks, 0, sizeof(input_safe_blocks));
    memset(input_preview_blocks, 0, sizeof(input_preview_blocks));
    memset(input_consumed_keys, 0, sizeof(input_consumed_keys));
    memset(input_consumed_controllers, 0, sizeof(input_consumed_controllers));
    memset(input_shortcut_keys, 0, sizeof(input_shortcut_keys));
    memset(input_safe_shortcuts, 0, sizeof(input_safe_shortcuts));
    input_frame_reset(&input_legacy_pending);
    input_frame_reset(&input_live_frame);
    if(descriptor)
    {
        input_keyboard_player = descriptor->keyboard_owner;
        input_mouse_player = descriptor->mouse_owner;
        memcpy(default_control.settings, descriptor->default_settings,
               sizeof(default_control.settings));
    }
    for(player = 0; player < count; ++player)
    {
        s_player_input *input = input_players[player];
        s_player_input_event *events = input->events;
        size_t capacity = input->event_capacity;
        uint32_t processing = input->processing;
        int text = input->text_active, relative = input->mouse_relative;
        int cursor = input->cursor_visible;
        player_input_init(input, player);
        input->events = events;
        input->event_capacity = capacity;
        input->processing = descriptor ? descriptor->players[player].processing : processing;
        input->text_active = descriptor ? descriptor->players[player].text_enabled : text;
        input->mouse_relative = descriptor ? descriptor->players[player].mouse_relative : relative;
        input->cursor_visible = descriptor ? descriptor->players[player].cursor_visible : cursor;
        input->reset_game = 1;
        input->native_cancel_sources = INPUT_NATIVE_SOURCE_ALL;
        if(descriptor)
            memcpy(controls[player]->settings, descriptor->players[player].settings,
                   sizeof(controls[player]->settings));
        controls[player]->keyflags = controls[player]->newkeyflags = 0;
        controls[player]->releasedkeyflags = controls[player]->cancelledkeyflags = 0;
        controls[player]->kb_break = 0;
        input_checkpoint_bind_controls(player, controls[player]);
        input_previous_processing[player] = input->processing;
        for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code)
            if(baseline->keyboard[code])
            {
                input->keys[code].game_blocked = 1;
                input_safe_blocks[player].keyboard[code] = 1;
            }
        for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
        {
            input_safe_blocks[player].controllers[slot] = baseline->controllers[slot];
            for(code = 0; code < JOY_MAX_INPUTS; ++code)
                if(baseline->controllers[slot] & (UINT64_C(1) << code))
                    input->controllers[slot][code].game_blocked = 1;
        }
        input_safe_blocks[player].touch = baseline->touch;
        input_preview_blocks[player] = input_safe_blocks[player];
    }
    input_collection_failed = input_source_failed = 0;
}

int control_reset_live_input_context(s_playercontrols **controls, int count,
    uint64_t world_time, int relative_mouse_supported)
{
    s_input_device_state baseline;
    int player;
    if(input_execution_reject()) return 0;
    if(input_playback_selected || input_recording || !input_source_idle() ||
       (relative_mouse_supported != 0 && relative_mouse_supported != 1) ||
       !input_source_players_valid(controls, count)) return 0;
    for(player = 0; player < count; ++player)
        if(input_players[player]->mouse_relative && !relative_mouse_supported) return 0;
    if(!input_tick_timeline.initialized) input_timeline_init(&input_tick_timeline);
    if(input_tick_timeline.context_id == UINT64_MAX) return 0;
    if(!input_collect_live(controls, count)) return 0;
    baseline = input_observed_devices;
    baseline.focus_regained = 0;
    if(!input_timeline_change_context(&input_tick_timeline, &baseline)) return 0;
    input_tick_enabled = 1;
    input_source_reset_application(controls, count, &baseline, NULL);
    input_controlled_context = input_context_fresh = 1;
    input_context_world_time = world_time;
    input_relative_mouse_supported = relative_mouse_supported;
    return input_source_sync_host_modes();
}

int control_start_input_recording(s_input_recording *recording,
    s_playercontrols **controls, int count)
{
    s_input_recording_descriptor descriptor = {0};
    int player, device, accepted;
    if(input_execution_reject()) return 0;
    if(!recording || input_recording || !input_source_idle() || input_source_failed ||
       !input_tick_enabled || !input_controlled_context || !input_context_fresh ||
       !input_source_players_valid(controls, count) ||
       (input_playback_selected && input_replay.recording == recording)) return 0;
    for(player = 0; player < count; ++player)
    {
        if(input_players[player]->event_count || input_players[player]->next_sequence != 1 ||
           input_players[player]->next_queued_sequence != 1 ||
           input_players[player]->cancellation_serial || !input_players[player]->reset_game ||
           input_players[player]->native_cancel_sources != INPUT_NATIVE_SOURCE_ALL ||
           input_native_raw_holds(input_players[player]) || controls[player]->keyflags ||
           controls[player]->newkeyflags || controls[player]->releasedkeyflags ||
           controls[player]->cancelledkeyflags) return 0;
        for(device = INPUT_DEVICE_NONE; device <= INPUT_DEVICE_CONTROLLER; ++device)
            if(input_players[player]->device_generation[device]) return 0;
    }
    if(!input_recording_descriptor_resize(&descriptor, (size_t)count)) return 0;
    descriptor.baseline = input_safe_devices;
    descriptor.first_tick_id = input_playback_selected ?
        input_replay.recording->descriptor.first_tick_id : input_tick_timeline.next_tick_id;
    descriptor.context_id = input_playback_selected ?
        input_replay.recording->descriptor.context_id : input_tick_timeline.context_id;
    descriptor.world_time = input_context_world_time;
    descriptor.keyboard_owner = input_keyboard_player;
    descriptor.mouse_owner = input_mouse_player;
    descriptor.relative_mouse_supported = input_relative_mouse_supported;
    memcpy(descriptor.default_settings, default_control.settings, sizeof(default_control.settings));
    for(player = 0; player < count; ++player)
    {
        s_input_recording_player_config *config = &descriptor.players[player];
        config->processing = input_players[player]->processing;
        config->text_enabled = input_players[player]->text_active;
        config->mouse_relative = input_players[player]->mouse_relative;
        config->cursor_visible = input_players[player]->cursor_visible;
        memcpy(config->settings, controls[player]->settings, sizeof(config->settings));
    }
    accepted = input_recording_start(recording, &descriptor);
    input_recording_descriptor_free(&descriptor);
    if(accepted) input_recording = recording;
    return accepted;
}

int control_stop_input_recording(void)
{
    if(input_execution_reject()) return 0;
    if(!input_recording) return 1;
    if(!input_recording_stop(input_recording)) return 0;
    if(!input_recording->staged_valid) input_recording = NULL;
    return 1;
}

int control_start_input_playback(const s_input_recording *recording,
    s_playercontrols **controls, int count, uint64_t world_time)
{
    s_input_replay cursor = {0};
    const s_input_recording_descriptor *descriptor;
    if(input_execution_reject()) return 0;
    if(!recording || input_recording || !input_source_idle() ||
       !input_source_players_valid(controls, count) ||
       !input_replay_start(&cursor, recording)) return 0;
    descriptor = &recording->descriptor;
    if(descriptor->player_count != (size_t)count || descriptor->world_time != world_time)
        return 0;
    if(!input_tick_timeline.initialized) input_timeline_init(&input_tick_timeline);
    if(!input_timeline_change_context(&input_tick_timeline, &descriptor->baseline)) return 0;
    input_replay = cursor;
    input_playback_selected = input_playback_context_current = 1;
    input_tick_enabled = 1;
    input_source_reset_application(controls, count, &descriptor->baseline, descriptor);
    input_controlled_context = input_context_fresh = 1;
    input_context_world_time = world_time;
    input_relative_mouse_supported = descriptor->relative_mouse_supported;
    return 1;
}

int control_stop_input_playback(void)
{
    s_playercontrols *controls[MAX_PLAYERS];
    s_input_device_state baseline;
    int player, count = 0;
    if(input_execution_reject()) return 0;
    if(!input_playback_selected) return 1;
    if(input_recording || !input_source_idle()) return 0;
    for(player = 0; player < MAX_PLAYERS; ++player)
    {
        controls[player] = input_bindings[player];
        if(input_players[player]) count = player + 1;
    }
    if(!input_source_players_valid(controls, count)) return 0;
    input_replay_stop(&input_replay);
    input_playback_selected = input_playback_context_current = 0;
    /* Exit is explicit. Drain accumulated local events into a baseline only;
     * keys held during playback cannot become fresh gameplay on return. */
    if(!input_collect_live(controls, count))
    {
        input_source_failed = 1;
        return 0;
    }
    baseline = input_observed_devices;
    baseline.focus_regained = 0;
    if(!input_timeline_change_context(&input_tick_timeline, &baseline))
    {
        input_source_failed = 1;
        return 0;
    }
    input_source_reset_application(controls, count, &baseline, NULL);
    input_tick_enabled = 0;
    input_controlled_context = input_context_fresh = 0;
    /* Playback setters changed only logical modes. Reconcile those modes on
     * explicit return before another live event can use them for routing. */
    return input_source_sync_host_modes();
}

int control_input_playback_active(void)
{
    return input_playback_selected;
}

/* Damon V. Caskey - 2026-12-01
 * Context transitions discard pending gameplay sources and establish a held
 * baseline without turning it into fresh actions. The timeline leaves an
 * active view immutable until commit; an in-flight mapper is cancelled by
 * its ordinary per-player source fences instead of changing that view.
 */
int control_set_tick_context(int enabled)
{
    s_input_device_state baseline;
    int player, code, slot;
    if(input_execution_reject()) return 0;
    if((enabled != 0 && enabled != 1) || input_source_failed) return 0;
    if(input_playback_selected && enabled && !input_playback_context_current) return 0;
    if(input_tick_enabled == enabled) return 1;
    if(!input_tick_timeline.initialized) input_timeline_init(&input_tick_timeline);
    baseline = input_active_devices ? *input_active_devices :
        input_playback_selected ? input_last_devices :
        input_have_observed_devices ? input_observed_devices : input_last_devices;
    baseline.focus_regained = 0;
    if(!input_timeline_change_context(&input_tick_timeline, &baseline)) return 0;
    if(input_recording && !control_stop_input_recording()) input_fail_recording();
    input_context_fresh = 0;
    if(input_playback_selected) input_playback_context_current = 0;
    else if(!input_assigned_active) input_controlled_context = 0;
    input_tick_enabled = enabled;
    input_frame_reset(&input_legacy_pending);
    input_safe_devices = input_last_devices = baseline;
    for(player = 0; player < MAX_PLAYERS; ++player)
    {
        s_player_input *input = input_players[player];
        s_input_native_blocks blocked = {0};
        player_input_reset(input);
        input_cancel_active_native(player, INPUT_DEVICE_NONE, -1);
        for(code = 0; code < PLAYER_INPUT_KEY_COUNT; ++code)
            if(baseline.keyboard[code])
            {
                blocked.keyboard[code] = 1;
                if(input) input->keys[code].game_blocked = 1;
            }
        for(slot = 0; slot < JOY_LIST_TOTAL; ++slot)
        {
            blocked.controllers[slot] = baseline.controllers[slot];
            if(input)
                for(code = 0; code < JOY_MAX_INPUTS; ++code)
                    if(baseline.controllers[slot] & (UINT64_C(1) << code))
                        input->controllers[slot][code].game_blocked = 1;
        }
        blocked.touch = baseline.touch;
        input_safe_blocks[player] = input_preview_blocks[player] = blocked;
        if(!input_native_walk_active)
        {
            s_playercontrols *controls = input_bindings[player];
            memset(&input_native_sources[player], 0, sizeof(input_native_sources[player]));
            memset(&input_preview_sources[player], 0, sizeof(input_preview_sources[player]));
            if(controls)
            {
                controls->cancelledkeyflags |= controls->keyflags;
                controls->keyflags = controls->newkeyflags = controls->releasedkeyflags = 0;
            }
        }
    }
    return 1;
}

int control_tick_context_active(void)
{
    if(control_input_execution_failed()) return 0;
    return !input_source_failed && input_tick_enabled &&
        (input_playback_selected ? input_playback_context_current :
         (!input_tick_timeline.active_valid ||
          input_tick_timeline.active_context_id == input_tick_timeline.context_id));
}

e_input_replay_result control_prepare_tick_input(s_playercontrols **playercontrols,
    int numplayers)
{
    e_input_replay_result result;
    if(input_execution_reject()) return INPUT_REPLAY_ERROR;
    if(input_source_failed || input_assigned_active || input_active_devices || input_active_frame)
        return INPUT_REPLAY_ERROR;
    if(input_playback_selected)
    {
        result = input_replay_peek(&input_replay);
        if(result == INPUT_REPLAY_READY && !control_tick_context_active())
            return INPUT_REPLAY_ERROR;
        return result;
    }
    if(!control_tick_context_active() || input_tick_timeline.active_valid ||
       !input_collect_live(playercontrols, numplayers) ||
       !input_timeline_publish_capture(&input_tick_timeline)) return INPUT_REPLAY_ERROR;
    return INPUT_REPLAY_READY;
}

int control_capture_tick_input(s_playercontrols **playercontrols, int numplayers)
{
    return control_prepare_tick_input(playercontrols, numplayers) == INPUT_REPLAY_READY;
}

e_input_replay_result control_begin_tick_input(s_playercontrols **playercontrols, int numplayers,
    uint64_t time, uint64_t *tick_id, uint64_t *context_id)
{
    s_input_tick_view view;
    e_input_replay_result result;
    if(input_execution_reject()) return INPUT_REPLAY_ERROR;
    if(input_source_failed || input_assigned_active || input_active_devices || input_active_frame)
        return INPUT_REPLAY_ERROR;
    if(input_playback_selected)
    {
        result = input_replay_peek(&input_replay);
        if(result != INPUT_REPLAY_READY) return result;
        if(!control_tick_context_active()) return INPUT_REPLAY_ERROR;
        result = input_replay_begin(&input_replay, time, &view);
        if(result != INPUT_REPLAY_READY) return result;
    }
    else
    {
        if(!control_tick_context_active() || input_tick_timeline.active_valid ||
           !input_timeline_begin(&input_tick_timeline, time, &view)) return INPUT_REPLAY_ERROR;
    }
    input_assigned_view = view;
    input_assigned_active = 1;
    input_context_fresh = 0;
    /* Observer failure never changes live admission. Retain its completed
     * prefix as FAILED, detach it, and continue with the original source. */
    if(input_recording && !input_recording_capture(input_recording, &view))
        input_fail_recording();
    if(!control_apply_input_tick(playercontrols, numplayers, &view))
    {
        if(input_recording)
        {
            if(!input_recording_abort(input_recording)) input_fail_recording();
            /* Damon V. Caskey - 2026-12-01
             * Pending stops also complete when their staged tick is aborted.
             * Release its backend borrow before the session may dispose of
             * its owner, matching successful tick completion. */
            else if(input_recording->state != INPUT_RECORDING_ACTIVE) input_recording = NULL;
        }
        if(input_playback_selected)
        {
            if(!input_replay_abort(&input_replay)) input_source_failed = 1;
        }
        else if(!input_timeline_abort(&input_tick_timeline)) input_source_failed = 1;
        input_assigned_active = 0;
        if(input_release_pending) input_release_unused_frames();
        return INPUT_REPLAY_ERROR;
    }
    input_tick_applied = 1;
    if(tick_id) *tick_id = view.tick_id;
    if(context_id) *context_id = view.context_id;
    return INPUT_REPLAY_READY;
}

int control_apply_tick_input(s_playercontrols **playercontrols, int numplayers,
    uint64_t time, uint64_t *tick_id, uint64_t *context_id)
{
    return control_begin_tick_input(playercontrols, numplayers, time,
        tick_id, context_id) == INPUT_REPLAY_READY;
}

int control_finish_tick_input(e_input_tick_outcome outcome, uint64_t world_time)
{
    int accepted;
    if(input_execution_reject()) return 0;
    if(!input_tick_applied || !input_assigned_active) return 0;
    if(input_playback_selected)
        accepted = input_replay_complete(&input_replay, outcome, world_time);
    else
        accepted = (outcome == INPUT_TICK_ADVANCED || outcome == INPUT_TICK_CONTEXT_RETIRED) &&
            input_timeline_commit(&input_tick_timeline);
    if(!accepted)
    {
        input_source_failed = 1;
        input_fail_recording();
    }
    else if(input_recording)
    {
        if(!input_recording_complete(input_recording, outcome, world_time)) input_fail_recording();
        else if(input_recording->state != INPUT_RECORDING_ACTIVE) input_recording = NULL;
    }
    input_tick_applied = 0;
    input_assigned_active = 0;
    if(!input_playback_selected && outcome == INPUT_TICK_CONTEXT_RETIRED)
        input_controlled_context = 0;
    memset(&input_assigned_view, 0, sizeof(input_assigned_view));
    if(input_release_pending) input_release_unused_frames();
    return accepted;
}

void control_commit_tick_input(void)
{
    e_input_tick_outcome outcome;
    uint64_t world_time;
    if(input_execution_reject()) return;
    if(!input_tick_applied) return;
    if(input_recording || input_playback_selected)
    {
        /* The compatibility wrapper has no authoritative resulting clock.
         * Leave this assigned tick available to the explicit finish API. */
        borShutdown(1, "Recorded input requires an explicit tick completion.");
        return;
    }
    outcome = control_tick_context_active() ? INPUT_TICK_ADVANCED : INPUT_TICK_CONTEXT_RETIRED;
    world_time = input_assigned_view.world_time + (outcome == INPUT_TICK_ADVANCED);
    if(!control_finish_tick_input(outcome, world_time))
        borShutdown(1, "Unable to commit player input tick.");
}

void control_update(s_playercontrols **playercontrols, int numplayers)
{
    if(input_execution == INPUT_EXECUTION_REPEAT) return;
    if(input_playback_selected || input_source_failed) return;
    if(input_collect_live(playercontrols, numplayers) && !input_active_devices)
    {
        control_apply_input_common(playercontrols, numplayers,
            &input_live_pending.devices);
        /* Legacy native-only loading has no future creator recipient. Keep
         * its polling bounded; explicit collection still owns the trace. */
        input_release_unused_frames();
    }
}

void control_update_input(s_playercontrols **playercontrols, int numplayers,
                         uint64_t time)
{
    if(input_execution == INPUT_EXECUTION_REPEAT) return;
    if(input_playback_selected || input_source_failed) return;
    if(input_tick_enabled || input_active_devices || input_active_frame)
    {
        input_collect_live(playercontrols, numplayers);
        return;
    }
    if(control_collect_input(playercontrols, numplayers, &input_live_frame))
    {
        if(!control_apply_input(playercontrols, numplayers, &input_live_frame, time))
            borShutdown(1, "Unable to apply player input frame.");
        input_frame_reset(&input_live_frame);
    }
}

void control_rumble(int port, int ratio, int msec)
{
    if(input_execution == INPUT_EXECUTION_REPEAT) return;
    #if SDL
    if(port < 0 || port >= JOY_LIST_TOTAL) return;
    if (joystick[port] != NULL && joystick_haptic[port] != NULL) {
        if(SDL_HapticRumblePlay(joystick_haptic[port], ratio, msec) != 0)
        {
            //printf( "Warning: Unable to play rumble! %s\n", SDL_GetError() );
        }
    }
    #endif
}

