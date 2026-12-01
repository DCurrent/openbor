/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Own source packets before hooks and publish them only when an assigned
 * input tick finishes. Readers keep their own cursor and the original IDs.
 * This is an in-memory segment, not a file format or a world checkpoint.
 */
#ifndef OPENBOR_INPUT_RECORDING_H
#define OPENBOR_INPUT_RECORDING_H

#include "input_timeline.h"

/* Native actions are a 64-bit mask. Platform bindings remain integer values;
 * the backend verifies its binding layout against this explicit contract. */
#define INPUT_RECORDING_BINDING_COUNT 64

typedef struct s_input_recording_player_config
{
    uint32_t processing;
    int settings[INPUT_RECORDING_BINDING_COUNT];
    int text_enabled;
    int mouse_relative;
    int cursor_visible;
} s_input_recording_player_config;

/* Controlled start clears transient queues, button/native state, shortcuts
 * and delivery sequences, then blocks held baseline controls until release.
 * The backend owns this operation. Attaching a recorder never performs it.
 * Players are owned values; initialize before resize/copy/free. */
typedef struct s_input_recording_descriptor
{
    s_input_device_state baseline;
    uint64_t first_tick_id;
    uint64_t context_id;
    uint64_t world_time;
    s_input_recording_player_config *players;
    size_t player_count;
    int keyboard_owner;
    int mouse_owner;
    int default_settings[INPUT_RECORDING_BINDING_COUNT];
    int relative_mouse_supported;
} s_input_recording_descriptor;

typedef enum e_input_tick_outcome
{
    INPUT_TICK_ADVANCED = 1,
    INPUT_TICK_CONTEXT_RETIRED
} e_input_tick_outcome;

typedef struct s_input_tick_completion
{
    e_input_tick_outcome outcome;
    uint64_t world_time;
} s_input_tick_completion;

typedef struct s_input_recorded_tick
{
    s_input_tick_packet packet;
    uint64_t tick_id;
    uint64_t context_id;
    uint64_t world_time;
    s_input_tick_completion completion;
} s_input_recorded_tick;

typedef enum e_input_recording_state
{
    INPUT_RECORDING_EMPTY = 0,
    INPUT_RECORDING_ACTIVE,
    INPUT_RECORDING_STOPPED,
    INPUT_RECORDING_FAILED
} e_input_recording_state;

typedef struct s_input_recording
{
    s_input_recording_descriptor descriptor;
    s_input_recorded_tick *records;
    size_t record_count;
    size_t record_capacity;
    s_input_recorded_tick staged;
    uint64_t generation;
    int initialized;
    int staged_valid;
    int stop_requested;
    e_input_recording_state state;
} s_input_recording;

/* READY is a source packet, EOF is a clean stopped segment, and ERROR must
 * never fall back to live input. Successful start can already be at EOF. */
typedef enum e_input_replay_result
{
    INPUT_REPLAY_ERROR = -1,
    INPUT_REPLAY_EOF = 0,
    INPUT_REPLAY_READY = 1
} e_input_replay_result;

typedef enum e_input_replay_state
{
    INPUT_REPLAY_STOPPED = 0,
    INPUT_REPLAY_AVAILABLE,
    INPUT_REPLAY_PENDING,
    INPUT_REPLAY_EXHAUSTED,
    INPUT_REPLAY_FAILED
} e_input_replay_state;

typedef struct s_input_replay
{
    const s_input_recording *recording;
    uint64_t generation;
    size_t index;
    e_input_replay_state state;
} s_input_replay;

void input_recording_descriptor_init(s_input_recording_descriptor *descriptor);
void input_recording_descriptor_free(s_input_recording_descriptor *descriptor);
int input_recording_descriptor_resize(s_input_recording_descriptor *descriptor,
    size_t player_count);
int input_recording_descriptor_copy(s_input_recording_descriptor *destination,
    const s_input_recording_descriptor *source);
int input_recording_descriptor_valid(const s_input_recording_descriptor *descriptor);

void input_recording_init(s_input_recording *recording);
void input_recording_free(s_input_recording *recording);
/* Start replaces an inactive segment transactionally. No cursor may still
 * borrow it. The descriptor is copied, including all player configuration. */
int input_recording_start(s_input_recording *recording,
    const s_input_recording_descriptor *descriptor);
/* Capture owns every source/fence value before hooks, including text and
 * preserve_baseline. Allocation/validation failure leaves recording unchanged
 * so the caller can retry before effects, or explicitly fail the segment. */
int input_recording_capture(s_input_recording *recording,
    const s_input_tick_view *view);
/* Completion allocates nothing. IDs stay contiguous within one context;
 * world_time is the actual resulting clock, not an assumed +1. A retired
 * context is the final record. Wrong completion fails the segment. */
int input_recording_complete(s_input_recording *recording,
    e_input_tick_outcome outcome, uint64_t world_time);
/* Abort is legal only before callbacks/effects and never advances history.
 * Stop during a staged tick requests a stop after complete/abort. Failure
 * retains the completed prefix for inspection but it is not replayable. */
int input_recording_abort(s_input_recording *recording);
int input_recording_stop(s_input_recording *recording);
void input_recording_fail(s_input_recording *recording);

void input_replay_init(s_input_replay *replay);
/* The completed recording must remain alive and unchanged until stop.
 * Independent cursors may borrow the same segment. Start validates the full
 * segment before replacing the caller's previous cursor. */
int input_replay_start(s_input_replay *replay, const s_input_recording *recording);
e_input_replay_result input_replay_peek(s_input_replay *replay);
/* Begin checks the actual world clock before any callback. The output remains
 * unchanged on EOF/error; views borrow the frozen recording through stop. */
e_input_replay_result input_replay_begin(s_input_replay *replay,
    uint64_t world_time, s_input_tick_view *view);
/* Verify observed outcome/resulting clock before advancing the independent
 * cursor. Mismatch is terminal and does not advance it. */
int input_replay_complete(s_input_replay *replay,
    e_input_tick_outcome outcome, uint64_t world_time);
int input_replay_abort(s_input_replay *replay);
void input_replay_stop(s_input_replay *replay);

#endif
