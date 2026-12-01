/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-30
 * Expose player-owned input through checked objects and named properties.
 * Input objects live with their player. Event handles are valid for exactly
 * one callback, so retaining one never exposes a later event at a reused
 * queue or stack address.
 */
#include "scriptcommon.h"
#include <math.h>
#include <stdint.h>

typedef struct s_input_script_event_context
{
    s_player_input *input;
    s_player_input_event *event;
    uintptr_t token;
} s_input_script_event_context;

static s_input_script_event_context input_script_event;
static uintptr_t input_script_next_token;

/* Match addresses before dereferencing the supplied object. An arbitrary
 * script pointer must never become a speculative C structure read.
 */
static s_player_input *input_script_object(const ScriptVariant *argument)
{
    int index;
    if(!argument || argument->vt != VT_PTR || !argument->ptrVal) return NULL;
    for(index = 0; index < MAX_PLAYERS; ++index)
        if(argument->ptrVal == &player[index].input)
            return player[index].input.initialized ? &player[index].input : NULL;
    return NULL;
}

/* Indices, named enum values and processing masks are exact nonnegative
 * integers. Validate decimal bounds before conversion, including NaN and
 * infinity, and retain full-width integer values until the range check.
 */
static int input_script_number(const ScriptVariant *argument,
    uint64_t maximum, uint64_t *value)
{
    uint64_t candidate;
    if(!argument || !value) return 0;
    switch(argument->vt)
    {
    case VT_INTEGER:
        if(argument->lVal < 0) return 0;
        candidate = (uint64_t)argument->lVal;
        break;
    case VT_INTEGER64:
        if(argument->llVal < 0) return 0;
        candidate = (uint64_t)argument->llVal;
        break;
    case VT_UINTEGER64:
        candidate = argument->ullVal;
        break;
    case VT_DECIMAL:
        if(!isfinite(argument->dblVal) || argument->dblVal < 0.0
            || argument->dblVal > (double)maximum
            || trunc(argument->dblVal) != argument->dblVal) return 0;
        candidate = (uint64_t)argument->dblVal;
        break;
    default:
        return 0;
    }
    if(candidate > maximum) return 0;
    *value = candidate;
    return 1;
}

static HRESULT input_script_failure(ScriptVariant **result, const char *name)
{
    printf("\nScript error: %s. Invalid input object, property, or argument.\n", name);
    if(result) *result = NULL;
    return E_FAIL;
}

static int input_script_arguments(ScriptVariant **arguments,
    ScriptVariant **result, int count, int minimum, int maximum)
{
    int index;
    if(!arguments || !result || !*result || count < minimum || count > maximum)
        return 0;
    for(index = 0; index < count; ++index)
        if(!arguments[index]) return 0;
    ScriptVariant_Clear(*result);
    return 1;
}

static HRESULT input_script_integer(ScriptVariant *result, uint64_t value)
{
    ScriptVariant_ChangeType(result, VT_UINTEGER64);
    result->ullVal = value;
    return S_OK;
}

static HRESULT input_script_signed(ScriptVariant *result, int value)
{
    ScriptVariant_ChangeType(result, VT_INTEGER);
    result->lVal = value;
    return S_OK;
}

static HRESULT input_script_decimal(ScriptVariant *result, double value)
{
    ScriptVariant_ChangeType(result, VT_DECIMAL);
    result->dblVal = value;
    return S_OK;
}

/*
 * Damon V. Caskey
 * 2026-11-30
 * Callback tokens are opaque identities, never addresses to dereference.
 * Each new hook gets a fresh token, even when the early and normal hooks
 * inspect the same underlying event. Exhaustion refuses new handles rather
 * than recycling an identity that an old script variable may still hold.
 */
void *player_input_script_event_begin(s_player_input *input,
    s_player_input_event *event)
{
    ScriptVariant object = {.vt = VT_PTR, .ptrVal = input};
    if(input_script_event.token || input_script_next_token == UINTPTR_MAX
        || input_script_object(&object) != input
        || !player_input_event_is_current(input, event)) return NULL;
    input_script_event.input = input;
    input_script_event.event = event;
    input_script_event.token = ++input_script_next_token;
    return (void *)input_script_event.token;
}

