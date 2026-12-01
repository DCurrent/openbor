/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Session ownership surrounds the existing source and file APIs. Keep tick
 * admission, callbacks and world execution in their existing owners so a
 * later source provider does not need a second recording implementation.
 */
#include "input_recording_session.h"
#include "input_source.h"
#include <stdlib.h>

struct s_input_recording_session
{
    s_input_recording *recording;
    e_input_recording_session_mode mode;
    e_input_recording_session_completion completion;
    e_input_recording_session_result last_result;
    e_input_recording_file_status file_status;
    e_input_replay_result playback_result;
    size_t playback_index;
};

static e_input_recording_session_result session_result(
    s_input_recording_session *session, e_input_recording_session_result result)
{
    if(session) session->last_result = result;
    return result;
}

static e_input_recording_session_result session_file_result(
    s_input_recording_session *session, e_input_recording_session_result result,
    e_input_recording_file_status detail)
{
    if(session) session->file_status = detail;
    return session_result(session, result);
}

/* This is inspection, not input_replay_peek(): even validation through that
 * function can mutate a cursor. The backend remains responsible for actual
 * admission validation. Retired in-flight ticks remain pending until their
 * explicit completion supplies the final outcome. */
static e_input_replay_result session_replay_result(
    const s_input_recording_session *session, const s_input_source_status *source)
{
    if(source->source_failed || !source->playback_selected ||
       source->playback_generation != session->recording->generation ||
       source->playback_index > session->recording->record_count)
        return INPUT_REPLAY_ERROR;
    if(source->playback_state == INPUT_REPLAY_EXHAUSTED)
        return source->playback_index == session->recording->record_count ?
            INPUT_REPLAY_EOF : INPUT_REPLAY_ERROR;
    if(source->playback_state == INPUT_REPLAY_PENDING)
        return INPUT_REPLAY_READY;
    if(source->playback_state == INPUT_REPLAY_AVAILABLE &&
       source->playback_context_current)
        return INPUT_REPLAY_READY;
    return INPUT_REPLAY_ERROR;
}

static int session_terminal_completion(const s_input_recording_session *session)
{
    return session->completion == INPUT_SESSION_COMPLETION_EOF ||
        session->completion == INPUT_SESSION_COMPLETION_FAILED;
}

static void session_inspect(s_input_recording_session *session,
    s_input_source_status *source)
{
    control_get_input_source_status(source);
    if(source->recording == session->recording)
    {
        /* Aborting a staged stop clears stop_requested before a source
         * releases its attachment. Retain the stopping report for as long
         * as that stopped owner is still borrowed; inspection cannot detach. */
        session->mode = (session->recording->stop_requested ||
            session->recording->state == INPUT_RECORDING_STOPPED) ?
            INPUT_SESSION_STOPPING : INPUT_SESSION_RECORDING;
    }
    else if(source->playback == session->recording)
    {
        session->mode = INPUT_SESSION_PLAYBACK;
        session->playback_index = source->playback_index;
        session->playback_result = session_replay_result(session, source);
        if(session->playback_result == INPUT_REPLAY_EOF)
            session->completion = INPUT_SESSION_COMPLETION_EOF;
        else if(session->playback_result == INPUT_REPLAY_ERROR)
            session->completion = INPUT_SESSION_COMPLETION_FAILED;
    }
    else if(session->mode == INPUT_SESSION_RECORDING || session->mode == INPUT_SESSION_STOPPING)
    {
        session->mode = INPUT_SESSION_IDLE;
        if(session->recording->state == INPUT_RECORDING_FAILED)
            session->completion = INPUT_SESSION_COMPLETION_FAILED;
        else if(session->recording->state == INPUT_RECORDING_STOPPED)
            session->completion = INPUT_SESSION_COMPLETION_STOPPED;
        else session->completion = INPUT_SESSION_COMPLETION_INTERRUPTED;
    }
    else if(session->mode == INPUT_SESSION_PLAYBACK)
    {
        session->mode = INPUT_SESSION_IDLE;
        /* Complete player teardown can erase the cursor in finish_tick.
         * The stored recording cannot prove how far that cursor ran. Keep
         * a previously observed terminal result, otherwise report loss of
         * attachment without inventing an EOF or replay success. */
        if(!session_terminal_completion(session))
            session->completion = INPUT_SESSION_COMPLETION_INTERRUPTED;
    }
}

