/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Keep collection, eligibility and active tick ownership separate. Every
 * operation that can allocate prepares replacements before publishing them.
 */
#include "input_timeline.h"

#include <stdlib.h>
#include <string.h>

static int timeline_fences_valid(const s_input_frame *frame,
    const s_input_tick_fence *fences, size_t count)
{
    size_t index, previous = 0;
    if(count > SIZE_MAX / sizeof(*fences) || (count && !fences)) return 0;
    for(index = 0; index < count; ++index)
    {
        const s_input_tick_fence *fence = &fences[index];
        if(fence->player_index < 0 || !fence->native_sources
            || (fence->native_sources & ~INPUT_NATIVE_SOURCE_ALL)
            || (fence->preserve_baseline != 0 && fence->preserve_baseline != 1)
            || fence->observation_offset < previous
            || fence->observation_offset > frame->observation_count) return 0;
        previous = fence->observation_offset;
    }
    return 1;
}

int input_tick_view_valid(const s_input_tick_view *view)
{
    return view && input_frame_valid(view->frame)
        && (view->frame->devices.focused == 0 || view->frame->devices.focused == 1)
        && timeline_fences_valid(view->frame, view->fences, view->fence_count);
}

static int timeline_packet_storage_valid(const s_input_tick_packet *packet)
{
    return input_frame_valid_storage(&packet->frame)
        && packet->fence_count <= packet->fence_capacity
        && packet->fence_capacity <= SIZE_MAX / sizeof(*packet->fences)
        && ((packet->fence_capacity && packet->fences)
            || (!packet->fence_capacity && !packet->fences));
}

static int timeline_packet_valid(const s_input_tick_packet *packet)
{
    s_input_tick_view view = {0};
    if(!timeline_packet_storage_valid(packet)) return 0;
    view.frame = &packet->frame;
    view.fences = packet->fences;
    view.fence_count = packet->fence_count;
    return input_tick_view_valid(&view);
}

static int timeline_valid(const s_input_timeline *timeline)
{
    return timeline && timeline->initialized
        && timeline_packet_storage_valid(&timeline->future)
        && timeline_packet_storage_valid(&timeline->pending)
        && timeline_packet_storage_valid(&timeline->active);
}

static int timeline_grown_capacity(size_t current, size_t requested,
    size_t element_size, size_t *capacity)
{
    size_t maximum = SIZE_MAX / element_size, result;
    if(requested > maximum) return 0;
    result = current ? current : 8;
    if(result > maximum) result = maximum;
    while(result < requested)
    {
        if(result > maximum / 2)
        {
            result = requested;
            break;
        }
        result *= 2;
    }
    *capacity = result;
    return 1;
}

static void timeline_packet_clear(s_input_tick_packet *packet,
    const s_input_device_state *baseline)
{
    s_input_device_state devices = *baseline;
    devices.focus_regained = 0;
    input_frame_reset(&packet->frame);
    packet->frame.devices = devices;
    packet->fence_count = 0;
}

static void timeline_packet_free(s_input_tick_packet *packet)
{
    input_frame_free(&packet->frame);
    (free)(packet->fences);
    memset(packet, 0, sizeof(*packet));
}

static void timeline_packet_swap(s_input_tick_packet *first,
    s_input_tick_packet *second)
{
    s_input_tick_packet copy = *first;
    *first = *second;
    *second = copy;
}

static int timeline_packet_copy(s_input_tick_packet *destination,
    const s_input_tick_packet *source)
{
    s_input_tick_fence *fences = NULL;
    size_t capacity = destination->fence_capacity;
    if(!timeline_packet_valid(source) || !timeline_packet_storage_valid(destination)) return 0;
    if(source->fence_count > capacity)
    {
        if(!timeline_grown_capacity(capacity, source->fence_count,
            sizeof(*fences), &capacity)) return 0;
        fences = (realloc)(NULL, capacity * sizeof(*fences));
        if(!fences) return 0;
    }
    if(!input_frame_copy(&destination->frame, &source->frame))
    {
        (free)(fences);
        return 0;
    }
    if(fences)
    {
        (free)(destination->fences);
        destination->fences = fences;
        destination->fence_capacity = capacity;
    }
    if(source->fence_count)
        memcpy(destination->fences, source->fences,
            source->fence_count * sizeof(*source->fences));
    destination->fence_count = source->fence_count;
    return 1;
}

