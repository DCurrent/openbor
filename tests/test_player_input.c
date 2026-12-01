/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-30
 * Verify input ordering and admission independently of SDL and scripts. The
 * fixtures exercise the production queue, state transitions, and callbacks.
 */
#include "player_input.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { KEY_ENTER = 40, KEY_BACKSPACE = 42, KEY_TEST = 6, TOGGLE_BUTTON = 7 };
enum { RECORD, CONSUME_KEY, TOGGLE_CONTROLLER, STOP_TEXT, RESET_AND_APPEND,
    APPEND_BATCH };

static unsigned checks;
#define CHECK(condition) do { ++checks; assert(condition); } while(0)

typedef struct fixture
{
    int mode;
    unsigned early_count, normal_count;
    s_player_input_event normal[2048];
    uint64_t last_early_sequence;
    uint64_t last_early_hold;
} fixture;

static s_player_input_event make_event(e_input_event_type type, int code,
    uint64_t ticks)
{
    s_player_input_event event;
    memset(&event, 0, sizeof(event));
    event.type = type;
    event.code = code;
    event.ticks = ticks;
    return event;
}

static void enqueue(s_player_input *input, e_input_event_type type, int code,
    uint64_t ticks)
{
    s_player_input_event event = make_event(type, code, ticks);
    CHECK(player_input_enqueue(input, &event));
}

static void early_hook(s_player_input *input, s_player_input_event *event,
    void *context)
{
    fixture *test = context;
    CHECK(player_input_event_is_current(input, event));
    CHECK(event->sequence > test->last_early_sequence);
    test->last_early_sequence = event->sequence;
    test->last_early_hold = event->held_ticks;
    ++test->early_count;
    if(test->mode == CONSUME_KEY && event->type == INPUT_EVENT_KEY_PRESS)
        event->handled = 1;
    if(test->mode == TOGGLE_CONTROLLER
        && event->type == INPUT_EVENT_CONTROLLER_PRESS
        && event->code == TOGGLE_BUTTON)
    {
        CHECK(player_input_get_controller_state(input, 0, TOGGLE_BUTTON,
            INPUT_STATE_HELD, 1));
        CHECK(player_input_set_processing(input,
            input->processing ^ INPUT_PROCESS_CONTROLLER));
        event->handled = 1;
    }
    if(test->mode == STOP_TEXT && event->type == INPUT_EVENT_KEY_PRESS
        && event->code == KEY_ENTER)
        input->text_active = 0;
    if(test->mode == RESET_AND_APPEND && event->type == INPUT_EVENT_KEY_PRESS)
    {
        s_player_input_event deferred = make_event(INPUT_EVENT_TEXT_INPUT, 0, 102);
        test->mode = RECORD;
        player_input_reset_device(input, INPUT_DEVICE_KEYBOARD, -1);
        CHECK(player_input_event_is_current(input, event));
        strcpy(deferred.text, "later");
        CHECK(player_input_enqueue(input, &deferred));
    }
    if(test->mode == APPEND_BATCH)
    {
        int i;
        s_player_input_event deferred = make_event(INPUT_EVENT_TEXT_INPUT, 0, 102);
        test->mode = RECORD;
        strcpy(deferred.text, "queued");
        for(i = 0; i < 80; ++i)
        {
            deferred.value = 1000 + i;
            CHECK(player_input_enqueue(input, &deferred));
        }
    }
}

static void normal_hook(s_player_input *input, s_player_input_event *event,
    void *context)
{
    fixture *test = context;
    CHECK(player_input_event_is_current(input, event));
    CHECK(test->normal_count < sizeof(test->normal) / sizeof(*test->normal));
    test->normal[test->normal_count++] = *event;
}

static void dispatch(s_player_input *input, fixture *test, uint64_t time,
    uint64_t ticks)
{
    player_input_dispatch(input, time, ticks, early_hook, normal_hook, test);
    CHECK(input->current_event == NULL);
    CHECK(!input->dispatching);
}

static void keyboard_edges(void)
{
    s_player_input input;
    fixture test = {0};
    player_input_init(&input, 2);
    CHECK(input.player_index == 2 && input.processing == INPUT_PROCESS_DEFAULT);
    CHECK(player_input_keyboard_allowed(&input, KEY_TEST));
    CHECK(player_input_set_processing(&input, INPUT_PROCESS_ALL));
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 100);
    enqueue(&input, INPUT_EVENT_KEY_RELEASE, KEY_TEST, 101);
    dispatch(&input, &test, 10, 110);
    CHECK(test.normal_count == 2 && test.early_count == 2);
    CHECK(test.normal[0].type == INPUT_EVENT_KEY_PRESS);
    CHECK(test.normal[1].type == INPUT_EVENT_KEY_RELEASE);
    CHECK(test.normal[0].time == 10 && test.normal[1].ticks == 101);
    CHECK(player_input_get_key_state(&input, KEY_TEST, INPUT_STATE_PRESSED, 0));
    CHECK(player_input_get_key_state(&input, KEY_TEST, INPUT_STATE_RELEASED, 0));
    CHECK(!player_input_get_key_state(&input, KEY_TEST, INPUT_STATE_HELD, 0));
    CHECK(player_input_get_key_state(&input, KEY_TEST, INPUT_STATE_PRESSED, 1));
    CHECK(player_input_get_key_state(&input, KEY_TEST, INPUT_STATE_RELEASED, 1));
    dispatch(&input, &test, 11, 120);
    CHECK(!player_input_get_key_state(&input, KEY_TEST, INPUT_STATE_PRESSED, 0));
    CHECK(!player_input_get_key_state(&input, KEY_TEST, INPUT_STATE_RELEASED, 1));
    CHECK(!player_input_event_is_current(&input, &test.normal[0]));
    player_input_free(&input);
}

