/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Legacy INP10 storage and session ownership, independent of SDL, rendering
 * and engine object layouts. Application changes go through the small bridge
 * declared in the header. This is compatibility code, not a tick codec.
 */
#include "legacy_input_recorder.h"

#include <stdlib.h>
#include <string.h>

a_playrecstatus *playrecstatus = NULL;

/*
 * Caskey, Damon V.
 * 2026-11-30
 *
 * Keep ownership, valid record count, and playback cursor separate. These
 * storage helpers deliberately do not poll devices or execute input hooks.
 * The engine adapter supplies native masks, clock/RNG values and save paths;
 * this module owns session transitions, buffers and file validation. INP10's
 * existing refresh timing and host-native representation remain unchanged.
 */
enum
{
    INPUT_RECORDER_GROWTH = 4096,
    INPUT_RECORDER_HEADER_U32_COUNT = 4
};

static const char input_recorder_magic[] = "INP10";

static int input_recorder_close(a_playrecstatus *recorder)
{
    FILE *handle;

    if(!recorder || !recorder->handle)
    {
        return 1;
    }

    /* Relinquish ownership before closing, including a failed close. */
    handle = recorder->handle;
    recorder->handle = NULL;
    return fclose(handle) == 0;
}

static int input_recorder_clear(a_playrecstatus *recorder)
{
    int success;

    if(!recorder)
    {
        return 1;
    }

    success = input_recorder_close(recorder);
    free(recorder->buffer);
    recorder->buffer = NULL;
    recorder->buffer_capacity = 0;
    recorder->status = A_REC_STOP;
    recorder->begin = 0;
    recorder->synctime = 0;
    recorder->totsynctime = 0;
    recorder->starttime = 0;
    recorder->endtime = 0;
    recorder->cseed = 0;
    recorder->seed = 0;
    recorder->ticks = 0;
    return success;
}

static int input_recorder_path(const a_playrecstatus *recorder,
                               char *path, size_t capacity)
{
    char default_path[LEGACY_INPUT_RECORDER_DEFAULT_PATH_CAPACITY];
    const char *directory;
    const char *separator = "";
    size_t length;
    int written;

    if(!recorder || !recorder->filename[0] || !path || !capacity)
    {
        return 0;
    }

    directory = recorder->path;
    if(!directory[0])
    {
        legacy_input_recorder_default_path(default_path);
        directory = default_path;
    }

    length = strlen(directory);
    if(length && directory[length - 1] != '/' && directory[length - 1] != '\\')
    {
        separator = "/";
    }

    /* Both input strings can approach LEGACY_INPUT_RECORDER_NAME_CAPACITY independently. */
    written = snprintf(path, capacity, "%s%s%s",
                       directory, separator, recorder->filename);
    return written >= 0 && (size_t)written < capacity;
}

static int input_recorder_reserve(a_playrecstatus *recorder, size_t required)
{
    size_t blocks, capacity;
    RecKeys *grown;

    if(required <= recorder->buffer_capacity)
    {
        return 1;
    }
    if(required > SIZE_MAX / sizeof(*grown))
    {
        return 0;
    }

    blocks = (required - 1) / INPUT_RECORDER_GROWTH + 1;
    if(blocks > SIZE_MAX / INPUT_RECORDER_GROWTH)
    {
        return 0;
    }
    capacity = blocks * INPUT_RECORDER_GROWTH;
    if(capacity > SIZE_MAX / sizeof(*grown))
    {
        return 0;
    }

    /* The engine's allocation macros terminate on failure. This owner can
     * retain/finalize its valid prefix and report failure instead. */
    grown = (realloc)(recorder->buffer, capacity * sizeof(*grown));
    if(!grown)
    {
        return 0;
    }

    /* Only initialized records are ever read or written. Unused capacity
     * needs neither sentinel records nor a partial byte-count memset. */
    recorder->buffer = grown;
    recorder->buffer_capacity = capacity;
    return 1;
}

/* Preserve the current INP10 header representation while converting its
 * 32-bit stored values explicitly to/from the wider runtime members. */
