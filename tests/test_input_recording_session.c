/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Session ownership and error reporting use the real recording/file modules.
 * This small source adapter supplies controlled boundaries and real replay
 * cursors without SDL or a game world. File and allocation failures verify
 * that replacement never publishes partially completed work.
 */
#include "input_recording_session.h"
#include "input_source.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks;
#define CHECK(condition) do { ++checks; assert(condition); } while(0)

typedef struct s_fixture_allocation
{
    void *pointer;
    size_t size;
    struct s_fixture_allocation *next;
} s_fixture_allocation;

static s_fixture_allocation *allocations;
static size_t allocation_calls, failed_allocation, live_allocations;
static const s_input_recording *borrowed_recording, *borrowed_playback;

void *fixture_realloc(void *pointer, size_t size)
{
    s_fixture_allocation *entry = allocations;
    void *replacement;
    if(++allocation_calls == failed_allocation) return NULL;
    if(pointer)
    {
        while(entry && entry->pointer != pointer) entry = entry->next;
        assert(entry);
    }
    else
    {
        entry = malloc(sizeof(*entry));
        assert(entry);
        entry->pointer = NULL;
        entry->size = 0;
        entry->next = allocations;
        allocations = entry;
        ++live_allocations;
    }
    replacement = malloc(size ? size : 1);
    assert(replacement);
    if(size) memset(replacement, 0xa7, size);
    if(pointer)
    {
        memcpy(replacement, pointer, size < entry->size ? size : entry->size);
        free(pointer);
    }
    entry->pointer = replacement;
    entry->size = size;
    return replacement;
}

void *fixture_malloc(size_t size)
{
    return fixture_realloc(NULL, size);
}

void *fixture_calloc(size_t count, size_t size)
{
    void *result;
    if(size && count > SIZE_MAX / size) return NULL;
    result = fixture_realloc(NULL, count * size);
    if(result) memset(result, 0, count * size);
    return result;
}

void fixture_free(void *pointer)
{
    s_fixture_allocation **link = &allocations, *entry;
    if(!pointer) return;
    /* A session must never destroy a backend borrower, including at EOF. */
    assert(pointer != borrowed_recording && pointer != borrowed_playback);
    while(*link && (*link)->pointer != pointer) link = &(*link)->next;
    assert(*link);
    entry = *link;
    *link = entry->next;
    free(entry->pointer);
    free(entry);
    --live_allocations;
}

static int allocation_alive(const void *pointer)
{
    const s_fixture_allocation *entry;
    for(entry = allocations; entry; entry = entry->next)
        if(entry->pointer == pointer) return 1;
    return 0;
}

enum
{
    FIXTURE_PLAYER_COUNT = 2,
    FIXTURE_FIRST_TICK = 17,
    FIXTURE_FIRST_CONTEXT = 41
};

struct s_playercontrols
{
    int index;
};

static struct s_playercontrols control_objects[FIXTURE_PLAYER_COUNT];
static struct s_playercontrols *controls[FIXTURE_PLAYER_COUNT];

typedef struct s_fixture_backend
{
    s_input_recording *recording;
    const s_input_recording *last_recording;
    s_input_replay replay;
    int selected;
    int current;
    int idle;
    int source_failed;
    int fresh;
    int relative;
    int fail_reset;
    int fail_attach;
    int fail_capture;
    int fail_playback;
    int fail_return_before;
    int fail_return_after;
    uint64_t world_time;
    uint64_t next_tick;
    uint64_t context;
    unsigned queries;
    unsigned polls;
    unsigned resets;
    unsigned starts;
    unsigned record_stops;
    unsigned play_starts;
    unsigned play_stops;
} s_fixture_backend;

static s_fixture_backend backend;

static void backend_reset(void)
{
    size_t index;
    CHECK(!backend.recording && !backend.selected);
    CHECK(!borrowed_recording && !borrowed_playback);
    memset(&backend, 0, sizeof(backend));
    backend.idle = 1;
    backend.next_tick = FIXTURE_FIRST_TICK;
    backend.context = FIXTURE_FIRST_CONTEXT;
    for(index = 0; index < FIXTURE_PLAYER_COUNT; ++index)
    {
        control_objects[index].index = (int)index;
        controls[index] = &control_objects[index];
    }
}

void control_get_input_source_status(s_input_source_status *status)
{
    ++backend.queries;
    if(!status) return;
    memset(status, 0, sizeof(*status));
    status->recording = backend.recording;
    status->playback = backend.replay.recording;
    status->playback_generation = backend.replay.generation;
    status->playback_index = backend.replay.index;
    status->playback_state = backend.replay.state;
    status->playback_selected = backend.selected;
    status->playback_context_current = backend.current;
    status->source_failed = backend.source_failed;
    status->idle = backend.idle;
}

static int players_valid(struct s_playercontrols **players, int count)
{
    int index;
    if(!players || count != FIXTURE_PLAYER_COUNT) return 0;
    for(index = 0; index < count; ++index)
        if(players[index] != &control_objects[index]) return 0;
    return 1;
}

int control_reset_live_input_context(struct s_playercontrols **players,
    int count, uint64_t world_time, int relative)
{
    ++backend.resets;
    if(backend.recording || backend.selected || !backend.idle ||
       !players_valid(players, count) || (relative != 0 && relative != 1)) return 0;
    ++backend.polls;
    if(backend.fail_reset)
    {
        backend.source_failed = 1;
        return 0;
    }
    backend.world_time = world_time;
    backend.relative = relative;
    backend.fresh = 1;
    backend.source_failed = 0;
    ++backend.context;
    return 1;
}

static int make_descriptor(s_input_recording_descriptor *descriptor)
{
    size_t index;
    input_recording_descriptor_init(descriptor);
    if(backend.selected)
        return input_recording_descriptor_copy(descriptor, &backend.replay.recording->descriptor);
    if(!input_recording_descriptor_resize(descriptor, FIXTURE_PLAYER_COUNT)) return 0;
    descriptor->baseline.focused = 1;
    descriptor->baseline.controllers_enabled = 1;
    descriptor->first_tick_id = backend.next_tick;
    descriptor->context_id = backend.context;
    descriptor->world_time = backend.world_time;
    descriptor->keyboard_owner = 0;
    descriptor->mouse_owner = 1;
    descriptor->relative_mouse_supported = backend.relative;
    for(index = 0; index < FIXTURE_PLAYER_COUNT; ++index)
    {
        descriptor->players[index].processing = INPUT_PROCESS_ALL;
        descriptor->players[index].cursor_visible = 1;
        descriptor->players[index].settings[0] = (int)index + 4;
    }
    return 1;
}

