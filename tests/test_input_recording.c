/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Verify owned source history and independent replay without SDL or a world
 * checkpoint. Moving/failing allocations exercise capture-before-effects;
 * completion, retirement, clocks and EOF remain explicit lifecycle decisions.
 */
#include "input_recording.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct fixture_allocation
{
    void *pointer;
    size_t size;
} fixture_allocation;

static fixture_allocation allocations[1024];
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
#include "../engine/source/input_recording.c"
#undef free
#undef realloc

typedef struct saved_packet
{
    s_input_tick_packet metadata;
    void *events, *observations, *fences;
} saved_packet;

typedef struct saved_recording
{
    s_input_recording metadata;
    void *records, *players;
    saved_packet *packets;
    saved_packet staged;
} saved_recording;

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

static saved_recording save_recording(const s_input_recording *recording)
{
    size_t index;
    saved_recording saved;
    saved.metadata = *recording;
    saved.records = save_bytes(recording->records,
        recording->record_capacity * sizeof(*recording->records));
    saved.players = save_bytes(recording->descriptor.players,
        recording->descriptor.player_count * sizeof(*recording->descriptor.players));
    saved.packets = recording->record_count ? malloc(recording->record_count * sizeof(*saved.packets)) : NULL;
    assert(!recording->record_count || saved.packets);
    for(index = 0; index < recording->record_count; ++index)
        saved.packets[index] = save_packet(&recording->records[index].packet);
    saved.staged = save_packet(&recording->staged.packet);
    return saved;
}

static void check_recording_unchanged(const s_input_recording *recording, const saved_recording *saved)
{
    size_t index;
    CHECK(!memcmp(recording, &saved->metadata, sizeof(*recording)));
    if(recording->record_capacity)
        CHECK(!memcmp(recording->records, saved->records,
            recording->record_capacity * sizeof(*recording->records)));
    if(recording->descriptor.player_count)
        CHECK(!memcmp(recording->descriptor.players, saved->players,
            recording->descriptor.player_count * sizeof(*recording->descriptor.players)));
    for(index = 0; index < recording->record_count; ++index)
        check_packet_unchanged(&recording->records[index].packet, &saved->packets[index]);
    check_packet_unchanged(&recording->staged.packet, &saved->staged);
}

static void free_saved_recording(saved_recording *saved)
{
    size_t index;
    free(saved->records);
    free(saved->players);
    for(index = 0; index < saved->metadata.record_count; ++index)
        free_saved_packet(&saved->packets[index]);
    free(saved->packets);
    free_saved_packet(&saved->staged);
}

static void descriptor(s_input_recording_descriptor *start)
{
    size_t player;
    int action;
    input_recording_descriptor_init(start);
    CHECK(input_recording_descriptor_resize(start, 3));
    start->baseline.focused = 1;
    start->baseline.controllers_enabled = 1;
    start->baseline.keyboard[9] = start->baseline.keyboard_suppressed[9] = 1;
    start->baseline.controllers[2] = UINT64_C(1) << 63;
    start->baseline.touch = UINT64_C(1) << 61;
    start->baseline.ticks = UINT32_MAX;
    start->first_tick_id = 42;
    start->context_id = 17;
    start->world_time = 200;
    start->keyboard_owner = 1;
    start->mouse_owner = 2;
    start->relative_mouse_supported = 1;
    for(action = 0; action < INPUT_RECORDING_BINDING_COUNT; ++action)
        start->default_settings[action] = action + 20;
    for(player = 0; player < start->player_count; ++player)
    {
        start->players[player].processing = INPUT_PROCESS_ALL;
        start->players[player].text_enabled = player == 1;
        start->players[player].mouse_relative = player == 2;
        start->players[player].cursor_visible = player != 2;
        for(action = 0; action < INPUT_RECORDING_BINDING_COUNT; ++action)
            start->players[player].settings[action] = (int)player * 100 + action;
    }
    CHECK(input_recording_descriptor_valid(start));
}

static size_t append_source(s_input_frame *frame, s_input_observation *source, int player)
{
    size_t index = SIZE_MAX;
    CHECK(input_frame_append_observation(frame, source, &index));
    if(player >= 0)
        CHECK(input_frame_append_linked(frame, player, &frame->observations[index].data.event, index));
    return index;
}