static int replay_read_u32(FILE *file, uint64_t *value)
{
    uint32_t stored;

    if(fread(&stored, sizeof(stored), 1, file) != 1)
    {
        return 0;
    }
    *value = stored;
    return 1;
}

static int replay_write_u32(FILE *file, uint64_t value)
{
    uint32_t stored;

    if(value > UINT32_MAX)
    {
        return 0;
    }
    stored = (uint32_t)value;
    return fwrite(&stored, sizeof(stored), 1, file) == 1;
}

static int input_recorder_write(a_playrecstatus *recorder)
{
    char path[LEGACY_INPUT_RECORDER_DEFAULT_PATH_CAPACITY + LEGACY_INPUT_RECORDER_NAME_CAPACITY + 2];
    size_t count;
    int success;

    /* Validate before opening/truncating the destination. INP10 still has
     * four 32-bit header fields; the future format can widen that contract. */
    if(recorder->starttime > UINT32_MAX || recorder->endtime > UINT32_MAX
       || recorder->totsynctime > UINT32_MAX || recorder->cseed > UINT32_MAX
       || recorder->totsynctime > recorder->buffer_capacity
       || (recorder->totsynctime && !recorder->buffer)
       || !input_recorder_path(recorder, path, sizeof(path)))
    {
        legacy_input_recorder_log("Unable to save recorded inputs: invalid destination or INP10 values.\n");
        return 0;
    }

    recorder->handle = fopen(path, "wb");
    if(!recorder->handle)
    {
        legacy_input_recorder_log("Unable to open recorded inputs for writing: %s\n", path);
        return 0;
    }

    count = (size_t)recorder->totsynctime;
    success = fwrite(input_recorder_magic, sizeof(input_recorder_magic), 1,
                     recorder->handle) == 1
        && replay_write_u32(recorder->handle, recorder->starttime)
        && replay_write_u32(recorder->handle, recorder->endtime)
        && replay_write_u32(recorder->handle, recorder->totsynctime)
        && replay_write_u32(recorder->handle, recorder->cseed)
        && fwrite(&recorder->seed, sizeof(recorder->seed), 1, recorder->handle) == 1
        && fwrite(&recorder->ticks, sizeof(recorder->ticks), 1, recorder->handle) == 1;
    if(success && count)
    {
        success = fwrite(recorder->buffer, sizeof(*recorder->buffer),
                         count, recorder->handle) == count;
    }
    if(fflush(recorder->handle) != 0)
    {
        success = 0;
    }
    if(!input_recorder_close(recorder))
    {
        success = 0;
    }
    if(!success)
    {
        legacy_input_recorder_log("Unable to finish writing recorded inputs: %s\n", path);
    }
    return success;
}

