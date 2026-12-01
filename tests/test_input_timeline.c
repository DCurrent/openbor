/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Exercise actual owned-frame concatenation and tick assignment without SDL.
 * Moving allocations and failures between allocations verify that input is
 * never partly published or silently lost when a transaction cannot finish.
 */
#include "input_timeline.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct fixture_allocation
{
    void *pointer;
    size_t size;
} fixture_allocation;

static fixture_allocation allocations[128];
static unsigned allocation_calls, fail_call, live_allocations, checks;
#define CHECK(condition) do { ++checks; assert(condition); } while(0)

static void *fixture_realloc(void *pointer, size_t size)
{
    size_t index;
    void *result;
    ++allocation_calls;
    if(allocation_calls == fail_call) return NULL;
    assert(size);
    for(index = 0; index < sizeof(allocations) / sizeof(*allocations); ++index)
        if(allocations[index].pointer == pointer) break;
    assert(index < sizeof(allocations) / sizeof(*allocations));
    result = malloc(size);
    assert(result);
    memset(result, 0xc7, size);
    if(pointer)
    {
        memcpy(result, pointer, allocations[index].size < size ? allocations[index].size : size);
        free(pointer);
    }
    else ++live_allocations;
    allocations[index].pointer = result;
    allocations[index].size = size;
    return result;
}

static void fixture_free(void *pointer)
{
    size_t index;
    if(!pointer) return;
    for(index = 0; index < sizeof(allocations) / sizeof(*allocations); ++index)
        if(allocations[index].pointer == pointer) break;
    assert(index < sizeof(allocations) / sizeof(*allocations));
    allocations[index].pointer = NULL;
    allocations[index].size = 0;
    --live_allocations;
    free(pointer);
}

#define realloc fixture_realloc
#define free fixture_free
#include "../engine/source/player_input.c"
#include "../engine/source/input_timeline.c"
#undef free
#undef realloc

typedef struct saved_packet
{
    s_input_tick_packet metadata;
    void *events, *observations, *fences;
} saved_packet;

typedef struct saved_timeline
{
    s_input_timeline metadata;
    saved_packet future, pending, active;
} saved_timeline;

static void *save_bytes(const void *pointer, size_t size)
{
    void *copy;
    if(!size) return NULL;
    copy = malloc(size);
    assert(copy);
    memcpy(copy, pointer, size);
    return copy;
}

static saved_packet save_packet(const s_input_tick_packet *packet)
{
    saved_packet saved;
    saved.metadata = *packet;
    saved.events = save_bytes(packet->frame.events,
        packet->frame.event_capacity * sizeof(*packet->frame.events));
    saved.observations = save_bytes(packet->frame.observations,
        packet->frame.observation_capacity * sizeof(*packet->frame.observations));
    saved.fences = save_bytes(packet->fences, packet->fence_capacity * sizeof(*packet->fences));
    return saved;
}

static void check_packet_unchanged(const s_input_tick_packet *packet, const saved_packet *saved)
{
    CHECK(!memcmp(packet, &saved->metadata, sizeof(*packet)));
    if(packet->frame.event_capacity)
        CHECK(!memcmp(packet->frame.events, saved->events,
            packet->frame.event_capacity * sizeof(*packet->frame.events)));
    if(packet->frame.observation_capacity)
        CHECK(!memcmp(packet->frame.observations, saved->observations,
            packet->frame.observation_capacity * sizeof(*packet->frame.observations)));
    if(packet->fence_capacity)
        CHECK(!memcmp(packet->fences, saved->fences, packet->fence_capacity * sizeof(*packet->fences)));
}

static void free_saved_packet(saved_packet *saved)
{
    free(saved->events);
    free(saved->observations);
    free(saved->fences);
}

static saved_timeline save_timeline(const s_input_timeline *timeline)
{
    saved_timeline saved;
    saved.metadata = *timeline;
    saved.future = save_packet(&timeline->future);
    saved.pending = save_packet(&timeline->pending);
    saved.active = save_packet(&timeline->active);
    return saved;
}

static void check_timeline_unchanged(const s_input_timeline *timeline, const saved_timeline *saved)
{
    CHECK(!memcmp(timeline, &saved->metadata, sizeof(*timeline)));
    check_packet_unchanged(&timeline->future, &saved->future);
    check_packet_unchanged(&timeline->pending, &saved->pending);
    check_packet_unchanged(&timeline->active, &saved->active);
}