static int timeline_packet_concat(s_input_tick_packet *destination,
    const s_input_tick_packet *source)
{
    s_input_tick_fence *fences = NULL, *target;
    size_t count, capacity, offset, old_observations, source_tail, index;
    if(destination == source || !timeline_packet_valid(destination)
        || !timeline_packet_valid(source)
        || source->fence_count > SIZE_MAX - destination->fence_count) return 0;
    count = destination->fence_count + source->fence_count;
    capacity = destination->fence_capacity;
    if(count > capacity)
    {
        if(!timeline_grown_capacity(capacity, count, sizeof(*fences), &capacity)) return 0;
        fences = (realloc)(NULL, capacity * sizeof(*fences));
        if(!fences) return 0;
    }
    old_observations = destination->frame.observation_count;
    if(!input_frame_concat(&destination->frame, &source->frame, &offset))
    {
        (free)(fences);
        return 0;
    }
    target = fences ? fences : destination->fences;
    if(fences && destination->fence_count)
        memcpy(target, destination->fences,
            destination->fence_count * sizeof(*target));
    /* End fences belong after a fragment's complete final state, including
     * a checkpoint inserted by concatenation for a snapshot-only producer. */
    for(index = 0; index < destination->fence_count; ++index)
        if(target[index].observation_offset == old_observations)
            target[index].observation_offset = offset;
    source_tail = destination->frame.observation_count
        - offset - source->frame.observation_count;
    for(index = 0; index < source->fence_count; ++index)
    {
        s_input_tick_fence copy = source->fences[index];
        if(copy.observation_offset == source->frame.observation_count)
            copy.observation_offset += source_tail;
        copy.observation_offset += offset;
        target[destination->fence_count + index] = copy;
    }
    if(fences)
    {
        (free)(destination->fences);
        destination->fences = fences;
        destination->fence_capacity = capacity;
    }
    destination->fence_count = count;
    return 1;
}

void input_timeline_init(s_input_timeline *timeline)
{
    if(!timeline) return;
    memset(timeline, 0, sizeof(*timeline));
    timeline->initialized = 1;
}

void input_timeline_free(s_input_timeline *timeline)
{
    if(!timeline) return;
    timeline_packet_free(&timeline->future);
    timeline_packet_free(&timeline->pending);
    timeline_packet_free(&timeline->active);
    memset(timeline, 0, sizeof(*timeline));
}

int input_timeline_publish_capture(s_input_timeline *timeline)
{
    s_input_device_state devices;
    if(!timeline_valid(timeline) || timeline->active_valid) return 0;
    devices = timeline->future.frame.devices;
    if(!timeline_packet_concat(&timeline->pending, &timeline->future)) return 0;
    timeline_packet_clear(&timeline->future, &devices);
    return 1;
}

int input_timeline_begin(s_input_timeline *timeline, uint64_t world_time,
    s_input_tick_view *view)
{
    s_input_tick_view result;
    int empty;
    if(!timeline_valid(timeline) || !view || timeline->active_valid
        || timeline->next_tick_id == UINT64_MAX
        || !timeline_packet_valid(&timeline->pending)) return 0;
    empty = !timeline->pending.frame.event_count
        && !timeline->pending.frame.observation_count && !timeline->pending.fence_count;
    timeline_packet_swap(&timeline->pending, &timeline->active);
    if(empty)
    {
        timeline->active.frame.devices = timeline->baseline;
        timeline->active.frame.devices.focus_regained = 0;
    }
    timeline_packet_clear(&timeline->pending, &timeline->active.frame.devices);
    timeline->active_tick_id = timeline->next_tick_id;
    timeline->active_context_id = timeline->context_id;
    timeline->active_world_time = world_time;
    timeline->active_valid = 1;
    result.tick_id = timeline->active_tick_id;
    result.context_id = timeline->active_context_id;
    result.world_time = timeline->active_world_time;
    result.frame = &timeline->active.frame;
    result.fences = timeline->active.fences;
    result.fence_count = timeline->active.fence_count;
    *view = result;
    return 1;
}