static int input_recorder_read(a_playrecstatus *recorder)
{
    a_playrecstatus loaded = {0};
    char path[LEGACY_INPUT_RECORDER_DEFAULT_PATH_CAPACITY + LEGACY_INPUT_RECORDER_NAME_CAPACITY + 2];
    char magic[sizeof(input_recorder_magic)];
    const size_t header_size = sizeof(input_recorder_magic)
        + INPUT_RECORDER_HEADER_U32_COUNT * sizeof(uint32_t)
        + sizeof(loaded.seed) + sizeof(loaded.ticks);
    long length;
    uint64_t payload_size, payload_count;
    size_t count, index;

    if(!input_recorder_path(recorder, path, sizeof(path)))
    {
        legacy_input_recorder_log("Unable to load recorded inputs: invalid destination.\n");
        return 0;
    }
    loaded.handle = fopen(path, "rb");
    if(!loaded.handle)
    {
        legacy_input_recorder_log("Unable to open recorded inputs for reading: %s\n", path);
        return 0;
    }

    /* Validate the complete file size before using any declared frame
     * count for allocation. World time is never an allocation dimension. */
    if(fseek(loaded.handle, 0, SEEK_END) != 0
       || (length = ftell(loaded.handle)) < 0
       || (uint64_t)length < header_size
       || fseek(loaded.handle, 0, SEEK_SET) != 0
       || fread(magic, sizeof(magic), 1, loaded.handle) != 1
       || memcmp(magic, input_recorder_magic, sizeof(magic)) != 0
       || !replay_read_u32(loaded.handle, &loaded.starttime)
       || !replay_read_u32(loaded.handle, &loaded.endtime)
       || !replay_read_u32(loaded.handle, &loaded.totsynctime)
       || !replay_read_u32(loaded.handle, &loaded.cseed)
       || fread(&loaded.seed, sizeof(loaded.seed), 1, loaded.handle) != 1
       || fread(&loaded.ticks, sizeof(loaded.ticks), 1, loaded.handle) != 1)
    {
        goto invalid;
    }

    payload_size = (uint64_t)length - header_size;
    if(payload_size % sizeof(RecKeys))
    {
        goto invalid;
    }
    payload_count = payload_size / sizeof(RecKeys);

    /* Historical INP10 writers saved one extra complete trailing record.
     * Honor their declared count while accepting that specific layout.
     * New recordings have exactly count initialized records, including zero. */
    if((payload_count != loaded.totsynctime
        && payload_count != loaded.totsynctime + 1)
       || loaded.totsynctime > SIZE_MAX / sizeof(RecKeys))
    {
        goto invalid;
    }

    count = (size_t)loaded.totsynctime;
    if(count)
    {
        loaded.buffer = (malloc)(count * sizeof(*loaded.buffer));
        if(!loaded.buffer
           || fread(loaded.buffer, sizeof(*loaded.buffer), count,
                    loaded.handle) != count)
        {
            goto invalid;
        }
    }
    loaded.buffer_capacity = count;

    for(index = 0; index < count; ++index)
    {
        if(loaded.buffer[index].synctime != index
           || loaded.buffer[index].interval > UINT32_MAX
           || (!index && loaded.buffer[index].time != loaded.starttime))
        {
            goto invalid;
        }
    }
    if(!input_recorder_close(&loaded))
    {
        goto invalid;
    }

    /* Publish only a completely validated session. Keep the selected
     * destination while transferring ownership of the validated buffer. */
    memcpy(loaded.path, recorder->path, sizeof(loaded.path));
    memcpy(loaded.filename, recorder->filename, sizeof(loaded.filename));
    loaded.status = A_REC_PLAY;
    loaded.begin = 1;
    if(!input_recorder_clear(recorder))
    {
        goto invalid;
    }
    *recorder = loaded;
    return 1;

invalid:
    legacy_input_recorder_log("Unable to load recorded inputs: incomplete or invalid INP10 file: %s\n", path);
    input_recorder_clear(&loaded);
    return 0;
}

/*
 * Caskey, Damon V.
 * 2026-11-30
 *
 * Validate a replacement before finalizing the previous session. In
 * particular, stopping must still use the previous session's filename.
 * Starting only arms the mode; update() owns the first capture/application.
 */
int startRecordInputs(a_recstatus status, const char *path, const char *filename)
{
    a_playrecstatus requested = {0};
    char full_path[LEGACY_INPUT_RECORDER_DEFAULT_PATH_CAPACITY + LEGACY_INPUT_RECORDER_NAME_CAPACITY + 2];

    if(!playrecstatus || (status != A_REC_REC && status != A_REC_PLAY)
       || !filename || !filename[0] || strlen(filename) >= sizeof(requested.filename)
       || (path && strlen(path) >= sizeof(requested.path)))
    {
        return 0;
    }

    if(path)
    {
        memcpy(requested.path, path, strlen(path) + 1);
    }
    memcpy(requested.filename, filename, strlen(filename) + 1);
    if(!input_recorder_path(&requested, full_path, sizeof(full_path)))
    {
        return 0;
    }
    if(!stopRecordInputs())
    {
        return 0;
    }

    memcpy(playrecstatus->path, requested.path, sizeof(playrecstatus->path));
    memcpy(playrecstatus->filename, requested.filename, sizeof(playrecstatus->filename));
    playrecstatus->status = status;
    return 1;
}