static void source_packet(s_input_tick_packet *packet)
{
    s_input_observation source = {0};
    size_t key;
    memset(packet, 0, sizeof(*packet));
    packet->frame.devices.focused = 1;
    packet->frame.devices.controllers_enabled = 1;
    packet->frame.devices.ticks = UINT64_C(1) << 40;
    packet->frame.devices.keyboard[4] = 1;
    packet->frame.devices.keyboard_suppressed[4] = 1;
    packet->frame.devices.controllers[2] = UINT64_C(1) << 63;
    packet->frame.devices.touch = UINT64_C(1) << 60;
    packet->frame.devices.focus_regained = 1;
    source.type = INPUT_OBSERVATION_EVENT;
    source.focused = 1;
    source.host_suppressed = 1;
    source.ticks = UINT32_MAX;
    source.data.event.type = INPUT_EVENT_KEY_PRESS;
    source.data.event.code = 4;
    source.data.event.keycode = 65;
    source.data.event.modifiers = 0x300;
    key = append_source(&packet->frame, &source, 0);
    CHECK(input_frame_append_linked(&packet->frame, 1,
        &packet->frame.observations[key].data.event, key));
    memset(&source, 0, sizeof(source));
    source.type = INPUT_OBSERVATION_EVENT;
    source.focused = 1;
    source.ticks = 0;
    source.data.event.type = INPUT_EVENT_TEXT_EDITING;
    source.data.event.value = 1;
    source.data.event.length = 2;
    memcpy(source.data.event.text, "caf\xc3\xa9", 6);
    append_source(&packet->frame, &source, 1);
    memset(&source, 0, sizeof(source));
    source.type = INPUT_OBSERVATION_SNAPSHOT;
    source.focused = 1;
    source.ticks = 4;
    source.data.snapshot = packet->frame.devices;
    source.data.snapshot.keyboard[4] = 0;
    source.data.snapshot.keyboard_suppressed[4] = 0;
    source.data.snapshot.focus_regained = 0;
    append_source(&packet->frame, &source, -1);
    memset(&source, 0, sizeof(source));
    source.type = INPUT_OBSERVATION_EVENT;
    source.focused = 1;
    source.ticks = 3;
    source.data.event.type = INPUT_EVENT_MOUSE_MOVE;
    source.data.event.x = 12.75;
    source.data.event.y = -0.0;
    source.data.event.dx = -3.25;
    source.data.event.dy = 9999.5;
    source.data.event.inside = 0;
    append_source(&packet->frame, &source, 2);
    memset(&source, 0, sizeof(source));
    source.type = INPUT_OBSERVATION_EVENT;
    source.focused = 1;
    source.ticks = 9;
    source.data.event.type = INPUT_EVENT_CONTROLLER_PRESS;
    source.data.event.device_index = 2;
    source.data.event.code = 63;
    append_source(&packet->frame, &source, 0);
    memset(&source, 0, sizeof(source));
    source.type = INPUT_OBSERVATION_TOUCH;
    source.focused = 1;
    source.ticks = 9;
    source.data.touch = UINT64_C(1) << 60;
    append_source(&packet->frame, &source, -1);
    source.type = INPUT_OBSERVATION_FOCUS;
    source.focused = 0;
    append_source(&packet->frame, &source, -1);
    source.focused = 1;
    append_source(&packet->frame, &source, -1);
    memset(&source, 0, sizeof(source));
    source.type = INPUT_OBSERVATION_SNAPSHOT;
    source.focused = 1;
    source.ticks = packet->frame.devices.ticks;
    source.data.snapshot = packet->frame.devices;
    append_source(&packet->frame, &source, -1);
    packet->fences = fixture_realloc(NULL, 3 * sizeof(*packet->fences));
    assert(packet->fences);
    packet->fence_count = packet->fence_capacity = 3;
    memset(packet->fences, 0, 3 * sizeof(*packet->fences));
    packet->fences[0].native_sources = INPUT_NATIVE_SOURCE_KEYBOARD;
    packet->fences[1].observation_offset = 3;
    packet->fences[1].player_index = 1;
    packet->fences[1].native_sources = INPUT_NATIVE_SOURCE_ALL;
    packet->fences[1].preserve_baseline = 1;
    packet->fences[2].observation_offset = packet->frame.observation_count;
    packet->fences[2].player_index = 2;
    packet->fences[2].native_sources = INPUT_NATIVE_SOURCE_TOUCH;
}

