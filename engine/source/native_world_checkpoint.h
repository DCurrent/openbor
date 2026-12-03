/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-03
 * Native gameplay values within one fixed level and resource window.
 */
#ifndef OPENBOR_NATIVE_WORLD_CHECKPOINT_H
#define OPENBOR_NATIVE_WORLD_CHECKPOINT_H

#include <stdint.h>

typedef struct s_native_world_checkpoint s_native_world_checkpoint;
typedef struct s_native_world_checkpoint_restore s_native_world_checkpoint_restore;

/* Initialize owners to NULL. Nonzero means success. Capture replaces an old
 * snapshot only after the new image is complete; restore and preparation leave
 * every live value unchanged on failure. Operations require the same idle
 * engine-thread boundary as the input and entity checkpoint owners.
 *
 * This owner restores the simulation clock, non-input player values, native
 * camera/scroller/status/timer bookkeeping, neon rotation and explicit inline
 * level values. It retains the same level, difficulty/stage, player entity
 * associations, script owners, population and borrowed resource generation.
 * Level collections and ownership are never republished. The spawn command
 * cursor and palette selection must remain unchanged; meshmaps, metadata and
 * nonempty/expiring text objects are unsupported. Level/resource edits must
 * invalidate entity_checkpoint_resources_changed() before changing ownership
 * or an unsupported borrowed graph. Native extensions share that obligation.
 *
 * This is not complete world rollback. Entity values, input, script contents
 * and RNG belong to their other checkpoint components. Host catch-up clocks,
 * rendering, music/audio, file effects and arbitrary resource graphs remain
 * outside this owner. Standalone restoration does not coordinate those domains.
 */
int native_world_checkpoint_capture(s_native_world_checkpoint **owner);
int native_world_checkpoint_restore(const s_native_world_checkpoint *checkpoint);
void native_world_checkpoint_free(s_native_world_checkpoint **owner);

/* Prepare retains its immutable snapshot independently and replaces an old
 * plan only on success. Validate after all fallible component preparation.
 * No callbacks, owner changes or concurrent execution may intervene between
 * final validation and commit. Commit requires that validated plan, allocates
 * nothing, invokes no callbacks and consumes the plan. Discard/free touch only
 * owned storage and remain safe after engine teardown.
 */
int native_world_checkpoint_prepare(const s_native_world_checkpoint *checkpoint,
    s_native_world_checkpoint_restore **owner);
int native_world_checkpoint_validate(const s_native_world_checkpoint_restore *plan);
void native_world_checkpoint_commit(s_native_world_checkpoint_restore **owner);
void native_world_checkpoint_discard(s_native_world_checkpoint_restore **owner);

/* Validate native input against the proposed clock/level image without
 * publishing that image. The void pointer avoids exporting openbor.h's
 * anonymous s_level type through this independent header. Callers must retain
 * the world plan until all borrowers are committed or discarded.
 */
int native_world_checkpoint_input_matches(const s_native_world_checkpoint_restore *plan,
    uint64_t time, const void *level, int current_set);

#endif
