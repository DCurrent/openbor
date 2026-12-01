# Portable input recording container

`source/input_recording_file.c` stores one completed `s_input_recording` segment
in the `OBORTICK` container. Container version 1 and source schema 1 preserve
the controlled-start descriptor, source observations and routes, cancellation
fences, original identities, and observed tick outcomes. Loading produces an
owned stopped recording suitable for the existing replay cursor.

Storage does not poll devices, select an input source, run callbacks, or restore
the world. The caller supplies a compatible engine, module, configuration, and
equivalent initial world before selecting playback. The container does not
carry build/module fingerprints, entities, script variables, RNG state, or a
rollback checkpoint. Binding integers retain their values for interpretation
by a compatible input backend.

INP10 remains a separate legacy format with its existing commands and reader.
The codec has C entry points, while the owned session layer supplies
[creator script commands](input-recording-script.md). Modules choose their
own recording/playback interface; the codec does not add an engine menu.

## C interface and ownership

Include `input_recording_file.h` and use:

```c
e_input_recording_file_status input_recording_file_write(
    FILE *stream, const s_input_recording *recording);
e_input_recording_file_status input_recording_file_read(
    FILE *stream, s_input_recording *recording);
const char *input_recording_file_status_string(
    e_input_recording_file_status status);
```

Compare the return value with `INPUT_RECORDING_FILE_OK`, which is zero. The
status string is a diagnostic for the caller; the codec does not log or exit
the engine itself.

Both operations borrow a caller-owned binary stream and leave closing it to
the caller. Write requires a valid stopped segment and fresh or truncated
output from the current stream position. Validation and byte sizing precede
the first write. Success includes `fflush()`. The caller must still check
`fclose()` and arrange any required durable or atomic path replacement. Failed
I/O can leave partial output, and the codec does not replace a pathname.

Read requires stable, seekable binary input from the current position through
EOF. The destination must have been initialized with `input_recording_init()`
and must be inactive with no staged capture. End every observer attachment and
borrowing replay cursor before replacing or freeing its owner. The core does
not maintain a registry of external borrowers.

The reader verifies the header, declared payload length, checksums, and exact
EOF before allocating from file-supplied counts. It then restores an opaque
`fpos_t` position, decodes into a separate owner using remaining-byte budgets,
and verifies the payload again. This avoids a `long`-sized file-offset limit.
Counts must also fit host storage and checked allocation arithmetic; there is
no arbitrary duration or record-count ceiling.

Full source and replay validation precede publication. Final replacement uses
the core recording lifecycle, advances the destination's generation without
wrapping, and leaves it stopped. Every error preserves the destination's prior
values and allocations, including failure of the final descriptor allocation.
The input stream is at EOF on success; its position is unspecified on failure.
Byte checksums detect corruption; game-content compatibility remains the
caller's responsibility.

## Scalar encoding

All multibyte integers use little-endian order. Fields are emitted individually;
structure padding, pointers, allocation capacities, queue cursors, and native
C enum representations never enter the file.

| Notation | Encoding |
| --- | --- |
| `u8` | One unsigned byte. |
| `u32` | Four-byte unsigned integer. |
| `u64` | Eight-byte unsigned integer. |
| `i32` | Four-byte signed integer in two's-complement representation. |
| `f64` | Eight bytes containing the exact IEEE binary64 representation, serialized as a little-endian `u64`. |
| `bytes[N]` | Exactly N bytes, without an implicit terminator or length prefix. |

Host checks require eight-bit bytes, representable signed fields, and a
compatible binary64 representation. Floating-point values retain their exact
bits, including negative zero and NaN payloads accepted by the source model.
All 32 bytes of an event's text field are preserved, including bytes after its
first NUL. Text-input/editing events still undergo the core's existing UTF-8
validation. The file layer does not add a narrower source-value policy.

## Header

The fixed header occupies 64 bytes. Offsets are measured from the container's
starting stream position.

