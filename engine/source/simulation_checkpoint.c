/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * One transaction for native world/entity, input, script and RNG owners.
 * Component restores cannot simply be called in sequence: a later allocation
 * or lifetime rejection would leave the earlier components already rewound.
 * Prepare everything first, validate the whole set, then publish without any
 * remaining fallible work or callbacks.
 */
#include "simulation_checkpoint.h"
#include "native_input_checkpoint.h"
#include "input_execution.h"
#include "scriptlib/InterpreterCheckpoint.h"
#include "randlib/rand32.h"

#include <stdint.h>
#include <stdlib.h>

typedef struct s_simulation_checkpoint_variable
{
    Varlist *owner;
    s_varlist_checkpoint *checkpoint;
} s_simulation_checkpoint_variable;

struct s_simulation_checkpoint
{
    s_native_input_checkpoint *input;
    s_native_entity_checkpoint *entities;
    s_native_world_checkpoint *world;
    s_interpreter_checkpoint *interpreters;
    s_random_node_checkpoint *random;
    /* Zero identifies an explicit manifest. Automatic snapshots bind the
     * complete live owner registry before inspecting any saved address. */
    uint64_t variable_registry_epoch;
    size_t variable_count;
    s_simulation_checkpoint_variable variables[];
};

static bool simulation_checkpoint_execution_allowed(void)
{
    if(control_input_execution_mode() == INPUT_EXECUTION_REPEAT)
    {
        /* Match the component APIs: even an ignored or malformed checkpoint
         * request must invalidate its repeated execution scope. */
        control_input_execution_fail();
        return false;
    }
    return true;
}

static bool simulation_checkpoint_manifest_valid(Varlist *const *variables,
    size_t count)
{
    size_t index;
    size_t previous;

    if((count && !variables) ||
       count > (SIZE_MAX - sizeof(s_simulation_checkpoint)) /
           sizeof(s_simulation_checkpoint_variable) ||
       count > SIZE_MAX / sizeof(s_varlist_checkpoint_restore *))
    {
        return false;
    }
    for(index = 0; index < count; ++index)
    {
        if(!variables[index]) return false;
        for(previous = 0; previous < index; ++previous)
        {
            /* Duplicate destinations could free storage published by an
             * earlier commit and make manifest ordering affect the result. */
            if(variables[previous] == variables[index]) return false;
        }
    }
    return true;
}

void simulation_checkpoint_free(s_simulation_checkpoint **owner)
{
    s_simulation_checkpoint *checkpoint;
    size_t index;

    if(!owner || !(checkpoint = *owner)) return;
    for(index = 0; index < checkpoint->variable_count; ++index)
        Varlist_Checkpoint_Free(&checkpoint->variables[index].checkpoint);
    Interpreter_Checkpoint_Free(&checkpoint->interpreters);
    random_node_checkpoint_free(&checkpoint->random);
    native_input_checkpoint_free(&checkpoint->input);
    native_entity_checkpoint_free(&checkpoint->entities);
    native_world_checkpoint_free(&checkpoint->world);
    free(checkpoint);
    *owner = NULL;
}

static bool simulation_checkpoint_registry_matches(uint64_t epoch)
{
    return epoch && epoch == Varlist_Checkpoint_RegistryEpoch();
}