static void held_and_repeat(void)
{
    s_player_input input;
    fixture test = {0};
    s_player_input_event event;
    player_input_init(&input, 0);
    CHECK(player_input_set_processing(&input, INPUT_PROCESS_ALL));
    event = make_event(INPUT_EVENT_KEY_PRESS, KEY_TEST, 100);
    event.modifiers = 3;
    CHECK(player_input_enqueue(&input, &event));
    dispatch(&input, &test, 20, 100);
    CHECK(test.normal_count == 1);
    dispatch(&input, &test, 21, 150);
    CHECK(test.normal_count == 2 && test.normal[1].type == INPUT_EVENT_KEY_HOLD);
    CHECK(test.normal[1].held_ticks == 50 && test.normal[1].time == 21);
    event = make_event(INPUT_EVENT_KEY_REPEAT, KEY_TEST, 175);
    event.modifiers = 3;
    CHECK(player_input_enqueue(&input, &event));
    dispatch(&input, &test, 22, 180);
    CHECK(test.normal[2].type == INPUT_EVENT_KEY_REPEAT);
    CHECK(test.normal[3].type == INPUT_EVENT_KEY_HOLD);
    CHECK(!player_input_get_key_state(&input, KEY_TEST, INPUT_STATE_PRESSED, 1));
    CHECK(test.normal[3].modifiers == 3);
    player_input_free(&input);
}

static void keyboard_admission(void)
{
    s_player_input input;
    fixture test = {0};
    player_input_init(&input, 0);
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 100);
    dispatch(&input, &test, 1, 100);
    CHECK(test.normal_count == 0 && test.early_count == 1);
    CHECK(input.keys[KEY_TEST].raw && !input.keys[KEY_TEST].down);
    CHECK(player_input_keyboard_allowed(&input, KEY_TEST));

    CHECK(player_input_set_processing(&input, INPUT_PROCESS_KEYBOARD_EVENTS));
    CHECK(!player_input_keyboard_allowed(&input, KEY_TEST));
    dispatch(&input, &test, 2, 110);
    CHECK(test.normal_count == 0); /* Enabling does not invent a key press. */
    enqueue(&input, INPUT_EVENT_KEY_RELEASE, KEY_TEST, 120);
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 121);
    dispatch(&input, &test, 3, 125);
    CHECK(test.normal_count == 1 && input.keys[KEY_TEST].down);
    CHECK(!player_input_keyboard_allowed(&input, KEY_TEST));

    CHECK(player_input_set_processing(&input, INPUT_PROCESS_ALL));
    CHECK(!player_input_keyboard_allowed(&input, KEY_TEST));
    dispatch(&input, &test, 4, 130);
    CHECK(test.normal[test.normal_count - 1].type == INPUT_EVENT_KEY_HOLD);
    enqueue(&input, INPUT_EVENT_KEY_RELEASE, KEY_TEST, 140);
    dispatch(&input, &test, 5, 140);
    CHECK(player_input_keyboard_allowed(&input, KEY_TEST));

    test.mode = CONSUME_KEY;
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 150);
    dispatch(&input, &test, 6, 150);
    CHECK(input.keys[KEY_TEST].raw && input.keys[KEY_TEST].blocked);
    CHECK(!input.keys[KEY_TEST].down && !player_input_keyboard_allowed(&input, KEY_TEST));
    test.mode = RECORD;
    enqueue(&input, INPUT_EVENT_KEY_RELEASE, KEY_TEST, 160);
    dispatch(&input, &test, 7, 160);
    CHECK(!input.keys[KEY_TEST].blocked && player_input_keyboard_allowed(&input, KEY_TEST));
    CHECK(!input.keys[KEY_TEST].released);
    player_input_free(&input);
}