int control_start_input_recording(s_input_recording *recording,
    struct s_playercontrols **players, int count)
{
    s_input_recording_descriptor descriptor;
    int accepted;
    ++backend.starts;
    if(!recording || backend.recording || !backend.idle || backend.source_failed ||
       !backend.fresh || !players_valid(players, count) || backend.fail_attach ||
       (backend.selected && backend.replay.recording == recording)) return 0;
    if(!make_descriptor(&descriptor)) return 0;
    accepted = input_recording_start(recording, &descriptor);
    input_recording_descriptor_free(&descriptor);
    if(accepted)
    {
        backend.recording = recording;
        backend.last_recording = recording;
        borrowed_recording = recording;
    }
    return accepted;
}

int control_stop_input_recording(void)
{
    ++backend.record_stops;
    if(!backend.recording) return 1;
    if(!input_recording_stop(backend.recording)) return 0;
    if(!backend.recording->staged_valid)
    {
        backend.recording = NULL;
        borrowed_recording = NULL;
    }
    return 1;
}

int control_start_input_playback(const s_input_recording *recording,
    struct s_playercontrols **players, int count, uint64_t world_time)
{
    s_input_replay cursor = {0};
    ++backend.play_starts;
    if(backend.recording || !backend.idle || !players_valid(players, count) ||
       backend.fail_playback || !input_replay_start(&cursor, recording)) return 0;
    if(recording->descriptor.world_time != world_time ||
       recording->descriptor.player_count != (size_t)count) return 0;
    backend.replay = cursor;
    backend.selected = backend.current = backend.fresh = 1;
    backend.source_failed = 0;
    borrowed_playback = recording;
    return 1;
}

int control_stop_input_playback(void)
{
    ++backend.play_stops;
    if(!backend.selected) return 1;
    if(backend.recording || !backend.idle || backend.fail_return_before) return 0;
    input_replay_stop(&backend.replay);
    borrowed_playback = NULL;
    backend.selected = backend.current = backend.fresh = 0;
    ++backend.polls;
    if(backend.fail_return_after)
    {
        backend.source_failed = 1;
        return 0;
    }
    backend.source_failed = 0;
    return 1;
}

/* The fixture admits/finishes ticks explicitly; the session must never drive
 * them while querying status or handling a file. Real core captures/cursors
 * retain all normal ownership and completion validation. */
static void begin_tick(uint64_t world_time, int key)
{
    s_input_frame frame = {0};
    s_input_tick_view view = {0};
    s_input_observation observation = {0};
    size_t origin;
    CHECK(backend.idle && !backend.source_failed);
    if(backend.selected)
    {
        CHECK(input_replay_begin(&backend.replay, world_time, &view) == INPUT_REPLAY_READY);
    }
    else
    {
        frame.devices.focused = frame.devices.controllers_enabled = 1;
        frame.devices.ticks = world_time;
        observation.type = INPUT_OBSERVATION_EVENT;
        observation.focused = 1;
        observation.ticks = world_time;
        observation.data.event.type = INPUT_EVENT_KEY_PRESS;
        observation.data.event.device = INPUT_DEVICE_KEYBOARD;
        observation.data.event.code = key;
        observation.data.event.keycode = key + 64;
        CHECK(input_frame_append_observation(&frame, &observation, &origin));
        CHECK(input_frame_append_linked(&frame, 0, &frame.observations[origin].data.event, origin));
        view.frame = &frame;
        view.tick_id = backend.next_tick;
        view.context_id = backend.context;
        view.world_time = world_time;
    }
    if(backend.fail_capture) failed_allocation = allocation_calls + 1;
    if(backend.recording && !input_recording_capture(backend.recording, &view))
    {
        input_recording_fail(backend.recording);
        backend.recording = NULL;
        borrowed_recording = NULL;
    }
    if(backend.fail_capture) failed_allocation = 0;
    input_frame_free(&frame);
    backend.idle = backend.fresh = 0;
}

static void finish_tick(e_input_tick_outcome outcome, uint64_t world_time)
{
    CHECK(!backend.idle);
    if(backend.selected)
        CHECK(input_replay_complete(&backend.replay, outcome, world_time));
    else ++backend.next_tick;
    if(backend.recording)
    {
        CHECK(input_recording_complete(backend.recording, outcome, world_time));
        if(backend.recording->state != INPUT_RECORDING_ACTIVE)
        {
            backend.recording = NULL;
            borrowed_recording = NULL;
        }
    }
    backend.idle = 1;
}

static void detach_backend(void)
{
    CHECK(backend.idle);
    if(backend.recording) CHECK(control_stop_input_recording());
    input_replay_stop(&backend.replay);
    borrowed_playback = NULL;
    backend.selected = backend.current = backend.fresh = backend.source_failed = 0;
}

static FILE *manager_stream;
static unsigned open_calls, close_calls, write_calls, flush_calls;
static int fail_open, fail_close, fail_write, fail_flush;
static s_input_recording_session *close_observer;
static const s_input_recording *close_owner;
static uint64_t close_world;
static size_t close_records;

FILE *fixture_fopen(const char *path, const char *mode)
{
    ++open_calls;
    CHECK(!manager_stream);
    CHECK(!strcmp(mode, "rb") || !strcmp(mode, "wb"));
    if(fail_open) return NULL;
    manager_stream = fopen(path, mode);
    return manager_stream;
}

int fixture_fclose(FILE *stream)
{
    int result;
    ++close_calls;
    CHECK(stream == manager_stream);
    if(close_observer)
    {
        s_input_recording_session_status status;
        CHECK(allocation_alive(close_owner));
        CHECK(input_recording_session_get_status(close_observer, &status) == INPUT_SESSION_OK);
        CHECK(status.world_time == close_world && status.record_count == close_records);
    }
    result = fclose(stream);
    CHECK(result == 0);
    manager_stream = NULL;
    return fail_close ? EOF : result;
}

size_t fixture_fwrite(const void *source, size_t size, size_t count, FILE *stream)
{
    if(stream == manager_stream)
    {
        ++write_calls;
        if(fail_write)
        {
            size_t partial = size * count / 2;
            if(partial) CHECK(fwrite(source, 1, partial, stream) == partial);
            return 0;
        }
    }
    return fwrite(source, size, count, stream);
}

int fixture_fflush(FILE *stream)
{
    if(stream == manager_stream)
    {
        ++flush_calls;
        if(fail_flush) return EOF;
    }
    return fflush(stream);
}

typedef struct s_fixture_paths
{
    char *source;
    char *original;
    char *check;
    char *invalid;
    char *missing;
} s_fixture_paths;

