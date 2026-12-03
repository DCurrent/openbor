/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Coordinate native world/entity state, input, script-value and RNG checkpoint
 * owners at one idle engine boundary within fixed resource lifetimes.
 */
#ifndef SIMULATION_CHECKPOINT_H
#define SIMULATION_CHECKPOINT_H

#include <stddef.h>
#include "openborscript/config.h"

typedef struct s_simulation_checkpoint s_simulation_checkpoint;

/* Check the named result explicitly; OK is zero. Component rejection covers
 * incompatible state, unsupported values and allocation within that owner.
 * ALLOCATION_FAILED identifies coordinator storage allocation specifically. */
typedef enum e_simulation_checkpoint_result
{
    SIMULATION_CHECKPOINT_OK = 0,
    SIMULATION_CHECKPOINT_INVALID_ARGUMENT,
    SIMULATION_CHECKPOINT_ALLOCATION_FAILED,
    SIMULATION_CHECKPOINT_INPUT_REJECTED,
    SIMULATION_CHECKPOINT_VARIABLES_REJECTED,
    SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED,
    SIMULATION_CHECKPOINT_RNG_REJECTED,
    SIMULATION_CHECKPOINT_ENTITIES_REJECTED,
    SIMULATION_CHECKPOINT_WORLD_REJECTED
} e_simulation_checkpoint_result;

/*
 * Initialize *owner to NULL. Capture replaces it only after every component
 * has been captured successfully. Free accepts NULL and clears *owner, even
 * after the original engine objects have been destroyed.
 *
 * variables is an explicit, ordered manifest of distinct initialized live
 * Varlists. The array itself is borrowed only during the call; its pointer
 * entries are copied. A zero count permits a NULL array. Restore requires the
 * same manifest in the same order and rechecks each Varlist lifetime. The
 * caller must supply valid live objects, retain their outer owners, and hold
 * no borrowed pointers into their replaceable storage. Entity removal/reuse,
 * script-context changes and supported property rebinding renew the affected
 * container lifetimes. Native callers must preserve this owner contract too;
 * arbitrary freed or reassigned resources cannot be inferred from a pointer.
 *
 * The fixed native entity population, every live compiled interpreter and
 * every RNG node are captured, while only the explicitly enrolled variable
 * containers are included. Entity creation/removal, incarnation changes,
 * resource rebinding and unsupported entity resources invalidate the native
 * entity owner; consult native_entity_checkpoint.h for its bounded contract.
 * Tagged entity references are supported only while their recorded incarnation/lifetime
 * remains active; other non-NULL script pointers remain unsupported. Stored,
 * staged and current values include retained interpreter temporaries. Script
 * compilation, owner creation or destruction, RNG membership changes and
 * cache teardown can invalidate a
 * checkpoint. Ordinary values and draws may change within those lifetimes.
 *
 * Call on the engine thread outside update(), script execution, callbacks and
 * borrowed string views. Existing native-input eligibility applies, including
 * controlled-live input and no active recording/playback session. Restore
 * includes supported native clock, player and world values within the fixed
 * level/resource contract in native_world_checkpoint.h. Entity and world
 * plans satisfy input's clock, facing and shared stalltime dependencies
 * without publishing them early. Creation/destruction, unsupported resources
 * and external effects remain outside this transaction.
 *
 * Restore stages every fallible allocation and validates every component
 * before publishing any live value. Rejection leaves all participating logical
 * state unchanged. Preparation may grow string-cache capacity without changing
 * existing strings. Commit allocates nothing and invokes no scripts or host
 * callbacks. Forward input collection and timeline ownership are untouched.
 * These are C-only operations, not script functions or a full-world replay API.
 */
e_simulation_checkpoint_result simulation_checkpoint_capture(
    s_simulation_checkpoint **owner, Varlist *const *variables, size_t variable_count);
e_simulation_checkpoint_result simulation_checkpoint_restore(
    const s_simulation_checkpoint *checkpoint, Varlist *const *variables,
    size_t variable_count);

/*
 * Damon V. Caskey
 * 2026-12-02
 * Complete variable enrollment for engine-managed continuation. These entry
 * points use the same transaction and idle/fixed-world boundary above, but
 * discover every initialized live Varlist instead of taking a manual manifest:
 * globals, entity variables, distinct Script locals (including shared code),
 * and existing array containers. Unsupported values in any owner reject the
 * whole capture; raw array handles do not become supported references.
 *
 * Init/Clear and owner lifetime renewal retire the registry generation. Even
 * temporary creation/removal, same-address reuse and changes to dormant owners
 * reject restoration before saved owner pointers are inspected. Ordinary
 * Cleanup, value edits and successful restore retain registration. Native
 * code must initialize/clear through Varlist lifecycle hooks and must not move
 * or copy an initialized outer Varlist. Private restore staging is not live.
 *
 * Use restore_all only with capture_all, and the explicit restore only with
 * an explicit capture. Mixing modes returns INVALID_ARGUMENT. Capture replaces
 * an existing snapshot of either kind only on complete success; Free handles
 * both kinds and remains safe after owner teardown. Registry rejection returns
 * VARIABLES_REJECTED, including terminal generation exhaustion. This does not
 * enable entity resurrection, heap lifetime rollback or repeated world ticks.
 */
e_simulation_checkpoint_result simulation_checkpoint_capture_all(
    s_simulation_checkpoint **owner);
e_simulation_checkpoint_result simulation_checkpoint_restore_all(
    const s_simulation_checkpoint *checkpoint);

void simulation_checkpoint_free(s_simulation_checkpoint **owner);
const char *simulation_checkpoint_result_name(e_simulation_checkpoint_result result);

#endif
