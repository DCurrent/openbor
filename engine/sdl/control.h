/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

#ifndef	CONTROL_H
#define	CONTROL_H

// Generic control stuff (keyboard+joystick).
#include <SDL_keycode.h>
#include "joysticks.h"
#include "player_input.h"
#include "input_timeline.h"
#include "input_recording.h"

#define	CONTROL_ESC                 SDL_SCANCODE_ESCAPE
#define	CONTROL_DEFAULT1_START		SDL_SCANCODE_RETURN
#define	CONTROL_DEFAULT1_UP         SDL_SCANCODE_UP
#define	CONTROL_DEFAULT1_DOWN		SDL_SCANCODE_DOWN
#define	CONTROL_DEFAULT1_LEFT		SDL_SCANCODE_LEFT
#define	CONTROL_DEFAULT1_RIGHT		SDL_SCANCODE_RIGHT
#define	CONTROL_DEFAULT1_FIRE1		SDL_SCANCODE_A
#define	CONTROL_DEFAULT1_FIRE2		SDL_SCANCODE_S
#define	CONTROL_DEFAULT1_FIRE3		SDL_SCANCODE_Z
#define	CONTROL_DEFAULT1_FIRE4		SDL_SCANCODE_X
#define	CONTROL_DEFAULT1_FIRE5		SDL_SCANCODE_D
#define	CONTROL_DEFAULT1_FIRE6		SDL_SCANCODE_F
/*
 * Damon V. Caskey
 * 2026-11-29
 * Extend the lower keyboard row from Z/X to Z/X/C/V for Attack 3-6.
 * FIRE5/6 retain the established Jump/Special bindings on D/F.
 */
#define CONTROL_DEFAULT1_FIRE7      SDL_SCANCODE_C
#define CONTROL_DEFAULT1_FIRE8      SDL_SCANCODE_V
#define	CONTROL_DEFAULT1_SCREENSHOT	SDL_SCANCODE_F12
#define	CONTROL_DEFAULT1_ESC        SDL_SCANCODE_ESCAPE

#define	CONTROL_DEFAULT2_UP			((JOY_LIST_FIRST + 1) + JOY_MAX_INPUTS)
#define	CONTROL_DEFAULT2_RIGHT		((JOY_LIST_FIRST + 2) + JOY_MAX_INPUTS)
#define	CONTROL_DEFAULT2_DOWN		((JOY_LIST_FIRST + 3) + JOY_MAX_INPUTS)
#define	CONTROL_DEFAULT2_LEFT		((JOY_LIST_FIRST + 4) + JOY_MAX_INPUTS)
#define CONTROL_DEFAULT2_FIRE1		((JOY_LIST_FIRST + 5) + JOY_MAX_INPUTS)
#define CONTROL_DEFAULT2_FIRE2		((JOY_LIST_FIRST + 6) + JOY_MAX_INPUTS)
#define	CONTROL_DEFAULT2_FIRE3		((JOY_LIST_FIRST + 7) + JOY_MAX_INPUTS)
#define	CONTROL_DEFAULT2_FIRE4		((JOY_LIST_FIRST + 8) + JOY_MAX_INPUTS)
#define	CONTROL_DEFAULT2_FIRE5		((JOY_LIST_FIRST + 9) + JOY_MAX_INPUTS)
#define	CONTROL_DEFAULT2_FIRE6		((JOY_LIST_FIRST + 10) + JOY_MAX_INPUTS)
#define CONTROL_DEFAULT2_START		((JOY_LIST_FIRST + 11) + JOY_MAX_INPUTS)
#define CONTROL_DEFAULT2_SCREENSHOT ((JOY_LIST_FIRST + 12) + JOY_MAX_INPUTS)
#define	CONTROL_DEFAULT2_ESC        ((JOY_LIST_FIRST + 15) + JOY_MAX_INPUTS)

#define	CONTROL_DEFAULT3_UP			((JOY_LIST_FIRST + 1) + (JOY_MAX_INPUTS * 2))
#define	CONTROL_DEFAULT3_RIGHT		((JOY_LIST_FIRST + 2) + (JOY_MAX_INPUTS * 2))
#define	CONTROL_DEFAULT3_DOWN		((JOY_LIST_FIRST + 3) + (JOY_MAX_INPUTS * 2))
#define	CONTROL_DEFAULT3_LEFT		((JOY_LIST_FIRST + 4) + (JOY_MAX_INPUTS * 2))
#define CONTROL_DEFAULT3_FIRE1		((JOY_LIST_FIRST + 5) + (JOY_MAX_INPUTS * 2))
#define CONTROL_DEFAULT3_FIRE2		((JOY_LIST_FIRST + 6) + (JOY_MAX_INPUTS * 2))
#define	CONTROL_DEFAULT3_FIRE3		((JOY_LIST_FIRST + 7) + (JOY_MAX_INPUTS * 2))
#define	CONTROL_DEFAULT3_FIRE4		((JOY_LIST_FIRST + 8) + (JOY_MAX_INPUTS * 2))
#define	CONTROL_DEFAULT3_FIRE5		((JOY_LIST_FIRST + 9) + (JOY_MAX_INPUTS * 2))
#define	CONTROL_DEFAULT3_FIRE6		((JOY_LIST_FIRST + 10) + (JOY_MAX_INPUTS * 2))
#define CONTROL_DEFAULT3_START		((JOY_LIST_FIRST + 11) + (JOY_MAX_INPUTS * 2))
#define CONTROL_DEFAULT3_SCREENSHOT ((JOY_LIST_FIRST + 12) + (JOY_MAX_INPUTS * 2))
#define	CONTROL_DEFAULT3_ESC        ((JOY_LIST_FIRST + 15) + (JOY_MAX_INPUTS * 2))

