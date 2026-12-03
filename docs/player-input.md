# Player keyboard, text, mouse, and controller input

This initial implementation adds a player-owned device input interface alongside
the existing mapped game controls. Existing modules keep their keyboard and
controller bindings. The new keyboard/text and mouse event routes are opt-in.

## Device collection and application

Physical collection and input application have separate engine entry points.
`control_collect_input()` polls the platform and returns an owned `s_input_frame`:
the latest device snapshot, an ordered physical observation stream, and routed
creator events with their original destination player indexes. Capturing another
frame cannot change a retained frame's observations, events, text, routing, or
device values.

The snapshot contains shared keyboard state, normalized controller masks,
logical touch actions, focus state, controller enablement, and one timestamp
for hold delivery. Suppression from host shortcuts handled without a keyboard
owner is copied with the snapshot. Creator handling and processing config
remain application state. Several players can continue using shared keyboard
bindings while only the keyboard owner receives raw keyboard/text callbacks.

### Physical observations and player recipients

Physical observations exist independently of callback ownership. Keyboard
transitions remain in the source frame when the keyboard owner is `-1`.
Controller transitions are captured once before routing to their recipients.
Android touch records its logical action state after each finger event, so a
press and release within the same poll remain distinct observations even when
the final held state is empty.

| Observation | Retained source information |
| --- | --- |
| Event | Normalized keyboard, controller, pointer, text, or reset values. |
| Touch | Logical touch action mask at that point in collection order. |
| Focus | Focus loss or regain at its original position in the stream. |
| Snapshot | Complete device state at the end of each collection poll. |

Each observation records its timestamp and focus state. Keyboard shortcuts
handled by the host without a keyboard owner also retain their suppression
decision on that observation. Creator handling is still an application result.
Vector order defines source order; timestamps do not identify observations and
do not need to be unique. Poll snapshots preserve intermediate state changes
across loading polls without inventing physical press or release events from
those snapshots.

Ordered focus observations identify the actual transitions. The existing
snapshot `focus_regained` field remains latched across loading polls until the
frame is detached, so several checkpoints can carry the same pending recovery.
Those repeated snapshot values do not represent additional focus events.

Routed records refer to their source observation by frame-local index. Several
recipients can refer to the same observation. Removing a recipient does not
remove the shared physical observation or renumber its index. Existing manually
built routed events can use `INPUT_FRAME_OBSERVATION_NONE` when no source link
is supplied.

Native application uses this trace to retain admitted press and release edges,
including a tap completed before the final held snapshot. Creator callbacks
retain their existing player order. Normal gameplay now admits input at a
simulation tick; UI and legacy recording use the immediate refresh path
described below. Native results are published after the hooks, preserving their
control over input admission.

### Applying a frame

`control_apply_input()` validates source payloads, observation links, and
recipients before staging working copies of the routed events. Linked event
values must match their source observation. Player queues own those mutable
copies. Consuming an event or changing ownership can cancel its remaining
working events without editing the source frame or redirecting its records to
another player. Callback scheduling remains the existing player order; source
records retain collection order within the frame and each player's delivery.
Native mapping uses the frame's observations and value snapshots. Ownership
changes use its frozen final device state. Processing config and bindings remain
application state, so hooks can change admission of current input. Linked origins
must be nondecreasing within each player's routed sequence; invalid ordering is
rejected before callbacks. Manually supplied unlinked events retain queue-order
delivery and final-snapshot native mapping for their player, since they do not
provide a physical origin for transition mapping.

Loading polls accumulate source observations in a private live builder and
preview only its latest native device state. Safe collection detaches that
builder before callbacks start. Loading polls reached from a callback build
the following frame and cannot perform another native refresh inside the
current one. Focus recovery stays with its pending reset records. Explicit
application takes its source from the supplied frame, without adding or
automatically draining observations from the newer live builder.
The admitted native baseline is separate from loading previews, so a preview
cannot consume a press before creator handling at the safe boundary.

Explicit ownership, mouse-mode, player reset, and unregister operations discard
matching routed records still awaiting admission. In tick mode this includes
both future and pending packets. Ordered per-player source fences cancel older
native contributions without deleting shared physical observations needed by
other players. Fresh input after a fence remains eligible. Processing changes
use native-only fences and preserve raw routes, including early-hook access.
If an active hook changes policy after a nested poll, the future fence cancels
that older queued input while preserving baseline native lifetimes admitted by
the current tick and held continuously through the future observations. Release
or reset ends that exception; matching final held state alone is insufficient.
Frames already returned to a caller retain their original values and recipients.
Reapplying a retained frame requires the appropriate application state; copying
source input does not restore players, scripts, input admission history, or the
rest of the world.

Unregistering the final player ends the backend's pending capture lifetime and
releases its retained buffers after any active application finishes. Detached
frames remain owned by their callers. Native-only loading polls with no
registered player inputs do not retain an accumulating gameplay trace; explicit
collection can still return physical observations without any callback owner.

### Engine frame ownership

Initialize an engine frame with `input_frame_init()` or zero initialization
before its first use. Successful collection replaces its previous contents.
`input_frame_copy()` makes an independent deep copy; assigning an owning frame
struct does not. `input_frame_reset()` clears the frame while retaining peak
event and observation capacities, and `input_frame_free()` releases both owned
arrays. Collection and application return true on success. Invalid frames or
failed staging return false before callbacks run. Reentrant explicit application
returns false and leaves the caller's frame available for a later safe boundary.

Engine producers can append physical values with `input_frame_append_observation()`
and add a recipient with `input_frame_append_linked()`. The latter requires a
matching event observation. The original `input_frame_append()` builds an
explicitly unlinked routed record. Observation-level `ticks` and `focused` are
authoritative; appending normalizes the duplicate event or snapshot fields from
them. `input_frame_valid()` checks the complete source and its links before use.

`input_frame_concat()` appends a complete capture fragment, rebases its linked
observation indexes, and retains final device checkpoints even for a producer
that supplied only a snapshot. It supports self-concatenation. Failed copy or
concatenation leaves the original frame and its owned storage unchanged.

Source records contain physical transitions, repeats, committed/composition
text, normalized pointer values, and resets. The frame builder rejects generated
HOLD events and clears delivery-only fields such as handled, sequence, held
duration, and simulation time. Dispatch regenerates them from the supplied
frame and application state.

### Player-input state checkpoints

`player_input_copy(destination, source)` is a C-only building block for preserving
and restoring one player's logical input state. Initialize both owning
`s_player_input` objects with `player_input_init()` and the same player index.
The function returns true on success. Use it in either direction to capture a
checkpoint or restore one into the existing player object:

```c
s_player_input checkpoint;
player_input_init(&checkpoint, input->player_index);
if(player_input_copy(&checkpoint, input))
{
    /* ... Continue input, then return to a safe, idle boundary. ... */
    if(!player_input_copy(input, &checkpoint))
    {
        /* Report failure. The live state remains unchanged. */
    }
}
else
{
    /* Report capture failure; no restore was attempted. */
}
player_input_free(&checkpoint);
```

The copy preserves raw and admitted button state, blocked controls, hold start
timestamps, processing and logical text/mouse/cursor settings, pointer/wheel
values, cancellation state, delivery counters, and pending event values. Queued
events retain their logical order and original sequence/timing metadata; copying
does not enqueue them again, dispatch callbacks, or manufacture new edges.
Checkpoint storage remains independent if either object's queue subsequently
grows, resets, or is freed.

