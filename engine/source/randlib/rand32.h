/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

#ifndef RAND32_H
#define RAND32_H

// *** INCLUDES ***
#include <limits.h>   // for CHAR_BIT
#include <stdlib.h>   // for abs()
#include <stdbool.h>
#include <stdint.h>
#include "types.h"
#include "../simulation_types.h"

/*
 * Damon V. Caskey
 * 2026-12-02
 * Native generators have permanent IDs. Dynamic IDs identify one generator
 * lifetime and never alias a replacement after destruction or session cleanup.
 * All operations belong to the engine thread; audio callbacks consume already
 * prepared values instead of advancing these generators.
 */
#define RANDOM_NODE_NONE          UINT64_C(0)
#define RANDOM_NODE_GAMEPLAY      UINT64_C(1)
#define RANDOM_NODE_AUDIO         UINT64_C(2)
#define RANDOM_NODE_DEFAULT_SEED  UINT64_C(1234567890)

/* Creation requires explicit state and consumes no other generator. Failure
 * returns NONE without issuing an ID. UINT64_MAX is reserved for exhaustion.
 * Native nodes cannot be destroyed. Invalid/stale IDs and null output pointers
 * fail without changing any generator or caller output. */
uint64_t random_node_create(uint64_t initial_state);
bool random_node_destroy(uint64_t id);
bool random_node_next(uint64_t id, uint32_t *value);
bool random_node_get_state(uint64_t id, uint64_t *state);
bool random_node_set_state(uint64_t id, uint64_t state);

/* Release dynamic nodes after script cleanup callbacks have finished. Native
 * states and the next lifetime ID survive cleanup, so retained stale IDs remain
 * invalid. Saving one node's state does not capture registry membership or ID
 * allocation; complete world restoration must account for those separately. */
void random_node_clear_dynamic(void);

/*
 * Damon V. Caskey
 * 2026-12-02
 * Own generator states at a caller-provided idle engine-thread boundary.
 * Randlib does not verify world, input or script idleness. This C-only
 * component invokes no scripts or host services. Initialize the
 * owner to NULL; capture replaces it only after a complete new copy succeeds.
 * Restore validates the registry lifetime, allocation frontier and every live
 * ID before changing any state. It allocates nothing and changes no IDs,
 * membership or capacity. Failed capture/restore preserves live state and the
 * previous owner. Free accepts NULL and clears the caller's owner pointer.
 *
 * Gameplay, audio and creator states are restored together. Restoring audio
 * state affects future random draws only. Audio channel playback, world/script
 * state and input checkpoints are outside this owner.
 * Creating a node, destroying a saved node or clearing the registry prevents
 * restore, even if later membership appears similar. Rewinding the frontier
 * would reuse retired IDs; recreating nodes would revive destroyed handles.
 * Coordinated world restoration needs a separate allocation/identity policy.
 */
typedef struct s_random_node_checkpoint s_random_node_checkpoint;

bool random_node_checkpoint_capture(s_random_node_checkpoint **checkpoint);
bool random_node_checkpoint_restore(const s_random_node_checkpoint *checkpoint);
void random_node_checkpoint_free(s_random_node_checkpoint **checkpoint);

/* Native transaction integration. The immutable checkpoint already owns all
 * replacement states, so RNG preparation needs no additional allocation.
 * Validate with the other prepared components, then commit while the engine
 * remains idle and registry membership is unchanged. Commit is an internal
 * no-fail operation, not a substitute for the checked public restore. */
bool random_node_checkpoint_validate(const s_random_node_checkpoint *checkpoint);
void random_node_checkpoint_commit(const s_random_node_checkpoint *checkpoint);

/* Legacy callers and ID-based access share the gameplay state directly. */
extern u64 seed;

unsigned int rand32(void);
void srand32(u64);
simulation_real_t randf(simulation_real_t maximum);

u64 getseed();
u64 rotl64(u64, unsigned int);
u64 rotr64(u64, unsigned int);

#endif




