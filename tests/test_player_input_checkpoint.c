/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Restore the production player's logical input state, then repeat real
 * dispatch. Checkpoint ownership is independent of the live queue and does
 * not turn pending source values into freshly enqueued input.
 */
#include "player_input.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks, allocation_calls, live_allocations;
static int allocation_failure;
#define CHECK(value) do { ++checks; assert(value); } while(0)

static void *checkpoint_malloc(size_t size)
{
    void *result;
    ++allocation_calls;
    if(allocation_failure) return NULL;
    result = malloc(size);
    if(result) ++live_allocations;
    return result;
}

static void *checkpoint_realloc(void *pointer, size_t size)
{
    void *result;
    int had_pointer = pointer != NULL;
    ++allocation_calls;
    if(allocation_failure) return NULL;
    result = realloc(pointer, size);
    if(result && !had_pointer) ++live_allocations;
    return result;
}

static void checkpoint_free(void *pointer)
{
    if(pointer)
    {
        CHECK(live_allocations);
        --live_allocations;
    }
    free(pointer);
}

/* Keep fault injection in the fixture, including compiler substitutions
 * between allocation functions. The production implementation is unchanged. */
#define malloc checkpoint_malloc
#define realloc checkpoint_realloc
#define free checkpoint_free
#include "../engine/source/player_input.c"
#undef free
#undef realloc
#undef malloc

enum { KEY_HELD = 20, KEY_CONSUMED = 21, CONTROLLER_HELD = 8,
    CONTROLLER_NEW = 5, TRACE_CAPACITY = 256 };
#define TEST_CLOCK (UINT64_C(1) << 40)

typedef struct checkpoint_trace
{
    s_player_input_event events[TRACE_CAPACITY];
    s_player_input_dispatch_result results[TRACE_CAPACITY];
    unsigned count, normal_count, deferred_count, guard_count;
    int consume_key, append_deferred;
    s_player_input *guard_checkpoint;
} checkpoint_trace;

static s_player_input_event event_value(e_input_event_type type, int code,
    uint64_t ticks)
{
    s_player_input_event event = {0};
    event.type = type;
    event.code = code;
    event.ticks = ticks;
    return event;
}

static void queue(s_player_input *input, e_input_event_type type, int code,
    uint64_t ticks)
{
    s_player_input_event event = event_value(type, code, ticks);
    CHECK(player_input_enqueue(input, &event));
}

static void check_event(const s_player_input_event *actual,
    const s_player_input_event *expected)
{
#define EVENT_FIELD(field) CHECK(actual->field == expected->field)
    EVENT_FIELD(type); EVENT_FIELD(device); EVENT_FIELD(device_index);
    EVENT_FIELD(code); EVENT_FIELD(keycode); EVENT_FIELD(modifiers);
    EVENT_FIELD(value); EVENT_FIELD(length); EVENT_FIELD(x); EVENT_FIELD(y);
    EVENT_FIELD(dx); EVENT_FIELD(dy); EVENT_FIELD(inside); EVENT_FIELD(time);
    EVENT_FIELD(ticks); EVENT_FIELD(sequence); EVENT_FIELD(queued_sequence);
    EVENT_FIELD(held_ticks); EVENT_FIELD(handled);
#undef EVENT_FIELD
    CHECK(memcmp(actual->text, expected->text, sizeof(actual->text)) == 0);
}

static void check_state(const s_player_input *actual,
    const s_player_input *expected)
{
    s_player_input left = *actual, right = *expected;
    size_t index;
    /* Allocation layout is deliberately not logical input state. Everything
     * else, including idle dispatch clocks and cancellation generations, is. */
    left.events = right.events = NULL;
    left.event_capacity = right.event_capacity = 0;
    left.event_head = right.event_head = 0;
    CHECK(memcmp(&left, &right, sizeof(left)) == 0);
    for(index = 0; index < expected->event_count; ++index)
        check_event(&actual->events[(actual->event_head + index) % actual->event_capacity],
            &expected->events[(expected->event_head + index) % expected->event_capacity]);
}