Both objects must be initialized and outside dispatch, with no borrowed current
event or unfinished dispatch boundary. Cross-player copies, invalid queue
metadata, active dispatch, and distinct objects sharing the same queue pointer
are rejected. Valid self-copy is a no-op.
The destination keeps its existing queue capacity when sufficient; growth is
prepared before replacing its state. Allocation or validation failure leaves
both objects and their previous owned storage unchanged.

This helper cannot establish a safe engine boundary by itself. Its caller must
also ensure no simulation/input application is using the containing player.
It restores the player-input component only: backend device baselines and
source-specific suppression, native action/command history, engine/world state,
and source selection require their own coordinated checkpoints. It does not
poll or restore platform devices, alter future live collection, change forward
tick/context IDs, or rewind script event-handle tokens. Replayable delivery
sequence numbers and process-local handle identities have different lifetimes.

The focused regression runner is `tests/run_player_input_checkpoint_tests.sh`.
It exercises capture, continuation, restore, and repeated continuation against
the production input dispatcher, including ownership and failure boundaries.

### Applied backend checkpoints

The C-only `s_input_applied_checkpoint` owner extends that component copy to the
backend's applied input state for the complete registered player layout. Keep
the owner pointer initialized to `NULL`, and release it with its dedicated
function:

```c
s_input_applied_checkpoint *checkpoint = NULL;
if(control_input_checkpoint_capture(&checkpoint, controls, player_count))
{
    /* ... Apply retained source packets, then reach another idle boundary. ... */
    if(!control_input_checkpoint_restore(checkpoint, controls, player_count))
    {
        /* Report failure. The previous applied state remains intact. */
    }
}
control_input_checkpoint_free(&checkpoint);
```

Capture replaces an existing checkpoint only after the complete new state is
owned. Restore prepares every player's replacement before publishing any of
them. Allocation failure leaves the previous checkpoint and live applied state
available; no earlier player is restored while a later player remains advanced.
Successful restore reuses player queues with enough capacity, retaining their
peak allocation instead of reallocating them on every restore.
Freeing the checkpoint clears the caller's owner pointer and does not touch
registered player objects.

| Captured values | Purpose |
| --- | --- |
| Every player's logical input and pending working queue | Preserve device state, admission history, event identities, and retained delivery. |
| Applied device baseline, native source masks and binding codes | Reproduce mapped actions and source-specific press, release, and cancellation behavior. |
| Safe and preview projection caches, suppression and shortcut lifetimes | Prevent later input application or loading previews from leaking into restored mapping state. |
| Keyboard/mouse ownership, logical modes, default/player bindings, and control masks | Restore the configuration and native results associated with that boundary. |

Both operations require an idle controlled live-input context with a complete,
compatible registered player/control layout and no attached recording or
playback. Active dispatch, assigned ticks, source failure, incompatible owners,
or conflicting queue ownership are rejected. Restoration additionally requires
the original context and registration lifetime. Replacing players or callbacks,
rebinding control objects, or retiring the backend invalidates an older
checkpoint even if the same addresses are later reused. Restoring a checkpoint
never recreates the fresh boundary required to attach a new recorder.

Capture and restore perform no SDL polling, mode changes, or script callbacks.
They leave physical device observation, host shortcut state, pending/future
source packets, timeline baseline and forward tick/context identities, source
selection, and script event-token lifetimes with their existing owners. Logical
text, pointer, and cursor values are restored directly; host synchronization
remains an explicit source-lifecycle operation.

The engine-native checkpoint below composes this backend owner with native
pending actions and command history. Scoped input repetition supplies the
input backend's isolation from host effects and changes to queued forward
source packets. Entity/script/RNG state and world clocks still need coordinated
restoration. Effects from general gameplay execution need their own policy.
The controls backend
regression suite exercises the production mapper with capture, continuation,
restore, and repeated continuation.

### Engine-native input checkpoints

The C-only `s_native_input_checkpoint` owner captures the backend's applied
checkpoint together with the engine state used by native input consumers.
Its declarations are in `source/native_input_checkpoint.h`, also included by
`openbor.h`. Initialize the owner pointer to `NULL`:

```c
s_native_input_checkpoint *checkpoint = NULL;
if(native_input_checkpoint_capture(&checkpoint))
{
    /* ... Run controlled continuation, then leave the engine update. ... */
    /* Restore the matching world separately before restoring its input. */
    if(!native_input_checkpoint_restore(checkpoint))
    {
        /* Handle failure. Both live input layers remain intact. */
    }
}
native_input_checkpoint_free(&checkpoint);
```

| Captured values | Purpose |
| --- | --- |
| Complete applied backend checkpoint | Keep device admission, player queues and native mapping consistent with engine consumers. |
| Player held, fresh, playable, release, previous and disabled action masks | Preserve accepted actions, script consumption and action suppression. |
| Pending native press/release opportunities, charge eligibility and entity association | Repeat the same remaining native consumer opportunities. |
| Command ring contents, count and write index | Preserve ordering, wraparound and consumed commands. |
| Hold-start and automatic hold-trigger times with their validity masks | Preserve hold duration and prevent already emitted thresholds from firing again. |
| Entity command expiration and aggregate input masks | Keep history expiration and the existing aggregate results at the captured boundary. |

Capture and restore require the exact engine player-input registrations and
engine callbacks. They reject foreign registrations instead of replacing them.
The applied backend's controlled-live, idle, attachment and lifetime rules
also apply. Engine operations additionally reject active scripts, any active
`update()` call (including nested updates and gaps between ticks), session
control callbacks or blocked sources, legacy recording/playback or draining,
paused/non-gameplay contexts, blocking screens, scenes and ending transitions.
Inherited title/menu flags and the GO overlay retain ordinary gameplay
eligibility. Capture rejects an entity association which native input has not
yet synchronized, without changing it.

Restoration requires the captured world clock, level and set, and the same
player entities. Entity checks resolve the captured stable pool slot before
dereferencing the saved pointer and compare its spawn incarnation and active
lifetime. Removal, slot reuse, pool recreation and `exists` off/on transitions
permanently invalidate that reference, even when the address and spawn ID are
unchanged. See [entity references](entity-checkpoint-references.md).
Facing must match because command history uses relative directions.
The shared `stalltime` must also match because accepted native charges use it.
This checkpoint restores input-owned `command_time`; it leaves `stalltime`
and every other world value to the caller.

Every player and world guard is checked before backend restoration. The
backend completes all fallible allocation work before publishing; the engine
then copies only fixed-size native values. Failure cannot restore the backend
while leaving engine-native input advanced. Failed capture preserves the
previous owner. Freeing releases owned storage and clears the pointer, even
after engine teardown.

This component does not restore entity positions, animations, model state,
script variables, RNG, or simulation clocks. Its guards check immediate input
dependencies, not complete world equality. Physical collection, queued future
source packets, forward tick identities, recording/playback ownership and
event-token lifetimes remain untouched. General rewind still requires world
restoration and an execution policy for effects beyond the scoped input work
described below.
The focused runner is `tests/run_native_input_checkpoint_tests.sh`; it combines
the production native helpers with the real applied backend in both desktop
and Android configurations. Platform services are supplied by the fixture;
these checks do not run on an Android device or rewind a complete game world.

