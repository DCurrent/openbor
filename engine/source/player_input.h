/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-30
 * Player-owned device input. Device collection appends value records here;
 * the engine delivers them at its safe input boundary before native controls.
 */
#ifndef OPENBOR_PLAYER_INPUT_H
#define OPENBOR_PLAYER_INPUT_H

#include <stddef.h>
#include <stdint.h>

#define PLAYER_INPUT_KEY_COUNT 512
#define PLAYER_INPUT_MOUSE_BUTTON_COUNT 6
#define PLAYER_INPUT_CONTROLLER_COUNT 4
#define PLAYER_INPUT_CONTROLLER_BUTTON_COUNT 64
#define PLAYER_INPUT_TEXT_SIZE 32
#define PLAYER_INPUT_INITIAL_CAPACITY 64

/* Internal source tags let the native mapper cancel only contributions
 * belonging to a disabled/reset source. Script-facing processing flags
 * remain separate from this pending notification to the backend. */
#define INPUT_NATIVE_SOURCE_KEYBOARD (UINT32_C(1) << 0)
#define INPUT_NATIVE_SOURCE_TOUCH (UINT32_C(1) << 1)
#define INPUT_NATIVE_SOURCE_CONTROLLER(slot) (UINT32_C(1) << (2 + (slot)))
#define INPUT_NATIVE_SOURCE_ALL ((UINT32_C(1) << (2 + PLAYER_INPUT_CONTROLLER_COUNT)) - 1)

typedef enum e_input_process
{
    INPUT_PROCESS_NONE = 0,
    INPUT_PROCESS_GAME = 1u << 0,
    INPUT_PROCESS_KEYBOARD_BINDINGS = 1u << 1,
    INPUT_PROCESS_KEYBOARD_EVENTS = 1u << 2,
    INPUT_PROCESS_MOUSE = 1u << 3,
    INPUT_PROCESS_CONTROLLER = 1u << 4,
    INPUT_PROCESS_ALL = (1u << 5) - 1,
    INPUT_PROCESS_DEFAULT = INPUT_PROCESS_GAME
        | INPUT_PROCESS_KEYBOARD_BINDINGS | INPUT_PROCESS_CONTROLLER
} e_input_process;

typedef enum e_input_device
{
    INPUT_DEVICE_NONE,
    INPUT_DEVICE_KEYBOARD,
    INPUT_DEVICE_MOUSE,
    INPUT_DEVICE_CONTROLLER
} e_input_device;

typedef enum e_input_event_type
{
    INPUT_EVENT_NONE,
    INPUT_EVENT_KEY_PRESS,
    INPUT_EVENT_KEY_RELEASE,
    INPUT_EVENT_KEY_HOLD,
    INPUT_EVENT_KEY_REPEAT,
    INPUT_EVENT_TEXT_INPUT,
    INPUT_EVENT_TEXT_EDITING,
    INPUT_EVENT_MOUSE_MOVE,
    INPUT_EVENT_MOUSE_BUTTON_PRESS,
    INPUT_EVENT_MOUSE_BUTTON_RELEASE,
    INPUT_EVENT_MOUSE_BUTTON_HOLD,
    INPUT_EVENT_MOUSE_WHEEL,
    INPUT_EVENT_CONTROLLER_PRESS,
    INPUT_EVENT_CONTROLLER_RELEASE,
    INPUT_EVENT_CONTROLLER_HOLD,
    INPUT_EVENT_RESET,
    INPUT_EVENT_END
} e_input_event_type;

typedef enum e_input_state
{
    INPUT_STATE_HELD,
    INPUT_STATE_PRESSED,
    INPUT_STATE_RELEASED
} e_input_state;

/*
 * Damon V. Caskey
 * 2026-11-30
 * Value snapshot of the device collection used by native game bindings.
 * Keyboard state is shared: several players may bind the same physical key
 * even though only one player owns its additional keyboard/text callbacks.
 * Controller slots retain their normalized digital layout, and touch already
 * supplies logical actions. No platform-owned memory or handles belong here.
 *
 * An input frame pairs this snapshot with its ordered, routed source events.
 * Processing config and callback results remain application state, so an
 * early hook can still change the current route.
 */
