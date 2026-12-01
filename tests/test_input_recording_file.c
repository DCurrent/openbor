/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * The wire fixture is independent of the codec's emitter and parser. Known
 * bytes, malformed files and injected failures test the external format,
 * while owned-source comparisons prove that decoding preserves replay input.
 */
#include "input_recording_file.h"

#include <assert.h>
#include <float.h>
#include <limits.h>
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
static size_t largest_allocation;
static size_t allocation_limit = SIZE_MAX;

/* Production translation units alone use these symbols. Always moving a
 * resized block makes accidental borrowed-pointer publication observable. */
void *fixture_realloc(void *pointer, size_t size)
{
    s_fixture_allocation *entry = allocations;
    void *replacement;
    ++allocation_calls;
    if(size > largest_allocation) largest_allocation = size;
    if(allocation_calls == failed_allocation || size > allocation_limit) return NULL;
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
    while(*link && (*link)->pointer != pointer) link = &(*link)->next;
    assert(*link);
    entry = *link;
    *link = entry->next;
    free(entry->pointer);
    free(entry);
    --live_allocations;
}

typedef enum e_fixture_io_fault
{
    FIXTURE_IO_NONE,
    FIXTURE_IO_READ,
    FIXTURE_IO_WRITE,
    FIXTURE_IO_GET_POSITION,
    FIXTURE_IO_SET_POSITION,
    FIXTURE_IO_CHARACTER,
    FIXTURE_IO_FLUSH
} e_fixture_io_fault;

static e_fixture_io_fault io_fault;
static size_t io_calls, failed_io;
static FILE *io_stream;
static int io_failed;
static int mutate_on_rewind;
static size_t mutation_offset;

static int fail_io(FILE *stream, e_fixture_io_fault operation)
{
    if(stream != io_stream || io_fault != operation) return 0;
    if(++io_calls != failed_io) return 0;
    io_failed = 1;
    return 1;
}

size_t fixture_fread(void *destination, size_t size, size_t count, FILE *stream)
{
    if(fail_io(stream, FIXTURE_IO_READ))
    {
        if(size && count && size * count > 1)
        {
            size_t partial = size * count / 2;
            CHECK(fread(destination, 1, partial, stream) == partial);
        }
        return 0;
    }
    return fread(destination, size, count, stream);
}

size_t fixture_fwrite(const void *source, size_t size, size_t count, FILE *stream)
{
    if(fail_io(stream, FIXTURE_IO_WRITE))
    {
        if(size && count && size * count > 1)
        {
            size_t partial = size * count / 2;
            CHECK(fwrite(source, 1, partial, stream) == partial);
        }
        return 0;
    }
    return fwrite(source, size, count, stream);
}

int fixture_fgetpos(FILE *stream, fpos_t *position)
{
    if(fail_io(stream, FIXTURE_IO_GET_POSITION)) return -1;
    return fgetpos(stream, position);
}

int fixture_fsetpos(FILE *stream, const fpos_t *position)
{
    int result;
    if(fail_io(stream, FIXTURE_IO_SET_POSITION)) return -1;
    result = fsetpos(stream, position);
    if(!result && stream == io_stream && mutate_on_rewind)
    {
        int byte;
        CHECK(mutation_offset <= LONG_MAX);
        CHECK(fseek(stream, (long)mutation_offset, SEEK_SET) == 0);
        byte = fgetc(stream);
        CHECK(byte != EOF);
        CHECK(fseek(stream, (long)mutation_offset, SEEK_SET) == 0);
        CHECK(fputc(byte ^ 1, stream) != EOF);
        CHECK(fflush(stream) == 0);
        CHECK(fsetpos(stream, position) == 0);
        mutate_on_rewind = 0;
    }
    return result;
}

int fixture_fgetc(FILE *stream)
{
    if(fail_io(stream, FIXTURE_IO_CHARACTER)) return EOF;
    return fgetc(stream);
}

int fixture_fflush(FILE *stream)
{
    if(fail_io(stream, FIXTURE_IO_FLUSH)) return EOF;
    return fflush(stream);
}

int fixture_ferror(FILE *stream)
{
    return (stream == io_stream && io_failed) || ferror(stream);
}

int fixture_feof(FILE *stream)
{
    return feof(stream);
}

static void reset_io(void)
{
    io_fault = FIXTURE_IO_NONE;
    io_calls = failed_io = 0;
    io_stream = NULL;
    io_failed = 0;
    mutate_on_rewind = 0;
    mutation_offset = 0;
}

typedef struct s_fixture_bytes
{
    unsigned char *data;
    size_t size;
    size_t capacity;
} s_fixture_bytes;

static void bytes_free(s_fixture_bytes *bytes)
{
    free(bytes->data);
    memset(bytes, 0, sizeof(*bytes));
}

static void bytes_append(s_fixture_bytes *bytes, const void *source, size_t count)
{
    size_t capacity;
    unsigned char *replacement;
    CHECK(count <= SIZE_MAX - bytes->size);
    if(bytes->size + count > bytes->capacity)
    {
        capacity = bytes->size + count;
        replacement = realloc(bytes->data, capacity);
        CHECK(replacement != NULL);
        bytes->data = replacement;
        bytes->capacity = capacity;
    }
    memcpy(bytes->data + bytes->size, source, count);
    bytes->size += count;
}

static void bytes_u32(s_fixture_bytes *bytes, uint32_t value)
{
    unsigned char encoded[4];
    unsigned index;
    for(index = 0; index < sizeof(encoded); ++index)
        encoded[index] = (unsigned char)(value >> (index * CHAR_BIT));
    bytes_append(bytes, encoded, sizeof(encoded));
}

static void bytes_u64(s_fixture_bytes *bytes, uint64_t value)
{
    unsigned char encoded[8];
    unsigned index;
    for(index = 0; index < sizeof(encoded); ++index)
        encoded[index] = (unsigned char)(value >> (index * CHAR_BIT));
    bytes_append(bytes, encoded, sizeof(encoded));
}

static void put_u32(s_fixture_bytes *bytes, size_t offset, uint32_t value)
{
    unsigned index;
    CHECK(offset <= bytes->size && bytes->size - offset >= 4);
    for(index = 0; index < 4; ++index)
        bytes->data[offset + index] = (unsigned char)(value >> (index * CHAR_BIT));
}

static void put_u64(s_fixture_bytes *bytes, size_t offset, uint64_t value)
{
    unsigned index;
    CHECK(offset <= bytes->size && bytes->size - offset >= 8);
    for(index = 0; index < 8; ++index)
        bytes->data[offset + index] = (unsigned char)(value >> (index * CHAR_BIT));
}

static uint64_t get_u64(const s_fixture_bytes *bytes, size_t offset)
{
    uint64_t value = 0;
    unsigned index;
    CHECK(offset <= bytes->size && bytes->size - offset >= 8);
    for(index = 0; index < 8; ++index)
        value |= (uint64_t)bytes->data[offset + index] << (index * CHAR_BIT);
    return value;
}

static uint32_t get_u32(const s_fixture_bytes *bytes, size_t offset)
{
    uint32_t value = 0;
    unsigned index;
    CHECK(offset <= bytes->size && bytes->size - offset >= 4);
    for(index = 0; index < 4; ++index)
        value |= (uint32_t)bytes->data[offset + index] << (index * CHAR_BIT);
    return value;
}

static s_fixture_bytes bytes_copy(const s_fixture_bytes *source)
{
    s_fixture_bytes copy = {0};
    bytes_append(&copy, source->data, source->size);
    return copy;
}

static FILE *bytes_stream(const unsigned char *data, size_t size)
{
    FILE *stream = tmpfile();
    CHECK(stream != NULL);
    if(size) CHECK(fwrite(data, 1, size, stream) == size);
    CHECK(fseek(stream, 0, SEEK_SET) == 0);
    return stream;
}

static s_fixture_bytes stream_bytes(FILE *stream)
{
    s_fixture_bytes bytes = {0};
    long length;
    CHECK(fflush(stream) == 0);
    CHECK(fseek(stream, 0, SEEK_END) == 0);
    length = ftell(stream);
    CHECK(length >= 0);
    bytes.size = bytes.capacity = (size_t)length;
    if(length)
    {
        bytes.data = malloc(bytes.size);
        CHECK(bytes.data != NULL);
        CHECK(fseek(stream, 0, SEEK_SET) == 0);
        CHECK(fread(bytes.data, 1, bytes.size, stream) == bytes.size);
    }
    return bytes;
}