static void free_saved_timeline(saved_timeline *saved)
{
    free_saved_packet(&saved->future);
    free_saved_packet(&saved->pending);
    free_saved_packet(&saved->active);
}

static size_t key(s_input_frame *frame, int player, int code, int pressed, uint64_t ticks)
{
    s_input_observation observation = {0};
    size_t index;
    observation.type = INPUT_OBSERVATION_EVENT;
    observation.focused = 1;
    observation.ticks = ticks;
    observation.data.event.type = pressed ? INPUT_EVENT_KEY_PRESS : INPUT_EVENT_KEY_RELEASE;
    observation.data.event.device = INPUT_DEVICE_KEYBOARD;
    observation.data.event.code = code;
    CHECK(input_frame_append_observation(frame, &observation, &index));
    if(player >= 0)
        CHECK(input_frame_append_linked(frame, player, &frame->observations[index].data.event, index));
    frame->devices.focused = 1;
    frame->devices.controllers_enabled = 1;
    frame->devices.ticks = ticks;
    frame->devices.keyboard[code] = pressed != 0;
    return index;
}

static void shared_key(s_input_frame *frame, int code, int pressed, uint64_t ticks)
{
    size_t index = key(frame, 0, code, pressed, ticks);
    CHECK(input_frame_append_linked(frame, 1, &frame->observations[index].data.event, index));
}

static void text_event(s_input_frame *frame, int player, const char *text, uint64_t ticks)
{
    s_input_observation observation = {0};
    size_t index;
    observation.type = INPUT_OBSERVATION_EVENT;
    observation.focused = 1;
    observation.ticks = ticks;
    observation.data.event.type = INPUT_EVENT_TEXT_INPUT;
    memcpy(observation.data.event.text, text, strlen(text) + 1);
    CHECK(input_frame_append_observation(frame, &observation, &index));
    CHECK(input_frame_append_linked(frame, player, &frame->observations[index].data.event, index));
    frame->devices.focused = 1;
    frame->devices.ticks = ticks;
}

static void concat_contract(void)
{
    s_input_frame first = {0}, second = {0};
    s_input_tick_packet wrapper = {0};
    saved_packet saved;
    s_player_input_event unlinked = {0};
    size_t offset = 77, old_events, old_observations, index;
    key(&first, 0, 4, 1, 300);
    key(&second, 0, 4, 0, 100);
    wrapper.frame = second;
    saved = save_packet(&wrapper);
    CHECK(input_frame_concat(&first, &second, &offset));
    CHECK(offset == 2 && first.observation_count == 4 && first.event_count == 2);
    CHECK(first.observations[1].type == INPUT_OBSERVATION_SNAPSHOT);
    CHECK(first.observations[1].data.snapshot.keyboard[4]);
    CHECK(first.observations[2].data.event.type == INPUT_EVENT_KEY_RELEASE);
    CHECK(first.observations[3].type == INPUT_OBSERVATION_SNAPSHOT);
    CHECK(!first.observations[3].data.snapshot.keyboard[4]);
    CHECK(first.events[0].observation_index == 0 && first.events[1].observation_index == 2);
    CHECK(first.events[0].event.ticks == 300 && first.events[1].event.ticks == 100);
    CHECK(input_frame_valid(&first));
    check_packet_unchanged(&wrapper, &saved);
    free_saved_packet(&saved);
    input_frame_reset(&second);
    text_event(&second, 1, "caf\xc3\xa9", 42);
    CHECK(input_frame_concat(&first, &second, &offset));
    CHECK(offset == 4 && !strcmp(first.events[2].event.text, "caf\xc3\xa9"));
    second.events[0].event.text[0] = 'x';
    CHECK(first.events[2].event.text[0] == 'c');
    input_frame_reset(&second);
    unlinked.type = INPUT_EVENT_KEY_RELEASE;
    unlinked.code = 9;
    CHECK(input_frame_append(&second, 0, &unlinked));
    CHECK(input_frame_concat(&first, &second, NULL));
    CHECK(first.events[first.event_count - 1].observation_index == INPUT_FRAME_OBSERVATION_NONE);
    old_events = first.event_count;
    old_observations = first.observation_count;
    CHECK(input_frame_concat(&first, &first, &offset));
    CHECK(offset == old_observations && first.event_count == old_events * 2);
    for(index = 0; index < old_events; ++index)
    {
        size_t origin = first.events[index].observation_index;
        CHECK(first.events[old_events + index].observation_index ==
            (origin == INPUT_FRAME_OBSERVATION_NONE ? origin : origin + offset));
    }
    CHECK(input_frame_valid(&first));
    input_frame_free(&first);
    input_frame_free(&second);
    second.devices.focused = 1;
    second.devices.keyboard[4] = 1;
    CHECK(input_frame_concat(&first, &second, &offset));
    second.devices.keyboard[4] = 0;
    CHECK(input_frame_concat(&first, &second, &offset));
    CHECK(first.observation_count == 2 && offset == 1);
    CHECK(first.observations[0].data.snapshot.keyboard[4]);
    CHECK(!first.observations[1].data.snapshot.keyboard[4]);
    input_frame_free(&first);
    input_frame_free(&second);
    CHECK(live_allocations == 0);
}

