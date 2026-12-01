/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-30
 * Exercise owned source frames without SDL. Controlled allocator failures
 * verify that a producer can retain its previous frame when growth fails.
 * Successful reallocations deliberately move storage to expose alias errors.
 */
#include "player_input.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct fixture_allocation
{
    void *pointer;
    size_t size;
} fixture_allocation;

static fixture_allocation allocations[16];
static unsigned allocation_calls, live_allocations, fail_allocation_call;
static int fail_allocation;
static unsigned checks;
#define CHECK(condition) do { ++checks; assert(condition); } while(0)

static void *fixture_realloc(void *pointer, size_t size)
{
    size_t index;
    void *grown;
    ++allocation_calls;
    if(fail_allocation || allocation_calls == fail_allocation_call) return NULL;
    assert(size);
    for(index = 0; index < sizeof(allocations) / sizeof(*allocations); ++index)
        if(allocations[index].pointer == pointer) break;
    assert(index < sizeof(allocations) / sizeof(*allocations));
    grown = malloc(size);
    if(!grown) return NULL;
    if(pointer)
    {
        size_t copied = allocations[index].size < size
            ? allocations[index].size : size;
        memcpy(grown, pointer, copied);
        free(pointer);
    }
    else ++live_allocations;
    allocations[index].pointer = grown;
    allocations[index].size = size;
    return grown;
}

static void fixture_free(void *pointer)
{
    size_t index;
    if(!pointer) return;
    for(index = 0; index < sizeof(allocations) / sizeof(*allocations); ++index)
        if(allocations[index].pointer == pointer)
        {
            allocations[index].pointer = NULL;
            allocations[index].size = 0;
            --live_allocations;
            break;
        }
    free(pointer);
}

/* Keep the allocator seam in this fixture. Production builds retain the
 * normal allocator and compile the same implementation independently. */
#define realloc fixture_realloc
#define free fixture_free
#include "../engine/source/player_input.c"
#undef free
#undef realloc

static s_player_input_event frame_event(e_input_event_type type, int code,
    uint64_t ticks)
{
    s_player_input_event event;
    memset(&event, 0, sizeof(event));
    event.type = type;
    event.code = code;
    event.ticks = ticks;
    return event;
}

static void check_devices(const s_input_device_state *actual,
    const s_input_device_state *expected)
{
    CHECK(!memcmp(actual->keyboard, expected->keyboard, sizeof(actual->keyboard)));
    CHECK(!memcmp(actual->keyboard_suppressed, expected->keyboard_suppressed,
        sizeof(actual->keyboard_suppressed)));
    CHECK(!memcmp(actual->controllers, expected->controllers,
        sizeof(actual->controllers)));
    CHECK(actual->touch == expected->touch);
    CHECK(actual->ticks == expected->ticks);
    CHECK(actual->focused == expected->focused);
    CHECK(actual->focus_regained == expected->focus_regained);
    CHECK(actual->controllers_enabled == expected->controllers_enabled);
}

static void check_event(const s_player_input_event *actual,
    const s_player_input_event *expected)
{
    CHECK(actual->type == expected->type && actual->device == expected->device);
    CHECK(actual->device_index == expected->device_index && actual->code == expected->code);
    CHECK(actual->keycode == expected->keycode && actual->modifiers == expected->modifiers);
    CHECK(actual->value == expected->value && actual->length == expected->length);
    CHECK(actual->x == expected->x && actual->y == expected->y);
    CHECK(actual->dx == expected->dx && actual->dy == expected->dy);
    CHECK(actual->inside == expected->inside);
    CHECK(!memcmp(actual->text, expected->text, sizeof(actual->text)));
    CHECK(actual->time == expected->time && actual->ticks == expected->ticks);
    CHECK(actual->sequence == expected->sequence);
    CHECK(actual->queued_sequence == expected->queued_sequence);
    CHECK(actual->held_ticks == expected->held_ticks && actual->handled == expected->handled);
}

static void check_observation(const s_input_observation *actual,
    const s_input_observation *expected)
{
    CHECK(actual->type == expected->type && actual->ticks == expected->ticks);
    CHECK(actual->focused == expected->focused);
    CHECK(actual->host_suppressed == expected->host_suppressed);
    switch(actual->type)
    {
        case INPUT_OBSERVATION_EVENT:
            check_event(&actual->data.event, &expected->data.event);
            break;
        case INPUT_OBSERVATION_TOUCH:
            CHECK(actual->data.touch == expected->data.touch);
            break;
        case INPUT_OBSERVATION_SNAPSHOT:
            check_devices(&actual->data.snapshot, &expected->data.snapshot);
            break;
        default:
            break;
    }
}

static void check_frame(const s_input_frame *actual, const s_input_frame *expected)
{
    size_t index;
    check_devices(&actual->devices, &expected->devices);
    CHECK(actual->event_count == expected->event_count);
    for(index = 0; index < actual->event_count; ++index)
    {
        CHECK(actual->events[index].player_index == expected->events[index].player_index);
        CHECK(actual->events[index].observation_index == expected->events[index].observation_index);
        check_event(&actual->events[index].event, &expected->events[index].event);
    }
    CHECK(actual->observation_count == expected->observation_count);
    for(index = 0; index < actual->observation_count; ++index)
        check_observation(&actual->observations[index], &expected->observations[index]);
}