typedef struct s_input_device_state
{
    unsigned char keyboard[PLAYER_INPUT_KEY_COUNT];
    /* Host shortcuts consumed during collection travel with physical state.
     * Creator handling and processing gates remain application state. */
    unsigned char keyboard_suppressed[PLAYER_INPUT_KEY_COUNT];
    uint64_t controllers[PLAYER_INPUT_CONTROLLER_COUNT];
    uint64_t touch;
    uint64_t ticks;
    int focused;
    int focus_regained;
    int controllers_enabled;
} s_input_device_state;

/* Values are copied into the queue, including UTF-8 text. No SDL-owned
 * strings or device handles survive collection. Code is a physical key,
 * mouse button (1-5), or normalized controller bitmap position (0-63).
 * Composition uses value for selection start and length for selection size.
 */
typedef struct s_player_input_event
{
    e_input_event_type type;
    e_input_device device;
    int device_index;
    int code;
    int keycode;
    uint32_t modifiers;
    int value;
    int length;
    double x, y, dx, dy;
    int inside;
    char text[PLAYER_INPUT_TEXT_SIZE];
    uint64_t time;
    uint64_t ticks;
    uint64_t sequence;
    uint64_t queued_sequence; /* Private queue boundary, replaced at enqueue. */
    uint64_t held_ticks;
    int handled;
} s_player_input_event;

/*
 * Damon V. Caskey
 * 2026-12-01
 * Collection order is the vector order, independent of clock values and
 * creator recipients. EVENT contains one normalized device observation;
 * several players can receive linked working copies of that observation.
 * TOUCH stores the complete logical action mask after a touch change. FOCUS
 * records the new focus state. SNAPSHOT retains each poll's final baseline,
 * including state changes which had no explicit platform transition.
 *
 * Common ticks/focused values are authoritative. Append normalizes the EVENT
 * timestamp and SNAPSHOT timestamp/focus from them. Host shortcut suppression
 * belongs to collection; creator handling remains mutable delivery state.
 * The union keeps ownership simple at this transient boundary. These values
 * define no new callback, native action, or simulation scheduling semantics.
 */
typedef enum e_input_observation_type
{
    INPUT_OBSERVATION_NONE,
    INPUT_OBSERVATION_EVENT,
    INPUT_OBSERVATION_TOUCH,
    INPUT_OBSERVATION_FOCUS,
    INPUT_OBSERVATION_SNAPSHOT,
    INPUT_OBSERVATION_END
} e_input_observation_type;

typedef struct s_input_observation
{
    e_input_observation_type type;
    uint64_t ticks;
    int focused;
    int host_suppressed;
    union
    {
        s_player_input_event event;
        uint64_t touch;
        s_input_device_state snapshot;
    } data;
} s_input_observation;

#define INPUT_FRAME_OBSERVATION_NONE SIZE_MAX

/*
 * Damon V. Caskey
 * 2026-11-30
 * Owned source values for one input refresh, before creator hooks run. The
 * builder appends in collection order and resolves each recipient then; the
 * backend validates that recipient against its registered player count.
 * Consumers receive a const frame and copy events into mutable delivery
 * queues. No queue storage, device handles, or platform text is borrowed.
 * This is an in-memory refresh boundary, not a disk format or tick timeline.
 */
typedef struct s_input_frame_event
{
    int player_index;
    s_player_input_event event;
    /* Frame-local origin. NONE preserves explicitly unlinked manual input;
     * linked routes refer to matching EVENT observations, without assuming
     * that routed-array order and physical observation order are identical. */
    size_t observation_index;
} s_input_frame_event;

typedef struct s_input_frame
{
    s_input_device_state devices;
    s_input_frame_event *events;
    size_t event_count;
    size_t event_capacity;
    s_input_observation *observations;
    size_t observation_count;
    size_t observation_capacity;
} s_input_frame;

