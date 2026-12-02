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

## Lifetime and checkpoints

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

Per-node state access is not a registry or world checkpoint. Future rollback
must coordinate every relevant node's state with registry membership, IDs,
allocator identity state, and script references, as well as the rest of the
world. Restoring one state cannot undo node creation or destruction. The
current input checkpoints and scoped input repetition do not restore this
registry automatically.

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
```

`random_node_next()` and `random_node_get_state()` return false for a missing
node or null output pointer, leaving output and node state unchanged.
`random_node_clear_dynamic()` releases creator storage, preserves native node
states, and does not restart identity allocation. Existing `rand32()`,
`randf()`, `srand32()`, `getseed()`, and the legacy `seed` symbol continue to
refer to gameplay state.