static int session_storage_available(const s_input_recording_session *session,
    const s_input_source_status *source)
{
    const s_input_recording *recording = session->recording;
    return source->idle && session->mode == INPUT_SESSION_IDLE &&
        source->recording != recording && source->playback != recording &&
        recording->state != INPUT_RECORDING_ACTIVE && !recording->staged_valid &&
        !recording->stop_requested;
}

static void session_new_operation(s_input_recording_session *session)
{
    session->completion = INPUT_SESSION_COMPLETION_NONE;
    session->playback_index = 0;
    session->playback_result = INPUT_REPLAY_ERROR;
}

s_input_recording_session *input_recording_session_create(void)
{
    s_input_recording_session *session = (calloc)(1, sizeof(*session));
    if(!session) return NULL;
    session->recording = (malloc)(sizeof(*session->recording));
    if(!session->recording)
    {
        (free)(session);
        return NULL;
    }
    input_recording_init(session->recording);
    session->playback_result = INPUT_REPLAY_ERROR;
    return session;
}

e_input_recording_session_result input_recording_session_destroy(
    s_input_recording_session **session)
{
    s_input_source_status source;
    s_input_recording_session *owned;
    if(!session) return INPUT_SESSION_INVALID_ARGUMENT;
    owned = *session;
    if(!owned) return INPUT_SESSION_OK;
    session_inspect(owned, &source);
    if(!session_storage_available(owned, &source))
        return session_result(owned, INPUT_SESSION_BUSY);
    input_recording_free(owned->recording);
    (free)(owned->recording);
    (free)(owned);
    *session = NULL;
    return INPUT_SESSION_OK;
}

e_input_recording_session_result input_recording_session_get_status(
    s_input_recording_session *session, s_input_recording_session_status *status)
{
    s_input_source_status source;
    const s_input_recording_descriptor *descriptor;
    if(!session || !status) return INPUT_SESSION_INVALID_ARGUMENT;
    session_inspect(session, &source);
    descriptor = &session->recording->descriptor;
    status->mode = session->mode;
    status->recording_state = session->recording->state;
    status->completion = session->completion;
    status->playback_result = session->playback_result;
    status->last_result = session->last_result;
    status->file_status = session->file_status;
    status->record_count = session->recording->record_count;
    status->playback_index = session->playback_index;
    status->player_count = descriptor->player_count;
    status->first_tick_id = descriptor->first_tick_id;
    status->context_id = descriptor->context_id;
    status->world_time = descriptor->world_time;
    status->relative_mouse_supported = descriptor->relative_mouse_supported;
    status->backend_busy = !source.idle;
    status->recovery_required = source.source_failed != 0;
    return INPUT_SESSION_OK;
}

e_input_recording_session_result input_recording_session_reset_live(
    s_input_recording_session *session, struct s_playercontrols **controls,
    int player_count, uint64_t world_time, int relative_mouse_supported)
{
    s_input_source_status source;
    if(!session || !controls || player_count < 1 ||
       (relative_mouse_supported != 0 && relative_mouse_supported != 1))
        return session_result(session, INPUT_SESSION_INVALID_ARGUMENT);
    session_inspect(session, &source);
    if(!session_storage_available(session, &source) || source.recording ||
       source.playback || source.playback_selected)
        return session_result(session, INPUT_SESSION_BUSY);
    if(!control_reset_live_input_context(controls, player_count, world_time, relative_mouse_supported))
        return session_result(session, INPUT_SESSION_BACKEND_ERROR);
    return session_result(session, INPUT_SESSION_OK);
}

e_input_recording_session_result input_recording_session_start_recording(
    s_input_recording_session *session, struct s_playercontrols **controls,
    int player_count)
{
    s_input_source_status source;
    if(!session || !controls || player_count < 1)
        return session_result(session, INPUT_SESSION_INVALID_ARGUMENT);
    session_inspect(session, &source);
    if(!session_storage_available(session, &source) || source.recording)
        return session_result(session, INPUT_SESSION_BUSY);
    if(source.source_failed)
        return session_result(session, INPUT_SESSION_BACKEND_ERROR);
    if(!control_start_input_recording(session->recording, controls, player_count))
        return session_result(session, INPUT_SESSION_BACKEND_ERROR);
    session_new_operation(session);
    session->mode = INPUT_SESSION_RECORDING;
    return session_result(session, INPUT_SESSION_OK);
}

