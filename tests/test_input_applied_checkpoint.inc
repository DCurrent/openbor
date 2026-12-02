/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Exercise the actual applied-input backend checkpoint. Supplied source
 * packets are replayed from a retained boundary while host collection and
 * forward tick identity continue independently. This is not a world rewind.
 */
enum { CHECKPOINT_TICK_COUNT = 3, CHECKPOINT_PENDING_EVENTS = 8 };

typedef struct s_checkpoint_host_counts
{
    unsigned keyboard, events, joysticks, ticks, relative, text, cursor;
    unsigned fullscreen, shutdown;
} s_checkpoint_host_counts;

static s_checkpoint_host_counts checkpoint_host_counts(void)
{
    s_checkpoint_host_counts result = {
        keyboard_reads, event_polls, joystick_polls, tick_reads,
        relative_calls, text_calls, cursor_calls, fullscreen_flips, shutdowns
    };
    return result;
}

static void checkpoint_host_unchanged(s_checkpoint_host_counts before)
{
    s_checkpoint_host_counts after = checkpoint_host_counts();
    if(memcmp(&before, &after, sizeof(before)) != 0)
        fprintf(stderr, "Checkpoint host effects: keyboard %u/%u, events %u/%u, joystick %u/%u, clock %u/%u, relative %u/%u, text %u/%u, cursor %u/%u, fullscreen %u/%u, shutdown %u/%u\n",
            before.keyboard, after.keyboard, before.events, after.events,
            before.joysticks, after.joysticks, before.ticks, after.ticks,
            before.relative, after.relative, before.text, after.text,
            before.cursor, after.cursor, before.fullscreen, after.fullscreen,
            before.shutdown, after.shutdown);
    CHECK(memcmp(&before, &after, sizeof(before)) == 0);
}

typedef struct s_checkpoint_image
{
    s_player_input players[MAX_PLAYERS];
    s_player_input_event queued[MAX_PLAYERS][CHECKPOINT_PENDING_EVENTS];
    s_playercontrols controls[MAX_PLAYERS];
    int default_settings[JOY_MAX_INPUTS];
    s_input_device_state safe_devices;
    s_input_device_state last_devices;
    s_input_native_sources sources[MAX_PLAYERS], preview_sources[MAX_PLAYERS];
    s_input_native_blocks blocks[MAX_PLAYERS], preview_blocks[MAX_PLAYERS];
    uint32_t previous_processing[MAX_PLAYERS];
    unsigned char consumed_keys[MAX_PLAYERS][PLAYER_INPUT_KEY_COUNT];
    uint64_t consumed_controllers[MAX_PLAYERS][JOY_LIST_TOTAL];
    unsigned char shortcuts[PLAYER_INPUT_KEY_COUNT], safe_shortcuts[PLAYER_INPUT_KEY_COUNT];
    int keyboard_owner, mouse_owner;
} s_checkpoint_image;

/* This read-only fixture image checks atomic publication. Queue addresses and
 * capacities are checked separately when failure must preserve allocations. */
static void checkpoint_observe(s_checkpoint_image *image)
{
    int player;
    size_t index;
    memset(image, 0, sizeof(*image));
    for(player = 0; player < MAX_PLAYERS; ++player)
    {
        const s_player_input *input = &player_inputs[player];
        CHECK(input->event_count <= CHECKPOINT_PENDING_EVENTS);
        image->players[player] = *input;
        for(index = 0; index < input->event_count; ++index)
            image->queued[player][index] = input->events[
                (input->event_head + index) % input->event_capacity];
        image->players[player].events = NULL;
        image->players[player].event_head = image->players[player].event_capacity = 0;
        image->controls[player] = controls[player];
    }
    memcpy(image->default_settings, default_control.settings, sizeof(image->default_settings));
    image->safe_devices = input_safe_devices;
    image->last_devices = input_last_devices;
    memcpy(image->sources, input_native_sources, sizeof(image->sources));
    memcpy(image->blocks, input_safe_blocks, sizeof(image->blocks));
    memcpy(image->preview_sources, input_preview_sources, sizeof(image->preview_sources));
    memcpy(image->preview_blocks, input_preview_blocks, sizeof(image->preview_blocks));
    memcpy(image->previous_processing, input_previous_processing, sizeof(image->previous_processing));
    memcpy(image->consumed_keys, input_consumed_keys, sizeof(image->consumed_keys));
    memcpy(image->consumed_controllers, input_consumed_controllers, sizeof(image->consumed_controllers));
    memcpy(image->shortcuts, input_shortcut_keys, sizeof(image->shortcuts));
    memcpy(image->safe_shortcuts, input_safe_shortcuts, sizeof(image->safe_shortcuts));
    image->keyboard_owner = input_keyboard_player;
    image->mouse_owner = input_mouse_player;
}

static void checkpoint_matches(const s_checkpoint_image *expected)
{
    s_checkpoint_image actual;
    checkpoint_observe(&actual);
    CHECK(memcmp(&actual, expected, sizeof(actual)) == 0);
}