static void frame_lifecycle(void)
{
    s_input_frame frame;
    s_input_device_state empty = {0};
    s_player_input_event event = frame_event(INPUT_EVENT_KEY_PRESS, 4, 80);
    s_input_frame_event *storage;
    size_t capacity;
    unsigned calls = allocation_calls;
    input_frame_init(&frame);
    CHECK(!frame.events && !frame.event_count && !frame.event_capacity);
    CHECK(!frame.observations && !frame.observation_count && !frame.observation_capacity);
    CHECK(input_frame_valid_storage(&frame) && input_frame_valid(&frame));
    check_devices(&frame.devices, &empty);
    CHECK(input_frame_reserve(&frame, 0));
    CHECK(allocation_calls == calls);
    CHECK(input_frame_reserve(&frame, 3));
    CHECK(frame.events && frame.event_capacity >= 3 && !frame.event_count);
    storage = frame.events;
    capacity = frame.event_capacity;
    calls = allocation_calls;
    CHECK(input_frame_append(&frame, 0, &event));
    CHECK(frame.events[0].observation_index == INPUT_FRAME_OBSERVATION_NONE);
    frame.devices.keyboard[4] = 1;
    frame.devices.keyboard_suppressed[5] = 1;
    frame.devices.focused = 1;
    input_frame_reset(&frame);
    CHECK(frame.events == storage && frame.event_capacity == capacity && !frame.event_count);
    check_devices(&frame.devices, &empty);
    CHECK(input_frame_append(&frame, 1, &event));
    CHECK(allocation_calls == calls && frame.event_count == 1);
    input_frame_free(&frame);
    CHECK(!frame.events && !frame.event_count && !frame.event_capacity);
    check_devices(&frame.devices, &empty);
    input_frame_free(&frame);
    input_frame_reset(&frame);
    input_frame_init(NULL);
    input_frame_reset(NULL);
    input_frame_free(NULL);
    CHECK(!input_frame_reserve(NULL, 1));
    CHECK(!input_frame_reserve_observations(NULL, 1));
    CHECK(!input_frame_valid(NULL));
    CHECK(!input_frame_append(NULL, 0, &event));
    CHECK(!input_frame_copy(NULL, &frame));
    CHECK(!input_frame_copy(&frame, NULL));
    input_frame_swap(NULL, &frame);
    input_frame_swap(&frame, NULL);
    input_frame_discard_device(NULL, 0, INPUT_DEVICE_NONE, -1);
    CHECK(live_allocations == 0);
}

static void source_values_and_text(void)
{
    s_input_frame frame;
    s_player_input_event event = frame_event(INPUT_EVENT_TEXT_EDITING, 0, UINT64_C(0x100000005));
    s_player_input_event expected;
    input_frame_init(&frame);
    event.device = INPUT_DEVICE_MOUSE;
    event.value = 2;
    event.length = 3;
    memcpy(event.text, "caf\xc3\xa9", 6);
    event.time = 11;
    event.sequence = 12;
    event.queued_sequence = 13;
    event.held_ticks = 14;
    event.handled = 1;
    expected = event;
    expected.device = INPUT_DEVICE_KEYBOARD;
    expected.time = expected.sequence = expected.queued_sequence = expected.held_ticks = 0;
    expected.handled = 0;
    CHECK(input_frame_append(&frame, INT_MAX, &event));
    CHECK(frame.events[0].player_index == INT_MAX);
    memset(event.text, 'x', sizeof(event.text));
    check_event(&frame.events[0].event, &expected);
    CHECK(frame.events[0].event.text[5] == '\0');
    event = frame_event(INPUT_EVENT_MOUSE_MOVE, 0, 61);
    event.x = -5.25;
    event.y = 12.5;
    event.dx = 2.75;
    event.dy = -4.5;
    event.inside = 0;
    CHECK(input_frame_append(&frame, 2, &event));
    expected = event;
    expected.device = INPUT_DEVICE_MOUSE;
    check_event(&frame.events[1].event, &expected);
    event = frame_event(INPUT_EVENT_KEY_REPEAT, PLAYER_INPUT_KEY_COUNT - 1, 62);
    event.keycode = 0x40000004;
    event.modifiers = UINT32_C(0x80000001);
    CHECK(input_frame_append(&frame, 3, &event));
    CHECK(frame.events[2].event.keycode == event.keycode);
    CHECK(frame.events[2].event.modifiers == event.modifiers);
    input_frame_free(&frame);
}