#define	CONTROL_DEFAULT4_UP			((JOY_LIST_FIRST + 1) + (JOY_MAX_INPUTS * 3))
#define	CONTROL_DEFAULT4_RIGHT		((JOY_LIST_FIRST + 2) + (JOY_MAX_INPUTS * 3))
#define	CONTROL_DEFAULT4_DOWN		((JOY_LIST_FIRST + 3) + (JOY_MAX_INPUTS * 3))
#define	CONTROL_DEFAULT4_LEFT		((JOY_LIST_FIRST + 4) + (JOY_MAX_INPUTS * 3))
#define CONTROL_DEFAULT4_FIRE1		((JOY_LIST_FIRST + 5) + (JOY_MAX_INPUTS * 3))
#define CONTROL_DEFAULT4_FIRE2		((JOY_LIST_FIRST + 6) + (JOY_MAX_INPUTS * 3))
#define	CONTROL_DEFAULT4_FIRE3		((JOY_LIST_FIRST + 7) + (JOY_MAX_INPUTS * 3))
#define	CONTROL_DEFAULT4_FIRE4		((JOY_LIST_FIRST + 8) + (JOY_MAX_INPUTS * 3))
#define	CONTROL_DEFAULT4_FIRE5		((JOY_LIST_FIRST + 9) + (JOY_MAX_INPUTS * 3))
#define	CONTROL_DEFAULT4_FIRE6		((JOY_LIST_FIRST + 10) + (JOY_MAX_INPUTS * 3))
#define CONTROL_DEFAULT4_START		((JOY_LIST_FIRST + 11) + (JOY_MAX_INPUTS * 3))
#define CONTROL_DEFAULT4_SCREENSHOT ((JOY_LIST_FIRST + 12) + (JOY_MAX_INPUTS * 3))
#define	CONTROL_DEFAULT4_ESC        ((JOY_LIST_FIRST + 15) + (JOY_MAX_INPUTS * 3))

#define	CONTROL_NONE				((JOY_LIST_FIRST + 1) + (JOY_MAX_INPUTS * 99)) //Kratus (20-04-21) value used to clear all keys

#define JOYBUTTON(index, btn) (1 + i * JOY_MAX_INPUTS + btn)
#define JOYAXIS(index, axis, dir) (JOYBUTTON(index, joysticks[index].NumButtons) + 2 * axis + dir)

#define SDLK_FIRST SDL_SCANCODE_UNKNOWN
#define SDLK_LAST  SDL_NUM_SCANCODES
#define SDL_GetKeyState SDL_GetKeyboardState
#define SDL_JoystickName(x) SDL_JoystickName(joystick[x])

typedef struct{
	int		settings[JOY_MAX_INPUTS];
	u64		keyflags, newkeyflags;
    /* Genuine native release edges, including a tap completed in this batch. */
    u64         releasedkeyflags;
    /* Removed native actions whose sources were cancelled, rather than
     * physically released. The engine consumes this mask at inputrefresh. */
    u64         cancelledkeyflags;
	int		kb_break;
}s_playercontrols;

void open_joystick(int i);
void close_joystick(int i);
void control_exit();
void control_init(int joy_enable);
int control_usejoy(int enable);
int control_getjoyenabled();

void control_setkey(s_playercontrols * pcontrols, u64 flag, int key);
int control_scankey();

void set_default_joystick_keynames(int i);
void reset_joystick_map(int i);
char* get_joystick_name(const char* name);
char *control_getkeyname(unsigned int keycode);
void control_update(s_playercontrols ** playercontrols, int numplayers);
/* Damon V. Caskey - 2026-11-30: collection also occurs in loading screens;
 * only this safe engine boundary may dispatch creator input scripts. */
void control_update_input(s_playercontrols **playercontrols, int numplayers,
                         uint64_t time);