static s_input_applied_checkpoint *checkpoint_guard_owner;
static unsigned checkpoint_guard_calls;
static int checkpoint_consume_f9;

static void checkpoint_early(s_player_input *input,
    s_player_input_event *event, void *context)
{
    (void)context;
    ++early_count;
    if(checkpoint_consume_f9 && event->type == INPUT_EVENT_KEY_PRESS
        && event->code == SDL_SCANCODE_F9)
        event->handled = 1;
    if(checkpoint_guard_owner && event->type == INPUT_EVENT_KEY_PRESS)
    {
        s_input_applied_checkpoint *owner = checkpoint_guard_owner;
        s_checkpoint_host_counts before = checkpoint_host_counts();
        CHECK(!control_input_checkpoint_capture(&checkpoint_guard_owner, pointers, MAX_PLAYERS));
        CHECK(checkpoint_guard_owner == owner);
        CHECK(!control_input_checkpoint_restore(owner, pointers, MAX_PLAYERS));
        CHECK(player_input_event_is_current(input, event));
        checkpoint_host_unchanged(before);
        ++checkpoint_guard_calls;
    }
}

static void checkpoint_setup(void)
{
    int player;
    recording_setup();
    checkpoint_consume_f9 = 1;
    relative_stub = 1;
    relative_result = 0;
    control_set_input_callbacks(checkpoint_early, normal_input, NULL);
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 1));
    CHECK(control_input_set_owner(INPUT_DEVICE_MOUSE, 0));
    CHECK(control_input_set_text(1, 1));
    CHECK(control_input_set_mouse_mode(0, 1));
    CHECK(control_input_set_cursor(0, 0));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_A);
    control_setkey(&default_control, FLAG_JUMP, SDL_SCANCODE_B);
    control_setkey(&controls[1], FLAG_ATTACK, JOY_LIST_FIRST + 1);
    control_setkey(&controls[1], FLAG_JUMP, SDL_SCANCODE_A);
    control_setkey(&controls[1], FLAG_ATTACK2, SDL_SCANCODE_F9);
    control_setkey(&controls[1], FLAG_ATTACK3, SDL_SCANCODE_RETURN);
    control_setkey(&controls[2], FLAG_ATTACK5, JOY_LIST_FIRST + JOY_MAX_INPUTS + 5);
    CHECK(control_reset_live_input_context(pointers, MAX_PLAYERS, 100, 1));
    for(player = 0; player < MAX_PLAYERS; ++player)
        CHECK(input_bindings[player] == pointers[player]);
}

static void checkpoint_frame(s_input_frame *frame,
    const s_input_device_state *baseline, uint64_t ticks)
{
    input_frame_init(frame);
    frame->devices = *baseline;
    frame->devices.focused = frame->devices.controllers_enabled = 1;
    frame->devices.focus_regained = 0;
    frame->devices.ticks = ticks;
}

static void checkpoint_event(s_input_frame *frame, e_input_event_type type,
    e_input_device device, int slot, int code, int player, int suppressed)
{
    s_input_observation observation = {0};
    s_player_input_event *event = &observation.data.event;
    size_t origin;
    observation.type = INPUT_OBSERVATION_EVENT;
    observation.focused = 1;
    observation.host_suppressed = suppressed;
    observation.ticks = ++frame->devices.ticks;
    event->type = type; event->device = device;
    event->device_index = slot; event->code = code;
    event->keycode = code + 1000;
    event->x = 25.5; event->y = 45.25;
    event->dx = 2.5; event->dy = -1.25; event->inside = 1;
    if(type == INPUT_EVENT_TEXT_INPUT) strcpy(event->text, "checkpoint");
    if(type == INPUT_EVENT_TEXT_EDITING)
    {
        strcpy(event->text, "composition");
        event->value = 1; event->length = 2;
    }
    if(type == INPUT_EVENT_KEY_PRESS || type == INPUT_EVENT_KEY_RELEASE)
        frame->devices.keyboard[code] = type == INPUT_EVENT_KEY_PRESS;
    if(device == INPUT_DEVICE_CONTROLLER)
    {
        if(type == INPUT_EVENT_CONTROLLER_PRESS)
            frame->devices.controllers[slot] |= UINT64_C(1) << code;
        else if(type == INPUT_EVENT_CONTROLLER_RELEASE)
            frame->devices.controllers[slot] &= ~(UINT64_C(1) << code);
    }
    CHECK(input_frame_append_observation(frame, &observation, &origin));
    if(player >= 0)
        CHECK(input_frame_append_linked(frame, player, &frame->observations[origin].data.event, origin));
}

static void checkpoint_touch(s_input_frame *frame, uint64_t actions)
{
    s_input_observation observation = {0};
    observation.type = INPUT_OBSERVATION_TOUCH;
    observation.focused = 1;
    observation.ticks = ++frame->devices.ticks;
    observation.data.touch = frame->devices.touch = actions;
    CHECK(input_frame_append_observation(frame, &observation, NULL));
}