static e_simulation_checkpoint_result simulation_checkpoint_capture_manifest(
    s_simulation_checkpoint **owner, Varlist *const *variables, size_t variable_count,
    uint64_t registry_epoch)
{
    s_simulation_checkpoint *captured;
    e_simulation_checkpoint_result result;
    size_t index;

    if(!simulation_checkpoint_execution_allowed())
        return SIMULATION_CHECKPOINT_INPUT_REJECTED;
    /* The automatic manifest already came from the unique live registry and
     * passed its size checks. Only caller-supplied manifests need the quadratic
     * duplicate-address check; keep complete enumeration linear in owners. */
    if(!owner || (!registry_epoch &&
        !simulation_checkpoint_manifest_valid(variables, variable_count)))
        return SIMULATION_CHECKPOINT_INVALID_ARGUMENT;
    if(registry_epoch && !simulation_checkpoint_registry_matches(registry_epoch))
        return SIMULATION_CHECKPOINT_VARIABLES_REJECTED;
    /* Checked native checkpoint work must be able to reject allocation
     * without entering the ordinary terminating safealloc macro path. */
    captured = (calloc)(1, sizeof(*captured) +
        variable_count * sizeof(*captured->variables));
    if(!captured) return SIMULATION_CHECKPOINT_ALLOCATION_FAILED;
    captured->variable_registry_epoch = registry_epoch;
    captured->variable_count = variable_count;

    /* Input establishes the stricter engine idle boundary before any script
     * storage is inspected. These operations invoke no scripts or callbacks,
     * so the same boundary holds until the complete owner is published. */
    result = SIMULATION_CHECKPOINT_INPUT_REJECTED;
    if(!native_input_checkpoint_capture(&captured->input)) goto failed;
    result = SIMULATION_CHECKPOINT_ENTITIES_REJECTED;
    if(!native_entity_checkpoint_capture(&captured->entities)) goto failed;
    result = SIMULATION_CHECKPOINT_WORLD_REJECTED;
    if(!native_world_checkpoint_capture(&captured->world)) goto failed;
    result = SIMULATION_CHECKPOINT_VARIABLES_REJECTED;
    if(registry_epoch && !simulation_checkpoint_registry_matches(registry_epoch))
        goto failed;
    for(index = 0; index < variable_count; ++index)
    {
        captured->variables[index].owner = variables[index];
        if(!Varlist_Checkpoint_Capture(&captured->variables[index].checkpoint,
            variables[index])) goto failed;
    }
    result = SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED;
    if(!Interpreter_Checkpoint_Capture(&captured->interpreters)) goto failed;
    result = SIMULATION_CHECKPOINT_RNG_REJECTED;
    if(!random_node_checkpoint_capture(&captured->random)) goto failed;
    result = SIMULATION_CHECKPOINT_VARIABLES_REJECTED;
    if(registry_epoch && !simulation_checkpoint_registry_matches(registry_epoch))
        goto failed;

    simulation_checkpoint_free(owner);
    *owner = captured;
    return SIMULATION_CHECKPOINT_OK;

failed:
    simulation_checkpoint_free(&captured);
    return result;
}