static s_input_tick_view packet_view(const s_input_tick_packet *packet,
    uint64_t tick_id, uint64_t context_id, uint64_t time)
{
    s_input_tick_view view;
    view.tick_id = tick_id;
    view.context_id = context_id;
    view.world_time = time;
    view.frame = &packet->frame;
    view.fences = packet->fences;
    view.fence_count = packet->fence_count;
    return view;
}

static void check_same_packet(const s_input_tick_packet *first, const s_input_tick_packet *second)
{
    CHECK(!memcmp(&first->frame.devices, &second->frame.devices, sizeof(first->frame.devices)));
    CHECK(first->frame.event_count == second->frame.event_count);
    CHECK(first->frame.observation_count == second->frame.observation_count);
    CHECK(first->fence_count == second->fence_count);
    if(first->frame.event_count)
        CHECK(!memcmp(first->frame.events, second->frame.events,
            first->frame.event_count * sizeof(*first->frame.events)));
    if(first->frame.observation_count)
        CHECK(!memcmp(first->frame.observations, second->frame.observations,
            first->frame.observation_count * sizeof(*first->frame.observations)));
    if(first->fence_count)
        CHECK(!memcmp(first->fences, second->fences, first->fence_count * sizeof(*first->fences)));
}

static void descriptor_lifecycle(void)
{
    s_input_recording_descriptor first, copied, saved;
    s_input_recording_player_config players[3];
    unsigned before;
    descriptor(&first);
    input_recording_descriptor_init(&copied);
    CHECK(copied.keyboard_owner == -1 && copied.mouse_owner == -1);
    CHECK(!input_recording_descriptor_valid(&copied));
    CHECK(input_recording_descriptor_copy(&copied, &first));
    CHECK(copied.players != first.players);
    CHECK(!memcmp(copied.players, first.players, sizeof(players)));
    CHECK(!memcmp(copied.default_settings, first.default_settings, sizeof(first.default_settings)));
    CHECK(!memcmp(&copied.baseline, &first.baseline, sizeof(first.baseline)));
    first.players[0].settings[63] = -900;
    CHECK(copied.players[0].settings[63] == 63);
    saved = copied;
    memcpy(players, copied.players, sizeof(players));
    before = live_allocations;
    fail_call = allocation_calls + 1;
    CHECK(!input_recording_descriptor_copy(&copied, &first));
    fail_call = 0;
    CHECK(live_allocations == before);
    CHECK(!memcmp(&copied, &saved, sizeof(copied)));
    CHECK(!memcmp(copied.players, players, sizeof(players)));
    fail_call = allocation_calls + 1;
    CHECK(!input_recording_descriptor_resize(&copied, 5));
    fail_call = 0;
    CHECK(!memcmp(&copied, &saved, sizeof(copied)));
    CHECK(!memcmp(copied.players, players, sizeof(players)));
    CHECK(input_recording_descriptor_copy(&copied, &copied));
    CHECK(input_recording_descriptor_resize(&copied, 5));
    CHECK(!memcmp(copied.players, players, sizeof(players)));
    CHECK(copied.players[4].processing == 0 && copied.players[4].settings[63] == 0);
    CHECK(input_recording_descriptor_resize(&copied, 3));
    CHECK(!memcmp(copied.players, players, sizeof(players)));
    CHECK(!input_recording_descriptor_resize(&copied, SIZE_MAX));
    copied.keyboard_owner = 3;
    CHECK(!input_recording_descriptor_valid(&copied));
    copied.keyboard_owner = -2;
    CHECK(!input_recording_descriptor_valid(&copied));
    copied.keyboard_owner = 1;
    copied.players[1].processing = UINT32_MAX;
    CHECK(!input_recording_descriptor_valid(&copied));
    copied.players[1].processing = INPUT_PROCESS_ALL;
    copied.players[2].mouse_relative = 2;
    CHECK(!input_recording_descriptor_valid(&copied));
    copied.players[2].mouse_relative = 1;
    copied.baseline.focus_regained = 1;
    CHECK(!input_recording_descriptor_valid(&copied));
    copied.baseline.focus_regained = 0;
    copied.relative_mouse_supported = -1;
    CHECK(!input_recording_descriptor_valid(&copied));
    copied.relative_mouse_supported = 0;
    CHECK(!input_recording_descriptor_valid(&copied));
    copied.players[2].mouse_relative = 0;
    CHECK(input_recording_descriptor_valid(&copied));
    copied.relative_mouse_supported = 1;
    CHECK(input_recording_descriptor_valid(&copied));
    input_recording_descriptor_free(&first);
    input_recording_descriptor_free(&copied);
    input_recording_descriptor_free(&copied);
}

