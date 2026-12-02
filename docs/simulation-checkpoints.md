# Coordinated input, script and RNG checkpoints

The C-only `s_simulation_checkpoint` owner restores native/applied input,
explicitly enrolled script variable containers, all retained compiled
interpreter state, and every RNG node as one transaction. Declarations are in
`engine/source/simulation_checkpoint.h`.

This is a component checkpoint at an idle engine boundary. Its caller still
owns the matching world, entity state, clocks and external effects. Recording,
playback and ordinary simulation do not call it automatically. There is no new
script command, recording format or network protocol.

## Owned state

| Component | Included state | Identity requirement |
| --- | --- | --- |
| Native and applied input | Player queues, mapping/admission state, action masks, command history, pending native opportunities and hold bookkeeping | Existing input registrations, context lifetime and native world guards must match. |
| Variable manifest | Exact indexed and named values, types, strings, membership, order and cursors for each enrolled `Varlist` | Same ordered set of initialized containers, their lifetimes and their unchanged outer owners. |
| Compiled interpreters | Retained instruction values, locals, parameters, call results, temporaries and idle control state across all registered compiled owners | Same compiled-owner registry epoch and string-cache lifetime. |
| RNG | Gameplay, audio and every creator node's state | Same registry lifetime, allocation frontier and live node IDs. |

Each component retains the scope and restrictions documented in
[native input checkpoints](player-input.md#engine-native-input-checkpoints),
[variable checkpoints](script-variable-checkpoints.md),
[interpreter checkpoints](script-interpreter-checkpoints.md), and
[RNG checkpoints](random-nodes.md#native-rng-checkpoints).

## Explicit variable ownership

Capture and restore take `Varlist *const *variables` and `size_t variable_count`.
This is an ordered manifest of distinct, valid, live container objects. The
coordinator copies the entries on capture; it does not retain the caller's
array. Restore requires the same entries in the same order. Zero entries with
a null array are valid and still checkpoint input, interpreters and RNG.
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
four component captures succeed. Failure preserves both the previous owner
and the live state. Checkpoints remain reusable after successful restore.
Freeing it clears the caller's pointer and remains safe after source teardown.

Restore follows one uninterrupted engine-thread operation:

1. Validate the caller's manifest and the input execution boundary.
2. Prepare replacement input queues, variable storage and interpreter values.
3. Validate every prepared component and the saved RNG registry together.
4. Commit variable values, interpreter values, RNG and input without further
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
one call.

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

Native input requires the captured clock, level/set, player entity identities,
facing and shared `stalltime` to match before restore. It does not restore those
values. The world owner must establish them before calling the coordinator.
Those guards check immediate input dependencies, not complete world equality.
No rollback of that separate world preparation is provided when this
transaction rejects.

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

The component result identifies the failing domain, not a finer allocator or
lifetime diagnosis. `simulation_checkpoint_result_name()` supplies a static
diagnostic string without allocating. The caller decides whether to abandon
the attempted continuation or shut down; it must never use a failed restore
as if the checkpoint had been applied.

## Regression coverage

Run `bash tests/run_simulation_checkpoint_tests.sh`. The combined fixture uses
the production native/applied input code, compiler/interpreter, variable
containers, RNG and coordinator. It supplies the platform services and a small
explicitly owned test world. This is not a complete SDL game session or a
general entity/world rollback test.

The regression captures after an input prefix, executes supplied continuation
ticks through compiled callbacks, restores, and repeats. Canonical component
observations and callback traces are compared after each tick, including exact
variant types and string contents. Addresses, padding and string-cache slot
numbers are not logical-state comparisons. Short-circuit expressions exercise
conditional RNG draws during the repeated compiled execution.

Allocation failures and incompatible lifetimes must preserve every live
component and the previous captured owner. The fixture also checks manifest
errors, active execution, pointer rejection, forward input preservation and
the repeat policy's host-effect boundaries. The focused component suites
remain necessary for their detailed storage and lifecycle contracts.

## Further world integration

Entity reference identity now provides a guarded connection to surviving
entities. The next expansion still requires entity/world state ownership,
creation/destruction policies, additional object-reference kinds and
repeated-effect handling. Restoring a reference does not restore entity fields
or resurrect a retired incarnation. Raw addresses never gain identity merely
because they currently match a registered allocation.

The `entities` regression mode exercises successful tagged-reference
continuation and late variable/VM rejection after entity retirement or reuse.
It compares every participating domain and forward-input observations on
failure, including when all current references have been replaced by scalars.