static e_simulation_checkpoint_result simulation_checkpoint_restore_manifest(
    const s_simulation_checkpoint *checkpoint, Varlist *const *variables,
    size_t variable_count, bool automatic)
{
    s_native_input_checkpoint_restore *input = NULL;
    s_native_entity_checkpoint_restore *entities = NULL;
    s_native_world_checkpoint_restore *world = NULL;
    s_interpreter_checkpoint_restore *interpreters = NULL;
    s_varlist_checkpoint_restore **prepared = NULL;
    e_simulation_checkpoint_result result;
    size_t index;

    if(!simulation_checkpoint_execution_allowed())
        return SIMULATION_CHECKPOINT_INPUT_REJECTED;
    if(!checkpoint || (checkpoint->variable_registry_epoch != 0) != automatic ||
       (!automatic && !simulation_checkpoint_manifest_valid(variables, variable_count)) ||
       variable_count != checkpoint->variable_count)
        return SIMULATION_CHECKPOINT_INVALID_ARGUMENT;
    if(automatic && !simulation_checkpoint_registry_matches(checkpoint->variable_registry_epoch))
        return SIMULATION_CHECKPOINT_VARIABLES_REJECTED;
    for(index = 0; index < variable_count; ++index)
    {
        /* Confirm the caller still supplies the enrolled live owners before
         * any component is allowed to examine its saved Varlist address. */
        if(variables[index] != checkpoint->variables[index].owner)
            return SIMULATION_CHECKPOINT_VARIABLES_REJECTED;
    }

    result = SIMULATION_CHECKPOINT_INPUT_REJECTED;
    if(!native_input_checkpoint_idle()) goto finished;
    result = SIMULATION_CHECKPOINT_ENTITIES_REJECTED;
    if(!native_entity_checkpoint_prepare(checkpoint->entities, &entities)) goto finished;
    result = SIMULATION_CHECKPOINT_WORLD_REJECTED;
    if(!native_world_checkpoint_prepare(checkpoint->world, &world)) goto finished;
    result = SIMULATION_CHECKPOINT_INPUT_REJECTED;
    if(!native_input_checkpoint_prepare_simulation(checkpoint->input, entities, world, &input)) goto finished;
    if(variable_count)
    {
        prepared = (calloc)(variable_count, sizeof(*prepared));
        if(!prepared)
        {
            result = SIMULATION_CHECKPOINT_ALLOCATION_FAILED;
            goto finished;
        }
    }
    result = SIMULATION_CHECKPOINT_VARIABLES_REJECTED;
    if(automatic && !simulation_checkpoint_registry_matches(checkpoint->variable_registry_epoch))
        goto finished;
    for(index = 0; index < variable_count; ++index)
    {
        if(!Varlist_Checkpoint_Prepare(checkpoint->variables[index].checkpoint,
            variables[index], &prepared[index])) goto finished;
    }
    result = SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED;
    if(!Interpreter_Checkpoint_Prepare(checkpoint->interpreters, &interpreters))
        goto finished;

    /*
     * Damon V. Caskey
     * 2026-12-02
     * No component has published yet. Revalidate the complete prepared set at
     * this boundary, including RNG whose immutable checkpoint is already its
     * replacement storage. Holding the idle engine thread through commit is
     * essential: validation is not a lock and these plans do not suspend a
     * running script. No live pointers into variable storage may be borrowed.
     */
    /* Registry validation precedes every retained-owner validation. Clear
     * unregisters before freeing outer storage; a stale automatic snapshot
     * therefore rejects without following its saved variable addresses. */
    result = SIMULATION_CHECKPOINT_VARIABLES_REJECTED;
    if(automatic && !simulation_checkpoint_registry_matches(checkpoint->variable_registry_epoch))
        goto finished;
    result = SIMULATION_CHECKPOINT_ENTITIES_REJECTED;
    if(!native_entity_checkpoint_validate(entities)) goto finished;
    result = SIMULATION_CHECKPOINT_WORLD_REJECTED;
    if(!native_world_checkpoint_validate(world)) goto finished;
    result = SIMULATION_CHECKPOINT_INPUT_REJECTED;
    if(!native_input_checkpoint_validate(input)) goto finished;
    result = SIMULATION_CHECKPOINT_VARIABLES_REJECTED;
    for(index = 0; index < variable_count; ++index)
        if(!Varlist_Checkpoint_Validate(prepared[index])) goto finished;
    result = SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED;
    if(!Interpreter_Checkpoint_Validate(interpreters)) goto finished;
    result = SIMULATION_CHECKPOINT_RNG_REJECTED;
    if(!random_node_checkpoint_validate(checkpoint->random)) goto finished;

    /* All remaining operations are infallible ownership transfers, copies
     * and releases. Never attempt recovery by restoring earlier components
     * a second time: that recovery could itself require failed allocation. */
    for(index = 0; index < variable_count; ++index)
        Varlist_Checkpoint_Commit(&prepared[index]);
    Interpreter_Checkpoint_Commit(&interpreters);
    random_node_checkpoint_commit(checkpoint->random);
    native_input_checkpoint_commit(&input);
    /* Input borrows both plans through its final validation/commit. Entity
     * command_time agrees with input's captured expiration. Publish world
     * values, including the clock, after consuming the input projection. */
    native_entity_checkpoint_commit(&entities);
    native_world_checkpoint_commit(&world);
    result = SIMULATION_CHECKPOINT_OK;

finished:
    if(prepared)
    {
        for(index = 0; index < variable_count; ++index)
            Varlist_Checkpoint_Discard(&prepared[index]);
        free(prepared);
    }
    Interpreter_Checkpoint_Discard(&interpreters);
    native_input_checkpoint_discard(&input);
    native_entity_checkpoint_discard(&entities);
    native_world_checkpoint_discard(&world);
    return result;
}

/*
 * Damon V. Caskey
 * 2026-12-02
 * The explicit APIs remain useful for isolated native owners. Engine-managed
 * continuation needs a complete inventory instead: shared compiled code does
 * not imply shared Script locals, and a caller-selected subset cannot prove
 * that every script-visible container participates. Enumerate initialized
 * owners without running scripts, then use the same atomic transaction.
 *
 * This array is temporary. Checkpoints retain their own ordered entries, and
 * bind the monotonic registry epoch so even create-then-free or same-address
 * reuse is rejected before an old owner can be inspected. Neither enumeration
 * nor publication changes registry membership or owner lifetimes.
 */
