/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Capture is a transaction before callbacks. Completion only transfers the
 * prepared owned packet, so effects never precede an allocation needed to
 * publish their source. Replay validates identities and both clock boundaries.
 */
#include "input_recording.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static int recording_boolean(int value)
{
    return value == 0 || value == 1;
}

static int recording_devices_valid(const s_input_device_state *devices)
{
    int key;
    if(!recording_boolean(devices->focused)
        || !recording_boolean(devices->focus_regained)
        || !recording_boolean(devices->controllers_enabled)) return 0;
    for(key = 0; key < PLAYER_INPUT_KEY_COUNT; ++key)
        if(!recording_boolean(devices->keyboard[key])
            || !recording_boolean(devices->keyboard_suppressed[key])) return 0;
    return 1;
}

static int recording_descriptor_storage_valid(const s_input_recording_descriptor *descriptor)
{
    return descriptor && descriptor->player_count <= INT_MAX
        && descriptor->player_count <= SIZE_MAX / sizeof(*descriptor->players)
        && ((descriptor->player_count && descriptor->players)
            || (!descriptor->player_count && !descriptor->players));
}

int input_recording_descriptor_valid(const s_input_recording_descriptor *descriptor)
{
    size_t player;
    if(!recording_descriptor_storage_valid(descriptor) || !descriptor->player_count
        || descriptor->first_tick_id == UINT64_MAX
        || !recording_devices_valid(&descriptor->baseline)
        || descriptor->baseline.focus_regained
        || !recording_boolean(descriptor->relative_mouse_supported)
        || descriptor->keyboard_owner < -1 || descriptor->mouse_owner < -1
        || descriptor->keyboard_owner >= (int)descriptor->player_count
        || descriptor->mouse_owner >= (int)descriptor->player_count) return 0;
    for(player = 0; player < descriptor->player_count; ++player)
    {
        const s_input_recording_player_config *config = &descriptor->players[player];
        if((config->processing & ~((uint32_t)INPUT_PROCESS_ALL))
            || !recording_boolean(config->text_enabled)
            || !recording_boolean(config->mouse_relative)
            || !recording_boolean(config->cursor_visible)
            || (config->mouse_relative && !descriptor->relative_mouse_supported)) return 0;
    }
    return 1;
}

void input_recording_descriptor_init(s_input_recording_descriptor *descriptor)
{
    if(!descriptor) return;
    memset(descriptor, 0, sizeof(*descriptor));
    descriptor->keyboard_owner = descriptor->mouse_owner = -1;
}

void input_recording_descriptor_free(s_input_recording_descriptor *descriptor)
{
    if(!descriptor) return;
    free(descriptor->players);
    input_recording_descriptor_init(descriptor);
}

int input_recording_descriptor_resize(s_input_recording_descriptor *descriptor,
    size_t player_count)
{
    s_input_recording_player_config *players = NULL;
    size_t copied;
    if(!recording_descriptor_storage_valid(descriptor) || player_count > INT_MAX
        || player_count > SIZE_MAX / sizeof(*players)) return 0;
    if(player_count == descriptor->player_count) return 1;
    if(player_count)
    {
        players = (realloc)(NULL, player_count * sizeof(*players));
        if(!players) return 0;
        memset(players, 0, player_count * sizeof(*players));
        copied = player_count < descriptor->player_count ? player_count : descriptor->player_count;
        if(copied) memcpy(players, descriptor->players, copied * sizeof(*players));
    }
    free(descriptor->players);
    descriptor->players = players;
    descriptor->player_count = player_count;
    return 1;
}

int input_recording_descriptor_copy(s_input_recording_descriptor *destination,
    const s_input_recording_descriptor *source)
{
    s_input_recording_descriptor copy;
    if(!recording_descriptor_storage_valid(destination)
        || !input_recording_descriptor_valid(source)) return 0;
    if(destination == source) return 1;
    copy = *source;
    copy.players = (realloc)(NULL, source->player_count * sizeof(*source->players));
    if(!copy.players) return 0;
    memcpy(copy.players, source->players, source->player_count * sizeof(*source->players));
    free(destination->players);
    *destination = copy;
    return 1;
}

static void recording_packet_free(s_input_tick_packet *packet)
{
    input_frame_free(&packet->frame);
    free(packet->fences);
    memset(packet, 0, sizeof(*packet));
}

