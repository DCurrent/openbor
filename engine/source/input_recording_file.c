/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Input containers have an explicit wire schema, not a dumped C layout.
 * Reading verifies physical extent before allocating from untrusted counts,
 * then validates a temporary owned segment before replacing its destination.
 */
#include "input_recording_file.h"

#include <float.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* These values belong to source schema 1. Changing a runtime enum or source
 * dimension must not silently redefine the meaning of an existing file. */
enum
{
    FILE_BYTE_BITS = 8,
    FILE_BINARY_RADIX = 2,
    FILE_BINARY64_MANTISSA = 53,
    FILE_BINARY64_MAX_EXPONENT = 1024,
    FILE_BINARY64_MIN_EXPONENT = -1021,
    FILE_U32_BYTES = 4,
    FILE_U64_BYTES = 8,
    FILE_MAGIC_BYTES = 8,
    FILE_SCAN_BYTES = 4096,
    FILE_KEY_COUNT = 512,
    FILE_CONTROLLER_COUNT = 4,
    FILE_CONTROLLER_BUTTON_COUNT = 64,
    FILE_MOUSE_BUTTON_COUNT = 6,
    FILE_TEXT_BYTES = 32,
    FILE_BINDING_COUNT = 64,
    FILE_DEVICE_BYTES = 1084,
    FILE_CONFIG_BYTES = 272,
    FILE_DESCRIPTOR_BYTES = 1380,
    FILE_PAYLOAD_PREFIX_BYTES = FILE_U64_BYTES + FILE_DESCRIPTOR_BYTES,
    FILE_TICK_BODY_BYTES = 1144,
    FILE_TICK_MIN_BYTES = FILE_U64_BYTES + FILE_TICK_BODY_BYTES,
    FILE_OBSERVATION_BYTES = 20,
    FILE_EVENT_BYTES = 100,
    FILE_ROUTE_BYTES = 12,
    FILE_FENCE_BYTES = 20,
    FILE_HEADER_VERSION = 8,
    FILE_HEADER_SIZE = 12,
    FILE_HEADER_FLAGS = 16,
    FILE_HEADER_KEYS = 20,
    FILE_HEADER_CONTROLLERS = 24,
    FILE_HEADER_CONTROLLER_BUTTONS = 28,
    FILE_HEADER_MOUSE_BUTTONS = 32,
    FILE_HEADER_TEXT = 36,
    FILE_HEADER_BINDINGS = 40,
    FILE_HEADER_SCHEMA = 44,
    FILE_HEADER_PAYLOAD_BYTES = 48,
    FILE_HEADER_PAYLOAD_CRC = 56,
    FILE_HEADER_CRC = 60,
    FILE_DEVICE_NONE = 0,
    FILE_DEVICE_KEYBOARD = 1,
    FILE_DEVICE_MOUSE = 2,
    FILE_DEVICE_CONTROLLER = 3,
    FILE_EVENT_NONE = 0,
    FILE_EVENT_KEY_PRESS = 1,
    FILE_EVENT_KEY_RELEASE = 2,
    FILE_EVENT_KEY_HOLD = 3,
    FILE_EVENT_KEY_REPEAT = 4,
    FILE_EVENT_TEXT_INPUT = 5,
    FILE_EVENT_TEXT_EDITING = 6,
    FILE_EVENT_MOUSE_MOVE = 7,
    FILE_EVENT_MOUSE_BUTTON_PRESS = 8,
    FILE_EVENT_MOUSE_BUTTON_RELEASE = 9,
    FILE_EVENT_MOUSE_BUTTON_HOLD = 10,
    FILE_EVENT_MOUSE_WHEEL = 11,
    FILE_EVENT_CONTROLLER_PRESS = 12,
    FILE_EVENT_CONTROLLER_RELEASE = 13,
    FILE_EVENT_CONTROLLER_HOLD = 14,
    FILE_EVENT_RESET = 15,
    FILE_EVENT_END = 16,
    FILE_OBSERVATION_NONE = 0,
    FILE_OBSERVATION_EVENT = 1,
    FILE_OBSERVATION_TOUCH = 2,
    FILE_OBSERVATION_FOCUS = 3,
    FILE_OBSERVATION_SNAPSHOT = 4,
    FILE_OBSERVATION_END = 5,
    FILE_PROCESS_GAME = 1u << 0,
    FILE_PROCESS_KEYBOARD_BINDINGS = 1u << 1,
    FILE_PROCESS_KEYBOARD_EVENTS = 1u << 2,
    FILE_PROCESS_MOUSE = 1u << 3,
    FILE_PROCESS_CONTROLLER = 1u << 4,
    FILE_NATIVE_KEYBOARD = 1u << 0,
    FILE_NATIVE_TOUCH = 1u << 1,
    FILE_NATIVE_CONTROLLER_ZERO = 1u << 2,
    FILE_NATIVE_CONTROLLER_ONE = 1u << 3,
    FILE_NATIVE_CONTROLLER_TWO = 1u << 4,
    FILE_NATIVE_CONTROLLER_THREE = 1u << 5,
    FILE_OUTCOME_ADVANCED = 1,
    FILE_OUTCOME_RETIRED = 2
};

typedef char file_schema_dimensions_match[
    PLAYER_INPUT_KEY_COUNT == FILE_KEY_COUNT &&
    PLAYER_INPUT_CONTROLLER_COUNT == FILE_CONTROLLER_COUNT &&
    PLAYER_INPUT_CONTROLLER_BUTTON_COUNT == FILE_CONTROLLER_BUTTON_COUNT &&
    PLAYER_INPUT_MOUSE_BUTTON_COUNT == FILE_MOUSE_BUTTON_COUNT &&
    PLAYER_INPUT_TEXT_SIZE == FILE_TEXT_BYTES &&
    INPUT_RECORDING_BINDING_COUNT == FILE_BINDING_COUNT ? 1 : -1];
typedef char file_schema_devices_match[
    (int)INPUT_DEVICE_NONE == FILE_DEVICE_NONE &&
    (int)INPUT_DEVICE_KEYBOARD == FILE_DEVICE_KEYBOARD &&
    (int)INPUT_DEVICE_MOUSE == FILE_DEVICE_MOUSE &&
    (int)INPUT_DEVICE_CONTROLLER == FILE_DEVICE_CONTROLLER ? 1 : -1];
