# Random nodes

Random nodes give native systems and creator scripts separate instances of the
existing OpenBOR random generator. Each node has an unsigned 64-bit ID and an
unsigned 64-bit current state. Every instance uses the same algorithm: equal
states produce equal sequences. Drawing from one node advances only that node.

Existing script `rand()` and `srand(seed)` keep their signatures, conversion
rules, and gameplay generator. The new `random_node_*` functions provide
explicit node access without changing that legacy interface.

## Named native nodes

Use `openborconstant()` to obtain native IDs and the allocation-failure value.
Constants and IDs returned by the new API use the unsigned 64-bit script type.

| Constant | Value | Meaning |
| --- | --- | --- |
| `RANDOM_NODE_NONE` | `0` | No node. Returned when creation cannot allocate storage or another identity. |
| `RANDOM_NODE_GAMEPLAY` | `1` | Permanent gameplay node, shared with native `rand32()`/`randf()` and script `rand()`/`srand()`. |
| `RANDOM_NODE_AUDIO` | `2` | Permanent audio node, used by native sample-slot selection and sample chance rolls. |

`RANDOM_NODE_DEFAULT_SEED` is the unsigned 64-bit value `1234567890`. It is the
initial native state and a convenience for explicit creator initialization,
not a node ID. Both native nodes initially use this state. Native nodes are
readable and reseedable but cannot be destroyed.

## Script functions

Every ID, seed, and state argument must be a nonnegative integer. Legacy signed
32-bit integers, signed 64-bit integers, and unsigned 64-bit integers are
accepted when their value fits `0` through `18446744073709551615`. Decimal,
string, pointer, empty, and negative values are rejected; there is no implicit
truncation or conversion from decimal. Wrong argument counts are also errors.

| Function | Result and behavior |
| --- | --- |
| `random_node_create(seed)` | Create a node with exactly the supplied initial state. Return its unsigned 64-bit ID, or `RANDOM_NODE_NONE` on allocation or identity exhaustion. Creation does not draw from any existing node. |
| `random_node_destroy(id)` | Return integer `1` after destroying a creator node. Return `0` for a native node, missing node, or `RANDOM_NODE_NONE`. |
| `random_node_next(id)` | Advance one existing node and return its next value in `0` through `4294967295`, stored as an unsigned 64-bit integer. Missing nodes, including `RANDOM_NODE_NONE`, cause a script error. |
| `random_node_get_state(id)` | Return the node's current unsigned 64-bit state without advancing it. Missing nodes cause a script error. |
| `random_node_set_state(id, state)` | Replace one existing node's current state and return integer `1`. Return `0` when the node does not exist. Native nodes can be changed. |

Malformed arguments cause a script error in every function, including those
whose normal result is Boolean. Validation completes before node storage or
state changes. Missing-node operations never fall back to gameplay and never
create a replacement node.

The state is the exact continuation point, not a saved copy of the original
seed. Restoring it and making the same subsequent draws reproduces that node's
sequence while the node still exists.

```c
void main()
{
    void none = openborconstant("RANDOM_NODE_NONE");
    void node = random_node_create(123456789);
    void saved_state;
    void first;
    void repeated;

    if(node == none)
    {
        return;
    }

    saved_state = random_node_get_state(node);
    first = random_node_next(node);
    random_node_set_state(node, saved_state);
    repeated = random_node_next(node);

    // first and repeated are equal. Keep IDs and states as integer values.
    random_node_destroy(node);
}
```

For shared use, retain the returned ID in an appropriate script variable and
destroy the node only when every user has finished. Copying an ID creates
another reference to the same node; it does not duplicate the generator.
Creating two nodes with the same seed gives separate instances with the same
initial sequence.

## Legacy behavior and native integration

Script `rand()` still returns a signed 32-bit integer. Its negative results are
unchanged when the generated bit pattern has its high bit set. In contrast,
`random_node_next()` returns the unsigned value in a 64-bit integer. These
representations are deliberately different; changing an existing `rand()` call
can therefore change comparisons and arithmetic even when it draws the same
gameplay bits.

Script `srand(seed)` retains its signed 32-bit conversion, including negative
seeds. It continues to seed native gameplay as well as later script `rand()`
calls. Full-width nonnegative state assignment uses
`random_node_set_state(openborconstant("RANDOM_NODE_GAMEPLAY"), state)`.
Changing gameplay state through either interface affects the shared gameplay
node, not the audio node or creator nodes.

Native sample-slot selection and chance rolls now draw from `RANDOM_NODE_AUDIO`.
They no longer consume gameplay values. This deliberately changes random
sequences compared with older builds whose audio work used the gameplay
generator. Gameplay calls retain the existing algorithm. Runs containing those
older audio calls are not expected to match the old interleaved sequence.
Audio state can be managed
explicitly with the named node when reproducible audio selection is required.

## Lifetime

Creator nodes belong to the script runtime and survive level transitions,
individual script cleanup, and clearing script variables. Explicit destruction
removes one live creator node while retaining registry capacity for reuse.
Bulk cleanup releases that capacity. Engine shutdown removes any remaining
creator nodes and releases registry storage after script teardown callbacks
finish. Native nodes remain permanent.

Creator IDs are assigned monotonically from `3` and are not reused after
destruction or bulk cleanup. Retaining an old ID cannot accidentally refer to
replacement storage. IDs are engine-assigned runtime identities; loading an ID
from a previous run does not recreate that node. Generic script `free()` does
not own these IDs; use `random_node_destroy()`.