void player_input_script_event_end(void)
{
    memset(&input_script_event, 0, sizeof(input_script_event));
}

static s_player_input_event *input_script_event_object(const ScriptVariant *argument)
{
    if(!argument || argument->vt != VT_PTR || !input_script_event.token
        || (uintptr_t)argument->ptrVal != input_script_event.token
        || !player_input_event_is_current(input_script_event.input,
            input_script_event.event)) return NULL;
    return input_script_event.event;
}

HRESULT openbor_get_player_input_object(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    uint64_t index;
    if(!input_script_arguments(varlist, pretvar, paramCount, 1, 1)
        || !input_script_number(varlist[0], MAX_PLAYERS - 1, &index)
        || !player[index].input.initialized)
        return input_script_failure(pretvar, "get_player_input_object(player_index)");
    ScriptVariant_ChangeType(*pretvar, VT_PTR);
    (*pretvar)->ptrVal = &player[index].input;
    return S_OK;
}

HRESULT openbor_get_player_input_property(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    s_player_input *input;
    uint64_t property;
    if(!input_script_arguments(varlist, pretvar, paramCount, 2, 2)
        || !(input = input_script_object(varlist[0]))
        || !input_script_number(varlist[1], PLAYER_INPUT_PROPERTY_END - 1, &property))
        return input_script_failure(pretvar, "get_player_input_property(input, property)");
    switch((e_player_input_property)property)
    {
    case PLAYER_INPUT_PROPERTY_PROCESSING:
        return input_script_integer(*pretvar, input->processing);
    case PLAYER_INPUT_PROPERTY_KEYBOARD_OWNER:
        return input_script_signed(*pretvar,
            control_input_get_owner(INPUT_DEVICE_KEYBOARD) == input->player_index);
    case PLAYER_INPUT_PROPERTY_MOUSE_OWNER:
        return input_script_signed(*pretvar,
            control_input_get_owner(INPUT_DEVICE_MOUSE) == input->player_index);
    case PLAYER_INPUT_PROPERTY_TEXT_ENABLED:
        return input_script_signed(*pretvar, control_input_get_text(input->player_index));
    case PLAYER_INPUT_PROPERTY_MOUSE_MODE:
        return input_script_signed(*pretvar, control_input_get_mouse_mode(input->player_index));
    case PLAYER_INPUT_PROPERTY_CURSOR_VISIBLE:
        return input_script_signed(*pretvar, control_input_get_cursor(input->player_index));
    case PLAYER_INPUT_PROPERTY_MODIFIERS:
        return input_script_integer(*pretvar, input->modifiers);
    case PLAYER_INPUT_PROPERTY_MOUSE_X:
        return input_script_decimal(*pretvar, input->mouse_x);
    case PLAYER_INPUT_PROPERTY_MOUSE_Y:
        return input_script_decimal(*pretvar, input->mouse_y);
    case PLAYER_INPUT_PROPERTY_MOUSE_DX:
        return input_script_decimal(*pretvar, input->mouse_dx);
    case PLAYER_INPUT_PROPERTY_MOUSE_DY:
        return input_script_decimal(*pretvar, input->mouse_dy);
    case PLAYER_INPUT_PROPERTY_MOUSE_INSIDE:
        return input_script_signed(*pretvar, input->mouse_inside);
    case PLAYER_INPUT_PROPERTY_WHEEL_X:
        return input_script_decimal(*pretvar, input->wheel_x);
    case PLAYER_INPUT_PROPERTY_WHEEL_Y:
        return input_script_decimal(*pretvar, input->wheel_y);
    case PLAYER_INPUT_PROPERTY_PLAYER_INDEX:
        return input_script_signed(*pretvar, input->player_index);
    default:
        return input_script_failure(pretvar, "get_player_input_property(input, property)");
    }
}

/* Mutations use explicit setters. In particular, processing changes must
 * clear the affected processed holds and ownership changes must reach SDL;
 * writing the corresponding integer fields directly would bypass both.
 */