int recordInputs(void)
{
    RecKeys record = {0};
    size_t index;

    if(!playrecstatus || playrecstatus->status != A_REC_REC)
    {
        return 0;
    }
    if(playrecstatus->totsynctime >= UINT32_MAX
       || playrecstatus->totsynctime >= SIZE_MAX / sizeof(RecKeys)
       || !input_recorder_reserve(playrecstatus,
                                  (size_t)playrecstatus->totsynctime + 1))
    {
        legacy_input_recorder_log("Unable to extend recorded inputs.\n");
        return 0;
    }

    if(!playrecstatus->begin)
    {
        s_legacy_input_recorder_clock clock;
        legacy_input_recorder_clock(&clock);
        playrecstatus->starttime = clock.time;
        playrecstatus->seed = clock.seed;
        playrecstatus->cseed = clock.time;
        playrecstatus->ticks = clock.ticks;
        playrecstatus->begin = 1;
        srand((unsigned)playrecstatus->cseed);
    }

    legacy_input_recorder_capture(&record);
    record.synctime = playrecstatus->totsynctime;
    index = (size_t)playrecstatus->totsynctime;
    playrecstatus->buffer[index] = record;
    ++playrecstatus->totsynctime;
    playrecstatus->synctime = playrecstatus->totsynctime;
    return 1;
}

int playRecordedInputs(void)
{
    const RecKeys *record;
    uint64_t world_time;

    if(!playrecstatus || playrecstatus->status != A_REC_PLAY)
    {
        return 0;
    }
    if(!playrecstatus->begin)
    {
        if(!input_recorder_read(playrecstatus))
        {
            freeRecordedInputs();
            return 0;
        }
        /* Only a completely validated first load changes the application
         * context. Empty playback still cancels older native opportunities;
         * ordinary EOF never repeats this initialization. */
        legacy_input_recorder_begin_playback(playrecstatus);
    }

    /* Exhaustion is observed on the NEXT input refresh. A call that applies
     * the final record must remain in PLAY through inputrefresh/simulation. */
    if(playrecstatus->synctime >= playrecstatus->totsynctime)
    {
        stopRecordInputs();
        return 0;
    }

    record = &playrecstatus->buffer[(size_t)playrecstatus->synctime];
    world_time = legacy_input_recorder_world_time();
    if(world_time != record->time)
    {
        /* Changing the clock cannot restore entities or script state.
         * Stop at the first disagreement instead of pretending to rewind. */
        legacy_input_recorder_log("Recorded inputs stopped at record %llu: engine time %llu, recorded time %llu.\n",
               (unsigned long long)playrecstatus->synctime,
               (unsigned long long)world_time, (unsigned long long)record->time);
        freeRecordedInputs();
        return 0;
    }

    legacy_input_recorder_apply(record);
    ++playrecstatus->synctime;
    return 1;
}

int stopRecordInputs(void)
{
    int success = 1;

    if(!playrecstatus)
    {
        return 1;
    }
    if(playrecstatus->status == A_REC_REC)
    {
        if(!playrecstatus->begin)
        {
            /* An armed session can be stopped before its first refresh.
             * Save a valid empty recording without fabricating input frames. */
            s_legacy_input_recorder_clock clock;
            legacy_input_recorder_clock(&clock);
            playrecstatus->starttime = clock.time;
            playrecstatus->cseed = clock.time;
            playrecstatus->seed = clock.seed;
            playrecstatus->ticks = clock.ticks;
        }
        playrecstatus->endtime = legacy_input_recorder_world_time();
        success = input_recorder_write(playrecstatus);
    }
    if(!input_recorder_clear(playrecstatus))
    {
        success = 0;
    }
    return success;
}

int freeRecordedInputs(void)
{
    /* Explicit discard, including an already stopped or absent recorder. */
    return input_recorder_clear(playrecstatus);
}

a_playrecstatus* init_input_recorder(void)
{
    if(!playrecstatus)
    {
        playrecstatus = (calloc)(1, sizeof(*playrecstatus));
    }
    return playrecstatus;
}

void free_input_recorder(void)
{
    if(playrecstatus)
    {
        if(!stopRecordInputs())
        {
            legacy_input_recorder_log("Unable to finalize recorded inputs during shutdown.\n");
        }
        free(playrecstatus);
        playrecstatus = NULL;
    }
}