static void reject_copy(s_player_input *destination,
    const s_player_input *source)
{
    s_player_input destination_before = *destination, source_before = *source;
    unsigned calls = allocation_calls;
    CHECK(!player_input_copy(destination, source));
    CHECK(memcmp(destination, &destination_before, sizeof(*destination)) == 0);
    CHECK(memcmp(source, &source_before, sizeof(*source)) == 0);
    CHECK(allocation_calls == calls);
}

static void early(s_player_input *input, s_player_input_event *event,
    void *context)
{
    checkpoint_trace *trace = context;
    CHECK(player_input_event_is_current(input, event));
    if(trace->consume_key && event->type == INPUT_EVENT_KEY_PRESS
        && event->code == KEY_CONSUMED) event->handled = 1;
    if(trace->append_deferred && event->type == INPUT_EVENT_TEXT_INPUT
        && event->value == 91)
    {
        s_player_input_event deferred = event_value(INPUT_EVENT_TEXT_INPUT, 0,
            TEST_CLOCK + 1401);
        strcpy(deferred.text, "deferred");
        deferred.value = 9001;
        CHECK(player_input_enqueue(input, &deferred));
        ++trace->deferred_count;
    }
    if(trace->guard_checkpoint)
    {
        reject_copy(trace->guard_checkpoint, input);
        reject_copy(input, trace->guard_checkpoint);
        reject_copy(input, input);
        CHECK(player_input_event_is_current(input, event));
        ++trace->guard_count;
    }
}

static void normal(s_player_input *input, s_player_input_event *event,
    void *context)
{
    checkpoint_trace *trace = context;
    CHECK(player_input_event_is_current(input, event));
    ++trace->normal_count;
}

static void observe(s_player_input *input, const s_player_input_event *event,
    const s_player_input_dispatch_result *result, void *context)
{
    checkpoint_trace *trace = context;
    CHECK(player_input_event_is_current(input, event));
    CHECK(trace->count < TRACE_CAPACITY);
    trace->events[trace->count] = *event;
    trace->results[trace->count++] = *result;
}

static void dispatch_to(s_player_input *input, checkpoint_trace *trace,
    uint64_t boundary, uint64_t time, uint64_t ticks)
{
    CHECK(player_input_dispatch_begin(input, boundary, time, ticks));
    player_input_dispatch_step(input, boundary, early, normal, observe, trace);
    player_input_dispatch_end(input, early, normal, observe, trace);
    CHECK(!input->dispatching && !input->current_event && !input->dispatch_boundary);
}

static void dispatch(s_player_input *input, checkpoint_trace *trace,
    uint64_t time, uint64_t ticks)
{
    dispatch_to(input, trace, input->next_queued_sequence, time, ticks);
}

static void compare_trace(const checkpoint_trace *actual,
    const checkpoint_trace *expected)
{
    unsigned index;
    CHECK(actual->count == expected->count);
    CHECK(actual->normal_count == expected->normal_count);
    CHECK(actual->deferred_count == expected->deferred_count);
    for(index = 0; index < expected->count; ++index)
    {
        const s_player_input_dispatch_result *a = &actual->results[index];
        const s_player_input_dispatch_result *e = &expected->results[index];
        check_event(&actual->events[index], &expected->events[index]);
        CHECK(a->queued_sequence == e->queued_sequence);
        CHECK(a->cancellation_before == e->cancellation_before);
        CHECK(a->cancellation_after == e->cancellation_after);
        CHECK(a->native_cancel_sources == e->native_cancel_sources);
        CHECK(a->route_admitted == e->route_admitted);
        CHECK(a->native_admitted == e->native_admitted);
        CHECK(a->cancelled == e->cancelled);
    }
}

static const s_player_input_event *find_event(const checkpoint_trace *trace,
    e_input_event_type type, int code, uint64_t ticks)
{
    unsigned index;
    for(index = 0; index < trace->count; ++index)
        if(trace->events[index].type == type && trace->events[index].code == code
            && trace->events[index].ticks == ticks) return &trace->events[index];
    return NULL;
}