The [simulation checkpoint coordinator](simulation-checkpoints.md) stages this
input owner together with [native entity state](native-entity-checkpoints.md),
[native gameplay values](native-world-checkpoints.md), explicitly enrolled
variable containers, all compiled interpreters and RNG.
It validates every component before committing any live state. Its entity-aware
input preparation checks facing, `stalltime` and overlapping `command_time`
against the prepared entity image without publishing it early. Separately
captured images must agree on these values. Standalone input APIs retain their
strict live-world checks. The combined projection checks the captured clock
against the prepared gameplay image and restores it inside the transaction.
Level/set/stage, fixed resources and player associations remain guards.
Coordinated callers no longer reset the clock or player counters first.

### Scoped input repetition

Input source selection and execution policy are separate. The C-only
`control_input_run_repeat(controls, player_count, callback, context)` runs one
synchronous callback under `INPUT_EXECUTION_REPEAT`, then restores
`INPUT_EXECUTION_FORWARD` when that callback returns. Its declarations live in
`source/input_execution.h`. There is no script command or persistent mode switch.
Ordinary recording and playback keep their existing source lifecycle.

Entry requires an idle controlled live-input context, the complete registered
player/control layout, and no recording observer or playback attachment.
Rejected entry does not invoke the callback. Its `input_execution_callback`
has the signature `int callback(void *context)` and returns true on success;
the runner succeeds only if that result is true and no forbidden operation
occurred during the scope. Nested scopes are rejected.

| Work inside the callback | Behavior |
| --- | --- |
| Supplied tick application through `control_apply_input_tick()` | Use the existing dispatcher, early/ordinary input hooks, and native mapping. |
| Logical processing, ownership, reset, binding, text, mouse and cursor changes | Affect applied state without editing queued forward source or calling SDL mode setters. |
| Native fullscreen/shutdown shortcuts | Retain their input-consumption behavior without repeating the host action. |
| Rumble and nested loading polls | Perform no host effect or physical collection. |
| Immediate frame application, explicit collection, forward tick admission, source/context changes, or registration/lifecycle changes | Refuse the operation before mutation and mark the scope failed. Assigning an unchanged registration or callback remains harmless. |

Supplied views must retain the current context identity and the scope's
registered player/control owners. Malformed or incompatible views fail before
input callbacks. Historical tick identities remain on their supplied views;
repetition does not allocate new forward tick identities.

`control_input_execution_mode()` reports the current named mode.
`control_input_execution_failed()` inspects the scope's failure latch;
`control_input_execution_fail()` lets an engine adapter mark that scope failed
without turning the live input source into a failed source. Outside a repeat
callback, the failure query returns zero. Relative mouse
requests use the controlled context's declared capability, so their logical
result does not depend on a repeated SDL call.

The engine adapter `native_input_repeat_tick(view)` applies one supplied
`s_input_tick_view` at the native checkpoint's idle engine boundary with a
matching world clock. It is declared in `source/native_input_execution.h`,
also included by `openbor.h`. Its scope covers input dispatch, native masks
and command/hold history, InputAll, and player key scripts.
Nested engine `update()` calls are rejected. It does not
advance the world clock, run a complete simulation tick, consume queued live
input, or advance the forward timeline's identities.

Restore the corresponding world and script state before its input checkpoint:

```c
/* The caller already restored the world/script state for view.world_time. */
if(!native_input_checkpoint_restore(checkpoint))
{
    /* Stop: the input checkpoint is incompatible with this boundary. */
}
else if(!native_input_repeat_tick(&view))
{
    /* Stop and restore or discard the partial logical continuation. */
}
```

Returning from the scope restores execution policy only. Failed callbacks or
refused operations do not undo logical input changes or script work already
performed. The caller must restore or discard that partial continuation.
Exit does not poll, reset input, reconcile SDL modes, or manufacture a fresh
boundary for recording attachment. Coordinating final logical modes with the
host remains the surrounding world's responsibility.

Both `inputearly.c` and `inputevent.c` continue to run in their existing order.
Their handled decisions, processing changes, and script state can affect
native admission; skipping them would change recorded input behavior. The
scope isolates the input backend's known effects. Module-defined world changes,
audio, drawing, file access, and other script effects still require matching
state and their own repeated-execution policy. This is an input preparation
step toward rollback. Complete world resimulation and a safe script environment
for netplay remain separate work.

## Simulation-tick delivery

Normal active gameplay captures physical input once per outer `update()` and
assigns the eligible source batch to the next actual simulation iteration.
Capture does not run gameplay input hooks. Several captures can therefore
accumulate, in source order, before any gameplay tick runs. Source timestamps
are retained as data; they do not backdate events into already executed ticks.

Gameplay eligibility follows the current update mode, a loaded level, and the
absence of a pause or active menu/cutscene. The engine can retain parent menu/title
flags while running that level; those flags and the ordinary GO-arrow display
do not select immediate input or retire a simulation input context. Actual
menu/selection updates, including script-opened Options over an unpaused level,
paused updates, and explicit movie polling still use their context fences and
immediate delivery.

| Engine situation | Input behavior |
| --- | --- |
| Active gameplay with live input and INP10 stopped | Capture once per outer update; admit input at the beginning of each simulation tick. |
| Outer update executes zero ticks | Retain source input for the next tick; run no gameplay input callbacks. |
| Outer update executes multiple ticks | Admit the captured batch on the first tick; use held-only continuation on subsequent ticks. |
| Loading poll reached during a callback | Collect future input for the next outer capture, even if the current update has more catch-up ticks. |
| Menus, selection, pause, or standalone movie polling | Use immediate refresh delivery. |
| Legacy INP10 recording or playback | Keep refresh delivery and the existing file timing rules. |
| Controlled tick playback | Admit the next recorded packet with its original identities and timestamps. EOF stops the segment without switching to live input. |

At tick entry, routed device hooks run before native mapped controls are
published. Each player's InputAll hook then receives its masks, followed by
command-history processing. Key scripts are evaluated before the tick's logic
scripts and entity work, with their existing rate/eligibility checks. HOLD
delivery and automatic command-hold thresholds are evaluated once per tick.
Held-only continuation does not repeat physical presses, releases, text,
movement, wheel, reset, or focus-regain observations.

Outer `updatescript` and `updatedscript` retain their presentation cadence.
The former runs before the current update's tick admission; the latter sees
the final tick's state. On a zero-tick update they see the previous admitted
state. Use the input hooks or logic scripts for gameplay decisions that must
run once per simulation tick. The engine does not treat a stale Start or
screenshot edge on a zero-tick update as a new host request. Unconsumed Start
ends catch-up at that tick so the existing pause gate can inspect the public
player mask after `updatedscript` has had its chance to consume it.

### Single-tick engine boundary

The outer update delegates each scheduled simulation iteration to the private
`simulation_run_forward_tick()` adapter. Its shared
`simulation_advance_world_tick()` core contains the world work for that
iteration. These helpers separate scheduling from execution inside the engine;
they add no script command or public API for repeating a complete world tick.
The forward adapter rejects calls from a repeated-input execution scope.

For tick-driven gameplay, one invocation keeps this order:

1. Admit the assigned input, including device hooks, native input/InputAll,
   command history, and key scripts.
2. Run global and level `updatelogic` scripts.
3. Update scrolling, level countdown/timeout, background state, player status,
   and entities. Entity processing also updates mesh-map events.
4. Run global and level `updatedlogic` scripts.
5. Increment the world clock, maintain entity sort IDs, and expire timed text.
6. Finish the assigned input tick and report an unconsumed Start request before
   another catch-up iteration.

`updatedlogic` still observes the clock before that increment. Scripts may
change `_time`; source completion receives the actual resulting value rather
than an assumed entry clock plus one. Context checks retain their existing
phase boundaries. Work already performed before a changed context or failed
source result is not undone.

