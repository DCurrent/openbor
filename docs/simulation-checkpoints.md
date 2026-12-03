# Coordinated entity, input, script and RNG checkpoints

The C-only `s_simulation_checkpoint` owner restores native entity state, native/applied input,
explicitly enrolled script variable containers, all retained compiled
interpreter state, and every RNG node as one transaction. Declarations are in
`engine/source/simulation_checkpoint.h`.

This is a component checkpoint at an idle engine boundary. Its caller still
owns the matching external world, clocks and effects. Native entities are
included within the fixed-population and resource contract below. Recording,
playback and ordinary simulation do not call it automatically. There is no new
script command, recording format or network protocol.

## Owned state

| Component | Included state | Identity requirement |
| --- | --- | --- |
| Native and applied input | Player queues, mapping/admission state, action masks, command history, pending native opportunities and hold bookkeeping | Existing input registrations, context lifetime and native world guards must match. |
| Native entities | Inline simulation values, relationships, owned defense/offense/drawmethod/item/recursive values, shared animation counters, attack-ID frontier and native actor globals | Same complete population, traversal order, incarnation/lifetimes and resource generation. |
| Variable manifest | Exact indexed and named values, types, strings, membership, order and cursors for each enrolled `Varlist` | Same ordered set of initialized containers, their lifetimes and their unchanged outer owners. |
| Compiled interpreters | Retained instruction values, locals, parameters, call results, temporaries and idle control state across all registered compiled owners | Same compiled-owner registry epoch and string-cache lifetime. |
| RNG | Gameplay, audio and every creator node's state | Same registry lifetime, allocation frontier and live node IDs. |