static void concat_failure_and_moving_alias(void)
{
    s_input_tick_packet packet = {0};
    saved_packet saved;
    uintptr_t events, observations;
    size_t offset = 123, index;
    unsigned failure, live;
    for(index = 0; index < 40; ++index) key(&packet.frame, 0, (int)index + 4, 1, index);
    saved = save_packet(&packet);
    live = live_allocations;
    for(failure = 1; failure <= 2; ++failure)
    {
        fail_call = allocation_calls + failure;
        CHECK(!input_frame_concat(&packet.frame, &packet.frame, &offset));
        CHECK(offset == 123 && live_allocations == live);
        check_packet_unchanged(&packet, &saved);
    }
    fail_call = 0;
    events = (uintptr_t)packet.frame.events;
    observations = (uintptr_t)packet.frame.observations;
    CHECK(input_frame_concat(&packet.frame, &packet.frame, &offset));
    CHECK((uintptr_t)packet.frame.events != events);
    CHECK((uintptr_t)packet.frame.observations != observations);
    CHECK(offset == 41 && packet.frame.event_count == 80 && packet.frame.observation_count == 82);
    for(index = 0; index < 40; ++index)
    {
        CHECK(packet.frame.events[index].observation_index == index);
        CHECK(packet.frame.events[index + 40].observation_index == index + 41);
        CHECK(packet.frame.events[index + 40].event.code == (int)index + 4);
    }
    CHECK(input_frame_valid(&packet.frame));
    free_saved_packet(&saved);
    input_frame_free(&packet.frame);
    CHECK(live_allocations == 0);
}

static void capture_and_continuation(void)
{
    s_input_timeline timeline;
    s_input_tick_view view, unchanged;
    saved_packet active;
    input_timeline_init(&timeline);
    CHECK(input_timeline_begin(&timeline, 99, &view));
    CHECK(view.tick_id == 0 && view.context_id == 0 && view.world_time == 99);
    CHECK(input_tick_view_valid(&view) && !view.frame->event_count && !view.frame->observation_count);
    unchanged = view;
    CHECK(!input_timeline_begin(&timeline, 100, &view));
    CHECK(!memcmp(&view, &unchanged, sizeof(view)));
    CHECK(!input_timeline_publish_capture(&timeline));
    CHECK(input_timeline_commit(&timeline) && timeline.next_tick_id == 1);
    CHECK(!input_timeline_commit(&timeline));

    key(&timeline.future.frame, 0, 4, 1, 300);
    timeline.future.frame.devices.focus_regained = 1;
    CHECK(input_timeline_publish_capture(&timeline));
    CHECK(timeline.next_tick_id == 1 && timeline.pending.frame.event_count == 1);
    CHECK(!timeline.future.frame.event_count && !timeline.future.frame.observation_count);
    CHECK(timeline.future.frame.devices.keyboard[4] && !timeline.future.frame.devices.focus_regained);
    key(&timeline.future.frame, 0, 4, 0, 100);
    text_event(&timeline.future.frame, 1, "two captures", 90);
    CHECK(input_timeline_publish_capture(&timeline));
    CHECK(timeline.next_tick_id == 1 && timeline.pending.frame.event_count == 3);
    CHECK(input_timeline_begin(&timeline, 7, &view));
    CHECK(view.tick_id == 1 && view.world_time == 7 && view.frame->observation_count == 5);
    CHECK(view.frame->events[0].observation_index == 0);
    CHECK(view.frame->events[1].observation_index == 2 && view.frame->events[2].observation_index == 3);
    CHECK(!strcmp(view.frame->events[2].event.text, "two captures"));
    active = save_packet(&timeline.active);
    key(&timeline.future.frame, 0, 5, 1, 450);
    CHECK(!input_timeline_publish_capture(&timeline));
    check_packet_unchanged(&timeline.active, &active);
    CHECK(input_timeline_commit(&timeline));
    CHECK(input_timeline_begin(&timeline, 8, &view));
    CHECK(view.tick_id == 2 && !view.frame->event_count && !view.frame->observation_count && !view.fence_count);
    CHECK(!view.frame->devices.keyboard[4] && !view.frame->devices.keyboard[5]);
    CHECK(view.frame->devices.ticks == 90 && !view.frame->devices.focus_regained);
    CHECK(input_timeline_commit(&timeline));
    CHECK(input_timeline_publish_capture(&timeline));
    CHECK(input_timeline_begin(&timeline, 9, &view));
    CHECK(view.tick_id == 3 && view.frame->event_count == 1 && view.frame->devices.keyboard[5]);
    CHECK(input_timeline_commit(&timeline));
    CHECK(input_timeline_begin(&timeline, 10, &view));
    CHECK(view.frame->devices.keyboard[5] && !view.frame->devices.focus_regained);
    CHECK(!view.frame->event_count && !view.frame->observation_count && !view.fence_count);
    CHECK(input_timeline_commit(&timeline));
    free_saved_packet(&active);
    input_timeline_free(&timeline);
    input_timeline_free(&timeline);
    CHECK(live_allocations == 0);
}