typedef struct s_saved_owned
{
    const void *pointer;
    size_t size;
    void *bytes;
    struct s_saved_owned *next;
} s_saved_owned;

typedef struct s_saved_recording
{
    s_input_recording metadata;
    s_saved_owned *owned;
} s_saved_recording;

static void save_owned(s_saved_recording *saved, const void *pointer, size_t size)
{
    s_saved_owned *entry;
    if(!size) return;
    entry = malloc(sizeof(*entry));
    CHECK(entry != NULL);
    entry->bytes = malloc(size);
    CHECK(entry->bytes != NULL);
    memcpy(entry->bytes, pointer, size);
    entry->pointer = pointer;
    entry->size = size;
    entry->next = saved->owned;
    saved->owned = entry;
}

static void save_packet(s_saved_recording *saved, const s_input_tick_packet *packet)
{
    save_owned(saved, packet->frame.events,
        packet->frame.event_capacity * sizeof(*packet->frame.events));
    save_owned(saved, packet->frame.observations,
        packet->frame.observation_capacity * sizeof(*packet->frame.observations));
    save_owned(saved, packet->fences, packet->fence_capacity * sizeof(*packet->fences));
}

static s_saved_recording save_recording(const s_input_recording *recording)
{
    s_saved_recording saved = {0};
    size_t index;
    saved.metadata = *recording;
    save_owned(&saved, recording->descriptor.players,
        recording->descriptor.player_count * sizeof(*recording->descriptor.players));
    save_owned(&saved, recording->records,
        recording->record_capacity * sizeof(*recording->records));
    for(index = 0; index < recording->record_count; ++index)
        save_packet(&saved, &recording->records[index].packet);
    save_packet(&saved, &recording->staged.packet);
    return saved;
}

static void check_recording_unchanged(const s_input_recording *recording,
    const s_saved_recording *saved)
{
    const s_saved_owned *entry;
    CHECK(memcmp(recording, &saved->metadata, sizeof(*recording)) == 0);
    for(entry = saved->owned; entry; entry = entry->next)
        CHECK(memcmp(entry->pointer, entry->bytes, entry->size) == 0);
}

static void free_saved_recording(s_saved_recording *saved)
{
    s_saved_owned *entry;
    while((entry = saved->owned))
    {
        saved->owned = entry->next;
        free(entry->bytes);
        free(entry);
    }
}

static void make_descriptor(s_input_recording_descriptor *descriptor, size_t players)
{
    size_t player;
    int binding;
    input_recording_descriptor_init(descriptor);
    CHECK(input_recording_descriptor_resize(descriptor, players));
    descriptor->baseline.focused = 1;
    descriptor->baseline.controllers_enabled = 1;
    descriptor->baseline.keyboard[9] = descriptor->baseline.keyboard_suppressed[9] = 1;
    descriptor->baseline.controllers[2] = UINT64_C(0x8000000000000001);
    descriptor->baseline.touch = UINT64_C(1) << 61;
    descriptor->baseline.ticks = UINT64_C(0x0102030405060708);
    descriptor->first_tick_id = 42;
    descriptor->context_id = UINT64_C(0x1112131415161718);
    descriptor->world_time = 200;
    descriptor->keyboard_owner = 0;
    descriptor->mouse_owner = (int)players - 1;
    descriptor->relative_mouse_supported = 1;
    for(binding = 0; binding < INPUT_RECORDING_BINDING_COUNT; ++binding)
        descriptor->default_settings[binding] = binding - 31;
    descriptor->default_settings[0] = INT32_MIN;
    descriptor->default_settings[1] = INT32_MAX;
    for(player = 0; player < players; ++player)
    {
        descriptor->players[player].processing = INPUT_PROCESS_ALL;
        descriptor->players[player].text_enabled = player == 0;
        descriptor->players[player].mouse_relative = player == players - 1;
        descriptor->players[player].cursor_visible = player != players - 1;
        for(binding = 0; binding < INPUT_RECORDING_BINDING_COUNT; ++binding)
            descriptor->players[player].settings[binding] = (int)player * 100 + binding - 70;
    }
    CHECK(input_recording_descriptor_valid(descriptor));
}

static size_t append_observation(s_input_frame *frame, s_input_observation *observation,
    int player)
{
    size_t index = INPUT_FRAME_OBSERVATION_NONE;
    CHECK(input_frame_append_observation(frame, observation, &index));
    if(player >= 0)
        CHECK(input_frame_append_linked(frame, player,
            &frame->observations[index].data.event, index));
    return index;
}

static void make_packet(s_input_tick_packet *packet)
{
    s_input_observation source = {0};
    size_t index;
    memset(packet, 0, sizeof(*packet));
    packet->frame.devices.focused = 1;
    packet->frame.devices.controllers_enabled = 1;
    packet->frame.devices.focus_regained = 1;
    packet->frame.devices.ticks = UINT64_MAX;
    packet->frame.devices.keyboard[4] = packet->frame.devices.keyboard_suppressed[4] = 1;
    packet->frame.devices.controllers[2] = UINT64_C(1) << 63;
    packet->frame.devices.touch = UINT64_C(1) << 60;
    source.type = INPUT_OBSERVATION_EVENT;
    source.focused = source.host_suppressed = 1;
    source.ticks = UINT32_MAX;
    source.data.event.type = INPUT_EVENT_KEY_PRESS;
    source.data.event.code = 4;
    source.data.event.keycode = -65;
    source.data.event.modifiers = UINT32_C(0xabcdef);
    index = append_observation(&packet->frame, &source, 0);
    CHECK(input_frame_append_linked(&packet->frame, 1,
        &packet->frame.observations[index].data.event, index));
    memset(&source, 0, sizeof(source));
    source.type = INPUT_OBSERVATION_EVENT;
    source.focused = 1;
    source.data.event.type = INPUT_EVENT_TEXT_EDITING;
    source.data.event.value = -1;
    source.data.event.length = INT32_MIN;
    memset(source.data.event.text, 0xe9, sizeof(source.data.event.text));
    memcpy(source.data.event.text, "caf\xc3\xa9", 6);
    append_observation(&packet->frame, &source, 1);
    memset(&source, 0, sizeof(source));
    source.type = INPUT_OBSERVATION_SNAPSHOT;
    source.focused = 1;
    source.ticks = 4;
    source.data.snapshot = packet->frame.devices;
    source.data.snapshot.keyboard[4] = source.data.snapshot.keyboard_suppressed[4] = 0;
    source.data.snapshot.focus_regained = 0;
    append_observation(&packet->frame, &source, -1);
    memset(&source, 0, sizeof(source));
    source.type = INPUT_OBSERVATION_EVENT;
    source.focused = 1;
    source.ticks = 3;
    source.data.event.type = INPUT_EVENT_MOUSE_MOVE;
    source.data.event.x = 12.75;
    source.data.event.y = -0.0;
    source.data.event.dx = -3.25;
    source.data.event.dy = DBL_MIN;
    source.data.event.inside = -7;
    memset(source.data.event.text, 0xf7, sizeof(source.data.event.text));
    append_observation(&packet->frame, &source, 2);
    {
        uint64_t infinity_bits = UINT64_C(0x7ff0000000000000);
        uint64_t nan_bits = UINT64_C(0x7ff8123412345678);
        memcpy(&source.data.event.x, &infinity_bits, sizeof(infinity_bits));
        memcpy(&source.data.event.y, &nan_bits, sizeof(nan_bits));
        source.data.event.type = INPUT_EVENT_MOUSE_WHEEL;
        append_observation(&packet->frame, &source, 2);
    }
    memset(&source, 0, sizeof(source));
    source.type = INPUT_OBSERVATION_EVENT;
    source.focused = 1;
    source.ticks = 9;
    source.data.event.type = INPUT_EVENT_CONTROLLER_PRESS;
    source.data.event.device_index = 2;
    source.data.event.code = 63;
    append_observation(&packet->frame, &source, 0);
    memset(&source, 0, sizeof(source));
    source.type = INPUT_OBSERVATION_TOUCH;
    source.focused = 1;
    source.ticks = 9;
    source.data.touch = UINT64_C(1) << 60;
    append_observation(&packet->frame, &source, -1);
    source.type = INPUT_OBSERVATION_FOCUS;
    source.focused = 0;
    append_observation(&packet->frame, &source, -1);
    source.focused = 1;
    append_observation(&packet->frame, &source, -1);
    memset(&source, 0, sizeof(source));
    source.type = INPUT_OBSERVATION_EVENT;
    source.focused = 1;
    source.ticks = 2;
    source.data.event.type = INPUT_EVENT_RESET;
    source.data.event.device = INPUT_DEVICE_CONTROLLER;
    source.data.event.device_index = -1;
    append_observation(&packet->frame, &source, 2);
    memset(&source, 0, sizeof(source));
    source.type = INPUT_OBSERVATION_SNAPSHOT;
    source.focused = 1;
    source.ticks = packet->frame.devices.ticks;
    source.data.snapshot = packet->frame.devices;
    append_observation(&packet->frame, &source, -1);
    packet->fences = fixture_calloc(3, sizeof(*packet->fences));
    CHECK(packet->fences != NULL);
    packet->fence_count = packet->fence_capacity = 3;
    packet->fences[0].native_sources = INPUT_NATIVE_SOURCE_KEYBOARD;
    packet->fences[1].observation_offset = 3;
    packet->fences[1].player_index = 1;
    packet->fences[1].native_sources = INPUT_NATIVE_SOURCE_ALL;
    packet->fences[1].preserve_baseline = 1;
    packet->fences[2].observation_offset = packet->frame.observation_count;
    packet->fences[2].player_index = 2;
    packet->fences[2].native_sources = INPUT_NATIVE_SOURCE_TOUCH;
}

