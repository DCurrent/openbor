# Creator-controlled input recording

Creators can own tick recordings through three script functions. The module
chooses its interface, file names, recording duration, restart policy, and
completion handling. The engine supplies checked session ownership and a safe
boundary for changing input sources. There is no built-in recording menu.

This interface records the player-owned keyboard, text, mouse, controller, and
native input source described in [player-input.md](player-input.md). Files use
the [OBORTICK container](input-recording-format.md). Existing `recordinputs()`
commands continue to operate the separate INP10 compatibility recorder.

## Functions and handles

```c
void session = create_input_recording_session();
int result = input_recording_session_command(session,
    openborconstant("INPUT_SESSION_COMMAND_STOP_RECORDING"));
int mode = get_input_recording_session_property(session,
    openborconstant("INPUT_SESSION_PROPERTY_MODE"));
```

`create_input_recording_session()` takes no arguments. It returns an opaque
unsigned 64-bit handle, or an empty value if allocation fails. Preserve that
returned variant type instead of converting it to another integer type,
pointer, or decimal. Script `void`
variables and global variables preserve its variant type. Handles are process
local, monotonically assigned, and never reused. They are not recording data
and must not be written to a file for later reuse.

The registry validates a handle before accessing its storage. Successful
`DESTROY` invalidates every copy of that handle. Generic `free()` is not the
session destructor; use the named command and clear the creator's variable
only after it succeeds. Runtime shutdown releases inactive sessions after
backend teardown; a still-borrowed owner is never force-freed from a callback.

Commands and properties use named constants through `openborconstant()`.
Selectors and Boolean options must use integer variants; every decimal
variant, including `1.0`, and conversions from strings or pointers are rejected.
Wrong types, argument counts, unknown
selectors, and invalid/stale handles are script errors. Expected operational
failures, such as a busy source, an incompatible start, or a file error, return
an `INPUT_SESSION_*` result so the creator can handle them.

## Session control hook

Place optional session-management logic in `data/scripts/inputsession.c`.
The engine calls its `main()` once at the outer-update boundary, before source
preparation and simulation admission. The hook remains reachable when playback
has reached EOF or a source error has blocked gameplay.

Every mutating session command requires this hook's execution scope. Calling
one from an input event, ordinary update, entity callback, or level script
returns `INPUT_SESSION_BUSY` without queuing work. Create handles and inspect
status from those scripts as needed, then set a creator-owned request for the
next `inputsession.c` call. Helper functions in that hook share its scope;
separately executed scripts and synchronous entity callbacks do not inherit it.

| Hook local | Meaning |
| --- | --- |
| `in_game` | Whether this outer update uses level mode with a loaded level. This can remain true during pause or Options; use `can_start` for command eligibility. |
| `can_start` | Whether the current engine context permits a controlled reset or recording/playback start. Ownership and backend checks still apply. |
| `blocked` | Whether a previous source result has stopped normal update work. |
| `input_result` | The retained source result: `INPUT_REPLAY_READY`, `INPUT_REPLAY_EOF`, or `INPUT_REPLAY_ERROR`. This is separate from a command's result. |

Starting/resetting normally requires a gameplay update with a loaded level,
no pause, active menu/cutscene, or pending level/menu exit, and the legacy recorder
stopped. Eligibility follows the current update context. Parent menu/title
flags may remain set while the engine runs a level, and the in-level GO arrow
also has a screen flag; those flags do not make gameplay a menu. Actual menu
and selection updates remain ineligible, including Options opened directly
from a script while a level is still loaded and unpaused.

Explicit `RESET_LIVE` may also recover a retained backend source failure from
the control hook outside gameplay. Ownership and idle checks still apply; that exception
does not permit starting a recording or playback in a menu. The bridge supplies
the actual player objects and world clock; scripts cannot substitute a clock
argument to bypass the controlled-start check. State is checked again when the
command executes.

This hook is for session control. It does not supply live keyboard/mouse input
while replay is selected, and it is not a drawing hook. Blocked updates skip
ordinary gameplay scripts, simulation, and presentation. Queued drawing is
discarded on these returns, and elapsed host time is consumed so a long EOF
hold does not become simulation catch-up after recovery. Recursive `update()`
calls do not reenter the hook or admit gameplay inside its command scope.