typedef struct s_player_input_button
{
    unsigned char raw;
    unsigned char raw_pressed;
    unsigned char raw_released;
    unsigned char down;
    unsigned char pressed;
    unsigned char released;
    unsigned char blocked;
    unsigned char game_blocked;
    int keycode;
    uint64_t since;
} s_player_input_button;

typedef struct s_player_input
{
    uint32_t processing;
    int player_index;
    int initialized;
    int text_active;
    int mouse_relative;
    int cursor_visible;
    int reset_game;
    uint32_t native_cancel_sources;
    uint64_t cancellation_serial;
    uint64_t device_generation[4];
    uint32_t modifiers;
    double mouse_x, mouse_y, mouse_dx, mouse_dy;
    double raw_mouse_x, raw_mouse_y;
    double wheel_x, wheel_y;
    int mouse_inside;
    int raw_mouse_inside;
    s_player_input_button keys[PLAYER_INPUT_KEY_COUNT];
    s_player_input_button mouse_buttons[PLAYER_INPUT_MOUSE_BUTTON_COUNT];
    s_player_input_button controllers[PLAYER_INPUT_CONTROLLER_COUNT]
        [PLAYER_INPUT_CONTROLLER_BUTTON_COUNT];

    s_player_input_event *events;
    size_t event_capacity;
    size_t event_head;
    size_t event_count;
    uint64_t next_sequence;
    uint64_t next_queued_sequence;
    uint64_t dispatch_time;
    uint64_t dispatch_ticks;
    uint64_t dispatch_boundary;
    s_player_input_event *current_event;
    int dispatching;
} s_player_input;

typedef void (*player_input_callback)(s_player_input *input,
    s_player_input_event *event, void *context);

/*
 * Damon V. Caskey
 * 2026-11-30
 * Internal observation after creator callbacks. Queue identity is captured
 * before callbacks; synthesized HOLD records use zero. Route admission means
 * the ordinary callback path was entered. Native admission is independent of
 * that route and reflects final handling/config before release unlatches.
 * Cancelled identifies a RESET, device reset, or ended dispatch lifecycle
 * during either callback.
 * Cancellation snapshots let the backend distinguish prior source cleanup
 * from a later fresh transition without making the observer a creator hook.
 */
typedef struct s_player_input_dispatch_result
{
    uint64_t queued_sequence;
    uint64_t cancellation_before;
    uint64_t cancellation_after;
    uint32_t native_cancel_sources;
    int route_admitted;
    int native_admitted;
    int cancelled;
} s_player_input_dispatch_result;

typedef void (*player_input_observer)(s_player_input *input,
    const s_player_input_event *event,
    const s_player_input_dispatch_result *result, void *context);

/* Initialize fresh/cleared storage. Reset retains the allocated capacity;
 * free releases it and clears the object. Owning frames must not be shallow
 * copied. Reserve, append, and deep copy leave the destination unchanged on
 * failure. Append rejects synthesized HOLD events and clears delivery fields.
 */
void input_frame_init(s_input_frame *frame);
void input_frame_reset(s_input_frame *frame);
void input_frame_free(s_input_frame *frame);
/* Check owned-storage metadata before exchanging buffers at an API boundary.
 * Event content and backend-specific recipient bounds are checked separately. */
int input_frame_valid_storage(const s_input_frame *frame);
/* Validate source payloads and linked EVENT identities before application.
 * Recipient upper bounds remain the backend's responsibility. */
int input_frame_valid(const s_input_frame *frame);
int input_frame_reserve(s_input_frame *frame, size_t capacity);
int input_frame_reserve_observations(s_input_frame *frame, size_t capacity);
int input_frame_append(s_input_frame *frame, int player_index,
    const s_player_input_event *event);
int input_frame_append_linked(s_input_frame *frame, int player_index,
    const s_player_input_event *event, size_t observation_index);