static void prepare_checkpoint(s_player_input *input)
{
    checkpoint_trace trace = {0};
    s_player_input_event event;
    unsigned index;
    uint64_t boundary = 0;
    player_input_init(input, 2);
    CHECK(player_input_set_processing(input, INPUT_PROCESS_ALL));
    input->text_active = input->mouse_relative = input->cursor_visible = 1;
    input->next_sequence = TEST_CLOCK + 10;
    input->next_queued_sequence = TEST_CLOCK + 500;
    /* A previous device cancellation belongs to the restored logical state. */
    player_input_reset_device(input, INPUT_DEVICE_CONTROLLER, 3);
    trace.consume_key = 1;
    event = event_value(INPUT_EVENT_KEY_PRESS, KEY_HELD, TEST_CLOCK + 1000);
    event.keycode = 'h';
    event.modifiers = 3;
    CHECK(player_input_enqueue(input, &event));
    event.code = KEY_CONSUMED;
    event.keycode = 'c';
    event.ticks += 1;
    CHECK(player_input_enqueue(input, &event));
    event = event_value(INPUT_EVENT_CONTROLLER_PRESS, CONTROLLER_HELD,
        TEST_CLOCK + 1002);
    event.device_index = 1;
    CHECK(player_input_enqueue(input, &event));
    event = event_value(INPUT_EVENT_MOUSE_BUTTON_PRESS, 1, TEST_CLOCK + 1003);
    event.x = 17.5; event.y = 31.25; event.inside = 1;
    CHECK(player_input_enqueue(input, &event));
    event.type = INPUT_EVENT_MOUSE_MOVE;
    event.code = 0;
    event.x = 22.5; event.y = 45.0; event.dx = 5.0; event.dy = 13.75;
    event.ticks = TEST_CLOCK + 1004;
    CHECK(player_input_enqueue(input, &event));
    event.type = INPUT_EVENT_MOUSE_WHEEL;
    event.dx = 1.0; event.dy = -2.0; event.ticks += 1;
    CHECK(player_input_enqueue(input, &event));
    dispatch(input, &trace, 10, TEST_CLOCK + 1008);
    CHECK(input->keys[KEY_HELD].down && input->keys[KEY_HELD].raw);
    CHECK(input->keys[KEY_CONSUMED].blocked && input->keys[KEY_CONSUMED].raw);
    CHECK(!input->keys[KEY_CONSUMED].down);
    CHECK(input->mouse_dx == 5.0 && input->wheel_y == -2.0);
    CHECK(player_input_set_processing(input,
        INPUT_PROCESS_ALL & ~INPUT_PROCESS_KEYBOARD_BINDINGS));
    CHECK(player_input_set_processing(input, INPUT_PROCESS_ALL));
    CHECK(input->keys[KEY_HELD].game_blocked);
    CHECK(!player_input_keyboard_allowed(input, KEY_HELD));

    event = event_value(INPUT_EVENT_TEXT_INPUT, 0, TEST_CLOCK + 1100);
    strcpy(event.text, "\xCE\xBC");
    for(index = 0; index < 60; ++index)
    {
        event.value = (int)index;
        event.ticks = TEST_CLOCK + 1100 + index;
        CHECK(player_input_enqueue(input, &event));
        if(index == 44) boundary = input->next_queued_sequence;
    }
    dispatch_to(input, &trace, boundary, 20, TEST_CLOCK + 1160);
    CHECK(input->event_head == 45 && input->event_count == 15);
    for(index = 60; index < 95; ++index)
    {
        event.value = (int)index;
        event.ticks = TEST_CLOCK + 1200 + index - 60;
        CHECK(player_input_enqueue(input, &event));
    }
    event.type = INPUT_EVENT_TEXT_EDITING;
    event.value = 1; event.length = 2;
    strcpy(event.text, "compose");
    CHECK(player_input_enqueue(input, &event));
    CHECK(input->event_count == 51 && input->event_capacity == PLAYER_INPUT_INITIAL_CAPACITY);
    CHECK(input->event_head + input->event_count > input->event_capacity);
    CHECK(input->next_sequence > UINT32_MAX && input->next_queued_sequence > UINT32_MAX);
}