typedef char file_schema_events_match[
    (int)INPUT_EVENT_NONE == FILE_EVENT_NONE &&
    (int)INPUT_EVENT_KEY_PRESS == FILE_EVENT_KEY_PRESS &&
    (int)INPUT_EVENT_KEY_RELEASE == FILE_EVENT_KEY_RELEASE &&
    (int)INPUT_EVENT_KEY_HOLD == FILE_EVENT_KEY_HOLD &&
    (int)INPUT_EVENT_KEY_REPEAT == FILE_EVENT_KEY_REPEAT &&
    (int)INPUT_EVENT_TEXT_INPUT == FILE_EVENT_TEXT_INPUT &&
    (int)INPUT_EVENT_TEXT_EDITING == FILE_EVENT_TEXT_EDITING &&
    (int)INPUT_EVENT_MOUSE_MOVE == FILE_EVENT_MOUSE_MOVE &&
    (int)INPUT_EVENT_MOUSE_BUTTON_PRESS == FILE_EVENT_MOUSE_BUTTON_PRESS &&
    (int)INPUT_EVENT_MOUSE_BUTTON_RELEASE == FILE_EVENT_MOUSE_BUTTON_RELEASE &&
    (int)INPUT_EVENT_MOUSE_BUTTON_HOLD == FILE_EVENT_MOUSE_BUTTON_HOLD &&
    (int)INPUT_EVENT_MOUSE_WHEEL == FILE_EVENT_MOUSE_WHEEL &&
    (int)INPUT_EVENT_CONTROLLER_PRESS == FILE_EVENT_CONTROLLER_PRESS &&
    (int)INPUT_EVENT_CONTROLLER_RELEASE == FILE_EVENT_CONTROLLER_RELEASE &&
    (int)INPUT_EVENT_CONTROLLER_HOLD == FILE_EVENT_CONTROLLER_HOLD &&
    (int)INPUT_EVENT_RESET == FILE_EVENT_RESET &&
    (int)INPUT_EVENT_END == FILE_EVENT_END ? 1 : -1];
typedef char file_schema_observations_match[
    (int)INPUT_OBSERVATION_NONE == FILE_OBSERVATION_NONE &&
    (int)INPUT_OBSERVATION_EVENT == FILE_OBSERVATION_EVENT &&
    (int)INPUT_OBSERVATION_TOUCH == FILE_OBSERVATION_TOUCH &&
    (int)INPUT_OBSERVATION_FOCUS == FILE_OBSERVATION_FOCUS &&
    (int)INPUT_OBSERVATION_SNAPSHOT == FILE_OBSERVATION_SNAPSHOT &&
    (int)INPUT_OBSERVATION_END == FILE_OBSERVATION_END ? 1 : -1];
typedef char file_schema_flags_match[
    (int)INPUT_PROCESS_NONE == 0 &&
    (int)INPUT_PROCESS_GAME == FILE_PROCESS_GAME &&
    (int)INPUT_PROCESS_KEYBOARD_BINDINGS == FILE_PROCESS_KEYBOARD_BINDINGS &&
    (int)INPUT_PROCESS_KEYBOARD_EVENTS == FILE_PROCESS_KEYBOARD_EVENTS &&
    (int)INPUT_PROCESS_MOUSE == FILE_PROCESS_MOUSE &&
    (int)INPUT_PROCESS_CONTROLLER == FILE_PROCESS_CONTROLLER &&
    (int)INPUT_PROCESS_ALL == (FILE_PROCESS_GAME | FILE_PROCESS_KEYBOARD_BINDINGS |
        FILE_PROCESS_KEYBOARD_EVENTS | FILE_PROCESS_MOUSE | FILE_PROCESS_CONTROLLER) &&
    INPUT_NATIVE_SOURCE_KEYBOARD == FILE_NATIVE_KEYBOARD &&
    INPUT_NATIVE_SOURCE_TOUCH == FILE_NATIVE_TOUCH &&
    INPUT_NATIVE_SOURCE_CONTROLLER(0) == FILE_NATIVE_CONTROLLER_ZERO &&
    INPUT_NATIVE_SOURCE_CONTROLLER(1) == FILE_NATIVE_CONTROLLER_ONE &&
    INPUT_NATIVE_SOURCE_CONTROLLER(2) == FILE_NATIVE_CONTROLLER_TWO &&
    INPUT_NATIVE_SOURCE_CONTROLLER(3) == FILE_NATIVE_CONTROLLER_THREE &&
    INPUT_NATIVE_SOURCE_ALL == (FILE_NATIVE_KEYBOARD | FILE_NATIVE_TOUCH |
        FILE_NATIVE_CONTROLLER_ZERO | FILE_NATIVE_CONTROLLER_ONE |
        FILE_NATIVE_CONTROLLER_TWO | FILE_NATIVE_CONTROLLER_THREE) &&
    (int)INPUT_TICK_ADVANCED == FILE_OUTCOME_ADVANCED &&
    (int)INPUT_TICK_CONTEXT_RETIRED == FILE_OUTCOME_RETIRED ? 1 : -1];

static const unsigned char file_magic[FILE_MAGIC_BYTES] =
    {'O', 'B', 'O', 'R', 'T', 'I', 'C', 'K'};
static const uint32_t file_crc_polynomial = UINT32_C(0xedb88320);

typedef struct s_file_writer
{
    FILE *stream;
    uint64_t count;
    uint32_t crc;
    e_input_recording_file_status status;
} s_file_writer;

typedef struct s_file_reader
{
    FILE *stream;
    uint64_t remaining;
    uint32_t crc;
    e_input_recording_file_status status;
} s_file_reader;