static void checkpoint_frame_end(s_input_frame *frame)
{
    s_input_observation observation = {0};
    observation.type = INPUT_OBSERVATION_SNAPSHOT;
    observation.focused = frame->devices.focused;
    observation.ticks = ++frame->devices.ticks;
    observation.data.snapshot = frame->devices;
    CHECK(input_frame_append_observation(frame, &observation, NULL));
}

static void checkpoint_apply(const s_input_tick_view *view)
{
    s_checkpoint_host_counts before = checkpoint_host_counts();
    CHECK(control_apply_input_tick(pointers, MAX_PLAYERS, view));
    checkpoint_host_unchanged(before);
}

static void checkpoint_baseline(void)
{
    s_input_frame frame;
    s_input_tick_view view = {0};
    checkpoint_frame(&frame, &input_safe_devices, UINT64_C(1) << 35);
    checkpoint_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD,
        0, SDL_SCANCODE_A, 1, 0);
    checkpoint_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD,
        0, SDL_SCANCODE_F9, 1, 0);
    checkpoint_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD,
        0, SDL_SCANCODE_RETURN, 1, 1);
    frame.devices.keyboard_suppressed[SDL_SCANCODE_RETURN] = 1;
    checkpoint_event(&frame, INPUT_EVENT_CONTROLLER_PRESS, INPUT_DEVICE_CONTROLLER, 0, 0, 1, 0);
    checkpoint_event(&frame, INPUT_EVENT_CONTROLLER_PRESS, INPUT_DEVICE_CONTROLLER, 1, 4, 2, 0);
    checkpoint_event(&frame, INPUT_EVENT_MOUSE_BUTTON_PRESS, INPUT_DEVICE_MOUSE, 0, 1, 0, 0);
    checkpoint_event(&frame, INPUT_EVENT_MOUSE_MOVE, INPUT_DEVICE_MOUSE, 0, 0, 0, 0);
    checkpoint_event(&frame, INPUT_EVENT_TEXT_EDITING, INPUT_DEVICE_KEYBOARD, 0, 0, 1, 0);
    checkpoint_touch(&frame, FLAG_SPECIAL);
    checkpoint_frame_end(&frame);
    view.frame = &frame;
    view.tick_id = UINT64_C(1) << 40;
    view.context_id = input_tick_timeline.context_id;
    view.world_time = 100;
    checkpoint_apply(&view);
    CHECK(controls[0].keyflags == (FLAG_ATTACK | FLAG_SPECIAL));
    CHECK(controls[1].keyflags == (FLAG_ATTACK | FLAG_JUMP));
    CHECK(controls[2].keyflags == FLAG_ATTACK5);
    CHECK(player_inputs[1].keys[SDL_SCANCODE_F9].blocked);
    CHECK(!player_inputs[1].keys[SDL_SCANCODE_F9].down);
    CHECK(player_inputs[0].mouse_relative && player_inputs[1].text_active);
    input_frame_free(&frame);
}

static void checkpoint_queue_each(int base)
{
    int player;
    for(player = 0; player < MAX_PLAYERS; ++player)
    {
        s_player_input_event event = {0};
        event.type = INPUT_EVENT_TEXT_INPUT;
        event.ticks = (UINT64_C(1) << 35) + 100;
        event.value = base + player;
        strcpy(event.text, "working queue");
        CHECK(player_input_enqueue(&player_inputs[player], &event));
    }
}

static void checkpoint_make_suffix(s_input_frame frames[CHECKPOINT_TICK_COUNT],
    s_input_tick_view views[CHECKPOINT_TICK_COUNT], s_input_tick_fence *fence)
{
    int index;
    checkpoint_frame(&frames[0], &input_safe_devices, (UINT64_C(1) << 35) + 200);
    checkpoint_event(&frames[0], INPUT_EVENT_TEXT_INPUT, INPUT_DEVICE_KEYBOARD, 0, 0, 1, 0);
    checkpoint_frame_end(&frames[0]);

    checkpoint_frame(&frames[1], &frames[0].devices, frames[0].devices.ticks + 20);
    fence->observation_offset = frames[1].observation_count;
    fence->player_index = 2;
    fence->native_sources = INPUT_NATIVE_SOURCE_CONTROLLER(1);
    checkpoint_event(&frames[1], INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_A, 1, 0);
    checkpoint_event(&frames[1], INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_B, 1, 0);
    checkpoint_event(&frames[1], INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_B, 1, 0);
    checkpoint_event(&frames[1], INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_F9, 1, 0);
    checkpoint_event(&frames[1], INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_RETURN, 1, 0);
    frames[1].devices.keyboard_suppressed[SDL_SCANCODE_RETURN] = 0;
    checkpoint_event(&frames[1], INPUT_EVENT_MOUSE_WHEEL, INPUT_DEVICE_MOUSE, 0, 0, 0, 0);
    checkpoint_touch(&frames[1], FLAG_SPECIAL | FLAG_ATTACK);
    checkpoint_frame_end(&frames[1]);

    checkpoint_frame(&frames[2], &frames[1].devices, frames[1].devices.ticks + 20);
    checkpoint_event(&frames[2], INPUT_EVENT_CONTROLLER_RELEASE, INPUT_DEVICE_CONTROLLER, 0, 0, 1, 0);
    checkpoint_event(&frames[2], INPUT_EVENT_CONTROLLER_RELEASE, INPUT_DEVICE_CONTROLLER, 1, 4, 2, 0);
    checkpoint_event(&frames[2], INPUT_EVENT_MOUSE_BUTTON_RELEASE, INPUT_DEVICE_MOUSE, 0, 1, 0, 0);
    checkpoint_event(&frames[2], INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_F9, 1, 0);
    checkpoint_event(&frames[2], INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_RETURN, 1, 0);
    checkpoint_event(&frames[2], INPUT_EVENT_KEY_RELEASE, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_RETURN, 1, 0);
    checkpoint_touch(&frames[2], 0);
    checkpoint_frame_end(&frames[2]);
    for(index = 0; index < CHECKPOINT_TICK_COUNT; ++index)
    {
        memset(&views[index], 0, sizeof(views[index]));
        views[index].frame = &frames[index];
        views[index].tick_id = (UINT64_C(1) << 40) + index + 1;
        views[index].context_id = input_tick_timeline.context_id;
        views[index].world_time = 101 + index;
    }
    views[1].fences = fence;
    views[1].fence_count = 1;
}