static void controller_toggle(void)
{
    s_player_input input;
    fixture test = {0};
    player_input_init(&input, 0);
    test.mode = TOGGLE_CONTROLLER;
    enqueue(&input, INPUT_EVENT_CONTROLLER_PRESS, TOGGLE_BUTTON, 100);
    dispatch(&input, &test, 1, 100);
    CHECK(!(input.processing & INPUT_PROCESS_CONTROLLER));
    CHECK(!test.normal_count && !player_input_controller_allowed(&input, 0));
    enqueue(&input, INPUT_EVENT_CONTROLLER_RELEASE, TOGGLE_BUTTON, 101);
    enqueue(&input, INPUT_EVENT_CONTROLLER_PRESS, TOGGLE_BUTTON, 102);
    dispatch(&input, &test, 2, 110);
    CHECK(input.processing & INPUT_PROCESS_CONTROLLER);
    CHECK(!test.normal_count);
    CHECK(!(player_input_controller_allowed(&input, 0)
        & (UINT64_C(1) << TOGGLE_BUTTON)));
    enqueue(&input, INPUT_EVENT_CONTROLLER_RELEASE, TOGGLE_BUTTON, 111);
    enqueue(&input, INPUT_EVENT_CONTROLLER_PRESS, 8, 112);
    dispatch(&input, &test, 3, 120);
    CHECK(test.normal_count == 1 && test.normal[0].code == 8);
    CHECK(player_input_controller_allowed(&input, 0) == UINT64_MAX);

    CHECK(player_input_set_processing(&input,
        input.processing & ~INPUT_PROCESS_CONTROLLER));
    CHECK(!input.controllers[0][8].down && !input.controllers[0][8].released);
    CHECK(input.controllers[0][8].raw && input.reset_game);
    CHECK(player_input_set_processing(&input,
        input.processing | INPUT_PROCESS_CONTROLLER));
    dispatch(&input, &test, 4, 130);
    CHECK(test.normal_count == 1);
    CHECK(!(player_input_controller_allowed(&input, 0) & (UINT64_C(1) << 8)));
    player_input_free(&input);
}

static void text_order_and_storage(void)
{
    s_player_input input;
    fixture test = {0};
    s_player_input_event event;
    unsigned i;
    size_t capacity;
    player_input_init(&input, 0);
    CHECK(player_input_set_processing(&input, INPUT_PROCESS_KEYBOARD_EVENTS));
    input.text_active = 1;
    event = make_event(INPUT_EVENT_TEXT_INPUT, 0, 100);
    strcpy(event.text, "H");
    CHECK(player_input_enqueue(&input, &event));
    strcpy(event.text, "mutated");
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_BACKSPACE, 101);
    enqueue(&input, INPUT_EVENT_KEY_RELEASE, KEY_BACKSPACE, 102);
    strcpy(event.text, "i");
    CHECK(player_input_enqueue(&input, &event));
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_ENTER, 104);
    dispatch(&input, &test, 1, 110);
    CHECK(test.normal_count == 5);
    CHECK(strcmp(test.normal[0].text, "H") == 0);
    CHECK(test.normal[1].code == KEY_BACKSPACE && test.normal[3].text[0] == 'i');
    CHECK(test.normal[4].code == KEY_ENTER);
    player_input_reset(&input);

    strcpy(event.text, "\xF0\x9F\x92\xA5");
    for(i = 0; i < 600; ++i)
    {
        event.value = (int)i;
        CHECK(player_input_enqueue(&input, &event));
    }
    capacity = input.event_capacity;
    CHECK(capacity >= 600);
    dispatch(&input, &test, 2, 200);
    for(i = 0; i < 600; ++i)
    {
        CHECK(test.normal[i + 5].value == (int)i);
        CHECK(strcmp(test.normal[i + 5].text, "\xF0\x9F\x92\xA5") == 0);
    }
    CHECK(input.event_count == 0 && input.event_capacity == capacity);
    memset(event.text, 'x', sizeof(event.text));
    CHECK(!player_input_enqueue(&input, &event));
    strcpy(event.text, "\xC0\xAF");
    CHECK(!player_input_enqueue(&input, &event));
    strcpy(event.text, "\xE2\x82");
    CHECK(!player_input_enqueue(&input, &event));
    strcpy(event.text, "\xED\xA0\x80");
    CHECK(!player_input_enqueue(&input, &event));
    player_input_free(&input);
}

static void callback_changes(void)
{
    s_player_input input;
    fixture test = {0};
    s_player_input_event event;
    player_input_init(&input, 0);
    CHECK(player_input_set_processing(&input, INPUT_PROCESS_ALL));
    input.text_active = 1;
    test.mode = STOP_TEXT;
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_ENTER, 100);
    event = make_event(INPUT_EVENT_TEXT_INPUT, 0, 101);
    strcpy(event.text, "stale text");
    CHECK(player_input_enqueue(&input, &event));
    dispatch(&input, &test, 1, 110);
    CHECK(test.normal_count == 1 && test.early_count == 2);

    player_input_reset(&input);
    input.text_active = 1;
    test.mode = RESET_AND_APPEND;
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 100);
    enqueue(&input, INPUT_EVENT_KEY_RELEASE, KEY_TEST, 101);
    enqueue(&input, INPUT_EVENT_CONTROLLER_PRESS, 3, 101);
    dispatch(&input, &test, 2, 110);
    CHECK(test.normal_count == 2);
    CHECK(test.normal[1].type == INPUT_EVENT_CONTROLLER_PRESS);
    CHECK(input.event_count == 1); /* Filtered originals cannot admit appended text. */
    dispatch(&input, &test, 3, 120);
    CHECK(strcmp(test.normal[2].text, "later") == 0);
    CHECK(test.normal[3].type == INPUT_EVENT_CONTROLLER_HOLD);
    player_input_free(&input);
}

