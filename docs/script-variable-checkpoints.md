# Native script variable checkpoints

`Varlist` is the owned variable storage used by global variables, script local
variables, entity variables, and script arrays. Its native checkpoint captures
the indexed values and named entries of one existing container. Restoring that
checkpoint rewinds its contents, including changes to membership and length.

This component gives later script and world restoration an owned value-copying
boundary. It is C-only and does not run automatically during recording,
playback, input repetition, or a simulation tick.

## Captured state

| State | Behavior |
| --- | --- |
| Indexed values | Preserve the exact length, empty slots, variant types, and values. Restore removes later slots and recreates deleted slots. |
| Named variables | Own independent keys and values. Restore recreates deleted names, removes later names, and preserves the captured traversal order. |
| Named iteration | Preserve the current node position and the list's stored index. Capture and validation do not move the live cursor. |
| Strings | Own independent text bytes rather than string-cache handles. Restore creates fresh cache-backed strings with the captured text. |
| Numeric types | Preserve legacy integer, signed 64-bit integer, unsigned 64-bit integer, and decimal types without converting between them. |
| Empty and null values | Preserve `VT_EMPTY` and a typed null `VT_PTR` as distinct values. |
| Tagged entity references | Preserve the original slot, spawn incarnation and lifetime, requiring the referenced entity to remain active. |
| Tagged Varlist references | Preserve the original registered owner lifetime, including array aliases and cycles; target contents participate only when that owner is separately enrolled. |

Named lookup caches are rebuilt for the replacement storage. Internal node,
value, string-cache slot, and backing-array addresses are not stable across
restore. Native callers must release borrowed pointers into the container
before restoring and obtain fresh views afterward. The `Varlist` object itself
keeps its address and lifetime.

## Native interface

Declarations are in `engine/source/openborscript/config.h`:

```c
typedef struct s_varlist_checkpoint s_varlist_checkpoint;

bool Varlist_Checkpoint_Capture(
    s_varlist_checkpoint **owner, const Varlist *source);
bool Varlist_Checkpoint_Restore(
    const s_varlist_checkpoint *checkpoint, Varlist *destination);
void Varlist_Checkpoint_Free(s_varlist_checkpoint **owner);
```

Initialize the checkpoint owner to `NULL`. Capture makes a complete independent
copy before replacing an existing checkpoint in that owner slot. Failure leaves
the previous checkpoint and the live container unchanged.

```c
s_varlist_checkpoint *checkpoint = NULL;

/* Engine-thread boundary: no executing script or borrowed value pointers. */
if(Varlist_Checkpoint_Capture(&checkpoint, &global_var_list))
{
    /* Run work whose lasting variable state belongs to this container. */

    if(!Varlist_Checkpoint_Restore(checkpoint, &global_var_list))
    {
        /* Report incompatibility or allocation failure; values are unchanged. */
    }
}

Varlist_Checkpoint_Free(&checkpoint);
```

Restore first validates the destination and builds a complete replacement off
to the side. Only a successful construction replaces the live storage. Failed
validation or allocation leaves all destination values, membership, and cursor
unchanged. The checkpoint remains reusable after either success or failure.
Restoration can allocate; callers must handle a false result.

Free clears the caller's checkpoint pointer and accepts a null owner or an
already empty owner slot. Since checkpoint text is independently owned, freeing
the checkpoint remains safe after its source container or the script string
cache has been destroyed.

## Lifetime and compatibility

Restore requires the same live `Varlist` object and the same monotonic lifetime
assigned by `Varlist_Init()`. `Varlist_Clear()` retires that lifetime. Reusing the
same memory address for a new container does not make an old checkpoint valid.
The destination argument must point to a currently live object; this API is not
an allocator registry and cannot validate an arbitrary freed pointer.

Initialized owners now also join a live Varlist registry for the coordinator's
`simulation_checkpoint_capture_all()` / `simulation_checkpoint_restore_all()`
APIs. Those APIs check the registry generation before following saved owner
addresses. The individual component and explicit-manifest APIs retain their
existing valid-live-destination contract. Registry membership is native owner
metadata, not captured variable state: Init registers, Clear unregisters,
owner rebinding renews the generation, and Cleanup or successful value restore
preserves it. Private prepare storage never joins the live registry.

Entity removal, spawn reuse, and `exists` transitions explicitly renew the
affected entity and script-local container lifetimes. `Script_Init()`,
`Script_Copy()` and `Script_Clear()` renew script-context identity even when
local values are retained or compiled code remains shared. Rebinding an
entity's variable or script collection through property access renews the
detached and attached containers. Native owners must preserve the same
contract when changing ownership outside these supported paths.

Ordinary assignments, insertion, deletion, indexed resizing, and
`Varlist_Cleanup()` preserve the container lifetime and can be rewound.
`Varlist_Cleanup()` clears its contents without destroying the container.

