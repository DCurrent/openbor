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
retain their existing player order and refresh cadence. Native results are
published after the hooks, preserving their control over input admission.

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
matching routed records still in the live builder. Shared physical observations
remain available to other native consumers. Frames already returned to a caller
retain their original values and recipients. Reapplying a retained frame requires
the appropriate application state; copying source input does not restore players,
scripts, input admission history, or the rest of the world.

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

Source records contain physical transitions, repeats, committed/composition
text, normalized pointer values, and resets. The frame builder rejects generated
HOLD events and clears delivery-only fields such as handled, sequence, held
duration, and simulation time. Dispatch regenerates them from the supplied
frame and application state.

These are in-memory frames for input refreshes. Assignment to individual
simulation ticks and a portable recording format are subsequent steps; the
legacy recorder is unchanged. Host effects such as fullscreen, cursor, and
relative-mouse requests also need an explicit policy before rollback can repeat
arbitrary input hooks.

## Native edges and pending actions

Native controls distinguish the final held mask, fresh presses, fresh releases,
and cancellation. Press and release can both occur in one refresh while the
final held mask is empty. Cancellation removes a source's pending contribution
without turning it into a physical release. Shared-source composition preserves
an unaffected source's genuine input.

| Player mask | Meaning |
| --- | --- |
| `keys` | Admitted final held state. |
| `newkeys` | Fresh admitted presses for this input refresh. |
| `releasekeys` | Fresh admitted releases for this input refresh. |
| `playkeys` | Unconsumed native press opportunities, including a released tap awaiting native logic. |

Active gameplay retains a released press until its player receives one native
opportunity. The opportunity includes the current action and thinker; an
animation may decline the requested action, after which the released pulse is
retired. Joining an active game has an equivalent opportunity in the status
update. This prevents zero-tick refreshes or the slower native think schedule
from losing a tap. Held movement and charge duration still use the held state.

Native charge attacks require an accepted ordinary Attack while the button
remains held. Fresh Attack presses start a new charge cycle, so a short tap
cannot inherit the timer of a cancelled hold. When a release and new press
coalesce in one refresh, the new press invalidates older charge eligibility.
The existing entity charge timer remains adjustable by scripts; unrelated
uses of that timer are unchanged.

Scripts remain authoritative over `playkeys`. Pending metadata only allows an
existing bit to survive; it never restores a bit that a script or native action
cleared. Native release opportunities are retained separately from public
`releasekeys`, so InputAll, key scripts, and command history do not receive the
same release on successive refreshes. Explicitly assigning `releasekeys`
replaces that pending native release too, including an assignment of zero when
the current public mask is already zero.

Pause, menu/movie polling, freeze, entity replacement, and player resets end
pending released gameplay actions. An input-policy reset also cancels older
pending actions, matching its existing cancellation of command history; fresh
admitted edges from the new refresh are processed afterward. InputAll and key
scripts keep their current refresh cadence. Simulation tick assignment remains
a subsequent step.

Native action masks and command history still coalesce input within a refresh.
They can represent at least one press and release of an action, but do not
encode the count or order of repeated taps. Combined pending masks can also
satisfy an existing multi-button native check. The physical observation stream
retains the original order for the later tick/recording work; this change does
not claim an ordered native action timeline.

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
| `PLAYER_INPUT_PROPERTY_MOUSE_DX`, `PLAYER_INPUT_PROPERTY_MOUSE_DY` | Read | Admitted movement accumulated during this input refresh. |
| `PLAYER_INPUT_PROPERTY_MOUSE_INSIDE` | Read | Pointer lies inside the presented game image. |
| `PLAYER_INPUT_PROPERTY_WHEEL_X`, `PLAYER_INPUT_PROPERTY_WHEEL_Y` | Read | Admitted wheel movement during this input refresh. |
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

Hold callbacks occur once per input refresh for previously held inputs.
Operating-system key repeat has its own event type. Press and release events
remain distinct even when both occur before one input refresh.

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
both be true within one refresh while final held state is false.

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

## Initial-pass boundaries

Player ownership, copied event values, and explicit processing state establish a
boundary for future recording and rollback work. The existing native action
recorder is unchanged in this pass: it does not record the new raw device/text
event stream. This implementation does not add rollback networking.

Focus loss clears transient device state and cancels held interactions through
the early reset event. Ownership transfers discard pending events for the old
owner rather than redirecting earlier input into a new field or player.

## Native recorder lifecycle

The first recorder stabilization step repairs the existing native-action
recorder. It does not extend its data to the new keyboard, text, or mouse
events yet. Deterministic input delivery and a new recording format are
subsequent work; the current playback path still uses the existing input
scripts and physical-control composition.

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

An empty directory selects the existing Saves directory. A start command
does not capture or apply a sample from inside the calling script. The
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