static int file_host_supported(void)
{
    double one = 1.0, negative_zero = -0.0;
    uint64_t bits;
    if(CHAR_BIT != FILE_BYTE_BITS || sizeof(double) != sizeof(uint64_t) ||
       sizeof(size_t) > sizeof(uint64_t) || INT_MAX < INT32_MAX || INT_MIN > INT32_MIN ||
       FLT_RADIX != FILE_BINARY_RADIX || DBL_MANT_DIG != FILE_BINARY64_MANTISSA ||
       DBL_MAX_EXP != FILE_BINARY64_MAX_EXPONENT || DBL_MIN_EXP != FILE_BINARY64_MIN_EXPONENT)
        return 0;
    memcpy(&bits, &one, sizeof(bits));
    if(bits != UINT64_C(0x3ff0000000000000)) return 0;
    memcpy(&bits, &negative_zero, sizeof(bits));
    return bits == UINT64_C(0x8000000000000000);
}

static uint32_t file_crc_update(uint32_t crc, const unsigned char *bytes, size_t size)
{
    size_t index;
    int bit;
    for(index = 0; index < size; ++index)
    {
        crc ^= bytes[index];
        for(bit = 0; bit < FILE_BYTE_BITS; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? file_crc_polynomial : 0);
    }
    return crc;
}

static void file_pack_u32(unsigned char *bytes, uint32_t value)
{
    int index;
    for(index = 0; index < FILE_U32_BYTES; ++index)
        bytes[index] = (unsigned char)(value >> (index * FILE_BYTE_BITS));
}

static void file_pack_u64(unsigned char *bytes, uint64_t value)
{
    int index;
    for(index = 0; index < FILE_U64_BYTES; ++index)
        bytes[index] = (unsigned char)(value >> (index * FILE_BYTE_BITS));
}

static uint32_t file_unpack_u32(const unsigned char *bytes)
{
    uint32_t value = 0;
    int index;
    for(index = 0; index < FILE_U32_BYTES; ++index)
        value |= (uint32_t)bytes[index] << (index * FILE_BYTE_BITS);
    return value;
}

static uint64_t file_unpack_u64(const unsigned char *bytes)
{
    uint64_t value = 0;
    int index;
    for(index = 0; index < FILE_U64_BYTES; ++index)
        value |= (uint64_t)bytes[index] << (index * FILE_BYTE_BITS);
    return value;
}

static void file_write_bytes(s_file_writer *writer, const void *bytes, size_t size)
{
    if(writer->status != INPUT_RECORDING_FILE_OK) return;
    if((uint64_t)size > UINT64_MAX - writer->count)
    {
        writer->status = INPUT_RECORDING_FILE_INVALID_DATA;
        return;
    }
    if(writer->stream && fwrite(bytes, 1, size, writer->stream) != size)
    {
        writer->status = INPUT_RECORDING_FILE_IO_ERROR;
        return;
    }
    writer->crc = file_crc_update(writer->crc, bytes, size);
    writer->count += (uint64_t)size;
}

static void file_write_u32(s_file_writer *writer, uint32_t value)
{
    unsigned char bytes[FILE_U32_BYTES];
    file_pack_u32(bytes, value);
    file_write_bytes(writer, bytes, sizeof(bytes));
}

static void file_write_u64(s_file_writer *writer, uint64_t value)
{
    unsigned char bytes[FILE_U64_BYTES];
    file_pack_u64(bytes, value);
    file_write_bytes(writer, bytes, sizeof(bytes));
}

static void file_write_i32(s_file_writer *writer, int value)
{
    if(value < INT32_MIN || value > INT32_MAX)
    {
        writer->status = INPUT_RECORDING_FILE_INVALID_DATA;
        return;
    }
    /* Conversion of a representable negative value to unsigned is defined
     * modulo 2^32, independent of the host's signed integer representation. */
    file_write_u32(writer, (uint32_t)value);
}

static void file_write_double(s_file_writer *writer, const double *value)
{
    uint64_t bits;
    /* Passing the address avoids floating arithmetic/conversions, preserving
     * signed zero and every supported source NaN payload exactly. */
    memcpy(&bits, value, sizeof(bits));
    file_write_u64(writer, bits);
}

static void file_write_devices(s_file_writer *writer, const s_input_device_state *devices)
{
    int slot;
    file_write_bytes(writer, devices->keyboard, FILE_KEY_COUNT);
    file_write_bytes(writer, devices->keyboard_suppressed, FILE_KEY_COUNT);
    for(slot = 0; slot < FILE_CONTROLLER_COUNT; ++slot)
        file_write_u64(writer, devices->controllers[slot]);
    file_write_u64(writer, devices->touch);
    file_write_u64(writer, devices->ticks);
    file_write_u32(writer, (uint32_t)devices->focused);
    file_write_u32(writer, (uint32_t)devices->focus_regained);
    file_write_u32(writer, (uint32_t)devices->controllers_enabled);
}

static void file_write_event(s_file_writer *writer, const s_player_input_event *event)
{
    file_write_u32(writer, (uint32_t)event->type);
    file_write_u32(writer, (uint32_t)event->device);
    file_write_i32(writer, event->device_index);
    file_write_i32(writer, event->code);
    file_write_i32(writer, event->keycode);
    file_write_u32(writer, event->modifiers);
    file_write_i32(writer, event->value);
    file_write_i32(writer, event->length);
    file_write_double(writer, &event->x);
    file_write_double(writer, &event->y);
    file_write_double(writer, &event->dx);
    file_write_double(writer, &event->dy);
    file_write_i32(writer, event->inside);
    file_write_bytes(writer, event->text, FILE_TEXT_BYTES);
}

static void file_write_descriptor(s_file_writer *writer,
    const s_input_recording_descriptor *descriptor)
{
    size_t player;
    int binding;
    file_write_u64(writer, descriptor->first_tick_id);
    file_write_u64(writer, descriptor->context_id);
    file_write_u64(writer, descriptor->world_time);
    file_write_u32(writer, (uint32_t)descriptor->player_count);
    file_write_i32(writer, descriptor->keyboard_owner);
    file_write_i32(writer, descriptor->mouse_owner);
    file_write_u32(writer, (uint32_t)descriptor->relative_mouse_supported);
    for(binding = 0; binding < FILE_BINDING_COUNT; ++binding)
        file_write_i32(writer, descriptor->default_settings[binding]);
    file_write_devices(writer, &descriptor->baseline);
    for(player = 0; player < descriptor->player_count; ++player)
    {
        const s_input_recording_player_config *config = &descriptor->players[player];
        file_write_u32(writer, config->processing);
        for(binding = 0; binding < FILE_BINDING_COUNT; ++binding)
            file_write_i32(writer, config->settings[binding]);
        file_write_u32(writer, (uint32_t)config->text_enabled);
        file_write_u32(writer, (uint32_t)config->mouse_relative);
        file_write_u32(writer, (uint32_t)config->cursor_visible);
    }
}