## Native RNG checkpoints

The C-only `s_random_node_checkpoint` owner captures gameplay, audio, and every
live creator node's current state. It also owns the creator ID list and records
the allocation frontier and registry lifetime as compatibility guards. Restore
requires the same lifetime, allocation frontier, live node count, and IDs.
These guards preserve node identity; they do not establish matching world or
script state.

Initialize the owner pointer to `NULL` and release it with its dedicated free
function. Declarations are in `engine/source/randlib/rand32.h`:

```c
s_random_node_checkpoint *checkpoint = NULL;
if(random_node_checkpoint_capture(&checkpoint))
{
    /* Draw from or reseed existing nodes, leaving their lifetimes intact. */
    if(!random_node_checkpoint_restore(checkpoint))
    {
        /* Report incompatibility. Every live RNG remains unchanged. */
    }
}
random_node_checkpoint_free(&checkpoint);
```

Capture makes an independent owned copy and replaces an existing checkpoint
only after that copy is complete. Failed capture preserves the previous owner.
Capture never advances or reseeds a node. Restore checks every compatibility
guard before changing any state, then restores all saved states without
allocation. Failed restore leaves gameplay, audio, and every creator state
unchanged. Free accepts a null owner, clears the caller's pointer, and remains
safe after registry cleanup.

Draws and reseeding do not invalidate a checkpoint. Successful node creation
or destruction does, even if a newly created node is immediately destroyed and
the live ID list again looks the same. Every `random_node_clear_dynamic()` call
ends the captured lifetime, including cleanup of an already empty registry.
Failed creation or destruction leaves checkpoint compatibility unchanged.
Lifecycle identity exhaustion disables checkpoint capture and restore while
ordinary node operations continue.

Keep generator membership stable across a guarded capture/restore window,
typically by creating reusable nodes during initialization. Ordinary runtime
creation and destruction remain allowed; stable membership is a checkpoint
compatibility condition, not a new script restriction.

Restore does not recreate destroyed nodes, remove later allocations, or rewind
the next ID. The recorded IDs, count, frontier, and lifetime are requirements
on the live registry. Full rollback across creation or destruction still needs
coordinated registry membership, allocator identity, and script-reference
restoration alongside the rest of the world.

### Audio state and world integration

The checkpoint restores `RANDOM_NODE_AUDIO` like every other node. This changes
future random draws only. Existing channels keep their saved chance rolls,
delays, playback positions, and playback identities; already submitted or heard
sounds are not undone. Mixer admission depends on resources and can skip a
chance draw, so matching audio RNG state alone does not guarantee identical
playback. Audio effects still need their own repeated-execution policy.

Capture and restore run on the engine thread at a quiescent boundary supplied
by the caller. They neither invoke callbacks nor enforce engine world, script,
clock, or input eligibility. When coordinating them with native input
checkpoints, use the input component's idle boundary outside active `update()`
and script calls and prepare the matching world separately.

This owner remains independent of applied/native input checkpoints and scoped
input repetition. Those APIs do not capture or restore RNG automatically, and
separate component restores do not form an atomic world restore. Node creation
and destruction retain their existing script behavior; the guarded checkpoint
cannot undo their structural effects. There is no script checkpoint command.

The [simulation checkpoint coordinator](simulation-checkpoints.md) now includes
this owner with native/applied input, [native entity state](native-entity-checkpoints.md),
[fixed-level gameplay values](native-world-checkpoints.md), an explicit
variable-container manifest and every compiled interpreter. It validates the RNG registry before any
component commits. The saved RNG checkpoint already owns its replacement
states, so this split validation/commit remains allocation-free. Matching
external resources and stable registry membership remain prerequisites.

[Native script variable checkpoints](script-variable-checkpoints.md) provide
the separate owned-container restore used alongside this RNG owner in the
compiled-script continuation regression. They do not capture interpreter slots
or referenced objects, and composing these owners does not provide an atomic
world restore.

## Recording boundary

Controlled `OBORTICK` input recordings continue to omit RNG and world state.
Among these nodes, legacy `INP10` recording stores and restores only the
gameplay seed; it does not capture audio or creator nodes. Reproducible playback
still requires the caller to prepare equivalent world, script, and relevant
RNG state. This component adds no recording format or complete world replay API.

## Native interface

Declarations are in `engine/source/randlib/rand32.h`. All node operations run
on the engine thread; the registry does not provide concurrent access control.

```c
uint64_t random_node_create(uint64_t initial_state);
bool random_node_destroy(uint64_t id);
bool random_node_next(uint64_t id, uint32_t *value);
bool random_node_get_state(uint64_t id, uint64_t *state);
bool random_node_set_state(uint64_t id, uint64_t state);
void random_node_clear_dynamic(void);

bool random_node_checkpoint_capture(s_random_node_checkpoint **checkpoint);
bool random_node_checkpoint_restore(const s_random_node_checkpoint *checkpoint);
void random_node_checkpoint_free(s_random_node_checkpoint **checkpoint);
```

`random_node_next()` and `random_node_get_state()` return false for a missing
node or null output pointer, leaving output and node state unchanged.
`random_node_clear_dynamic()` releases creator storage, preserves native node
states, and does not restart identity allocation. Existing `rand32()`,
`randf()`, `srand32()`, `getseed()`, and the legacy `seed` symbol continue to
refer to gameplay state.