static void ownership_and_independent_cursors(void)
{
    s_input_recording_descriptor start;
    s_input_recording recording;
    s_input_tick_packet source, held = {0};
    s_input_tick_view view, delivered, unchanged;
    s_input_replay first, second, failed;
    saved_packet saved;
    unsigned before;
    descriptor(&start);
    input_recording_init(&recording);
    input_replay_init(&first);
    input_replay_init(&second);
    input_replay_init(&failed);
    CHECK(input_recording_start(&recording, &start));
    CHECK(recording.descriptor.players != start.players);
    start.players[1].processing = 0;
    CHECK(recording.descriptor.players[1].processing == INPUT_PROCESS_ALL);
    source_packet(&source);
    saved = save_packet(&source);
    view = packet_view(&source, 42, 17, 0);
    CHECK(input_recording_capture(&recording, &view));
    CHECK(recording.staged_valid && recording.record_count == 0);
    CHECK(!input_replay_start(&first, &recording));
    CHECK(recording.staged.packet.frame.events != source.frame.events);
    CHECK(recording.staged.packet.frame.observations != source.frame.observations);
    CHECK(recording.staged.packet.fences != source.fences);
    check_same_packet(&recording.staged.packet, &source);
    check_packet_unchanged(&source, &saved);
    free_saved_packet(&saved);
    source.frame.events[2].event.text[0] = 'X';
    source.frame.observations[1].data.event.text[0] = 'X';
    source.fences[1].preserve_baseline = 0;
    held.frame.devices = source.frame.devices;
    held.frame.devices.focus_regained = 0;
    recording_packet_free(&source);
    CHECK(recording.staged.packet.frame.events[2].event.text[0] == 'c');
    CHECK(recording.staged.packet.frame.observations[1].data.event.text[0] == 'c');
    CHECK(recording.staged.packet.fences[1].preserve_baseline == 1);
    before = allocation_calls;
    fail_call = allocation_calls + 1;
    CHECK(input_recording_complete(&recording, INPUT_TICK_ADVANCED, 655));
    fail_call = 0;
    CHECK(allocation_calls == before && recording.record_count == 1);
    view = packet_view(&held, 43, 17, 19);
    CHECK(input_recording_capture(&recording, &view));
    CHECK(input_recording_complete(&recording, INPUT_TICK_ADVANCED, 2));
    view.tick_id = 44;
    view.world_time = 800;
    CHECK(input_recording_capture(&recording, &view));
    CHECK(input_recording_complete(&recording, INPUT_TICK_CONTEXT_RETIRED, 0));
    CHECK(recording.state == INPUT_RECORDING_STOPPED && recording.record_count == 3);
    CHECK(!input_recording_capture(&recording, &view));
    CHECK(input_recording_stop(&recording) && input_recording_stop(&recording));
    CHECK(input_replay_start(&first, &recording));
    CHECK(input_replay_start(&second, &recording));
    CHECK(input_replay_start(&failed, &recording));
    memset(&delivered, 0xc3, sizeof(delivered));
    unchanged = delivered;
    CHECK(input_replay_begin(&failed, 200, &delivered) == INPUT_REPLAY_ERROR);
    CHECK(!memcmp(&delivered, &unchanged, sizeof(delivered)));
    CHECK(failed.state == INPUT_REPLAY_FAILED && failed.index == 0);
    CHECK(input_replay_peek(&first) == INPUT_REPLAY_READY);
    CHECK(input_replay_begin(&first, 0, &delivered) == INPUT_REPLAY_READY);
    CHECK(delivered.tick_id == 42 && delivered.context_id == 17 && delivered.world_time == 0);
    CHECK(delivered.frame == &recording.records[0].packet.frame);
    CHECK(delivered.fences[1].preserve_baseline == 1);
    CHECK(delivered.frame->observations[0].ticks == UINT32_MAX);
    CHECK(delivered.frame->observations[1].ticks == 0);
    CHECK(delivered.frame->observations[3].ticks == 3);
    CHECK(delivered.frame->devices.ticks == (UINT64_C(1) << 40));
    CHECK(!input_replay_start(&first, &recording));
    CHECK(input_replay_begin(&first, 0, &delivered) == INPUT_REPLAY_ERROR);
    CHECK(input_replay_abort(&first) && first.index == 0);
    CHECK(input_replay_begin(&first, 0, &delivered) == INPUT_REPLAY_READY);
    CHECK(input_replay_complete(&first, INPUT_TICK_ADVANCED, 655));
    CHECK(first.index == 1 && second.index == 0);
    CHECK(input_replay_begin(&second, 0, &delivered) == INPUT_REPLAY_READY);
    CHECK(!input_replay_complete(&second, INPUT_TICK_ADVANCED, 656));
    CHECK(second.state == INPUT_REPLAY_FAILED && second.index == 0);
    CHECK(input_replay_begin(&first, 19, &delivered) == INPUT_REPLAY_READY);
    CHECK(delivered.tick_id == 43 && !delivered.frame->observation_count);
    CHECK(!delivered.frame->devices.focus_regained && delivered.frame->devices.keyboard[4]);
    CHECK(input_replay_complete(&first, INPUT_TICK_ADVANCED, 2));
    CHECK(input_replay_begin(&first, 800, &delivered) == INPUT_REPLAY_READY);
    CHECK(input_replay_complete(&first, INPUT_TICK_CONTEXT_RETIRED, 0));
    CHECK(first.index == 3 && first.state == INPUT_REPLAY_EXHAUSTED);
    unchanged = delivered;
    CHECK(input_replay_peek(&first) == INPUT_REPLAY_EOF);
    CHECK(input_replay_begin(&first, UINT64_MAX, &delivered) == INPUT_REPLAY_EOF);
    CHECK(!memcmp(&delivered, &unchanged, sizeof(delivered)));
    CHECK(input_replay_abort(&first));
    input_replay_stop(&first);
    input_replay_stop(&first);
    CHECK(input_replay_peek(&first) == INPUT_REPLAY_ERROR);
    input_replay_stop(&second);
    input_replay_stop(&failed);
    input_recording_descriptor_free(&start);
    input_recording_free(&recording);
    input_recording_free(&recording);
}