static void mouse_and_reset(void)
{
    s_player_input input;
    fixture test = {0};
    s_player_input_event event;
    size_t capacity;
    player_input_init(&input, 0);
    CHECK(player_input_set_processing(&input, INPUT_PROCESS_ALL));
    input.text_active = 1;
    input.cursor_visible = 1;
    event = make_event(INPUT_EVENT_MOUSE_BUTTON_PRESS, 1, 100);
    event.x = 20.25; event.y = 30.5; event.inside = 1;
    CHECK(player_input_enqueue(&input, &event));
    event = make_event(INPUT_EVENT_MOUSE_MOVE, 0, 101);
    event.x = 90; event.y = 80; event.dx = 69.75; event.dy = 49.5;
    CHECK(player_input_enqueue(&input, &event));
    dispatch(&input, &test, 1, 110);
    CHECK(test.normal[0].x == 20.25 && input.mouse_x == 90);
    CHECK(input.mouse_dx == 69.75 && input.raw_mouse_y == 80);
    CHECK(player_input_get_mouse_state(&input, 1, INPUT_STATE_HELD, 0));
    CHECK(player_input_set_processing(&input,
        input.processing & ~INPUT_PROCESS_MOUSE));
    dispatch(&input, &test, 2, 120);
    CHECK(test.normal_count == 2 && input.mouse_dx == 0);
    CHECK(input.mouse_buttons[1].raw && !input.mouse_buttons[1].down);

    enqueue(&input, INPUT_EVENT_CONTROLLER_PRESS, 4, 125);
    event = make_event(INPUT_EVENT_RESET, 0, 126);
    event.device = INPUT_DEVICE_MOUSE;
    event.device_index = -1;
    CHECK(player_input_enqueue(&input, &event));
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 127);
    dispatch(&input, &test, 3, 130);
    CHECK(input.controllers[0][4].raw && input.keys[KEY_TEST].raw);
    CHECK(!input.mouse_buttons[1].raw);
    CHECK(test.normal_count == 4); /* Later input survives a reset control record. */
    capacity = input.event_capacity;
    player_input_reset(&input);
    CHECK(input.event_capacity == capacity && !input.event_count);
    CHECK(input.text_active && input.cursor_visible);
    CHECK(input.processing == (INPUT_PROCESS_ALL & ~INPUT_PROCESS_MOUSE));
    CHECK(!input.controllers[0][4].raw && !input.keys[KEY_TEST].raw);
    CHECK(input.reset_game);
    player_input_free(&input);
}

static void wrapped_growth(void)
{
    s_player_input input;
    fixture test = {0};
    s_player_input_event event = make_event(INPUT_EVENT_TEXT_INPUT, 0, 100);
    int i;
    player_input_init(&input, 0);
    CHECK(player_input_set_processing(&input, INPUT_PROCESS_KEYBOARD_EVENTS));
    input.text_active = 1;
    strcpy(event.text, "original");
    for(i = 0; i < 70; ++i)
    {
        event.value = i;
        CHECK(player_input_enqueue(&input, &event));
    }
    test.mode = APPEND_BATCH;
    dispatch(&input, &test, 1, 100);
    CHECK(test.normal_count == 70 && input.event_count == 80);
    CHECK(input.event_head != 0);
    for(i = 0; i < 200; ++i)
    {
        event.value = 2000 + i;
        CHECK(player_input_enqueue(&input, &event));
    }
    dispatch(&input, &test, 2, 110);
    CHECK(test.normal_count == 350 && input.event_count == 0);
    for(i = 0; i < 70; ++i) CHECK(test.normal[i].value == i);
    for(i = 0; i < 80; ++i) CHECK(test.normal[i + 70].value == 1000 + i);
    for(i = 0; i < 200; ++i) CHECK(test.normal[i + 150].value == 2000 + i);
    player_input_free(&input);
}

static void unobserved_release_duration(void)
{
    s_player_input input;
    fixture test = {0};
    player_input_init(&input, 0);
    CHECK(player_input_set_processing(&input, INPUT_PROCESS_ALL));
    enqueue(&input, INPUT_EVENT_KEY_RELEASE, KEY_TEST, 100000);
    dispatch(&input, &test, 1000, 100000);
    CHECK(test.last_early_hold == 0 && test.normal_count == 0);
    enqueue(&input, INPUT_EVENT_KEY_REPEAT, KEY_TEST, 100100);
    dispatch(&input, &test, 1001, 100100);
    CHECK(test.last_early_hold == 0 && test.normal_count == 0);
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 100200);
    dispatch(&input, &test, 1002, 100200);
    player_input_reset_device(&input, INPUT_DEVICE_KEYBOARD, -1);
    enqueue(&input, INPUT_EVENT_KEY_RELEASE, KEY_TEST, 100300);
    dispatch(&input, &test, 1003, 100300);
    CHECK(test.last_early_hold == 0 && test.normal_count == 1);
    player_input_free(&input);
}

