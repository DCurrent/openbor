# Native entity-state checkpoints

The C-only `s_native_entity_checkpoint` owner captures entity simulation state
for one fixed population and resource window. The
[simulation coordinator](simulation-checkpoints.md) now includes it in the
same transaction as input, script variables, compiled interpreters and RNG.
Declarations are in `engine/source/native_entity_checkpoint.h`.

Authoritative fractional fields now use binary64 `simulation_real_t`, including
motion vectors, base/support heights and model/combat factors. Snapshots retain
all eight bytes of these values. The widened native layout increases retained
memory but does not add a script floating-point type or a serialized checkpoint
format. See the [native numerical contract](native-numeric-contract.md).

This is an in-process checkpoint for surviving native entities. It neither
spawns nor resurrects entities, replaces their resources, serializes a world,
nor introduces a script command or network format. Recording and ordinary
simulation do not invoke it automatically.

## State ownership

| State | Treatment |
| --- | --- |
| Position, velocity, health/MP, timers, combat flags, animation position and IDs, command expiration, faction, binding settings, jump/rush state, names and per-entity model values | Capture and restore inline values. |
| Native `takeaction`, `think`, `takedamage` and `trymove` selections | Preserve their typed function-pointer fields and restore their selections. |
| Entity relationships | Capture slot/incarnation/lifetime stamps and resolve them before publication. This includes the twelve direct relationships, `binding.target` and recursive-effect owners. |
| Entity-owned defense/offense | Copy all `max_attack_types + 1` entries, including the legacy extra slot, into the same existing allocations. |
| Entity-owned drawmethod and carried-item properties | Restore pointed-to values without changing allocation ownership. |
| Existing recursive-effect collection | Restore all `MAX_RECURSIVE_EFFECTS` slots and the active bitmap. Creating or releasing the collection changes the resource window. |
| Shared animation state | Deduplicate all animations in the participating entities' complete per-entity, current-model and default-model tables; restore `hit_count`, `attack_one` and `quakeframe.cnt`. Current animation selections must belong to that catalog. Other animation structure fields remain resource guards. |
| Combat attack-ID frontier | Restore `entity_attack_id_next` with incoming/outgoing entity attack IDs. Future native allocation refuses wraparound before publishing a new ID. |
| Native actor globals | Restore `self`, `textbox`, `smartbomber`, `stalker`, `firstplayer`, `stalking` and `lasthit`, including stamped last-hit actors. Last-hit collision, attack and body pointers must belong to retained model resources. |
| Entity incarnation and allocation identity | Validate only. Never rewind `pool_id`, `unique_id`, active lifetimes or the population/resource generation counters. |
| Script containers | Validate retained allocation/context identities and variable lifetimes. Their contents belong to the coordinator's automatic or explicit Varlist enrollment and interpreter checkpoint. |
| Models and borrowed resource graphs | Retain and validate them within the same resource generation. No resource allocation is restored or transferred. |

Entity publication uses an explicit field manifest. Owning allocation pointers
stay in place. Per-entity `modeldata` values may advance and rewind, while its
sixteen resource-pointer members must retain their identities. The borrowed
`test_pointer` name used by normally loaded models is supported under this
resource contract. Model/default-model structure images, animation/colourmap
tables and script owner structures receive additional compatibility checks.

Animation and colourmap selections can change during the supported window.
Animation selections must be null or belong to a complete animation table in
the captured population's per-entity, current-model or default-model resources.
An unproven current animation pointer is rejected by address comparison, without
dereferencing it to establish ownership.
Colourmap selections must belong to a model palette or colourmap table in the
captured population, including its current/default model resources. This permits
children to inherit another resident model's palette. Entity drawmethods'
non-null tables must also belong to that catalog, and the drawmethod's table
association must stay unchanged. Other drawmethod values can rewind normally.

The last-hit resource catalog contains model smartbomb attacks and the typed
collision/attack/body objects in every frame of the captured animations' attack,
body and space collision tables. All slots participate, including inactive
ones. Saved and current last-hit pointers are checked against that owned catalog
by address equality only. Temporary landing-damage attacks can leave stack
addresses in `lasthit`; those addresses and other unproven resources are rejected
without dereferencing them. The checkpoint does not extend a stack object's
lifetime or replace a last-hit pointer with a different object.

## Fixed population

Capture checks the entire allocation directory against the stable entity pool
before dereferencing any directory candidate. Every registered allocation must
appear exactly once. Active entities must have valid reference identities,
appear inside the native traversal range, and agree with `ent_count`.

Restore requires the same allocation directory order, `ent_list_size`,
`ent_max`, `ent_count`, active identities and population epoch. Traversal order
matters because native update passes observe it. The fixed population includes
all active entities, rather than only the players or entities referenced by a
script.

The monotonic population epoch advances on registration changes, successful
lifetime begins, active lifetime ends and every pool reset. Spawning then
removing an entity invalidates an older snapshot even if the final active count and
all original actors match. Clearing and restoring `exists` also invalidates
the window. Reserve-only directory growth and idempotent registration/end
operations preserve identity; actual new allocations do not.

Both population and resource epochs stop at terminal zero instead of wrapping.
Checkpoint operations then fail closed. Ordinary engine cleanup can continue.
These process-lifetime counters are not part of simulation state.