static void frame_growth_and_alias(void)
{
    s_input_frame frame;
    s_player_input_event event = frame_event(INPUT_EVENT_KEY_PRESS, 8, 0);
    s_player_input_event first;
    uintptr_t old_address;
    size_t index, initial_capacity;
    input_frame_init(&frame);
    CHECK(input_frame_append(&frame, 0, &event));
    initial_capacity = frame.event_capacity;
    for(index = 1; index < initial_capacity; ++index)
    {
        event.ticks = index;
        CHECK(input_frame_append(&frame, (int)(index % 4), &event));
    }
    old_address = (uintptr_t)frame.events;
    first = frame.events[0].event;
    CHECK(input_frame_append(&frame, 5, &frame.events[0].event));
    CHECK((uintptr_t)frame.events != old_address && frame.event_capacity > initial_capacity);
    check_event(&frame.events[initial_capacity].event, &first);
    CHECK(frame.events[initial_capacity].player_index == 5);
    for(index = frame.event_count; index < 513; ++index)
    {
        event.ticks = index;
        CHECK(input_frame_append(&frame, (int)(index % 4), &event));
    }
    CHECK(frame.event_count == 513 && frame.event_capacity >= frame.event_count);
    for(index = 0; index < frame.event_count; ++index)
    {
        CHECK(frame.events[index].event.ticks == (index == initial_capacity ? 0 : index));
        CHECK(frame.events[index].player_index == (index == initial_capacity ? 5 : (int)(index % 4)));
    }
    input_frame_free(&frame);
}

static void frame_copy_and_swap(void)
{
    s_input_frame source, destination, other;
    s_player_input_event event = frame_event(INPUT_EVENT_CONTROLLER_PRESS, 63, 444);
    s_input_frame_event *source_storage, *destination_storage;
    size_t destination_capacity;
    unsigned calls;
    input_frame_init(&source);
    input_frame_init(&destination);
    input_frame_init(&other);
    event.device_index = 3;
    source.devices.keyboard[8] = 1;
    source.devices.keyboard_suppressed[40] = 1;
    source.devices.controllers[3] = UINT64_C(1) << 63;
    source.devices.touch = UINT64_C(1) << 62;
    source.devices.ticks = UINT64_C(0x123456789);
    source.devices.focused = source.devices.focus_regained = source.devices.controllers_enabled = 1;
    CHECK(input_frame_append(&source, 3, &event));
    CHECK(input_frame_reserve(&destination, 100));
    destination_storage = destination.events;
    destination_capacity = destination.event_capacity;
    calls = allocation_calls;
    CHECK(input_frame_copy(&destination, &source));
    CHECK(allocation_calls == calls && destination.events == destination_storage);
    CHECK(destination.events != source.events);
    check_frame(&destination, &source);
    CHECK(input_frame_copy(&source, &source));
    CHECK(allocation_calls == calls && source.event_count == 1);
    source_storage = source.events;
    input_frame_swap(&source, &destination);
    CHECK(source.events == destination_storage && destination.events == source_storage);
    check_frame(&source, &destination);
    input_frame_swap(&source, &source);
    CHECK(source.events == destination_storage);
    input_frame_reset(&destination);
    CHECK(source.event_count == 1 && source.events[0].event.code == 63);
    CHECK(input_frame_copy(&other, &source));
    input_frame_free(&source);
    CHECK(other.event_count == 1 && other.events[0].event.code == 63);
    CHECK(other.devices.keyboard_suppressed[40] && other.devices.controllers[3] == (UINT64_C(1) << 63));
    CHECK(input_frame_copy(&other, &destination));
    CHECK(!other.event_count && other.events);
    CHECK(destination_capacity >= 100);
    input_frame_free(&destination);
    input_frame_free(&other);
    CHECK(live_allocations == 0);
}

static void unchanged_after_failure(const s_input_frame *frame,
    const s_input_frame *saved, const s_input_frame_event *storage, size_t capacity)
{
    CHECK(frame->events == storage && frame->event_capacity == capacity);
    check_frame(frame, saved);
}

static void frame_allocation_failures(void)
{
    s_input_frame frame, saved, larger, empty;
    s_player_input_event event = frame_event(INPUT_EVENT_KEY_PRESS, 9, 50);
    s_input_frame_event *storage;
    size_t capacity, index;
    unsigned calls;
    input_frame_init(&frame);
    input_frame_init(&saved);
    input_frame_init(&larger);
    input_frame_init(&empty);
    fail_allocation = 1;
    CHECK(!input_frame_append(&empty, 0, &event));
    CHECK(!empty.events && !empty.event_capacity && !empty.event_count);
    fail_allocation = 0;
    CHECK(input_frame_append(&frame, 1, &event));
    capacity = frame.event_capacity;
    for(index = 1; index < capacity; ++index)
    {
        event.ticks = index;
        CHECK(input_frame_append(&frame, 1, &event));
    }
    frame.devices.focused = 1;
    frame.devices.ticks = 500;
    CHECK(input_frame_copy(&saved, &frame));
    CHECK(input_frame_copy(&larger, &frame));
    CHECK(input_frame_append(&larger, 2, &event));
    larger.devices.ticks = 900;
    storage = frame.events;
    fail_allocation = 1;
    CHECK(!input_frame_reserve(&frame, capacity + 1));
    unchanged_after_failure(&frame, &saved, storage, capacity);
    CHECK(!input_frame_append(&frame, 2, &frame.events[0].event));
    unchanged_after_failure(&frame, &saved, storage, capacity);
    CHECK(!input_frame_copy(&frame, &larger));
    unchanged_after_failure(&frame, &saved, storage, capacity);
    CHECK(!input_frame_copy(&empty, &larger));
    CHECK(!empty.events && !empty.event_capacity && !empty.event_count);
    calls = allocation_calls;
    CHECK(input_frame_reserve(&frame, capacity));
    CHECK(input_frame_copy(&frame, &saved));
    CHECK(input_frame_copy(&frame, &frame));
    CHECK(allocation_calls == calls);
    fail_allocation = 0;
    calls = allocation_calls;
    CHECK(!input_frame_reserve(&frame, SIZE_MAX));
    CHECK(!input_frame_reserve(&frame, SIZE_MAX / sizeof(*frame.events) + 1));
    CHECK(allocation_calls == calls);
    unchanged_after_failure(&frame, &saved, storage, capacity);
    CHECK(input_frame_copy(&frame, &larger));
    check_frame(&frame, &larger);
    input_frame_free(&frame);
    input_frame_free(&saved);
    input_frame_free(&larger);
    input_frame_free(&empty);
    CHECK(live_allocations == 0);
}