e_input_recording_session_result input_recording_session_stop_recording(
    s_input_recording_session *session)
{
    s_input_source_status source;
    if(!session) return INPUT_SESSION_INVALID_ARGUMENT;
    session_inspect(session, &source);
    if(source.recording && source.recording != session->recording)
        return session_result(session, INPUT_SESSION_BUSY);
    if(session->mode == INPUT_SESSION_PLAYBACK)
        return session_result(session, INPUT_SESSION_INVALID_STATE);
    if(source.recording == session->recording)
    {
        if(!control_stop_input_recording())
            return session_result(session, INPUT_SESSION_BACKEND_ERROR);
        session_inspect(session, &source);
        if(source.recording == session->recording || session->recording->staged_valid)
            return session_result(session, INPUT_SESSION_PENDING);
    }
    return session_result(session, INPUT_SESSION_OK);
}

e_input_recording_session_result input_recording_session_start_playback(
    s_input_recording_session *session, struct s_playercontrols **controls,
    int player_count, uint64_t world_time)
{
    s_input_source_status source;
    if(!session || !controls || player_count < 1)
        return session_result(session, INPUT_SESSION_INVALID_ARGUMENT);
    session_inspect(session, &source);
    if(!session_storage_available(session, &source) || source.recording ||
       source.playback || source.playback_selected)
        return session_result(session, INPUT_SESSION_BUSY);
    if(source.source_failed)
        return session_result(session, INPUT_SESSION_BACKEND_ERROR);
    if(session->recording->state != INPUT_RECORDING_STOPPED)
        return session_result(session, INPUT_SESSION_INVALID_STATE);
    if(!control_start_input_playback(session->recording, controls, player_count, world_time))
        return session_result(session, INPUT_SESSION_BACKEND_ERROR);
    session_new_operation(session);
    session->mode = INPUT_SESSION_PLAYBACK;
    session_inspect(session, &source); /* Empty segments are already at EOF. */
    return session_result(session, INPUT_SESSION_OK);
}

e_input_recording_session_result input_recording_session_stop_playback(
    s_input_recording_session *session)
{
    s_input_source_status source;
    int stopped;
    if(!session) return INPUT_SESSION_INVALID_ARGUMENT;
    session_inspect(session, &source);
    if((source.playback && source.playback != session->recording) ||
       (source.playback_selected && source.playback != session->recording))
        return session_result(session, INPUT_SESSION_BUSY);
    if(session->mode == INPUT_SESSION_RECORDING || session->mode == INPUT_SESSION_STOPPING)
        return session_result(session, INPUT_SESSION_INVALID_STATE);
    if(source.playback == session->recording)
    {
        if(!source.idle || source.recording)
            return session_result(session, INPUT_SESSION_BUSY);
        stopped = control_stop_input_playback();
        session_inspect(session, &source);
        if(!stopped)
        {
            if(source.source_failed && !session_terminal_completion(session))
                session->completion = INPUT_SESSION_COMPLETION_FAILED;
            return session_result(session, INPUT_SESSION_BACKEND_ERROR);
        }
        if(!session_terminal_completion(session))
            session->completion = INPUT_SESSION_COMPLETION_STOPPED;
    }
    /* The backend's stop is idempotent after detachment, even when its prior
     * host-mode reconciliation failed. Do not mistake that no-op for recovery. */
    if(source.source_failed)
        return session_result(session, INPUT_SESSION_BACKEND_ERROR);
    return session_result(session, INPUT_SESSION_OK);
}