Explicit `StrCache_Clear()` retires the string-cache lifetime and invalidates
existing checkpoints, including checkpoints containing only numeric values.
Reusing old string-cache indices does not revive them. Lazy allocation of the
first string, normal string replacement, and cache capacity growth keep that
lifetime. Lifetime exhaustion disables checkpoint operations without disabling
ordinary variable or string operations.

Both capture and restore require an engine-thread boundary supplied by the
caller, with no executing script, callback, concurrent variable access, or
borrowed container storage. These functions do not invoke scripts, poll input,
change world time, or enforce the engine's broader idle eligibility checks.

## Object references

[Tagged entity references](entity-checkpoint-references.md) are accepted while
their recorded pool slot, spawn incarnation and active lifetime still match.
Capture never upgrades a raw address. Restore validates current references and
the saved references it stages, then rechecks the staged values before commit.
The entity's fields are not captured or restored by this component.

[Tagged Varlist references](varlist-checkpoint-references.md) are also accepted
while their original initialized owner remains registered with the same
lifetime. Copies preserve identity, including references to self, shared
children and cyclic arrays. This component captures only its own container;
references do not implicitly capture the target's contents. Automatic
simulation capture enrolls every live target separately.

Other non-null `VT_PTR` values remain rejected, including raw array addresses,
scripts, screens, files, callback-only borrowed objects and untagged entity
addresses. Checkpoint capture never upgrades a raw pointer. Ordinary array
APIs can resolve a currently registered raw address without granting it
checkpoint provenance. Invalid variant types, unknown reference kinds,
malformed metadata and invalid string representations are rejected.

Numeric handles retain their exact bits without acquiring ownership of the
resource they identify. For example, restoring a saved RNG node ID still
requires the separate RNG registry and lifetime checks; it does not recreate
that generator or restore its state.

## Relationship to script continuation

Persistent script state is broader than these containers. Compiled interpreter
instruction values can survive between calls, and multiple script contexts can
share an interpreter. Imports introduce additional shared interpreter storage.
`Interpreter_Reset()` resets execution position and flags; it does not erase
every retained instruction value.

Consequently, restoring global, local, and entity Varlists does not by itself
restore an arbitrary script. The continuation test must identify every state
owner it uses. The regression fixture initializes its ordinary VM locals each
invocation and retains its lasting state in captured containers. It restores
those containers and the existing RNG checkpoint, then executes the same
compiled script again to compare the resulting sequence. The separate retained
VM-value case demonstrates the state that this component does not restore.

[Compiled interpreter checkpoints](script-interpreter-checkpoints.md) cover
the supported retained values of each unique live interpreter owner, including
shared imports. They restore existing instruction slots in place while these
container checkpoints restore the separate `Varlist` storage. The retained
VM-value regression remains a deliberate demonstration of what a container
checkpoint alone does not restore.

Owned heap objects and object references still need corresponding ownership
rules. Entity and level state, object creation/destruction, and repeated
external effects remain separate world-restoration responsibilities.

## Recording and other checkpoint components

[Input checkpoints and scoped input execution](player-input.md),
[RNG checkpoints](random-nodes.md), and
[compiled interpreter checkpoints](script-interpreter-checkpoints.md) remain
separate owners. Calling several component restores in succession does not
provide an atomic world restore: a later component can reject after an earlier
one succeeds. The [simulation checkpoint coordinator](simulation-checkpoints.md)
prepares and validates automatic complete enrollment or an explicit manifest
of these containers together
with input, [fixed-population native entity state](native-entity-checkpoints.md),
[fixed-level gameplay values](native-world-checkpoints.md), every compiled
interpreter and RNG, then commits all participating components without further
failure points. Matching external resources and stable outer
owner lifetimes remain the caller's responsibility. Automatic enrollment
includes entity variables and every distinct Script-local container. The
explicit API includes only the owners its caller supplies.

Controlled `OBORTICK` recordings still contain input rather than world or
script snapshots. This change adds no recording format, module-facing
checkpoint command, network protocol, or full world replay API.

## Regression coverage

Run `bash tests/run_varlist_checkpoint_tests.sh` for the production-backed
container and compiled-script tests. The fixture checks owned text, exact
types, membership and iteration restoration, stale lifetimes, unsupported
references, repeated restoration, and failures during capture and replacement
construction. It uses the real parser, interpreter, variable functions, list,
string cache, and random generator; host-only services are fixture-provided.

The runner accepts the standard `OPENBOR_TEST_CFLAGS`,
`OPENBOR_TEST_LDFLAGS`, and `OPENBOR_TEST_SDL_CFLAGS` overrides. Sanitizer runs
can use `OPENBOR_TEST_LEGACY_PACKED_ALIGNMENT=1` to exclude only the existing
packed-parser alignment accesses in `ParserSet.c` and `pp_parser.c`, while
keeping the checkpoint, list, and string ownership paths instrumented.