static void checkpoint_compare_frame(const s_input_frame *actual,
    const s_input_frame *expected)
{
    CHECK(actual->event_count == expected->event_count);
    CHECK(actual->observation_count == expected->observation_count);
    CHECK(memcmp(&actual->devices, &expected->devices, sizeof(actual->devices)) == 0);
    if(actual->event_count)
        CHECK(memcmp(actual->events, expected->events, actual->event_count * sizeof(*actual->events)) == 0);
    if(actual->observation_count)
        CHECK(memcmp(actual->observations, expected->observations,
            actual->observation_count * sizeof(*actual->observations)) == 0);
}

static void input_checkpoint_roundtrip_contract(void)
{
    s_input_applied_checkpoint *checkpoint = NULL;
    s_input_frame frames[CHECKPOINT_TICK_COUNT], saved[CHECKPOINT_TICK_COUNT];
    s_input_tick_view views[CHECKPOINT_TICK_COUNT], saved_views[CHECKPOINT_TICK_COUNT];
    s_input_tick_fence fence = {0}, saved_fence;
    s_input_tick_fence pending_fences[16], future_fences[16];
    s_recording_native_result expected[CHECKPOINT_TICK_COUNT][MAX_PLAYERS];
    s_checkpoint_image captured, finished;
    s_player_input_event delivered[256];
    s_input_timeline timeline;
    s_input_frame pending = {0}, future = {0};
    s_input_device_state observed;
    s_checkpoint_host_counts host;
    unsigned delivered_count, early_delivered;
    int index;
    checkpoint_setup();
    checkpoint_baseline();
    checkpoint_queue_each(100);
    checkpoint_observe(&captured);
    checkpoint_make_suffix(frames, views, &fence);
    memcpy(saved_views, views, sizeof(views));
    saved_fence = fence;
    for(index = 0; index < CHECKPOINT_TICK_COUNT; ++index)
    {
        input_frame_init(&saved[index]);
        CHECK(input_frame_copy(&saved[index], &frames[index]));
    }
    host = checkpoint_host_counts();
    CHECK(control_input_checkpoint_capture(&checkpoint, pointers, MAX_PLAYERS));
    checkpoint_host_unchanged(host);
    checkpoint_matches(&captured);
    checkpoint_consume_f9 = 0;
    recording_reset_delivery();
    for(index = 0; index < CHECKPOINT_TICK_COUNT; ++index)
    {
        checkpoint_apply(&views[index]);
        recording_native_result(expected[index], 0);
    }
    CHECK(expected[0][0].held == (FLAG_ATTACK | FLAG_SPECIAL));
    CHECK(!expected[0][0].pressed && !expected[0][0].released);
    CHECK(expected[1][1].held == FLAG_ATTACK && expected[1][1].released == FLAG_JUMP);
    CHECK(!expected[1][2].held && expected[1][2].cancelled == FLAG_ATTACK5);
    CHECK(!expected[1][2].released);
    CHECK(expected[2][1].released == (FLAG_ATTACK | FLAG_ATTACK3));
    CHECK(expected[2][1].pressed == (FLAG_ATTACK2 | FLAG_ATTACK3));
    CHECK(!player_inputs[1].keys[SDL_SCANCODE_F9].blocked);
    delivered_count = normal_count;
    early_delivered = early_count;
    memcpy(delivered, normal_events, delivered_count * sizeof(*delivered));
    checkpoint_observe(&finished);

    /* Forward input keeps advancing while the application state is later
     * restored. Collected pending/future packets must retain their ownership. */
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 200, NULL, NULL) == INPUT_REPLAY_READY);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 201));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_P);
    CHECK(control_capture_tick_input(pointers, MAX_PLAYERS));
    key_event(SDL_KEYDOWN, SDL_SCANCODE_Q);
    fixture_update();
    CHECK(input_tick_timeline.pending.frame.event_count && input_tick_timeline.future.frame.event_count);
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 0));
    CHECK(control_input_set_owner(INPUT_DEVICE_MOUSE, 2));
    CHECK(control_input_set_text(0, 1));
    CHECK(control_input_set_mouse_mode(2, 0));
    CHECK(control_input_set_cursor(2, 1));
    control_setkey(&controls[0], FLAG_ATTACK, SDL_SCANCODE_Z);
    control_setkey(&default_control, FLAG_JUMP, SDL_SCANCODE_X);
    timeline = input_tick_timeline;
    CHECK(timeline.pending.fence_count && timeline.pending.fence_count <= 16);
    CHECK(timeline.future.fence_count && timeline.future.fence_count <= 16);
    memcpy(pending_fences, timeline.pending.fences, timeline.pending.fence_count * sizeof(*pending_fences));
    memcpy(future_fences, timeline.future.fences, timeline.future.fence_count * sizeof(*future_fences));
    observed = input_observed_devices;
    CHECK(input_frame_copy(&pending, &input_tick_timeline.pending.frame));
    CHECK(input_frame_copy(&future, &input_tick_timeline.future.frame));
    host = checkpoint_host_counts();
    CHECK(control_input_checkpoint_restore(checkpoint, pointers, MAX_PLAYERS));
    checkpoint_host_unchanged(host);
    checkpoint_matches(&captured);
    CHECK(memcmp(&input_tick_timeline, &timeline, sizeof(timeline)) == 0);
    CHECK(memcmp(&input_observed_devices, &observed, sizeof(observed)) == 0);
    checkpoint_compare_frame(&input_tick_timeline.pending.frame, &pending);
    checkpoint_compare_frame(&input_tick_timeline.future.frame, &future);
    CHECK(memcmp(input_tick_timeline.pending.fences, pending_fences,
        timeline.pending.fence_count * sizeof(*pending_fences)) == 0);
    CHECK(memcmp(input_tick_timeline.future.fences, future_fences,
        timeline.future.fence_count * sizeof(*future_fences)) == 0);
    CHECK(input_tick_timeline.next_tick_id == 1 && !input_context_fresh);
    recording_reset_delivery();
    for(index = 0; index < CHECKPOINT_TICK_COUNT; ++index)
    {
        checkpoint_apply(&views[index]);
        recording_native_result(expected[index], 1);
        checkpoint_compare_frame(&frames[index], &saved[index]);
    }
    CHECK(normal_count == delivered_count && early_count == early_delivered);
    CHECK(memcmp(normal_events, delivered, delivered_count * sizeof(*delivered)) == 0);
    checkpoint_matches(&finished);
    CHECK(memcmp(views, saved_views, sizeof(views)) == 0);
    CHECK(memcmp(&fence, &saved_fence, sizeof(fence)) == 0);
    checkpoint_compare_frame(&input_tick_timeline.pending.frame, &pending);
    checkpoint_compare_frame(&input_tick_timeline.future.frame, &future);
    CHECK(memcmp(input_tick_timeline.pending.fences, pending_fences,
        timeline.pending.fence_count * sizeof(*pending_fences)) == 0);
    CHECK(memcmp(input_tick_timeline.future.fences, future_fences,
        timeline.future.fence_count * sizeof(*future_fences)) == 0);
    CHECK(input_tick_timeline.next_tick_id == timeline.next_tick_id);
    control_input_checkpoint_free(&checkpoint);
    CHECK(!checkpoint);
    control_input_checkpoint_free(&checkpoint);
    control_input_checkpoint_free(NULL);
    for(index = 0; index < CHECKPOINT_TICK_COUNT; ++index)
    {
        input_frame_free(&frames[index]);
        input_frame_free(&saved[index]);
    }
    input_frame_free(&pending);
    input_frame_free(&future);
    input_cleanup();
}