static void native_source_cancellation(void)
{
    s_player_input input;
    fixture test = {0};
    uint32_t controllers = 0;
    int slot;
    player_input_init(&input, 0);
    for(slot = 0; slot < PLAYER_INPUT_CONTROLLER_COUNT; ++slot)
        controllers |= INPUT_NATIVE_SOURCE_CONTROLLER(slot);
    CHECK(input.native_cancel_sources == 0);
    CHECK(player_input_set_processing(&input, INPUT_PROCESS_ALL));
    CHECK(input.native_cancel_sources == 0); /* Event-only routes cannot cancel native input. */
    CHECK(player_input_set_processing(&input,
        input.processing & ~INPUT_PROCESS_KEYBOARD_BINDINGS));
    CHECK(input.native_cancel_sources == INPUT_NATIVE_SOURCE_KEYBOARD);
    dispatch(&input, &test, 1, 100);
    CHECK(input.native_cancel_sources == INPUT_NATIVE_SOURCE_KEYBOARD);
    CHECK(player_input_set_processing(&input,
        input.processing & ~INPUT_PROCESS_CONTROLLER));
    CHECK(input.native_cancel_sources == (INPUT_NATIVE_SOURCE_KEYBOARD | controllers));

    input.native_cancel_sources = 0; /* Simulate the native mapper draining notifications. */
    player_input_reset_device(&input, INPUT_DEVICE_MOUSE, -1);
    CHECK(input.native_cancel_sources == 0);
    player_input_reset_device(&input, INPUT_DEVICE_CONTROLLER, 2);
    CHECK(input.native_cancel_sources == INPUT_NATIVE_SOURCE_CONTROLLER(2));
    input.native_cancel_sources = 0;
    player_input_reset_device(&input, INPUT_DEVICE_CONTROLLER, -1);
    CHECK(input.native_cancel_sources == controllers);
    input.native_cancel_sources = 0;
    player_input_reset_device(&input, INPUT_DEVICE_KEYBOARD, -1);
    CHECK(input.native_cancel_sources == INPUT_NATIVE_SOURCE_KEYBOARD);
    input.native_cancel_sources = 0;
    player_input_reset(&input);
    CHECK(input.native_cancel_sources == INPUT_NATIVE_SOURCE_ALL);
    input.native_cancel_sources = 0;
    CHECK(player_input_set_processing(&input, input.processing & ~INPUT_PROCESS_GAME));
    CHECK(input.native_cancel_sources == INPUT_NATIVE_SOURCE_ALL);
    player_input_free(&input);

    player_input_init(&input, 0);
    CHECK(player_input_set_processing(&input, INPUT_PROCESS_ALL));
    test.mode = CONSUME_KEY;
    test.last_early_sequence = 0;
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 100);
    dispatch(&input, &test, 2, 100);
    CHECK(input.reset_game && input.keys[KEY_TEST].blocked);
    CHECK(input.native_cancel_sources == 0); /* Consumption is a single-button backend decision. */
    player_input_free(&input);
}

/* Damon V. Caskey - 2026-11-30
 * Segmented delivery lets the backend follow physical observation boundaries
 * without repeating transient resets or HOLD callbacks. Results describe the
 * final native gate, independently of ordinary creator-event admission. */
enum { SEGMENT_RECORD, SEGMENT_APPEND, SEGMENT_RESET_NORMAL,
    SEGMENT_CONSUME_EARLY, SEGMENT_CONSUME_NORMAL,
    SEGMENT_FREE_NORMAL, SEGMENT_REINIT_NORMAL,
    SEGMENT_FREE_EARLY, SEGMENT_REINIT_EARLY };

typedef struct segmented_fixture
{
    int mode;
    unsigned early_count, normal_count, observed_count;
    int check_nested;
    s_player_input_event observed[32];
    s_player_input_dispatch_result results[32];
} segmented_fixture;

static void segmented_early(s_player_input *input, s_player_input_event *event,
    void *context)
{
    segmented_fixture *test = context;
    ++test->early_count;
    CHECK(player_input_event_is_current(input, event));
    if(test->mode == SEGMENT_APPEND)
    {
        s_player_input_event deferred = make_event(INPUT_EVENT_KEY_PRESS, KEY_TEST + 1, 130);
        test->mode = SEGMENT_RECORD;
        CHECK(player_input_enqueue(input, &deferred));
        /* The observer's original queue identity must survive creator work. */
        event->queued_sequence = UINT64_MAX;
    }
    else if(test->mode == SEGMENT_CONSUME_EARLY)
    {
        test->mode = SEGMENT_RECORD;
        event->handled = 1;
    }
    else if(test->mode == SEGMENT_FREE_EARLY || test->mode == SEGMENT_REINIT_EARLY)
    {
        int reinitialize = test->mode == SEGMENT_REINIT_EARLY;
        test->mode = SEGMENT_RECORD;
        player_input_free(input);
        if(reinitialize) player_input_init(input, 3);
    }
}