/*
 * Damon V. Caskey
 * 2026-11-30
 * Collect a complete owned frame without running creator hooks. Initialize
 * caller storage before first use; successful collection replaces its previous
 * contents, including accumulated loading-time observations. Retained frames
 * have independent events and routing. Apply stages working copies without
 * merging live pending input or changing the supplied frame. Reentrant apply
 * and invalid input return false before dispatch. Normal wrappers retain
 * observations collected from a callback for the next safe application.
 * Explicit collection requires legacy mode; live tick capture owns its frame
 * together with cancellation metadata until commit. Explicit application is
 * still available for independent providers and equivalent restored state.
 */
int control_collect_input(s_playercontrols **playercontrols, int numplayers,
                          s_input_frame *frame);
int control_apply_input(s_playercontrols **playercontrols, int numplayers,
                        const s_input_frame *frame, uint64_t time);
/* Damon V. Caskey - 2026-12-01
 * Live gameplay captures once per outer update, then admits one immutable
 * source packet per simulation tick. Further ticks use held continuation;
 * loading polls reached from hooks remain future input until another capture.
 * The supplied-view sink shares admission with live ticks and never polls.
 * Fenced views require source-linked records and no older manual queue on an
 * affected player. Context selection is
 * idempotent; transitions cancel pending sources and block baseline holds.
 */
int control_set_tick_context(int enabled);
int control_tick_context_active(void);
int control_capture_tick_input(s_playercontrols **playercontrols, int numplayers);
int control_apply_tick_input(s_playercontrols **playercontrols, int numplayers,
    uint64_t time, uint64_t *tick_id, uint64_t *context_id);
/* Unrecorded-live compatibility only: assumes an ordinary +1 world advance.
 * Recorded/playback sources require the explicit completion API below. */
void control_commit_tick_input(void);
/* Damon V. Caskey - 2026-12-01
 * Source selection and recording are independent. Preparation captures live
 * input once per outer update, but only peeks at a playback cursor. READY,
 * EOF and ERROR are distinct; playback stays selected at EOF or failure until
 * an explicit stop. Finish reports the actual engine outcome after hooks and
 * simulation, including a context retired before its world advanced.
 */
e_input_replay_result control_prepare_tick_input(s_playercontrols **playercontrols,
    int numplayers);
e_input_replay_result control_begin_tick_input(s_playercontrols **playercontrols,
    int numplayers, uint64_t time, uint64_t *tick_id, uint64_t *context_id);
int control_finish_tick_input(e_input_tick_outcome outcome, uint64_t world_time);
int control_input_playback_active(void);
/* These C-only entry points support a controlled fresh-context recording.
 * Reset deliberately polls once for a held baseline, discards earlier source
 * history and resets input delivery state. The caller separately restores its
 * game world; this is not a world save/restore API. The fixed relative-mode
 * capability is part of the start contract. Attach is passive and requires
 * this fresh boundary before the first capture/admission. Playback restores
 * recorded input configuration/baseline, never local physical state.
 * Caller-owned recordings must outlive an attachment or playback cursor.
 */
int control_reset_live_input_context(s_playercontrols **playercontrols,
    int numplayers, uint64_t world_time, int relative_mouse_supported);
int control_start_input_recording(s_input_recording *recording,
    s_playercontrols **playercontrols, int numplayers);
int control_stop_input_recording(void);
int control_start_input_playback(const s_input_recording *recording,
    s_playercontrols **playercontrols, int numplayers, uint64_t world_time);
int control_stop_input_playback(void);
int control_apply_input_tick(s_playercontrols **playercontrols, int numplayers,
    const s_input_tick_view *view);
void control_set_player_input(int player_index, s_player_input *input);
void control_reset_player_input(int player_index, e_input_device device, int slot);
void control_set_input_callbacks(player_input_callback early,
                                 player_input_callback normal, void *context);
int control_input_get_owner(int device);
int control_input_set_processing(int player_index, uint32_t processing);
int control_input_set_owner(int device, int player_index);
int control_input_set_text(int player_index, int enable);
int control_input_get_text(int player_index);
int control_input_set_mouse_mode(int player_index, int relative);
int control_input_get_mouse_mode(int player_index);
int control_input_set_cursor(int player_index, int visible);
int control_input_get_cursor(int player_index);
void control_rumble(int port, int ratio, int msec);
int keyboard_getlastkey();

#ifdef ANDROID
#define MAX_POINTERS 30
typedef enum
{
    TOUCH_STATUS_UP,
    TOUCH_STATUS_DOWN
} touch_status;

typedef struct TouchStatus {
    float px[MAX_POINTERS];
    float py[MAX_POINTERS];
    SDL_FingerID pid[MAX_POINTERS];
    touch_status pstatus[MAX_POINTERS];
} TouchStatus;

int is_touchpad_vibration_enabled();
void control_update_android_touch(TouchStatus *touch_info, int maxp, Uint8* keystate, Uint8* keystate_def);
int is_touch_area(float x, float y);
#endif



#endif