static void checkpoint_refused(s_input_applied_checkpoint **owner)
{
    s_input_applied_checkpoint *before = *owner;
    s_checkpoint_host_counts host = checkpoint_host_counts();
    CHECK(!control_input_checkpoint_capture(owner, pointers, MAX_PLAYERS));
    CHECK(*owner == before);
    CHECK(!control_input_checkpoint_restore(*owner, pointers, MAX_PLAYERS));
    checkpoint_host_unchanged(host);
}

static void input_checkpoint_guards_contract(void)
{
    s_input_applied_checkpoint *checkpoint = NULL, *stale = NULL;
    s_input_frame frame;
    s_input_tick_view view = {0};
    s_player_input saved_player;
    s_playercontrols *saved_pointer, replacement;
    s_checkpoint_host_counts host;
    checkpoint_setup();
    CHECK(control_input_checkpoint_capture(&checkpoint, pointers, MAX_PLAYERS));
    host = checkpoint_host_counts();
    CHECK(!control_input_checkpoint_capture(NULL, pointers, MAX_PLAYERS));
    CHECK(!control_input_checkpoint_capture(&checkpoint, NULL, MAX_PLAYERS));
    CHECK(!control_input_checkpoint_restore(NULL, pointers, MAX_PLAYERS));
    CHECK(!control_input_checkpoint_restore(checkpoint, pointers, MAX_PLAYERS - 1));
    /* Repeating the same registration and callback tuple is a true no-op. */
    control_set_player_input(1, &player_inputs[1]);
    control_set_input_callbacks(checkpoint_early, normal_input, NULL);
    CHECK(control_input_checkpoint_restore(checkpoint, pointers, MAX_PLAYERS));
    checkpoint_host_unchanged(host);
    checkpoint_queue_each(200);
    saved_pointer = pointers[1];
    pointers[1] = pointers[0];
    checkpoint_refused(&checkpoint);
    pointers[1] = saved_pointer;
    saved_player = player_inputs[1];
    player_inputs[1].events = player_inputs[0].events;
    player_inputs[1].event_capacity = player_inputs[0].event_capacity;
    player_inputs[1].event_head = player_inputs[0].event_head;
    player_inputs[1].event_count = player_inputs[0].event_count;
    checkpoint_refused(&checkpoint);
    player_inputs[1] = saved_player;
    CHECK(control_input_checkpoint_restore(checkpoint, pointers, MAX_PLAYERS));
    checkpoint_guard_owner = checkpoint;
    checkpoint_frame(&frame, &input_safe_devices, 100);
    checkpoint_event(&frame, INPUT_EVENT_KEY_PRESS, INPUT_DEVICE_KEYBOARD, 0, SDL_SCANCODE_A, 1, 0);
    checkpoint_frame_end(&frame);
    view.frame = &frame;
    view.tick_id = 5; view.context_id = input_tick_timeline.context_id; view.world_time = 100;
    checkpoint_apply(&view);
    CHECK(checkpoint_guard_calls == 1 && checkpoint_guard_owner == checkpoint);
    checkpoint_guard_owner = NULL;
    CHECK(control_prepare_tick_input(pointers, MAX_PLAYERS) == INPUT_REPLAY_READY);
    CHECK(control_begin_tick_input(pointers, MAX_PLAYERS, 101, NULL, NULL) == INPUT_REPLAY_READY);
    checkpoint_refused(&checkpoint);
    CHECK(control_finish_tick_input(INPUT_TICK_ADVANCED, 102));
    CHECK(control_input_checkpoint_capture(&stale, pointers, MAX_PLAYERS));
    control_set_player_input(1, NULL);
    control_set_player_input(1, &player_inputs[1]);
    fixture_update(); /* Re-establish the registered controls table. */
    CHECK(control_apply_input_tick(pointers, MAX_PLAYERS, &view));
    host = checkpoint_host_counts();
    CHECK(!control_input_checkpoint_restore(stale, pointers, MAX_PLAYERS));
    checkpoint_host_unchanged(host);
    CHECK(control_input_checkpoint_capture(&stale, pointers, MAX_PLAYERS));
    replacement = controls[1];
    pointers[1] = &replacement;
    CHECK(control_apply_input_tick(pointers, MAX_PLAYERS, &view));
    pointers[1] = &controls[1];
    CHECK(control_apply_input_tick(pointers, MAX_PLAYERS, &view));
    CHECK(!control_input_checkpoint_restore(stale, pointers, MAX_PLAYERS));
    CHECK(control_input_checkpoint_capture(&stale, pointers, MAX_PLAYERS));
    control_set_input_callbacks(checkpoint_early, normal_input, &checks);
    control_set_input_callbacks(checkpoint_early, normal_input, NULL);
    CHECK(!control_input_checkpoint_restore(stale, pointers, MAX_PLAYERS));
    CHECK(control_input_checkpoint_capture(&stale, pointers, MAX_PLAYERS));
    CHECK(control_reset_live_input_context(pointers, MAX_PLAYERS, 110, 1));
    CHECK(!control_input_checkpoint_restore(stale, pointers, MAX_PLAYERS));
    CHECK(control_input_checkpoint_capture(&stale, pointers, MAX_PLAYERS));
    CHECK(control_set_tick_context(0));
    checkpoint_refused(&stale);
    control_input_checkpoint_free(&checkpoint);
    control_input_checkpoint_free(&stale);
    input_frame_free(&frame);
    input_cleanup();
}