static void fences_and_shared_sources(void)
{
    s_input_timeline timeline;
    s_input_tick_view view;
    size_t old_pending, old_future, index;
    input_timeline_init(&timeline);
    shared_key(&timeline.future.frame, 4, 1, 10);
    shared_key(&timeline.future.frame, 4, 0, 11);
    CHECK(input_timeline_publish_capture(&timeline));
    shared_key(&timeline.future.frame, 6, 1, 12);
    old_pending = timeline.pending.frame.observation_count;
    old_future = timeline.future.frame.observation_count;
    CHECK(input_timeline_cancel_native(&timeline, 0, INPUT_NATIVE_SOURCE_KEYBOARD));
    CHECK(timeline.pending.frame.event_count == 4 && timeline.future.frame.event_count == 2);
    CHECK(timeline.pending.fences[0].observation_offset == old_pending + 1);
    CHECK(timeline.future.fences[0].observation_offset == old_future + 1);
    CHECK(input_timeline_cancel_device(&timeline, 0, INPUT_DEVICE_KEYBOARD, -1));
    CHECK(timeline.pending.frame.event_count == 2 && timeline.future.frame.event_count == 1);
    CHECK(timeline.pending.frame.events[0].player_index == 1);
    CHECK(timeline.future.frame.events[0].player_index == 1);
    shared_key(&timeline.future.frame, 7, 1, 13);
    CHECK(input_timeline_publish_capture(&timeline));
    CHECK(timeline.pending.frame.event_count == 5 && timeline.pending.fence_count == 4);
    CHECK(input_timeline_begin(&timeline, 0, &view));
    CHECK(input_tick_view_valid(&view));
    CHECK(view.frame->events[3].player_index == 0 && view.frame->events[3].event.code == 7);
    CHECK(view.frame->events[4].player_index == 1 && view.frame->events[4].event.code == 7);
    for(index = 0; index < view.fence_count; ++index)
    {
        CHECK(view.fences[index].player_index == 0);
        CHECK(view.fences[index].native_sources == INPUT_NATIVE_SOURCE_KEYBOARD);
        CHECK(!view.fences[index].preserve_baseline);
        CHECK(view.fences[index].observation_offset <= view.frame->events[3].observation_index);
        if(index) CHECK(view.fences[index - 1].observation_offset <= view.fences[index].observation_offset);
    }
    CHECK(input_timeline_commit(&timeline));
    CHECK(input_timeline_cancel_device(&timeline, 2, INPUT_DEVICE_CONTROLLER, -1));
    CHECK(timeline.pending.fences[0].native_sources ==
        (INPUT_NATIVE_SOURCE_ALL & ~(INPUT_NATIVE_SOURCE_KEYBOARD | INPUT_NATIVE_SOURCE_TOUCH)));
    CHECK(input_timeline_cancel_device(&timeline, 3, INPUT_DEVICE_NONE, -1));
    CHECK(timeline.future.fences[1].native_sources == INPUT_NATIVE_SOURCE_ALL);
    input_timeline_free(&timeline);
    CHECK(live_allocations == 0);
}