static void run_after_checkpoint(s_player_input *input, checkpoint_trace *trace)
{
    s_player_input_event event;
    const s_player_input_event *hold;
    trace->append_deferred = 1;
    dispatch(input, trace, 30, TEST_CLOCK + 1400);
    CHECK(trace->deferred_count == 1 && input->event_count == 1);
    hold = find_event(trace, INPUT_EVENT_KEY_HOLD, KEY_HELD, TEST_CLOCK + 1400);
    CHECK(hold && hold->held_ticks == 400 && hold->keycode == 'h');
    CHECK(!player_input_keyboard_allowed(input, KEY_HELD));
    CHECK(input->keys[KEY_CONSUMED].blocked);
    event = event_value(INPUT_EVENT_KEY_REPEAT, KEY_HELD, TEST_CLOCK + 1405);
    event.keycode = 'h'; event.modifiers = 3;
    CHECK(player_input_enqueue(input, &event));
    queue(input, INPUT_EVENT_KEY_RELEASE, KEY_HELD, TEST_CLOCK + 1410);
    queue(input, INPUT_EVENT_KEY_RELEASE, KEY_CONSUMED, TEST_CLOCK + 1411);
    queue(input, INPUT_EVENT_KEY_PRESS, KEY_CONSUMED, TEST_CLOCK + 1412);
    event = event_value(INPUT_EVENT_CONTROLLER_RELEASE, CONTROLLER_HELD,
        TEST_CLOCK + 1420);
    event.device_index = 1;
    CHECK(player_input_enqueue(input, &event));
    event = event_value(INPUT_EVENT_MOUSE_BUTTON_RELEASE, 1, TEST_CLOCK + 1430);
    event.x = 25.0; event.y = 47.5; event.inside = 1;
    CHECK(player_input_enqueue(input, &event));
    event.type = INPUT_EVENT_MOUSE_MOVE;
    event.code = 0; event.x = 30.0; event.y = 51.0;
    event.dx = 5.0; event.dy = 3.5; event.ticks += 1;
    CHECK(player_input_enqueue(input, &event));
    event.type = INPUT_EVENT_MOUSE_WHEEL;
    event.dx = -2.0; event.dy = 4.0; event.ticks += 1;
    CHECK(player_input_enqueue(input, &event));
    event = event_value(INPUT_EVENT_CONTROLLER_PRESS, CONTROLLER_NEW,
        TEST_CLOCK + 1460);
    event.device_index = 2;
    CHECK(player_input_enqueue(input, &event));
    dispatch(input, trace, 31, TEST_CLOCK + 1500);
    CHECK(input->keys[KEY_CONSUMED].down && !input->keys[KEY_CONSUMED].blocked);
    CHECK(player_input_keyboard_allowed(input, KEY_HELD));
    CHECK(!input->controllers[1][CONTROLLER_HELD].raw);
    CHECK(input->mouse_x == 30.0 && input->mouse_dy == 3.5 && input->wheel_y == 4.0);
    dispatch(input, trace, 32, TEST_CLOCK + 1700);
    hold = find_event(trace, INPUT_EVENT_KEY_HOLD, KEY_CONSUMED, TEST_CLOCK + 1700);
    CHECK(hold && hold->held_ticks == 288);
    hold = find_event(trace, INPUT_EVENT_CONTROLLER_HOLD, CONTROLLER_NEW,
        TEST_CLOCK + 1700);
    CHECK(hold && hold->held_ticks == 240 && hold->device_index == 2);
    CHECK(!input->event_count && !input->keys[KEY_HELD].raw);
}