| Offset | Field | Type | Version 1 value or meaning |
| ---: | --- | --- | --- |
| 0 | Magic | `bytes[8]` | ASCII `OBORTICK`, without a NUL. |
| 8 | Container version | `u32` | 1. |
| 12 | Header size | `u32` | 64. |
| 16 | Flags | `u32` | 0. |
| 20 | Keyboard entries | `u32` | 512. |
| 24 | Controller slots | `u32` | 4. |
| 28 | Buttons per controller | `u32` | 64. |
| 32 | Mouse-button state entries | `u32` | 6; valid button codes remain 1 through 5. |
| 36 | Event text bytes | `u32` | 32. |
| 40 | Bindings per player | `u32` | 64. |
| 44 | Source schema | `u32` | 1. |
| 48 | Payload length | `u64` | Exact byte count after the header. |
| 56 | Payload CRC-32 | `u32` | CRC of every payload byte. |
| 60 | Header CRC-32 | `u32` | CRC of header bytes 0 through 59, including the payload CRC. |

CRC-32 uses reflected polynomial `0xEDB88320`, initial state `0xFFFFFFFF`, and
final XOR `0xFFFFFFFF`, matching the algorithm described in the
[W3C CRC reference](https://www.w3.org/TR/PNG-CRCAppendix.html). The check value
for ASCII `123456789` is `0xCBF43926`. Checksums are calculated over encoded
bytes, before interpreting them as host values.

Unknown versions, source schemas, dimensions, or flags are rejected. Version 1
has no optional extensions, compression, concatenated containers, or trailing
padding. Any bytes after the declared payload are an error.

Container version identifies the byte layout. Source schema identifies the
meaning of source enum values, flags, and compatible backend binding codes.
Changes to those meanings require an explicit schema/version decision, even
when the C structure sizes or encoded dimensions remain the same.

## Payload

Fields appear in the order shown below, without alignment padding. The payload
starts with `record_count:u64`, followed by one descriptor and exactly that
many length-prefixed tick records. Zero records is a valid empty segment.

### Device snapshot

Each snapshot occupies 1,084 bytes:

| Field | Type |
| --- | --- |
| Keyboard held states | `512 * u8` |
| Host-suppressed keyboard states | `512 * u8` |
| Controller masks | `4 * u64` |
| Touch action mask | `u64` |
| Source ticks | `u64` |
| Focused | `u32` |
| Focus regained | `u32` |
| Controllers enabled | `u32` |

Keyboard array entries and the three scalar flags must be zero or one. The
descriptor's baseline also requires `focus_regained` to be zero.

### Controlled-start descriptor

| Field | Type |
| --- | --- |
| First tick ID | `u64` |
| Context ID | `u64` |
| Initial world time | `u64` |
| Player count | `u32` |
| Keyboard owner | `i32` |
| Mouse owner | `i32` |
| Relative mouse supported | `u32` |
| Default binding settings | `64 * i32` |
| Baseline | Device snapshot |
| Player configurations | `player_count` configurations below |

Each player configuration occupies 272 bytes: `processing:u32`,
`settings[64]:i32`, `text_enabled:u32`, `mouse_relative:u32`, and
`cursor_visible:u32`, in that order. Mode/capability values are zero or one.
Relative mode requires the declared capability. Owner -1 means unowned;
other owner values must name a player in the descriptor.

The payload prefix, through the descriptor baseline and including the initial
record count, occupies 1,388 bytes before player configurations.

### Tick record

Each record starts with `body_length:u64`. That length excludes its own eight
bytes and covers the complete body:

| Field | Type |
| --- | --- |
| Tick ID | `u64` |
| Context ID | `u64` |
| Entry world time | `u64` |
| Completion world time | `u64` |
| Completion outcome | `u32` |
| Observation count | `u64` |
| Route count | `u64` |
| Fence count | `u64` |
| Final device state | Device snapshot |
| Observations | Ordered observation records below |
| Routes | Ordered route records below |
| Fences | Ordered fence records below |

The fixed body prefix occupies 1,144 bytes. Tick IDs are contiguous from the
descriptor's first ID, without wrapping; every record uses the descriptor's
context. Outcome 1 is `INPUT_TICK_ADVANCED`; outcome 2 is
`INPUT_TICK_CONTEXT_RETIRED` and is permitted only on the final record. World
clocks and source timestamps keep their original values. The codec does not
impose a +1 clock increment, monotonic world time, or equality between the
descriptor clock and the first admission clock.

### Observations

Every observation begins with `type:u32`, `ticks:u64`, `focused:u32`, and
`host_suppressed:u32`, occupying 20 bytes. Both flags are zero or one. The type
selects the remaining payload:

| Type | Source kind | Payload |
| ---: | --- | --- |
| 1 | `INPUT_OBSERVATION_EVENT` | The 100-byte event payload below. |
| 2 | `INPUT_OBSERVATION_TOUCH` | Complete touch action mask, `u64`. |
| 3 | `INPUT_OBSERVATION_FOCUS` | No additional bytes. |
| 4 | `INPUT_OBSERVATION_SNAPSHOT` | Device snapshot; its ticks/focused fields must match the common fields. |

Event payload fields, in order, are:

| Field | Type |
| --- | --- |
| Event type | `u32` |
| Device | `u32` |
| Device index | `i32` |
| Code | `i32` |
| Keycode | `i32` |
| Modifiers | `u32` |
| Value | `i32` |
| Length | `i32` |
| X, Y, DX, DY | `4 * f64` |
| Inside | `i32` |
| Text | `bytes[32]` |

Event ticks are reconstructed from the observation's common ticks. Source
events require zero delivery time, sequence, queued sequence, held duration,
and handled state; those fields are reconstructed as zero. Generated HOLD
events are excluded from source recordings. Unused observation union storage
is not serialized.

### Routes and fences

Each route occupies 12 bytes: `player_index:i32`, then
`observation_index:u64`. Its event is reconstructed from the referenced EVENT
observation. Routes require valid players and origins, matching source values,
and nondecreasing origins within each player's route sequence. The route
vector retains its original order. Unlinked manual events are outside the
recording model and cannot be encoded.

Each fence occupies 20 bytes: `observation_offset:u64`, `player_index:i32`,
`native_sources:u32`, then `preserve_baseline:u32`. Offsets are nondecreasing
and may equal the observation count to cancel after the final observation.
The player must exist, the source mask must be a nonempty subset of known
native sources, and `preserve_baseline` is zero or one.

## Source schema 1 codes

The codec pins these meanings independently of native enum storage:

| Family | Values |
| --- | --- |
| Devices | NONE 0, KEYBOARD 1, MOUSE 2, CONTROLLER 3. |
| Source events | KEY_PRESS 1, KEY_RELEASE 2, KEY_REPEAT 4, TEXT_INPUT 5, TEXT_EDITING 6, MOUSE_MOVE 7, MOUSE_BUTTON_PRESS 8, MOUSE_BUTTON_RELEASE 9, MOUSE_WHEEL 11, CONTROLLER_PRESS 12, CONTROLLER_RELEASE 13, RESET 15. |
| Processing bits | GAME 1, KEYBOARD_BINDINGS 2, KEYBOARD_EVENTS 4, MOUSE 8, CONTROLLER 16. |
| Native source bits | KEYBOARD 1, TOUCH 2, controller slots 0 through 3 use 4, 8, 16, 32. |

The source model's device/type/code and text rules still apply. The codec
rejects invalid encoded values instead of letting append-time normalization
silently change them into different source observations.

## Error results

| Status | Meaning |
| --- | --- |
| `INPUT_RECORDING_FILE_OK` | The operation completed successfully. |
| `INPUT_RECORDING_FILE_INVALID_ARGUMENT` | Required pointer or argument is invalid. |
| `INPUT_RECORDING_FILE_INVALID_STATE` | The recording owner cannot be written or replaced in its current lifecycle state. |
| `INPUT_RECORDING_FILE_UNSUPPORTED_HOST` | The host cannot represent the codec's scalar contract. |
| `INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT` | The magic, version, schema, dimensions, or flags are unsupported. |
| `INPUT_RECORDING_FILE_INVALID_DATA` | Encoded fields, lengths, source relationships, or replay metadata are invalid. |
| `INPUT_RECORDING_FILE_TRUNCATED` | EOF arrived before a required field or declared payload ended. |
| `INPUT_RECORDING_FILE_CHECKSUM_MISMATCH` | Header or payload bytes disagree with their checksum. |
| `INPUT_RECORDING_FILE_TRAILING_DATA` | Extra bytes follow the declared container. |
| `INPUT_RECORDING_FILE_IO_ERROR` | Reading, writing, stream positioning, or flushing failed. |
| `INPUT_RECORDING_FILE_OUT_OF_MEMORY` | Memory allocation required for decoding or publication failed. |

Files can violate several rules simultaneously. The returned status describes
the first failure encountered by the validation order; the reader never
publishes a partially valid segment or substitutes live input.