static void frame_validation(void)
{
    static const e_input_event_type holds[] = {
        INPUT_EVENT_KEY_HOLD, INPUT_EVENT_MOUSE_BUTTON_HOLD,
        INPUT_EVENT_CONTROLLER_HOLD
    };
    static const char *invalid_text[] = {
        "\xc0\xaf", "\xe0\x80\x80", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe2\x82"
    };
    s_input_frame frame;
    s_player_input_event event = frame_event(INPUT_EVENT_KEY_PRESS, 4, 10);
    size_t index;
    unsigned calls = allocation_calls;
    input_frame_init(&frame);
    CHECK(!input_frame_append(&frame, -1, &event));
    CHECK(!input_frame_append(&frame, 0, NULL));
    event.type = INPUT_EVENT_NONE;
    CHECK(!input_frame_append(&frame, 0, &event));
    event.type = INPUT_EVENT_END;
    CHECK(!input_frame_append(&frame, 0, &event));
    for(index = 0; index < sizeof(holds) / sizeof(*holds); ++index)
    {
        event.type = holds[index];
        CHECK(!input_frame_append(&frame, 0, &event));
    }
    event = frame_event(INPUT_EVENT_KEY_PRESS, -1, 10);
    CHECK(!input_frame_append(&frame, 0, &event));
    event.code = PLAYER_INPUT_KEY_COUNT;
    CHECK(!input_frame_append(&frame, 0, &event));
    event = frame_event(INPUT_EVENT_MOUSE_BUTTON_PRESS, 0, 10);
    CHECK(!input_frame_append(&frame, 0, &event));
    event.code = PLAYER_INPUT_MOUSE_BUTTON_COUNT;
    CHECK(!input_frame_append(&frame, 0, &event));
    event = frame_event(INPUT_EVENT_CONTROLLER_RELEASE, PLAYER_INPUT_CONTROLLER_BUTTON_COUNT, 10);
    CHECK(!input_frame_append(&frame, 0, &event));
    event.code = 0;
    event.device_index = -1;
    CHECK(!input_frame_append(&frame, 0, &event));
    event.device_index = PLAYER_INPUT_CONTROLLER_COUNT;
    CHECK(!input_frame_append(&frame, 0, &event));
    event = frame_event(INPUT_EVENT_RESET, 0, 10);
    event.device = (e_input_device)(INPUT_DEVICE_CONTROLLER + 1);
    CHECK(!input_frame_append(&frame, 0, &event));
    event.device = INPUT_DEVICE_CONTROLLER;
    event.device_index = -2;
    CHECK(!input_frame_append(&frame, 0, &event));
    event.device_index = PLAYER_INPUT_CONTROLLER_COUNT;
    CHECK(!input_frame_append(&frame, 0, &event));
    event = frame_event(INPUT_EVENT_TEXT_INPUT, 0, 10);
    memset(event.text, 'x', sizeof(event.text));
    CHECK(!input_frame_append(&frame, 0, &event));
    for(index = 0; index < sizeof(invalid_text) / sizeof(*invalid_text); ++index)
    {
        memset(event.text, 0, sizeof(event.text));
        strcpy(event.text, invalid_text[index]);
        CHECK(!input_frame_append(&frame, 0, &event));
    }
    CHECK(!frame.events && !frame.event_count && allocation_calls == calls);
    event = frame_event(INPUT_EVENT_TEXT_INPUT, 0, 10);
    memset(event.text, 'x', sizeof(event.text) - 1);
    CHECK(input_frame_append(&frame, 0, &event));
    event = frame_event(INPUT_EVENT_RESET, 0, 11);
    event.device = INPUT_DEVICE_CONTROLLER;
    event.device_index = -1;
    CHECK(input_frame_append(&frame, 1, &event));
    CHECK(frame.events[1].event.device == INPUT_DEVICE_CONTROLLER);
    event.device = INPUT_DEVICE_NONE;
    CHECK(input_frame_append(&frame, 1, &event));
    CHECK(frame.events[2].event.device == INPUT_DEVICE_NONE);
    input_frame_free(&frame);
}