HRESULT openbor_set_player_input_property(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    s_player_input *input;
    uint64_t property, value;
    int accepted = 0;
    if(!input_script_arguments(varlist, pretvar, paramCount, 3, 3)
        || !(input = input_script_object(varlist[0]))
        || !input_script_number(varlist[1], PLAYER_INPUT_PROPERTY_END - 1, &property)
        || !input_script_number(varlist[2],
            property == PLAYER_INPUT_PROPERTY_PROCESSING ? INPUT_PROCESS_ALL : 1, &value))
        return input_script_failure(pretvar, "set_player_input_property(input, property, value)");
    switch((e_player_input_property)property)
    {
    case PLAYER_INPUT_PROPERTY_PROCESSING:
        accepted = control_input_set_processing(input->player_index, (uint32_t)value);
        break;
    case PLAYER_INPUT_PROPERTY_KEYBOARD_OWNER:
    case PLAYER_INPUT_PROPERTY_MOUSE_OWNER:
    {
        int device = property == PLAYER_INPUT_PROPERTY_KEYBOARD_OWNER
            ? INPUT_DEVICE_KEYBOARD : INPUT_DEVICE_MOUSE;
        /* Releasing an input the player does not own is a harmless no-op;
         * it must never clear another player's ownership. */
        accepted = !value && control_input_get_owner(device) != input->player_index
            ? 1 : control_input_set_owner(device, value ? input->player_index : -1);
        break;
    }
    case PLAYER_INPUT_PROPERTY_TEXT_ENABLED:
        accepted = control_input_set_text(input->player_index, (int)value);
        break;
    case PLAYER_INPUT_PROPERTY_MOUSE_MODE:
        accepted = control_input_set_mouse_mode(input->player_index, (int)value);
        break;
    case PLAYER_INPUT_PROPERTY_CURSOR_VISIBLE:
        accepted = control_input_set_cursor(input->player_index, (int)value);
        break;
    default:
        return input_script_failure(pretvar, "set_player_input_property: property is read-only");
    }
    /* Unsupported relative mode or a non-owner text request returns false
     * for the creator to handle; malformed parameters fail the script call.
     */
    return input_script_signed(*pretvar, accepted != 0);
}

static HRESULT input_script_button_state(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount, e_input_device device)
{
    s_player_input *input;
    uint64_t code, state = INPUT_STATE_HELD, raw = 0, slot = 0;
    int code_argument = device == INPUT_DEVICE_CONTROLLER ? 2 : 1;
    int minimum = code_argument + 1;
    uint64_t maximum = device == INPUT_DEVICE_KEYBOARD ? PLAYER_INPUT_KEY_COUNT - 1
        : device == INPUT_DEVICE_MOUSE ? PLAYER_INPUT_MOUSE_BUTTON_COUNT - 1
        : PLAYER_INPUT_CONTROLLER_BUTTON_COUNT - 1;
    int value;
    if(!input_script_arguments(varlist, pretvar, paramCount, minimum, minimum + 2)
        || !(input = input_script_object(varlist[0]))
        || (device == INPUT_DEVICE_CONTROLLER
            && !input_script_number(varlist[1], PLAYER_INPUT_CONTROLLER_COUNT - 1, &slot))
        || !input_script_number(varlist[code_argument], maximum, &code)
        || (device == INPUT_DEVICE_MOUSE && !code)
        || (paramCount > minimum
            && !input_script_number(varlist[minimum], INPUT_STATE_RELEASED, &state))
        || (paramCount > minimum + 1
            && !input_script_number(varlist[minimum + 1], 1, &raw)))
        return input_script_failure(pretvar, "get_input_*_state(input, [device,] button, [state, raw])");
    if(device == INPUT_DEVICE_KEYBOARD)
        value = player_input_get_key_state(input, (int)code, (e_input_state)state, (int)raw);
    else if(device == INPUT_DEVICE_MOUSE)
        value = player_input_get_mouse_state(input, (int)code, (e_input_state)state, (int)raw);
    else
        value = player_input_get_controller_state(input, (int)slot, (int)code,
            (e_input_state)state, (int)raw);
    return input_script_signed(*pretvar, value);
}

