/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-30
 * Keep physical observation ahead of the player's processing gates. The
 * queue owns its values and is drained only at the engine input boundary;
 * extra device polls during loading cannot run arbitrary game scripts.
 */
#include "player_input.h"

#include <stdlib.h>
#include <string.h>

static uint64_t elapsed_ticks(uint64_t now, uint64_t then)
{
    /* SDL2's millisecond clock wraps at 32 bits. A wider supplied clock
     * continues to work without losing its high bits. */
    return now >= then ? now - then : (uint32_t)(now - then);
}

static void cancel_game(s_player_input *input)
{
    input->reset_game = 1;
    ++input->cancellation_serial;
}

static int is_press(e_input_event_type type)
{
    return type == INPUT_EVENT_KEY_PRESS
        || type == INPUT_EVENT_MOUSE_BUTTON_PRESS
        || type == INPUT_EVENT_CONTROLLER_PRESS;
}

static int is_release(e_input_event_type type)
{
    return type == INPUT_EVENT_KEY_RELEASE
        || type == INPUT_EVENT_MOUSE_BUTTON_RELEASE
        || type == INPUT_EVENT_CONTROLLER_RELEASE;
}

static int is_hold(e_input_event_type type)
{
    return type == INPUT_EVENT_KEY_HOLD
        || type == INPUT_EVENT_MOUSE_BUTTON_HOLD
        || type == INPUT_EVENT_CONTROLLER_HOLD;
}

static s_player_input_button *event_button(s_player_input *input,
    const s_player_input_event *event)
{
    switch(event->type)
    {
        case INPUT_EVENT_KEY_PRESS:
        case INPUT_EVENT_KEY_RELEASE:
        case INPUT_EVENT_KEY_HOLD:
        case INPUT_EVENT_KEY_REPEAT:
            return event->code >= 0 && event->code < PLAYER_INPUT_KEY_COUNT
                ? &input->keys[event->code] : NULL;
        case INPUT_EVENT_MOUSE_BUTTON_PRESS:
        case INPUT_EVENT_MOUSE_BUTTON_RELEASE:
        case INPUT_EVENT_MOUSE_BUTTON_HOLD:
            return event->code > 0
                && event->code < PLAYER_INPUT_MOUSE_BUTTON_COUNT
                ? &input->mouse_buttons[event->code] : NULL;
        case INPUT_EVENT_CONTROLLER_PRESS:
        case INPUT_EVENT_CONTROLLER_RELEASE:
        case INPUT_EVENT_CONTROLLER_HOLD:
            return event->device_index >= 0
                && event->device_index < PLAYER_INPUT_CONTROLLER_COUNT
                && event->code >= 0
                && event->code < PLAYER_INPUT_CONTROLLER_BUTTON_COUNT
                ? &input->controllers[event->device_index][event->code] : NULL;
        default:
            return NULL;
    }
}

static e_input_device event_device(e_input_event_type type)
{
    if(type >= INPUT_EVENT_KEY_PRESS && type <= INPUT_EVENT_TEXT_EDITING)
        return INPUT_DEVICE_KEYBOARD;
    if(type >= INPUT_EVENT_MOUSE_MOVE && type <= INPUT_EVENT_MOUSE_WHEEL)
        return INPUT_DEVICE_MOUSE;
    if(type >= INPUT_EVENT_CONTROLLER_PRESS
        && type <= INPUT_EVENT_CONTROLLER_HOLD)
        return INPUT_DEVICE_CONTROLLER;
    return INPUT_DEVICE_NONE;
}

static void clear_processed(s_player_input_button *buttons, size_t count)
{
    size_t i;
    for(i = 0; i < count; ++i)
    {
        buttons[i].down = 0;
        buttons[i].pressed = 0;
        buttons[i].released = 0;
    }
}

static void clear_edges(s_player_input_button *buttons, size_t count)
{
    size_t i;
    for(i = 0; i < count; ++i)
    {
        buttons[i].pressed = buttons[i].released = 0;
        buttons[i].raw_pressed = buttons[i].raw_released = 0;
    }
}

static void block_game_holds(s_player_input *input,
    s_player_input_button *buttons, size_t count)
{
    size_t i;
    s_player_input_button *fresh = NULL;
    if(input->current_event && is_press(input->current_event->type))
        fresh = event_button(input, input->current_event);
    for(i = 0; i < count; ++i)
    {
        /* A real press currently being intercepted may be admitted by a
         * flag change in that hook. Other held inputs must first release. */
        if(buttons[i].raw && &buttons[i] != fresh)
            buttons[i].game_blocked = 1;
    }
}

void player_input_init(s_player_input *input, int player_index)
{
    if(!input) return;
    /* Init accepts fresh/cleared storage. Use reset for a live object, and
     * free before replacing the containing player storage. */
    memset(input, 0, sizeof(*input));
    input->processing = INPUT_PROCESS_DEFAULT;
    input->player_index = player_index;
    input->initialized = 1;
    input->next_sequence = 1;
    input->next_queued_sequence = 1;
}

static int matches_device(const s_player_input_event *event,
    e_input_device device, int slot)
{
    return device == INPUT_DEVICE_NONE || (event->device == device
        && (device != INPUT_DEVICE_CONTROLLER || slot < 0
            || event->device_index == slot));
}