static s_fixture_paths paths;

static char *make_path(const char *directory, const char *name)
{
    size_t length = strlen(directory) + strlen(name) + 2;
    char *path = malloc(length);
    CHECK(path != NULL);
    CHECK(snprintf(path, length, "%s/%s", directory, name) > 0);
    return path;
}

static void write_marker(const char *path)
{
    static const char marker[] = "existing recording destination";
    FILE *stream = fopen(path, "wb");
    CHECK(stream != NULL);
    CHECK(fwrite(marker, 1, sizeof(marker), stream) == sizeof(marker));
    CHECK(fclose(stream) == 0);
}

static void files_equal(const char *left_path, const char *right_path)
{
    FILE *left = fopen(left_path, "rb"), *right = fopen(right_path, "rb");
    unsigned char left_bytes[4096], right_bytes[4096];
    size_t left_size, right_size;
    CHECK(left && right);
    do
    {
        left_size = fread(left_bytes, 1, sizeof(left_bytes), left);
        right_size = fread(right_bytes, 1, sizeof(right_bytes), right);
        CHECK(left_size == right_size);
        CHECK(!memcmp(left_bytes, right_bytes, left_size));
    }
    while(left_size);
    CHECK(!ferror(left) && !ferror(right));
    CHECK(fclose(left) == 0 && fclose(right) == 0);
}

static s_input_recording_session_status inspect(s_input_recording_session *session)
{
    s_input_recording_session_status status;
    unsigned polls = backend.polls, resets = backend.resets, starts = backend.starts;
    unsigned stops = backend.record_stops, play_starts = backend.play_starts;
    unsigned play_stops = backend.play_stops;
    s_input_replay replay = backend.replay;
    CHECK(input_recording_session_get_status(session, &status) == INPUT_SESSION_OK);
    CHECK(backend.polls == polls && backend.resets == resets && backend.starts == starts);
    CHECK(backend.record_stops == stops && backend.play_starts == play_starts &&
          backend.play_stops == play_stops);
    CHECK(!memcmp(&backend.replay, &replay, sizeof(replay)));
    return status;
}

static s_input_recording_session *make_recording(uint64_t clock, unsigned count)
{
    s_input_recording_session *session = input_recording_session_create();
    unsigned index;
    CHECK(session != NULL);
    CHECK(input_recording_session_reset_live(session, controls, FIXTURE_PLAYER_COUNT, clock, 1) ==
        INPUT_SESSION_OK);
    CHECK(input_recording_session_start_recording(session, controls, FIXTURE_PLAYER_COUNT) ==
        INPUT_SESSION_OK);
    for(index = 0; index < count; ++index)
    {
        begin_tick(clock + index, 4 + (int)index);
        finish_tick(INPUT_TICK_ADVANCED, clock + index + 1);
    }
    CHECK(input_recording_session_stop_recording(session) == INPUT_SESSION_OK);
    CHECK(inspect(session).record_count == count);
    return session;
}

static void creation_and_arguments_contract(void)
{
    s_input_recording_session *session, *saved;
    s_input_recording_session_status output, untouched;
    size_t start, count, index;
    unsigned opens;
    backend_reset();
    start = allocation_calls;
    session = input_recording_session_create();
    CHECK(session != NULL);
    count = allocation_calls - start;
    CHECK(count > 0);
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_OK && !session);
    CHECK(!live_allocations);
    for(index = 1; index <= count; ++index)
    {
        failed_allocation = allocation_calls + index;
        session = input_recording_session_create();
        failed_allocation = 0;
        CHECK(session == NULL);
        CHECK(!live_allocations);
    }
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_OK);
    CHECK(input_recording_session_destroy(NULL) == INPUT_SESSION_INVALID_ARGUMENT);
    memset(&output, 0xa6, sizeof(output));
    untouched = output;
    CHECK(input_recording_session_get_status(NULL, &output) == INPUT_SESSION_INVALID_ARGUMENT);
    CHECK(!memcmp(&output, &untouched, sizeof(output)));
    CHECK(input_recording_session_reset_live(NULL, controls, FIXTURE_PLAYER_COUNT, 1, 0) ==
        INPUT_SESSION_INVALID_ARGUMENT);
    CHECK(input_recording_session_start_recording(NULL, controls, FIXTURE_PLAYER_COUNT) ==
        INPUT_SESSION_INVALID_ARGUMENT);
    CHECK(input_recording_session_start_playback(NULL, controls, FIXTURE_PLAYER_COUNT, 1) ==
        INPUT_SESSION_INVALID_ARGUMENT);
    CHECK(input_recording_session_stop_recording(NULL) == INPUT_SESSION_INVALID_ARGUMENT);
    CHECK(input_recording_session_stop_playback(NULL) == INPUT_SESSION_INVALID_ARGUMENT);
    CHECK(input_recording_session_load(NULL, paths.source) == INPUT_SESSION_INVALID_ARGUMENT);
    CHECK(input_recording_session_save(NULL, paths.source) == INPUT_SESSION_INVALID_ARGUMENT);

    session = input_recording_session_create();
    CHECK(session != NULL);
    output = inspect(session);
    CHECK(output.mode == INPUT_SESSION_IDLE && output.recording_state == INPUT_RECORDING_EMPTY);
    CHECK(!output.record_count && !output.recovery_required && !output.backend_busy);
    CHECK(output.completion == INPUT_SESSION_COMPLETION_NONE);
    CHECK(input_recording_session_start_recording(session, NULL, FIXTURE_PLAYER_COUNT) ==
        INPUT_SESSION_INVALID_ARGUMENT);
    CHECK(inspect(session).last_result == INPUT_SESSION_INVALID_ARGUMENT);
    CHECK(inspect(session).last_result == INPUT_SESSION_INVALID_ARGUMENT);
    CHECK(input_recording_session_reset_live(session, controls, FIXTURE_PLAYER_COUNT, 1, 2) ==
        INPUT_SESSION_INVALID_ARGUMENT);
    CHECK(input_recording_session_start_playback(session, controls, 0, 1) ==
        INPUT_SESSION_INVALID_ARGUMENT);
    CHECK(input_recording_session_load(session, "") == INPUT_SESSION_INVALID_ARGUMENT);
    CHECK(input_recording_session_save(session, NULL) == INPUT_SESSION_INVALID_ARGUMENT);
    write_marker(paths.original);
    write_marker(paths.check);
    opens = open_calls;
    CHECK(input_recording_session_save(session, paths.original) == INPUT_SESSION_INVALID_STATE);
    CHECK(open_calls == opens);
    files_equal(paths.original, paths.check);

    backend.idle = 0;
    saved = session;
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_BUSY && session == saved);
    CHECK(input_recording_session_load(session, paths.invalid) == INPUT_SESSION_BUSY);
    CHECK(input_recording_session_save(session, paths.original) != INPUT_SESSION_OK);
    CHECK(open_calls == opens);
    CHECK(inspect(session).backend_busy);
    backend.idle = 1;
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_OK && !session);
    CHECK(!live_allocations);
    CHECK(!strcmp(input_recording_session_result_string(INPUT_SESSION_OK), "success"));
    CHECK(input_recording_session_result_string((e_input_recording_session_result)-100) != NULL);
}

