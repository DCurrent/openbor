/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Own engine-native input together with the backend's applied checkpoint.
 * This C-only component is a foundation for coordinated world restoration.
 */
#ifndef OPENBOR_NATIVE_INPUT_CHECKPOINT_H
#define OPENBOR_NATIVE_INPUT_CHECKPOINT_H

#include "native_entity_checkpoint.h"
#include "native_world_checkpoint.h"

typedef struct s_native_input_checkpoint s_native_input_checkpoint;
typedef struct s_native_input_checkpoint_restore s_native_input_checkpoint_restore;

/* Engine-thread query shared by coordinated native owners. This checks the
 * same controlled-live, idle boundary as input capture without polling input
 * or allocating. Calling from repeated execution invalidates that scope. */
int native_input_checkpoint_idle(void);

/* Initialize the owner pointer to NULL. Capture replaces an existing owner
 * only on success; restore leaves all live input intact on failure. Both
 * operations require an idle controlled live-input context, engine-owned
 * registrations, and no active update, script, legacy recorder, recording
 * observer or playback. No input is polled and no callbacks are invoked.
 *
 * The owner includes native masks, pending opportunities, command history,
 * hold bookkeeping, command expiration and the applied backend checkpoint.
 * Restore requires the original input/context lifetime and matching world
 * clock, level, player entity incarnations/lifetimes, facing and shared charge
 * timer (stalltime). Deactivation/reactivation retires saved owner references
 * even when the native spawn ID and allocation address are unchanged.
 * It never rewinds those world values or changes source/timeline ownership.
 * Entity/script/RNG state and repeated-execution effects remain the caller's
 * responsibility. These guards do not certify a matching complete world.
 */
int native_input_checkpoint_capture(s_native_input_checkpoint **checkpoint);
int native_input_checkpoint_restore(const s_native_input_checkpoint *checkpoint);

/* Damon V. Caskey - 2026-12-02
 * Prepare an independent, short-lived restore plan without publishing input.
 * Initialize the owner to NULL; failure preserves an existing plan. The saved
 * checkpoint must remain immutable/alive, and its live input/world owners must
 * remain valid. Discard needs only the plan's owned storage, so it is safe after
 * engine teardown and clears the owner pointer.
 *
 * After all coordinated components finish preparation, validate this plan
 * again before the first commit. The caller provides one idle engine-thread
 * transaction with no callbacks, input/world mutations or lifecycle changes
 * between preparation, final validation and commit. Script/RNG component
 * commits may publish their own state without changing these input/world
 * prerequisites. Commit requires a valid plan, allocates nothing, invokes no
 * callbacks, cannot fail, and consumes the plan. It does not rewind world
 * guards, source ownership or the forward input timeline.
 */
int native_input_checkpoint_prepare(const s_native_input_checkpoint *checkpoint,
    s_native_input_checkpoint_restore **owner);
/* Damon V. Caskey - 2026-12-02
 * Coordinate input with a prepared fixed-population entity restore. Matching
 * direction and stalltime are checked against the validated replacement
 * entity state, and their overlapping command expiration must agree. Live
 * identity, player association, level/set and clock guards
 * still apply. The entity plan must remain immutable/alive until this input
 * plan is committed or discarded. Commit input before consuming the entity
 * plan, then publish entity state within the same callback-free transaction.
 * Standalone prepare/restore retain their strict matching-world behavior. */
int native_input_checkpoint_prepare_entities(const s_native_input_checkpoint *checkpoint,
    const s_native_entity_checkpoint_restore *entities,
    s_native_input_checkpoint_restore **owner);
/* Damon V. Caskey - 2026-12-02
 * Coordinate input with both prepared native entity and world state. The
 * saved clock, level and set must match the validated world projection;
 * preparing input never changes the live clock to make a guard succeed.
 * Both plans are borrowed until input commit/discard. Commit input before
 * consuming either plan, then publish their values in the same idle,
 * callback-free transaction. Existing standalone/entity-only preparation
 * retains its matching live-clock requirement. */
int native_input_checkpoint_prepare_simulation(const s_native_input_checkpoint *checkpoint,
    const s_native_entity_checkpoint_restore *entities,
    const s_native_world_checkpoint_restore *world,
    s_native_input_checkpoint_restore **owner);
int native_input_checkpoint_validate(const s_native_input_checkpoint_restore *plan);
void native_input_checkpoint_commit(s_native_input_checkpoint_restore **owner);
void native_input_checkpoint_discard(s_native_input_checkpoint_restore **owner);

/* Safe without a live engine context; accepts NULL and clears the owner. */
void native_input_checkpoint_free(s_native_input_checkpoint **checkpoint);

#endif
