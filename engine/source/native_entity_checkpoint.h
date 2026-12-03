/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Native entity simulation state within one fixed population/resource window.
 */
#ifndef OPENBOR_NATIVE_ENTITY_CHECKPOINT_H
#define OPENBOR_NATIVE_ENTITY_CHECKPOINT_H

#include <stdint.h>
#include "gamelib/entity_pool.h"

typedef struct s_native_entity_checkpoint s_native_entity_checkpoint;
typedef struct s_native_entity_checkpoint_restore s_native_entity_checkpoint_restore;

/* Initialize owners to NULL. Capture replaces the previous immutable snapshot
 * only on success. Restore requires the same registered population, allocation
 * and traversal order, incarnation/lifetime, level/set and resource generation.
 * Even a transient spawn/removal or resource replacement retires the window.
 * Operations require the same idle engine-thread boundary as native input.
 *
 * This owner restores inline entity values and typed action selections, entity
 * relationships, the contents of existing defense/offense/drawmethod/item and
 * recursive-effect allocations, shared animation hit/attack/quake counters,
 * the combat attack-ID frontier and native actor/last-hit globals. Identity and
 * resource allocations themselves are never rewound or replaced.
 *
 * Meshmap worlds, waypoint buffers, arbitrary metadata and independently owned
 * depth sources are not eligible. Model, animation and other borrowed resource
 * graphs must remain unchanged. Native resource mutation hooks invalidate the
 * generation before releasing/rebinding memory. Native extensions must do the
 * same through entity_checkpoint_resources_changed(). Script containers remain
 * borrowed: enroll their values with the script checkpoint owners separately.
 *
 * Standalone use requires caller coordination with world values. The simulation
 * coordinator includes native_world_checkpoint for the clock and bounded
 * level/player/camera state. Audio, rendering and other host effects still
 * require separate policies. Arbitrary game ticks are not safe to repeat yet.
 */
int native_entity_checkpoint_capture(s_native_entity_checkpoint **owner);
int native_entity_checkpoint_restore(const s_native_entity_checkpoint *checkpoint);
void native_entity_checkpoint_free(s_native_entity_checkpoint **owner);

/* Prepare owns a reference to the immutable snapshot and may outlive its public
 * owner. Failure preserves an existing plan and all live state. Final validate
 * must succeed for every transaction component before the first commit. Keep
 * the engine idle and invoke no callbacks or external mutations until all
 * commits finish. Commit only copies validated state, allocates nothing, cannot
 * fail under this contract, and consumes the plan. Discard is safe after engine
 * teardown and consumes its plan without inspecting borrowed resources.
 */
int native_entity_checkpoint_prepare(const s_native_entity_checkpoint *checkpoint,
    s_native_entity_checkpoint_restore **owner);
int native_entity_checkpoint_validate(const s_native_entity_checkpoint_restore *plan);
void native_entity_checkpoint_commit(s_native_entity_checkpoint_restore **owner);
void native_entity_checkpoint_discard(s_native_entity_checkpoint_restore **owner);

/* Input's coordinated prepare checks the proposed saved owner state without
 * publishing it. The input plan borrows this entity plan until its own commit
 * or discard. Standalone input preparation keeps its live world guards.
 */
int native_entity_checkpoint_player_matches(const s_native_entity_checkpoint_restore *plan,
    const s_entity_reference *reference, int playerindex, int direction,
    uint64_t stalltime, uint64_t command_time);

#endif