static int file_add_size(uint64_t *size, uint64_t count, uint64_t element_size)
{
    if(count > (UINT64_MAX - *size) / element_size) return 0;
    *size += count * element_size;
    return 1;
}

static int file_tick_size(const s_input_recorded_tick *record, uint64_t *size)
{
    size_t index;
    *size = FILE_TICK_BODY_BYTES;
    if(!file_add_size(size, (uint64_t)record->packet.frame.event_count, FILE_ROUTE_BYTES) ||
       !file_add_size(size, (uint64_t)record->packet.fence_count, FILE_FENCE_BYTES)) return 0;
    for(index = 0; index < record->packet.frame.observation_count; ++index)
    {
        uint64_t bytes = FILE_OBSERVATION_BYTES;
        switch(record->packet.frame.observations[index].type)
        {
            case INPUT_OBSERVATION_EVENT: bytes += FILE_EVENT_BYTES; break;
            case INPUT_OBSERVATION_TOUCH: bytes += FILE_U64_BYTES; break;
            case INPUT_OBSERVATION_FOCUS: break;
            case INPUT_OBSERVATION_SNAPSHOT: bytes += FILE_DEVICE_BYTES; break;
            default: return 0;
        }
        if(!file_add_size(size, 1, bytes)) return 0;
    }
    return 1;
}

static void file_write_tick(s_file_writer *writer, const s_input_recorded_tick *record)
{
    const s_input_frame *frame = &record->packet.frame;
    uint64_t body_size;
    size_t index;
    if(!file_tick_size(record, &body_size))
    {
        writer->status = INPUT_RECORDING_FILE_INVALID_DATA;
        return;
    }
    file_write_u64(writer, body_size);
    file_write_u64(writer, record->tick_id);
    file_write_u64(writer, record->context_id);
    file_write_u64(writer, record->world_time);
    file_write_u64(writer, record->completion.world_time);
    file_write_u32(writer, (uint32_t)record->completion.outcome);
    file_write_u64(writer, (uint64_t)frame->observation_count);
    file_write_u64(writer, (uint64_t)frame->event_count);
    file_write_u64(writer, (uint64_t)record->packet.fence_count);
    file_write_devices(writer, &frame->devices);
    for(index = 0; index < frame->observation_count; ++index)
    {
        const s_input_observation *observation = &frame->observations[index];
        file_write_u32(writer, (uint32_t)observation->type);
        file_write_u64(writer, observation->ticks);
        file_write_u32(writer, (uint32_t)observation->focused);
        file_write_u32(writer, (uint32_t)observation->host_suppressed);
        switch(observation->type)
        {
            case INPUT_OBSERVATION_EVENT:
                file_write_event(writer, &observation->data.event);
                break;
            case INPUT_OBSERVATION_TOUCH:
                file_write_u64(writer, observation->data.touch);
                break;
            case INPUT_OBSERVATION_SNAPSHOT:
                file_write_devices(writer, &observation->data.snapshot);
                break;
            default: break;
        }
    }
    for(index = 0; index < frame->event_count; ++index)
    {
        file_write_i32(writer, frame->events[index].player_index);
        file_write_u64(writer, (uint64_t)frame->events[index].observation_index);
    }
    for(index = 0; index < record->packet.fence_count; ++index)
    {
        const s_input_tick_fence *fence = &record->packet.fences[index];
        file_write_u64(writer, (uint64_t)fence->observation_offset);
        file_write_i32(writer, fence->player_index);
        file_write_u32(writer, fence->native_sources);
        file_write_u32(writer, (uint32_t)fence->preserve_baseline);
    }
}

static void file_write_payload(s_file_writer *writer, const s_input_recording *recording)
{
    size_t index;
    file_write_u64(writer, (uint64_t)recording->record_count);
    file_write_descriptor(writer, &recording->descriptor);
    for(index = 0; index < recording->record_count && writer->status == INPUT_RECORDING_FILE_OK; ++index)
        file_write_tick(writer, &recording->records[index]);
}