static void free_packet(s_input_tick_packet *packet)
{
    input_frame_free(&packet->frame);
    fixture_free(packet->fences);
    memset(packet, 0, sizeof(*packet));
}

static void make_recording(s_input_recording *recording, int empty)
{
    s_input_recording_descriptor descriptor;
    s_input_tick_packet packet;
    s_input_tick_view view;
    make_descriptor(&descriptor, 3);
    input_recording_init(recording);
    CHECK(input_recording_start(recording, &descriptor));
    if(!empty)
    {
        make_packet(&packet);
        view.tick_id = descriptor.first_tick_id;
        view.context_id = descriptor.context_id;
        view.world_time = descriptor.world_time;
        view.frame = &packet.frame;
        view.fences = packet.fences;
        view.fence_count = packet.fence_count;
        CHECK(input_recording_capture(recording, &view));
        CHECK(input_recording_complete(recording, INPUT_TICK_ADVANCED, 201));
        packet.frame.event_count = packet.frame.observation_count = packet.fence_count = 0;
        packet.frame.devices.focus_regained = 0;
        view.tick_id++;
        view.world_time = 7;
        view.fence_count = 0;
        CHECK(input_recording_capture(recording, &view));
        CHECK(input_recording_complete(recording, INPUT_TICK_CONTEXT_RETIRED, 0));
        free_packet(&packet);
    }
    CHECK(input_recording_stop(recording));
    input_recording_descriptor_free(&descriptor);
}

static void same_devices(const s_input_device_state *first, const s_input_device_state *second)
{
    CHECK(memcmp(first->keyboard, second->keyboard, sizeof(first->keyboard)) == 0);
    CHECK(memcmp(first->keyboard_suppressed, second->keyboard_suppressed,
        sizeof(first->keyboard_suppressed)) == 0);
    CHECK(memcmp(first->controllers, second->controllers, sizeof(first->controllers)) == 0);
    CHECK(first->touch == second->touch && first->ticks == second->ticks);
    CHECK(first->focused == second->focused && first->focus_regained == second->focus_regained);
    CHECK(first->controllers_enabled == second->controllers_enabled);
}

static void same_event(const s_player_input_event *first, const s_player_input_event *second)
{
    CHECK(first->type == second->type && first->device == second->device);
    CHECK(first->device_index == second->device_index && first->code == second->code);
    CHECK(first->keycode == second->keycode && first->modifiers == second->modifiers);
    CHECK(first->value == second->value && first->length == second->length);
    CHECK(memcmp(&first->x, &second->x, sizeof(first->x)) == 0);
    CHECK(memcmp(&first->y, &second->y, sizeof(first->y)) == 0);
    CHECK(memcmp(&first->dx, &second->dx, sizeof(first->dx)) == 0);
    CHECK(memcmp(&first->dy, &second->dy, sizeof(first->dy)) == 0);
    CHECK(first->inside == second->inside);
    CHECK(memcmp(first->text, second->text, sizeof(first->text)) == 0);
    CHECK(first->time == second->time && first->ticks == second->ticks);
    CHECK(first->sequence == second->sequence && first->queued_sequence == second->queued_sequence);
    CHECK(first->held_ticks == second->held_ticks && first->handled == second->handled);
}

static void same_packet(const s_input_tick_packet *first, const s_input_tick_packet *second)
{
    size_t index;
    same_devices(&first->frame.devices, &second->frame.devices);
    CHECK(first->frame.event_count == second->frame.event_count);
    CHECK(first->frame.observation_count == second->frame.observation_count);
    CHECK(first->fence_count == second->fence_count);
    for(index = 0; index < first->frame.event_count; ++index)
    {
        CHECK(first->frame.events[index].player_index == second->frame.events[index].player_index);
        CHECK(first->frame.events[index].observation_index == second->frame.events[index].observation_index);
        same_event(&first->frame.events[index].event, &second->frame.events[index].event);
    }
    for(index = 0; index < first->frame.observation_count; ++index)
    {
        const s_input_observation *left = &first->frame.observations[index];
        const s_input_observation *right = &second->frame.observations[index];
        CHECK(left->type == right->type && left->ticks == right->ticks);
        CHECK(left->focused == right->focused && left->host_suppressed == right->host_suppressed);
        if(left->type == INPUT_OBSERVATION_EVENT) same_event(&left->data.event, &right->data.event);
        else if(left->type == INPUT_OBSERVATION_TOUCH) CHECK(left->data.touch == right->data.touch);
        else if(left->type == INPUT_OBSERVATION_SNAPSHOT) same_devices(&left->data.snapshot, &right->data.snapshot);
    }
    for(index = 0; index < first->fence_count; ++index)
    {
        CHECK(first->fences[index].observation_offset == second->fences[index].observation_offset);
        CHECK(first->fences[index].player_index == second->fences[index].player_index);
        CHECK(first->fences[index].native_sources == second->fences[index].native_sources);
        CHECK(first->fences[index].preserve_baseline == second->fences[index].preserve_baseline);
    }
}

static void same_recording(const s_input_recording *first, const s_input_recording *second)
{
    size_t player, index;
    const s_input_recording_descriptor *left = &first->descriptor, *right = &second->descriptor;
    CHECK(first->state == INPUT_RECORDING_STOPPED && second->state == INPUT_RECORDING_STOPPED);
    CHECK(!first->staged_valid && !second->staged_valid);
    CHECK(left->first_tick_id == right->first_tick_id && left->context_id == right->context_id);
    CHECK(left->world_time == right->world_time && left->player_count == right->player_count);
    CHECK(left->keyboard_owner == right->keyboard_owner && left->mouse_owner == right->mouse_owner);
    CHECK(left->relative_mouse_supported == right->relative_mouse_supported);
    CHECK(memcmp(left->default_settings, right->default_settings, sizeof(left->default_settings)) == 0);
    same_devices(&left->baseline, &right->baseline);
    for(player = 0; player < left->player_count; ++player)
    {
        const s_input_recording_player_config *a = &left->players[player], *b = &right->players[player];
        CHECK(a->processing == b->processing && a->text_enabled == b->text_enabled);
        CHECK(a->mouse_relative == b->mouse_relative && a->cursor_visible == b->cursor_visible);
        CHECK(memcmp(a->settings, b->settings, sizeof(a->settings)) == 0);
    }
    CHECK(first->record_count == second->record_count);
    for(index = 0; index < first->record_count; ++index)
    {
        const s_input_recorded_tick *a = &first->records[index], *b = &second->records[index];
        CHECK(a->tick_id == b->tick_id && a->context_id == b->context_id);
        CHECK(a->world_time == b->world_time && a->completion.world_time == b->completion.world_time);
        CHECK(a->completion.outcome == b->completion.outcome);
        same_packet(&a->packet, &b->packet);
    }
}

/* Version-1 byte offsets are deliberately fixed here, not imported from a
 * production serializer. Changing its schema must not silently change the
 * expected file accepted by this independent reader/writer contract. */