static void recording_tick_view(const s_input_recorded_tick *record,
    s_input_tick_view *view)
{
    view->tick_id = record->tick_id;
    view->context_id = record->context_id;
    view->world_time = record->world_time;
    view->frame = &record->packet.frame;
    view->fences = record->packet.fences;
    view->fence_count = record->packet.fence_count;
}

/* Live tick packets use linked routes. Keeping that narrower contract means
 * cancellation positions never have to guess where an unlinked event belongs.
 * Only the backend knows the platform's player limit; the descriptor supplies
 * this segment's bound without introducing another core player-count constant. */
static int recording_view_valid(const s_input_recording_descriptor *descriptor,
    const s_input_tick_view *view)
{
    size_t index, player;
    if(!input_tick_view_valid(view) || view->tick_id == UINT64_MAX
        || !recording_devices_valid(&view->frame->devices)) return 0;
    for(index = 0; index < view->frame->observation_count; ++index)
    {
        const s_input_observation *observation = &view->frame->observations[index];
        if(observation->type == INPUT_OBSERVATION_SNAPSHOT
            && !recording_devices_valid(&observation->data.snapshot)) return 0;
    }
    for(index = 0; index < view->frame->event_count; ++index)
    {
        const s_input_frame_event *route = &view->frame->events[index];
        if((size_t)route->player_index >= descriptor->player_count
            || route->observation_index == INPUT_FRAME_OBSERVATION_NONE) return 0;
    }
    for(index = 0; index < view->fence_count; ++index)
        if((size_t)view->fences[index].player_index >= descriptor->player_count) return 0;
    for(player = 0; player < descriptor->player_count; ++player)
    {
        size_t previous = 0;
        for(index = 0; index < view->frame->event_count; ++index)
        {
            const s_input_frame_event *route = &view->frame->events[index];
            if((size_t)route->player_index != player) continue;
            if(route->observation_index < previous) return 0;
            previous = route->observation_index;
        }
    }
    return 1;
}

static int recording_storage_valid(const s_input_recording *recording)
{
    return recording && recording->initialized
        && recording->state >= INPUT_RECORDING_EMPTY
        && recording->state <= INPUT_RECORDING_FAILED
        && recording_boolean(recording->staged_valid)
        && recording_boolean(recording->stop_requested)
        && recording->record_count <= recording->record_capacity
        && recording->record_capacity <= SIZE_MAX / sizeof(*recording->records)
        && ((recording->record_capacity && recording->records)
            || (!recording->record_capacity && !recording->records));
}

static void recording_clear(s_input_recording *recording)
{
    size_t index;
    for(index = 0; index < recording->record_count; ++index)
        recording_packet_free(&recording->records[index].packet);
    free(recording->records);
    recording->records = NULL;
    recording->record_count = recording->record_capacity = 0;
    recording_packet_free(&recording->staged.packet);
    memset(&recording->staged, 0, sizeof(recording->staged));
    recording->staged_valid = recording->stop_requested = 0;
    input_recording_descriptor_free(&recording->descriptor);
}

void input_recording_init(s_input_recording *recording)
{
    if(!recording) return;
    memset(recording, 0, sizeof(*recording));
    input_recording_descriptor_init(&recording->descriptor);
    recording->initialized = 1;
}

void input_recording_free(s_input_recording *recording)
{
    if(!recording) return;
    recording_clear(recording);
    memset(recording, 0, sizeof(*recording));
}

int input_recording_start(s_input_recording *recording,
    const s_input_recording_descriptor *descriptor)
{
    s_input_recording_descriptor copy;
    if(!recording_storage_valid(recording) || recording->state == INPUT_RECORDING_ACTIVE
        || recording->generation == UINT64_MAX) return 0;
    input_recording_descriptor_init(&copy);
    if(!input_recording_descriptor_copy(&copy, descriptor)) return 0;
    recording_clear(recording);
    recording->descriptor = copy;
    ++recording->generation;
    recording->state = INPUT_RECORDING_ACTIVE;
    return 1;
}