e_input_recording_session_result input_recording_session_load(
    s_input_recording_session *session, const char *path)
{
    s_input_source_status source;
    s_input_recording *loaded;
    e_input_recording_file_status detail;
    FILE *stream;
    int closed;
    if(!session || !path || !*path)
        return session_file_result(session, INPUT_SESSION_INVALID_ARGUMENT,
            INPUT_RECORDING_FILE_INVALID_ARGUMENT);
    session_inspect(session, &source);
    if(!session_storage_available(session, &source))
        return session_file_result(session, INPUT_SESSION_BUSY, INPUT_RECORDING_FILE_INVALID_STATE);
    loaded = (malloc)(sizeof(*loaded));
    if(!loaded)
        return session_file_result(session, INPUT_SESSION_OUT_OF_MEMORY,
            INPUT_RECORDING_FILE_OUT_OF_MEMORY);
    input_recording_init(loaded);
    stream = fopen(path, "rb");
    if(!stream)
    {
        (free)(loaded);
        return session_file_result(session, INPUT_SESSION_FILE_ERROR, INPUT_RECORDING_FILE_IO_ERROR);
    }
    detail = input_recording_file_read(stream, loaded);
    closed = fclose(stream);
    if(detail == INPUT_RECORDING_FILE_OK && closed != 0) detail = INPUT_RECORDING_FILE_IO_ERROR;
    if(detail != INPUT_RECORDING_FILE_OK)
    {
        input_recording_free(loaded);
        (free)(loaded);
        return session_file_result(session, INPUT_SESSION_FILE_ERROR, detail);
    }
    /* Closing is part of this operation, unlike the borrowing codec API.
     * Until it succeeds, the previous object and every owned value survive.
     * This new private object has no borrowers and needs no further allocation
     * when it takes ownership. Session handles remain stable across loads. */
    input_recording_free(session->recording);
    (free)(session->recording);
    session->recording = loaded;
    session_new_operation(session);
    return session_file_result(session, INPUT_SESSION_OK, INPUT_RECORDING_FILE_OK);
}

e_input_recording_session_result input_recording_session_save(
    s_input_recording_session *session, const char *path)
{
    s_input_source_status source;
    s_input_replay validation = {0};
    e_input_recording_file_status detail;
    FILE *stream;
    int closed;
    if(!session || !path || !*path)
        return session_file_result(session, INPUT_SESSION_INVALID_ARGUMENT,
            INPUT_RECORDING_FILE_INVALID_ARGUMENT);
    session_inspect(session, &source);
    if(!session_storage_available(session, &source))
        return session_file_result(session, INPUT_SESSION_BUSY, INPUT_RECORDING_FILE_INVALID_STATE);
    /* Reject unstarted/failed/invalid storage before fopen("wb") can truncate
     * a destination. Once writing starts, the direct-output failure contract
     * applies; pathname replacement/durability belong to the caller. */
    if(!input_replay_start(&validation, session->recording))
        return session_file_result(session, INPUT_SESSION_INVALID_STATE, INPUT_RECORDING_FILE_INVALID_STATE);
    input_replay_stop(&validation);
    stream = fopen(path, "wb");
    if(!stream)
        return session_file_result(session, INPUT_SESSION_FILE_ERROR, INPUT_RECORDING_FILE_IO_ERROR);
    detail = input_recording_file_write(stream, session->recording);
    closed = fclose(stream);
    if(detail == INPUT_RECORDING_FILE_OK && closed != 0) detail = INPUT_RECORDING_FILE_IO_ERROR;
    return session_file_result(session,
        detail == INPUT_RECORDING_FILE_OK ? INPUT_SESSION_OK : INPUT_SESSION_FILE_ERROR, detail);
}

const char *input_recording_session_result_string(e_input_recording_session_result result)
{
    switch(result)
    {
        case INPUT_SESSION_OK: return "success";
        case INPUT_SESSION_PENDING: return "waiting for the recording attachment to finish stopping";
        case INPUT_SESSION_INVALID_ARGUMENT: return "invalid session argument";
        case INPUT_SESSION_INVALID_STATE: return "session data or mode does not permit this operation";
        case INPUT_SESSION_BUSY: return "input activity or an attached owner prevents this operation";
        case INPUT_SESSION_BACKEND_ERROR: return "input backend refused the transition or requires recovery";
        case INPUT_SESSION_FILE_ERROR: return "recording file operation failed";
        case INPUT_SESSION_OUT_OF_MEMORY: return "unable to allocate recording session storage";
        default: return "unknown input recording session result";
    }
}