static void stop_abort_and_failure(void)
{
    s_input_recording_descriptor start;
    s_input_recording recording;
    s_input_tick_packet held = {0};
    s_input_tick_view view, untouched = {0};
    s_input_replay replay;
    unsigned before;
    descriptor(&start);
    input_recording_init(&recording);
    input_replay_init(&replay);
    CHECK(input_recording_stop(&recording));
    CHECK(!input_replay_start(&replay, &recording));
    CHECK(input_recording_start(&recording, &start));
    CHECK(input_recording_stop(&recording));
    CHECK(input_replay_start(&replay, &recording));
    CHECK(input_replay_peek(&replay) == INPUT_REPLAY_EOF);
    CHECK(input_replay_begin(&replay, start.world_time, &untouched) == INPUT_REPLAY_EOF);
    CHECK(!untouched.frame && !untouched.tick_id);
    input_replay_stop(&replay);
    CHECK(input_recording_start(&recording, &start));
    held.frame.devices = start.baseline;
    view = packet_view(&held, 42, 17, 30);
    CHECK(input_recording_capture(&recording, &view));
    CHECK(input_recording_stop(&recording));
    CHECK(input_recording_stop(&recording));
    CHECK(recording.state == INPUT_RECORDING_ACTIVE && recording.stop_requested);
    CHECK(!input_recording_start(&recording, &start));
    CHECK(!input_replay_start(&replay, &recording));
    CHECK(!input_recording_capture(&recording, &view));
    before = allocation_calls;
    CHECK(input_recording_complete(&recording, INPUT_TICK_ADVANCED, 31));
    CHECK(allocation_calls == before);
    CHECK(recording.state == INPUT_RECORDING_STOPPED && recording.record_count == 1);
    CHECK(input_replay_start(&replay, &recording));
    CHECK(input_replay_begin(&replay, 30, &untouched) == INPUT_REPLAY_READY);
    CHECK(!input_replay_complete(&replay, INPUT_TICK_CONTEXT_RETIRED, 31));
    CHECK(replay.state == INPUT_REPLAY_FAILED && replay.index == 0);
    input_replay_stop(&replay);
    CHECK(input_recording_start(&recording, &start));
    CHECK(input_recording_capture(&recording, &view));
    CHECK(input_recording_stop(&recording));
    CHECK(input_recording_abort(&recording));
    CHECK(recording.state == INPUT_RECORDING_STOPPED && !recording.record_count);
    CHECK(input_recording_abort(&recording));
    CHECK(input_replay_start(&replay, &recording));
    CHECK(input_replay_peek(&replay) == INPUT_REPLAY_EOF);
    input_replay_stop(&replay);
    CHECK(input_recording_start(&recording, &start));
    CHECK(input_recording_capture(&recording, &view));
    CHECK(input_recording_abort(&recording));
    CHECK(!recording.record_count && !recording.staged_valid && recording.state == INPUT_RECORDING_ACTIVE);
    CHECK(input_recording_capture(&recording, &view));
    CHECK(input_recording_complete(&recording, INPUT_TICK_ADVANCED, 31));
    view.tick_id = 43;
    CHECK(input_recording_capture(&recording, &view));
    CHECK(!input_recording_complete(&recording, (e_input_tick_outcome)77, 31));
    CHECK(recording.state == INPUT_RECORDING_FAILED && recording.record_count == 1);
    CHECK(!recording.staged_valid && !recording.staged.packet.frame.events);
    CHECK(input_recording_stop(&recording));
    CHECK(!input_replay_start(&replay, &recording));
    CHECK(!input_recording_abort(&recording));
    CHECK(input_recording_start(&recording, &start));
    view.tick_id = 42;
    CHECK(input_recording_capture(&recording, &view));
    input_recording_fail(&recording);
    input_recording_fail(&recording);
    CHECK(recording.state == INPUT_RECORDING_FAILED && !recording.staged_valid);
    CHECK(!input_replay_start(&replay, &recording));
    input_recording_free(&recording);
    input_recording_descriptor_free(&start);
}