static void recording_lifetime_contract(void)
{
    s_input_recording_session *session, *saved;
    s_input_recording_session_status status;
    const s_input_recording *owner;
    unsigned polls, resets, opens, stops;
    backend_reset();
    session = input_recording_session_create();
    CHECK(session != NULL);
    polls = backend.polls; resets = backend.resets;
    CHECK(input_recording_session_start_recording(session, controls, FIXTURE_PLAYER_COUNT) ==
        INPUT_SESSION_BACKEND_ERROR);
    CHECK(backend.polls == polls && backend.resets == resets);
    CHECK(inspect(session).recording_state == INPUT_RECORDING_EMPTY);
    CHECK(input_recording_session_reset_live(session, controls, FIXTURE_PLAYER_COUNT, 501, 1) ==
        INPUT_SESSION_OK);
    polls = backend.polls; resets = backend.resets;
    CHECK(input_recording_session_start_recording(session, controls, FIXTURE_PLAYER_COUNT) ==
        INPUT_SESSION_OK);
    CHECK(backend.polls == polls && backend.resets == resets);
    owner = backend.recording;
    status = inspect(session);
    CHECK(status.mode == INPUT_SESSION_RECORDING && status.recording_state == INPUT_RECORDING_ACTIVE);
    CHECK(status.first_tick_id == FIXTURE_FIRST_TICK && status.context_id == FIXTURE_FIRST_CONTEXT + 1);
    CHECK(status.world_time == 501 && status.player_count == FIXTURE_PLAYER_COUNT);
    CHECK(status.relative_mouse_supported);
    begin_tick(501, 4);
    CHECK(input_recording_session_stop_recording(session) == INPUT_SESSION_PENDING);
    status = inspect(session);
    CHECK(status.mode == INPUT_SESSION_STOPPING && status.backend_busy);
    CHECK(status.last_result == INPUT_SESSION_PENDING && status.record_count == 0);
    CHECK(backend.recording == owner && owner->staged_valid && owner->stop_requested);
    CHECK(allocation_alive(owner));
    saved = session; opens = open_calls;
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_BUSY && session == saved);
    CHECK(input_recording_session_save(session, paths.check) == INPUT_SESSION_BUSY);
    CHECK(input_recording_session_load(session, paths.invalid) == INPUT_SESSION_BUSY);
    CHECK(open_calls == opens && allocation_alive(owner));
    finish_tick(INPUT_TICK_ADVANCED, 507);
    status = inspect(session);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.recording_state == INPUT_RECORDING_STOPPED);
    CHECK(status.completion == INPUT_SESSION_COMPLETION_STOPPED && status.record_count == 1);
    CHECK(owner->records[0].completion.world_time == 507);
    CHECK(!backend.recording && !status.backend_busy && !status.recovery_required);
    stops = backend.record_stops;
    CHECK(input_recording_session_stop_recording(session) == INPUT_SESSION_OK);
    CHECK(backend.record_stops == stops);
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_OK && !session);
    CHECK(!live_allocations);
}

static void observer_failure_contract(void)
{
    s_input_recording_session *session;
    s_input_recording_session_status status;
    unsigned opens;
    backend_reset();
    session = input_recording_session_create();
    CHECK(session != NULL);
    CHECK(input_recording_session_reset_live(session, controls, FIXTURE_PLAYER_COUNT, 600, 0) ==
        INPUT_SESSION_OK);
    CHECK(input_recording_session_start_recording(session, controls, FIXTURE_PLAYER_COUNT) ==
        INPUT_SESSION_OK);
    begin_tick(600, 4);
    finish_tick(INPUT_TICK_ADVANCED, 601);
    backend.fail_capture = 1;
    begin_tick(601, 5);
    backend.fail_capture = 0;
    CHECK(!backend.recording && !backend.source_failed);
    finish_tick(INPUT_TICK_ADVANCED, 602);
    status = inspect(session);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.recording_state == INPUT_RECORDING_FAILED);
    CHECK(status.completion == INPUT_SESSION_COMPLETION_FAILED && status.record_count == 1);
    CHECK(!status.recovery_required);
    opens = open_calls;
    CHECK(input_recording_session_save(session, paths.check) == INPUT_SESSION_INVALID_STATE);
    CHECK(open_calls == opens);
    CHECK(input_recording_session_start_playback(session, controls, FIXTURE_PLAYER_COUNT, 600) ==
        INPUT_SESSION_INVALID_STATE);
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_OK);
    CHECK(!live_allocations);
}

