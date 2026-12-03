# Checkpoint-safe entity references

Script entity references now carry the identity of the entity that produced
them. [Variable checkpoints](script-variable-checkpoints.md),
[interpreter checkpoints](script-interpreter-checkpoints.md), and the
[simulation coordinator](simulation-checkpoints.md) accept these references
only while that same entity lifetime remains active.

This is an in-process reference policy for surviving entities. The separate
[native entity checkpoint](native-entity-checkpoints.md) now restores entity
fields within a fixed population/resource window. Level state, spawning and
destruction remain owned by the world. References
do not resurrect destroyed entities or make checkpoints portable across
processes or network peers.

## Identity and lifetime

The pool keeps reference identity separately from reusable entity memory:

| Field | Meaning | Changes when |
| --- | --- | --- |
| `pool_id` | Stable allocation slot, independent of active-list order | An allocation is assigned a different slot. |
| `unique_id` | Native spawn incarnation | The slot begins another spawn. Zero and `UINT64_MAX` are reserved. |
| `lifetime` | Monotonic, process-local active-reference identity | Spawn, reactivation, or reregistration begins another active lifetime. Zero means untagged or inactive. |

Pool growth and active-list compaction preserve valid references. Killing an
entity, bulk removal, clearing `exists`, unregistering its allocation, or
resetting the pool retires them. Turning `exists` back on produces a new
lifetime even though this operation preserves the native spawn ID. Registering
the same address after teardown also produces a new lifetime. The token
counter does not reset when the pool becomes empty.

Spawn IDs and reference tokens never wrap. Spawn-ID exhaustion stops before
overriding or clearing an existing entity. Failure to establish a new active
reference lifetime terminates with a diagnostic. The pool's checked API
preserves its previous registration on failure; the engine cannot continue a
spawn or activation without a valid identity.

Reference capture compares the candidate address with registered allocations
without dereferencing the candidate. Resolution checks the saved slot,
incarnation and lifetime before returning the current registered pointer.
Foreign pointers, interior pointers and stack copies cannot acquire a live
reference simply by containing plausible entity fields.

## Script representation

`ScriptVariant.vt` remains `VT_PTR`, preserving existing native signatures and
type queries. Its `reference_kind` selects entity or
[Varlist provenance](varlist-checkpoint-references.md); `entity_ref` records the
three entity identity fields. `SCRIPT_REFERENCE_ENTITY` identifies the entity
kind, whose lifetime must be nonzero and valid. Ordinary values have cleared
metadata. The packed variant is now 40 bytes, up from the previous 36-byte
entity-only form and original 12-byte untagged form. Native extensions must
rebuild against the updated header.

Known live entity producers use:

```c
HRESULT ScriptVariant_SetEntity(ScriptVariant *value, struct entity *entity);
```

This helper stamps identity when the reference enters script state. Null
produces a typed null pointer. Failure to capture a non-null active entity
returns `E_FAIL`, reports the error, and preserves the destination value.
Native getters propagate the failure; engine-created callback locals stop
with a diagnostic if their claimed-live entity cannot be registered.

Covered producers include live engine callback locals, `self`, player/entity
lookup, spawn/projectile/platform/target results, entity relationship getters,
mapped entity properties, binding targets, recursive-effect owners and live
meshmap callback `self`. Property maps mark entity-valued members separately
from Varlist-valued collections; other pointer kinds keep their existing
representation.

Producing a new reference scans the registered allocation directory; validating
an existing stamp resolves its slot directly without allocation. The added
identity checks are part of ordinary native entity-reference production and
use, as well as checkpoint operations.

Copying, assigning, returning, storing, or loading a tagged reference preserves
its original stamp. Copying a stale reference keeps it stale. Checkpoint
capture never classifies an existing raw pointer as an entity by looking up
its current address. That would lose the history needed to distinguish a dead
entity from a replacement already occupying its allocation.