e_input_recording_file_status input_recording_file_write(FILE *stream,
    const s_input_recording *recording)
{
    s_input_replay validation = {0};
    s_file_writer measured = {0}, written = {0};
    unsigned char header[INPUT_RECORDING_FILE_HEADER_SIZE] = {0};
    if(!stream || !recording || !recording->initialized)
        return INPUT_RECORDING_FILE_INVALID_ARGUMENT;
    if(recording->state != INPUT_RECORDING_STOPPED || recording->staged_valid || recording->stop_requested)
        return INPUT_RECORDING_FILE_INVALID_STATE;
    if(!file_host_supported()) return INPUT_RECORDING_FILE_UNSUPPORTED_HOST;
    if(recording->descriptor.player_count > UINT32_MAX)
        return INPUT_RECORDING_FILE_INVALID_DATA;
    if(!input_replay_start(&validation, recording)) return INPUT_RECORDING_FILE_INVALID_DATA;
    input_replay_stop(&validation);
    if(ferror(stream)) return INPUT_RECORDING_FILE_IO_ERROR;
    measured.crc = UINT32_MAX;
    file_write_payload(&measured, recording);
    if(measured.status != INPUT_RECORDING_FILE_OK) return measured.status;
    memcpy(header, file_magic, FILE_MAGIC_BYTES);
    file_pack_u32(header + FILE_HEADER_VERSION, INPUT_RECORDING_FILE_VERSION);
    file_pack_u32(header + FILE_HEADER_SIZE, INPUT_RECORDING_FILE_HEADER_SIZE);
    file_pack_u32(header + FILE_HEADER_KEYS, FILE_KEY_COUNT);
    file_pack_u32(header + FILE_HEADER_CONTROLLERS, FILE_CONTROLLER_COUNT);
    file_pack_u32(header + FILE_HEADER_CONTROLLER_BUTTONS, FILE_CONTROLLER_BUTTON_COUNT);
    file_pack_u32(header + FILE_HEADER_MOUSE_BUTTONS, FILE_MOUSE_BUTTON_COUNT);
    file_pack_u32(header + FILE_HEADER_TEXT, FILE_TEXT_BYTES);
    file_pack_u32(header + FILE_HEADER_BINDINGS, FILE_BINDING_COUNT);
    file_pack_u32(header + FILE_HEADER_SCHEMA, INPUT_RECORDING_FILE_SOURCE_SCHEMA);
    file_pack_u64(header + FILE_HEADER_PAYLOAD_BYTES, measured.count);
    file_pack_u32(header + FILE_HEADER_PAYLOAD_CRC, measured.crc ^ UINT32_MAX);
    file_pack_u32(header + FILE_HEADER_CRC,
        file_crc_update(UINT32_MAX, header, FILE_HEADER_CRC) ^ UINT32_MAX);
    if(fwrite(header, 1, sizeof(header), stream) != sizeof(header))
        return INPUT_RECORDING_FILE_IO_ERROR;
    written.stream = stream;
    written.crc = UINT32_MAX;
    file_write_payload(&written, recording);
    if(written.status != INPUT_RECORDING_FILE_OK) return written.status;
    if(written.count != measured.count || written.crc != measured.crc)
        return INPUT_RECORDING_FILE_INVALID_DATA;
    if(fflush(stream) != 0 || ferror(stream)) return INPUT_RECORDING_FILE_IO_ERROR;
    return INPUT_RECORDING_FILE_OK;
}

static int file_read_bytes(s_file_reader *reader, void *bytes, size_t size)
{
    if(reader->status != INPUT_RECORDING_FILE_OK) return 0;
    if((uint64_t)size > reader->remaining)
    {
        reader->status = INPUT_RECORDING_FILE_INVALID_DATA;
        return 0;
    }
    if(fread(bytes, 1, size, reader->stream) != size)
    {
        reader->status = ferror(reader->stream) ? INPUT_RECORDING_FILE_IO_ERROR :
            INPUT_RECORDING_FILE_TRUNCATED;
        return 0;
    }
    reader->crc = file_crc_update(reader->crc, bytes, size);
    reader->remaining -= (uint64_t)size;
    return 1;
}

static uint32_t file_read_u32(s_file_reader *reader)
{
    unsigned char bytes[FILE_U32_BYTES] = {0};
    file_read_bytes(reader, bytes, sizeof(bytes));
    return file_unpack_u32(bytes);
}

static uint64_t file_read_u64(s_file_reader *reader)
{
    unsigned char bytes[FILE_U64_BYTES] = {0};
    file_read_bytes(reader, bytes, sizeof(bytes));
    return file_unpack_u64(bytes);
}

static int file_read_i32(s_file_reader *reader)
{
    uint32_t value = file_read_u32(reader);
    if(value <= INT32_MAX) return (int)value;
    /* Avoid an implementation-defined unsigned-to-signed conversion. The
     * complemented magnitude is always representable on a supported host. */
    return -1 - (int)(UINT32_MAX - value);
}

static int file_read_boolean(s_file_reader *reader)
{
    uint32_t value = file_read_u32(reader);
    if(value > 1 && reader->status == INPUT_RECORDING_FILE_OK)
        reader->status = INPUT_RECORDING_FILE_INVALID_DATA;
    return value == 1;
}

static void file_read_double(s_file_reader *reader, double *value)
{
    uint64_t bits = file_read_u64(reader);
    memcpy(value, &bits, sizeof(bits));
}

static void file_read_devices(s_file_reader *reader, s_input_device_state *devices)
{
    int key, slot;
    file_read_bytes(reader, devices->keyboard, FILE_KEY_COUNT);
    file_read_bytes(reader, devices->keyboard_suppressed, FILE_KEY_COUNT);
    for(key = 0; key < FILE_KEY_COUNT; ++key)
        if((devices->keyboard[key] > 1 || devices->keyboard_suppressed[key] > 1) &&
           reader->status == INPUT_RECORDING_FILE_OK)
            reader->status = INPUT_RECORDING_FILE_INVALID_DATA;
    for(slot = 0; slot < FILE_CONTROLLER_COUNT; ++slot)
        devices->controllers[slot] = file_read_u64(reader);
    devices->touch = file_read_u64(reader);
    devices->ticks = file_read_u64(reader);
    devices->focused = file_read_boolean(reader);
    devices->focus_regained = file_read_boolean(reader);
    devices->controllers_enabled = file_read_boolean(reader);
}

static void file_read_event(s_file_reader *reader, s_player_input_event *event)
{
    uint32_t type = file_read_u32(reader), device = file_read_u32(reader);
    if(type <= FILE_EVENT_NONE || type >= FILE_EVENT_END || device > FILE_DEVICE_CONTROLLER)
    {
        if(reader->status == INPUT_RECORDING_FILE_OK) reader->status = INPUT_RECORDING_FILE_INVALID_DATA;
        return;
    }
    event->type = (e_input_event_type)type;
    event->device = (e_input_device)device;
    event->device_index = file_read_i32(reader);
    event->code = file_read_i32(reader);
    event->keycode = file_read_i32(reader);
    event->modifiers = file_read_u32(reader);
    event->value = file_read_i32(reader);
    event->length = file_read_i32(reader);
    file_read_double(reader, &event->x);
    file_read_double(reader, &event->y);
    file_read_double(reader, &event->dx);
    file_read_double(reader, &event->dy);
    event->inside = file_read_i32(reader);
    file_read_bytes(reader, event->text, FILE_TEXT_BYTES);
}

static int file_count_fits(s_file_reader *reader, uint64_t count, size_t element_size)
{
    if(count > SIZE_MAX / element_size)
    {
        if(reader->status == INPUT_RECORDING_FILE_OK) reader->status = INPUT_RECORDING_FILE_INVALID_DATA;
        return 0;
    }
    return reader->status == INPUT_RECORDING_FILE_OK;
}

