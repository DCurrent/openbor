# Native gameplay-state checkpoints for a fixed level

The C-only `s_native_world_checkpoint` owner captures native gameplay values
within one fixed level, entity population and resource window. The
[simulation coordinator](simulation-checkpoints.md) restores this image in the
same transaction as entities, input, enrolled variables, compiled interpreters
and RNG. Declarations are in `engine/source/native_world_checkpoint.h`.

Coordinated restoration now rewinds `_time` itself. Its caller must not reset
the clock, player score or lives before restoring. Preparation checks the
proposed clock against the saved input image without publishing either one.
Every participating domain remains advanced if any later component rejects.

This is an in-process native component, not complete world rollback. Ordinary
gameplay and recording do not invoke these APIs automatically. Entity
creation/destruction, arbitrary level resources, repeated external effects,
network transport and portable world serialization remain separate work.

## Restored values

Explicit manifests in `native_world_checkpoint_fields.h` distinguish values
from ownership. Whole `s_player` or `s_level` structures are never published.

| Domain | Restored state |
| --- | --- |
| Simulation clocks | `_time`, `timeleft`, `go_time`, `neon_time`. |
| Player runtime | Name, colourmap selection, score, lives, credits, spawn health/MP, joining/played flags, weapon number, status and metadata tag. Input storage and entity associations retain their existing owners. |
| Status and progress | Time display/callback caches, time-over and go-sound flags, shared credits, group limits, join permission, completion flags, reached-player flags and native speed-up/spawn-player bookkeeping. |
| Camera and scrolling | Camera position/type, last scroll deltas, scroll bounds, blockade and the elevator's alternating scroll phase. |
| Background and display values | Background travel, travel/text timing, graphics offsets, shadow/light values and neon rotation bytes. |
| Gameplay configuration | The pointer-free `s_global_config` value, including game/counter speed, command timing, combat options and go-arrow flag. Only the go-arrow bit of `screen_status` is restored; other screen/context flags are guards. |
| Script diagnostics | The creator-controlled `profiler` mask is restored because a script may read it and branch on the result. Existing log output is not rolled back. |
| Level inline values | Camera offsets, scroll behavior, bounds, boss counters, boss music name/offset values, level timer settings, combat restrictions, completion flags, gravity, position, advance/quake timers, quake amount, waiting and metadata tag. |

The previously function-local elevator counter is now
`native_world_scroll_phase`. Moving its storage does not change the normal
scroll cadence; including it in the image makes that cadence repeat after a
rewind. `screenx` and `screeny` derive from the restored camera values.

Level music name values do not represent host music playback. Restoring those
values does not stop, replay or undo any submitted audio. The same distinction
applies to logical graphics values and already submitted rendering work.

## Fixed ownership and eligibility

Capture and restore require the existing controlled-live, idle engine-thread
boundary. No update, script evaluation, callback, repeated-input scope or
active recording/playback session may be in progress. The coordinator can
enroll all initialized Varlists through `simulation_checkpoint_capture_all()`
or use the existing explicit manifest for a caller-selected scope.

The following conditions must hold throughout the supported window:

- The level, level-set collection, current set, level and stage retain their
  identities. Level collection pointers/counts and retained script ownership
  must match. Collection contents are fixed resources, not copied world state.
- Every player retains the same stamped entity association and native input
  attachment. The existing entity population/resource epochs must remain
  valid. Neither epoch is rewound.
- `current_spawn` remains unchanged. Advancing through any level spawn
  command leaves this window, including commands that only change music,
  palette, blockade or other level settings. This avoids rewinding a cursor
  over definitions that native execution has already consumed or modified.
- `current_palette` remains unchanged. Neon rotation has its own owned bytes;
  the system palette selection and palette resources remain guards.
- Level/player metadata and meshmap worlds remain unsupported. Text collections
  may exist, but every entry must have null text and zero expiration time,
  without metadata. Text allocation, mutation and expiration retire the
  resource window.

The production resource hooks invalidate snapshots before level/set teardown,
collection rebinding, terrain/basemap mutation, layer edits, text replacement
or deletion, and script-owner replacement. Generic property and resource APIs
retain their existing guards. Temporary resource changes invalidate the image
even if an address or collection size later returns to its previous value.
Some unsupported mutation requests may invalidate the window before detecting
a later invalid argument, particularly legacy operations that can already
allocate before finishing validation.