Initialization, clearing and type changes clear provenance. Equality between
tagged references compares their slot, incarnation and lifetime, so two
incarnations at one address compare unequal. Tagged and untagged non-null
values do not compare equal merely because their addresses match. Tagged
reference text is `#entity:pool_id:unique_id:lifetime`; raw-pointer formatting
keeps its existing behavior. Pointer ordering remains a numeric error.

Both native-call dispatch paths validate every tagged argument before calling
native code. Passing a retired reference reports its argument position and
identity and fails before the native target runs. This check covers stale
entity arguments even when a native function uses the legacy `ptrVal` field.
It does not validate arbitrary untagged pointers or protect native code that
invalidates its own borrowed pointers during a nested callback.

## Checkpoint restoration

Capture accepts valid tagged entity/Varlist references and typed null pointers.
Other non-null pointer kinds remain unsupported. Restore checks current values and
saved references before staging replacements, then revalidates prepared
references before any coordinated commit. Retiring a saved entity cannot be
hidden by replacing every current variable with a scalar.

Variable plans retain their own stamped replacement values even after the
public checkpoint is freed. Interpreter plans retain the immutable snapshot.
Both reject final validation if a referenced entity retires after preparation.
Discarding either plan remains safe after pool teardown because references
own no entity memory.

The coordinator preserves its transaction boundary: rejected entity identity
leaves input, every enrolled container, compiled VM values and RNG unchanged.
Its existing result codes identify the rejecting component. Player input
ownership uses the same incarnation/lifetime tuple in addition to world-clock,
facing and other existing input guards.

Entity-owned variables also need a matching owner. Entity removal/reuse and
`exists` transitions renew their container lifetimes. Script initialization,
copy and clearing renew local-container identity even when bytecode remains
shared or values are retained. Property-based replacement of an entity's
variable or script collection renews both detached and attached containers.
Ordinary `Varlist_Cleanup()` continues to clear contents without changing
identity. Native callers changing ownership directly must honor these hooks
and provide valid live container objects.

## Compatibility boundaries

Several legacy values deliberately remain borrowed, untagged pointers:

- `onmodelcopy` receives a temporary copy of the old entity, outside the pool.
- `getentity()` can expose dormant allocated slots for ordinary enumeration.
- Legacy `getentityproperty(..., "collidedentity")` returns the address of an
  entity field; modern `ENTITY_PROPERTY_SPACE_OTHER` returns a tagged entity.
- Meshmap exit callbacks can inspect a retired entity; their borrowed `self`
  and the corresponding inactive `openborvariant("self")` remain untagged.

These compatibility values cannot enter a supported checkpoint as non-null
references. [Tagged arrays and variable collections](varlist-checkpoint-references.md)
now have a fixed-owner identity policy. Scripts, screens, files, input objects
and callback event tokens still need their own ownership policies. Numeric
resource handles keep their bits without recreating the resources they identify.

Native entity relationship fields remain raw pointers. A getter establishes
script provenance when it returns a live relationship; it cannot reconstruct
the earlier ownership history of a native field that was already stale.
General world restoration, relationships between native objects, entity
resurrection and repeated external effects remain separate work. Recording
formats, automatic checkpoint scheduling and netplay protocols are unchanged.

## Regression coverage

The existing production-backed runners cover this policy:

```sh
bash tests/run_entity_pool_tests.sh
bash tests/run_entity_property_script_tests.sh
bash tests/run_meshmap_event_runtime_tests.sh
bash tests/run_varlist_checkpoint_tests.sh
bash tests/run_interpreter_checkpoint_tests.sh
bash tests/run_native_input_checkpoint_tests.sh
bash tests/run_simulation_checkpoint_tests.sh
```

Cases include live aliases, retained native results and VM locals, same-address
reuse, deactivation/reactivation, pool recreation, foreign/interior pointers,
counter exhaustion, owner rebinding, both native dispatch paths, retirement
after prepare, and saved-reference rejection with scalar current state. The
combined fixture compares input, variables, VM values, RNG and forward-input
observations after late rejection. Allocation-failure sweeps remain enabled.