The adapter returns an `e_simulation_tick_result`. These are internal engine
results, separate from the input recording's stored tick outcome:

| Result | Meaning for the outer update |
| --- | --- |
| `SIMULATION_TICK_ADVANCED` | The iteration completed and source completion, when required, remained ready. Continue the scheduled catch-up work. |
| `SIMULATION_TICK_PAUSE_REQUESTED` | The iteration completed with an eligible Start edge. End catch-up; the existing `updatedscript` and pause gate still decide whether to enter the menu. |
| `SIMULATION_TICK_CONTEXT_CHANGED` | Stop this iteration at its context boundary. The outer update retires any assigned input tick and does not add an increment to a replacement world. |
| `SIMULATION_TICK_INPUT_UNAVAILABLE` | Input admission did not return ready; the world core did not run. Inspect the separate source result for EOF or error. |
| `SIMULATION_TICK_COMMIT_UNAVAILABLE` | The world iteration already advanced, but completion or the following source check did not remain ready. Inspect the separate source result for EOF or error; this is not an unexecuted tick. |

Source preparation, physical capture, session control, elapsed-time sampling,
slow-motion scheduling, catch-up limits, and outer `updatescript`/`updatedscript`
calls remain outside these helpers. Rendering, media servicing, music streaming,
screenshots, and blocking pause/menu entry also remain in the outer update.
Outer zero-tick and catch-up scheduling is unchanged. The compatibility
and legacy INP10 paths still admit their input and run key scripts at the
refresh boundary, then use the same world core for their scheduled iterations.

Status and background updates remain inside the world core because they retain
state. `updatestatus()` handles joins, player spawning, credits, timer scripts,
and native input opportunities. `update_scrolled_bg()` advances background
travel, palette timing, quake decay, and related clock values. Their names do
not make them presentation-only work.

### Native state maintenance and drawing

`update_entity_sort_ids()` and `expire_textobjs()` run at the completed tick
boundary, after `updatedlogic`, its context check, and the world-clock increment.
Sort maintenance runs in entity-update contexts (`ingame == 1` or
`check_in_screen()`); text expiry runs during gameplay (`ingame == 1`). Rejected
input admission and retired contexts do not reach this maintenance. Every
completed catch-up tick performs it, while zero-tick drawing performs none.

Platform-relative entity sort IDs are updated in the existing entity-list
order on that tick boundary, regardless of blinking or sprite availability.
The calculation retains the 64-bit base and truncates final fractional results
toward zero; invalid offsets or overflowing sums leave the previous ID intact.
`display_ents()` reads those stored IDs and keeps owner, shadow, and mirror
queue ordering local to rendering. Owner and mirror calculations use the
entity being drawn rather than the global simulation `self` pointer. Native
HUD bars select their default colour table locally without writing shared
status configuration.

Timed text with a nonzero deadline expires when `time <= _time` at the completed
tick. Expiry resets its metadata and releases its owned string; a zero deadline
continues to mean no automatic expiry. `draw_textobjs()` skips expired entries
without clearing or freeing them. Script queries therefore observe cleanup at
the tick boundary, even when rendering is skipped, rather than after whichever
draw first encounters the deadline. Encountering an expired entry during a
zero-tick draw leaves its storage for the next eligible tick's cleanup.

`ondraw`, `updatescript`, and `updatedscript` retain their presentation cadence
and can still mutate state through script APIs. For deterministic gameplay,
gameplay changes and gameplay RNG draws belong in tick-driven input, logic,
or entity hooks. Presentation hooks should change only drawing or presentation
state that gameplay never reads, using their own cosmetic random nodes when
needed. When used, `inputearly.c` and `inputevent.c` should observe input or
derive their decisions deterministically from retained input and restored
state. Their normal dispatch remains intact; this change adds no blanket hook
restriction or automatic enforcement of the module contract.

These changes remove specific native writes from drawing; they do not isolate
every simulation or presentation effect. Timeout/status/entity work can play
sounds, and scripts can access files or change the world. Entity and level
state, script variables, referenced heap objects, and shared interpreter state
still need coordinated ownership and restoration before general rollback.
Repeated-effect handling and cross-platform repeatability also remain separate
requirements.

[Random nodes](random-nodes.md) separate native gameplay and audio generators
and provide creator-owned instances. Their separate native RNG checkpoint
restores states only while registry identity and lifetime remain unchanged.
Applied/native input checkpoints and controlled `OBORTICK` recordings do not
include that owner; coordinated world restoration and the legacy `INP10` seed
boundary remain as described in the linked contract.

[Native script variable checkpoints](script-variable-checkpoints.md) now own
and restore one existing container's scalar/string values, indexed length,
named membership, and iteration position. They reject live object references
and do not capture shared interpreter slots. These remain separate component
owners; input repetition does not invoke them or provide an atomic world
restore.

### Packet lifetime and identifiers

`s_input_timeline` owns three packets. `future` receives platform collection,
including nested polls. The outer capture publishes it into `pending`, which
can span several zero-tick updates. Tick begin seals `pending` as `active` and
keeps that source immutable through admission and commit. Publication is
transactional; failure never silently replaces source input with a new poll.

Each `s_input_tick_view` carries these separate identifiers and values:

| Field | Meaning |
| --- | --- |
| `tick_id` | Forward logical input tick identity, advanced on commit. It is independent of the world clock and does not reset on a level change. |
| `context_id` | Input-context generation used to fence gameplay/UI/provider transitions. |
| `world_time` | Engine `_time` at admission, also used for script event `TIME`. It can reset between worlds or be changed by scripts. |
| Source `ticks` | Captured physical-clock timestamp. Several catch-up ticks can carry the same timestamp. |
| `frame` and `fences` | Borrowed immutable source values and ordered per-player cancellation boundaries, valid until commit or abort. |

Context changes clear pending/future gameplay input and block already-held
baseline controls until release. They preserve an active view's storage until
its caller finishes. If a creator hook ends the context, later callbacks and
world work for that tick stop; the assigned ID is retired without advancing
the replacement world's `_time`. This does not undo effects of callbacks that
already ran. Abort is reserved for failure before callbacks or simulation
effects. IDs do not wrap. Their lifetime ends when the backend is fully torn
down; ordinary gameplay transitions retain it.

The engine uses `control_prepare_tick_input()`, `control_begin_tick_input()`,
and `control_finish_tick_input()`. Preparation captures live input or checks
the recorded source; begin admits one packet; finish reports the actual tick
outcome and resulting world clock. Preparation and begin distinguish
`INPUT_REPLAY_READY`, `INPUT_REPLAY_EOF`, and `INPUT_REPLAY_ERROR`. Existing
capture/apply entry points remain boolean compatibility wrappers. The old void
commit wrapper is limited to unrecorded live input; recorded or replayed ticks
must finish with an explicit outcome and actual resulting clock.

`control_apply_input_tick()` is the shared supplied-view admission path. It
performs no platform reads. Selected playback only accepts its currently
assigned packet through this sink, so an unrelated caller cannot apply extra
input between recorded ticks. Rollback will need the same original logical
identities when re-executing a tick, rather than allocating new forward IDs.

Explicit `control_collect_input()` requires the immediate/legacy mode because
tick capture owns a frame together with its fences. Independent explicit frame
application remains available. Fenced tick views require source-linked routed
records and no older manually queued events on affected players; admission
rejects ambiguous chronology before any callbacks run.

### Independent sources and in-memory recording