int input_timeline_commit(s_input_timeline *timeline)
{
    if(!timeline_valid(timeline) || !timeline->active_valid
        || timeline->next_tick_id != timeline->active_tick_id
        || timeline->next_tick_id == UINT64_MAX) return 0;
    if(timeline->context_id == timeline->active_context_id)
    {
        timeline->baseline = timeline->active.frame.devices;
        timeline->baseline.focus_regained = 0;
    }
    timeline_packet_clear(&timeline->active, &timeline->baseline);
    ++timeline->next_tick_id;
    timeline->active_valid = 0;
    return 1;
}

int input_timeline_abort(s_input_timeline *timeline)
{
    s_input_tick_packet restored = {0};
    if(!timeline_valid(timeline) || !timeline->active_valid) return 0;
    if(timeline->context_id == timeline->active_context_id)
    {
        if(timeline->pending.frame.event_count || timeline->pending.frame.observation_count
            || timeline->pending.fence_count)
        {
            if(!timeline_packet_copy(&restored, &timeline->active)
                || !timeline_packet_concat(&restored, &timeline->pending))
            {
                timeline_packet_free(&restored);
                return 0;
            }
            timeline_packet_swap(&timeline->pending, &restored);
            timeline_packet_free(&restored);
        }
        else timeline_packet_swap(&timeline->pending, &timeline->active);
    }
    timeline_packet_clear(&timeline->active, &timeline->baseline);
    timeline->active_valid = 0;
    return 1;
}

int input_timeline_change_context(s_input_timeline *timeline,
    const s_input_device_state *baseline)
{
    s_input_device_state devices;
    if(!timeline_valid(timeline) || !baseline || timeline->context_id == UINT64_MAX
        || (baseline->focused != 0 && baseline->focused != 1)) return 0;
    devices = *baseline;
    devices.focus_regained = 0;
    ++timeline->context_id;
    timeline->baseline = devices;
    timeline_packet_clear(&timeline->future, &devices);
    timeline_packet_clear(&timeline->pending, &devices);
    if(!timeline->active_valid) timeline_packet_clear(&timeline->active, &devices);
    return 1;
}

typedef struct s_timeline_cancel_plan
{
    s_input_observation *observations;
    s_input_tick_fence *fences;
    size_t observation_capacity;
    size_t fence_capacity;
} s_timeline_cancel_plan;

static void timeline_cancel_plan_free(s_timeline_cancel_plan *plan)
{
    (free)(plan->observations);
    (free)(plan->fences);
    memset(plan, 0, sizeof(*plan));
}

static int timeline_cancel_prepare(const s_input_tick_packet *packet,
    s_timeline_cancel_plan *plan, uint32_t sources)
{
    if(!sources) return 1;
    if(packet->frame.observation_count == SIZE_MAX || packet->fence_count == SIZE_MAX) return 0;
    plan->observation_capacity = packet->frame.observation_capacity;
    plan->fence_capacity = packet->fence_capacity;
    if(packet->frame.observation_count + 1 > plan->observation_capacity)
    {
        if(!timeline_grown_capacity(plan->observation_capacity,
            packet->frame.observation_count + 1, sizeof(*plan->observations),
            &plan->observation_capacity)) return 0;
        plan->observations = (realloc)(NULL,
            plan->observation_capacity * sizeof(*plan->observations));
        if(!plan->observations) return 0;
    }
    if(packet->fence_count + 1 > plan->fence_capacity)
    {
        if(!timeline_grown_capacity(plan->fence_capacity, packet->fence_count + 1,
            sizeof(*plan->fences), &plan->fence_capacity)) return 0;
        plan->fences = (realloc)(NULL, plan->fence_capacity * sizeof(*plan->fences));
        if(!plan->fences) return 0;
    }
    return 1;
}