enum
{
    WIRE_HEADER = 64,
    WIRE_VERSION = 8,
    WIRE_HEADER_LENGTH = 12,
    WIRE_FLAGS = 16,
    WIRE_KEYS = 20,
    WIRE_CONTROLLERS = 24,
    WIRE_CONTROLLER_BUTTONS = 28,
    WIRE_MOUSE_BUTTONS = 32,
    WIRE_TEXT = 36,
    WIRE_BINDINGS = 40,
    WIRE_SCHEMA = 44,
    WIRE_PAYLOAD_LENGTH = 48,
    WIRE_PAYLOAD_CRC = 56,
    WIRE_HEADER_CRC = 60,
    WIRE_RECORD_COUNT = 64,
    WIRE_FIRST_TICK = 72,
    WIRE_CONTEXT = 80,
    WIRE_WORLD_TIME = 88,
    WIRE_PLAYER_COUNT = 96,
    WIRE_KEYBOARD_OWNER = 100,
    WIRE_MOUSE_OWNER = 104,
    WIRE_RELATIVE_SUPPORTED = 108,
    WIRE_DEFAULT_SETTINGS = 112,
    WIRE_BASELINE = 368,
    WIRE_SNAPSHOT_SIZE = 1084,
    WIRE_SNAPSHOT_FOCUSED = 1072,
    WIRE_SNAPSHOT_REGAINED = 1076,
    WIRE_SNAPSHOT_CONTROLLERS_ENABLED = 1080,
    WIRE_DESCRIPTOR_FIXED = 1388,
    WIRE_PLAYER_CONFIG = 272,
    WIRE_TICK_FIXED = 1144,
    WIRE_TICK_PREFIX = 8,
    WIRE_TICK_OUTCOME = 32,
    WIRE_TICK_OBSERVATION_COUNT = 36,
    WIRE_TICK_ROUTE_COUNT = 44,
    WIRE_TICK_FENCE_COUNT = 52,
    WIRE_TICK_SNAPSHOT = 60,
    WIRE_OBSERVATION_COMMON = 20,
    WIRE_EVENT_SIZE = 100,
    WIRE_ROUTE_SIZE = 12,
    WIRE_FENCE_SIZE = 20,
    WIRE_KEY_COUNT = 512,
    WIRE_CONTROLLER_COUNT = 4,
    WIRE_BINDING_COUNT = 64
};