`source/input_recording.c` owns tick recordings and independent replay cursors.
It does not poll SDL, own the game world, execute scripts, or choose the active
input source. Recording is an optional observer of the selected source.
Attaching it does not reset input state, change pacing, reseed an RNG, or make
the engine use legacy refresh delivery. Recording another stopped segment's
playback is also possible with a different destination recording object.

Before any input hooks run, the observer makes a deep copy of the assigned
source frame, routed observations, text payloads, and ordered cancellation
fences, including each fence's `preserve_baseline` policy. The recorder also
reserves the eventual record slot at this boundary. Completion therefore
requires no allocation after creator or simulation effects have occurred.
Raw source values are recorded; callback-generated HOLD events, handled flags,
native masks, and hook side effects are regenerated by the shared admission
path.

Each completed record contains its original tick/context IDs, entry world
clock, packet, and one of these outcomes:

| Outcome | Meaning |
| --- | --- |
| `INPUT_TICK_ADVANCED` | The assigned input tick completed its simulation work. Store the actual resulting `_time`, which scripts may have changed. |
| `INPUT_TICK_CONTEXT_RETIRED` | Hooks or simulation ended the context. Store the resulting clock without advancing a replacement world. This ends the segment. |

Failure before hooks can abort the staged packet without adding a record.
Stopping during an assigned tick defers the stop until completion or a legal
pre-effect abort. Recorder allocation or publication failure marks the
recording failed and detaches the observer while live gameplay keeps its
original source. The completed prefix remains inspectable, but a failed
segment cannot be played as if it were complete.

Replay borrows a stopped recording through its own cursor. It validates
packet metadata and contiguous tick identities, checks the actual entry world
clock before callbacks, then checks the observed outcome and resulting clock
before advancing the cursor. World time need not increase by one or remain
continuous between admissions. Source timestamps retain their recorded values.
The recording must remain alive and unchanged until all cursors stop.

EOF is a distinct terminal boundary. The engine checks it before outer update
scripts and immediately after a recorded tick finishes, including the last
catch-up iteration. It does not invent a neutral tick, drain a pending native
action, execute another update callback, or select live input. Source errors
also stop execution instead of substituting device input. The source stays
selected until an explicit stop or replacement, or complete input teardown.

### Portable tick files

`source/input_recording_file.c` stores completed segments in the versioned
`OBORTICK` container. `input_recording_file_write()` and
`input_recording_file_read()` borrow caller-owned binary `FILE` streams and
return a named status. The reader loads a separate owned recording; selecting
it for playback remains an explicit backend operation.

Container version 1 uses fixed-width little-endian fields, exact binary64
event values, header/payload checksums, and a separate source-schema version.
It preserves the controlled-start configuration, input timestamps, ordered
observations/routes/fences, original tick identities, and completion outcomes.
Its layout contains no native structure padding, pointers, or allocation state.

Loading validates the complete declared file before allocating from its counts,
then decodes into temporary storage and validates again before replacing an
inactive destination. Failure preserves the previous recording. Unknown formats,
invalid source relationships, truncation, corruption, and trailing bytes are
reported explicitly. Successful replacement advances the owner's generation.
Callers must end borrowing cursors/observer attachments before replacement.

See [the format specification](input-recording-format.md) for the exact byte
layout, source codes, API lifetime rules, and error statuses. Compatible
engine/module configuration and an equivalent initial world remain caller
prerequisites. The file does not carry world snapshots or build/module identity.

### Recording sessions

`source/input_recording_session.c` owns a recording and coordinates its backend
attachments and file operations. Its opaque `s_input_recording_session` handle
keeps recording storage private. Session handles and their status values do
not expose a mutable recording or a borrowing replay cursor.

The C interface also backs [creator-controlled script sessions](input-recording-script.md).
Creators allocate opaque session handles, issue named commands from the optional
`data/scripts/inputsession.c` control hook, and inspect status from any script.
Existing `recordinputs()` commands continue to use INP10. Simulation
prepare/begin/finish, input callbacks, and world execution remain in their
existing engine/backend paths. The manager does not add a global playback UI
or restore a game world.

| Session operation | Responsibility |
| --- | --- |
| `input_recording_session_create()` | Allocate an empty owner; return `NULL` on allocation failure. |
| `input_recording_session_reset_live()` | Explicitly establish a fresh controlled live input context, or recover a failed return to live input. Retain existing recorded data. |
| `input_recording_session_start_recording()` | Passively attach to an already-fresh controlled source. Replace previous recorded data only when attachment succeeds. |
| `input_recording_session_stop_recording()` | Detach immediately at an idle boundary, or return `INPUT_SESSION_PENDING` while the assigned tick completes or aborts. |
| `input_recording_session_start_playback()` | Select the owned stopped recording with the supplied equivalent world clock and current player objects. |
| `input_recording_session_stop_playback()` | Explicitly return from the owned playback source and reconcile live host modes. |
| `input_recording_session_get_status()` | Inspect retained backend/data state and report progress, completion, errors, and recovery requirements without collecting input. |
| `input_recording_session_load()` / `input_recording_session_save()` | Open, process, and close a binary pathname at a safe boundary. Loading does not select playback. |
| `input_recording_session_destroy()` | Free inactive storage and clear the caller's handle. Return `INPUT_SESSION_BUSY` with the handle intact while its storage is borrowed or input work is in flight. |

Use these operations on the engine thread. Controls arrays are borrowed for
each call; the registered control objects still need to outlive their backend
registration. The session does not retain the caller's array address.

For live recording, prepare the equivalent world and desired input policies,
call `reset_live()`, then call `start_recording()` before any collection or tick
admission. These are deliberately separate operations. Reset changes input
context; attachment does not reset it or silently repair a stale boundary.
If attachment fails, the previous recording survives and the explicit reset
has still happened.

Recording remains independent of source selection. One session may select its
recording for playback while another attaches as an observer at that fresh
start. Stop the observer before returning the playback source to live input.
Neither session may silently stop or replace another owner's attachment.

#### Activity, data, and completion

The session reports four activity modes independently of the existing
`INPUT_RECORDING_EMPTY`, `ACTIVE`, `STOPPED`, and `FAILED` data states:

| Mode | Meaning |
| --- | --- |
| `INPUT_SESSION_IDLE` | No backend attachment currently borrows this session's recording. Stored data may still be available. |
| `INPUT_SESSION_RECORDING` | The backend borrows the owned recording as an observer. |
| `INPUT_SESSION_STOPPING` | Stop was accepted, but assigned work or the backend attachment still needs to be released. |
| `INPUT_SESSION_PLAYBACK` | The selected cursor borrows the owned completed recording, including at EOF/error. |

`last_result` records the last command's immediate result. Status queries do not
erase it. For example, after a stop returns `INPUT_SESSION_PENDING`, the status
can later show idle mode and `INPUT_SESSION_COMPLETION_STOPPED` while
`last_result` still contains that pending command result. Use mode/completion
to observe the asynchronous transition.

The completion field distinguishes an explicit/recording stop, playback EOF,
failure, and interrupted attachment. It remains available until a successful
recording start, playback start, or load. If external teardown erases a replay
cursor before the session observes EOF/error, the manager reports
`INPUT_SESSION_COMPLETION_INTERRUPTED`; the saved recording alone cannot prove
how far that cursor executed.

The status also contains record count, playback position, controlled-start
clock and identities, player count, relative-mouse capability, backend busy
state, and `recovery_required`. `file_status` preserves the detailed codec or
open/close error from the last load/save operation. Named session results have
diagnostics through `input_recording_session_result_string()`.