static void restore_and_repeat(void)
{
    s_player_input input, checkpoint, expected;
    checkpoint_trace first = {0}, repeated = {0};
    s_player_input_event *storage;
    unsigned calls;
    prepare_checkpoint(&input);
    player_input_init(&checkpoint, input.player_index);
    player_input_init(&expected, input.player_index);
    CHECK(player_input_copy(&checkpoint, &input));
    CHECK(checkpoint.events != input.events && checkpoint.event_head == 0);
    check_state(&checkpoint, &input);
    CHECK(checkpoint.events[0].value == 45 && checkpoint.events[49].value == 94);
    run_after_checkpoint(&input, &first);
    CHECK(checkpoint.event_count == 51 && checkpoint.events[0].value == 45);
    CHECK(player_input_copy(&expected, &input));
    storage = input.events;
    calls = allocation_calls;
    CHECK(player_input_copy(&input, &checkpoint));
    CHECK(input.events == storage && allocation_calls == calls);
    check_state(&input, &checkpoint);
    run_after_checkpoint(&input, &repeated);
    compare_trace(&repeated, &first);
    check_state(&input, &expected);
    player_input_free(&input);
    CHECK(checkpoint.event_count == 51 && checkpoint.events[50].length == 2);
    CHECK(strcmp(checkpoint.events[50].text, "compose") == 0);
    player_input_free(&checkpoint);
    player_input_free(&expected);
    CHECK(live_allocations == 0);
}

static void allocation_and_capacity(void)
{
    s_player_input source, destination, smaller, empty;
    s_player_input before_source, before_destination;
    s_player_input_event first_source, first_destination;
    s_player_input_event *storage;
    unsigned index, calls;
    size_t capacity;
    player_input_init(&source, 0);
    player_input_init(&destination, 0);
    player_input_init(&smaller, 0);
    player_input_init(&empty, 0);
    queue(&destination, INPUT_EVENT_KEY_PRESS, 5, 20);
    queue(&smaller, INPUT_EVENT_KEY_PRESS, 6, 30);
    for(index = 0; index <= PLAYER_INPUT_INITIAL_CAPACITY; ++index)
        queue(&source, INPUT_EVENT_KEY_PRESS, 7, 40 + index);
    before_source = source;
    before_destination = destination;
    first_source = source.events[0];
    first_destination = destination.events[0];
    calls = allocation_calls;
    allocation_failure = 1;
    CHECK(!player_input_copy(&destination, &source));
    CHECK(allocation_calls == calls + 1);
    CHECK(memcmp(&source, &before_source, sizeof(source)) == 0);
    CHECK(memcmp(&destination, &before_destination, sizeof(destination)) == 0);
    check_event(&source.events[0], &first_source);
    check_event(&destination.events[0], &first_destination);
    calls = allocation_calls;
    CHECK(!player_input_copy(&empty, &source));
    CHECK(allocation_calls == calls + 1 && !empty.events && !empty.event_count);
    storage = destination.events;
    capacity = destination.event_capacity;
    calls = allocation_calls;
    CHECK(player_input_copy(&destination, &smaller));
    CHECK(destination.events == storage && destination.event_capacity == capacity);
    CHECK(allocation_calls == calls);
    check_state(&destination, &smaller);
    before_destination = destination;
    CHECK(player_input_copy(&destination, &destination));
    CHECK(memcmp(&destination, &before_destination, sizeof(destination)) == 0);
    CHECK(allocation_calls == calls);
    allocation_failure = 0;
    CHECK(player_input_copy(&destination, &source));
    CHECK(destination.events != source.events && destination.event_capacity >= source.event_count);
    check_state(&destination, &source);
    storage = destination.events;
    capacity = destination.event_capacity;
    calls = allocation_calls;
    allocation_failure = 1;
    CHECK(player_input_copy(&destination, &empty));
    CHECK(destination.events == storage && destination.event_capacity == capacity);
    CHECK(allocation_calls == calls && !destination.event_count && !destination.event_head);
    check_state(&destination, &empty);
    allocation_failure = 0;
    player_input_free(&source);
    player_input_free(&destination);
    player_input_free(&smaller);
    player_input_free(&empty);
    CHECK(live_allocations == 0);
}