static uint32_t fixture_crc(const unsigned char *data, size_t length)
{
    uint32_t crc = UINT32_MAX;
    size_t index;
    unsigned bit;
    for(index = 0; index < length; ++index)
    {
        crc ^= data[index];
        for(bit = 0; bit < CHAR_BIT; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
    }
    return crc ^ UINT32_MAX;
}

static void repair_crc(s_fixture_bytes *bytes)
{
    CHECK(bytes->size >= WIRE_HEADER);
    put_u32(bytes, WIRE_PAYLOAD_CRC,
        fixture_crc(bytes->data + WIRE_HEADER, bytes->size - WIRE_HEADER));
    put_u32(bytes, WIRE_HEADER_CRC, fixture_crc(bytes->data, WIRE_HEADER_CRC));
}

static void golden_snapshot(s_fixture_bytes *bytes)
{
    unsigned char keys[WIRE_KEY_COUNT] = {0};
    keys[9] = 1;
    bytes_append(bytes, keys, sizeof(keys));
    bytes_append(bytes, keys, sizeof(keys));
    bytes_u64(bytes, UINT64_C(0x4847464544434241));
    bytes_u64(bytes, 0);
    bytes_u64(bytes, 0);
    bytes_u64(bytes, 0);
    bytes_u64(bytes, UINT64_C(0x5857565554535251));
    bytes_u64(bytes, UINT64_C(0x3837363534333231));
    bytes_u32(bytes, 1);
    bytes_u32(bytes, 0);
    bytes_u32(bytes, 1);
}

static s_fixture_bytes golden_file(int one_tick)
{
    s_fixture_bytes bytes = {0};
    unsigned binding;
    unsigned char zero_header[WIRE_HEADER] = {0};
    uint32_t expected_payload_crc = one_tick ? UINT32_C(0xb6f19346) : UINT32_C(0xe4faae3a);
    uint32_t expected_header_crc = one_tick ? UINT32_C(0xe066fec8) : UINT32_C(0xe170831b);
    bytes_append(&bytes, zero_header, sizeof(zero_header));
    bytes_u64(&bytes, one_tick != 0);
    bytes_u64(&bytes, UINT64_C(0x0807060504030201));
    bytes_u64(&bytes, UINT64_C(0x1817161514131211));
    bytes_u64(&bytes, UINT64_C(0x2827262524232221));
    bytes_u32(&bytes, 1);
    bytes_u32(&bytes, 0);
    bytes_u32(&bytes, 0);
    bytes_u32(&bytes, 0);
    for(binding = 0; binding < WIRE_BINDING_COUNT; ++binding)
        bytes_u32(&bytes, binding == 0 ? UINT32_MAX : binding == WIRE_BINDING_COUNT - 1 ? INT32_MAX : 0);
    golden_snapshot(&bytes);
    bytes_u32(&bytes, 31);
    for(binding = 0; binding < WIRE_BINDING_COUNT; ++binding)
        bytes_u32(&bytes, binding == 0 ? UINT32_C(0x80000000) :
            binding == WIRE_BINDING_COUNT - 1 ? UINT32_C(0x12345678) : 0);
    bytes_u32(&bytes, 1);
    bytes_u32(&bytes, 0);
    bytes_u32(&bytes, 1);
    CHECK(bytes.size == WIRE_HEADER + WIRE_DESCRIPTOR_FIXED + WIRE_PLAYER_CONFIG);
    if(one_tick)
    {
        bytes_u64(&bytes, WIRE_TICK_FIXED);
        bytes_u64(&bytes, UINT64_C(0x0807060504030201));
        bytes_u64(&bytes, UINT64_C(0x1817161514131211));
        bytes_u64(&bytes, UINT64_C(0x2827262524232221));
        bytes_u64(&bytes, UINT64_C(0x6867666564636261));
        bytes_u32(&bytes, 1);
        bytes_u64(&bytes, 0);
        bytes_u64(&bytes, 0);
        bytes_u64(&bytes, 0);
        golden_snapshot(&bytes);
    }
    memcpy(bytes.data, "OBORTICK", 8);
    put_u32(&bytes, WIRE_VERSION, 1);
    put_u32(&bytes, WIRE_HEADER_LENGTH, WIRE_HEADER);
    put_u32(&bytes, WIRE_KEYS, WIRE_KEY_COUNT);
    put_u32(&bytes, WIRE_CONTROLLERS, WIRE_CONTROLLER_COUNT);
    put_u32(&bytes, WIRE_CONTROLLER_BUTTONS, 64);
    put_u32(&bytes, WIRE_MOUSE_BUTTONS, 6);
    put_u32(&bytes, WIRE_TEXT, 32);
    put_u32(&bytes, WIRE_BINDINGS, WIRE_BINDING_COUNT);
    put_u32(&bytes, WIRE_SCHEMA, 1);
    put_u64(&bytes, WIRE_PAYLOAD_LENGTH, bytes.size - WIRE_HEADER);
    repair_crc(&bytes);
    /* These two pairs were independently calculated with Python struct.pack
     * and zlib.crc32. The standard check vector below also pins the CRC model. */
    CHECK(fixture_crc(bytes.data + WIRE_HEADER, bytes.size - WIRE_HEADER) == expected_payload_crc);
    CHECK(fixture_crc(bytes.data, WIRE_HEADER_CRC) == expected_header_crc);
    return bytes;
}

static void golden_recording(s_input_recording *recording, int one_tick)
{
    s_input_recording_descriptor descriptor;
    s_input_tick_packet packet = {0};
    s_input_tick_view view;
    input_recording_descriptor_init(&descriptor);
    CHECK(input_recording_descriptor_resize(&descriptor, 1));
    descriptor.first_tick_id = UINT64_C(0x0807060504030201);
    descriptor.context_id = UINT64_C(0x1817161514131211);
    descriptor.world_time = UINT64_C(0x2827262524232221);
    descriptor.keyboard_owner = descriptor.mouse_owner = 0;
    descriptor.default_settings[0] = -1;
    descriptor.default_settings[WIRE_BINDING_COUNT - 1] = INT32_MAX;
    descriptor.baseline.keyboard[9] = descriptor.baseline.keyboard_suppressed[9] = 1;
    descriptor.baseline.controllers[0] = UINT64_C(0x4847464544434241);
    descriptor.baseline.touch = UINT64_C(0x5857565554535251);
    descriptor.baseline.ticks = UINT64_C(0x3837363534333231);
    descriptor.baseline.focused = descriptor.baseline.controllers_enabled = 1;
    descriptor.players[0].processing = INPUT_PROCESS_ALL;
    descriptor.players[0].settings[0] = INT32_MIN;
    descriptor.players[0].settings[WIRE_BINDING_COUNT - 1] = 0x12345678;
    descriptor.players[0].text_enabled = descriptor.players[0].cursor_visible = 1;
    input_recording_init(recording);
    CHECK(input_recording_start(recording, &descriptor));
    if(one_tick)
    {
        packet.frame.devices = descriptor.baseline;
        view.tick_id = descriptor.first_tick_id;
        view.context_id = descriptor.context_id;
        view.world_time = descriptor.world_time;
        view.frame = &packet.frame;
        view.fences = NULL;
        view.fence_count = 0;
        CHECK(input_recording_capture(recording, &view));
        CHECK(input_recording_complete(recording, INPUT_TICK_ADVANCED, UINT64_C(0x6867666564636261)));
    }
    CHECK(input_recording_stop(recording));
    input_recording_descriptor_free(&descriptor);
}

static s_fixture_bytes encode(const s_input_recording *recording)
{
    FILE *stream = tmpfile();
    s_fixture_bytes bytes;
    CHECK(stream != NULL);
    CHECK(input_recording_file_write(stream, recording) == INPUT_RECORDING_FILE_OK);
    bytes = stream_bytes(stream);
    CHECK(fclose(stream) == 0);
    return bytes;
}

static e_input_recording_file_status decode(const s_fixture_bytes *bytes, s_input_recording *recording)
{
    FILE *stream = bytes_stream(bytes->data, bytes->size);
    e_input_recording_file_status status = input_recording_file_read(stream, recording);
    if(status == INPUT_RECORDING_FILE_OK) CHECK(ftell(stream) == (long)bytes->size);
    CHECK(fclose(stream) == 0);
    return status;
}

static void golden_contract(void)
{
    int one_tick;
    CHECK(INPUT_RECORDING_FILE_VERSION == 1 && INPUT_RECORDING_FILE_SOURCE_SCHEMA == 1);
    CHECK((int)INPUT_RECORDING_FILE_HEADER_SIZE == WIRE_HEADER);
    CHECK(fixture_crc((const unsigned char *)"123456789", 9) == UINT32_C(0xcbf43926));
    for(one_tick = 0; one_tick <= 1; ++one_tick)
    {
        s_input_recording source, loaded;
        s_fixture_bytes expected = golden_file(one_tick), actual;
        golden_recording(&source, one_tick);
        input_recording_init(&loaded);
        actual = encode(&source);
        CHECK(actual.size == expected.size);
        CHECK(memcmp(actual.data, expected.data, expected.size) == 0);
        CHECK(decode(&expected, &loaded) == INPUT_RECORDING_FILE_OK);
        same_recording(&source, &loaded);
        CHECK(loaded.generation == 1);
        bytes_free(&actual);
        actual = encode(&loaded);
        CHECK(actual.size == expected.size && memcmp(actual.data, expected.data, expected.size) == 0);
        bytes_free(&actual);
        bytes_free(&expected);
        input_recording_free(&source);
        input_recording_free(&loaded);
    }
}

static void full_roundtrip_contract(void)
{
    s_input_recording source, loaded;
    s_fixture_bytes bytes, encoded_again;
    s_input_replay replay = {0};
    s_input_tick_view view;
    s_saved_recording saved;
    size_t index;
    uint64_t generation;
    make_recording(&source, 0);
    make_recording(&loaded, 1);
    source.generation = 19;
    loaded.generation = 11;
    generation = loaded.generation;
    saved = save_recording(&source);
    bytes = encode(&source);
    check_recording_unchanged(&source, &saved);
    CHECK(decode(&bytes, &loaded) == INPUT_RECORDING_FILE_OK);
    CHECK(loaded.generation == generation + 1);
    same_recording(&source, &loaded);
    CHECK(loaded.descriptor.players != source.descriptor.players);
    CHECK(loaded.records != source.records);
    for(index = 0; index < source.record_count; ++index)
    {
        if(source.records[index].packet.frame.event_count)
            CHECK(loaded.records[index].packet.frame.events != source.records[index].packet.frame.events);
        if(source.records[index].packet.frame.observation_count)
            CHECK(loaded.records[index].packet.frame.observations != source.records[index].packet.frame.observations);
        if(source.records[index].packet.fence_count)
            CHECK(loaded.records[index].packet.fences != source.records[index].packet.fences);
    }
    encoded_again = encode(&loaded);
    CHECK(bytes.size == encoded_again.size && memcmp(bytes.data, encoded_again.data, bytes.size) == 0);
    CHECK(input_replay_start(&replay, &loaded));
    for(index = 0; index < source.record_count; ++index)
    {
        const s_input_recorded_tick *record = &source.records[index];
        CHECK(input_replay_begin(&replay, record->world_time, &view) == INPUT_REPLAY_READY);
        CHECK(view.tick_id == record->tick_id && view.context_id == record->context_id);
        CHECK(view.world_time == record->world_time);
        CHECK(input_replay_complete(&replay, record->completion.outcome, record->completion.world_time));
    }
    CHECK(input_replay_peek(&replay) == INPUT_REPLAY_EOF);
    input_replay_stop(&replay);
    free_saved_recording(&saved);
    input_recording_free(&source);
    /* The decoder owns every value after both the source and its file bytes
     * are gone. A fresh cursor can still consume that independent segment. */
    bytes_free(&bytes);
    CHECK(input_replay_start(&replay, &loaded));
    CHECK(input_replay_begin(&replay, 200, &view) == INPUT_REPLAY_READY);
    CHECK(view.frame->observations[1].data.event.text[6] == (char)0xe9);
    CHECK(input_replay_complete(&replay, INPUT_TICK_ADVANCED, 201));
    CHECK(input_replay_begin(&replay, 7, &view) == INPUT_REPLAY_READY);
    CHECK(input_replay_complete(&replay, INPUT_TICK_CONTEXT_RETIRED, 0));
    CHECK(input_replay_peek(&replay) == INPUT_REPLAY_EOF);
    input_replay_stop(&replay);
    input_recording_free(&loaded);
    bytes_free(&encoded_again);
}

static void expect_bad(const char *label, const s_fixture_bytes *bytes,
    s_input_recording *destination, const s_saved_recording *saved,
    e_input_recording_file_status expected)
{
    size_t before = live_allocations;
    e_input_recording_file_status actual = decode(bytes, destination);
    if(actual != expected)
        fprintf(stderr, "%s: expected %s, got %s\n", label,
            input_recording_file_status_string(expected), input_recording_file_status_string(actual));
    CHECK(actual == expected);
    CHECK(live_allocations == before);
    check_recording_unchanged(destination, saved);
}

static void framing_contract(void)
{
    s_input_recording destination;
    s_saved_recording saved;
    s_fixture_bytes valid = golden_file(1), changed;
    size_t length, before;
    make_recording(&destination, 0);
    saved = save_recording(&destination);
    before = allocation_calls;
    for(length = 0; length < valid.size; ++length)
    {
        s_fixture_bytes prefix = valid;
        prefix.size = length;
        expect_bad("truncated prefix", &prefix, &destination, &saved,
            INPUT_RECORDING_FILE_TRUNCATED);
    }
    CHECK(allocation_calls == before);
    changed = bytes_copy(&valid);
    changed.data[WIRE_HEADER_CRC] ^= 1;
    expect_bad("header checksum", &changed, &destination, &saved,
        INPUT_RECORDING_FILE_CHECKSUM_MISMATCH);
    bytes_free(&changed);
    changed = bytes_copy(&valid);
    changed.data[WIRE_FIRST_TICK] ^= 1;
    expect_bad("payload checksum", &changed, &destination, &saved,
        INPUT_RECORDING_FILE_CHECKSUM_MISMATCH);
    bytes_free(&changed);
    changed = bytes_copy(&valid);
    bytes_append(&changed, "x", 1);
    expect_bad("trailing byte", &changed, &destination, &saved,
        INPUT_RECORDING_FILE_TRAILING_DATA);
    bytes_free(&changed);
    changed = bytes_copy(&valid);
    memcpy(changed.data, "INP10\0\0\0", 8);
    repair_crc(&changed);
    expect_bad("legacy magic", &changed, &destination, &saved,
        INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT);
    bytes_free(&changed);
    changed = bytes_copy(&valid);
    put_u64(&changed, WIRE_PAYLOAD_LENGTH, UINT64_MAX);
    repair_crc(&changed);
    expect_bad("oversized physical payload", &changed, &destination, &saved,
        INPUT_RECORDING_FILE_TRUNCATED);
    bytes_free(&changed);
    CHECK(allocation_calls == before);
    free_saved_recording(&saved);
    input_recording_free(&destination);
    bytes_free(&valid);
}

typedef struct s_wire_mutation
{
    const char *name;
    size_t offset;
    unsigned width;
    uint64_t value;
    e_input_recording_file_status expected;
} s_wire_mutation;

static void mutate_cases(const s_fixture_bytes *valid, const s_wire_mutation *mutations,
    size_t count, s_input_recording *destination, const s_saved_recording *saved)
{
    size_t index;
    for(index = 0; index < count; ++index)
    {
        const s_wire_mutation *mutation = &mutations[index];
        s_fixture_bytes changed = bytes_copy(valid);
        if(mutation->width == 8) put_u64(&changed, mutation->offset, mutation->value);
        else if(mutation->width == 4) put_u32(&changed, mutation->offset, (uint32_t)mutation->value);
        else
        {
            CHECK(mutation->width == 1 && mutation->offset < changed.size);
            changed.data[mutation->offset] = (unsigned char)mutation->value;
        }
        repair_crc(&changed);
        expect_bad(mutation->name, &changed, destination, saved, mutation->expected);
        bytes_free(&changed);
    }
}

static void malformed_values_contract(void)
{
    s_input_recording source, destination;
    s_fixture_bytes valid, changed;
    s_saved_recording saved;
    size_t first_tick, body, observation, routes, fences, second_tick;
    size_t count, index, observations[16];
    make_recording(&source, 0);
    make_recording(&destination, 0);
    saved = save_recording(&destination);
    valid = encode(&source);
    first_tick = WIRE_HEADER + WIRE_DESCRIPTOR_FIXED +
        WIRE_PLAYER_CONFIG * get_u32(&valid, WIRE_PLAYER_COUNT);
    body = first_tick + WIRE_TICK_PREFIX;
    second_tick = body + (size_t)get_u64(&valid, first_tick);
    observation = body + WIRE_TICK_FIXED;
    count = (size_t)get_u64(&valid, body + WIRE_TICK_OBSERVATION_COUNT);
    CHECK(count <= sizeof(observations) / sizeof(*observations));
    for(index = 0; index < count; ++index)
    {
        uint32_t type = get_u32(&valid, observation);
        observations[index] = observation;
        observation += WIRE_OBSERVATION_COMMON;
        if(type == 1) observation += WIRE_EVENT_SIZE;
        else if(type == 2) observation += 8;
        else if(type == 4) observation += WIRE_SNAPSHOT_SIZE;
        else CHECK(type == 3);
    }
    routes = observation;
    fences = routes + WIRE_ROUTE_SIZE * (size_t)get_u64(&valid, body + WIRE_TICK_ROUTE_COUNT);
    CHECK(fences + WIRE_FENCE_SIZE * get_u64(&valid, body + WIRE_TICK_FENCE_COUNT) == second_tick);
    /* Pin floating-point field order and little-endian bits independently.
     * A symmetric writer/reader error must not pass a roundtrip by itself. */
    CHECK(get_u64(&valid, observations[3] + WIRE_OBSERVATION_COMMON + 32) == UINT64_C(0x4029800000000000));
    CHECK(get_u64(&valid, observations[3] + WIRE_OBSERVATION_COMMON + 40) == UINT64_C(0x8000000000000000));
    CHECK(get_u64(&valid, observations[3] + WIRE_OBSERVATION_COMMON + 48) == UINT64_C(0xc00a000000000000));
    CHECK(get_u64(&valid, observations[3] + WIRE_OBSERVATION_COMMON + 56) == UINT64_C(0x0010000000000000));
    CHECK(get_u64(&valid, observations[4] + WIRE_OBSERVATION_COMMON + 32) == UINT64_C(0x7ff0000000000000));
    CHECK(get_u64(&valid, observations[4] + WIRE_OBSERVATION_COMMON + 40) == UINT64_C(0x7ff8123412345678));
    /* Malformed small files must fail bounds validation, not ask the allocator
     * for gigabytes based on untrusted counts. This is a fixture fail-safe. */
    allocation_limit = 1024 * 1024;
    {
        const s_wire_mutation header_cases[] = {
            {"future version", WIRE_VERSION, 4, 2, INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT},
            {"old version", WIRE_VERSION, 4, 0, INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT},
            {"header length", WIRE_HEADER_LENGTH, 4, 65, INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT},
            {"unknown flags", WIRE_FLAGS, 4, 1, INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT},
            {"key dimension", WIRE_KEYS, 4, 511, INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT},
            {"controller dimension", WIRE_CONTROLLERS, 4, 5, INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT},
            {"controller button dimension", WIRE_CONTROLLER_BUTTONS, 4, 63, INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT},
            {"mouse button dimension", WIRE_MOUSE_BUTTONS, 4, 5, INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT},
            {"text dimension", WIRE_TEXT, 4, 33, INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT},
            {"binding dimension", WIRE_BINDINGS, 4, 63, INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT},
            {"unknown source schema", WIRE_SCHEMA, 4, 2, INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT}
        };
        size_t before = allocation_calls;
        mutate_cases(&valid, header_cases, sizeof(header_cases) / sizeof(*header_cases), &destination, &saved);
        CHECK(allocation_calls == before);
    }
    {
        const s_wire_mutation data_cases[] = {
            {"record count overflow", WIRE_RECORD_COUNT, 8, UINT64_MAX, INPUT_RECORDING_FILE_INVALID_DATA},
            {"undeclared remaining tick", WIRE_RECORD_COUNT, 8, 1, INPUT_RECORDING_FILE_INVALID_DATA},
            {"missing declared tick", WIRE_RECORD_COUNT, 8, 3, INPUT_RECORDING_FILE_INVALID_DATA},
            {"tick identity exhaustion", WIRE_FIRST_TICK, 8, UINT64_MAX, INPUT_RECORDING_FILE_INVALID_DATA},
            {"zero players", WIRE_PLAYER_COUNT, 4, 0, INPUT_RECORDING_FILE_INVALID_DATA},
            {"player count overflow", WIRE_PLAYER_COUNT, 4, UINT32_MAX, INPUT_RECORDING_FILE_INVALID_DATA},
            {"bad keyboard owner", WIRE_KEYBOARD_OWNER, 4, 3, INPUT_RECORDING_FILE_INVALID_DATA},
            {"bad mouse owner", WIRE_MOUSE_OWNER, 4, UINT32_MAX - 1, INPUT_RECORDING_FILE_INVALID_DATA},
            {"bad capability boolean", WIRE_RELATIVE_SUPPORTED, 4, 2, INPUT_RECORDING_FILE_INVALID_DATA},
            {"unsupported configured relative mode", WIRE_RELATIVE_SUPPORTED, 4, 0, INPUT_RECORDING_FILE_INVALID_DATA},
            {"invalid baseline key", WIRE_BASELINE, 1, 2, INPUT_RECORDING_FILE_INVALID_DATA},
            {"invalid baseline suppression", WIRE_BASELINE + WIRE_KEY_COUNT, 1, 2, INPUT_RECORDING_FILE_INVALID_DATA},
            {"invalid baseline focus", WIRE_BASELINE + WIRE_SNAPSHOT_FOCUSED, 4, 2, INPUT_RECORDING_FILE_INVALID_DATA},
            {"baseline regain", WIRE_BASELINE + WIRE_SNAPSHOT_REGAINED, 4, 1, INPUT_RECORDING_FILE_INVALID_DATA},
            {"invalid controller enable", WIRE_BASELINE + WIRE_SNAPSHOT_CONTROLLERS_ENABLED, 4, 2, INPUT_RECORDING_FILE_INVALID_DATA},
            {"unknown processing flags", WIRE_HEADER + WIRE_DESCRIPTOR_FIXED, 4, UINT32_MAX, INPUT_RECORDING_FILE_INVALID_DATA},
            {"invalid player text", WIRE_HEADER + WIRE_DESCRIPTOR_FIXED + 260, 4, 2, INPUT_RECORDING_FILE_INVALID_DATA},
            {"invalid player mouse", WIRE_HEADER + WIRE_DESCRIPTOR_FIXED + 264, 4, 2, INPUT_RECORDING_FILE_INVALID_DATA},
            {"invalid player cursor", WIRE_HEADER + WIRE_DESCRIPTOR_FIXED + 268, 4, 2, INPUT_RECORDING_FILE_INVALID_DATA},
            {"body length overflow", first_tick, 8, UINT64_MAX, INPUT_RECORDING_FILE_INVALID_DATA},
            {"short fixed body", first_tick, 8, WIRE_TICK_FIXED - 1, INPUT_RECORDING_FILE_INVALID_DATA},
            {"wrong tick identity", body, 8, 43, INPUT_RECORDING_FILE_INVALID_DATA},
            {"wrong context identity", body + 8, 8, 18, INPUT_RECORDING_FILE_INVALID_DATA},
            {"unknown outcome", body + WIRE_TICK_OUTCOME, 4, 3, INPUT_RECORDING_FILE_INVALID_DATA},
            {"premature retirement", body + WIRE_TICK_OUTCOME, 4, 2, INPUT_RECORDING_FILE_INVALID_DATA},
            {"observation count overflow", body + WIRE_TICK_OBSERVATION_COUNT, 8, UINT64_MAX, INPUT_RECORDING_FILE_INVALID_DATA},
            {"route count overflow", body + WIRE_TICK_ROUTE_COUNT, 8, UINT64_MAX, INPUT_RECORDING_FILE_INVALID_DATA},
            {"fence count overflow", body + WIRE_TICK_FENCE_COUNT, 8, UINT64_MAX, INPUT_RECORDING_FILE_INVALID_DATA},
            {"invalid final key", body + WIRE_TICK_SNAPSHOT, 1, 2, INPUT_RECORDING_FILE_INVALID_DATA},
            {"unknown observation kind", observations[0], 4, 5, INPUT_RECORDING_FILE_INVALID_DATA},
            {"invalid observation focus", observations[0] + 12, 4, 2, INPUT_RECORDING_FILE_INVALID_DATA},
            {"invalid host suppression", observations[0] + 16, 4, 2, INPUT_RECORDING_FILE_INVALID_DATA},
            {"generated HOLD source", observations[0] + WIRE_OBSERVATION_COMMON, 4, 3, INPUT_RECORDING_FILE_INVALID_DATA},
            {"mismatched event device", observations[0] + WIRE_OBSERVATION_COMMON + 4, 4, 3, INPUT_RECORDING_FILE_INVALID_DATA},
            {"key outside schema", observations[0] + WIRE_OBSERVATION_COMMON + 12, 4, 512, INPUT_RECORDING_FILE_INVALID_DATA},
            {"invalid UTF8", observations[1] + WIRE_OBSERVATION_COMMON + 68, 1, 0xff, INPUT_RECORDING_FILE_INVALID_DATA},
            {"snapshot timestamp disagreement", observations[2] + WIRE_OBSERVATION_COMMON + 1064, 8, 5, INPUT_RECORDING_FILE_INVALID_DATA},
            {"snapshot focus disagreement", observations[2] + WIRE_OBSERVATION_COMMON + WIRE_SNAPSHOT_FOCUSED, 4, 0, INPUT_RECORDING_FILE_INVALID_DATA},
            {"route player outside segment", routes, 4, 3, INPUT_RECORDING_FILE_INVALID_DATA},
            {"route reference overflow", routes + 4, 8, UINT64_MAX, INPUT_RECORDING_FILE_INVALID_DATA},
            {"route references snapshot", routes + 4, 8, 2, INPUT_RECORDING_FILE_INVALID_DATA},
            {"fence past source", fences, 8, count + 1, INPUT_RECORDING_FILE_INVALID_DATA},
            {"unordered fence", fences, 8, 4, INPUT_RECORDING_FILE_INVALID_DATA},
            {"fence player outside segment", fences + 8, 4, 3, INPUT_RECORDING_FILE_INVALID_DATA},
            {"empty native sources", fences + 12, 4, 0, INPUT_RECORDING_FILE_INVALID_DATA},
            {"unknown native sources", fences + 12, 4, UINT32_MAX, INPUT_RECORDING_FILE_INVALID_DATA},
            {"invalid fence preservation", fences + 16, 4, 2, INPUT_RECORDING_FILE_INVALID_DATA},
            {"second identity gap", second_tick + WIRE_TICK_PREFIX, 8, 44, INPUT_RECORDING_FILE_INVALID_DATA}
        };
        mutate_cases(&valid, data_cases, sizeof(data_cases) / sizeof(*data_cases), &destination, &saved);
    }
    changed = bytes_copy(&valid);
    put_u64(&changed, routes + 4, 5);
    put_u64(&changed, routes + 5 * WIRE_ROUTE_SIZE + 4, 0);
    repair_crc(&changed);
    expect_bad("unordered per-player routes", &changed, &destination, &saved, INPUT_RECORDING_FILE_INVALID_DATA);
    bytes_free(&changed);
    allocation_limit = SIZE_MAX;
    free_saved_recording(&saved);
    bytes_free(&valid);
    input_recording_free(&source);
    input_recording_free(&destination);
}

static void allocation_failure_contract(void)
{
    s_input_recording source, destination, probe;
    s_fixture_bytes bytes;
    s_saved_recording saved;
    size_t calls, before, failure;
    make_recording(&source, 0);
    make_recording(&destination, 0);
    input_recording_init(&probe);
    destination.generation = 27;
    saved = save_recording(&destination);
    before = allocation_calls;
    bytes = encode(&source);
    CHECK(allocation_calls == before);
    before = allocation_calls;
    CHECK(decode(&bytes, &probe) == INPUT_RECORDING_FILE_OK);
    calls = allocation_calls - before;
    CHECK(calls > 0);
    input_recording_free(&probe);
    for(failure = 1; failure <= calls; ++failure)
    {
        failed_allocation = allocation_calls + failure;
        expect_bad("decode allocation failure", &bytes, &destination, &saved,
            INPUT_RECORDING_FILE_OUT_OF_MEMORY);
        failed_allocation = 0;
    }
    CHECK(decode(&bytes, &destination) == INPUT_RECORDING_FILE_OK);
    CHECK(destination.generation == 28);
    same_recording(&source, &destination);
    free_saved_recording(&saved);
    bytes_free(&bytes);
    input_recording_free(&source);
    input_recording_free(&destination);
}

static void argument_and_state_contract(void)
{
    s_input_recording recording, uninitialized = {0};
    s_fixture_bytes bytes = golden_file(0), before_output, after_output;
    s_saved_recording saved;
    FILE *stream = bytes_stream((const unsigned char *)"prefix", 6);
    int status;
    uint32_t processing;
    CHECK(fseek(stream, 0, SEEK_END) == 0);
    make_recording(&recording, 0);
    CHECK(input_recording_file_write(NULL, &recording) == INPUT_RECORDING_FILE_INVALID_ARGUMENT);
    CHECK(input_recording_file_write(stream, NULL) == INPUT_RECORDING_FILE_INVALID_ARGUMENT);
    CHECK(input_recording_file_write(stream, &uninitialized) == INPUT_RECORDING_FILE_INVALID_ARGUMENT);
    CHECK(input_recording_file_read(NULL, &recording) == INPUT_RECORDING_FILE_INVALID_ARGUMENT);
    CHECK(input_recording_file_read(stream, NULL) == INPUT_RECORDING_FILE_INVALID_ARGUMENT);
    CHECK(input_recording_file_read(stream, &uninitialized) == INPUT_RECORDING_FILE_INVALID_ARGUMENT);
    before_output = stream_bytes(stream);
    for(status = INPUT_RECORDING_EMPTY; status <= INPUT_RECORDING_FAILED; ++status)
    {
        recording.state = (e_input_recording_state)status;
        if(status == INPUT_RECORDING_STOPPED) continue;
        saved = save_recording(&recording);
        CHECK(input_recording_file_write(stream, &recording) == INPUT_RECORDING_FILE_INVALID_STATE);
        check_recording_unchanged(&recording, &saved);
        if(status == INPUT_RECORDING_ACTIVE)
            expect_bad("active destination", &bytes, &recording, &saved, INPUT_RECORDING_FILE_INVALID_STATE);
        free_saved_recording(&saved);
    }
    recording.state = INPUT_RECORDING_STOPPED;
    recording.staged_valid = 1;
    saved = save_recording(&recording);
    CHECK(input_recording_file_write(stream, &recording) == INPUT_RECORDING_FILE_INVALID_STATE);
    expect_bad("staged destination", &bytes, &recording, &saved, INPUT_RECORDING_FILE_INVALID_STATE);
    free_saved_recording(&saved);
    recording.staged_valid = 0;
    recording.stop_requested = 1;
    saved = save_recording(&recording);
    expect_bad("pending stop destination", &bytes, &recording, &saved, INPUT_RECORDING_FILE_INVALID_STATE);
    free_saved_recording(&saved);
    recording.stop_requested = 0;
    recording.generation = UINT64_MAX;
    saved = save_recording(&recording);
    expect_bad("exhausted destination generation", &bytes, &recording, &saved,
        INPUT_RECORDING_FILE_INVALID_STATE);
    free_saved_recording(&saved);
    recording.generation = 1;
    processing = recording.descriptor.players[0].processing;
    recording.descriptor.players[0].processing = UINT32_MAX;
    CHECK(input_recording_file_write(stream, &recording) == INPUT_RECORDING_FILE_INVALID_DATA);
    recording.descriptor.players[0].processing = processing;
    recording.records[0].packet.frame.events[0].event.handled = 1;
    CHECK(input_recording_file_write(stream, &recording) == INPUT_RECORDING_FILE_INVALID_DATA);
    recording.records[0].packet.frame.events[0].event.handled = 0;
    after_output = stream_bytes(stream);
    CHECK(before_output.size == after_output.size);
    CHECK(memcmp(before_output.data, after_output.data, before_output.size) == 0);
    for(status = INPUT_RECORDING_FILE_OK; status <= INPUT_RECORDING_FILE_OUT_OF_MEMORY; ++status)
    {
        const char *message = input_recording_file_status_string((e_input_recording_file_status)status);
        CHECK(message && message[0]);
    }
    CHECK(input_recording_file_status_string((e_input_recording_file_status)INT_MAX) != NULL);
    CHECK(fclose(stream) == 0);
    input_recording_free(&recording);
    bytes_free(&before_output);
    bytes_free(&after_output);
    bytes_free(&bytes);
}

static void stream_position_contract(void)
{
    static const unsigned char prefix[] = {'p', 'r', 'e', 0, 'f', 'i', 'x'};
    s_input_recording source, loaded;
    s_fixture_bytes expected, actual;
    FILE *stream = tmpfile();
    CHECK(stream != NULL);
    golden_recording(&source, 1);
    input_recording_init(&loaded);
    expected = golden_file(1);
    CHECK(fwrite(prefix, 1, sizeof(prefix), stream) == sizeof(prefix));
    CHECK(input_recording_file_write(stream, &source) == INPUT_RECORDING_FILE_OK);
    actual = stream_bytes(stream);
    CHECK(actual.size == sizeof(prefix) + expected.size);
    CHECK(memcmp(actual.data, prefix, sizeof(prefix)) == 0);
    CHECK(memcmp(actual.data + sizeof(prefix), expected.data, expected.size) == 0);
    CHECK(fseek(stream, (long)sizeof(prefix), SEEK_SET) == 0);
    CHECK(input_recording_file_read(stream, &loaded) == INPUT_RECORDING_FILE_OK);
    CHECK(ftell(stream) == (long)actual.size);
    same_recording(&source, &loaded);
    CHECK(fclose(stream) == 0);
    bytes_free(&expected);
    bytes_free(&actual);
    input_recording_free(&source);
    input_recording_free(&loaded);
}

static void read_io_failure_contract(void)
{
    const e_fixture_io_fault operations[] = {
        FIXTURE_IO_READ, FIXTURE_IO_GET_POSITION, FIXTURE_IO_SET_POSITION, FIXTURE_IO_CHARACTER
    };
    s_input_recording source, destination, probe;
    s_fixture_bytes bytes;
    s_saved_recording saved;
    size_t operation, failure, calls, before;
    FILE *stream;
    make_recording(&source, 0);
    make_recording(&destination, 0);
    saved = save_recording(&destination);
    bytes = encode(&source);
    for(operation = 0; operation < sizeof(operations) / sizeof(*operations); ++operation)
    {
        input_recording_init(&probe);
        stream = bytes_stream(bytes.data, bytes.size);
        reset_io();
        io_stream = stream;
        io_fault = operations[operation];
        failed_io = SIZE_MAX;
        CHECK(input_recording_file_read(stream, &probe) == INPUT_RECORDING_FILE_OK);
        calls = io_calls;
        CHECK(calls > 0);
        reset_io();
        CHECK(fclose(stream) == 0);
        input_recording_free(&probe);
        for(failure = 1; failure <= calls; ++failure)
        {
            stream = bytes_stream(bytes.data, bytes.size);
            reset_io();
            io_stream = stream;
            io_fault = operations[operation];
            failed_io = failure;
            before = live_allocations;
            CHECK(input_recording_file_read(stream, &destination) == INPUT_RECORDING_FILE_IO_ERROR);
            CHECK(io_failed && live_allocations == before);
            check_recording_unchanged(&destination, &saved);
            reset_io();
            CHECK(fclose(stream) == 0);
        }
    }
    /* The required stable stream can still change unexpectedly. A second
     * checksum must reject otherwise-valid modified data before publication. */
    stream = bytes_stream(bytes.data, bytes.size);
    reset_io();
    io_stream = stream;
    mutate_on_rewind = 1;
    mutation_offset = WIRE_DEFAULT_SETTINGS + 8;
    before = live_allocations;
    CHECK(input_recording_file_read(stream, &destination) == INPUT_RECORDING_FILE_CHECKSUM_MISMATCH);
    CHECK(!mutate_on_rewind && live_allocations == before);
    check_recording_unchanged(&destination, &saved);
    reset_io();
    CHECK(fclose(stream) == 0);
    free_saved_recording(&saved);
    bytes_free(&bytes);
    input_recording_free(&source);
    input_recording_free(&destination);
}

static void write_io_failure_contract(void)
{
    const e_fixture_io_fault operations[] = {FIXTURE_IO_WRITE, FIXTURE_IO_FLUSH};
    s_input_recording source;
    s_saved_recording saved;
    size_t operation, calls, failure, before;
    FILE *stream;
    make_recording(&source, 0);
    saved = save_recording(&source);
    for(operation = 0; operation < sizeof(operations) / sizeof(*operations); ++operation)
    {
        stream = tmpfile();
        CHECK(stream != NULL);
        reset_io();
        io_stream = stream;
        io_fault = operations[operation];
        failed_io = SIZE_MAX;
        before = allocation_calls;
        CHECK(input_recording_file_write(stream, &source) == INPUT_RECORDING_FILE_OK);
        CHECK(allocation_calls == before);
        calls = io_calls;
        CHECK(calls > 0);
        reset_io();
        CHECK(fclose(stream) == 0);
        for(failure = 1; failure <= calls; ++failure)
        {
            stream = tmpfile();
            CHECK(stream != NULL);
            reset_io();
            io_stream = stream;
            io_fault = operations[operation];
            failed_io = failure;
            before = allocation_calls;
            CHECK(input_recording_file_write(stream, &source) == INPUT_RECORDING_FILE_IO_ERROR);
            CHECK(io_failed && allocation_calls == before);
            check_recording_unchanged(&source, &saved);
            reset_io();
            CHECK(fclose(stream) == 0);
        }
    }
    free_saved_recording(&saved);
    input_recording_free(&source);
}

int main(void)
{
    reset_io();
    golden_contract();
    CHECK(live_allocations == 0);
    full_roundtrip_contract();
    CHECK(live_allocations == 0);
    framing_contract();
    CHECK(live_allocations == 0);
    malformed_values_contract();
    CHECK(live_allocations == 0);
    allocation_failure_contract();
    CHECK(live_allocations == 0);
    argument_and_state_contract();
    CHECK(live_allocations == 0);
    stream_position_contract();
    CHECK(live_allocations == 0);
    read_io_failure_contract();
    CHECK(live_allocations == 0);
    write_io_failure_contract();
    CHECK(live_allocations == 0);
    printf("Input recording file tests passed: %u checks.\n", checks);
    return 0;
}