static void frame_discard(void)
{
    s_input_frame frame, saved;
    s_player_input_event event;
    s_input_frame_event *storage;
    size_t capacity;
    unsigned calls;
    input_frame_init(&frame);
    input_frame_init(&saved);
    event = frame_event(INPUT_EVENT_KEY_PRESS, 4, 1);
    CHECK(input_frame_append(&frame, 0, &event));
    event.ticks = 2;
    CHECK(input_frame_append(&frame, 1, &event));
    event = frame_event(INPUT_EVENT_CONTROLLER_PRESS, 63, 3);
    CHECK(input_frame_append(&frame, 0, &event));
    event.device_index = 1;
    event.ticks = 4;
    CHECK(input_frame_append(&frame, 0, &event));
    event = frame_event(INPUT_EVENT_MOUSE_MOVE, 0, 5);
    CHECK(input_frame_append(&frame, 0, &event));
    event = frame_event(INPUT_EVENT_TEXT_INPUT, 0, 6);
    strcpy(event.text, "live");
    CHECK(input_frame_append(&frame, 0, &event));
    event = frame_event(INPUT_EVENT_RESET, 0, 7);
    event.device = INPUT_DEVICE_CONTROLLER;
    event.device_index = 1;
    CHECK(input_frame_append(&frame, 0, &event));
    frame.devices.keyboard[4] = 1;
    CHECK(input_frame_copy(&saved, &frame));
    storage = frame.events;
    capacity = frame.event_capacity;
    calls = allocation_calls;
    input_frame_discard_device(&frame, -1, INPUT_DEVICE_NONE, -1);
    input_frame_discard_device(&frame, 0, (e_input_device)(INPUT_DEVICE_CONTROLLER + 1), -1);
    input_frame_discard_device(&frame, 0, INPUT_DEVICE_CONTROLLER, -2);
    input_frame_discard_device(&frame, 0, INPUT_DEVICE_CONTROLLER, PLAYER_INPUT_CONTROLLER_COUNT);
    unchanged_after_failure(&frame, &saved, storage, capacity);
    input_frame_discard_device(&frame, 0, INPUT_DEVICE_KEYBOARD, -1);
    CHECK(frame.event_count == 5);
    CHECK(frame.events[0].player_index == 1 && frame.events[0].event.ticks == 2);
    CHECK(frame.events[1].event.ticks == 3 && frame.events[2].event.ticks == 4);
    CHECK(frame.events[3].event.ticks == 5 && frame.events[4].event.ticks == 7);
    input_frame_discard_device(&frame, 0, INPUT_DEVICE_CONTROLLER, 1);
    CHECK(frame.event_count == 3);
    CHECK(frame.events[0].event.ticks == 2 && frame.events[1].event.ticks == 3 && frame.events[2].event.ticks == 5);
    input_frame_discard_device(&frame, 0, INPUT_DEVICE_CONTROLLER, -1);
    CHECK(frame.event_count == 2 && frame.events[1].event.ticks == 5);
    input_frame_discard_device(&frame, 0, INPUT_DEVICE_NONE, -1);
    CHECK(frame.event_count == 1 && frame.events[0].player_index == 1);
    input_frame_discard_device(&frame, 1, INPUT_DEVICE_NONE, -1);
    CHECK(!frame.event_count && frame.events == storage && frame.event_capacity == capacity);
    check_devices(&frame.devices, &saved.devices);
    CHECK(saved.event_count == 7 && saved.events[0].event.ticks == 1);
    CHECK(allocation_calls == calls);
    input_frame_free(&frame);
    input_frame_free(&saved);
}

/* Damon V. Caskey - 2026-12-01
 * Physical observations exist without recipients. Routed copies retain their
 * origin even when ownership changes remove other routes from the builder. */