static void input_checkpoint_attachments_contract(void)
{
    s_input_applied_checkpoint *checkpoint = NULL;
    s_input_recording recording = {0};
    checkpoint_setup();
    input_recording_init(&recording);
    CHECK(control_input_checkpoint_capture(&checkpoint, pointers, MAX_PLAYERS));
    CHECK(control_start_input_recording(&recording, pointers, MAX_PLAYERS));
    checkpoint_refused(&checkpoint);
    CHECK(control_stop_input_recording());
    CHECK(control_start_input_playback(&recording, pointers, MAX_PLAYERS, 100));
    CHECK(control_input_playback_active());
    checkpoint_refused(&checkpoint);
    CHECK(control_stop_input_playback());
    CHECK(control_reset_live_input_context(pointers, MAX_PLAYERS, 110, 1));
    CHECK(control_input_checkpoint_capture(&checkpoint, pointers, MAX_PLAYERS));
    input_source_failed = 1;
    checkpoint_refused(&checkpoint);
    input_source_failed = 0;
    control_input_checkpoint_free(&checkpoint);
    input_recording_free(&recording);
    input_cleanup();
}

static void checkpoint_watch_allocations(unsigned failure)
{
    checkpoint_allocation_calls = 0;
    checkpoint_allocation_failure = failure;
    checkpoint_allocations_watched = 1;
}