static void context_and_abort(void)
{
    s_input_timeline timeline;
    s_input_tick_view view;
    s_input_device_state baseline = {0};
    saved_packet active;
    input_timeline_init(&timeline);
    key(&timeline.future.frame, 0, 4, 1, 10);
    CHECK(input_timeline_publish_capture(&timeline));
    CHECK(input_timeline_begin(&timeline, 500, &view));
    active = save_packet(&timeline.active);
    key(&timeline.future.frame, 0, 5, 1, 11);
    CHECK(input_timeline_cancel_native(&timeline, 0, INPUT_NATIVE_SOURCE_CONTROLLER(0)));
    check_packet_unchanged(&timeline.active, &active);
    baseline.focused = 1;
    baseline.focus_regained = 1;
    baseline.keyboard[8] = 1;
    baseline.ticks = 700;
    CHECK(input_timeline_change_context(&timeline, &baseline));
    CHECK(timeline.context_id == 1 && timeline.next_tick_id == 0);
    CHECK(!timeline.future.frame.event_count && !timeline.pending.frame.observation_count);
    check_packet_unchanged(&timeline.active, &active);
    CHECK(view.context_id == 0 && view.frame->devices.keyboard[4]);
    key(&timeline.future.frame, 1, 9, 1, 701);
    CHECK(input_timeline_commit(&timeline));
    CHECK(timeline.baseline.keyboard[8] && !timeline.baseline.keyboard[4]);
    CHECK(timeline.future.frame.event_count == 1);
    CHECK(input_timeline_begin(&timeline, 0, &view));
    CHECK(view.tick_id == 1 && view.context_id == 1 && view.world_time == 0);
    CHECK(view.frame->devices.keyboard[8] && !view.frame->devices.keyboard[9]);
    CHECK(!view.frame->devices.focus_regained && !view.frame->observation_count);
    CHECK(input_timeline_abort(&timeline) && timeline.next_tick_id == 1);
    CHECK(input_timeline_publish_capture(&timeline));
    CHECK(input_timeline_begin(&timeline, 1, &view));
    CHECK(view.tick_id == 1 && view.frame->event_count == 1);
    CHECK(input_timeline_abort(&timeline));
    CHECK(timeline.pending.frame.event_count == 1 && !timeline.active_valid);
    CHECK(input_timeline_begin(&timeline, 2, &view));
    CHECK(view.tick_id == 1 && view.frame->events[0].event.code == 9);
    CHECK(input_timeline_commit(&timeline));

    CHECK(input_timeline_begin(&timeline, 3, &view));
    CHECK(input_timeline_change_context(&timeline, &view.frame->devices));
    CHECK(input_timeline_abort(&timeline));
    CHECK(timeline.context_id == 2 && timeline.next_tick_id == 2);
    CHECK(!timeline.pending.frame.event_count && !timeline.pending.frame.observation_count);
    CHECK(!input_timeline_abort(&timeline));
    free_saved_packet(&active);
    input_timeline_free(&timeline);
    CHECK(live_allocations == 0);
}

static void publication_failure(void)
{
    s_input_timeline timeline;
    saved_timeline saved;
    unsigned failure, index, live;
    input_timeline_init(&timeline);
    key(&timeline.future.frame, 0, 4, 1, 1);
    CHECK(input_timeline_publish_capture(&timeline));
    for(index = 0; index < 70; ++index) key(&timeline.future.frame, 0, (int)index + 20, 1, index);
    for(index = 0; index < 9; ++index)
        CHECK(input_timeline_cancel_native(&timeline, 0, INPUT_NATIVE_SOURCE_KEYBOARD));
    saved = save_timeline(&timeline);
    live = live_allocations;
    for(failure = 1; failure <= 3; ++failure)
    {
        fail_call = allocation_calls + failure;
        CHECK(!input_timeline_publish_capture(&timeline));
        CHECK(live_allocations == live);
        check_timeline_unchanged(&timeline, &saved);
    }
    fail_call = 0;
    CHECK(input_timeline_publish_capture(&timeline));
    CHECK(timeline.pending.frame.event_count == 71 && timeline.pending.fence_count == 18);
    CHECK(!timeline.future.frame.event_count && !timeline.future.fence_count);
    free_saved_timeline(&saved);
    input_timeline_free(&timeline);
    CHECK(live_allocations == 0);
}

