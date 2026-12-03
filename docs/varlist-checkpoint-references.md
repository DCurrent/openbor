# Checkpoint-safe script array references

Script arrays and entity variable collections now produce `VT_PTR` values
with a Varlist lifetime token. Variable and interpreter checkpoints accept
these references while the original initialized owner remains live. Combined
with [automatic variable enrollment](simulation-checkpoints.md#automatic-variable-ownership),
this permits nested arrays, shared aliases and cycles within a fixed set of
surviving owners.

This is an in-process identity policy. It does not recreate freed arrays,
rebind owners, serialize a heap for network transfer or expand the fixed-world
contract of the simulation coordinator.

## Identity and representation

Each initialized `Varlist` already has a process-local, monotonic
`checkpoint_lifetime` and belongs to the live owner registry. The reference
stores that lifetime separately from `ptrVal`. Validation searches the trusted
registry for the token, then compares the resolved live owner with the saved
address. It never dereferences the saved address to determine whether that
address is still an array.

| Value | Reference metadata | Checkpoint admission |
| --- | --- | --- |
| Tagged entity | `SCRIPT_REFERENCE_ENTITY` and pool slot/incarnation/lifetime | Requires the original active entity identity. |
| Tagged Varlist | `SCRIPT_REFERENCE_VARLIST` and owner lifetime | Requires the original registered Varlist identity. |
| Typed null pointer | `SCRIPT_REFERENCE_NONE`, cleared metadata and null address | Supported as a distinct `VT_PTR` value. |
| Non-null raw pointer | `SCRIPT_REFERENCE_NONE` and cleared metadata | Unsupported, even if its address currently matches a live owner. |
| Unknown kind or malformed metadata | Invalid reference representation | Rejected before native dispatch and checkpoint publication. |

The packed `ScriptVariant` now contains an explicit 32-bit `reference_kind`
and a union of entity/Varlist identity fields. Its size increases from 36 to
40 bytes. All native code and extensions using this structure must rebuild
against the same header; script-facing type queries still report `VT_PTR`.
Raw structure bytes are not a persistence or network format.

The native helpers are declared in `ScriptVariant.h`:

```c
HRESULT ScriptVariant_SetVarlist(ScriptVariant *value, struct s_varlist *owner);
bool ScriptVariant_IsVarlistReference(const ScriptVariant *value);
struct s_varlist *ScriptVariant_GetVarlist(const ScriptVariant *value);
bool ScriptVariant_ValidateReference(const ScriptVariant *value);
```

`SetVarlist()` stamps an initialized, registered owner. Null produces an
ordinary typed null. Failure to identify a non-null owner preserves the
destination value. Producers must propagate that failure rather than return
an untagged replacement. The low-level capture, resolve and registered-address
lookup helpers are declared in `openborscript/varlist_reference.h`; registry
implementation is independent of snapshot allocation and reconstruction.

## Production and ordinary use

`array()` initializes and registers its owner before publishing the tagged
result. `get_entity_property(..., ENTITY_PROPERTY_ENTVAR_COLLECTION)` uses the
same representation for an entity's variable collection. Assignment, copies,
stored-value getters and retained interpreter results preserve the original
kind and token. Copying a retired reference keeps it retired.

Array access, traversal and mutation APIs resolve their argument before
reading array storage. Stale references, wrong reference kinds and unregistered
addresses fail that lookup. Direct native calls to `isarray()` report false
for those values. Compiled script calls carrying stale or malformed tagged
arguments fail in the shared dispatcher before `isarray()` is invoked; it is
not a script-level recovery probe for a retired tagged handle.
`free()` validates a tagged handle before searching the script heap, so an old
handle cannot free a replacement that happens to occupy the same address.
Both interpreter native-call dispatch paths validate reference arguments
before invoking the target function.

For compatibility, ordinary array APIs can accept a legacy raw address that
currently appears in the live Varlist registry. This is only an address check;
it does not stamp the argument, recover its original lifetime or make the raw
value eligible for checkpoint capture. Native extensions should produce new
script-visible array handles with `SetVarlist()`.

Registry lookup currently scans the live owner list without allocating.
Reference checks therefore add work proportional to the number of live
containers, including ordinary native array access. The lifetime policy takes
priority over using an unvalidated address as a shortcut; performance for
large module heaps requires separate measurement.

Equality compares reference kinds and recorded identities. Shared handles to
one owner compare equal; another lifetime at the same address compares unequal.
Tagged and untagged values do not compare equal merely because addresses
match. Varlist reference text is `#varlist:lifetime`, without exposing an
allocator address. Retired tagged references remain logically non-null;
Boolean conversion or equality does not validate or revive them. Explicit
initialization, clearing and type changes remove reference metadata.

## Graphs and ownership scope

Automatic simulation capture enumerates every live container once, regardless
of reachability. Each container's saved values can include references to other
enrolled owners. Those references are graph edges, while the separate Varlist
checkpoints own each node's captured contents. This supports a global variable
holding an array, that array holding a child, multiple aliases to the child,
and edges back to either owner.

No recursive graph cloning is needed. Self-references and mutual cycles do not
cause infinite traversal or duplicate owner snapshots. All replacement
contents are prepared before publication, while the outer Varlist objects
retain their addresses and identities. The coordinator then commits the
prepared containers and interpreter values together with input, entity state,
gameplay state and RNG.

Individual Varlist checkpoints and the explicit-manifest simulation API keep
their selected scope. Saving a reference validates its target's lifetime but
does not enroll or restore the target's contents. Explicit callers must list
every required owner themselves; interpreter capture alone also does not
capture array contents. Use `simulation_checkpoint_capture_all()` and
`simulation_checkpoint_restore_all()` when complete enrollment is required.

## Retirement and atomic rejection

| Operation | Effect on existing references and snapshots |
| --- | --- |
| Set, insert, delete, resize or change named cursor | Keeps owner identity; captured contents can be restored. |
| `Varlist_Cleanup()` | Clears contents but keeps identity and registry membership. |
| `Varlist_Clear()` followed by free | Removes the owner before releasing storage; retained references become stale. |
| Reinitialization at the same address | Assigns a new lifetime; old references remain stale. |
| Entity/script owner rebinding or lifecycle renewal | Changes the affected container lifetime and registry generation. |
| Create then destroy a temporary owner | Changes the registry generation; an earlier automatic snapshot remains invalid. |
| Lifetime counter exhaustion | Tokens never wrap; an owner without a valid token cannot produce a tagged handle. Checkpoint admission fails closed. |

Checkpoint capture, preparation and final validation inspect current values,
saved references and staged replacement references. Clearing a current global
or VM slot cannot hide a dead reference retained by its snapshot. Retirement
after preparation invalidates the plan before any coordinated publication.
Discarding a plan or freeing a checkpoint does not dereference the referenced
owner and remains safe after its teardown.

The existing engine-thread idle boundary still applies. No script, callback,
allocation-driven owner mutation or concurrent access may change lifetimes
between final validation and commit. Snapshot references do not retain owners
or extend their lifetimes. Native code must keep the Init/Clear/BeginLifetime
contract and must release borrowed backing-storage pointers before restore.

Creation/destruction during the continuation remains outside automatic
restoration, even when every retained reference is cleared before restore.
Entity spawning/removal, interpreter compilation, RNG registry changes,
unsupported pointer kinds and external effects retain their existing guards.

## Regression coverage

Production-backed suites cover the representation and graph contract:

```sh
bash tests/run_varlist_checkpoint_tests.sh
bash tests/run_interpreter_checkpoint_tests.sh
bash tests/run_entity_property_script_tests.sh
bash tests/run_simulation_checkpoint_tests.sh
```

Coverage includes copied identities, same-address reuse, actual owner free,
rebinding, unknown tags, saved references after current values become scalars,
retirement after preparation and both native dispatch paths. Coordinated
continuation checks nested/shared/self/mutual array references and retained VM
values. Capture and restore allocation-failure sweeps verify that rejection
preserves every participating live component and the previous checkpoint.
The `all_arrays` mode exercises production array operations and native free
validation directly.