static void segmented_normal(s_player_input *input, s_player_input_event *event,
    void *context)
{
    segmented_fixture *test = context;
    ++test->normal_count;
    CHECK(player_input_event_is_current(input, event));
    if(test->mode == SEGMENT_RESET_NORMAL)
    {
        test->mode = SEGMENT_RECORD;
        player_input_reset_device(input, event->device, event->device_index);
    }
    else if(test->mode == SEGMENT_CONSUME_NORMAL)
    {
        test->mode = SEGMENT_RECORD;
        event->handled = 1;
    }
    else if(test->mode == SEGMENT_FREE_NORMAL || test->mode == SEGMENT_REINIT_NORMAL)
    {
        int reinitialize = test->mode == SEGMENT_REINIT_NORMAL;
        test->mode = SEGMENT_RECORD;
        player_input_free(input);
        if(reinitialize) player_input_init(input, 3);
    }
}

static void segmented_observer(s_player_input *input,
    const s_player_input_event *event,
    const s_player_input_dispatch_result *result, void *context)
{
    segmented_fixture *test = context;
    CHECK(player_input_event_is_current(input, event)
        || (result->cancelled && !input->dispatching && !input->current_event));
    CHECK(test->observed_count < sizeof(test->observed) / sizeof(*test->observed));
    test->observed[test->observed_count] = *event;
    test->results[test->observed_count++] = *result;
    if(test->check_nested)
    {
        test->check_nested = 0;
        CHECK(!player_input_dispatch_begin(input, UINT64_MAX, 900, 900));
        CHECK(!player_input_dispatch_step(input, UINT64_MAX,
            segmented_early, segmented_normal, segmented_observer, context));
        player_input_dispatch_end(input, segmented_early, segmented_normal,
            segmented_observer, context);
        CHECK(input->dispatching && player_input_event_is_current(input, event));
    }
}

static size_t segmented_step(s_player_input *input, uint64_t boundary,
    segmented_fixture *test)
{
    return player_input_dispatch_step(input, boundary, segmented_early,
        segmented_normal, segmented_observer, test);
}

static void segmented_end(s_player_input *input, segmented_fixture *test)
{
    player_input_dispatch_end(input, segmented_early, segmented_normal,
        segmented_observer, test);
    CHECK(!input->dispatching && !input->current_event && !input->dispatch_boundary);
}

static void segmented_transients(void)
{
    s_player_input input;
    segmented_fixture test = {0};
    s_player_input_event event;
    player_input_init(&input, 0);
    CHECK(player_input_set_processing(&input, INPUT_PROCESS_ALL));
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 100);
    event = make_event(INPUT_EVENT_MOUSE_MOVE, 0, 101);
    event.dx = 3; event.dy = 4;
    CHECK(player_input_enqueue(&input, &event));
    event = make_event(INPUT_EVENT_MOUSE_WHEEL, 0, 102);
    event.dx = 2; event.dy = -1;
    CHECK(player_input_enqueue(&input, &event));
    enqueue(&input, INPUT_EVENT_KEY_RELEASE, KEY_TEST, 103);
    CHECK(player_input_dispatch_begin(&input, input.next_queued_sequence, 7, 110));
    CHECK(!player_input_dispatch_begin(&input, input.next_queued_sequence, 8, 120));
    test.check_nested = 1;
    CHECK(segmented_step(&input, 2, &test) == 1);
    CHECK(input.keys[KEY_TEST].pressed && input.keys[KEY_TEST].raw_pressed);
    CHECK(test.results[0].native_admitted && test.results[0].route_admitted);
    CHECK(test.results[0].queued_sequence == 1);
    CHECK(segmented_step(&input, 3, &test) == 1);
    CHECK(input.mouse_dx == 3 && input.mouse_dy == 4 && input.keys[KEY_TEST].pressed);
    CHECK(segmented_step(&input, 4, &test) == 1);
    CHECK(input.mouse_dx == 3 && input.wheel_x == 2 && input.wheel_y == -1);
    CHECK(!segmented_step(&input, 4, &test));
    CHECK(test.observed_count == 3);
    CHECK(segmented_step(&input, UINT64_MAX, &test) == 1);
    CHECK(input.keys[KEY_TEST].pressed && input.keys[KEY_TEST].released && !input.keys[KEY_TEST].down);
    CHECK(test.results[3].native_admitted && test.results[3].route_admitted);
    segmented_end(&input, &test);
    CHECK(test.observed_count == 4 && test.normal_count == 4);
    segmented_end(&input, &test);
    CHECK(test.observed_count == 4);
    CHECK(player_input_dispatch_begin(&input, UINT64_MAX, 8, 120));
    CHECK(!input.keys[KEY_TEST].pressed && !input.keys[KEY_TEST].released);
    CHECK(!input.mouse_dx && !input.wheel_x && !input.wheel_y);
    segmented_end(&input, &test);
    player_input_free(&input);
}