HRESULT openbor_get_input_key_state(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    return input_script_button_state(varlist, pretvar, paramCount, INPUT_DEVICE_KEYBOARD);
}

HRESULT openbor_get_input_mouse_button_state(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    return input_script_button_state(varlist, pretvar, paramCount, INPUT_DEVICE_MOUSE);
}

HRESULT openbor_get_input_controller_state(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    return input_script_button_state(varlist, pretvar, paramCount, INPUT_DEVICE_CONTROLLER);
}

HRESULT openbor_get_input_event_property(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    s_player_input_event *event;
    uint64_t property;
    if(!input_script_arguments(varlist, pretvar, paramCount, 2, 2)
        || !(event = input_script_event_object(varlist[0]))
        || !input_script_number(varlist[1], INPUT_EVENT_PROPERTY_END - 1, &property))
        return input_script_failure(pretvar, "get_input_event_property(event, property)");
    switch((e_input_event_property)property)
    {
    case INPUT_EVENT_PROPERTY_TYPE: return input_script_signed(*pretvar, event->type);
    case INPUT_EVENT_PROPERTY_DEVICE: return input_script_signed(*pretvar, event->device);
    case INPUT_EVENT_PROPERTY_DEVICE_INDEX: return input_script_signed(*pretvar, event->device_index);
    case INPUT_EVENT_PROPERTY_CODE: return input_script_signed(*pretvar, event->code);
    case INPUT_EVENT_PROPERTY_KEYCODE: return input_script_signed(*pretvar, event->keycode);
    case INPUT_EVENT_PROPERTY_MODIFIERS: return input_script_integer(*pretvar, event->modifiers);
    case INPUT_EVENT_PROPERTY_VALUE: return input_script_signed(*pretvar, event->value);
    case INPUT_EVENT_PROPERTY_LENGTH: return input_script_signed(*pretvar, event->length);
    case INPUT_EVENT_PROPERTY_X: return input_script_decimal(*pretvar, event->x);
    case INPUT_EVENT_PROPERTY_Y: return input_script_decimal(*pretvar, event->y);
    case INPUT_EVENT_PROPERTY_DX: return input_script_decimal(*pretvar, event->dx);
    case INPUT_EVENT_PROPERTY_DY: return input_script_decimal(*pretvar, event->dy);
    case INPUT_EVENT_PROPERTY_INSIDE: return input_script_signed(*pretvar, event->inside);
    case INPUT_EVENT_PROPERTY_TEXT:
        return ScriptVariant_ParseStringConstant(*pretvar, event->text);
    case INPUT_EVENT_PROPERTY_TIME: return input_script_integer(*pretvar, event->time);
    case INPUT_EVENT_PROPERTY_TICKS: return input_script_integer(*pretvar, event->ticks);
    case INPUT_EVENT_PROPERTY_SEQUENCE: return input_script_integer(*pretvar, event->sequence);
    case INPUT_EVENT_PROPERTY_HELD_TICKS: return input_script_integer(*pretvar, event->held_ticks);
    case INPUT_EVENT_PROPERTY_HANDLED: return input_script_signed(*pretvar, event->handled);
    default:
        return input_script_failure(pretvar, "get_input_event_property(event, property)");
    }
}

HRESULT openbor_set_input_event_property(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    s_player_input_event *event;
    uint64_t property, handled;
    if(!input_script_arguments(varlist, pretvar, paramCount, 3, 3)
        || !(event = input_script_event_object(varlist[0]))
        || !input_script_number(varlist[1], INPUT_EVENT_PROPERTY_END - 1, &property)
        || property != INPUT_EVENT_PROPERTY_HANDLED
        || !input_script_number(varlist[2], 1, &handled))
        return input_script_failure(pretvar, "set_input_event_property(event, INPUT_EVENT_PROPERTY_HANDLED, value)");
    event->handled = (int)handled;
    return input_script_signed(*pretvar, 1);
}