Native extensions must call `entity_checkpoint_resources_changed()` before
releasing/rebinding retained storage or changing a resource graph outside the
value manifests. Direct untracked writes cannot be detected from pointer
equality. Matching pointers/counts are supplementary checks, not lifetime proof.
Existing generic script configuration setters conservatively retire this window
too, even for `s_global_config` values that the native image can restore. This
milestone does not relax those established mutation guards.

Validation checks the monotonic epochs before examining retained level or
script owners, and resolves player entity references before dereferencing
them. Resource exhaustion or stale ownership causes rejection. Cleanup only
touches snapshot-owned storage, so it remains safe after engine teardown.

## Transaction and native API

```c
int native_world_checkpoint_capture(s_native_world_checkpoint **owner);
int native_world_checkpoint_restore(const s_native_world_checkpoint *checkpoint);
void native_world_checkpoint_free(s_native_world_checkpoint **owner);

int native_world_checkpoint_prepare(const s_native_world_checkpoint *checkpoint,
    s_native_world_checkpoint_restore **owner);
int native_world_checkpoint_validate(const s_native_world_checkpoint_restore *plan);
void native_world_checkpoint_commit(s_native_world_checkpoint_restore **owner);
void native_world_checkpoint_discard(s_native_world_checkpoint_restore **owner);
```

Initialize owners to `NULL`. These native component functions return nonzero
on success, unlike the coordinator's `SIMULATION_CHECKPOINT_OK`, which is zero.
Capture replaces an existing snapshot only on success. Prepare replaces an
existing plan only on success and retains its immutable snapshot independently;
freeing the public snapshot does not retire a prepared plan.

Prepare and validate publish nothing. The engine thread must remain idle and
ownership stable through final validation and commit. Commit performs fixed
copies into existing owners, allocates nothing, invokes no callbacks and
consumes the plan. Snapshot owners remain reusable after restoration.

`native_world_checkpoint_input_matches()` validates a saved input boundary
against the proposed world clock and level/set. The new
`native_input_checkpoint_prepare_simulation()` borrows both the world plan and
entity plan until input commit/discard. The coordinator commits input before
consuming either borrowed plan, then publishes entities and finally world
values. Standalone input and entity-aware-only input preparation still require
the saved clock to match the live clock.

The coordinator appends `SIMULATION_CHECKPOINT_WORLD_REJECTED` without changing
previous result values. That result identifies incompatible world ownership,
unsupported resources or allocation failure within this component. No partial
world preparation needs undoing after rejection.

## Remaining external state

Host frame scheduling retains `newtime`, wall-clock timers, `interval` and
slow-motion scheduling. Device collection, queued future input packets,
timeline identities and recording ownership remain forward-owned. Script
containers omitted from an explicit manifest and mutable resources outside the
documented manifests remain the caller's responsibility.

Normal spawn/removal, level transitions, text effects and other resource
changes can invalidate a checkpoint. Full repeated-world execution still needs
entity creation/destruction policies and rules for audio, files, rendering and
other external effects. Rejection must end the attempted continuation; it must
never be treated as a successful partial rewind.

## Regression coverage

```sh
bash tests/run_native_world_checkpoint_tests.sh
bash tests/run_native_world_resource_guard_tests.sh
bash tests/run_simulation_checkpoint_tests.sh
bash tests/run_native_input_checkpoint_tests.sh
bash tests/run_presentation_state_tests.sh
```

The focused suite exercises native value restoration, allocation failure,
resource/lifetime rejection and plan ownership. Production scroller and
background functions verify elevator phase, camera movement, wait-release
timers, neon rotation and quake continuation. The resource guard suite exercises
production level, terrain, text and layer property mutations against the real
resource epoch, including temporary replacements and rejected arguments.

The coordinated suite advances native gameplay, input, compiled scripts,
variables and RNG, restores using only the coordinator, then compares the same
continuation. Its old manual clock/score/lives rewind helper has been removed.
Late rejection and allocation failures preserve advanced world values along
with every other component. Separate plan tests reject mismatched world/input
images and prove that preparation itself never rewinds the clock.

These native fixtures supply bounded worlds and platform services. They are
not an interactive module, full-world rollback or network-session test.