static void segmented_cutoff_and_holds(void)
{
    s_player_input input;
    segmented_fixture test = {0};
    uint64_t captured;
    player_input_init(&input, 0);
    CHECK(player_input_set_processing(&input, INPUT_PROCESS_ALL));
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 100);
    enqueue(&input, INPUT_EVENT_MOUSE_MOVE, 0, 101);
    captured = input.next_queued_sequence;
    CHECK(player_input_dispatch_begin(&input, UINT64_MAX, 1, 110));
    CHECK(input.dispatch_boundary == captured);
    test.mode = SEGMENT_APPEND;
    CHECK(segmented_step(&input, UINT64_MAX, &test) == 2);
    CHECK(test.observed_count == 2 && test.results[0].queued_sequence == 1);
    CHECK(test.observed[0].queued_sequence == UINT64_MAX);
    CHECK(!segmented_step(&input, UINT64_MAX, &test));
    CHECK(input.event_count == 1 && !input.keys[KEY_TEST + 1].raw);
    segmented_end(&input, &test);
    CHECK(test.observed_count == 2);
    CHECK(player_input_dispatch_begin(&input, input.next_queued_sequence, 2, 140));
    CHECK(segmented_step(&input, UINT64_MAX, &test) == 1);
    CHECK(test.results[2].queued_sequence == captured);
    CHECK(test.observed_count == 3);
    segmented_end(&input, &test);
    CHECK(test.observed_count == 4 && test.observed[3].type == INPUT_EVENT_KEY_HOLD);
    CHECK(!test.results[3].queued_sequence && test.results[3].native_admitted);
    segmented_end(&input, &test);
    CHECK(test.observed_count == 4);
    CHECK(player_input_dispatch_begin(&input, input.next_queued_sequence, 3, 150));
    CHECK(!segmented_step(&input, UINT64_MAX, &test));
    CHECK(!segmented_step(&input, UINT64_MAX, &test));
    segmented_end(&input, &test);
    CHECK(test.observed_count == 6); /* Exactly one HOLD per held key. */
    player_input_free(&input);
}

static void segmented_normal_reset(void)
{
    s_player_input input;
    segmented_fixture test = {0};
    s_player_input_event event;
    player_input_init(&input, 0);
    CHECK(player_input_set_processing(&input, INPUT_PROCESS_ALL));
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 100);
    enqueue(&input, INPUT_EVENT_KEY_RELEASE, KEY_TEST, 101);
    enqueue(&input, INPUT_EVENT_MOUSE_MOVE, 0, 102);
    enqueue(&input, INPUT_EVENT_CONTROLLER_PRESS, 63, 103);
    CHECK(player_input_dispatch_begin(&input, input.next_queued_sequence, 1, 110));
    test.mode = SEGMENT_RESET_NORMAL;
    CHECK(segmented_step(&input, 2, &test) == 1);
    CHECK(test.results[0].route_admitted && !test.results[0].native_admitted);
    CHECK(test.results[0].cancelled && test.observed[0].handled);
    CHECK(test.results[0].cancellation_after > test.results[0].cancellation_before);
    CHECK(test.results[0].native_cancel_sources & INPUT_NATIVE_SOURCE_KEYBOARD);
    CHECK(!input.keys[KEY_TEST].raw && !input.keys[KEY_TEST].down);
    CHECK(!segmented_step(&input, 3, &test)); /* Expected release was cancelled. */
    CHECK(segmented_step(&input, 4, &test) == 1);
    CHECK(segmented_step(&input, 5, &test) == 1);
    CHECK(test.results[2].native_admitted && !test.results[2].cancelled);
    segmented_end(&input, &test);
    CHECK(test.observed_count == 3);
    player_input_reset(&input);
    memset(&test, 0, sizeof(test));
    event = make_event(INPUT_EVENT_RESET, 0, 120);
    event.device = INPUT_DEVICE_NONE;
    event.device_index = -1;
    CHECK(player_input_enqueue(&input, &event));
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 121);
    CHECK(player_input_dispatch_begin(&input, input.next_queued_sequence, 2, 130));
    CHECK(segmented_step(&input, UINT64_MAX, &test) == 2);
    CHECK(test.results[0].cancelled && !test.results[0].route_admitted && !test.results[0].native_admitted);
    CHECK(test.results[0].native_cancel_sources == INPUT_NATIVE_SOURCE_ALL);
    CHECK(test.results[0].cancellation_after > test.results[0].cancellation_before);
    CHECK(test.results[1].native_admitted && !test.results[1].cancelled);
    CHECK(test.results[1].cancellation_before == test.results[0].cancellation_after);
    segmented_end(&input, &test);
    CHECK(test.observed_count == 2); /* RESET control record preserves fresh input. */
    player_input_free(&input);
}