static void playback_lifetime_contract(void)
{
    s_input_recording_session *session, *saved;
    s_input_recording_session_status status;
    s_input_tick_view view = {0};
    const s_input_recording *owner;
    unsigned polls, opens;
    backend_reset();
    session = make_recording(700, 2);
    owner = backend.last_recording;
    CHECK(input_recording_session_start_playback(session, controls, FIXTURE_PLAYER_COUNT, 701) ==
        INPUT_SESSION_BACKEND_ERROR);
    CHECK(inspect(session).record_count == 2);
    polls = backend.polls;
    CHECK(input_recording_session_start_playback(session, controls, FIXTURE_PLAYER_COUNT, 700) ==
        INPUT_SESSION_OK);
    CHECK(backend.polls == polls);
    status = inspect(session);
    CHECK(status.mode == INPUT_SESSION_PLAYBACK && status.playback_result == INPUT_REPLAY_READY);
    CHECK(status.completion == INPUT_SESSION_COMPLETION_NONE && !status.playback_index);
    begin_tick(700, 0);
    CHECK(inspect(session).backend_busy);
    CHECK(input_recording_session_stop_playback(session) == INPUT_SESSION_BUSY);
    finish_tick(INPUT_TICK_ADVANCED, 701);
    CHECK(inspect(session).playback_index == 1);
    begin_tick(701, 0);
    finish_tick(INPUT_TICK_ADVANCED, 702);
    status = inspect(session);
    CHECK(status.mode == INPUT_SESSION_PLAYBACK && status.playback_result == INPUT_REPLAY_EOF);
    CHECK(status.playback_index == 2 && status.completion == INPUT_SESSION_COMPLETION_EOF);
    CHECK(backend.selected && backend.replay.recording == owner && allocation_alive(owner));
    saved = session; opens = open_calls;
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_BUSY && session == saved);
    CHECK(input_recording_session_load(session, paths.invalid) == INPUT_SESSION_BUSY);
    CHECK(input_recording_session_save(session, paths.check) == INPUT_SESSION_BUSY);
    CHECK(open_calls == opens && backend.polls == polls);
    CHECK(input_recording_session_stop_playback(session) == INPUT_SESSION_OK);
    status = inspect(session);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.completion == INPUT_SESSION_COMPLETION_EOF);
    CHECK(!backend.selected && backend.polls == polls + 1);

    CHECK(input_recording_session_start_playback(session, controls, FIXTURE_PLAYER_COUNT, 700) ==
        INPUT_SESSION_OK);
    CHECK(input_replay_begin(&backend.replay, 999, &view) == INPUT_REPLAY_ERROR);
    polls = backend.polls;
    status = inspect(session);
    CHECK(status.mode == INPUT_SESSION_PLAYBACK && status.playback_result == INPUT_REPLAY_ERROR);
    CHECK(status.completion == INPUT_SESSION_COMPLETION_FAILED && backend.selected);
    CHECK(backend.polls == polls && allocation_alive(owner));
    CHECK(input_recording_session_stop_playback(session) == INPUT_SESSION_OK);
    CHECK(inspect(session).completion == INPUT_SESSION_COMPLETION_FAILED);
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_OK);
    CHECK(!live_allocations);
}

static void playback_return_recovery_contract(void)
{
    s_input_recording_session *session;
    s_input_recording_session_status status;
    unsigned stops, polls, starts;
    backend_reset();
    session = make_recording(800, 1);
    CHECK(input_recording_session_start_playback(session, controls, FIXTURE_PLAYER_COUNT, 800) ==
        INPUT_SESSION_OK);
    backend.fail_return_before = 1;
    CHECK(input_recording_session_stop_playback(session) == INPUT_SESSION_BACKEND_ERROR);
    CHECK(inspect(session).mode == INPUT_SESSION_PLAYBACK && backend.selected);
    backend.fail_return_before = 0;
    backend.fail_return_after = 1;
    CHECK(input_recording_session_stop_playback(session) == INPUT_SESSION_BACKEND_ERROR);
    status = inspect(session);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.recovery_required);
    CHECK(status.completion == INPUT_SESSION_COMPLETION_FAILED);
    CHECK(status.last_result == INPUT_SESSION_BACKEND_ERROR && !backend.selected);
    stops = backend.play_stops; polls = backend.polls; starts = backend.play_starts;
    CHECK(input_recording_session_stop_playback(session) == INPUT_SESSION_BACKEND_ERROR);
    CHECK(backend.play_stops == stops && backend.polls == polls);
    CHECK(input_recording_session_start_playback(session, controls, FIXTURE_PLAYER_COUNT, 800) ==
        INPUT_SESSION_BACKEND_ERROR);
    CHECK(input_recording_session_start_recording(session, controls, FIXTURE_PLAYER_COUNT) ==
        INPUT_SESSION_BACKEND_ERROR);
    CHECK(backend.play_starts == starts && backend.polls == polls);
    backend.fail_return_after = 0;
    backend.fail_reset = 1;
    CHECK(input_recording_session_reset_live(session, controls, FIXTURE_PLAYER_COUNT, 800, 1) ==
        INPUT_SESSION_BACKEND_ERROR);
    CHECK(inspect(session).recovery_required);
    backend.fail_reset = 0;
    CHECK(input_recording_session_reset_live(session, controls, FIXTURE_PLAYER_COUNT, 800, 1) ==
        INPUT_SESSION_OK);
    status = inspect(session);
    CHECK(!status.recovery_required && status.record_count == 1);
    CHECK(status.completion == INPUT_SESSION_COMPLETION_FAILED);

    CHECK(input_recording_session_start_playback(session, controls, FIXTURE_PLAYER_COUNT, 800) ==
        INPUT_SESSION_OK);
    begin_tick(800, 0);
    finish_tick(INPUT_TICK_ADVANCED, 801);
    CHECK(inspect(session).completion == INPUT_SESSION_COMPLETION_EOF);
    backend.fail_return_after = 1;
    CHECK(input_recording_session_stop_playback(session) == INPUT_SESSION_BACKEND_ERROR);
    status = inspect(session);
    CHECK(status.recovery_required && status.completion == INPUT_SESSION_COMPLETION_EOF);
    CHECK(input_recording_session_stop_playback(session) == INPUT_SESSION_BACKEND_ERROR);
    CHECK(inspect(session).completion == INPUT_SESSION_COMPLETION_EOF);
    backend.fail_return_after = 0;
    CHECK(input_recording_session_reset_live(session, controls, FIXTURE_PLAYER_COUNT, 800, 1) ==
        INPUT_SESSION_OK);
    CHECK(inspect(session).completion == INPUT_SESSION_COMPLETION_EOF);
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_OK);
    CHECK(!live_allocations);
}

