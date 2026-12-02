/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Keep creator session ownership outside the legacy recorder and scriptheap.
 * Handles are unsigned integer identities, not engine pointers or callback
 * event tokens. Only the session core can attach, replace or free storage.
 */
#include "scriptcommon.h"

#include <stdint.h>
#include <stdlib.h>

typedef struct s_script_input_recording
{
    uint64_t identity;
    s_input_recording_session *session;
    e_input_recording_session_result last_result;
    struct s_script_input_recording *next;
} s_script_input_recording;

static s_script_input_recording *script_input_recordings;
static uint64_t script_input_recording_next_identity;

static int recording_script_arguments(ScriptVariant **arguments,
    ScriptVariant **result, int count, int minimum, int maximum)
{
    int index;

    if(!result || !*result || count < minimum || count > maximum ||
       (count && !arguments))
    {
        return 0;
    }
    for(index = 0; index < count; ++index)
    {
        if(!arguments[index])
        {
            return 0;
        }
    }
    ScriptVariant_Clear(*result);
    return 1;
}

static HRESULT recording_script_failure(ScriptVariant **result,
    const char *function)
{
    printf("\nScript error: %s. Invalid recording session or argument.\n",
        function);
    if(result)
    {
        *result = NULL;
    }
    return E_FAIL;
}

/*
 * Damon V. Caskey - 2026-12-02
 * Selectors and Boolean policy values must be nonnegative exact integers.
 * Generic C unsigned conversion wraps negative signed values, which must not
 * turn an invalid selector into a large valid limit or session policy value.
 * Reject fractions, strings and pointer tokens before numeric conversion.
 */
static int recording_script_number(ScriptVariant *argument,
    uint64_t maximum, uint64_t *value)
{
    if(!argument || (argument->vt != VT_INTEGER &&
       argument->vt != VT_INTEGER64 && argument->vt != VT_UINTEGER64))
    {
        return 0;
    }
    return SUCCEEDED(ScriptVariant_NonnegativeUnsigned64Value(argument, value)) &&
        *value <= maximum;
}

static s_script_input_recording *recording_script_find(
    const ScriptVariant *argument)
{
    s_script_input_recording *entry;

    /* Preserve the handle's distinct variant type through script variables.
     * Matching a registered identity happens before any session dereference. */
    if(!argument || argument->vt != VT_UINTEGER64 || !argument->ullVal)
    {
        return NULL;
    }
    for(entry = script_input_recordings; entry; entry = entry->next)
    {
        if(entry->identity == argument->ullVal)
        {
            return entry;
        }
    }
    return NULL;
}

static HRESULT recording_script_integer(ScriptVariant *result, int value)
{
    ScriptVariant_ChangeType(result, VT_INTEGER);
    result->lVal = value;
    return S_OK;
}

static HRESULT recording_script_unsigned(ScriptVariant *result, uint64_t value)
{
    ScriptVariant_ChangeType(result, VT_UINTEGER64);
    result->ullVal = value;
    return S_OK;
}

static void recording_script_remove(s_script_input_recording *entry)
{
    s_script_input_recording **link = &script_input_recordings;

    while(*link && *link != entry)
    {
        link = &(*link)->next;
    }
    if(*link)
    {
        *link = entry->next;
        (free)(entry);
    }
}

HRESULT openbor_create_input_recording_session(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    s_script_input_recording *entry;

    if(!recording_script_arguments(varlist, pretvar, paramCount, 0, 0))
    {
        return recording_script_failure(pretvar,
            "create_input_recording_session()");
    }

    /* Never wrap an identity or reuse a destroyed session's number. Memory
     * exhaustion and exhausted identity representation both return empty. */
    if(script_input_recording_next_identity == UINT64_MAX)
    {
        return S_OK;
    }
    entry = (malloc)(sizeof(*entry));
    if(!entry)
    {
        return S_OK;
    }
    entry->session = input_recording_session_create();
    if(!entry->session)
    {
        (free)(entry);
        return S_OK;
    }
    entry->identity = ++script_input_recording_next_identity;
    entry->last_result = INPUT_SESSION_OK;
    entry->next = script_input_recordings;
    script_input_recordings = entry;
    return recording_script_unsigned(*pretvar, entry->identity);
}