static void invalid_owners(void)
{
    s_player_input source, destination, original, alias;
    s_player_input_event borrowed = {0};
    player_input_init(&source, 1);
    player_input_init(&destination, 1);
    queue(&source, INPUT_EVENT_KEY_PRESS, 10, 100);
    queue(&destination, INPUT_EVENT_KEY_PRESS, 11, 101);
    CHECK(!player_input_copy(NULL, &source));
    CHECK(!player_input_copy(&destination, NULL));
    original = source;
#define REJECT_SOURCE(change) do { source = original; change; \
    reject_copy(&destination, &source); } while(0)
    REJECT_SOURCE(source.initialized = 0);
    REJECT_SOURCE(source.initialized = 2);
    REJECT_SOURCE(source.dispatching = 1);
    REJECT_SOURCE(source.current_event = &borrowed);
    REJECT_SOURCE(source.dispatch_boundary = 1);
    REJECT_SOURCE(source.player_index = 2);
    REJECT_SOURCE(source.event_count = source.event_capacity + 1);
    REJECT_SOURCE(source.event_head = source.event_capacity);
    REJECT_SOURCE(source.event_capacity = SIZE_MAX / sizeof(*source.events) + 1);
    REJECT_SOURCE(source.events = NULL);
    REJECT_SOURCE(source.event_capacity = source.event_count = 0);
    REJECT_SOURCE(source.event_count = 0; source.event_head = 1);
#undef REJECT_SOURCE
    source = original;
    alias = source;
    reject_copy(&alias, &source);
    original = destination;
#define REJECT_DESTINATION(change) do { destination = original; change; \
    reject_copy(&destination, &source); } while(0)
    REJECT_DESTINATION(destination.initialized = 0);
    REJECT_DESTINATION(destination.dispatching = 1);
    REJECT_DESTINATION(destination.current_event = &borrowed);
    REJECT_DESTINATION(destination.dispatch_boundary = 1);
    REJECT_DESTINATION(destination.event_count = destination.event_capacity + 1);
    REJECT_DESTINATION(destination.event_head = destination.event_capacity);
    REJECT_DESTINATION(destination.events = NULL);
#undef REJECT_DESTINATION
    destination = original;
    CHECK(source.events[0].code == 10 && destination.events[0].code == 11);
    player_input_free(&source);
    player_input_free(&destination);
    CHECK(live_allocations == 0);
}

static void active_dispatch_and_lifetimes(void)
{
    s_player_input input, checkpoint;
    checkpoint_trace trace = {0};
    uint64_t boundary;
    player_input_init(&input, 0);
    player_input_init(&checkpoint, 0);
    CHECK(player_input_set_processing(&input, INPUT_PROCESS_ALL));
    queue(&input, INPUT_EVENT_KEY_PRESS, KEY_HELD, 100);
    CHECK(player_input_copy(&checkpoint, &input));
    trace.guard_checkpoint = &checkpoint;
    boundary = input.next_queued_sequence;
    CHECK(player_input_dispatch_begin(&input, boundary, 1, 100));
    reject_copy(&checkpoint, &input);
    reject_copy(&input, &checkpoint);
    CHECK(player_input_dispatch_step(&input, boundary, early, normal, observe, &trace) == 1);
    CHECK(trace.guard_count == 1 && !input.current_event);
    reject_copy(&checkpoint, &input);
    player_input_dispatch_end(&input, early, normal, observe, &trace);
    CHECK(player_input_copy(&input, &checkpoint));
    player_input_free(&checkpoint);
    trace.guard_checkpoint = NULL;
    dispatch(&input, &trace, 2, 100);
    CHECK(trace.normal_count == 2 && input.keys[KEY_HELD].down);
    player_input_free(&input);
    CHECK(live_allocations == 0);
}

int main(void)
{
    restore_and_repeat();
    allocation_and_capacity();
    invalid_owners();
    active_dispatch_and_lifetimes();
    printf("Player input checkpoints passed: %u checks.\n", checks);
    return 0;
}