static void cancellation_failure(void)
{
    s_input_timeline timeline;
    saved_timeline saved;
    unsigned failure, calls;
    input_timeline_init(&timeline);
    saved = save_timeline(&timeline);
    for(failure = 1; failure <= 4; ++failure)
    {
        fail_call = allocation_calls + failure;
        CHECK(!input_timeline_cancel_native(&timeline, 0, INPUT_NATIVE_SOURCE_KEYBOARD));
        CHECK(live_allocations == 0);
        check_timeline_unchanged(&timeline, &saved);
    }
    fail_call = 0;
    CHECK(input_timeline_cancel_native(&timeline, 0, INPUT_NATIVE_SOURCE_KEYBOARD));
    calls = allocation_calls;
    CHECK(input_timeline_cancel_native(&timeline, 1, INPUT_NATIVE_SOURCE_TOUCH));
    CHECK(calls == allocation_calls);
    free_saved_timeline(&saved);
    input_timeline_free(&timeline);

    input_timeline_init(&timeline);
    shared_key(&timeline.future.frame, 4, 1, 1);
    CHECK(input_timeline_publish_capture(&timeline));
    shared_key(&timeline.future.frame, 5, 1, 2);
    saved = save_timeline(&timeline);
    fail_call = allocation_calls + 2;
    CHECK(!input_timeline_cancel_device(&timeline, 0, INPUT_DEVICE_KEYBOARD, -1));
    check_timeline_unchanged(&timeline, &saved);
    fail_call = 0;
    CHECK(input_timeline_cancel_device(&timeline, 0, INPUT_DEVICE_KEYBOARD, -1));
    CHECK(timeline.pending.frame.event_count == 1 && timeline.future.frame.event_count == 1);
    CHECK(timeline.pending.frame.events[0].player_index == 1);
    free_saved_timeline(&saved);
    input_timeline_free(&timeline);
    CHECK(live_allocations == 0);
}

static void abort_failure(void)
{
    s_input_timeline timeline;
    s_input_tick_view view;
    saved_timeline saved;
    unsigned failure, live;
    input_timeline_init(&timeline);
    key(&timeline.future.frame, 0, 4, 1, 1);
    CHECK(input_timeline_publish_capture(&timeline));
    CHECK(input_timeline_begin(&timeline, 0, &view));
    CHECK(input_timeline_cancel_native(&timeline, 0, INPUT_NATIVE_SOURCE_KEYBOARD));
    saved = save_timeline(&timeline);
    live = live_allocations;
    for(failure = 1; failure <= 3; ++failure)
    {
        fail_call = allocation_calls + failure;
        CHECK(!input_timeline_abort(&timeline));
        CHECK(live_allocations == live);
        check_timeline_unchanged(&timeline, &saved);
    }
    fail_call = 0;
    CHECK(input_timeline_abort(&timeline));
    CHECK(!timeline.active_valid && timeline.next_tick_id == 0);
    CHECK(timeline.pending.frame.event_count == 1 && timeline.pending.fence_count == 1);
    CHECK(timeline.pending.fences[0].observation_offset == timeline.pending.frame.observation_count);
    CHECK(input_timeline_begin(&timeline, 1, &view) && input_tick_view_valid(&view));
    CHECK(input_timeline_commit(&timeline));
    free_saved_timeline(&saved);
    input_timeline_free(&timeline);
    CHECK(live_allocations == 0);
}

/* Damon V. Caskey - 2026-12-01
 * Nested collection precedes an active hook's processing change. Cancel its
 * earlier future history without another fence on empty pending continuation
 * and without changing the current admitted packet or creator route copies. */