/* A failed append leaves the frame and optional output index unchanged. */
int input_frame_append_observation(s_input_frame *frame,
    const s_input_observation *observation, size_t *observation_index);
int input_frame_copy(s_input_frame *destination, const s_input_frame *source);
/* Damon V. Caskey - 2026-12-01
 * Append a complete captured fragment, retaining any final snapshot not
 * already present as its last observation. Linked origins are rebased;
 * unlinked compatibility records retain NONE. Self-concatenation is valid.
 * Destination with no records is an empty accumulator; its devices alone
 * are a baseline. Submit snapshot-only captured fragments as sources.
 * Failure changes neither frame nor the optional source-offset output. */
int input_frame_concat(s_input_frame *destination, const s_input_frame *source,
    size_t *source_observation_offset);
void input_frame_swap(s_input_frame *first, s_input_frame *second);
/* Filter only a mutable live builder. Published frames remain unchanged by
 * ownership/reset actions; their application queues handle cancellation.
 */
void input_frame_discard_device(s_input_frame *frame, int player_index,
    e_input_device device, int slot);

void player_input_init(s_player_input *input, int player_index);
void player_input_reset(s_player_input *input);
void player_input_reset_device(s_player_input *input, e_input_device device,
    int slot);
void player_input_free(s_player_input *input);
/* Damon V. Caskey - 2026-12-01
 * Copy one idle player's complete logical input state into an initialized
 * owner for the same player slot. This is a native checkpoint building block;
 * the caller must also establish the backend's safe tick boundary. Device
 * collection, engine native-command history, timeline IDs, callbacks and host
 * modes are outside this object and are neither captured nor restored here.
 *
 * Both owners must have finished dispatch, including its borrowed event and
 * exclusive queue boundary. Queued values are copied in delivery order without
 * assigning new identities or normalizing them as fresh input. Existing queue
 * capacity is retained when sufficient; growth uses independent storage before
 * replacing the destination. Failure changes neither owner. Valid self-copy
 * succeeds without allocation; distinct owners must never share queue storage.
 */
int player_input_copy(s_player_input *destination, const s_player_input *source);
int player_input_set_processing(s_player_input *input, uint32_t processing);
int player_input_enqueue(s_player_input *input,
    const s_player_input_event *event);
/* Begin clears transients once and freezes the maximum exclusive queue
 * boundary. Step drains a smaller captured boundary without clearing state
 * or generating HOLD. End emits HOLD once and closes the active delivery.
 * Nested delivery of the same player is rejected during callbacks/observers.
 * All routes must be staged before capturing the backend's frame boundaries.
 */
int player_input_dispatch_begin(s_player_input *input, uint64_t boundary,
    uint64_t time, uint64_t ticks);
size_t player_input_dispatch_step(s_player_input *input, uint64_t boundary,
    player_input_callback early, player_input_callback normal,
    player_input_observer observer, void *context);
void player_input_dispatch_end(s_player_input *input, player_input_callback early,
    player_input_callback normal, player_input_observer observer, void *context);
void player_input_dispatch(s_player_input *input, uint64_t time, uint64_t ticks,
    player_input_callback early, player_input_callback normal, void *context);
/* An exclusive queue cutoff captured before any player's callbacks run keeps
 * input collected by a nested loading poll out of this application batch. */
void player_input_dispatch_until(s_player_input *input, uint64_t boundary,
    uint64_t time, uint64_t ticks, player_input_callback early,
    player_input_callback normal, void *context);
int player_input_keyboard_allowed(const s_player_input *input, int code);
uint64_t player_input_controller_allowed(const s_player_input *input, int slot);
int player_input_event_is_current(const s_player_input *input,
    const s_player_input_event *event);
int player_input_get_key_state(const s_player_input *input, int code,
    e_input_state state, int raw);
int player_input_get_mouse_state(const s_player_input *input, int button,
    e_input_state state, int raw);
int player_input_get_controller_state(const s_player_input *input, int slot,
    int button, e_input_state state, int raw);

#endif