static void reset_device_state(s_player_input *input, e_input_device device,
    int slot)
{
    int first, last;
    if(device == INPUT_DEVICE_NONE || device == INPUT_DEVICE_KEYBOARD)
    {
        memset(input->keys, 0, sizeof(input->keys));
        input->modifiers = 0;
        input->native_cancel_sources |= INPUT_NATIVE_SOURCE_KEYBOARD;
        ++input->device_generation[INPUT_DEVICE_KEYBOARD];
    }
    if(device == INPUT_DEVICE_NONE || device == INPUT_DEVICE_MOUSE)
    {
        memset(input->mouse_buttons, 0, sizeof(input->mouse_buttons));
        input->mouse_x = input->mouse_y = 0;
        input->mouse_dx = input->mouse_dy = 0;
        input->raw_mouse_x = input->raw_mouse_y = 0;
        input->wheel_x = input->wheel_y = 0;
        input->mouse_inside = 0;
        input->raw_mouse_inside = 0;
        ++input->device_generation[INPUT_DEVICE_MOUSE];
    }
    if(device == INPUT_DEVICE_NONE || device == INPUT_DEVICE_CONTROLLER)
    {
        first = device == INPUT_DEVICE_NONE || slot < 0 ? 0 : slot;
        last = device == INPUT_DEVICE_NONE || slot < 0
            ? PLAYER_INPUT_CONTROLLER_COUNT : slot + 1;
        for(; first < last; ++first)
        {
            memset(input->controllers[first], 0,
                sizeof(input->controllers[first]));
            input->native_cancel_sources |= INPUT_NATIVE_SOURCE_CONTROLLER(first);
        }
        ++input->device_generation[INPUT_DEVICE_CONTROLLER];
    }
    if(device == INPUT_DEVICE_NONE)
        input->native_cancel_sources |= INPUT_NATIVE_SOURCE_TOUCH;
    if(device != INPUT_DEVICE_MOUSE) cancel_game(input);
}

void player_input_reset_device(s_player_input *input, e_input_device device,
    int slot)
{
    size_t i, retained = 0;
    if(!input || !input->initialized || device < INPUT_DEVICE_NONE
        || device > INPUT_DEVICE_CONTROLLER) return;
    if(device == INPUT_DEVICE_CONTROLLER
        && (slot < -1 || slot >= PLAYER_INPUT_CONTROLLER_COUNT)) return;

    /* Stable in-place compaction also works from an early callback: the
     * current event has already been removed and has independent storage. */
    for(i = 0; i < input->event_count; ++i)
    {
        s_player_input_event event = input->events[
            (input->event_head + i) % input->event_capacity];
        if(!matches_device(&event, device, slot))
            input->events[(input->event_head + retained++)
                % input->event_capacity] = event;
    }
    input->event_count = retained;
    if(!retained) input->event_head = 0;

    reset_device_state(input, device, slot);
}

void player_input_reset(s_player_input *input)
{
    /* Configuration and the allocated peak queue capacity survive level,
     * focus, and session resets. Transient state and pending input do not. */
    player_input_reset_device(input, INPUT_DEVICE_NONE, -1);
}

void player_input_free(s_player_input *input)
{
    if(!input) return;
    free(input->events);
    memset(input, 0, sizeof(*input));
}

/* Damon V. Caskey - 2026-12-01
 * Checkpoint owners must have valid queues and no dispatch in progress.
 * dispatch_time/ticks intentionally survive completed delivery; only the
 * borrowed event and exclusive boundary are invalid outside that lifetime.
 */
static int player_input_copy_ready(const s_player_input *input)
{
    return input && input->initialized == 1 && !input->dispatching
        && !input->current_event && !input->dispatch_boundary
        && input->event_count <= input->event_capacity
        && input->event_capacity <= SIZE_MAX / sizeof(*input->events)
        && ((input->event_capacity && input->events
                && input->event_head < input->event_capacity)
            || (!input->event_capacity && !input->events && !input->event_head))
        && (input->event_count || !input->event_head);
}

int player_input_copy(s_player_input *destination, const s_player_input *source)
{
    s_player_input copied;
    s_player_input_event *events;
    size_t capacity, first, maximum = SIZE_MAX / sizeof(*events);

    if(!player_input_copy_ready(destination) || !player_input_copy_ready(source)
        || destination->player_index != source->player_index) return 0;
    if(destination == source) return 1;
    if(destination->events && destination->events == source->events) return 0;

    /* Retain the destination's peak queue allocation. New storage is needed
     * only for growth, and no destination values change until it succeeds. */
    capacity = destination->event_capacity;
    events = destination->events;
    if(capacity < source->event_count)
    {
        if(!capacity)
            capacity = maximum < PLAYER_INPUT_INITIAL_CAPACITY
                ? maximum : PLAYER_INPUT_INITIAL_CAPACITY;
        while(capacity < source->event_count)
            capacity = capacity > maximum / 2 ? maximum : capacity * 2;
        events = malloc(capacity * sizeof(*events));
        if(!events) return 0;
    }

    /* Preserve the applied state and delivery identities verbatim. Requeueing
     * these records would clear handling fields and issue new queue sequences.
     * The two spans canonicalize a wrapped queue without changing its order. */
    copied = *source;
    copied.events = events;
    copied.event_capacity = capacity;
    copied.event_head = 0;
    if(source->event_count)
    {
        first = source->event_capacity - source->event_head;
        if(first > source->event_count) first = source->event_count;
        memcpy(events, source->events + source->event_head, first * sizeof(*events));
        if(first < source->event_count)
            memcpy(events + first, source->events,
                (source->event_count - first) * sizeof(*events));
    }
    if(events != destination->events) free(destination->events);
    *destination = copied;
    return 1;
}

int player_input_set_processing(s_player_input *input, uint32_t processing)
{
    uint32_t changed;
    int slot;
    if(!input || !input->initialized
        || (processing & ~((uint32_t)INPUT_PROCESS_ALL))) return 0;
    changed = input->processing ^ processing;
    input->processing = processing;
    if(changed & INPUT_PROCESS_GAME)
        input->native_cancel_sources |= INPUT_NATIVE_SOURCE_ALL;
    if(changed & INPUT_PROCESS_KEYBOARD_BINDINGS)
        input->native_cancel_sources |= INPUT_NATIVE_SOURCE_KEYBOARD;
    if(changed & INPUT_PROCESS_CONTROLLER)
        for(slot = 0; slot < PLAYER_INPUT_CONTROLLER_COUNT; ++slot)
            input->native_cancel_sources |= INPUT_NATIVE_SOURCE_CONTROLLER(slot);
    if(changed & (INPUT_PROCESS_GAME | INPUT_PROCESS_KEYBOARD_BINDINGS))
        block_game_holds(input, input->keys, PLAYER_INPUT_KEY_COUNT);
    if(changed & (INPUT_PROCESS_GAME | INPUT_PROCESS_CONTROLLER))
        for(slot = 0; slot < PLAYER_INPUT_CONTROLLER_COUNT; ++slot)
            block_game_holds(input, input->controllers[slot],
                PLAYER_INPUT_CONTROLLER_BUTTON_COUNT);
    if(changed & (INPUT_PROCESS_GAME | INPUT_PROCESS_KEYBOARD_BINDINGS
        | INPUT_PROCESS_CONTROLLER)) cancel_game(input);
    if(!(processing & INPUT_PROCESS_KEYBOARD_EVENTS))
        clear_processed(input->keys, PLAYER_INPUT_KEY_COUNT);
    if(!(processing & INPUT_PROCESS_MOUSE))
    {
        clear_processed(input->mouse_buttons, PLAYER_INPUT_MOUSE_BUTTON_COUNT);
        input->mouse_dx = input->mouse_dy = 0;
        input->wheel_x = input->wheel_y = 0;
    }
    if(!(processing & INPUT_PROCESS_CONTROLLER))
        for(slot = 0; slot < PLAYER_INPUT_CONTROLLER_COUNT; ++slot)
            clear_processed(input->controllers[slot],
                PLAYER_INPUT_CONTROLLER_BUTTON_COUNT);
    return 1;
}