static void future_policy_fence(void)
{
    s_input_timeline timeline;
    s_input_tick_view view;
    saved_timeline empty;
    saved_packet pending, active;
    unsigned calls;
    size_t boundary, fresh;
    input_timeline_init(&timeline);
    key(&timeline.future.frame, 0, 4, 1, 1);
    CHECK(input_timeline_publish_capture(&timeline));
    CHECK(input_timeline_begin(&timeline, 0, &view));
    empty = save_timeline(&timeline);
    calls = allocation_calls;
    CHECK(input_timeline_cancel_future_native(&timeline, 0, INPUT_NATIVE_SOURCE_KEYBOARD));
    CHECK(calls == allocation_calls);
    check_timeline_unchanged(&timeline, &empty);
    free_saved_timeline(&empty);

    key(&timeline.future.frame, 0, 25, 1, 2);
    key(&timeline.future.frame, 0, 25, 0, 3);
    pending = save_packet(&timeline.pending);
    active = save_packet(&timeline.active);
    CHECK(input_timeline_cancel_future_native(&timeline, 0, INPUT_NATIVE_SOURCE_KEYBOARD));
    check_packet_unchanged(&timeline.pending, &pending);
    check_packet_unchanged(&timeline.active, &active);
    CHECK(timeline.future.frame.event_count == 2 && timeline.future.fence_count == 1);
    CHECK(timeline.future.fences[0].preserve_baseline == 1);
    CHECK(timeline.future.fences[0].native_sources == INPUT_NATIVE_SOURCE_KEYBOARD);
    boundary = timeline.future.fences[0].observation_offset;
    CHECK(boundary == timeline.future.frame.observation_count);
    CHECK(timeline.future.frame.devices.keyboard[4]);
    fresh = key(&timeline.future.frame, 0, 25, 1, 4);
    CHECK(fresh == boundary);
    CHECK(input_timeline_commit(&timeline));
    CHECK(input_timeline_publish_capture(&timeline));
    CHECK(input_timeline_begin(&timeline, 1, &view));
    CHECK(input_tick_view_valid(&view));
    CHECK(view.frame->event_count == 3 && view.fence_count == 1);
    CHECK(view.fences[0].preserve_baseline == 1);
    CHECK(view.fences[0].observation_offset == view.frame->events[2].observation_index);
    CHECK(view.frame->devices.keyboard[4] && view.frame->devices.keyboard[25]);
    CHECK(input_timeline_commit(&timeline));
    free_saved_packet(&pending);
    free_saved_packet(&active);
    input_timeline_free(&timeline);
    CHECK(live_allocations == 0);
}

static void future_policy_failure(void)
{
    s_input_timeline timeline;
    s_input_tick_view view;
    saved_timeline saved;
    unsigned index, failure, live;
    input_timeline_init(&timeline);
    key(&timeline.future.frame, 0, 4, 1, 1);
    CHECK(input_timeline_publish_capture(&timeline));
    CHECK(input_timeline_begin(&timeline, 0, &view));
    for(index = 0; index < PLAYER_INPUT_INITIAL_CAPACITY; ++index)
        key(&timeline.future.frame, 0, (int)index + 20, 1, index);
    saved = save_timeline(&timeline);
    live = live_allocations;
    for(failure = 1; failure <= 2; ++failure)
    {
        fail_call = allocation_calls + failure;
        CHECK(!input_timeline_cancel_future_native(&timeline, 0, INPUT_NATIVE_SOURCE_KEYBOARD));
        CHECK(live_allocations == live);
        check_timeline_unchanged(&timeline, &saved);
    }
    fail_call = 0;
    CHECK(!input_timeline_cancel_future_native(&timeline, -1, INPUT_NATIVE_SOURCE_KEYBOARD));
    CHECK(!input_timeline_cancel_future_native(&timeline, 0, UINT32_C(0x80000000)));
    CHECK(input_timeline_cancel_future_native(&timeline, 0, 0));
    check_timeline_unchanged(&timeline, &saved);
    CHECK(input_timeline_cancel_future_native(&timeline, 0, INPUT_NATIVE_SOURCE_KEYBOARD));
    CHECK(timeline.future.frame.event_count == PLAYER_INPUT_INITIAL_CAPACITY);
    CHECK(timeline.future.frame.observation_count == PLAYER_INPUT_INITIAL_CAPACITY + 1);
    CHECK(timeline.future.fence_count == 1 && timeline.future.fences[0].preserve_baseline);
    check_packet_unchanged(&timeline.pending, &saved.pending);
    check_packet_unchanged(&timeline.active, &saved.active);
    free_saved_timeline(&saved);
    input_timeline_free(&timeline);
    CHECK(live_allocations == 0);
}