#### Borrowing and explicit recovery

The backend's `control_get_input_source_status()` copies current recorder and
playback identities, replay state, idle state, and source failure. It does not
poll devices, invoke callbacks, peek/advance a cursor, or change host modes.
The session uses those identities before issuing global stop/reset operations.
Foreign sources remain untouched, including after an external replacement.

EOF/error leave playback selected. Status queries never choose live input,
and saving, loading, or destroying the borrowed owner returns busy. An
unrelated inactive session can operate on its own storage while a foreign
attachment is idle, including while that foreign playback remains at EOF.
All storage operations wait for a safe backend boundary; none frees data from
an in-flight input callback.

Returning to live input can fail after the backend has already released the
playback cursor. The session reports `INPUT_SESSION_BACKEND_ERROR` and exposes
`recovery_required`. Repeating stop continues to report the blocked source;
it does not mistake the backend's now-idempotent stop for successful recovery.
Use an explicit `reset_live()` with the current player objects and prepared
world context before resuming. Recorder allocation/capture failure remains
separate: it invalidates that recording while live admission can continue.

#### File ownership

Paths are borrowed for the synchronous load/save call, with no session-specific
path-length cap. The manager owns opening and closing each stream. Load builds
a separate private recording and publishes it only after decoding and
`fclose()` both succeed. Every load error preserves the previous recording,
including failure of the close or any allocation. Successful load replaces
the private storage object; the session handle itself remains stable.

Save checks stopped recording validity before opening its destination in
binary write mode. Success includes codec flush and successful close. This
is direct pathname output: writing truncates an existing destination, and an
I/O failure may leave a partial file. Callers requiring atomic publication
must use a temporary output path and arrange replacement. Recording storage
is retained regardless of a save result.

### Controlled start contract

Controlled tick recording, file storage, and playback are exposed through C
APIs and the [script session interface](input-recording-script.md).
Creator `recordinputs()` commands continue to use INP10. Playback starts from
a deliberately prepared input context and an equivalent world supplied by its
caller. It cannot restore an arbitrary point in an existing game.

| Entry point | Responsibility |
| --- | --- |
| `control_reset_live_input_context()` | Explicitly establish a fresh live input context. Capture a held-device baseline, discard older queued source, clear transient input/native state and delivery sequences, and block baseline holds until release. |
| `control_start_input_recording()` | Attach a caller-owned recording at that fresh boundary before collection or admission. Copy the descriptor without polling or resetting application state. |
| `control_stop_input_recording()` | Stop the observer independently of the selected source. An in-flight capture completes first. |
| `control_start_input_playback()` | Validate a stopped recording and starting world clock; restore its input configuration and canonical baseline, then select its independent replay cursor. |
| `control_stop_input_playback()` | Explicitly return from playback. Discard accumulated host events into a new baseline, block held controls, and synchronize logical text/mouse/cursor modes with SDL before live gameplay resumes. |

The owned start descriptor includes the baseline, initial identities and world
clock, registered player count, processing flags, bindings and default binding
fallback, keyboard/mouse owners, text mode, cursor preference, and relative
mouse capability. Per-player input objects keep their addresses. Script event
handle tokens retain their independent lifetime and are not recycled when
delivery sequence counters restart. Source reset/replacement is rejected while
a callback or assigned tick is active.

Configure ownership, processing, and mouse mode before the explicit reset.
Attaching after an unrecorded reset, queued event, or admission is rejected;
starting a recorder cannot silently repair that state. Failed transitions back
to live input also block collection and admission until an explicit source
reset succeeds, including the required host-mode synchronization.

The C caller remains responsible for equivalent entities, script variables,
RNG state, native pending actions, command history, and all other world state.
The script bridge clears derived native input/history on successful controlled
source changes, while leaving the world itself creator-owned. Matching
entry/outcome clocks does not prove those states match. The regression fixture
compares emitted input traces and resulting input/native state from equivalent
fresh contexts; it is not a complete engine determinism check.

During playback, nested loading polls cannot collect new gameplay input.
Callback policy/ownership changes still affect the current application, while
future cancellation fences come only from the recorded packet stream. Known
input host effects have an explicit replay policy: fullscreen and shutdown
shortcuts retain their input-consumption behavior without repeating the host
action; text/cursor/mouse setters update logical input state without calling
SDL. Relative mouse support is declared at controlled start so script-visible
success does not depend on the playback machine. An unexpected live SDL mode
failure invalidates the observer rather than claiming that segment can replay.

The optional `inputsession.c` control hook remains reachable at EOF/error, so
creators can inspect completion and explicitly stop or recover the source.
It runs outside tick admission, and a terminal recovery returns before further
gameplay work. This control hook does not provide a playback window/menu UI or
a separate host-event pump. Responsive live playback controls are separate work.
Standalone movie/menu `inputrefresh()` calls fail explicitly while tick playback
is selected; their caller must end playback before using immediate input.
Arbitrary script effects, audio, rendering, files, and external services also
need their own policies before general rollback can repeat simulation work.

### Legacy recording and remaining work

The engine chooses tick or compatibility delivery once per outer update.
Recorder changes from a script take effect at the next outer update. INP10
remains a native-action refresh format; this step does not add raw-device
records to it. If its final sample leaves a native press/release awaiting an
opportunity, compatibility delivery continues until that opportunity is
consumed. UI/session fences can still cancel it.

Complete playback state restoration, prediction, networking, and world
snapshots remain separate steps. These source
and recorder boundaries do not establish deterministic world execution. The
current VSync pre-wait, based on
the refresh period minus 4 ms, is unchanged; removing it requires a separate
timing and control-response check.

## Native edges and pending actions

Native controls distinguish the final held mask, fresh presses, fresh releases,
and cancellation. Press and release can both occur in one admission while the
final held mask is empty. Cancellation removes a source's pending contribution
without turning it into a physical release. Shared-source composition preserves
an unaffected source's genuine input.

| Player mask | Meaning |
| --- | --- |
| `keys` | Admitted final held state. |
| `newkeys` | Fresh presses for this tick, or immediate compatibility refresh. |
| `releasekeys` | Fresh releases for this tick, or immediate compatibility refresh. |
| `playkeys` | Unconsumed native press opportunities, including a released tap awaiting native logic. |

Active gameplay retains a released press until its player receives one native
opportunity. The opportunity includes the current action and thinker; an
animation may decline the requested action, after which the released pulse is
retired. Joining an active game has an equivalent opportunity in the status
update. This remains necessary after tick assignment because native thinking
runs less often than simulation logic. It also protects the compatibility
path's zero-tick refreshes. Held movement and charge duration use held state.

Native charge attacks require an accepted ordinary Attack while the button
remains held. Fresh Attack presses start a new charge cycle, so a short tap
cannot inherit the timer of a cancelled hold. When a release and new press
coalesce in one tick, the new press invalidates older charge eligibility.
The existing entity charge timer remains adjustable by scripts; unrelated
uses of that timer are unchanged.

Scripts remain authoritative over `playkeys`. Pending metadata only allows an
existing bit to survive; it never restores a bit that a script or native action
cleared. Native release opportunities are retained separately from public
`releasekeys`, so InputAll, key scripts, and command history do not receive the
same release on successive admissions. Explicitly assigning `releasekeys`
replaces that pending native release too, including an assignment of zero when
the current public mask is already zero.

