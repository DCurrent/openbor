/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Own one tick recording and coordinate its source attachments and files.
 * Simulation admission remains in the input backend. This layer never
 * collects a tick, runs creator hooks, or restores a game-world checkpoint.
 */
#ifndef OPENBOR_INPUT_RECORDING_SESSION_H
#define OPENBOR_INPUT_RECORDING_SESSION_H

#include "input_recording_file.h"

struct s_playercontrols;
typedef struct s_input_recording_session s_input_recording_session;

typedef enum e_input_recording_session_mode
{
    INPUT_SESSION_IDLE = 0,
    INPUT_SESSION_RECORDING,
    INPUT_SESSION_STOPPING,
    INPUT_SESSION_PLAYBACK
} e_input_recording_session_mode;

typedef enum e_input_recording_session_result
{
    INPUT_SESSION_OK = 0,
    INPUT_SESSION_PENDING,
    INPUT_SESSION_INVALID_ARGUMENT,
    INPUT_SESSION_INVALID_STATE,
    INPUT_SESSION_BUSY,
    INPUT_SESSION_BACKEND_ERROR,
    INPUT_SESSION_FILE_ERROR,
    INPUT_SESSION_OUT_OF_MEMORY
} e_input_recording_session_result;

/* Completion is retained until a successful start/load. EOF and failure do
 * not release a playback borrow. INTERRUPTED means the backend released or
 * replaced the source before the session observed its terminal outcome. */
typedef enum e_input_recording_session_completion
{
    INPUT_SESSION_COMPLETION_NONE = 0,
    INPUT_SESSION_COMPLETION_STOPPED,
    INPUT_SESSION_COMPLETION_EOF,
    INPUT_SESSION_COMPLETION_FAILED,
    INPUT_SESSION_COMPLETION_INTERRUPTED
} e_input_recording_session_completion;

typedef struct s_input_recording_session_status
{
    e_input_recording_session_mode mode;
    e_input_recording_state recording_state;
    e_input_recording_session_completion completion;
    e_input_replay_result playback_result; /* Meaningful during playback. */
    e_input_recording_session_result last_result;
    e_input_recording_file_status file_status; /* Last load/save detail. */
    size_t record_count;
    size_t playback_index;
    size_t player_count;
    uint64_t first_tick_id;
    uint64_t context_id;
    uint64_t world_time; /* Controlled-start clock, not a restored world. */
    int relative_mouse_supported;
    int backend_busy;
    int recovery_required;
} s_input_recording_session_status;

/* Sessions and their private recordings have stable ownership. Use these
 * operations on the engine thread; never copy a handle's pointed-to object.
 * No mutable recording or borrowing cursor escapes this interface. */
s_input_recording_session *input_recording_session_create(void);
/* Destroy refuses active/busy storage and leaves *session intact on error.
 * Stop explicitly first; deferred stops must finish/abort assigned work and
 * release the backend's attachment before disposal.
 * Successful destruction clears *session. Null *session values are already done. */
e_input_recording_session_result input_recording_session_destroy(
    s_input_recording_session **session);

/* Reconcile retained backend state only: no polling, hooks, cursor advance,
 * host-mode change, or automatic source stop. Querying does not erase the
 * last command result. Descriptor fields permit preparing an equivalent
 * world without exposing the owned recording's storage. */
e_input_recording_session_result input_recording_session_get_status(
    s_input_recording_session *session, s_input_recording_session_status *status);

/* Explicitly establish/recover a live controlled context with current player
 * objects. No observer or playback may be attached. This deliberately resets
 * input state, while retaining the session's previous recording. The caller
 * separately prepares its equivalent world and configures player policies. */
e_input_recording_session_result input_recording_session_reset_live(
    s_input_recording_session *session, struct s_playercontrols **controls,
    int player_count, uint64_t world_time, int relative_mouse_supported);
/* Passive attach at an already-fresh controlled boundary. It may observe live
 * input or another session's playback. Neither source selection nor the world
 * is reset here; failed attachment preserves the previous owned recording. */
e_input_recording_session_result input_recording_session_start_recording(
    s_input_recording_session *session, struct s_playercontrols **controls,
    int player_count);
e_input_recording_session_result input_recording_session_stop_recording(
    s_input_recording_session *session);
e_input_recording_session_result input_recording_session_start_playback(
    s_input_recording_session *session, struct s_playercontrols **controls,
    int player_count, uint64_t world_time);
/* EOF/error stay selected until this explicit operation. Returning may fail
 * after playback has detached while leaving live input blocked; status
 * reports recovery_required and only an explicit reset repairs that state.
 * Repeating stop never claims to have repaired a failed live return. */
e_input_recording_session_result input_recording_session_stop_playback(
    s_input_recording_session *session);

/* Paths are borrowed for this synchronous operation, with no fixed length
 * cap. The session owns open/close. Both calls require inactive owned storage
 * and a safe backend boundary. Foreign idle attachments are left untouched.
 * Load publishes a new private owner only after decode AND close succeed;
 * every error preserves the previous recording. Loading never selects it.
 * Save validates the stopped recording before opening/truncating its output.
 * It writes directly:
 * I/O failure can leave a partial file, so callers requiring atomic pathname
 * publication must choose a temporary output and arrange replacement. */
e_input_recording_session_result input_recording_session_load(
    s_input_recording_session *session, const char *path);
e_input_recording_session_result input_recording_session_save(
    s_input_recording_session *session, const char *path);
const char *input_recording_session_result_string(
    e_input_recording_session_result result);

#endif