static void file_read_descriptor(s_file_reader *reader,
    s_input_recording_descriptor *descriptor, uint64_t record_count)
{
    uint32_t player_count;
    uint64_t required = 0;
    size_t player;
    int binding;
    descriptor->first_tick_id = file_read_u64(reader);
    descriptor->context_id = file_read_u64(reader);
    descriptor->world_time = file_read_u64(reader);
    player_count = file_read_u32(reader);
    descriptor->keyboard_owner = file_read_i32(reader);
    descriptor->mouse_owner = file_read_i32(reader);
    descriptor->relative_mouse_supported = file_read_boolean(reader);
    for(binding = 0; binding < FILE_BINDING_COUNT; ++binding)
        descriptor->default_settings[binding] = file_read_i32(reader);
    file_read_devices(reader, &descriptor->baseline);
    if(reader->status != INPUT_RECORDING_FILE_OK) return;
    if(!player_count || player_count > INT_MAX ||
       !file_count_fits(reader, player_count, sizeof(*descriptor->players)) ||
       !file_add_size(&required, record_count, FILE_TICK_MIN_BYTES) ||
       !file_add_size(&required, player_count, FILE_CONFIG_BYTES) || required > reader->remaining ||
       descriptor->first_tick_id == UINT64_MAX ||
       record_count > UINT64_MAX - descriptor->first_tick_id)
    {
        reader->status = INPUT_RECORDING_FILE_INVALID_DATA;
        return;
    }
    if(!input_recording_descriptor_resize(descriptor, player_count))
    {
        reader->status = INPUT_RECORDING_FILE_OUT_OF_MEMORY;
        return;
    }
    for(player = 0; player < descriptor->player_count && reader->status == INPUT_RECORDING_FILE_OK; ++player)
    {
        s_input_recording_player_config *config = &descriptor->players[player];
        config->processing = file_read_u32(reader);
        for(binding = 0; binding < FILE_BINDING_COUNT; ++binding)
            config->settings[binding] = file_read_i32(reader);
        config->text_enabled = file_read_boolean(reader);
        config->mouse_relative = file_read_boolean(reader);
        config->cursor_visible = file_read_boolean(reader);
    }
    if(reader->status == INPUT_RECORDING_FILE_OK && !input_recording_descriptor_valid(descriptor))
        reader->status = INPUT_RECORDING_FILE_INVALID_DATA;
}

static void file_read_tick_body(s_file_reader *reader, s_input_recorded_tick *record,
    const s_input_recording_descriptor *descriptor, size_t index, size_t record_count)
{
    s_input_frame *frame = &record->packet.frame;
    uint64_t observations, routes, fences, required = 0;
    uint32_t outcome;
    size_t item;
    record->tick_id = file_read_u64(reader);
    record->context_id = file_read_u64(reader);
    record->world_time = file_read_u64(reader);
    record->completion.world_time = file_read_u64(reader);
    outcome = file_read_u32(reader);
    observations = file_read_u64(reader);
    routes = file_read_u64(reader);
    fences = file_read_u64(reader);
    file_read_devices(reader, &frame->devices);
    if(reader->status != INPUT_RECORDING_FILE_OK) return;
    if(record->tick_id != descriptor->first_tick_id + (uint64_t)index ||
       record->context_id != descriptor->context_id ||
       (outcome != FILE_OUTCOME_ADVANCED &&
        (outcome != FILE_OUTCOME_RETIRED || index != record_count - 1)) ||
       !file_count_fits(reader, observations, sizeof(*frame->observations)) ||
       !file_count_fits(reader, routes, sizeof(*frame->events)) ||
       !file_count_fits(reader, fences, sizeof(*record->packet.fences)) ||
       !file_add_size(&required, observations, FILE_OBSERVATION_BYTES) ||
       !file_add_size(&required, routes, FILE_ROUTE_BYTES) ||
       !file_add_size(&required, fences, FILE_FENCE_BYTES) || required > reader->remaining)
    {
        reader->status = INPUT_RECORDING_FILE_INVALID_DATA;
        return;
    }
    record->completion.outcome = (e_input_tick_outcome)outcome;
    if(observations)
    {
        frame->observations = (calloc)((size_t)observations, sizeof(*frame->observations));
        if(!frame->observations) goto allocation_failed;
        frame->observation_count = frame->observation_capacity = (size_t)observations;
    }
    if(routes)
    {
        frame->events = (calloc)((size_t)routes, sizeof(*frame->events));
        if(!frame->events) goto allocation_failed;
        frame->event_count = frame->event_capacity = (size_t)routes;
    }
    if(fences)
    {
        record->packet.fences = (calloc)((size_t)fences, sizeof(*record->packet.fences));
        if(!record->packet.fences) goto allocation_failed;
        record->packet.fence_count = record->packet.fence_capacity = (size_t)fences;
    }
    for(item = 0; item < frame->observation_count && reader->status == INPUT_RECORDING_FILE_OK; ++item)
    {
        s_input_observation *observation = &frame->observations[item];
        uint32_t type = file_read_u32(reader);
        observation->ticks = file_read_u64(reader);
        observation->focused = file_read_boolean(reader);
        observation->host_suppressed = file_read_boolean(reader);
        if(reader->status != INPUT_RECORDING_FILE_OK) return;
        if(type <= FILE_OBSERVATION_NONE || type >= FILE_OBSERVATION_END)
        {
            reader->status = INPUT_RECORDING_FILE_INVALID_DATA;
            return;
        }
        observation->type = (e_input_observation_type)type;
        switch(observation->type)
        {
            case INPUT_OBSERVATION_EVENT:
                file_read_event(reader, &observation->data.event);
                observation->data.event.ticks = observation->ticks;
                break;
            case INPUT_OBSERVATION_TOUCH:
                observation->data.touch = file_read_u64(reader);
                break;
            case INPUT_OBSERVATION_SNAPSHOT:
                file_read_devices(reader, &observation->data.snapshot);
                /* Redundant snapshot metadata must agree. Normalizing it
                 * here would hide an invalid source before core validation. */
                if(reader->status == INPUT_RECORDING_FILE_OK &&
                   (observation->data.snapshot.ticks != observation->ticks ||
                    observation->data.snapshot.focused != observation->focused))
                    reader->status = INPUT_RECORDING_FILE_INVALID_DATA;
                break;
            default: break;
        }
    }
    for(item = 0; item < frame->event_count && reader->status == INPUT_RECORDING_FILE_OK; ++item)
    {
        s_input_frame_event *route = &frame->events[item];
        uint64_t origin;
        route->player_index = file_read_i32(reader);
        origin = file_read_u64(reader);
        if(reader->status != INPUT_RECORDING_FILE_OK) return;
        if(route->player_index < 0 || (size_t)route->player_index >= descriptor->player_count ||
           origin >= observations || frame->observations[(size_t)origin].type != INPUT_OBSERVATION_EVENT)
        {
            reader->status = INPUT_RECORDING_FILE_INVALID_DATA;
            return;
        }
        route->observation_index = (size_t)origin;
        memcpy(&route->event, &frame->observations[(size_t)origin].data.event, sizeof(route->event));
    }
    for(item = 0; item < record->packet.fence_count && reader->status == INPUT_RECORDING_FILE_OK; ++item)
    {
        s_input_tick_fence *fence = &record->packet.fences[item];
        uint64_t offset = file_read_u64(reader);
        fence->player_index = file_read_i32(reader);
        fence->native_sources = file_read_u32(reader);
        fence->preserve_baseline = file_read_boolean(reader);
        if(offset > observations)
        {
            if(reader->status == INPUT_RECORDING_FILE_OK) reader->status = INPUT_RECORDING_FILE_INVALID_DATA;
            return;
        }
        fence->observation_offset = (size_t)offset;
    }
    if(reader->status == INPUT_RECORDING_FILE_OK && reader->remaining)
        reader->status = INPUT_RECORDING_FILE_INVALID_DATA;
    return;

allocation_failed:
    reader->status = INPUT_RECORDING_FILE_OUT_OF_MEMORY;
}