static void timeline_cancel_apply(s_input_tick_packet *packet,
    s_timeline_cancel_plan *plan, int player_index, uint32_t sources,
    int filter, e_input_device device, int slot, int preserve_baseline)
{
    if(sources)
    {
        s_input_observation checkpoint = {0};
        s_input_tick_fence fence = {0};
        if(plan->observations)
        {
            if(packet->frame.observation_count)
                memcpy(plan->observations, packet->frame.observations,
                    packet->frame.observation_count * sizeof(*plan->observations));
            (free)(packet->frame.observations);
            packet->frame.observations = plan->observations;
            packet->frame.observation_capacity = plan->observation_capacity;
            plan->observations = NULL;
        }
        if(plan->fences)
        {
            if(packet->fence_count)
                memcpy(plan->fences, packet->fences,
                    packet->fence_count * sizeof(*plan->fences));
            (free)(packet->fences);
            packet->fences = plan->fences;
            packet->fence_capacity = plan->fence_capacity;
            plan->fences = NULL;
        }
        /* Even a snapshot-only producer has a physical state before its
         * reset. Materialize that state before placing the native barrier. */
        checkpoint.type = INPUT_OBSERVATION_SNAPSHOT;
        checkpoint.ticks = packet->frame.devices.ticks;
        checkpoint.focused = packet->frame.devices.focused;
        checkpoint.data.snapshot = packet->frame.devices;
        packet->frame.observations[packet->frame.observation_count++] = checkpoint;
        fence.observation_offset = packet->frame.observation_count;
        fence.player_index = player_index;
        fence.native_sources = sources;
        fence.preserve_baseline = preserve_baseline;
        packet->fences[packet->fence_count++] = fence;
    }
    if(filter) input_frame_discard_device(&packet->frame, player_index, device, slot);
}

static int timeline_cancel(s_input_timeline *timeline, int player_index,
    uint32_t sources, int filter, e_input_device device, int slot)
{
    s_timeline_cancel_plan future = {0}, pending = {0};
    if(!timeline_valid(timeline) || player_index < 0
        || (sources & ~INPUT_NATIVE_SOURCE_ALL)
        || !timeline_packet_valid(&timeline->future)
        || !timeline_packet_valid(&timeline->pending)) return 0;
    if(!timeline_cancel_prepare(&timeline->future, &future, sources)
        || !timeline_cancel_prepare(&timeline->pending, &pending, sources))
    {
        timeline_cancel_plan_free(&future);
        timeline_cancel_plan_free(&pending);
        return 0;
    }
    timeline_cancel_apply(&timeline->future, &future, player_index, sources, filter, device, slot, 0);
    timeline_cancel_apply(&timeline->pending, &pending, player_index, sources, filter, device, slot, 0);
    timeline_cancel_plan_free(&future);
    timeline_cancel_plan_free(&pending);
    return 1;
}

int input_timeline_cancel_native(s_input_timeline *timeline, int player_index,
    uint32_t native_sources)
{
    return timeline_cancel(timeline, player_index, native_sources,
        0, INPUT_DEVICE_NONE, -1);
}

int input_timeline_cancel_future_native(s_input_timeline *timeline,
    int player_index, uint32_t native_sources)
{
    s_timeline_cancel_plan future = {0};
    if(!timeline_valid(timeline) || player_index < 0
        || (native_sources & ~INPUT_NATIVE_SOURCE_ALL)
        || !timeline_packet_valid(&timeline->future)) return 0;
    if(!native_sources || (!timeline->future.frame.event_count
        && !timeline->future.frame.observation_count)) return 1;
    if(!timeline_cancel_prepare(&timeline->future, &future, native_sources))
    {
        timeline_cancel_plan_free(&future);
        return 0;
    }
    timeline_cancel_apply(&timeline->future, &future, player_index,
        native_sources, 0, INPUT_DEVICE_NONE, -1, 1);
    timeline_cancel_plan_free(&future);
    return 1;
}

int input_timeline_cancel_device(s_input_timeline *timeline, int player_index,
    e_input_device device, int slot)
{
    uint32_t sources = 0;
    int index;
    if(device < INPUT_DEVICE_NONE || device > INPUT_DEVICE_CONTROLLER
        || (device == INPUT_DEVICE_CONTROLLER
            && (slot < -1 || slot >= PLAYER_INPUT_CONTROLLER_COUNT))) return 0;
    if(device == INPUT_DEVICE_NONE) sources = INPUT_NATIVE_SOURCE_ALL;
    else if(device == INPUT_DEVICE_KEYBOARD) sources = INPUT_NATIVE_SOURCE_KEYBOARD;
    else if(device == INPUT_DEVICE_CONTROLLER)
        for(index = 0; index < PLAYER_INPUT_CONTROLLER_COUNT; ++index)
            if(slot < 0 || index == slot) sources |= INPUT_NATIVE_SOURCE_CONTROLLER(index);
    return timeline_cancel(timeline, player_index, sources, 1, device, slot);
}