static int valid_text(const char text[PLAYER_INPUT_TEXT_SIZE])
{
    size_t i = 0;
    while(i < PLAYER_INPUT_TEXT_SIZE && text[i])
    {
        unsigned char c = (unsigned char)text[i++];
        unsigned needed;
        uint32_t value, minimum;
        if(c < 0x80) continue;
        if(c >= 0xC2 && c <= 0xDF)
            needed = 1, value = c & 0x1F, minimum = 0x80;
        else if(c >= 0xE0 && c <= 0xEF)
            needed = 2, value = c & 0x0F, minimum = 0x800;
        else if(c >= 0xF0 && c <= 0xF4)
            needed = 3, value = c & 7, minimum = 0x10000;
        else return 0;
        while(needed--)
        {
            if(i >= PLAYER_INPUT_TEXT_SIZE) return 0;
            c = (unsigned char)text[i++];
            if((c & 0xC0) != 0x80) return 0;
            value = (value << 6) | (c & 0x3F);
        }
        if(value < minimum || value > 0x10FFFF
            || (value >= 0xD800 && value <= 0xDFFF)) return 0;
    }
    return i < PLAYER_INPUT_TEXT_SIZE;
}

/* Source frames and delivery queues share normalization and validation.
 * Validation uses event values only, without a live player or its state.
 * Damon V. Caskey - 2026-11-30 */
static int copy_event(s_player_input_event *copy,
    const s_player_input_event *event)
{
    if(!event
        || event->type <= INPUT_EVENT_NONE || event->type >= INPUT_EVENT_END)
        return 0;
    *copy = *event;
    if(copy->type == INPUT_EVENT_RESET)
    {
        if(copy->device < INPUT_DEVICE_NONE || copy->device > INPUT_DEVICE_CONTROLLER
            || (copy->device == INPUT_DEVICE_CONTROLLER
                && (copy->device_index < -1
                    || copy->device_index >= PLAYER_INPUT_CONTROLLER_COUNT)))
            return 0;
    }
    else copy->device = event_device(copy->type);
    if(is_press(copy->type) || is_release(copy->type) || is_hold(copy->type)
        || copy->type == INPUT_EVENT_KEY_REPEAT)
    {
        if(copy->device == INPUT_DEVICE_KEYBOARD
            && (copy->code < 0 || copy->code >= PLAYER_INPUT_KEY_COUNT)) return 0;
        if(copy->device == INPUT_DEVICE_MOUSE
            && (copy->code <= 0 || copy->code >= PLAYER_INPUT_MOUSE_BUTTON_COUNT))
            return 0;
        if(copy->device == INPUT_DEVICE_CONTROLLER
            && (copy->device_index < 0
                || copy->device_index >= PLAYER_INPUT_CONTROLLER_COUNT
                || copy->code < 0
                || copy->code >= PLAYER_INPUT_CONTROLLER_BUTTON_COUNT)) return 0;
    }
    if((copy->type == INPUT_EVENT_TEXT_INPUT
        || copy->type == INPUT_EVENT_TEXT_EDITING) && !valid_text(copy->text))
        return 0;
    return 1;
}

static int copy_source_event(s_player_input_event *copy,
    const s_player_input_event *event)
{
    if(!copy_event(copy, event) || is_hold(copy->type)) return 0;
    copy->handled = 0;
    copy->time = copy->sequence = copy->queued_sequence = copy->held_ticks = 0;
    return 1;
}

/* Compare source fields individually; structure padding is not identity.
 * Scalar coordinate copies preserve their exact representation, including
 * values supplied by a virtual producer. */
static int same_source_event(const s_player_input_event *first,
    const s_player_input_event *second)
{
    return first->type == second->type && first->device == second->device
        && first->device_index == second->device_index && first->code == second->code
        && first->keycode == second->keycode && first->modifiers == second->modifiers
        && first->value == second->value && first->length == second->length
        && !memcmp(&first->x, &second->x, sizeof(first->x))
        && !memcmp(&first->y, &second->y, sizeof(first->y))
        && !memcmp(&first->dx, &second->dx, sizeof(first->dx))
        && !memcmp(&first->dy, &second->dy, sizeof(first->dy))
        && first->inside == second->inside
        && !memcmp(first->text, second->text, sizeof(first->text))
        && first->time == second->time && first->ticks == second->ticks
        && first->sequence == second->sequence
        && first->queued_sequence == second->queued_sequence
        && first->held_ticks == second->held_ticks && first->handled == second->handled;
}

static int copy_observation(s_input_observation *copy,
    const s_input_observation *observation)
{
    if(!observation || observation->type <= INPUT_OBSERVATION_NONE
        || observation->type >= INPUT_OBSERVATION_END
        || (observation->focused != 0 && observation->focused != 1)
        || (observation->host_suppressed != 0 && observation->host_suppressed != 1))
        return 0;
    memset(copy, 0, sizeof(*copy));
    copy->type = observation->type;
    copy->ticks = observation->ticks;
    copy->focused = observation->focused;
    copy->host_suppressed = observation->host_suppressed;
    switch(copy->type)
    {
        case INPUT_OBSERVATION_EVENT:
            if(!copy_source_event(&copy->data.event, &observation->data.event)) return 0;
            copy->data.event.ticks = copy->ticks;
            break;
        case INPUT_OBSERVATION_TOUCH:
            copy->data.touch = observation->data.touch;
            break;
        case INPUT_OBSERVATION_SNAPSHOT:
            copy->data.snapshot = observation->data.snapshot;
            copy->data.snapshot.ticks = copy->ticks;
            copy->data.snapshot.focused = copy->focused;
            break;
        default:
            break;
    }
    return 1;
}