int input_recording_capture(s_input_recording *recording,
    const s_input_tick_view *view)
{
    s_input_recorded_tick captured = {0}, *records;
    size_t capacity, maximum = SIZE_MAX / sizeof(*records);
    uint64_t expected;
    if(!recording_storage_valid(recording) || recording->state != INPUT_RECORDING_ACTIVE
        || recording->staged_valid || recording->stop_requested
        || !input_recording_descriptor_valid(&recording->descriptor)
        || !recording_view_valid(&recording->descriptor, view)
        || view->context_id != recording->descriptor.context_id
        || recording->record_count >= UINT64_MAX - recording->descriptor.first_tick_id)
        return 0;
    expected = recording->descriptor.first_tick_id + (uint64_t)recording->record_count;
    if(view->tick_id != expected || recording->record_count == maximum) return 0;
    captured.tick_id = view->tick_id;
    captured.context_id = view->context_id;
    captured.world_time = view->world_time;
    if(!input_frame_copy(&captured.packet.frame, view->frame)) return 0;
    if(view->fence_count)
    {
        captured.packet.fences = (realloc)(NULL, view->fence_count * sizeof(*view->fences));
        if(!captured.packet.fences) goto failed;
        memcpy(captured.packet.fences, view->fences, view->fence_count * sizeof(*view->fences));
        captured.packet.fence_count = captured.packet.fence_capacity = view->fence_count;
    }
    if(recording->record_count == recording->record_capacity)
    {
        capacity = recording->record_capacity;
        if(!capacity) capacity = maximum < 8 ? maximum : 8;
        else capacity = capacity > maximum / 2 ? maximum : capacity * 2;
        records = (realloc)(recording->records, capacity * sizeof(*records));
        if(!records) goto failed;
        recording->records = records;
        recording->record_capacity = capacity;
    }
    recording->staged = captured;
    recording->staged_valid = 1;
    return 1;
failed:
    recording_packet_free(&captured.packet);
    return 0;
}

void input_recording_fail(s_input_recording *recording)
{
    if(!recording_storage_valid(recording)) return;
    recording_packet_free(&recording->staged.packet);
    memset(&recording->staged, 0, sizeof(recording->staged));
    recording->staged_valid = recording->stop_requested = 0;
    recording->state = INPUT_RECORDING_FAILED;
}

int input_recording_complete(s_input_recording *recording,
    e_input_tick_outcome outcome, uint64_t world_time)
{
    int stopped;
    if(!recording_storage_valid(recording) || recording->state != INPUT_RECORDING_ACTIVE
        || !recording->staged_valid) return 0;
    if((outcome != INPUT_TICK_ADVANCED && outcome != INPUT_TICK_CONTEXT_RETIRED)
        || recording->record_count >= recording->record_capacity)
    {
        input_recording_fail(recording);
        return 0;
    }
    stopped = recording->stop_requested || outcome == INPUT_TICK_CONTEXT_RETIRED;
    recording->staged.completion.outcome = outcome;
    recording->staged.completion.world_time = world_time;
    recording->records[recording->record_count++] = recording->staged;
    memset(&recording->staged, 0, sizeof(recording->staged));
    recording->staged_valid = recording->stop_requested = 0;
    if(stopped) recording->state = INPUT_RECORDING_STOPPED;
    return 1;
}

int input_recording_abort(s_input_recording *recording)
{
    if(!recording_storage_valid(recording) || recording->state == INPUT_RECORDING_FAILED)
        return 0;
    recording_packet_free(&recording->staged.packet);
    memset(&recording->staged, 0, sizeof(recording->staged));
    recording->staged_valid = 0;
    if(recording->stop_requested) recording->state = INPUT_RECORDING_STOPPED;
    recording->stop_requested = 0;
    return 1;
}

int input_recording_stop(s_input_recording *recording)
{
    if(!recording_storage_valid(recording)) return 0;
    if(recording->state == INPUT_RECORDING_ACTIVE)
    {
        if(recording->staged_valid) recording->stop_requested = 1;
        else recording->state = INPUT_RECORDING_STOPPED;
    }
    return 1;
}

static int recording_completed_valid(const s_input_recording *recording)
{
    return recording_storage_valid(recording) && recording->state == INPUT_RECORDING_STOPPED
        && !recording->staged_valid && !recording->stop_requested
        && input_recording_descriptor_valid(&recording->descriptor)
        && recording->record_count <= UINT64_MAX - recording->descriptor.first_tick_id;
}