static void frame_observations(void)
{
    s_input_frame frame, saved;
    s_input_observation observation = {0};
    s_player_input_event event;
    size_t key_index, text_index, focus_index, reset_index, index;
    input_frame_init(&frame);
    input_frame_init(&saved);
    observation.type = INPUT_OBSERVATION_EVENT;
    observation.focused = 1;
    observation.host_suppressed = 1;
    observation.ticks = 90;
    observation.data.event = frame_event(INPUT_EVENT_KEY_PRESS, 40, 10);
    observation.data.event.time = observation.data.event.held_ticks = 123;
    observation.data.event.sequence = observation.data.event.queued_sequence = 124;
    observation.data.event.handled = 1;
    CHECK(input_frame_append_observation(&frame, &observation, &key_index));
    CHECK(key_index == 0 && frame.observation_count == 1 && !frame.event_count);
    CHECK(input_frame_valid(&frame));
    event = frame.observations[0].data.event;
    CHECK(event.ticks == 90 && event.device == INPUT_DEVICE_KEYBOARD);
    CHECK(!event.time && !event.held_ticks && !event.sequence && !event.queued_sequence && !event.handled);
    CHECK(input_frame_append_linked(&frame, 0, &event, key_index));
    CHECK(input_frame_append_linked(&frame, 2, &event, key_index));

    observation.host_suppressed = 0;
    observation.ticks = 5; /* Equal/backward clocks do not reorder collection. */
    observation.data.event = frame_event(INPUT_EVENT_TEXT_INPUT, 0, 12);
    strcpy(observation.data.event.text, "caf\xc3\xa9");
    CHECK(input_frame_append_observation(&frame, &observation, &text_index));
    CHECK(input_frame_append_linked(&frame, 0,
        &frame.observations[text_index].data.event, text_index));
    memset(observation.data.event.text, 'x', sizeof(observation.data.event.text));
    CHECK(!strcmp(frame.observations[text_index].data.event.text, "caf\xc3\xa9"));

    observation.type = INPUT_OBSERVATION_FOCUS;
    observation.focused = 0;
    observation.ticks = 5;
    CHECK(input_frame_append_observation(&frame, &observation, &focus_index));
    observation.type = INPUT_OBSERVATION_EVENT;
    observation.data.event = frame_event(INPUT_EVENT_RESET, 0, 5);
    observation.data.event.device = INPUT_DEVICE_NONE;
    observation.data.event.device_index = -1;
    CHECK(input_frame_append_observation(&frame, &observation, &reset_index));
    CHECK(input_frame_append_linked(&frame, 0,
        &frame.observations[reset_index].data.event, reset_index));
    CHECK(focus_index + 1 == reset_index);
    CHECK(!input_frame_append_linked(&frame, 1,
        &frame.observations[reset_index].data.event, focus_index));

    observation.type = INPUT_OBSERVATION_TOUCH;
    observation.ticks = UINT64_MAX;
    observation.data.touch = (UINT64_C(1) << 63) | 1;
    CHECK(input_frame_append_observation(&frame, &observation, NULL));
    observation.type = INPUT_OBSERVATION_SNAPSHOT;
    memset(&observation.data.snapshot, 0, sizeof(observation.data.snapshot));
    observation.focused = 1;
    observation.ticks = 0;
    observation.data.snapshot.focused = 0;
    observation.data.snapshot.ticks = 77;
    observation.data.snapshot.keyboard[40] = 1;
    observation.data.snapshot.keyboard_suppressed[40] = 1;
    observation.data.snapshot.controllers[3] = UINT64_C(1) << 63;
    observation.data.snapshot.touch = 3;
    CHECK(input_frame_append_observation(&frame, &observation, &index));
    CHECK(frame.observations[index].data.snapshot.focused == 1);
    CHECK(frame.observations[index].data.snapshot.ticks == 0);
    CHECK(frame.observations[index].data.snapshot.keyboard_suppressed[40]);
    CHECK(input_frame_valid(&frame));

    /* Origin identity is independent of route-array order. A late fan-out
     * still refers to its original source, without creating a second press. */
    CHECK(input_frame_append_linked(&frame, 3,
        &frame.observations[key_index].data.event, key_index));
    CHECK(input_frame_copy(&saved, &frame));
    CHECK(saved.observations != frame.observations && saved.events != frame.events);
    input_frame_discard_device(&frame, 0, INPUT_DEVICE_KEYBOARD, -1);
    CHECK(frame.event_count == 3 && frame.observation_count == saved.observation_count);
    CHECK(frame.events[0].player_index == 2 && frame.events[0].observation_index == key_index);
    CHECK(frame.events[1].observation_index == reset_index);
    CHECK(frame.events[2].player_index == 3 && frame.events[2].observation_index == key_index);
    for(index = 0; index < frame.observation_count; ++index)
        check_observation(&frame.observations[index], &saved.observations[index]);
    input_frame_discard_device(&frame, 0, INPUT_DEVICE_NONE, -1);
    CHECK(frame.event_count == 2 && frame.observation_count == saved.observation_count);
    CHECK(input_frame_valid(&frame) && input_frame_valid(&saved));
    input_frame_swap(&frame, &saved);
    CHECK(frame.event_count == 5 && saved.event_count == 2);
    CHECK(input_frame_valid(&frame) && input_frame_valid(&saved));
    input_frame_free(&frame);
    CHECK(saved.observation_count == 6);
    CHECK(!strcmp(saved.observations[text_index].data.event.text, "caf\xc3\xa9"));
    input_frame_free(&saved);
    CHECK(live_allocations == 0);
}