HRESULT openbor_input_recording_session_command(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    const char *function = "input_recording_session_command(session, command[, argument])";
    s_script_input_recording *entry;
    ScriptVariantStringView path = {0};
    uint64_t command, relative_supported = 0;
    e_input_recording_session_result result;

    if(!recording_script_arguments(varlist, pretvar, paramCount, 2, 3) ||
       !(entry = recording_script_find(varlist[0])) ||
       !recording_script_number(varlist[1], INPUT_SESSION_COMMAND_END - 1,
           &command))
    {
        return recording_script_failure(pretvar, function);
    }

    switch(command)
    {
        case INPUT_SESSION_COMMAND_RESET_LIVE:
            if(paramCount == 3 &&
               !recording_script_number(varlist[2], 1, &relative_supported))
            {
                return recording_script_failure(pretvar, function);
            }
            break;

        case INPUT_SESSION_COMMAND_LOAD:
        case INPUT_SESSION_COMMAND_SAVE:
            if(paramCount != 3 || varlist[2]->vt != VT_STR ||
               FAILED(ScriptVariant_GetStringView(varlist[2], NULL, 0, &path)) ||
               !path.length)
            {
                return recording_script_failure(pretvar, function);
            }
            break;

        default:
            if(paramCount != 2)
            {
                return recording_script_failure(pretvar, function);
            }
            break;
    }

    /* Reject commands from simulation callbacks without retaining a request.
     * Creators decide when to act in inputsession.c; status stays readable
     * after EOF or a blocked source so that UI can request an explicit stop. */
    if(!input_recording_script_commands_allowed())
    {
        entry->last_result = INPUT_SESSION_BUSY;
        return recording_script_integer(*pretvar, entry->last_result);
    }

    switch(command)
    {
        case INPUT_SESSION_COMMAND_RESET_LIVE:
            result = input_recording_script_reset_live(entry->session,
                (int)relative_supported);
            break;
        case INPUT_SESSION_COMMAND_START_RECORDING:
            result = input_recording_script_start_recording(entry->session);
            break;
        case INPUT_SESSION_COMMAND_STOP_RECORDING:
            result = input_recording_session_stop_recording(entry->session);
            break;
        case INPUT_SESSION_COMMAND_START_PLAYBACK:
            result = input_recording_script_start_playback(entry->session);
            break;
        case INPUT_SESSION_COMMAND_STOP_PLAYBACK:
            result = input_recording_script_stop_playback(entry->session);
            break;
        case INPUT_SESSION_COMMAND_LOAD:
            result = input_recording_session_load(entry->session, path.string);
            break;
        case INPUT_SESSION_COMMAND_SAVE:
            result = input_recording_session_save(entry->session, path.string);
            break;
        case INPUT_SESSION_COMMAND_DESTROY:
            result = input_recording_session_destroy(&entry->session);
            if(result == INPUT_SESSION_OK)
            {
                recording_script_remove(entry);
                return recording_script_integer(*pretvar, result);
            }
            break;
        default:
            return recording_script_failure(pretvar, function);
    }

    /* The registry retains adapter refusals as well as session results.
     * Reading core status must not erase the last creator command outcome. */
    entry->last_result = result;
    return recording_script_integer(*pretvar, result);
}

HRESULT openbor_get_input_recording_session_property(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    const char *function = "get_input_recording_session_property(session, property)";
    s_script_input_recording *entry;
    s_input_recording_session_status status;
    uint64_t property;

    if(!recording_script_arguments(varlist, pretvar, paramCount, 2, 2) ||
       !(entry = recording_script_find(varlist[0])) ||
       !recording_script_number(varlist[1], INPUT_SESSION_PROPERTY_END - 1,
           &property) ||
       input_recording_session_get_status(entry->session, &status) != INPUT_SESSION_OK)
    {
        return recording_script_failure(pretvar, function);
    }

    switch(property)
    {
        case INPUT_SESSION_PROPERTY_MODE:
            return recording_script_integer(*pretvar, status.mode);
        case INPUT_SESSION_PROPERTY_RECORDING_STATE:
            return recording_script_integer(*pretvar, status.recording_state);
        case INPUT_SESSION_PROPERTY_COMPLETION:
            return recording_script_integer(*pretvar, status.completion);
        case INPUT_SESSION_PROPERTY_PLAYBACK_RESULT:
            return recording_script_integer(*pretvar, status.playback_result);
        case INPUT_SESSION_PROPERTY_LAST_RESULT:
            return recording_script_integer(*pretvar, entry->last_result);
        case INPUT_SESSION_PROPERTY_FILE_STATUS:
            return recording_script_integer(*pretvar, status.file_status);
        case INPUT_SESSION_PROPERTY_RECORD_COUNT:
            return recording_script_unsigned(*pretvar, status.record_count);
        case INPUT_SESSION_PROPERTY_PLAYBACK_INDEX:
            return recording_script_unsigned(*pretvar, status.playback_index);
        case INPUT_SESSION_PROPERTY_PLAYER_COUNT:
            return recording_script_unsigned(*pretvar, status.player_count);
        case INPUT_SESSION_PROPERTY_FIRST_TICK_ID:
            return recording_script_unsigned(*pretvar, status.first_tick_id);
        case INPUT_SESSION_PROPERTY_CONTEXT_ID:
            return recording_script_unsigned(*pretvar, status.context_id);
        case INPUT_SESSION_PROPERTY_WORLD_TIME:
            return recording_script_unsigned(*pretvar, status.world_time);
        case INPUT_SESSION_PROPERTY_RELATIVE_MOUSE_SUPPORTED:
            return recording_script_integer(*pretvar, status.relative_mouse_supported);
        case INPUT_SESSION_PROPERTY_BACKEND_BUSY:
            return recording_script_integer(*pretvar, status.backend_busy);
        case INPUT_SESSION_PROPERTY_RECOVERY_REQUIRED:
            return recording_script_integer(*pretvar, status.recovery_required);
        default:
            return recording_script_failure(pretvar, function);
    }
}

void script_input_recording_clear(void)
{
    s_script_input_recording *entry = script_input_recordings;

    /* Backend teardown normally makes every owner disposable. If a caller
     * arrives early, preserve borrowed owners and their handle identities.
     * This does not request stops, detach sources, or cancel assigned ticks. */
    while(entry)
    {
        s_script_input_recording *next = entry->next;
        if(input_recording_session_destroy(&entry->session) == INPUT_SESSION_OK)
        {
            recording_script_remove(entry);
        }
        entry = next;
    }
}