static void invalid_and_overflow(void)
{
    s_input_timeline timeline;
    s_input_tick_view view = {0}, invalid;
    s_input_tick_fence fences[2] = {{0, 0, INPUT_NATIVE_SOURCE_KEYBOARD, 0}, {0, 1, INPUT_NATIVE_SOURCE_TOUCH, 0}};
    s_input_frame frame = {0}, malformed = {0};
    s_input_device_state baseline = {0};
    saved_timeline saved;
    size_t offset = 999;
    CHECK(!input_tick_view_valid(NULL));
    CHECK(!input_tick_view_valid(&view));
    view.frame = &frame;
    view.fences = fences;
    view.fence_count = 2;
    CHECK(input_tick_view_valid(&view));
    invalid = view;
    invalid.fences = NULL;
    CHECK(!input_tick_view_valid(&invalid));
    invalid = view;
    invalid.fence_count = SIZE_MAX;
    CHECK(!input_tick_view_valid(&invalid));
    fences[0].observation_offset = 1;
    CHECK(!input_tick_view_valid(&view));
    fences[0].observation_offset = 0;
    fences[0].player_index = -1;
    CHECK(!input_tick_view_valid(&view));
    fences[0].player_index = 0;
    fences[0].preserve_baseline = 2;
    CHECK(!input_tick_view_valid(&view));
    fences[0].preserve_baseline = 1;
    CHECK(input_tick_view_valid(&view));
    fences[0].native_sources = UINT32_C(0x80000000);
    CHECK(!input_tick_view_valid(&view));
    malformed.event_count = SIZE_MAX;
    CHECK(!input_frame_concat(&frame, &malformed, &offset) && offset == 999);
    CHECK(!input_frame_concat(NULL, &frame, &offset));
    CHECK(!input_frame_concat(&frame, NULL, &offset));

    input_timeline_init(&timeline);
    saved = save_timeline(&timeline);
    CHECK(!input_timeline_cancel_native(&timeline, -1, INPUT_NATIVE_SOURCE_ALL));
    CHECK(!input_timeline_cancel_native(&timeline, 0, UINT32_C(0x80000000)));
    CHECK(!input_timeline_cancel_device(&timeline, 0, (e_input_device)(INPUT_DEVICE_CONTROLLER + 1), 0));
    CHECK(!input_timeline_cancel_device(&timeline, 0, INPUT_DEVICE_CONTROLLER, -2));
    CHECK(!input_timeline_cancel_device(&timeline, 0, INPUT_DEVICE_CONTROLLER, PLAYER_INPUT_CONTROLLER_COUNT));
    CHECK(input_timeline_cancel_native(&timeline, 0, 0));
    CHECK(!input_timeline_begin(&timeline, 0, NULL));
    CHECK(!input_timeline_change_context(&timeline, NULL));
    baseline.focused = 2;
    CHECK(!input_timeline_change_context(&timeline, &baseline));
    check_timeline_unchanged(&timeline, &saved);
    free_saved_timeline(&saved);
    timeline.next_tick_id = UINT64_MAX;
    invalid = view;
    CHECK(!input_timeline_begin(&timeline, 0, &view));
    CHECK(!memcmp(&view, &invalid, sizeof(view)));
    timeline.next_tick_id = UINT64_MAX - 1;
    CHECK(input_timeline_begin(&timeline, 5, &view));
    CHECK(input_timeline_commit(&timeline) && timeline.next_tick_id == UINT64_MAX);
    CHECK(!input_timeline_begin(&timeline, 6, &view));
    timeline.context_id = UINT64_MAX;
    baseline.focused = 1;
    saved = save_timeline(&timeline);
    CHECK(!input_timeline_change_context(&timeline, &baseline));
    check_timeline_unchanged(&timeline, &saved);
    free_saved_timeline(&saved);
    input_timeline_free(&timeline);
    input_timeline_init(NULL);
    input_timeline_free(NULL);
    CHECK(!input_timeline_publish_capture(NULL));
    CHECK(!input_timeline_begin(NULL, 0, &view));
    CHECK(!input_timeline_commit(NULL) && !input_timeline_abort(NULL));
    CHECK(!input_timeline_change_context(NULL, &baseline));
    CHECK(!input_timeline_cancel_native(NULL, 0, INPUT_NATIVE_SOURCE_ALL));
    CHECK(!input_timeline_cancel_future_native(NULL, 0, INPUT_NATIVE_SOURCE_ALL));
    CHECK(!input_timeline_publish_capture(&timeline));
    CHECK(live_allocations == 0);
}

int main(void)
{
    concat_contract();
    concat_failure_and_moving_alias();
    capture_and_continuation();
    fences_and_shared_sources();
    context_and_abort();
    publication_failure();
    cancellation_failure();
    abort_failure();
    future_policy_fence();
    future_policy_failure();
    invalid_and_overflow();
    printf("Input timeline tests passed: %u checks.\n", checks);
    return 0;
}