static void input_checkpoint_allocations_contract(void)
{
    s_input_applied_checkpoint *owner = NULL, *changed = NULL, *first_owner = NULL, *original;
    s_input_applied_checkpoint_restore *plan = NULL, *previous;
    s_checkpoint_image first, second;
    s_player_input before_players[MAX_PLAYERS];
    s_playercontrols *local_controls[MAX_PLAYERS];
    s_checkpoint_host_counts host;
    unsigned failure, calls, rejected = 0;
    int accepted, player;
    checkpoint_setup();
    checkpoint_baseline();
    checkpoint_queue_each(300);
    checkpoint_observe(&first);
    CHECK(control_input_checkpoint_capture(&owner, pointers, MAX_PLAYERS));
    CHECK(control_input_checkpoint_capture(&first_owner, pointers, MAX_PLAYERS));
    original = owner;
    checkpoint_queue_each(400);
    for(player = 0; player < MAX_PLAYERS; ++player)
    {
        controls[player].newkeyflags = FLAG_ATTACK6;
        player_inputs[player].cursor_visible ^= 1;
        player_inputs[player].next_sequence += 20;
    }
    checkpoint_observe(&second);
    CHECK(control_input_checkpoint_capture(&changed, pointers, MAX_PLAYERS));
    for(failure = 1; failure < 32; ++failure)
    {
        memcpy(before_players, player_inputs, sizeof(before_players));
        host = checkpoint_host_counts();
        checkpoint_watch_allocations(failure);
        accepted = control_input_checkpoint_capture(&owner, pointers, MAX_PLAYERS);
        calls = checkpoint_allocation_calls;
        checkpoint_allocations_watched = 0;
        checkpoint_host_unchanged(host);
        checkpoint_matches(&second);
        CHECK(memcmp(before_players, player_inputs, sizeof(before_players)) == 0);
        if(accepted)
        {
            CHECK(failure > calls && owner != original);
            break;
        }
        ++rejected;
        CHECK(calls == failure && owner == original);
        CHECK(control_input_checkpoint_restore(owner, pointers, MAX_PLAYERS));
        checkpoint_matches(&first);
        CHECK(control_input_checkpoint_restore(changed, pointers, MAX_PLAYERS));
        checkpoint_matches(&second);
    }
    CHECK(rejected >= MAX_PLAYERS + 1 && failure < 32);
    CHECK(control_input_checkpoint_restore(owner, pointers, MAX_PLAYERS));
    checkpoint_matches(&second);

    /* Every later-player reservation failure must leave all earlier players
     * and native mapping caches unchanged. */
    CHECK(control_input_checkpoint_restore(first_owner, pointers, MAX_PLAYERS));
    checkpoint_matches(&first);
    CHECK(control_input_checkpoint_capture(&owner, pointers, MAX_PLAYERS));
    CHECK(control_input_checkpoint_restore(changed, pointers, MAX_PLAYERS));
    /* Release only fixture-owned working queue allocations. Player objects,
     * registration, logical state and the source context remain unchanged;
     * this valid empty storage forces every restore reservation to grow. */
    for(player = 0; player < MAX_PLAYERS; ++player)
    {
        free(player_inputs[player].events);
        player_inputs[player].events = NULL;
        player_inputs[player].event_count = player_inputs[player].event_head = 0;
        player_inputs[player].event_capacity = 0;
    }
    checkpoint_observe(&second);
    rejected = 0;
    for(failure = 1; failure < 32; ++failure)
    {
        memcpy(before_players, player_inputs, sizeof(before_players));
        host = checkpoint_host_counts();
        checkpoint_watch_allocations(failure);
        accepted = control_input_checkpoint_restore(owner, pointers, MAX_PLAYERS);
        calls = checkpoint_allocation_calls;
        checkpoint_allocations_watched = 0;
        checkpoint_host_unchanged(host);
        if(accepted)
        {
            CHECK(failure > calls);
            checkpoint_matches(&first);
            break;
        }
        ++rejected;
        CHECK(calls == failure);
        CHECK(memcmp(before_players, player_inputs, sizeof(before_players)) == 0);
        checkpoint_matches(&second);
    }
    CHECK(rejected >= MAX_PLAYERS && failure < 32);
    memcpy(before_players, player_inputs, sizeof(before_players));
    checkpoint_watch_allocations(1);
    CHECK(control_input_checkpoint_restore(owner, pointers, MAX_PLAYERS));
    calls = checkpoint_allocation_calls;
    checkpoint_allocations_watched = 0;
    CHECK(!calls);
    CHECK(memcmp(before_players, player_inputs, sizeof(before_players)) == 0);

    /* Damon V. Caskey - 2026-12-02
     * The explicit plan owns metadata and any growth queue, while retaining
     * adequate working storage. It copies the caller's controls array so a
     * coordinator can prepare with temporary array storage. No value is
     * published until every component has passed final validation. */
    memcpy(local_controls, pointers, sizeof(local_controls));
    host = checkpoint_host_counts();
    checkpoint_watch_allocations(0);
    CHECK(control_input_checkpoint_prepare(owner, local_controls, MAX_PLAYERS, &plan));
    calls = checkpoint_allocation_calls;
    checkpoint_allocations_watched = 0;
    CHECK(calls == 1);
    memset(local_controls, 0, sizeof(local_controls));
    CHECK(control_input_checkpoint_validate(plan));
    checkpoint_matches(&first);
    CHECK(memcmp(before_players, player_inputs, sizeof(before_players)) == 0);
    checkpoint_host_unchanged(host);
    previous = plan;
    checkpoint_watch_allocations(1);
    CHECK(!control_input_checkpoint_prepare(owner, pointers, MAX_PLAYERS, &plan));
    calls = checkpoint_allocation_calls;
    checkpoint_allocations_watched = 0;
    CHECK(calls == 1 && plan == previous);
    CHECK(!control_input_checkpoint_prepare(NULL, pointers, MAX_PLAYERS, &plan));
    CHECK(!control_input_checkpoint_prepare(owner, NULL, MAX_PLAYERS, &plan));
    CHECK(!control_input_checkpoint_prepare(owner, pointers, MAX_PLAYERS - 1, &plan));
    CHECK(!control_input_checkpoint_prepare(owner, pointers, MAX_PLAYERS, NULL));
    CHECK(plan == previous && !control_input_checkpoint_validate(NULL));
    input_source_failed = 1;
    CHECK(!control_input_checkpoint_validate(plan));
    input_source_failed = 0;
    ++input_tick_timeline.context_id;
    CHECK(!control_input_checkpoint_validate(plan));
    --input_tick_timeline.context_id;
    --player_inputs[0].event_capacity;
    CHECK(!control_input_checkpoint_validate(plan));
    ++player_inputs[0].event_capacity;
    checkpoint_watch_allocations(1);
    CHECK(control_input_checkpoint_validate(plan));
    control_input_checkpoint_commit(&plan);
    calls = checkpoint_allocation_calls;
    checkpoint_allocations_watched = 0;
    CHECK(!plan && !calls);
    CHECK(memcmp(before_players, player_inputs, sizeof(before_players)) == 0);
    checkpoint_matches(&first);
    checkpoint_host_unchanged(host);

    checkpoint_queue_each(500);
    checkpoint_observe(&second);
    memcpy(before_players, player_inputs, sizeof(before_players));
    CHECK(control_input_checkpoint_prepare(owner, pointers, MAX_PLAYERS, &plan));
    checkpoint_matches(&second);
    CHECK(memcmp(before_players, player_inputs, sizeof(before_players)) == 0);
    CHECK(control_input_checkpoint_validate(plan));
    checkpoint_watch_allocations(1);
    control_input_checkpoint_commit(&plan);
    calls = checkpoint_allocation_calls;
    checkpoint_allocations_watched = 0;
    CHECK(!plan && !calls);
    checkpoint_matches(&first);
    for(player = 0; player < MAX_PLAYERS; ++player)
    {
        CHECK(player_inputs[player].events == before_players[player].events);
        CHECK(player_inputs[player].event_capacity == before_players[player].event_capacity);
    }
    checkpoint_host_unchanged(host);

    /* Discard owns no references to live queues or checkpoint values. Even
     * a plan with uncommitted growth remains safe after those owners die. */
    free(player_inputs[0].events);
    player_inputs[0].events = NULL;
    player_inputs[0].event_count = player_inputs[0].event_head = 0;
    player_inputs[0].event_capacity = 0;
    CHECK(control_input_checkpoint_prepare(owner, pointers, MAX_PLAYERS, &plan));
    control_set_player_input(0, NULL);
    player_input_free(&player_inputs[0]);
    CHECK(!control_input_checkpoint_validate(plan));
    control_input_checkpoint_free(&owner);
    control_input_checkpoint_free(&changed);
    control_input_checkpoint_free(&first_owner);
    control_input_checkpoint_discard(&plan);
    CHECK(!plan);
    control_input_checkpoint_discard(&plan);
    control_input_checkpoint_discard(NULL);
    control_input_checkpoint_commit(&plan);
    control_input_checkpoint_commit(NULL);
    input_cleanup();
}