static void empty_retired_and_aborted_contract(void)
{
    s_input_recording_session *session, *saved;
    s_input_recording_session_status status;
    const s_input_recording *owner;
    unsigned polls;
    backend_reset();
    session = make_recording(850, 0);
    polls = backend.polls;
    CHECK(input_recording_session_start_playback(session, controls, FIXTURE_PLAYER_COUNT, 850) ==
        INPUT_SESSION_OK);
    status = inspect(session);
    CHECK(status.mode == INPUT_SESSION_PLAYBACK && status.playback_result == INPUT_REPLAY_EOF);
    CHECK(status.completion == INPUT_SESSION_COMPLETION_EOF && !status.record_count);
    CHECK(backend.selected && backend.polls == polls);
    CHECK(input_recording_session_stop_playback(session) == INPUT_SESSION_OK);

    CHECK(input_recording_session_reset_live(session, controls, FIXTURE_PLAYER_COUNT, 860, 0) ==
        INPUT_SESSION_OK);
    CHECK(input_recording_session_start_recording(session, controls, FIXTURE_PLAYER_COUNT) ==
        INPUT_SESSION_OK);
    begin_tick(860, 4);
    finish_tick(INPUT_TICK_CONTEXT_RETIRED, 860);
    CHECK(inspect(session).record_count == 1);
    CHECK(input_recording_session_start_playback(session, controls, FIXTURE_PLAYER_COUNT, 860) ==
        INPUT_SESSION_OK);
    begin_tick(860, 0);
    backend.current = 0;
    status = inspect(session);
    CHECK(status.backend_busy && status.playback_result == INPUT_REPLAY_READY);
    CHECK(status.completion == INPUT_SESSION_COMPLETION_NONE);
    finish_tick(INPUT_TICK_CONTEXT_RETIRED, 860);
    status = inspect(session);
    CHECK(status.playback_result == INPUT_REPLAY_EOF && status.completion == INPUT_SESSION_COMPLETION_EOF);
    CHECK(input_recording_session_stop_playback(session) == INPUT_SESSION_OK);

    CHECK(input_recording_session_reset_live(session, controls, FIXTURE_PLAYER_COUNT, 870, 0) ==
        INPUT_SESSION_OK);
    CHECK(input_recording_session_start_recording(session, controls, FIXTURE_PLAYER_COUNT) ==
        INPUT_SESSION_OK);
    owner = backend.recording;
    begin_tick(870, 4);
    CHECK(input_recording_session_stop_recording(session) == INPUT_SESSION_PENDING);
    CHECK(input_recording_abort(backend.recording));
    backend.idle = 1;
    /* A backend can retain its observer pointer until the aborted admission
     * finishes its own detach. Data state alone must not permit destruction. */
    status = inspect(session);
    CHECK(status.recording_state == INPUT_RECORDING_STOPPED && status.mode == INPUT_SESSION_STOPPING);
    CHECK(!status.record_count && backend.recording == owner && allocation_alive(owner));
    saved = session;
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_BUSY && session == saved);
    CHECK(input_recording_session_save(session, paths.check) == INPUT_SESSION_BUSY);
    CHECK(input_recording_session_stop_recording(session) == INPUT_SESSION_OK);
    status = inspect(session);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.completion == INPUT_SESSION_COMPLETION_STOPPED);
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_OK);
    CHECK(!live_allocations);
}

static void replay_observer_contract(void)
{
    s_input_recording_session *source, *observer;
    const s_input_recording *source_owner;
    unsigned polls, resets, stops;
    backend_reset();
    source = make_recording(900, 2);
    CHECK(input_recording_session_save(source, paths.source) == INPUT_SESSION_OK);
    observer = input_recording_session_create();
    CHECK(observer != NULL);
    CHECK(input_recording_session_start_playback(source, controls, FIXTURE_PLAYER_COUNT, 900) ==
        INPUT_SESSION_OK);
    source_owner = backend.replay.recording;
    polls = backend.polls; resets = backend.resets;
    CHECK(input_recording_session_start_recording(observer, controls, FIXTURE_PLAYER_COUNT) ==
        INPUT_SESSION_OK);
    CHECK(backend.recording != source_owner && backend.replay.recording == source_owner);
    CHECK(backend.polls == polls && backend.resets == resets);
    CHECK(input_recording_session_stop_playback(source) == INPUT_SESSION_BUSY);
    begin_tick(900, 0);
    finish_tick(INPUT_TICK_ADVANCED, 901);
    begin_tick(901, 0);
    finish_tick(INPUT_TICK_ADVANCED, 902);
    CHECK(inspect(source).playback_result == INPUT_REPLAY_EOF);
    CHECK(inspect(observer).mode == INPUT_SESSION_RECORDING);
    stops = backend.play_stops;
    CHECK(input_recording_session_stop_playback(source) == INPUT_SESSION_BUSY);
    CHECK(backend.play_stops == stops);
    CHECK(input_recording_session_stop_recording(observer) == INPUT_SESSION_OK);
    CHECK(input_recording_session_save(observer, paths.check) == INPUT_SESSION_OK);
    files_equal(paths.source, paths.check);
    CHECK(input_recording_session_stop_playback(source) == INPUT_SESSION_OK);
    CHECK(input_recording_session_destroy(&observer) == INPUT_SESSION_OK);
    CHECK(input_recording_session_destroy(&source) == INPUT_SESSION_OK);
    CHECK(!live_allocations);
}

static void detached_and_foreign_owner_contract(void)
{
    s_input_recording_session *first, *foreign;
    s_input_recording_session_status status;
    const s_input_recording *foreign_owner;
    unsigned stops, resets, polls;
    backend_reset();
    first = make_recording(1000, 1);
    foreign = make_recording(2000, 1);
    foreign_owner = backend.last_recording;
    CHECK(input_recording_session_start_playback(first, controls, FIXTURE_PLAYER_COUNT, 1000) ==
        INPUT_SESSION_OK);
    /* A lower-level caller replaces the selected source before this manager
     * observes a terminal result. Identity checks must protect the newcomer. */
    CHECK(control_start_input_playback(foreign_owner, controls, FIXTURE_PLAYER_COUNT, 2000));
    status = inspect(first);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.completion == INPUT_SESSION_COMPLETION_INTERRUPTED);
    stops = backend.play_stops; resets = backend.resets; polls = backend.polls;
    CHECK(input_recording_session_stop_playback(first) == INPUT_SESSION_BUSY);
    CHECK(input_recording_session_reset_live(first, controls, FIXTURE_PLAYER_COUNT, 1000, 1) ==
        INPUT_SESSION_BUSY);
    CHECK(backend.play_stops == stops && backend.resets == resets && backend.polls == polls);
    CHECK(backend.replay.recording == foreign_owner);
    CHECK(input_recording_session_save(first, paths.check) == INPUT_SESSION_OK);
    CHECK(input_recording_session_load(first, paths.check) == INPUT_SESSION_OK);
    CHECK(backend.replay.recording == foreign_owner && backend.polls == polls);
    CHECK(input_recording_session_destroy(&first) == INPUT_SESSION_OK);
    CHECK(backend.replay.recording == foreign_owner);
    CHECK(control_stop_input_playback());

    CHECK(input_recording_session_start_playback(foreign, controls, FIXTURE_PLAYER_COUNT, 2000) ==
        INPUT_SESSION_OK);
    begin_tick(2000, 0);
    finish_tick(INPUT_TICK_ADVANCED, 2001);
    detach_backend(); /* No status query observed the cursor's EOF. */
    status = inspect(foreign);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.completion == INPUT_SESSION_COMPLETION_INTERRUPTED);
    CHECK(input_recording_session_start_playback(foreign, controls, FIXTURE_PLAYER_COUNT, 2000) ==
        INPUT_SESSION_OK);
    begin_tick(2000, 0);
    finish_tick(INPUT_TICK_ADVANCED, 2001);
    CHECK(inspect(foreign).completion == INPUT_SESSION_COMPLETION_EOF);
    detach_backend();
    CHECK(inspect(foreign).completion == INPUT_SESSION_COMPLETION_EOF);

    first = input_recording_session_create();
    CHECK(first != NULL);
    CHECK(input_recording_session_reset_live(foreign, controls, FIXTURE_PLAYER_COUNT, 3000, 0) ==
        INPUT_SESSION_OK);
    CHECK(input_recording_session_start_recording(foreign, controls, FIXTURE_PLAYER_COUNT) ==
        INPUT_SESSION_OK);
    stops = backend.record_stops;
    CHECK(input_recording_session_stop_recording(first) == INPUT_SESSION_BUSY);
    CHECK(backend.record_stops == stops);
    CHECK(input_recording_session_destroy(&first) == INPUT_SESSION_OK);
    CHECK(control_stop_input_recording());
    status = inspect(foreign);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.completion == INPUT_SESSION_COMPLETION_STOPPED);
    CHECK(input_recording_session_destroy(&foreign) == INPUT_SESSION_OK);
    CHECK(!live_allocations);
}