static void allocation_transactions_and_growth(void)
{
    s_input_recording_descriptor start;
    s_input_recording recording;
    s_input_tick_packet source;
    s_input_tick_view view;
    s_input_replay replay;
    saved_recording saved;
    saved_packet source_saved;
    size_t index;
    unsigned failure, before, calls;
    descriptor(&start);
    input_recording_init(&recording);
    input_replay_init(&replay);
    saved = save_recording(&recording);
    fail_call = allocation_calls + 1;
    CHECK(!input_recording_start(&recording, &start));
    fail_call = 0;
    check_recording_unchanged(&recording, &saved);
    free_saved_recording(&saved);
    CHECK(input_recording_start(&recording, &start));
    source_packet(&source);
    source_saved = save_packet(&source);
    view = packet_view(&source, 42, 17, 4);
    for(failure = 1; failure <= 4; ++failure)
    {
        saved = save_recording(&recording);
        before = live_allocations;
        fail_call = allocation_calls + failure;
        CHECK(!input_recording_capture(&recording, &view));
        fail_call = 0;
        CHECK(live_allocations == before);
        check_recording_unchanged(&recording, &saved);
        check_packet_unchanged(&source, &source_saved);
        free_saved_recording(&saved);
    }
    CHECK(input_recording_capture(&recording, &view));
    CHECK(input_recording_complete(&recording, INPUT_TICK_ADVANCED, 5));
    for(index = 1; index < 8; ++index)
    {
        view.tick_id = 42 + index;
        CHECK(input_recording_capture(&recording, &view));
        CHECK(input_recording_complete(&recording, INPUT_TICK_ADVANCED, 5));
    }
    CHECK(recording.record_count == 8 && recording.record_capacity == 8);
    /* This source aliases the vector which the last successful allocation
     * moves. Its packet must be owned before the vector can move. */
    view = packet_view(&recording.records[0].packet, 50, 17, 1);
    for(failure = 1; failure <= 4; ++failure)
    {
        saved = save_recording(&recording);
        before = live_allocations;
        fail_call = allocation_calls + failure;
        CHECK(!input_recording_capture(&recording, &view));
        fail_call = 0;
        CHECK(live_allocations == before);
        check_recording_unchanged(&recording, &saved);
        free_saved_recording(&saved);
    }
    CHECK(input_recording_capture(&recording, &view));
    check_same_packet(&recording.staged.packet, &recording.records[0].packet);
    CHECK(input_recording_complete(&recording, INPUT_TICK_ADVANCED, 5));
    view = packet_view(&source, 51, 17, 4);
    for(index = 9; index < 33; ++index)
    {
        view.tick_id = 42 + index;
        CHECK(input_recording_capture(&recording, &view));
        calls = allocation_calls;
        fail_call = calls + 1;
        CHECK(input_recording_complete(&recording, INPUT_TICK_ADVANCED, index));
        fail_call = 0;
        CHECK(allocation_calls == calls);
    }
    CHECK(recording.record_count == 33 && recording.record_capacity >= 33);
    CHECK(input_recording_stop(&recording));
    saved = save_recording(&recording);
    before = live_allocations;
    fail_call = allocation_calls + 1;
    CHECK(!input_recording_start(&recording, &start));
    fail_call = 0;
    CHECK(live_allocations == before);
    check_recording_unchanged(&recording, &saved);
    free_saved_recording(&saved);
    CHECK(input_replay_start(&replay, &recording));
    for(index = 0; index < recording.record_count; ++index)
    {
        CHECK(input_replay_begin(&replay, recording.records[index].world_time, &view) == INPUT_REPLAY_READY);
        CHECK(view.tick_id == 42 + index && view.context_id == 17);
        check_same_packet(&recording.records[index].packet, &source);
        CHECK(input_replay_complete(&replay, INPUT_TICK_ADVANCED,
            recording.records[index].completion.world_time));
    }
    CHECK(input_replay_peek(&replay) == INPUT_REPLAY_EOF);
    input_replay_stop(&replay);
    check_packet_unchanged(&source, &source_saved);
    free_saved_packet(&source_saved);
    recording_packet_free(&source);
    input_recording_free(&recording);
    input_recording_descriptor_free(&start);
}