Pause, menu/movie polling, freeze, entity replacement, and player resets end
pending released gameplay actions. An input-policy reset also cancels older
pending actions, matching its existing cancellation of command history; fresh
admitted edges after the cancellation boundary are processed afterward.

Native action masks and command history still coalesce input within a tick
(or within one compatibility refresh).
They can represent at least one press and release of an action, but do not
encode the count or order of repeated taps. Combined pending masks can also
satisfy an existing multi-button native check. The physical observation stream
retains the original order for recording work; native masks do not represent
an ordered native action timeline.

## Hook order

1. Update the event's physical input state.
2. Run the optional `data/scripts/inputearly.c` hook.
3. Check whether the event was handled and which processing routes are enabled.
4. Update admitted processed state and run `data/scripts/inputevent.c`.
5. After every player's hooks finish, publish composed native game controls and
   continue existing command handling.

Disabled routes receive no ordinary events. Disabled presses do not accumulate
into actions to execute when their route is enabled again. The early hook stays
reachable so a device can supply the combination that re-enables its processing.
These hooks also run during recording playback and scoped input repetition;
their input handling is not restricted to live device collection.

Both hooks receive these local variables:

| Local | Meaning |
| --- | --- |
| `playerindex` | Zero-based player index. |
| `input` | Persistent player input object. |
| `event` | Opaque handle valid only during this callback. |

Use `set_input_event_property(event, INPUT_EVENT_PROPERTY_HANDLED, 1)` to consume
an event. Consumed keys and controller buttons are suppressed from native
bindings until release. Saved event handles are rejected after their callback;
copy any property values that need to survive it.

## Processing flags

Get or set `PLAYER_INPUT_PROPERTY_PROCESSING` with named constants. Script code
resolves these names through `openborconstant("NAME")`:

| Constant | Enabled route |
| --- | --- |
| `INPUT_PROCESS_GAME` | Native mapped game controls. |
| `INPUT_PROCESS_KEYBOARD_BINDINGS` | Keyboard contribution to native game controls, including player 1's default binding fallback. Requires `INPUT_PROCESS_GAME`. |
| `INPUT_PROCESS_KEYBOARD_EVENTS` | Ordinary physical-key events and focused text events. |
| `INPUT_PROCESS_MOUSE` | Ordinary pointer, button, and wheel events. |
| `INPUT_PROCESS_CONTROLLER` | Ordinary normalized controller events and, with `INPUT_PROCESS_GAME`, controller contribution to native controls. |
| `INPUT_PROCESS_DEFAULT` | Game, keyboard bindings, and controller. |
| `INPUT_PROCESS_ALL` | Every processing route. |
| `INPUT_PROCESS_NONE` | Early observation only. |

For text entry with controller gameplay, enable game, keyboard events, and
controller while clearing keyboard bindings. For a keyboard/mouse interface,
enable keyboard events and mouse while clearing game processing.

Changes made in the early hook apply before the current event's ordinary
handling. Disabling native input cancels existing command history and processed
holds without manufacturing release-triggered commands. Held native inputs
crossing a mode change must release before they can be admitted again; a fresh
press that enables its own route can be admitted unless the hook consumes it.

## Objects and properties

```c
void input = get_player_input_object(0);
int flags = get_player_input_property(input, openborconstant("PLAYER_INPUT_PROPERTY_PROCESSING"));

set_player_input_property(input, openborconstant("PLAYER_INPUT_PROPERTY_PROCESSING"),
    flags | openborconstant("INPUT_PROCESS_KEYBOARD_EVENTS") | openborconstant("INPUT_PROCESS_MOUSE"));
```

`get_player_input_object(playerindex)` accepts the normal zero-based player
index. The object remains associated with the player when its entity is absent
or replaced.

`get_player_input_property(input, property)` and
`set_player_input_property(input, property, value)` use these properties:

| Property | Access | Meaning |
| --- | --- | --- |
| `PLAYER_INPUT_PROPERTY_PROCESSING` | Read/write | Processing flags above. |
| `PLAYER_INPUT_PROPERTY_KEYBOARD_OWNER` | Read/write | Boolean. Setting true assigns the keyboard/text event stream to this player; false releases it if owned. |
| `PLAYER_INPUT_PROPERTY_MOUSE_OWNER` | Read/write | Boolean with the same ownership behavior for the mouse. |
| `PLAYER_INPUT_PROPERTY_TEXT_ENABLED` | Read/write | Start/stop committed text and composition input for the keyboard owner. |
| `PLAYER_INPUT_PROPERTY_MOUSE_MODE` | Read/write | `INPUT_MOUSE_MODE_ABSOLUTE` or `INPUT_MOUSE_MODE_RELATIVE`; mouse owner only. |
| `PLAYER_INPUT_PROPERTY_CURSOR_VISIBLE` | Read/write | System cursor visibility preference; mouse owner only. |
| `PLAYER_INPUT_PROPERTY_MODIFIERS` | Read | Current keyboard modifier flags. |
| `PLAYER_INPUT_PROPERTY_MOUSE_X`, `PLAYER_INPUT_PROPERTY_MOUSE_Y` | Read | Processed position in authored game-screen coordinates. |
| `PLAYER_INPUT_PROPERTY_MOUSE_DX`, `PLAYER_INPUT_PROPERTY_MOUSE_DY` | Read | Admitted movement accumulated during this tick or compatibility refresh. |
| `PLAYER_INPUT_PROPERTY_MOUSE_INSIDE` | Read | Pointer lies inside the presented game image. |
| `PLAYER_INPUT_PROPERTY_WHEEL_X`, `PLAYER_INPUT_PROPERTY_WHEEL_Y` | Read | Admitted wheel movement during this tick or compatibility refresh. |
| `PLAYER_INPUT_PROPERTY_PLAYER_INDEX` | Read | Owning player index. |

Keyboard and mouse event ownership initially belong to player 1 (index 0).
Ownership selects the new event recipient; existing per-player native keyboard
bindings remain configured separately. In shared-keyboard games, clear keyboard
bindings on each affected player if typing must not operate those characters.

Setters return true on success. Requests requiring an unavailable relative-mouse
mode or ownership return false. Invalid objects, properties, and arguments are
script errors.

## Text input

Text entry has two explicit requirements: the player owns the keyboard stream,
and `PLAYER_INPUT_PROPERTY_TEXT_ENABLED` is true. Enable
`INPUT_PROCESS_KEYBOARD_EVENTS` to receive ordinary text callbacks.

`INPUT_EVENT_TEXT_INPUT` supplies committed UTF-8 through
`INPUT_EVENT_PROPERTY_TEXT`. `INPUT_EVENT_TEXT_EDITING` supplies uncommitted
composition separately; its `VALUE` and `LENGTH` properties describe SDL's
composition selection. Each event owns its text until delivery. Copy returned
text into a script variable to retain it.

Editing keys such as Backspace, Delete, Enter, and arrows remain physical-key
events. Process them in event order alongside committed text. The interface
does not edit a creator's text field automatically.

Existing font selection and general string helpers retain their current byte
semantics. UTF-8 input is preserved, while Unicode-aware text editing and font
glyph mapping remain separate work.

## Event types and values

`get_input_event_property(event, property)` reads the current callback event.
Only `INPUT_EVENT_PROPERTY_HANDLED` is writable.