static void observation_growth_and_alias(void)
{
    s_input_frame frame;
    s_input_observation observation = {0}, first;
    size_t index, capacity;
    uintptr_t old_address;
    unsigned calls;
    input_frame_init(&frame);
    observation.type = INPUT_OBSERVATION_EVENT;
    observation.focused = 1;
    observation.data.event = frame_event(INPUT_EVENT_CONTROLLER_PRESS, 63, 1);
    observation.data.event.device_index = 3;
    CHECK(input_frame_append_observation(&frame, &observation, &index));
    capacity = frame.observation_capacity;
    first = frame.observations[0];
    CHECK(input_frame_append_linked(&frame, 2, &frame.observations[0].data.event, 0));
    for(index = 1; index < capacity; ++index)
    {
        observation.ticks = index;
        CHECK(input_frame_append_observation(&frame, &observation, NULL));
    }
    old_address = (uintptr_t)frame.observations;
    index = 71;
    fail_allocation = 1;
    CHECK(!input_frame_append_observation(&frame, &frame.observations[0], &index));
    CHECK(index == 71 && frame.observation_count == capacity);
    CHECK((uintptr_t)frame.observations == old_address);
    fail_allocation = 0;
    CHECK(input_frame_append_observation(&frame, &frame.observations[0], &index));
    CHECK(index == capacity && (uintptr_t)frame.observations != old_address);
    check_observation(&frame.observations[index], &first);
    CHECK(frame.events[0].observation_index == 0 && input_frame_valid(&frame));
    while(frame.event_count < frame.event_capacity)
        CHECK(input_frame_append_linked(&frame, 1, &frame.events[0].event, 0));
    old_address = (uintptr_t)frame.events;
    CHECK(input_frame_append_linked(&frame, 2, &frame.events[0].event, 0));
    CHECK((uintptr_t)frame.events != old_address && input_frame_valid(&frame));
    old_address = (uintptr_t)frame.observations;
    capacity = frame.observation_capacity;
    calls = allocation_calls;
    input_frame_reset(&frame);
    CHECK(!frame.event_count && !frame.observation_count);
    CHECK((uintptr_t)frame.observations == old_address && frame.observation_capacity == capacity);
    CHECK(input_frame_append_observation(&frame, &first, &index));
    CHECK(index == 0 && allocation_calls == calls);
    input_frame_free(&frame);
    CHECK(!frame.observations && !frame.observation_count && !frame.observation_capacity);
    input_frame_free(&frame);
    CHECK(live_allocations == 0);
}

static void observation_validation(void)
{
    s_input_frame frame;
    s_input_observation observation = {0};
    s_player_input_event event;
    size_t index = 17;
    unsigned calls = allocation_calls;
    input_frame_init(&frame);
    CHECK(!input_frame_append_observation(NULL, &observation, &index));
    CHECK(!input_frame_append_observation(&frame, NULL, &index));
    CHECK(!input_frame_append_observation(&frame, &observation, &index));
    observation.type = INPUT_OBSERVATION_END;
    CHECK(!input_frame_append_observation(&frame, &observation, &index));
    observation.type = INPUT_OBSERVATION_EVENT;
    observation.data.event = frame_event(INPUT_EVENT_KEY_PRESS, 4, 0);
    observation.focused = 2;
    CHECK(!input_frame_append_observation(&frame, &observation, &index));
    observation.focused = 0;
    observation.host_suppressed = -1;
    CHECK(!input_frame_append_observation(&frame, &observation, &index));
    observation.host_suppressed = 0;
    observation.data.event.type = INPUT_EVENT_KEY_HOLD;
    CHECK(!input_frame_append_observation(&frame, &observation, &index));
    observation.data.event = frame_event(INPUT_EVENT_KEY_RELEASE, PLAYER_INPUT_KEY_COUNT, 0);
    CHECK(!input_frame_append_observation(&frame, &observation, &index));
    observation.data.event = frame_event(INPUT_EVENT_CONTROLLER_RELEASE, 0, 0);
    observation.data.event.device_index = PLAYER_INPUT_CONTROLLER_COUNT;
    CHECK(!input_frame_append_observation(&frame, &observation, &index));
    observation.data.event = frame_event(INPUT_EVENT_RESET, 0, 0);
    observation.data.event.device = INPUT_DEVICE_CONTROLLER;
    observation.data.event.device_index = -2;
    CHECK(!input_frame_append_observation(&frame, &observation, &index));
    observation.data.event = frame_event(INPUT_EVENT_TEXT_INPUT, 0, 0);
    strcpy(observation.data.event.text, "\xed\xa0\x80");
    CHECK(!input_frame_append_observation(&frame, &observation, &index));
    CHECK(index == 17 && allocation_calls == calls && !frame.observation_count);
    CHECK(!input_frame_reserve_observations(&frame, SIZE_MAX));
    CHECK(!input_frame_reserve_observations(&frame,
        SIZE_MAX / sizeof(*frame.observations) + 1));
    CHECK(allocation_calls == calls);

    observation.data.event = frame_event(INPUT_EVENT_KEY_PRESS, 4, 77);
    observation.ticks = 100;
    CHECK(input_frame_append_observation(&frame, &observation, &index));
    event = frame.observations[index].data.event;
    CHECK(!input_frame_append_linked(&frame, 0, &event, frame.observation_count));
    CHECK(!input_frame_append_linked(&frame, 0, &event, INPUT_FRAME_OBSERVATION_NONE));
    event.code = 5;
    CHECK(!input_frame_append_linked(&frame, 0, &event, index));
    CHECK(!frame.event_count);
    event = frame.observations[index].data.event;
    event.handled = 1;
    event.sequence = event.held_ticks = 55;
    CHECK(input_frame_append_linked(&frame, 0, &event, index));
    CHECK(input_frame_valid(&frame));
    frame.events[0].observation_index = frame.observation_count;
    CHECK(!input_frame_valid(&frame));
    frame.events[0].observation_index = index;
    frame.events[0].event.code = 5;
    CHECK(!input_frame_valid(&frame));
    frame.events[0].event.code = 4;
    frame.events[0].event.held_ticks = 123;
    CHECK(!input_frame_valid(&frame));
    frame.events[0].event.held_ticks = 0;
    frame.observations[index].focused = -1;
    CHECK(!input_frame_valid(&frame));
    frame.observations[index].focused = 0;
    frame.observations[index].data.event.ticks = 99;
    CHECK(!input_frame_valid(&frame));
    frame.observations[index].data.event.ticks = 100;
    frame.observations[index].data.event.handled = 1;
    CHECK(!input_frame_valid(&frame));
    frame.observations[index].data.event.handled = 0;
    CHECK(input_frame_valid(&frame));
    observation.type = INPUT_OBSERVATION_FOCUS;
    CHECK(input_frame_append_observation(&frame, &observation, &index));
    frame.events[0].observation_index = index;
    CHECK(!input_frame_valid(&frame));
    frame.events[0].observation_index = INPUT_FRAME_OBSERVATION_NONE;
    CHECK(input_frame_valid(&frame));
    input_frame_free(&frame);
}