static void invalid_source_and_history(void)
{
    s_input_recording_descriptor start;
    s_input_recording recording;
    s_input_tick_packet source;
    s_input_tick_view view, output;
    s_input_frame_event route;
    s_input_replay replay, saved_cursor;
    saved_recording saved;
    unsigned before;
    uint64_t original;
    descriptor(&start);
    input_recording_init(&recording);
    input_replay_init(&replay);
    CHECK(input_recording_start(&recording, &start));
    source_packet(&source);
    view = packet_view(&source, 42, 17, 4);
    saved = save_recording(&recording);
    before = allocation_calls;
    view.tick_id = 43;
    CHECK(!input_recording_capture(&recording, &view));
    view.tick_id = 42;
    view.context_id = 18;
    CHECK(!input_recording_capture(&recording, &view));
    view.context_id = 17;
    route = source.frame.events[0];
    source.frame.events[0].observation_index = INPUT_FRAME_OBSERVATION_NONE;
    CHECK(!input_recording_capture(&recording, &view));
    source.frame.events[0] = route;
    source.frame.events[0].player_index = 3;
    CHECK(!input_recording_capture(&recording, &view));
    source.frame.events[0] = route;
    source.frame.events[0].event.held_ticks = 10;
    CHECK(!input_recording_capture(&recording, &view));
    source.frame.events[0] = route;
    route = source.frame.events[0];
    source.frame.events[0] = source.frame.events[4];
    source.frame.events[4] = route;
    CHECK(!input_recording_capture(&recording, &view));
    source.frame.events[4] = source.frame.events[0];
    source.frame.events[0] = route;
    source.fences[1].preserve_baseline = 2;
    CHECK(!input_recording_capture(&recording, &view));
    source.fences[1].preserve_baseline = 1;
    source.fences[1].player_index = 3;
    CHECK(!input_recording_capture(&recording, &view));
    source.fences[1].player_index = 1;
    source.fences[1].observation_offset = source.frame.observation_count + 1;
    CHECK(!input_recording_capture(&recording, &view));
    source.fences[1].observation_offset = 3;
    source.frame.devices.controllers_enabled = 2;
    CHECK(!input_recording_capture(&recording, &view));
    source.frame.devices.controllers_enabled = 1;
    CHECK(allocation_calls == before);
    check_recording_unchanged(&recording, &saved);
    free_saved_recording(&saved);
    CHECK(input_recording_capture(&recording, &view));
    CHECK(input_recording_complete(&recording, INPUT_TICK_ADVANCED, 5));
    view.tick_id = 43;
    CHECK(input_recording_capture(&recording, &view));
    CHECK(input_recording_complete(&recording, INPUT_TICK_CONTEXT_RETIRED, 0));
    CHECK(input_replay_start(&replay, &recording));
    saved_cursor = replay;
    recording.records[1].tick_id = 44;
    CHECK(!input_replay_start(&replay, &recording));
    CHECK(!memcmp(&replay, &saved_cursor, sizeof(replay)));
    recording.records[1].tick_id = 43;
    recording.records[1].context_id = 18;
    CHECK(!input_replay_start(&replay, &recording));
    recording.records[1].context_id = 17;
    recording.records[0].completion.outcome = INPUT_TICK_CONTEXT_RETIRED;
    CHECK(!input_replay_start(&replay, &recording));
    recording.records[0].completion.outcome = INPUT_TICK_ADVANCED;
    recording.records[1].completion.outcome = (e_input_tick_outcome)0;
    CHECK(!input_replay_start(&replay, &recording));
    recording.records[1].completion.outcome = INPUT_TICK_CONTEXT_RETIRED;
    recording.records[0].packet.fences[1].preserve_baseline = 2;
    CHECK(!input_replay_start(&replay, &recording));
    recording.records[0].packet.fences[1].preserve_baseline = 1;
    CHECK(input_replay_begin(&replay, 4, &output) == INPUT_REPLAY_READY);
    recording.records[0].tick_id = 41;
    CHECK(!input_replay_complete(&replay, INPUT_TICK_ADVANCED, 5));
    CHECK(replay.state == INPUT_REPLAY_FAILED && replay.index == 0);
    recording.records[0].tick_id = 42;
    input_replay_stop(&replay);
    CHECK(input_replay_start(&replay, &recording));
    original = recording.generation;
    CHECK(input_recording_start(&recording, &start));
    CHECK(input_recording_stop(&recording));
    CHECK(recording.generation == original + 1);
    CHECK(input_replay_peek(&replay) == INPUT_REPLAY_ERROR);
    input_replay_stop(&replay);
    CHECK(input_replay_start(&replay, &recording));
    input_recording_free(&recording);
    CHECK(input_replay_peek(&replay) == INPUT_REPLAY_ERROR);
    input_replay_stop(&replay);
    recording_packet_free(&source);
    input_recording_descriptor_free(&start);
}