static void file_read_payload(s_file_reader *reader, s_input_recording *recording)
{
    uint64_t record_count = file_read_u64(reader);
    size_t index;
    if(!file_count_fits(reader, record_count, sizeof(*recording->records))) return;
    file_read_descriptor(reader, &recording->descriptor, record_count);
    if(reader->status != INPUT_RECORDING_FILE_OK) return;
    if(record_count)
    {
        recording->records = (calloc)((size_t)record_count, sizeof(*recording->records));
        if(!recording->records)
        {
            reader->status = INPUT_RECORDING_FILE_OUT_OF_MEMORY;
            return;
        }
        /* Zeroed unvisited records make every partial-decode cleanup safe. */
        recording->record_count = recording->record_capacity = (size_t)record_count;
    }
    for(index = 0; index < recording->record_count && reader->status == INPUT_RECORDING_FILE_OK; ++index)
    {
        uint64_t body_size = file_read_u64(reader);
        s_file_reader body = *reader;
        if(reader->status != INPUT_RECORDING_FILE_OK) return;
        if(body_size < FILE_TICK_BODY_BYTES || body_size > reader->remaining)
        {
            reader->status = INPUT_RECORDING_FILE_INVALID_DATA;
            return;
        }
        body.remaining = body_size;
        file_read_tick_body(&body, &recording->records[index], &recording->descriptor,
            index, recording->record_count);
        reader->status = body.status;
        if(reader->status != INPUT_RECORDING_FILE_OK) return;
        reader->remaining -= body_size;
        reader->crc = body.crc;
    }
    if(reader->status == INPUT_RECORDING_FILE_OK && reader->remaining)
        reader->status = INPUT_RECORDING_FILE_INVALID_DATA;
    recording->state = INPUT_RECORDING_STOPPED;
}

static e_input_recording_file_status file_read_header(FILE *stream,
    unsigned char *header)
{
    if(fread(header, 1, INPUT_RECORDING_FILE_HEADER_SIZE, stream) != INPUT_RECORDING_FILE_HEADER_SIZE)
        return ferror(stream) ? INPUT_RECORDING_FILE_IO_ERROR : INPUT_RECORDING_FILE_TRUNCATED;
    if(memcmp(header, file_magic, FILE_MAGIC_BYTES)) return INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT;
    if((file_crc_update(UINT32_MAX, header, FILE_HEADER_CRC) ^ UINT32_MAX) !=
       file_unpack_u32(header + FILE_HEADER_CRC)) return INPUT_RECORDING_FILE_CHECKSUM_MISMATCH;
    if(file_unpack_u32(header + FILE_HEADER_VERSION) != INPUT_RECORDING_FILE_VERSION ||
       file_unpack_u32(header + FILE_HEADER_SIZE) != INPUT_RECORDING_FILE_HEADER_SIZE ||
       file_unpack_u32(header + FILE_HEADER_FLAGS) != 0 ||
       file_unpack_u32(header + FILE_HEADER_KEYS) != FILE_KEY_COUNT ||
       file_unpack_u32(header + FILE_HEADER_CONTROLLERS) != FILE_CONTROLLER_COUNT ||
       file_unpack_u32(header + FILE_HEADER_CONTROLLER_BUTTONS) != FILE_CONTROLLER_BUTTON_COUNT ||
       file_unpack_u32(header + FILE_HEADER_MOUSE_BUTTONS) != FILE_MOUSE_BUTTON_COUNT ||
       file_unpack_u32(header + FILE_HEADER_TEXT) != FILE_TEXT_BYTES ||
       file_unpack_u32(header + FILE_HEADER_BINDINGS) != FILE_BINDING_COUNT ||
       file_unpack_u32(header + FILE_HEADER_SCHEMA) != INPUT_RECORDING_FILE_SOURCE_SCHEMA)
        return INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT;
    return INPUT_RECORDING_FILE_OK;
}