static void segmented_native_gates(void)
{
    s_player_input input;
    segmented_fixture test = {0};
    player_input_init(&input, 0);
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 100);
    enqueue(&input, INPUT_EVENT_KEY_RELEASE, KEY_TEST, 101);
    CHECK(player_input_dispatch_begin(&input, input.next_queued_sequence, 1, 110));
    CHECK(segmented_step(&input, UINT64_MAX, &test) == 2);
    CHECK(!test.normal_count && !test.results[0].route_admitted && !test.results[1].route_admitted);
    CHECK(test.results[0].native_admitted && test.results[1].native_admitted);
    segmented_end(&input, &test);

    CHECK(player_input_set_processing(&input, INPUT_PROCESS_KEYBOARD_EVENTS | INPUT_PROCESS_CONTROLLER));
    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 120);
    enqueue(&input, INPUT_EVENT_CONTROLLER_PRESS, 63, 121);
    CHECK(player_input_dispatch_begin(&input, input.next_queued_sequence, 2, 130));
    CHECK(segmented_step(&input, UINT64_MAX, &test) == 2);
    CHECK(test.results[2].route_admitted && test.results[3].route_admitted);
    CHECK(!test.results[2].native_admitted && !test.results[3].native_admitted);
    segmented_end(&input, &test);

    /* Enabling native processing while physically held requires a release.
     * The observer sees cleared latches, but its release result stays denied. */
    CHECK(player_input_set_processing(&input, INPUT_PROCESS_ALL));
    enqueue(&input, INPUT_EVENT_KEY_RELEASE, KEY_TEST, 140);
    enqueue(&input, INPUT_EVENT_CONTROLLER_RELEASE, 63, 141);
    CHECK(player_input_dispatch_begin(&input, input.next_queued_sequence, 3, 150));
    CHECK(segmented_step(&input, UINT64_MAX, &test) == 2);
    CHECK(!test.results[4].native_admitted && !test.results[5].native_admitted);
    CHECK(player_input_keyboard_allowed(&input, KEY_TEST));
    CHECK(player_input_controller_allowed(&input, 0) & (UINT64_C(1) << 63));
    segmented_end(&input, &test);

    enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 160);
    enqueue(&input, INPUT_EVENT_KEY_RELEASE, KEY_TEST, 161);
    CHECK(player_input_dispatch_begin(&input, input.next_queued_sequence, 4, 170));
    test.mode = SEGMENT_CONSUME_EARLY;
    CHECK(segmented_step(&input, UINT64_MAX, &test) == 2);
    CHECK(test.observed[6].handled && !test.results[6].route_admitted && !test.results[6].native_admitted);
    CHECK(!test.results[7].native_admitted && player_input_keyboard_allowed(&input, KEY_TEST));
    segmented_end(&input, &test);

    enqueue(&input, INPUT_EVENT_CONTROLLER_PRESS, 63, 180);
    enqueue(&input, INPUT_EVENT_CONTROLLER_RELEASE, 63, 181);
    CHECK(player_input_dispatch_begin(&input, input.next_queued_sequence, 5, 190));
    CHECK(segmented_step(&input, input.next_queued_sequence - 1, &test) == 1);
    CHECK(test.results[8].native_admitted);
    test.mode = SEGMENT_CONSUME_NORMAL;
    CHECK(segmented_step(&input, UINT64_MAX, &test) == 1);
    CHECK(test.results[9].route_admitted && !test.results[9].native_admitted && test.observed[9].handled);
    CHECK(player_input_controller_allowed(&input, 0) & (UINT64_C(1) << 63));
    segmented_end(&input, &test);
    player_input_free(&input);
}

static void segmented_lifecycle(void)
{
    int variant;
    for(variant = 0; variant < 4; ++variant)
    {
        int reinitialize = variant & 1, early = variant >= 2;
        s_player_input input;
        segmented_fixture test = {0};
        player_input_init(&input, 0);
        CHECK(player_input_set_processing(&input, INPUT_PROCESS_ALL));
        enqueue(&input, INPUT_EVENT_KEY_PRESS, KEY_TEST, 100);
        enqueue(&input, INPUT_EVENT_KEY_RELEASE, KEY_TEST, 101);
        CHECK(player_input_dispatch_begin(&input, input.next_queued_sequence, 1, 110));
        test.mode = early
            ? (reinitialize ? SEGMENT_REINIT_EARLY : SEGMENT_FREE_EARLY)
            : (reinitialize ? SEGMENT_REINIT_NORMAL : SEGMENT_FREE_NORMAL);
        CHECK(segmented_step(&input, UINT64_MAX, &test) == 1);
        CHECK(test.observed_count == 1 && test.results[0].queued_sequence == 1);
        CHECK(test.results[0].route_admitted == !early && test.results[0].cancelled);
        CHECK(test.observed[0].handled && !test.results[0].native_admitted);
        CHECK(input.initialized == reinitialize && !input.dispatching && !input.current_event);
        CHECK(!input.event_count && !input.reset_game && !input.keys[KEY_TEST].raw);
        CHECK(input.next_queued_sequence == (uint64_t)reinitialize);
        CHECK(!segmented_step(&input, UINT64_MAX, &test));
        segmented_end(&input, &test);
        CHECK(test.observed_count == 1);
        player_input_free(&input);
    }
}

int main(void)
{
    keyboard_edges();
    held_and_repeat();
    keyboard_admission();
    controller_toggle();
    text_order_and_storage();
    callback_changes();
    mouse_and_reset();
    wrapped_growth();
    unobserved_release_duration();
    native_source_cancellation();
    segmented_transients();
    segmented_cutoff_and_holds();
    segmented_normal_reset();
    segmented_native_gates();
    segmented_lifecycle();
    printf("player input core: %u checks passed\n", checks);
    return 0;
}