At EOF/error, playback stays selected until the creator explicitly stops it,
unless external teardown releases its attachment.
Stopping or recovering a blocked source ends that outer update. Live gameplay
can resume on a subsequent update, so it cannot leak into the last recorded
tick. Source errors in the ordinary update path are reported to this hook when
it exists; modules without it retain the engine's existing fatal-error policy.
Blocked updates stay latched until explicit source control succeeds. Inspect
the hook's `input_result` as well as session status: an engine policy error can
block admission while the underlying replay cursor still reports ready.
Successful recovery consumes the hook's blocked marker, while the session
continues to retain its EOF/failure completion for inspection.

Stop playback before entering a blocking menu/movie path that uses immediate
`inputrefresh()`. That legacy path cannot drive the control hook while blocked.
The control hook itself must not enter a blocking menu or nested update loop;
queue that transition for a later ordinary callback after playback has stopped.
An independently responsive host-input/presentation channel remains separate
work.

## Commands

Call `input_recording_session_command(session, command[, argument])`.

| Command constant | Optional/required third argument | Behavior |
| --- | --- | --- |
| `INPUT_SESSION_COMMAND_RESET_LIVE` | Optional integer Boolean `relative_mouse_supported`, default `0`. | Establish or recover a fresh live input context, retaining stored recording data. Declare `1` only if the controlled session permits relative mouse mode. |
| `INPUT_SESSION_COMMAND_START_RECORDING` | None. | Attach a passive observer at an already-fresh controlled boundary. Replace old data only when attachment succeeds. |
| `INPUT_SESSION_COMMAND_STOP_RECORDING` | None. | End the recording observer without switching the selected input source. |
| `INPUT_SESSION_COMMAND_START_PLAYBACK` | None. | Select this session's stopped recording after checking the current player count and world clock. |
| `INPUT_SESSION_COMMAND_STOP_PLAYBACK` | None. | Explicitly return from this session's playback to live input. |
| `INPUT_SESSION_COMMAND_LOAD` | Required nonempty string path. | Load a private stopped recording transactionally; do not select it for playback. |
| `INPUT_SESSION_COMMAND_SAVE` | Required nonempty string path. | Save stopped data to the supplied filesystem path. |
| `INPUT_SESSION_COMMAND_DESTROY` | None. | Release an inactive session. Busy/borrowed storage and its handle remain intact. |

For a live capture, configure input ownership and processing, prepare the
world, then issue `RESET_LIVE` followed by `START_RECORDING` in the same control
callback. Reset polls a held-device baseline and discards older source history.
Observer attachment does not poll or silently repair an unfresh boundary.
Starting/stopping the observer does not reset player controls.

Successful controlled reset/playback start and an actual successful return
from playback clear engine-derived input state: masks, pending native actions,
command history, and hold/charge bookkeeping. Entity/world state and
`disablekeys` remain creator-owned. This prevents a stale live hold from
becoming an invented release at the first replay tick.

Recording remains separate from source selection. One session may play back
while a second observes that fresh source. Stop the observer before stopping
playback. Commands cannot silently stop or replace another session's source.

### Results and recovery

`INPUT_SESSION_OK` means the command succeeded. Other results are
`INPUT_SESSION_PENDING`, `INPUT_SESSION_INVALID_ARGUMENT`,
`INPUT_SESSION_INVALID_STATE`, `INPUT_SESSION_BUSY`,
`INPUT_SESSION_BACKEND_ERROR`, `INPUT_SESSION_FILE_ERROR`, and
`INPUT_SESSION_OUT_OF_MEMORY`. The C session layer supports pending stops;
ordinary script commands run between ticks, so stopping normally completes
immediately. Inspect mode/completion when a pending result is reported.

Return-to-live synchronization can fail after playback has already detached.
`RECOVERY_REQUIRED` distinguishes that failure from successful live operation.
Repeating `STOP_PLAYBACK` does not repair it. Stop any remaining observer and
explicitly issue `RESET_LIVE`. The retained source-failure recovery exception
also works outside gameplay, so a failed return cannot trap the creator in a
menu that cannot start a controlled segment. Preserve the error and show the
creator's chosen status instead of assuming a stopped cursor means live input
is working.

### Files

Load/save are synchronous and use ordinary filesystem paths, relative to the
engine's working directory when a relative path is supplied. They do not read
from the module's packed asset namespace or create parent directories. The
session owns opening and closing the stream.

Load checks format, sizes, checksums, source validity, and final close before
replacing existing data. Every failure preserves the previous recording. Save
validates a stopped recording before opening its destination, then writes
directly: an existing destination is truncated and an I/O failure may leave
a partial file. There is no atomic pathname replacement or implicit autosave.
Check both the command result and `FILE_STATUS`; failed saves retain the
in-memory recording.