static e_input_recording_file_status file_require_eof(FILE *stream)
{
    if(fgetc(stream) != EOF) return INPUT_RECORDING_FILE_TRAILING_DATA;
    return ferror(stream) ? INPUT_RECORDING_FILE_IO_ERROR : INPUT_RECORDING_FILE_OK;
}

static int file_destination_ready(const s_input_recording *recording)
{
    return recording && recording->initialized &&
        recording->state >= INPUT_RECORDING_EMPTY && recording->state <= INPUT_RECORDING_FAILED &&
        recording->state != INPUT_RECORDING_ACTIVE && !recording->staged_valid &&
        !recording->stop_requested && recording->generation != UINT64_MAX &&
        recording->record_count <= recording->record_capacity &&
        recording->record_capacity <= SIZE_MAX / sizeof(*recording->records) &&
        ((recording->record_capacity && recording->records) ||
         (!recording->record_capacity && !recording->records));
}

e_input_recording_file_status input_recording_file_read(FILE *stream,
    s_input_recording *recording)
{
    unsigned char header[INPUT_RECORDING_FILE_HEADER_SIZE], repeated_header[INPUT_RECORDING_FILE_HEADER_SIZE];
    unsigned char scan[FILE_SCAN_BYTES];
    fpos_t beginning;
    s_file_reader reader = {0};
    s_input_recording loaded;
    s_input_replay validation = {0};
    e_input_recording_file_status status;
    uint64_t payload_size;
    uint32_t payload_crc;
    if(!stream || !recording || !recording->initialized)
        return INPUT_RECORDING_FILE_INVALID_ARGUMENT;
    if(!file_destination_ready(recording)) return INPUT_RECORDING_FILE_INVALID_STATE;
    if(!file_host_supported()) return INPUT_RECORDING_FILE_UNSUPPORTED_HOST;
    if(ferror(stream) || fgetpos(stream, &beginning) != 0) return INPUT_RECORDING_FILE_IO_ERROR;
    status = file_read_header(stream, header);
    if(status != INPUT_RECORDING_FILE_OK) return status;
    payload_size = file_unpack_u64(header + FILE_HEADER_PAYLOAD_BYTES);
    payload_crc = file_unpack_u32(header + FILE_HEADER_PAYLOAD_CRC);
    reader.stream = stream;
    reader.remaining = payload_size;
    reader.crc = UINT32_MAX;
    /* Scan first with fixed stack storage. A short file cannot turn its
     * declared counts into speculative large allocations before EOF is known. */
    while(reader.remaining && reader.status == INPUT_RECORDING_FILE_OK)
    {
        size_t size = reader.remaining < sizeof(scan) ? (size_t)reader.remaining : sizeof(scan);
        file_read_bytes(&reader, scan, size);
    }
    if(reader.status != INPUT_RECORDING_FILE_OK) return reader.status;
    if((reader.crc ^ UINT32_MAX) != payload_crc) return INPUT_RECORDING_FILE_CHECKSUM_MISMATCH;
    status = file_require_eof(stream);
    if(status != INPUT_RECORDING_FILE_OK) return status;
    if(payload_size < FILE_PAYLOAD_PREFIX_BYTES + FILE_CONFIG_BYTES)
        return INPUT_RECORDING_FILE_INVALID_DATA;
    if(fsetpos(stream, &beginning) != 0) return INPUT_RECORDING_FILE_IO_ERROR;
    status = file_read_header(stream, repeated_header);
    if(status != INPUT_RECORDING_FILE_OK) return status;
    if(memcmp(header, repeated_header, sizeof(header))) return INPUT_RECORDING_FILE_INVALID_DATA;
    input_recording_init(&loaded);
    reader.remaining = payload_size;
    reader.crc = UINT32_MAX;
    reader.status = INPUT_RECORDING_FILE_OK;
    file_read_payload(&reader, &loaded);
    status = reader.status;
    if(status == INPUT_RECORDING_FILE_OK && (reader.crc ^ UINT32_MAX) != payload_crc)
        status = INPUT_RECORDING_FILE_CHECKSUM_MISMATCH;
    if(status == INPUT_RECORDING_FILE_OK) status = file_require_eof(stream);
    if(status == INPUT_RECORDING_FILE_OK && !input_replay_start(&validation, &loaded))
        status = INPUT_RECORDING_FILE_INVALID_DATA;
    input_replay_stop(&validation);
    if(status == INPUT_RECORDING_FILE_OK)
    {
        /* Reuse the core's transactional replacement/generation gate. Its
         * final descriptor copy can fail with the old recording untouched.
         * Afterwards ownership transfer cannot allocate or fail. */
        if(!input_recording_start(recording, &loaded.descriptor))
            status = INPUT_RECORDING_FILE_OUT_OF_MEMORY;
        else
        {
            recording->records = loaded.records;
            recording->record_count = loaded.record_count;
            recording->record_capacity = loaded.record_capacity;
            recording->state = INPUT_RECORDING_STOPPED;
            loaded.records = NULL;
            loaded.record_count = loaded.record_capacity = 0;
        }
    }
    input_recording_free(&loaded);
    return status;
}

const char *input_recording_file_status_string(e_input_recording_file_status status)
{
    switch(status)
    {
        case INPUT_RECORDING_FILE_OK: return "success";
        case INPUT_RECORDING_FILE_INVALID_ARGUMENT: return "invalid argument";
        case INPUT_RECORDING_FILE_INVALID_STATE: return "recording state does not permit this file operation";
        case INPUT_RECORDING_FILE_UNSUPPORTED_HOST: return "unsupported host scalar representation";
        case INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT: return "unsupported input container or source schema";
        case INPUT_RECORDING_FILE_INVALID_DATA: return "invalid input recording data";
        case INPUT_RECORDING_FILE_TRUNCATED: return "truncated input container";
        case INPUT_RECORDING_FILE_CHECKSUM_MISMATCH: return "input container checksum mismatch";
        case INPUT_RECORDING_FILE_TRAILING_DATA: return "trailing input container data";
        case INPUT_RECORDING_FILE_IO_ERROR: return "input container I/O failure";
        case INPUT_RECORDING_FILE_OUT_OF_MEMORY: return "unable to allocate input recording storage";
        default: return "unknown input container status";
    }
}