static void observation_copy_failures(void)
{
    s_input_frame frame, saved, larger, empty;
    s_input_observation observation = {0};
    s_input_observation *observation_storage;
    s_input_frame_event *event_storage;
    size_t index, capacity, observation_capacity;
    unsigned live_before, calls;
    input_frame_init(&frame);
    input_frame_init(&saved);
    input_frame_init(&larger);
    input_frame_init(&empty);
    observation.type = INPUT_OBSERVATION_EVENT;
    observation.focused = 1;
    observation.data.event = frame_event(INPUT_EVENT_KEY_PRESS, 4, 0);
    fail_allocation = 1;
    index = 51;
    CHECK(!input_frame_append_observation(&empty, &observation, &index));
    CHECK(index == 51 && !empty.observations && !empty.observation_count);
    fail_allocation = 0;
    CHECK(input_frame_append_observation(&frame, &observation, &index));
    CHECK(input_frame_append_linked(&frame, 0, &frame.observations[index].data.event, index));
    CHECK(input_frame_copy(&saved, &frame));
    capacity = frame.event_capacity;
    observation_capacity = frame.observation_capacity;
    for(index = 0; index <= capacity; ++index)
    {
        size_t origin;
        observation.ticks = index;
        CHECK(input_frame_append_observation(&larger, &observation, &origin));
        CHECK(input_frame_append_linked(&larger, 1, &larger.observations[origin].data.event, origin));
    }
    larger.devices.ticks = 999;
    event_storage = frame.events;
    observation_storage = frame.observations;
    live_before = live_allocations;
    fail_allocation_call = allocation_calls + 2;
    CHECK(!input_frame_copy(&frame, &larger));
    CHECK(allocation_calls == fail_allocation_call && live_allocations == live_before);
    CHECK(frame.events == event_storage && frame.event_capacity == capacity);
    CHECK(frame.observations == observation_storage && frame.observation_capacity == observation_capacity);
    check_frame(&frame, &saved);
    fail_allocation_call = allocation_calls + 2;
    CHECK(!input_frame_copy(&empty, &larger));
    CHECK(!empty.events && !empty.observations && !empty.event_capacity && !empty.observation_capacity);
    CHECK(!empty.event_count && !empty.observation_count && live_allocations == live_before);
    fail_allocation_call = 0;

    /* Reusing an existing event allocation must not overwrite its contents
     * before a needed observation allocation succeeds. */
    CHECK(input_frame_reserve(&frame, larger.event_count));
    event_storage = frame.events;
    capacity = frame.event_capacity;
    fail_allocation = 1;
    CHECK(!input_frame_copy(&frame, &larger));
    CHECK(frame.events == event_storage && frame.event_capacity == capacity);
    CHECK(frame.observations == observation_storage && frame.observation_capacity == observation_capacity);
    check_frame(&frame, &saved);
    CHECK(!input_frame_reserve_observations(&frame, observation_capacity + 1));
    CHECK(frame.observations == observation_storage && frame.observation_capacity == observation_capacity);
    fail_allocation = 0;
    CHECK(input_frame_copy(&frame, &larger));
    check_frame(&frame, &larger);
    CHECK(input_frame_valid(&frame));
    calls = allocation_calls;
    fail_allocation = 1;
    CHECK(input_frame_copy(&frame, &saved));
    CHECK(input_frame_copy(&frame, &frame));
    CHECK(allocation_calls == calls);
    fail_allocation = 0;
    check_frame(&frame, &saved);
    input_frame_free(&frame);
    input_frame_free(&saved);
    input_frame_free(&larger);
    input_frame_free(&empty);
    CHECK(live_allocations == 0);
}

int main(void)
{
    frame_lifecycle();
    source_values_and_text();
    frame_growth_and_alias();
    frame_copy_and_swap();
    frame_allocation_failures();
    frame_validation();
    frame_discard();
    frame_observations();
    observation_growth_and_alias();
    observation_validation();
    observation_copy_failures();
    CHECK(live_allocations == 0);
    printf("Input frame tests passed: %u checks.\n", checks);
    return 0;
}