static void owner_unchanged(s_input_recording_session *session,
    const s_input_recording *owner, const s_input_recording *saved)
{
    s_input_recording_session_status status = inspect(session);
    CHECK(allocation_alive(owner));
    CHECK(!memcmp(owner, saved, sizeof(*saved)));
    CHECK(status.record_count == saved->record_count);
    CHECK(status.world_time == saved->descriptor.world_time);
    CHECK(status.recording_state == saved->state);
}

static void file_lifecycle_contract(void)
{
    s_input_recording_session *source, *destination;
    s_input_recording_session_status status;
    const s_input_recording *owner;
    s_input_recording saved;
    size_t live;
    unsigned opens, closes, polls, writes, flushes;
    backend_reset();
    source = make_recording(4000, 2);
    polls = backend.polls;
    opens = open_calls; closes = close_calls;
    CHECK(input_recording_session_save(source, paths.source) == INPUT_SESSION_OK);
    CHECK(open_calls == opens + 1 && close_calls == closes + 1 && !manager_stream);
    CHECK(backend.polls == polls);
    CHECK(input_recording_session_destroy(&source) == INPUT_SESSION_OK);

    destination = make_recording(5000, 1);
    owner = backend.last_recording;
    saved = *owner;
    CHECK(input_recording_session_save(destination, paths.original) == INPUT_SESSION_OK);
    live = live_allocations;
    polls = backend.polls;
    opens = open_calls; closes = close_calls;
    fail_open = 1;
    CHECK(input_recording_session_load(destination, paths.source) == INPUT_SESSION_FILE_ERROR);
    fail_open = 0;
    CHECK(open_calls == opens + 1 && close_calls == closes && !manager_stream);
    CHECK(live_allocations == live);
    CHECK(inspect(destination).file_status == INPUT_RECORDING_FILE_IO_ERROR);
    owner_unchanged(destination, owner, &saved);

    opens = open_calls; closes = close_calls;
    CHECK(input_recording_session_load(destination, paths.missing) == INPUT_SESSION_FILE_ERROR);
    CHECK(open_calls == opens + 1 && close_calls == closes && !manager_stream);
    CHECK(inspect(destination).file_status == INPUT_RECORDING_FILE_IO_ERROR);
    owner_unchanged(destination, owner, &saved);
    CHECK(live_allocations == live);

    closes = close_calls;
    CHECK(input_recording_session_load(destination, paths.invalid) == INPUT_SESSION_FILE_ERROR);
    CHECK(close_calls == closes + 1 && !manager_stream);
    CHECK(inspect(destination).file_status == INPUT_RECORDING_FILE_TRUNCATED);
    owner_unchanged(destination, owner, &saved);
    CHECK(live_allocations == live);

    close_observer = destination;
    close_owner = owner;
    close_world = 5000;
    close_records = 1;
    fail_close = 1;
    closes = close_calls;
    CHECK(input_recording_session_load(destination, paths.source) == INPUT_SESSION_FILE_ERROR);
    fail_close = 0;
    CHECK(close_calls == closes + 1 && !manager_stream);
    status = inspect(destination);
    CHECK(status.file_status == INPUT_RECORDING_FILE_IO_ERROR && status.last_result == INPUT_SESSION_FILE_ERROR);
    owner_unchanged(destination, owner, &saved);
    CHECK(live_allocations == live);
    close_observer = NULL;
    close_owner = NULL;
    CHECK(input_recording_session_save(destination, paths.check) == INPUT_SESSION_OK);
    files_equal(paths.original, paths.check);

    fail_open = 1;
    closes = close_calls;
    CHECK(input_recording_session_save(destination, paths.check) == INPUT_SESSION_FILE_ERROR);
    fail_open = 0;
    CHECK(close_calls == closes && !manager_stream);
    CHECK(inspect(destination).file_status == INPUT_RECORDING_FILE_IO_ERROR);
    owner_unchanged(destination, owner, &saved);

    writes = write_calls; closes = close_calls;
    fail_write = 1;
    CHECK(input_recording_session_save(destination, paths.check) == INPUT_SESSION_FILE_ERROR);
    fail_write = 0;
    CHECK(write_calls > writes && close_calls == closes + 1 && !manager_stream);
    CHECK(inspect(destination).file_status == INPUT_RECORDING_FILE_IO_ERROR);
    owner_unchanged(destination, owner, &saved);

    flushes = flush_calls; closes = close_calls;
    fail_flush = 1;
    CHECK(input_recording_session_save(destination, paths.check) == INPUT_SESSION_FILE_ERROR);
    fail_flush = 0;
    CHECK(flush_calls > flushes && close_calls == closes + 1 && !manager_stream);
    CHECK(inspect(destination).file_status == INPUT_RECORDING_FILE_IO_ERROR);
    owner_unchanged(destination, owner, &saved);

    closes = close_calls;
    fail_close = 1;
    CHECK(input_recording_session_save(destination, paths.check) == INPUT_SESSION_FILE_ERROR);
    fail_close = 0;
    CHECK(close_calls == closes + 1 && !manager_stream);
    CHECK(inspect(destination).file_status == INPUT_RECORDING_FILE_IO_ERROR);
    owner_unchanged(destination, owner, &saved);
    CHECK(live_allocations == live && backend.polls == polls);

    /* Inspect from the actual close call: even a successful decode still
     * belongs to temporary ownership until its source stream closes. */
    close_observer = destination;
    close_owner = owner;
    CHECK(input_recording_session_load(destination, paths.source) == INPUT_SESSION_OK);
    close_observer = NULL;
    close_owner = NULL;
    status = inspect(destination);
    CHECK(status.mode == INPUT_SESSION_IDLE && status.recording_state == INPUT_RECORDING_STOPPED);
    CHECK(status.world_time == 4000 && status.record_count == 2);
    CHECK(status.file_status == INPUT_RECORDING_FILE_OK && status.last_result == INPUT_SESSION_OK);
    CHECK(status.completion == INPUT_SESSION_COMPLETION_NONE && !backend.selected);
    CHECK(backend.polls == polls && !manager_stream);
    CHECK(!allocation_alive(owner));
    CHECK(input_recording_session_save(destination, paths.check) == INPUT_SESSION_OK);
    files_equal(paths.source, paths.check);
    CHECK(input_recording_session_start_playback(destination, controls, FIXTURE_PLAYER_COUNT, 4000) ==
        INPUT_SESSION_OK);
    CHECK(backend.replay.recording != owner);
    begin_tick(4000, 0);
    finish_tick(INPUT_TICK_ADVANCED, 4001);
    begin_tick(4001, 0);
    finish_tick(INPUT_TICK_ADVANCED, 4002);
    CHECK(inspect(destination).playback_result == INPUT_REPLAY_EOF);
    CHECK(input_recording_session_stop_playback(destination) == INPUT_SESSION_OK);
    CHECK(input_recording_session_destroy(&destination) == INPUT_SESSION_OK);
    CHECK(!live_allocations);
}