static e_simulation_checkpoint_result simulation_checkpoint_live_manifest(
    Varlist ***owner, size_t *count, uint64_t registry_epoch)
{
    Varlist **variables = NULL;
    size_t variable_count;

    if(!simulation_checkpoint_registry_matches(registry_epoch))
        return SIMULATION_CHECKPOINT_VARIABLES_REJECTED;
    variable_count = Varlist_Checkpoint_RegistryCount();
    if(variable_count > SIZE_MAX / sizeof(*variables) ||
       variable_count > (SIZE_MAX - sizeof(s_simulation_checkpoint)) /
           sizeof(s_simulation_checkpoint_variable) ||
       variable_count > SIZE_MAX / sizeof(s_varlist_checkpoint_restore *))
        return SIMULATION_CHECKPOINT_ALLOCATION_FAILED;
    if(variable_count)
    {
        variables = (calloc)(variable_count, sizeof(*variables));
        if(!variables) return SIMULATION_CHECKPOINT_ALLOCATION_FAILED;
    }
    if(!Varlist_Checkpoint_RegistryCopy(variables, variable_count, registry_epoch))
    {
        free(variables);
        return SIMULATION_CHECKPOINT_VARIABLES_REJECTED;
    }
    *owner = variables;
    *count = variable_count;
    return SIMULATION_CHECKPOINT_OK;
}

e_simulation_checkpoint_result simulation_checkpoint_capture(
    s_simulation_checkpoint **owner, Varlist *const *variables, size_t variable_count)
{
    return simulation_checkpoint_capture_manifest(owner, variables, variable_count, 0);
}

e_simulation_checkpoint_result simulation_checkpoint_restore(
    const s_simulation_checkpoint *checkpoint, Varlist *const *variables,
    size_t variable_count)
{
    return simulation_checkpoint_restore_manifest(checkpoint, variables, variable_count, false);
}

e_simulation_checkpoint_result simulation_checkpoint_capture_all(
    s_simulation_checkpoint **owner)
{
    Varlist **variables = NULL;
    size_t variable_count = 0;
    uint64_t registry_epoch;
    e_simulation_checkpoint_result result;

    if(!simulation_checkpoint_execution_allowed())
        return SIMULATION_CHECKPOINT_INPUT_REJECTED;
    if(!owner) return SIMULATION_CHECKPOINT_INVALID_ARGUMENT;
    if(!native_input_checkpoint_idle()) return SIMULATION_CHECKPOINT_INPUT_REJECTED;
    registry_epoch = Varlist_Checkpoint_RegistryEpoch();
    result = simulation_checkpoint_live_manifest(&variables, &variable_count, registry_epoch);
    if(result != SIMULATION_CHECKPOINT_OK) return result;
    result = simulation_checkpoint_capture_manifest(owner, variables, variable_count, registry_epoch);
    free(variables);
    return result;
}

e_simulation_checkpoint_result simulation_checkpoint_restore_all(
    const s_simulation_checkpoint *checkpoint)
{
    Varlist **variables = NULL;
    size_t variable_count = 0;
    e_simulation_checkpoint_result result;

    if(!simulation_checkpoint_execution_allowed())
        return SIMULATION_CHECKPOINT_INPUT_REJECTED;
    if(!checkpoint || !checkpoint->variable_registry_epoch)
        return SIMULATION_CHECKPOINT_INVALID_ARGUMENT;
    if(!native_input_checkpoint_idle()) return SIMULATION_CHECKPOINT_INPUT_REJECTED;
    result = simulation_checkpoint_live_manifest(&variables, &variable_count,
        checkpoint->variable_registry_epoch);
    if(result != SIMULATION_CHECKPOINT_OK) return result;
    result = simulation_checkpoint_restore_manifest(checkpoint, variables, variable_count, true);
    free(variables);
    return result;
}

const char *simulation_checkpoint_result_name(e_simulation_checkpoint_result result)
{
    switch(result)
    {
    case SIMULATION_CHECKPOINT_OK: return "success";
    case SIMULATION_CHECKPOINT_INVALID_ARGUMENT: return "invalid checkpoint owner or variable manifest";
    case SIMULATION_CHECKPOINT_ALLOCATION_FAILED: return "coordinator allocation failed";
    case SIMULATION_CHECKPOINT_INPUT_REJECTED: return "input checkpoint rejected";
    case SIMULATION_CHECKPOINT_VARIABLES_REJECTED: return "variable checkpoint rejected";
    case SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED: return "interpreter checkpoint rejected";
    case SIMULATION_CHECKPOINT_RNG_REJECTED: return "RNG checkpoint rejected";
    case SIMULATION_CHECKPOINT_ENTITIES_REJECTED: return "native entity checkpoint rejected";
    case SIMULATION_CHECKPOINT_WORLD_REJECTED: return "native world checkpoint rejected";
    default: return "unknown checkpoint result";
    }
}