static int recording_record_valid(const s_input_recording *recording, size_t index)
{
    const s_input_recorded_tick *record = &recording->records[index];
    s_input_tick_view view;
    recording_tick_view(record, &view);
    return record->tick_id == recording->descriptor.first_tick_id + (uint64_t)index
        && record->context_id == recording->descriptor.context_id
        && (record->completion.outcome == INPUT_TICK_ADVANCED
            || (record->completion.outcome == INPUT_TICK_CONTEXT_RETIRED
                && index == recording->record_count - 1))
        && record->packet.fence_count <= record->packet.fence_capacity
        && record->packet.fence_capacity <= SIZE_MAX / sizeof(*record->packet.fences)
        && ((record->packet.fence_capacity && record->packet.fences)
            || (!record->packet.fence_capacity && !record->packet.fences))
        && recording_view_valid(&recording->descriptor, &view);
}

void input_replay_init(s_input_replay *replay)
{
    if(replay) memset(replay, 0, sizeof(*replay));
}

int input_replay_start(s_input_replay *replay, const s_input_recording *recording)
{
    size_t index;
    s_input_replay started;
    if(!replay || replay->state == INPUT_REPLAY_PENDING || !recording_completed_valid(recording))
        return 0;
    for(index = 0; index < recording->record_count; ++index)
        if(!recording_record_valid(recording, index)) return 0;
    memset(&started, 0, sizeof(started));
    started.recording = recording;
    started.generation = recording->generation;
    started.state = recording->record_count ? INPUT_REPLAY_AVAILABLE : INPUT_REPLAY_EXHAUSTED;
    *replay = started;
    return 1;
}

e_input_replay_result input_replay_peek(s_input_replay *replay)
{
    if(!replay || replay->state == INPUT_REPLAY_STOPPED || replay->state == INPUT_REPLAY_FAILED)
        return INPUT_REPLAY_ERROR;
    if(!recording_completed_valid(replay->recording)
        || replay->generation != replay->recording->generation
        || replay->index > replay->recording->record_count
        || (replay->state == INPUT_REPLAY_EXHAUSTED
            && replay->index != replay->recording->record_count)
        || (replay->state != INPUT_REPLAY_AVAILABLE && replay->state != INPUT_REPLAY_PENDING
            && replay->state != INPUT_REPLAY_EXHAUSTED)) goto failed;
    if(replay->index == replay->recording->record_count)
    {
        if(replay->state == INPUT_REPLAY_PENDING) goto failed;
        replay->state = INPUT_REPLAY_EXHAUSTED;
        return INPUT_REPLAY_EOF;
    }
    if(!recording_record_valid(replay->recording, replay->index)) goto failed;
    return INPUT_REPLAY_READY;
failed:
    replay->state = INPUT_REPLAY_FAILED;
    return INPUT_REPLAY_ERROR;
}

e_input_replay_result input_replay_begin(s_input_replay *replay,
    uint64_t world_time, s_input_tick_view *view)
{
    e_input_replay_result result;
    if(!replay || !view || replay->state == INPUT_REPLAY_PENDING) return INPUT_REPLAY_ERROR;
    result = input_replay_peek(replay);
    if(result != INPUT_REPLAY_READY) return result;
    if(replay->recording->records[replay->index].world_time != world_time)
    {
        replay->state = INPUT_REPLAY_FAILED;
        return INPUT_REPLAY_ERROR;
    }
    recording_tick_view(&replay->recording->records[replay->index], view);
    replay->state = INPUT_REPLAY_PENDING;
    return INPUT_REPLAY_READY;
}

int input_replay_complete(s_input_replay *replay,
    e_input_tick_outcome outcome, uint64_t world_time)
{
    const s_input_tick_completion *completion;
    if(!replay || replay->state != INPUT_REPLAY_PENDING) return 0;
    if(input_replay_peek(replay) != INPUT_REPLAY_READY) return 0;
    completion = &replay->recording->records[replay->index].completion;
    if(completion->outcome != outcome || completion->world_time != world_time)
    {
        replay->state = INPUT_REPLAY_FAILED;
        return 0;
    }
    ++replay->index;
    replay->state = replay->index == replay->recording->record_count
        ? INPUT_REPLAY_EXHAUSTED : INPUT_REPLAY_AVAILABLE;
    return 1;
}

int input_replay_abort(s_input_replay *replay)
{
    if(!replay || replay->state == INPUT_REPLAY_FAILED) return 0;
    if(replay->state == INPUT_REPLAY_PENDING) replay->state = INPUT_REPLAY_AVAILABLE;
    return 1;
}

void input_replay_stop(s_input_replay *replay)
{
    input_replay_init(replay);
}