Each component retains the scope and restrictions documented in
[native input checkpoints](player-input.md#engine-native-input-checkpoints),
[native entity checkpoints](native-entity-checkpoints.md),
[variable checkpoints](script-variable-checkpoints.md),
[interpreter checkpoints](script-interpreter-checkpoints.md), and
[RNG checkpoints](random-nodes.md#native-rng-checkpoints).

## Explicit variable ownership

Capture and restore take `Varlist *const *variables` and `size_t variable_count`.
This is an ordered manifest of distinct, valid, live container objects. The
coordinator copies the entries on capture; it does not retain the caller's
array. Restore requires the same entries in the same order. Zero entries with
a null array are valid and still checkpoint native entities, input, interpreters and RNG.
Null entries, duplicate destinations and unrepresentable counts are rejected.

There is no registry of all live `Varlist` owners. The caller must enroll every
container needed by its continuation, including globals and each relevant
script context. `Script_Copy()` can share one compiled interpreter while
retaining separate local containers. Capturing the interpreter does not enroll
those containers automatically. Unlisted containers remain outside the
transaction and outside any repeatability guarantee.

The manifest is also an ownership contract. The caller must retain the actual
outer owners throughout the supported window and supply live objects at
restore. `Varlist_Clear()` and reinitialization invalidate a container's
checkpoint, but ordinary `Varlist_Cleanup()` preserves its lifetime. Entity
removal/reuse, `exists` transitions, script-context changes and supported
variable/script collection rebinding now explicitly renew the affected
container lifetimes. These guards reject restoration into repurposed storage;
they do not recreate its old owner. Native owners must preserve the same
contract and supply currently live objects. Arbitrary ownership changes or
freed pointers cannot be inferred from a manifest address.

Successful restoration replaces variable backing storage. The `Varlist`
object retains its address, while borrowed value pointers, list nodes and
string views must be released before the operation. Compiled interpreter
values are restored in place so their compiled operand links remain valid.

## Transaction behavior

Capture builds a complete independent owner and publishes it only after all
five component captures succeed. Failure preserves both the previous owner
and the live state. Checkpoints remain reusable after successful restore.
Freeing it clears the caller's pointer and remains safe after source teardown.

Restore follows one uninterrupted engine-thread operation:

1. Validate the caller's manifest and the input execution boundary.
2. Prepare an entity plan, input queues against that proposed entity state,
   variable storage and interpreter values.
3. Validate every prepared component and the saved RNG registry together.
4. Commit variable values, interpreter values, RNG, input and entities without further
   allocation, scripts, host callbacks or recoverable failure points.
5. Release the temporary preparation owners.

No participating live value is published during preparation. If any component
rejects, all prepared work is discarded and every participating logical state
remains unchanged. Preparation may grow string-cache capacity or change its
unused-slot bookkeeping; existing live strings and their references remain
unchanged. Cache capacity is not simulation state.

Individual `*_Restore` APIs retain their existing behavior. Calling them in
sequence still does not form a combined transaction. The coordinator uses
their native prepare/validate/commit/discard interfaces to keep all fallible
work before the first live-state write. RNG's immutable checkpoint already
owns its replacement values, so its validation and commit need no extra
allocation. Existing individual input restore keeps its allocation-free path
when current queue capacity is sufficient; coordinated restore additionally
allocates short-lived plan metadata.

The internal plans are not asynchronous work requests or suspended execution
contexts. They require the same idle thread and stable owner lifetimes from
preparation through final validation and commit. Native input plans also
borrow their immutable checkpoint, which must remain alive until the plan is
committed or discarded. The coordinator satisfies these requirements within
one call. Entity plans retain their immutable snapshot independently. An
entity-aware input plan borrows its entity plan until input commit/discard;
the coordinator commits input before consuming the entity plan.

## Eligibility and world boundary

Invoke capture and restore on the engine thread outside `update()`, script
evaluation and callbacks, with no concurrent compiler/runtime access and no
borrowed mutable storage. Native input's controlled-live, gameplay, lifetime
and attachment rules apply. Active recording/playback sessions, paused or
transitioning contexts, foreign registrations and active repeat scopes remain
ineligible. Interpreter evaluation guards also cover direct evaluation entry
points; a script's ordinary reset flag alone does not establish idleness.
Checkpoint requests inside a repeated-input scope also mark that scope failed,
even if the request has invalid arguments or its caller ignores the rejection.

[Tagged entity references](entity-checkpoint-references.md) are supported while
their production-time pool slot, spawn incarnation and active lifetime remain
valid. Saved, staged and current references all participate in validation,
including retained interpreter temporaries and call results. Other non-null
`VT_PTR` values remain unsupported, including raw entity addresses, arrays,
scripts, screens, input objects and callback-only tokens. `VT_EMPTY` and typed
null pointers retain their distinct types. Numeric handles retain their exact
bits without gaining ownership of their resources.

Creating, destroying or recompiling an interpreter invalidates the registry
epoch. Creating or destroying an RNG node, or clearing its registry,
invalidates the RNG checkpoint. Cache teardown invalidates script-value
checkpoints. These operations remain valid in ordinary execution; they place
a continuation outside this checkpoint's supported window.

The native entity component requires the complete fixed population and resource
window described in [its contract](native-entity-checkpoints.md). Transient
spawn/removal, resource replacement and unsupported asset edits invalidate it.
Meshmap worlds, waypoint buffers and unsupported metadata remain ineligible.

Native input still requires the captured clock, level/set and player entity
associations. The world owner must establish that external state before calling
the coordinator. Facing, shared `stalltime` and overlapping `command_time` are
validated against the prepared entity image and restored within the transaction.
Standalone input restore keeps its original live-facing/timer requirements.
These guards do not certify complete world equality. No rollback of separate
world preparation is provided when the transaction rejects.

Forward input collection, queued future packets, timeline identities,
recording ownership and event-token lifetimes are not rewound. Restoring audio
RNG changes future draws; it does not undo submitted sounds. Repeated execution
must still use the scoped input policy and provide policies for any additional
world, audio, file or other external effects.

## Native API and failure handling

```c
e_simulation_checkpoint_result simulation_checkpoint_capture(
    s_simulation_checkpoint **owner,
    Varlist *const *variables, size_t variable_count);

e_simulation_checkpoint_result simulation_checkpoint_restore(
    const s_simulation_checkpoint *checkpoint,
    Varlist *const *variables, size_t variable_count);

void simulation_checkpoint_free(s_simulation_checkpoint **owner);
const char *simulation_checkpoint_result_name(
    e_simulation_checkpoint_result result);
```

Initialize the owner to `NULL`. Compare results explicitly with
`SIMULATION_CHECKPOINT_OK`, whose value is zero. Treating the result as a
Boolean would invert success. Do not continue repeated simulation after a
rejected restore.

| Result | Meaning |
| --- | --- |
| `SIMULATION_CHECKPOINT_OK` | Every component was captured or committed successfully. |
| `SIMULATION_CHECKPOINT_INVALID_ARGUMENT` | Missing owner/checkpoint, invalid manifest shape, duplicate/null entries or mismatched container count. |
| `SIMULATION_CHECKPOINT_ALLOCATION_FAILED` | Allocation for the coordinator or its preparation array failed. |
| `SIMULATION_CHECKPOINT_INPUT_REJECTED` | Native/applied input rejected eligibility, world/lifetime compatibility or component allocation. |
| `SIMULATION_CHECKPOINT_VARIABLES_REJECTED` | The manifest owners changed, or a container rejected its lifetime, values or staging allocation. |
| `SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED` | Compiled owners rejected their registry, execution boundary, values or staging allocation. |
| `SIMULATION_CHECKPOINT_RNG_REJECTED` | RNG capture allocation failed or the saved registry no longer matches. |
| `SIMULATION_CHECKPOINT_ENTITIES_REJECTED` | Fixed population, resources, references or native entity capture/plan allocation were rejected. |

The component result identifies the failing domain, not a finer allocator or
lifetime diagnosis. `simulation_checkpoint_result_name()` supplies a static
diagnostic string without allocating. The caller decides whether to abandon
the attempted continuation or shut down; it must never use a failed restore
as if the checkpoint had been applied.

## Regression coverage

Run `bash tests/run_simulation_checkpoint_tests.sh`. The combined fixture uses
the production entity checkpoint, native movement/animation/damage/action/binding
functions, native/applied input code, compiler/interpreter, variable containers,
RNG and coordinator. It supplies the platform services and a small
explicitly owned test world. This is not a complete SDL game session or a
general world rollback test.

The regression captures after an input prefix, executes supplied continuation
ticks through compiled callbacks, restores, and repeats. Canonical component
observations and callback traces are compared after each tick, including exact
variant types and string contents. Addresses, padding and string-cache slot
numbers are not logical-state comparisons. Short-circuit expressions exercise
conditional RNG draws during the repeated compiled execution.

The external-world helper rewinds only `_time` and player score/lives; native
entity fields are restored exclusively by the entity checkpoint. The
`entity_plans` mode verifies that preparation publishes nothing, retains its
snapshot safely, and rejects mismatched entity/input projections.

Allocation failures and incompatible lifetimes must preserve every live
component and the previous captured owner. The fixture also checks manifest
errors, active execution, pointer rejection, forward input preservation and
the repeat policy's host-effect boundaries. The focused component suites
remain necessary for their detailed storage and lifecycle contracts.

## Further world integration

Entity reference identity and native state now provide a guarded checkpoint for
surviving entities. The next expansion still requires complete world ownership,
creation/destruction policies, additional object-reference kinds and
repeated-effect handling. References alone do not restore entity fields;
neither component resurrects a retired incarnation. Raw addresses never gain identity merely
because they currently match a registered allocation.

The `entities` regression mode exercises successful tagged-reference
continuation and late variable/VM rejection after entity retirement or reuse.
It compares every participating domain and forward-input observations on
failure, including when all current references have been replaced by scalars.