## Read-only properties

Use `get_input_recording_session_property(session, property)`. Each selector
below has the `INPUT_SESSION_PROPERTY_` prefix. Queries inspect retained state;
they do not poll devices, run hooks, advance a cursor, or stop a source.

| Selector suffix | Value |
| --- | --- |
| `MODE` | `INPUT_SESSION_IDLE`, `INPUT_SESSION_RECORDING`, `INPUT_SESSION_STOPPING`, or `INPUT_SESSION_PLAYBACK`. |
| `RECORDING_STATE` | `INPUT_RECORDING_EMPTY`, `INPUT_RECORDING_ACTIVE`, `INPUT_RECORDING_STOPPED`, or `INPUT_RECORDING_FAILED`. |
| `COMPLETION` | `INPUT_SESSION_COMPLETION_NONE`, `STOPPED`, `EOF`, `FAILED`, or `INTERRUPTED`, each with the full prefix. |
| `PLAYBACK_RESULT` | `INPUT_REPLAY_READY`, `INPUT_REPLAY_EOF`, or `INPUT_REPLAY_ERROR`; meaningful during playback. |
| `LAST_RESULT` | Last script command result, including a boundary refusal. Queries leave it intact. |
| `FILE_STATUS` | Detailed `INPUT_RECORDING_FILE_*` result of the last load/save admitted to the session core. Boundary refusals leave it intact. |
| `RECORD_COUNT` | Number of completed source records. Unsigned 64-bit. |
| `PLAYBACK_INDEX` | Retained playback position. Unsigned 64-bit. |
| `PLAYER_COUNT` | Controlled-start player count. Unsigned 64-bit. |
| `FIRST_TICK_ID`, `CONTEXT_ID` | Recorded initial input identities. Unsigned 64-bit. |
| `WORLD_TIME` | Recorded starting world clock. Unsigned 64-bit; reading it does not restore the world. |
| `RELATIVE_MOUSE_SUPPORTED` | Recorded controlled-start capability declaration. |
| `BACKEND_BUSY` | Whether assigned input/application work prevents an idle operation. |
| `RECOVERY_REQUIRED` | Whether the backend has a retained source failure requiring explicit recovery. |

Completion survives an explicit stop and remains available until a successful
recording start, playback start, or load. `INTERRUPTED` means external teardown
removed an attachment before its terminal result was observed; it does not
claim the entire recording played. Activity, stored-data state, command result,
and completion answer different questions and should not be conflated.

## Preparing a repeatable world

The recording is an input segment, not a saved game. Before playback, prepare
equivalent entities, stage state, creator gameplay variables, RNG state, and
other simulation state. Matching the clock alone is insufficient. Merely setting
`elapsed_time` to `WORLD_TIME` cannot rewind existing entities or timers.

The `test/player-input` branch of `DCurrent/boilerplate_module` demonstrates a
creator-owned interface around a finite capture and a deliberately restarted
test scene. Its level-start setup and completion handler are part of that
fixture's policy, not an engine-wide restoration guarantee.

For future rollback, session management and file I/O belong outside repeated
simulation execution. The source packet is captured before gameplay hooks;
replay applies that source through the same input path. The control hook does
not belong in a tick resimulation loop.

The C-only [scoped input repetition](player-input.md#scoped-input-repetition)
API isolates known input host effects and queued forward input while repeating
supplied input. It preserves `inputearly.c` and `inputevent.c` delivery because
their handled decisions and processing changes affect native admission.
`inputsession.c` is not invoked by the repeat adapter, and this scope adds no
creator session command or script mode. Existing record, stop, save, load,
and prepared-scene playback workflows keep their current behavior.

The engine's private [single-tick execution boundary](player-input.md#single-tick-engine-boundary)
now keeps ordinary world iteration separate from outer scheduling and
presentation. Recording admission and completion retain their existing tick
boundaries; outer update hooks and the legacy INP10 refresh path retain their
existing cadence. This separation adds no creator command for rewinding or
repeating a complete world tick.

The scope does not restore creator variables or protect arbitrary effects
issued by scripts. World snapshots, deterministic world execution, prediction,
network transport, and audio/render/file-effect policies still require their
own implementation. Repeating input alone does not establish a matching game
world or make a module safe for rollback.