static void load_allocation_failure_contract(void)
{
    s_input_recording_session *probe, *destination;
    s_input_recording_session_status status;
    const s_input_recording *owner;
    s_input_recording saved;
    size_t start, calls, failure, live;
    unsigned polls;
    backend_reset();
    probe = input_recording_session_create();
    CHECK(probe != NULL);
    start = allocation_calls;
    CHECK(input_recording_session_load(probe, paths.source) == INPUT_SESSION_OK);
    calls = allocation_calls - start;
    CHECK(calls > 0);
    CHECK(input_recording_session_destroy(&probe) == INPUT_SESSION_OK);

    destination = make_recording(6000, 1);
    owner = backend.last_recording;
    saved = *owner;
    CHECK(input_recording_session_save(destination, paths.original) == INPUT_SESSION_OK);
    live = live_allocations;
    polls = backend.polls;
    for(failure = 1; failure <= calls; ++failure)
    {
        e_input_recording_session_result result;
        failed_allocation = allocation_calls + failure;
        result = input_recording_session_load(destination, paths.source);
        failed_allocation = 0;
        CHECK(result == INPUT_SESSION_FILE_ERROR || result == INPUT_SESSION_OUT_OF_MEMORY);
        status = inspect(destination);
        CHECK(status.file_status == INPUT_RECORDING_FILE_OUT_OF_MEMORY);
        CHECK(status.last_result == result);
        CHECK(!manager_stream && live_allocations == live);
        owner_unchanged(destination, owner, &saved);
        CHECK(input_recording_session_save(destination, paths.check) == INPUT_SESSION_OK);
        files_equal(paths.original, paths.check);
    }
    CHECK(backend.polls == polls);
    CHECK(input_recording_session_destroy(&destination) == INPUT_SESSION_OK);
    CHECK(!live_allocations);
}

static void attachment_allocation_failure_contract(void)
{
    s_input_recording_session *probe, *session;
    const s_input_recording *owner;
    s_input_recording saved;
    size_t start, calls, failure, live;
    unsigned polls, resets;
    backend_reset();
    probe = input_recording_session_create();
    CHECK(probe != NULL);
    CHECK(input_recording_session_reset_live(probe, controls, FIXTURE_PLAYER_COUNT, 7000, 0) ==
        INPUT_SESSION_OK);
    start = allocation_calls;
    CHECK(input_recording_session_start_recording(probe, controls, FIXTURE_PLAYER_COUNT) ==
        INPUT_SESSION_OK);
    calls = allocation_calls - start;
    CHECK(calls > 0);
    CHECK(input_recording_session_stop_recording(probe) == INPUT_SESSION_OK);
    CHECK(input_recording_session_destroy(&probe) == INPUT_SESSION_OK);

    session = make_recording(7100, 1);
    owner = backend.last_recording;
    saved = *owner;
    live = live_allocations;
    CHECK(input_recording_session_reset_live(session, controls, FIXTURE_PLAYER_COUNT, 7200, 0) ==
        INPUT_SESSION_OK);
    /* Explicit reset changed input context, but failed passive attachment
     * cannot discard the previously completed recording. */
    polls = backend.polls; resets = backend.resets;
    for(failure = 1; failure <= calls; ++failure)
    {
        failed_allocation = allocation_calls + failure;
        CHECK(input_recording_session_start_recording(session, controls, FIXTURE_PLAYER_COUNT) ==
            INPUT_SESSION_BACKEND_ERROR);
        failed_allocation = 0;
        CHECK(!backend.recording && live_allocations == live);
        owner_unchanged(session, owner, &saved);
        CHECK(inspect(session).last_result == INPUT_SESSION_BACKEND_ERROR);
    }
    CHECK(backend.polls == polls && backend.resets == resets);
    CHECK(input_recording_session_start_recording(session, controls, FIXTURE_PLAYER_COUNT) ==
        INPUT_SESSION_OK);
    CHECK(inspect(session).world_time == 7200 && inspect(session).record_count == 0);
    CHECK(input_recording_session_stop_recording(session) == INPUT_SESSION_OK);
    CHECK(input_recording_session_destroy(&session) == INPUT_SESSION_OK);
    CHECK(!live_allocations);
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    paths.source = make_path(argv[1], "source.obortick");
    paths.original = make_path(argv[1], "original.obortick");
    paths.check = make_path(argv[1], "check.obortick");
    paths.invalid = make_path(argv[1], "invalid.obortick");
    paths.missing = make_path(argv[1], "missing.obortick");
    write_marker(paths.invalid);
    creation_and_arguments_contract();
    recording_lifetime_contract();
    observer_failure_contract();
    playback_lifetime_contract();
    playback_return_recovery_contract();
    empty_retired_and_aborted_contract();
    replay_observer_contract();
    detached_and_foreign_owner_contract();
    file_lifecycle_contract();
    load_allocation_failure_contract();
    attachment_allocation_failure_contract();
    CHECK(!manager_stream && !backend.recording && !backend.selected);
    CHECK(!live_allocations && !allocations);
    CHECK(!failed_allocation && !fail_open && !fail_close && !fail_write && !fail_flush);
    free(paths.source);
    free(paths.original);
    free(paths.check);
    free(paths.invalid);
    free(paths.missing);
    printf("Input recording session tests passed: %u checks.\n", checks);
    return 0;
}