## Resource safety and eligibility

Capture and restore require the existing controlled-live native input boundary:
the engine thread must be idle outside `update()`, scripts and callbacks, with
no active recorder, playback or repeated-input scope. The deferred entity draw
stack must be empty. Level and set must remain unchanged.

The first implementation rejects:

- Levels with a non-null meshmap store. Embedded entity terrain fields do not
  include meshmap event queues, occupancy observations or mutable store state.
- Entity waypoint buffers or nonzero remaining waypoint counts. Pathfinding
  allocation/release also invalidates the resource generation.
- Arbitrary metadata on entities, bindings, entity defense entries, per-entity
  modeldata or captured animations.
- Independently owned drawmethod depth sources or palette selections outside
  the supported model resource graph.
- Stale or unregistered native entity relationships, including retained global
  actors and recursive-effect owners. Inactive recursive slots still participate
  in this check because their stored pointers remain visible to native/script
  property access.
- Animation selections or last-hit collision/attack/body pointers outside the
  retained model catalogs, including temporary stack attacks.

Normal gameplay can still leave the supported window. Examples include a
projectile spawn, death, model switch, new recursive-effect allocation, item
allocation replacement, sprite-cache resource change or creator asset edit.
The correct result is rejection; restoring only the remaining values would
produce an incomplete continuation.

Native resource hooks advance a separate generation before releasing,
rebinding or editing resources. The guarded paths include models, animation
and frame resources, palettes, script collections, owned item/recursive/path
allocations, and modern and legacy script property mutations. Ordinary owned
entity value edits remain restorable. Shared resource edits conservatively
retire the window, even when their final contents are later changed back.

Native extensions which mutate these borrowed graphs must call
`entity_checkpoint_resources_changed()` before changing ownership or resource
contents. Pointer equality cannot detect free/reallocation at the same address.
The checkpoint checks epochs before evaluating retained allocation addresses,
then resolves entities through the registry before reading entity memory.
This is an engine ownership contract; it does not validate arbitrary C pointers
or make concurrent resource mutation safe.

## Atomic preparation and publication

The native owner exposes capture/restore/free and
prepare/validate/commit/discard APIs. Initialize owner pointers to `NULL`.
These native operations return nonzero on success; the coordinator's
`SIMULATION_CHECKPOINT_OK` result is zero.

Capture allocates a complete independent image before replacing a previous
owner. Failed capture preserves that previous image and all live state.
Prepare allocates only plan metadata and retains the immutable snapshot.
It publishes no entity values, allocates no replacement engine resources and
may outlive the public snapshot pointer. Free/discard inspect only their own
storage, so they remain safe after engine teardown.

Every prepared transaction component must pass final validation before the
first commit. The engine thread must remain idle, with no callbacks, external
mutations or ownership changes until every commit completes. Entity commit
copies into the validated owners without allocation or property setters and
consumes the plan. There is no fallible recovery phase after publication starts.

The input coordinator checks saved facing, `stalltime`, `command_time` and
player identity against the prepared entity image. It does not restore these
fields early to satisfy input validation. The public entity-aware input path
also rejects separately captured entity/input images whose overlapping values
disagree. Standalone input preparation retains its existing live-facing and
live-`stalltime` checks.

Input commits before the entity plan is consumed. Their saved `command_time`
values agree, so the shared field has the same result in both components.
Incompatible population/resources or entity staging allocation failures report
`SIMULATION_CHECKPOINT_ENTITIES_REJECTED` from the coordinator.

## Remaining world responsibility

The world clock remains outside this individual entity owner. The
[native gameplay component](native-world-checkpoints.md) now restores it
atomically with player values, camera/scroller/timer state, level quake and
other explicit inline values when using the simulation coordinator. No caller
clock/score/lives reset is needed before coordinated restore. Standalone entity
restoration still requires coordination with the appropriate world values.

Text/resource graphs, audio, file operations and other host effects remain
separately owned. Restoring an animation or level quake does not undo an
already submitted sound. The caller must enroll every required entity and script
Varlist explicitly; native entities do not silently add their containers to
the manifest. Forward input collection and queued future packets retain their
existing ownership.

This fixed-population increment provides native state ownership and atomic
coordination. General rollback still needs an entity creation/destruction
policy, complete world ownership, further object-reference kinds and repeated
effect handling.

## Regression coverage

```sh
bash tests/run_native_entity_checkpoint_tests.sh
bash tests/run_entity_pool_tests.sh
bash tests/run_simulation_checkpoint_tests.sh
bash tests/run_native_input_checkpoint_tests.sh
```

The direct fixture covers owned block contents, shared animation state,
relationships, allocation failures, resource retirement and plan ownership.
The pool fixture exercises production allocation/spawn/kill, lifetime changes,
resource hooks, nonwrapping generations and attack identity exhaustion.

The coordinated continuation fixture executes production movement, animation,
damage, action and binding functions alongside real input, compiled scripts,
Varlist storage and RNG. Native gameplay and entity components perform every
participating rewind; the fixture no longer manually resets the clock or
player counters before coordinator restoration. Capture/restore
allocation sweeps and late component rejection compare every participating
domain and preserve forward input state. These fixtures do not constitute a
complete interactive module, network session or cross-platform game test.