static void identity_and_clock_boundaries(void)
{
    s_input_recording_descriptor start;
    s_input_recording recording;
    s_input_tick_packet held = {0};
    s_input_tick_view view, output;
    s_input_replay replay;
    saved_recording saved;
    descriptor(&start);
    input_recording_init(&recording);
    input_replay_init(&replay);
    start.first_tick_id = UINT64_MAX;
    CHECK(!input_recording_start(&recording, &start));
    start.first_tick_id = UINT64_MAX - 1;
    start.context_id = UINT64_MAX;
    start.world_time = UINT64_MAX;
    CHECK(input_recording_start(&recording, &start));
    held.frame.devices = start.baseline;
    view = packet_view(&held, UINT64_MAX - 1, UINT64_MAX, UINT64_MAX);
    CHECK(input_recording_capture(&recording, &view));
    CHECK(input_recording_complete(&recording, INPUT_TICK_ADVANCED, 0));
    saved = save_recording(&recording);
    view.tick_id = UINT64_MAX;
    CHECK(!input_recording_capture(&recording, &view));
    check_recording_unchanged(&recording, &saved);
    free_saved_recording(&saved);
    CHECK(input_recording_stop(&recording));
    CHECK(input_replay_start(&replay, &recording));
    CHECK(input_replay_begin(&replay, UINT64_MAX, &output) == INPUT_REPLAY_READY);
    CHECK(output.tick_id == UINT64_MAX - 1 && output.context_id == UINT64_MAX);
    CHECK(input_replay_complete(&replay, INPUT_TICK_ADVANCED, 0));
    CHECK(input_replay_peek(&replay) == INPUT_REPLAY_EOF);
    input_replay_stop(&replay);
    recording.generation = UINT64_MAX;
    saved = save_recording(&recording);
    CHECK(!input_recording_start(&recording, &start));
    check_recording_unchanged(&recording, &saved);
    free_saved_recording(&saved);
    input_recording_free(&recording);
    input_recording_descriptor_free(&start);
}

int main(void)
{
    descriptor_lifecycle();
    CHECK(live_allocations == 0);
    ownership_and_independent_cursors();
    CHECK(live_allocations == 0);
    stop_abort_and_failure();
    CHECK(live_allocations == 0);
    allocation_transactions_and_growth();
    CHECK(live_allocations == 0);
    invalid_source_and_history();
    CHECK(live_allocations == 0);
    identity_and_clock_boundaries();
    CHECK(live_allocations == 0);
    printf("Input recording tests passed (%u checks).\n", checks);
    return 0;
}