static int valid_observation(const s_input_observation *observation)
{
    s_input_observation copy;
    if(!copy_observation(&copy, observation)) return 0;
    if(copy.type == INPUT_OBSERVATION_EVENT)
        return same_source_event(&copy.data.event, &observation->data.event);
    if(copy.type == INPUT_OBSERVATION_SNAPSHOT)
        return observation->data.snapshot.ticks == observation->ticks
            && observation->data.snapshot.focused == observation->focused;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-30
 * Frame storage belongs to its producer. Application reads const source
 * values and uses separate delivery copies, so hooks cannot consume or edit
 * a frame retained for another application. Capacity survives resets; failed
 * growth leaves both its previous values and allocation intact.
 */
void input_frame_init(s_input_frame *frame)
{
    if(frame) memset(frame, 0, sizeof(*frame));
}

void input_frame_reset(s_input_frame *frame)
{
    if(!frame) return;
    memset(&frame->devices, 0, sizeof(frame->devices));
    frame->event_count = 0;
    frame->observation_count = 0;
}

void input_frame_free(s_input_frame *frame)
{
    if(!frame) return;
    (free)(frame->events);
    (free)(frame->observations);
    memset(frame, 0, sizeof(*frame));
}

int input_frame_valid_storage(const s_input_frame *frame)
{
    return frame && frame->event_count <= frame->event_capacity
        && frame->event_capacity <= SIZE_MAX / sizeof(*frame->events)
        && ((frame->event_capacity && frame->events)
            || (!frame->event_capacity && !frame->events))
        && frame->observation_count <= frame->observation_capacity
        && frame->observation_capacity <= SIZE_MAX / sizeof(*frame->observations)
        && ((frame->observation_capacity && frame->observations)
            || (!frame->observation_capacity && !frame->observations));
}

int input_frame_valid(const s_input_frame *frame)
{
    size_t index;
    s_player_input_event copy;
    if(!input_frame_valid_storage(frame)) return 0;
    for(index = 0; index < frame->observation_count; ++index)
        if(!valid_observation(&frame->observations[index])) return 0;
    for(index = 0; index < frame->event_count; ++index)
    {
        const s_input_frame_event *record = &frame->events[index];
        if(record->player_index < 0 || !copy_source_event(&copy, &record->event)
            || !same_source_event(&copy, &record->event)) return 0;
        if(record->observation_index != INPUT_FRAME_OBSERVATION_NONE)
        {
            const s_input_observation *observation;
            if(record->observation_index >= frame->observation_count) return 0;
            observation = &frame->observations[record->observation_index];
            if(observation->type != INPUT_OBSERVATION_EVENT
                || !same_source_event(&copy, &observation->data.event)) return 0;
        }
    }
    return 1;
}

static int frame_grown_capacity(size_t current, size_t capacity,
    size_t element_size, size_t *result)
{
    size_t grown_capacity, maximum = SIZE_MAX / element_size;
    if(capacity > maximum) return 0;
    grown_capacity = current ? current : PLAYER_INPUT_INITIAL_CAPACITY;
    if(grown_capacity > maximum) grown_capacity = maximum;
    while(grown_capacity < capacity)
    {
        if(grown_capacity > maximum / 2)
        {
            grown_capacity = capacity;
            break;
        }
        grown_capacity *= 2;
    }
    *result = grown_capacity;
    return 1;
}

int input_frame_reserve(s_input_frame *frame, size_t capacity)
{
    size_t grown_capacity;
    s_input_frame_event *grown;
    if(!input_frame_valid_storage(frame)) return 0;
    if(capacity <= frame->event_capacity) return 1;
    if(!frame_grown_capacity(frame->event_capacity, capacity,
        sizeof(*grown), &grown_capacity)) return 0;
    grown = (realloc)(frame->events, grown_capacity * sizeof(*grown));
    if(!grown) return 0;
    frame->events = grown;
    frame->event_capacity = grown_capacity;
    return 1;
}

int input_frame_reserve_observations(s_input_frame *frame, size_t capacity)
{
    size_t grown_capacity;
    s_input_observation *grown;
    if(!input_frame_valid_storage(frame)) return 0;
    if(capacity <= frame->observation_capacity) return 1;
    if(!frame_grown_capacity(frame->observation_capacity, capacity,
        sizeof(*grown), &grown_capacity)) return 0;
    grown = (realloc)(frame->observations, grown_capacity * sizeof(*grown));
    if(!grown) return 0;
    frame->observations = grown;
    frame->observation_capacity = grown_capacity;
    return 1;
}

int input_frame_append_observation(s_input_frame *frame,
    const s_input_observation *observation, size_t *observation_index)
{
    s_input_observation copy;
    size_t index;
    if(!input_frame_valid_storage(frame) || !copy_observation(&copy, observation)
        || frame->observation_count == SIZE_MAX) return 0;
    index = frame->observation_count;
    /* Copy before growth, including when the producer reuses an observation
     * already stored in this frame. Publish its index only after success. */
    if(!input_frame_reserve_observations(frame, index + 1)) return 0;
    frame->observations[index] = copy;
    frame->observation_count = index + 1;
    if(observation_index) *observation_index = index;
    return 1;
}

static int input_frame_append_event(s_input_frame *frame, int player_index,
    const s_player_input_event *event, size_t observation_index)
{
    s_player_input_event copy;
    if(!input_frame_valid_storage(frame) || player_index < 0
        || !copy_source_event(&copy, event)
        || frame->event_count == SIZE_MAX) return 0;
    if(observation_index != INPUT_FRAME_OBSERVATION_NONE)
    {
        const s_input_observation *observation;
        if(observation_index >= frame->observation_count) return 0;
        observation = &frame->observations[observation_index];
        if(observation->type != INPUT_OBSERVATION_EVENT || !valid_observation(observation)
            || !same_source_event(&copy, &observation->data.event)) return 0;
    }
    /* The caller may append an existing frame record. Copy before reserve,
     * which can move the array containing that argument. */
    if(!input_frame_reserve(frame, frame->event_count + 1)) return 0;
    frame->events[frame->event_count].player_index = player_index;
    frame->events[frame->event_count].event = copy;
    frame->events[frame->event_count].observation_index = observation_index;
    ++frame->event_count;
    return 1;
}

int input_frame_append(s_input_frame *frame, int player_index,
    const s_player_input_event *event)
{
    return input_frame_append_event(frame, player_index, event,
        INPUT_FRAME_OBSERVATION_NONE);
}

int input_frame_append_linked(s_input_frame *frame, int player_index,
    const s_player_input_event *event, size_t observation_index)
{
    if(observation_index == INPUT_FRAME_OBSERVATION_NONE) return 0;
    return input_frame_append_event(frame, player_index, event, observation_index);
}

int input_frame_copy(s_input_frame *destination, const s_input_frame *source)
{
    s_input_frame_event *events = NULL;
    s_input_observation *observations = NULL;
    size_t event_capacity, observation_capacity;
    if(!input_frame_valid_storage(destination)
        || !input_frame_valid_storage(source)) return 0;
    if(destination == source) return 1;
    event_capacity = destination->event_capacity;
    observation_capacity = destination->observation_capacity;
    /* Prepare both replacements before changing either destination array.
     * The second allocation can fail after the first succeeds. Existing
     * buffers and values must still describe the complete previous frame. */
    if(source->event_count > event_capacity)
    {
        if(!frame_grown_capacity(event_capacity, source->event_count,
            sizeof(*events), &event_capacity)) return 0;
        events = (realloc)(NULL, event_capacity * sizeof(*events));
        if(!events) return 0;
    }
    if(source->observation_count > observation_capacity)
    {
        if(!frame_grown_capacity(observation_capacity, source->observation_count,
            sizeof(*observations), &observation_capacity))
        {
            (free)(events);
            return 0;
        }
        observations = (realloc)(NULL, observation_capacity * sizeof(*observations));
        if(!observations)
        {
            (free)(events);
            return 0;
        }
    }
    if(events)
    {
        (free)(destination->events);
        destination->events = events;
        destination->event_capacity = event_capacity;
    }
    if(observations)
    {
        (free)(destination->observations);
        destination->observations = observations;
        destination->observation_capacity = observation_capacity;
    }
    if(source->event_count)
        memcpy(destination->events, source->events,
            source->event_count * sizeof(*source->events));
    if(source->observation_count)
        memcpy(destination->observations, source->observations,
            source->observation_count * sizeof(*source->observations));
    destination->devices = source->devices;
    destination->event_count = source->event_count;
    destination->observation_count = source->observation_count;
    return 1;
}

static int frame_has_final_checkpoint(const s_input_frame *frame)
{
    const s_input_device_state *last, *devices = &frame->devices;
    const s_input_observation *observation;
    if(!frame->observation_count) return 0;
    observation = &frame->observations[frame->observation_count - 1];
    if(observation->type != INPUT_OBSERVATION_SNAPSHOT) return 0;
    last = &observation->data.snapshot;
    return !memcmp(last->keyboard, devices->keyboard, sizeof(last->keyboard))
        && !memcmp(last->keyboard_suppressed, devices->keyboard_suppressed,
            sizeof(last->keyboard_suppressed))
        && !memcmp(last->controllers, devices->controllers, sizeof(last->controllers))
        && last->touch == devices->touch && last->ticks == devices->ticks
        && last->focused == devices->focused
        && last->focus_regained == devices->focus_regained
        && last->controllers_enabled == devices->controllers_enabled;
}

static void frame_write_checkpoint(s_input_observation *observation,
    const s_input_device_state *devices)
{
    memset(observation, 0, sizeof(*observation));
    observation->type = INPUT_OBSERVATION_SNAPSHOT;
    observation->ticks = devices->ticks;
    observation->focused = devices->focused;
    observation->data.snapshot = *devices;
}

/* Damon V. Caskey - 2026-12-01
 * Prepare every replacement before touching either array. Besides preserving
 * failed concatenations, this keeps self-appends valid when allocation moves
 * storage. Published origins refer to the appended physical records, before
 * any final checkpoint added for the complete source fragment. */
int input_frame_concat(s_input_frame *destination, const s_input_frame *source,
    size_t *source_observation_offset)
{
    s_input_frame_event *events, *new_events = NULL;
    s_input_observation *observations, *new_observations = NULL;
    s_input_device_state source_devices;
    size_t event_count, observation_count, event_capacity, observation_capacity;
    size_t source_offset, source_events, source_observations, index;
    int destination_checkpoint, source_checkpoint;
    if(!input_frame_valid(destination) || !input_frame_valid(source)
        || (destination->devices.focused != 0 && destination->devices.focused != 1)
        || (source->devices.focused != 0 && source->devices.focused != 1)) return 0;
    source_devices = source->devices;
    source_events = source->event_count;
    source_observations = source->observation_count;
    destination_checkpoint = (destination->event_count || destination->observation_count)
        && !frame_has_final_checkpoint(destination);
    source_checkpoint = !frame_has_final_checkpoint(source);
    if(source_events > SIZE_MAX - destination->event_count
        || destination->observation_count > SIZE_MAX - (size_t)destination_checkpoint)
        return 0;
    event_count = destination->event_count + source_events;
    source_offset = destination->observation_count + (size_t)destination_checkpoint;
    if(source_observations > SIZE_MAX - source_offset) return 0;
    observation_count = source_offset + source_observations;
    if((size_t)source_checkpoint > SIZE_MAX - observation_count) return 0;
    observation_count += (size_t)source_checkpoint;
    event_capacity = destination->event_capacity;
    observation_capacity = destination->observation_capacity;
    if(event_count > event_capacity)
    {
        if(!frame_grown_capacity(event_capacity, event_count,
            sizeof(*events), &event_capacity)) return 0;
        new_events = (realloc)(NULL, event_capacity * sizeof(*events));
        if(!new_events) return 0;
    }
    if(observation_count > observation_capacity)
    {
        if(!frame_grown_capacity(observation_capacity, observation_count,
            sizeof(*observations), &observation_capacity))
        {
            (free)(new_events);
            return 0;
        }
        new_observations = (realloc)(NULL, observation_capacity * sizeof(*observations));
        if(!new_observations)
        {
            (free)(new_events);
            return 0;
        }
    }
    events = new_events ? new_events : destination->events;
    observations = new_observations ? new_observations : destination->observations;
    if(new_events && destination->event_count)
        memcpy(events, destination->events, destination->event_count * sizeof(*events));
    if(new_observations && destination->observation_count)
        memcpy(observations, destination->observations,
            destination->observation_count * sizeof(*observations));
    if(destination_checkpoint)
        frame_write_checkpoint(&observations[destination->observation_count],
            &destination->devices);
    if(source_observations)
        memmove(observations + source_offset, source->observations,
            source_observations * sizeof(*observations));
    if(source_checkpoint)
        frame_write_checkpoint(&observations[source_offset + source_observations],
            &source_devices);
    if(source_events)
        memmove(events + destination->event_count, source->events,
            source_events * sizeof(*events));
    for(index = destination->event_count; index < event_count; ++index)
        if(events[index].observation_index != INPUT_FRAME_OBSERVATION_NONE)
            events[index].observation_index += source_offset;
    if(new_events)
    {
        (free)(destination->events);
        destination->events = new_events;
        destination->event_capacity = event_capacity;
    }
    if(new_observations)
    {
        (free)(destination->observations);
        destination->observations = new_observations;
        destination->observation_capacity = observation_capacity;
    }
    destination->devices = source_devices;
    destination->event_count = event_count;
    destination->observation_count = observation_count;
    if(source_observation_offset) *source_observation_offset = source_offset;
    return 1;
}

void input_frame_swap(s_input_frame *first, s_input_frame *second)
{
    s_input_frame temporary;
    if(!first || !second || first == second) return;
    temporary = *first;
    *first = *second;
    *second = temporary;
}

void input_frame_discard_device(s_input_frame *frame, int player_index,
    e_input_device device, int slot)
{
    size_t index, retained = 0;
    if(!input_frame_valid_storage(frame) || player_index < 0
        || device < INPUT_DEVICE_NONE || device > INPUT_DEVICE_CONTROLLER
        || (device == INPUT_DEVICE_CONTROLLER
            && (slot < -1 || slot >= PLAYER_INPUT_CONTROLLER_COUNT))) return;
    for(index = 0; index < frame->event_count; ++index)
    {
        const s_input_frame_event *record = &frame->events[index];
        if(record->player_index != player_index
            || !matches_device(&record->event, device, slot))
        {
            if(retained != index) frame->events[retained] = *record;
            ++retained;
        }
    }
    frame->event_count = retained;
}

int player_input_enqueue(s_player_input *input,
    const s_player_input_event *event)
{
    size_t i, capacity;
    s_player_input_event copy, *grown;
    if(!input || !input->initialized || !copy_event(&copy, event)) return 0;
    if(input->event_count == input->event_capacity)
    {
        capacity = input->event_capacity ? input->event_capacity * 2
            : PLAYER_INPUT_INITIAL_CAPACITY;
        if(capacity < input->event_capacity
            || capacity > SIZE_MAX / sizeof(*grown)) return 0;
        grown = malloc(capacity * sizeof(*grown));
        if(!grown) return 0;
        for(i = 0; i < input->event_count; ++i)
            grown[i] = input->events[(input->event_head + i)
                % input->event_capacity];
        free(input->events);
        input->events = grown;
        input->event_capacity = capacity;
        input->event_head = 0;
    }
    copy.handled = 0;
    copy.sequence = 0;
    copy.queued_sequence = input->next_queued_sequence++;
    input->events[(input->event_head + input->event_count++)
        % input->event_capacity] = copy;
    return 1;
}

static int route_enabled(const s_player_input *input,
    const s_player_input_event *event)
{
    switch(event->device)
    {
        case INPUT_DEVICE_KEYBOARD:
            return (input->processing & INPUT_PROCESS_KEYBOARD_EVENTS)
                && ((event->type != INPUT_EVENT_TEXT_INPUT
                    && event->type != INPUT_EVENT_TEXT_EDITING)
                    || input->text_active);
        case INPUT_DEVICE_MOUSE:
            return (input->processing & INPUT_PROCESS_MOUSE) != 0;
        case INPUT_DEVICE_CONTROLLER:
            return (input->processing & INPUT_PROCESS_CONTROLLER) != 0;
        default:
            return 0;
    }
}

static void consume_button(s_player_input *input,
    s_player_input_button *button, const s_player_input_event *event)
{
    if(!button) return;
    if(!button->blocked && event->device != INPUT_DEVICE_MOUSE)
        cancel_game(input);
    button->blocked = button->raw != 0;
    button->down = button->pressed = button->released = 0;
}

static void dispatch_event(s_player_input *input, s_player_input_event *event,
    player_input_callback early, player_input_callback normal,
    player_input_observer observer, void *context)
{
    s_player_input_button *button = event_button(input, event);
    s_player_input_dispatch_result result = {0};
    e_input_device device = event->device;
    uint64_t generation;
    int was_down = button ? button->down : 0;
    int was_blocked = button ? button->blocked : 0;
    int was_native_blocked = button ? button->blocked || button->game_blocked : 0;
    int observed_press = button ? button->raw : 0;
    int admitted, active;

    result.queued_sequence = event->queued_sequence;
    result.cancellation_before = input->cancellation_serial;
    event->time = input->dispatch_time;
    event->sequence = input->next_sequence++;
    if(!event->ticks) event->ticks = input->dispatch_ticks;
    if(event->type == INPUT_EVENT_RESET)
    {
        /* Reset is a cancellation control record. The early hook can react
         * to focus loss; disabled ordinary routes still receive nothing. */
        reset_device_state(input, event->device, event->device_index);
        result.cancelled = 1;
        input->current_event = event;
        if(early) early(input, event, context);
        if(!input->initialized || !input->dispatching || input->current_event != event)
            event->handled = 1;
        result.cancellation_after = input->cancellation_serial;
        result.native_cancel_sources = input->native_cancel_sources;
        if(observer) observer(input, event, &result, context);
        input->current_event = NULL;
        return;
    }

    if(button)
    {
        if(event->device == INPUT_DEVICE_KEYBOARD
            && (event->type == INPUT_EVENT_KEY_PRESS
                || event->type == INPUT_EVENT_KEY_REPEAT))
            button->keycode = event->keycode;
        if(is_press(event->type))
        {
            if(!button->raw)
            {
                button->raw = button->raw_pressed = 1;
                button->since = event->ticks;
            }
            else if(event->type == INPUT_EVENT_KEY_PRESS)
                event->type = INPUT_EVENT_KEY_REPEAT;
        }
        else if(is_release(event->type))
        {
            if(button->raw) button->raw_released = 1;
            button->raw = 0;
        }
        event->held_ticks = button->raw || observed_press
            ? elapsed_ticks(event->ticks, button->since) : 0;
    }
    if(event->type >= INPUT_EVENT_KEY_PRESS && event->type <= INPUT_EVENT_KEY_REPEAT)
        input->modifiers = event->modifiers;
    if(event->device == INPUT_DEVICE_MOUSE)
    {
        input->raw_mouse_x = event->x;
        input->raw_mouse_y = event->y;
        input->raw_mouse_inside = event->inside;
    }

    generation = input->device_generation[device];
    input->current_event = event;
    if(early) early(input, event, context);
    /* An owner change/reset inside the hook cancels the in-flight event as
     * well as the pending events for that device. */
    if(!input->initialized || !input->dispatching || input->current_event != event
        || generation != input->device_generation[device])
    {
        event->handled = 1;
        result.cancelled = 1;
    }
    admitted = !event->handled && route_enabled(input, event);
    if(button && (was_blocked || button->blocked)) admitted = 0;
    if(button && (is_hold(event->type)
        || event->type == INPUT_EVENT_KEY_REPEAT) && !button->down)
        admitted = 0;
    if(button && is_release(event->type) && !was_down) admitted = 0;

    if(admitted)
    {
        result.route_admitted = 1;
        if(button && is_press(event->type))
            button->down = button->pressed = 1;
        else if(button && is_release(event->type))
        {
            button->down = 0;
            button->released = 1;
        }
        if(event->device == INPUT_DEVICE_MOUSE)
        {
            input->mouse_x = event->x;
            input->mouse_y = event->y;
            input->mouse_inside = event->inside;
            if(event->type == INPUT_EVENT_MOUSE_MOVE)
            {
                input->mouse_dx += event->dx;
                input->mouse_dy += event->dy;
            }
            else if(event->type == INPUT_EVENT_MOUSE_WHEEL)
            {
                input->wheel_x += event->dx;
                input->wheel_y += event->dy;
            }
        }
        if(normal) normal(input, event, context);
        /* Normal hooks can also transfer/reset a device. Its current record
         * must not reintroduce native input after that cancellation. */
        if(!input->initialized || !input->dispatching || input->current_event != event
            || generation != input->device_generation[device])
        {
            event->handled = 1;
            result.cancelled = 1;
        }
    }
    /* Teardown may clear or reinitialize the same containing player object.
     * Its old delivery is cancelled; do not change the replacement's buttons
     * or report a native action from the invalidated dispatch session. */
    active = input->initialized && input->dispatching && input->current_event == event;
    if(event->handled && active) consume_button(input, button, event);

    /* Native keyboard/controller gates do not depend on ordinary event-route
     * admission or its down state. Capture release eligibility before clearing
     * blocked latches, then let the observer inspect final delivered state. */
    if(active && button && !event->handled && !result.cancelled && !was_native_blocked)
    {
        if(device == INPUT_DEVICE_KEYBOARD)
            result.native_admitted = player_input_keyboard_allowed(input, event->code);
        else if(device == INPUT_DEVICE_CONTROLLER)
            result.native_admitted =
                (player_input_controller_allowed(input, event->device_index)
                    & (UINT64_C(1) << event->code)) != 0;
    }
    if(active && button && is_release(event->type))
    {
        button->down = 0;
        button->blocked = button->game_blocked = 0;
    }
    result.cancellation_after = input->cancellation_serial;
    result.native_cancel_sources = input->native_cancel_sources;
    if(observer) observer(input, event, &result, context);
    input->current_event = NULL;
}

static void dispatch_holds(s_player_input *input, s_player_input_button *buttons,
    int first, int count, e_input_event_type type, e_input_device device,
    int slot, player_input_callback early, player_input_callback normal,
    player_input_observer observer, void *context)
{
    int i;
    for(i = first; i < count; ++i)
    {
        s_player_input_event event;
        if(!input->initialized || !input->dispatching) return;
        if(!buttons[i].raw || buttons[i].raw_pressed) continue;
        memset(&event, 0, sizeof(event));
        event.type = type;
        event.device = device;
        event.device_index = slot;
        event.code = i;
        event.keycode = buttons[i].keycode;
        event.modifiers = input->modifiers;
        event.ticks = input->dispatch_ticks;
        event.x = input->raw_mouse_x;
        event.y = input->raw_mouse_y;
        event.inside = input->raw_mouse_inside;
        dispatch_event(input, &event, early, normal, observer, context);
    }
}

/*
 * Damon V. Caskey
 * 2026-11-30
 * The backend captures every player's exclusive queue boundary before running
 * the first hook. New input from a nested loading poll must wait for the next
 * batch, including when its recipient is a player not yet visited this time.
 */
int player_input_dispatch_begin(s_player_input *input, uint64_t boundary,
    uint64_t time, uint64_t ticks)
{
    int slot;
    if(!input || !input->initialized || input->dispatching) return 0;
    input->dispatching = 1;
    input->dispatch_time = time;
    input->dispatch_ticks = ticks;
    input->dispatch_boundary = boundary < input->next_queued_sequence
        ? boundary : input->next_queued_sequence;
    clear_edges(input->keys, PLAYER_INPUT_KEY_COUNT);
    clear_edges(input->mouse_buttons, PLAYER_INPUT_MOUSE_BUTTON_COUNT);
    for(slot = 0; slot < PLAYER_INPUT_CONTROLLER_COUNT; ++slot)
        clear_edges(input->controllers[slot], PLAYER_INPUT_CONTROLLER_BUTTON_COUNT);
    input->mouse_dx = input->mouse_dy = input->wheel_x = input->wheel_y = 0;
    return 1;
}

size_t player_input_dispatch_step(s_player_input *input, uint64_t boundary,
    player_input_callback early, player_input_callback normal,
    player_input_observer observer, void *context)
{
    size_t delivered = 0;
    if(!input || !input->initialized || !input->dispatching || input->current_event)
        return 0;
    if(boundary > input->dispatch_boundary) boundary = input->dispatch_boundary;

    /* A callback may reset/filter the remaining queue or append new input.
     * Its new events belong to the next delivery boundary. */
    while(input->initialized && input->dispatching && input->event_count
        && input->events[input->event_head].queued_sequence < boundary)
    {
        s_player_input_event event = input->events[input->event_head];
        input->event_head = (input->event_head + 1) % input->event_capacity;
        --input->event_count;
        dispatch_event(input, &event, early, normal, observer, context);
        ++delivered;
    }
    if(!input->event_count) input->event_head = 0;
    return delivered;
}

void player_input_dispatch_end(s_player_input *input, player_input_callback early,
    player_input_callback normal, player_input_observer observer, void *context)
{
    int slot;
    if(!input || !input->initialized || !input->dispatching || input->current_event)
        return;
    if(early || normal || observer)
    {
        dispatch_holds(input, input->keys, 0, PLAYER_INPUT_KEY_COUNT,
            INPUT_EVENT_KEY_HOLD, INPUT_DEVICE_KEYBOARD, 0, early, normal, observer, context);
        dispatch_holds(input, input->mouse_buttons, 1,
            PLAYER_INPUT_MOUSE_BUTTON_COUNT, INPUT_EVENT_MOUSE_BUTTON_HOLD,
            INPUT_DEVICE_MOUSE, 0, early, normal, observer, context);
        for(slot = 0; slot < PLAYER_INPUT_CONTROLLER_COUNT; ++slot)
            dispatch_holds(input, input->controllers[slot], 0,
                PLAYER_INPUT_CONTROLLER_BUTTON_COUNT, INPUT_EVENT_CONTROLLER_HOLD,
                INPUT_DEVICE_CONTROLLER, slot, early, normal, observer, context);
    }
    input->current_event = NULL;
    input->dispatching = 0;
    input->dispatch_boundary = 0;
}

void player_input_dispatch_until(s_player_input *input, uint64_t boundary,
    uint64_t time, uint64_t ticks, player_input_callback early,
    player_input_callback normal, void *context)
{
    if(!player_input_dispatch_begin(input, boundary, time, ticks)) return;
    player_input_dispatch_step(input, boundary, early, normal, NULL, context);
    player_input_dispatch_end(input, early, normal, NULL, context);
}

void player_input_dispatch(s_player_input *input, uint64_t time, uint64_t ticks,
    player_input_callback early, player_input_callback normal, void *context)
{
    if(!input) return;
    player_input_dispatch_until(input, input->next_queued_sequence, time, ticks,
        early, normal, context);
}

int player_input_keyboard_allowed(const s_player_input *input, int code)
{
    const uint32_t required = INPUT_PROCESS_GAME | INPUT_PROCESS_KEYBOARD_BINDINGS;
    if(code < 0 || code >= PLAYER_INPUT_KEY_COUNT) return 0;
    if(!input || !input->initialized) return 1;
    return (input->processing & required) == required
        && !input->keys[code].blocked && !input->keys[code].game_blocked;
}

uint64_t player_input_controller_allowed(const s_player_input *input, int slot)
{
    uint64_t result = 0;
    int code;
    const uint32_t required = INPUT_PROCESS_GAME | INPUT_PROCESS_CONTROLLER;
    if(slot < 0 || slot >= PLAYER_INPUT_CONTROLLER_COUNT) return 0;
    if(!input || !input->initialized) return UINT64_MAX;
    if((input->processing & required) != required) return 0;
    for(code = 0; code < PLAYER_INPUT_CONTROLLER_BUTTON_COUNT; ++code)
        if(!input->controllers[slot][code].blocked
            && !input->controllers[slot][code].game_blocked)
            result |= UINT64_C(1) << code;
    return result;
}

int player_input_event_is_current(const s_player_input *input,
    const s_player_input_event *event)
{
    return input && input->initialized && event
        && input->current_event == event && input->dispatching;
}

static int button_state(const s_player_input_button *button,
    e_input_state state, int raw)
{
    switch(state)
    {
        case INPUT_STATE_HELD: return raw ? button->raw : button->down;
        case INPUT_STATE_PRESSED: return raw ? button->raw_pressed : button->pressed;
        case INPUT_STATE_RELEASED: return raw ? button->raw_released : button->released;
        default: return 0;
    }
}

int player_input_get_key_state(const s_player_input *input, int code,
    e_input_state state, int raw)
{
    if(!input || !input->initialized || code < 0 || code >= PLAYER_INPUT_KEY_COUNT)
        return 0;
    return button_state(&input->keys[code], state, raw);
}

int player_input_get_mouse_state(const s_player_input *input, int button,
    e_input_state state, int raw)
{
    if(!input || !input->initialized || button < 1
        || button >= PLAYER_INPUT_MOUSE_BUTTON_COUNT) return 0;
    return button_state(&input->mouse_buttons[button], state, raw);
}

int player_input_get_controller_state(const s_player_input *input, int slot,
    int button, e_input_state state, int raw)
{
    if(!input || !input->initialized || slot < 0
        || slot >= PLAYER_INPUT_CONTROLLER_COUNT || button < 0
        || button >= PLAYER_INPUT_CONTROLLER_BUTTON_COUNT) return 0;
    return button_state(&input->controllers[slot][button], state, raw);
}
