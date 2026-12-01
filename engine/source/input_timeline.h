/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Owned source assignment for forward simulation ticks. Platform collection
 * writes future; an outer capture publishes it into pending; begin seals one
 * immutable active packet. This layer has no clocks, callbacks or transport.
 */
#ifndef OPENBOR_INPUT_TIMELINE_H
#define OPENBOR_INPUT_TIMELINE_H

#include "player_input.h"

/* Apply before observations[observation_offset], or after the final source
 * observation when offset equals observation_count. Cancellation removes the
 * named player's earlier native source lifetimes and blocks then-held state;
 * later fresh input and other players' shared physical observations survive. */
typedef struct s_input_tick_fence
{
    size_t observation_offset;
    int player_index;
    uint32_t native_sources;
    /* Future history cancelled from an active admission may carry a hold
     * that this admission accepts. Preserve only previously admitted native
     * lifetimes that remain physically uninterrupted at this barrier. Release
     * or ordinary cancellation ends that exception; it never restores input.
     * This ordered flag is part of the packet's provider/recording contract. */
    int preserve_baseline;
} s_input_tick_fence;

typedef struct s_input_tick_packet
{
    s_input_frame frame;
    s_input_tick_fence *fences;
    size_t fence_count;
    size_t fence_capacity;
} s_input_tick_packet;

typedef struct s_input_tick_view
{
    uint64_t tick_id;
    uint64_t context_id;
    uint64_t world_time;
    const s_input_frame *frame;
    const s_input_tick_fence *fences;
    size_t fence_count;
} s_input_tick_view;

typedef struct s_input_timeline
{
    /* The backend may append collection values directly to future.frame.
     * Publish is forbidden while active. Nested polls therefore remain
     * future input throughout the current outer update's catch-up ticks. */
    s_input_tick_packet future;
    s_input_tick_packet pending;
    s_input_tick_packet active;
    s_input_device_state baseline;
    uint64_t next_tick_id;
    uint64_t context_id;
    uint64_t active_tick_id;
    uint64_t active_context_id;
    uint64_t active_world_time;
    int initialized;
    int active_valid;
} s_input_timeline;

/* Initialize fresh/cleared storage. IDs start at zero and never wrap.
 * Commit advances the forward tick ID; context changes never reset it.
 * Future rollback execution must reuse recorded IDs through its own cursor,
 * rather than count re-execution as another forward tick. */
void input_timeline_init(s_input_timeline *timeline);
void input_timeline_free(s_input_timeline *timeline);

/* Concatenate future into pending transactionally, including ordered fences,
 * then clear future records while retaining its latest physical snapshot.
 * Continuation snapshots clear focus_regained, retain capture timestamps,
 * and never repeat source events. Failed publication leaves both packets
 * and their allocations unchanged. */
int input_timeline_publish_capture(s_input_timeline *timeline);

/* Begin performs no allocation. The returned pointers remain immutable and
 * valid until commit/abort/free, including across a context change. Empty
 * pending input produces held-only continuation from the current baseline.
 * The output view is unchanged on failure. */
int input_timeline_begin(s_input_timeline *timeline, uint64_t world_time,
    s_input_tick_view *view);
int input_timeline_commit(s_input_timeline *timeline);

/* Abort is only for failure before callbacks/simulation effects. Restore the
 * sealed packet before any newer pending cancellation. Allocation failure
 * leaves both packets intact. If context changed, old active input remains
 * cancelled and is retired without advancing the forward tick ID. */
int input_timeline_abort(s_input_timeline *timeline);

/* Explicit gameplay/UI/level/provider fence. Copy baseline before clearing
 * pending/future, so it may alias an existing packet. Active remains intact;
 * its later commit cannot overwrite this newer context's baseline. */
int input_timeline_change_context(s_input_timeline *timeline,
    const s_input_device_state *baseline);

/* Whole-queue cancellation fences future and pending atomically, never active. Native
 * processing changes preserve creator routes. Explicit device/owner resets
 * additionally filter that player's earlier matching route copies. Core
 * accepts nonnegative players; backend validates its registered player bound.
 * NONE means all devices; controller slot -1 means every controller slot. */
int input_timeline_cancel_native(s_input_timeline *timeline, int player_index,
    uint32_t native_sources);
/* During admission, the current observer already handles active policy
 * changes. Cancel only genuinely collected future history, retaining raw
 * routes and continuous admitted baseline lifetimes. Empty held continuation
 * is a successful no-op. Pending and active remain unchanged on every path. */
int input_timeline_cancel_future_native(s_input_timeline *timeline,
    int player_index, uint32_t native_sources);
int input_timeline_cancel_device(s_input_timeline *timeline, int player_index,
    e_input_device device, int slot);

/* Validate a supplied/live view before any callback or mutable queue staging.
 * It owns no storage itself; its producer guarantees the pointed-to lifetime. */
int input_tick_view_valid(const s_input_tick_view *view);

#endif