| Event family | Types |
| --- | --- |
| Physical keyboard | `INPUT_EVENT_KEY_PRESS`, `INPUT_EVENT_KEY_RELEASE`, `INPUT_EVENT_KEY_HOLD`, `INPUT_EVENT_KEY_REPEAT` |
| Text | `INPUT_EVENT_TEXT_INPUT`, `INPUT_EVENT_TEXT_EDITING` |
| Mouse | `INPUT_EVENT_MOUSE_MOVE`, `INPUT_EVENT_MOUSE_BUTTON_PRESS`, `INPUT_EVENT_MOUSE_BUTTON_RELEASE`, `INPUT_EVENT_MOUSE_BUTTON_HOLD`, `INPUT_EVENT_MOUSE_WHEEL` |
| Controller | `INPUT_EVENT_CONTROLLER_PRESS`, `INPUT_EVENT_CONTROLLER_RELEASE`, `INPUT_EVENT_CONTROLLER_HOLD` |
| Cancellation | `INPUT_EVENT_RESET`, delivered to the early hook for focus/device resets. |

Common properties are `TYPE`, `DEVICE`, `DEVICE_INDEX`, `CODE`, `TIME`, `TICKS`,
`SEQUENCE`, `HELD_TICKS`, and `HANDLED`, each prefixed `INPUT_EVENT_PROPERTY_`.
Keyboard events also provide `KEYCODE` and `MODIFIERS`. Pointer events provide
`X`, `Y`, `DX`, `DY`, and `INSIDE`. Text supplies `TEXT`; composition also uses
`VALUE` and `LENGTH`.

`TIME` is the engine simulation time at delivery. `TICKS` is the SDL input
timestamp in milliseconds. `HELD_TICKS` is elapsed input-clock milliseconds;
gameplay code that needs simulation-time charging should use simulation time.
`SEQUENCE` establishes delivery order even when timestamps are identical.

Hold callbacks occur once per gameplay tick, or once per immediate compatibility
refresh, for previously held inputs. Catch-up uses the captured physical clock,
so `HELD_TICKS` need not increase between ticks in the same outer update.
Operating-system key repeat has its own event type. Press and release events
remain distinct even when both occur before one admission.

Keyboard codes use `INPUT_KEY_*` constants, including letters, digits, navigation
keys, function keys, keypad keys, and modifiers. Mouse codes use
`INPUT_MOUSE_BUTTON_LEFT`, `MIDDLE`, `RIGHT`, `X1`, and `X2` with the same prefix.
Modifier flags use `INPUT_MODIFIER_*`, including `SHIFT`, `CTRL`, `ALT`, and `GUI`.

Controller codes are zero-based positions in the existing device input layout:
physical buttons followed by axis directions and hat directions. Device slot and
code are integer indexes. Existing player bindings determine which players
receive a controller's events. When a player has no controller bindings, the
matching controller slot supplies events instead: slot 0 to player 1, slot 1 to
player 2, and so on. This lets a custom interface use a controller before native
actions have been assigned. This first pass exposes the existing digital
controller layout; continuous analog-axis events are a possible later addition.

## State queries

```c
get_input_key_state(input, openborconstant("INPUT_KEY_SPACE"), openborconstant("INPUT_STATE_HELD"));
get_input_mouse_button_state(input, openborconstant("INPUT_MOUSE_BUTTON_LEFT"), openborconstant("INPUT_STATE_PRESSED"));
get_input_controller_state(input, device_slot, button_index, openborconstant("INPUT_STATE_RELEASED"));
```

The state argument defaults to `INPUT_STATE_HELD`; alternatives are
`INPUT_STATE_PRESSED` and `INPUT_STATE_RELEASED`. An optional final Boolean
argument selects physical observation when true. Early hooks use this view to
recognize combinations while their ordinary route is disabled.

Processed state follows enabled, unconsumed events. Pressed and released can
both be true within one tick or compatibility refresh while final held state is
false.

## Mouse coordinates and modes

Absolute position uses the main game's authored resolution. Conversion follows
the renderer's presentation rectangle, including high-DPI window scaling,
letterboxing, and stretch mode. Points outside the image retain their coordinates
with `INSIDE` false. Button events retain the position at the transition.

Relative mode reports device motion for camera/aim control and hides the system
cursor. Relative deltas use SDL's motion units; absolute-mode deltas use the
game-screen conversion. World-space picking and subscreen coordinate transforms
remain creator-controlled operations.

Physical mouse events are distinguished from SDL's synthesized touch mouse, so
existing Android touch controls do not generate duplicate pointer actions.

## Trying the example hooks

The adjacent `examples/player-input` directory contains standalone hook examples.
Merge their `main()` bodies into existing module hooks, or copy them into a test
module that has no `inputearly.c` or `inputevent.c` yet.

The example uses F8 to toggle text entry on player 1. Text mode clears that
player's keyboard game bindings while retaining controller gameplay and enabling
mouse events. Press F8 again to restore keyboard gameplay. Holding controller
input 0 and pressing input 1 toggles controller processing from the early hook,
including while ordinary controller processing is disabled.

The ordinary hook logs committed text and mouse activity. It reports editing
keys so creators can add their own text-field behavior.

## Current boundaries

Player ownership, copied source values, explicit processing state, logical tick
assignment, and independently owned recordings establish the input boundary
for future rollback work. Controlled tick recording and its portable container
include the new device/text stream; the existing INP10 recorder remains a
native-action compatibility path. This implementation does not add rollback
networking.

Focus loss clears transient device state and cancels held interactions through
the early reset event. Ownership transfers discard pending events for the old
owner rather than redirecting earlier input into a new field or player.

## Native recorder lifecycle

`source/legacy_input_recorder.c` owns INP10 session state, allocation, file
validation, and storage. Its public types and functions live in
`source/legacy_input_recorder.h`. `openbor.c` retains a small engine adapter for
native masks, clocks, RNG, save paths, and logging, plus the existing refresh
scheduling calls. This extraction preserves the file layout and sample/seed
timing. INP10 does not gain keyboard, text, or mouse source records; its playback
continues to use the existing scripts and physical-control composition.

Use named commands with `recordinputs()`:

| Command | Behavior |
| --- | --- |
| `A_REC_REC` | Finalize the previous session and arm recording to the supplied path and filename. |
| `A_REC_PLAY` | Finalize the previous session and arm playback from the supplied path and filename. |
| `A_REC_STOP` | Save a recording, or end playback, then release its resources. Repeated stops succeed. |
| `A_REC_FREE` | Discard the current session and release its resources without saving it. |

```c
recordinputs(openborconstant("A_REC_REC"), "", "input-test.inp");
// Capture gameplay through the normal engine update path.
recordinputs(openborconstant("A_REC_STOP"));
```

Passing an empty directory selects the existing Saves directory. Start commands
do not capture or apply a sample from inside the calling script. The
normal update path owns the first sample. Argument validation happens
before replacing the current session, and the previous recording keeps its
own destination while it is finalized. Command validation and finalization
failures report a script error; a later playback-open/read failure is logged
and ends playback.

New INP10 files contain exactly their declared number of initialized records.
Stopping an armed recording before its first sample produces a valid empty
recording. Playback honors every declared record, including the final one,
and ends on the following input refresh. The loader also accepts the single
extra complete trailing record emitted by historical INP10 writers, while
honoring their declared count. It validates the complete header, payload
size, and record sequence before applying input.

Playback stops and logs the first unexpected simulation-time mismatch. It
does not attempt to repair a mismatch by moving the clock without restoring
world state. The current format still has its existing 32-bit header fields
and native record representation; out-of-range values fail explicitly.
The old absolute ten-minute cutoff has been removed. Recordings are still
buffered in memory until stop, and normal shutdown finalizes an active
recording.
