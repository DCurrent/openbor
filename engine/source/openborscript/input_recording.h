/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Creator-owned recording sessions. Commands run only at the engine's
 * dedicated input-session boundary; querying a session never advances it.
 */
#ifndef OPENBOR_SCRIPT_INPUT_RECORDING_H
#define OPENBOR_SCRIPT_INPUT_RECORDING_H

#include "../input_recording_session.h"

typedef enum e_input_session_command
{
    INPUT_SESSION_COMMAND_RESET_LIVE,
    INPUT_SESSION_COMMAND_START_RECORDING,
    INPUT_SESSION_COMMAND_STOP_RECORDING,
    INPUT_SESSION_COMMAND_START_PLAYBACK,
    INPUT_SESSION_COMMAND_STOP_PLAYBACK,
    INPUT_SESSION_COMMAND_LOAD,
    INPUT_SESSION_COMMAND_SAVE,
    INPUT_SESSION_COMMAND_DESTROY,
    INPUT_SESSION_COMMAND_END
} e_input_session_command;

typedef enum e_input_session_property
{
    INPUT_SESSION_PROPERTY_MODE,
    INPUT_SESSION_PROPERTY_RECORDING_STATE,
    INPUT_SESSION_PROPERTY_COMPLETION,
    INPUT_SESSION_PROPERTY_PLAYBACK_RESULT,
    INPUT_SESSION_PROPERTY_LAST_RESULT,
    INPUT_SESSION_PROPERTY_FILE_STATUS,
    INPUT_SESSION_PROPERTY_RECORD_COUNT,
    INPUT_SESSION_PROPERTY_PLAYBACK_INDEX,
    INPUT_SESSION_PROPERTY_PLAYER_COUNT,
    INPUT_SESSION_PROPERTY_FIRST_TICK_ID,
    INPUT_SESSION_PROPERTY_CONTEXT_ID,
    INPUT_SESSION_PROPERTY_WORLD_TIME,
    INPUT_SESSION_PROPERTY_RELATIVE_MOUSE_SUPPORTED,
    INPUT_SESSION_PROPERTY_BACKEND_BUSY,
    INPUT_SESSION_PROPERTY_RECOVERY_REQUIRED,
    INPUT_SESSION_PROPERTY_END
} e_input_session_property;

HRESULT openbor_create_input_recording_session(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount);
HRESULT openbor_input_recording_session_command(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount);
HRESULT openbor_get_input_recording_session_property(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount);

/* Registry cleanup follows backend teardown, not generic scriptheap cleanup.
 * Busy owners remain registered rather than freeing a borrowed recording.
 * Session identities are never reused, including after successful cleanup. */
void script_input_recording_clear(void);

/* The engine owns the legal command boundary, current player controls and
 * clock. These adapters may reset input delivery state, but never restore
 * game-world state or make an observer choose its source. */
int input_recording_script_commands_allowed(void);
e_input_recording_session_result input_recording_script_reset_live(
    s_input_recording_session *session, int relative_supported);
e_input_recording_session_result input_recording_script_start_recording(
    s_input_recording_session *session);
e_input_recording_session_result input_recording_script_start_playback(
    s_input_recording_session *session);
e_input_recording_session_result input_recording_script_stop_playback(
    s_input_recording_session *session);

#endif
