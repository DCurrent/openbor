/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in the OpenBOR root for details.
 *
 * Damon V. Caskey
 * 2026-11-30
 * Exercise the repaired production recorder with ordinary recordings and
 * interrupted files. The runner extracts its real structures and functions;
 * only player state, the clock, RNG services and default directory are fixtures.
 */
#include <assert.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../engine/source/native_input.h"
#include "input_recorder_types.inc"

typedef uint32_t u32;
typedef uint64_t u64;

static unsigned checks;
#define CHECK(condition) do { ++checks; assert(condition); } while(0)

/* Keep the host fixture independent of the renderer and SDL headers. */
static struct
{
    key_mask_t keys, newkeys, releasekeys, playkeys;
    s_native_input_pending native_input_pending;
} player[MAX_PLAYERS];
static uint64_t _time;
static u32 interval;
static uint64_t fixture_seed;
static unsigned fixture_ticks;
static unsigned fixture_cseed;
static char fixture_directory[MAX_ARG_LEN];
static char last_open_path[MAX_ARG_LEN * 2 + 8];
static unsigned recorder_opens, recorder_closes;
static int fixture_fail_flush, fixture_fail_close;
a_playrecstatus *playrecstatus;

static uint64_t getseed(void) { return fixture_seed; }
static void srand32(uint64_t value) { fixture_seed = value; }
static unsigned timer_gettick(void) { return fixture_ticks; }
static void fixture_srand(unsigned value) { fixture_cseed = value; }

static void getBasePath(char *destination, char *name, int type)
{
    CHECK(strcmp(name, "Saves") == 0);
    CHECK(type == 0);
    strcpy(destination, fixture_directory);
}

/*
 * Damon V. Caskey - 2026-11-30.
 * Observe the path actually submitted by production code. Translate a
 * Windows separator only at the fixture filesystem boundary so both join
 * forms can be verified on the Linux test host using real file operations.
 */
static void native_path(char *destination, size_t capacity, const char *source)
{
    size_t i, length = strlen(source);
    CHECK(length < capacity);
    for(i = 0; i <= length; ++i)
        destination[i] = source[i] == '\\' ? '/' : source[i];
}

static FILE *fixture_fopen(const char *path, const char *mode)
{
    char normalized[MAX_ARG_LEN * 2 + 8];
    FILE *file;
    CHECK(strlen(path) < sizeof(last_open_path));
    strcpy(last_open_path, path);
    native_path(normalized, sizeof(normalized), path);
    file = fopen(normalized, mode);
    if(file) ++recorder_opens;
    return file;
}

static int fixture_fclose(FILE *file)
{
    int result;
    CHECK(file != NULL);
    ++recorder_closes;
    result = fclose(file);
    if(fixture_fail_close)
    {
        fixture_fail_close = 0;
        errno = EIO;
        return EOF;
    }
    return result;
}

static int fixture_fflush(FILE *file)
{
    CHECK(file != NULL);
    if(fixture_fail_flush)
    {
        fixture_fail_flush = 0;
        errno = EIO;
        return EOF;
    }
    return fflush(file);
}

#define fopen fixture_fopen
#define fclose fixture_fclose
#define fflush fixture_fflush
#define srand fixture_srand
#include "input_recorder_native.inc"
#undef srand
#undef fflush
#undef fclose
#undef fopen

/* Only variant transport is stubbed; the script entry point is production. */
typedef int HRESULT;
typedef int64_t LONG;
typedef struct
{
    VARTYPE vt;
    LONG lVal;
    int strVal;
} ScriptVariant;
#define S_OK ((HRESULT)0)
#define E_FAIL ((HRESULT)-1)
#define FAILED(value) ((value) < 0)
static const char *fixture_strings[4];

char *StrCache_Get(int index)
{
    CHECK(index >= 0 && index < 4);
    return (char *)fixture_strings[index];
}

void ScriptVariant_Clear(ScriptVariant *variant)
{
    memset(variant, 0, sizeof(*variant));
}

void ScriptVariant_ChangeType(ScriptVariant *variant, VARTYPE type)
{
    variant->vt = type;
}

HRESULT ScriptVariant_IntegerValue(ScriptVariant *variant, LONG *value)
{
    if(!variant || variant->vt != VT_INTEGER) return E_FAIL;
    *value = variant->lVal;
    return S_OK;
}

#include "input_recorder_script.inc"

static void file_path(char *destination, size_t capacity, const char *filename)
{
    int length = snprintf(destination, capacity, "%s/%s", fixture_directory, filename);
    CHECK(length >= 0 && (size_t)length < capacity);
}

static void set_destination(const char *directory, const char *filename)
{
    CHECK(strlen(directory) < sizeof(playrecstatus->path));
    CHECK(strlen(filename) < sizeof(playrecstatus->filename));
    strcpy(playrecstatus->path, directory);
    strcpy(playrecstatus->filename, filename);
}

static void expect_stopped(void)
{
    CHECK(playrecstatus != NULL);
    CHECK(playrecstatus->status == A_REC_STOP);
    CHECK(playrecstatus->begin == 0);
    CHECK(playrecstatus->handle == NULL);
    CHECK(playrecstatus->buffer == NULL);
    CHECK(playrecstatus->buffer_capacity == 0);
}

static void arm_recording(const char *directory, const char *filename)
{
    CHECK(stopRecordInputs());
    expect_stopped();
    fixture_seed = UINT64_C(0x12345678abcdef09);
    fixture_ticks = 9876;
    _time = 100;
    interval = 0;
    memset(player, 0, sizeof(player));
    CHECK(startRecordInputs(A_REC_REC, directory, filename));
    CHECK(playrecstatus->status == A_REC_REC);
    CHECK(playrecstatus->synctime == 0);
    CHECK(playrecstatus->totsynctime == 0);
    CHECK(playrecstatus->buffer == NULL);
}

static RecKeys make_sample(size_t index, uint64_t time, uint64_t elapsed)
{
    RecKeys sample;
    size_t p;
    memset(&sample, 0, sizeof(sample));
    for(p = 0; p < MAX_PLAYERS; ++p)
    {
        /* Upper mask bits verify that the codec keeps all 64 input bits. */
        sample.keys[p] = (UINT64_C(1) << (40 + p)) | (uint64_t)(index + p);
        sample.newkeys[p] = (UINT64_C(1) << (48 + p)) | (uint64_t)(index * 3 + p);
        sample.releasekeys[p] = (UINT64_C(1) << (52 + p)) | (uint64_t)(index * 5 + p);
        sample.playkeys[p] = (UINT64_C(1) << (56 + p)) | (uint64_t)(index * 7 + p);
    }
    sample.time = time;
    sample.interval = elapsed;
    sample.synctime = (uint64_t)index;
    return sample;
}

static void record_sample(const RecKeys *sample)
{
    size_t p;
    _time = sample->time;
    interval = (u32)sample->interval;
    for(p = 0; p < MAX_PLAYERS; ++p)
    {
        player[p].keys = sample->keys[p];
        player[p].newkeys = sample->newkeys[p];
        player[p].releasekeys = sample->releasekeys[p];
        player[p].playkeys = sample->playkeys[p];
    }
    CHECK(recordInputs());
    CHECK(playrecstatus->status == A_REC_REC);
    CHECK(playrecstatus->totsynctime == sample->synctime + 1);
    CHECK(playrecstatus->synctime == sample->synctime + 1);
    CHECK(playrecstatus->buffer_capacity >= playrecstatus->totsynctime);
    _time += sample->interval;
}

static size_t header_size(void)
{
    return sizeof("INP10") + 4 * sizeof(uint32_t) + sizeof(uint64_t) + sizeof(unsigned);
}

static void check_file_count(const char *filename, size_t count)
{
    char path[MAX_ARG_LEN * 2 + 8];
    char magic[sizeof("INP10")];
    uint32_t header[4];
    long bytes;
    FILE *file;
    file_path(path, sizeof(path), filename);
    file = fopen(path, "rb");
    CHECK(file != NULL);
    CHECK(fread(magic, sizeof(magic), 1, file) == 1);
    CHECK(memcmp(magic, "INP10", sizeof(magic)) == 0);
    CHECK(fread(header, sizeof(header), 1, file) == 1);
    CHECK(header[2] == count);
    CHECK(fseek(file, 0, SEEK_END) == 0);
    bytes = ftell(file);
    CHECK(bytes >= 0);
    CHECK((size_t)bytes == header_size() + count * sizeof(RecKeys));
    CHECK(fclose(file) == 0);
}

static void playback_samples(const char *filename, const RecKeys *samples, size_t count)
{
    size_t i, p;
    CHECK(stopRecordInputs());
    CHECK(startRecordInputs(A_REC_PLAY, fixture_directory, filename));
    fixture_seed = 0;
    fixture_cseed = 0;

    for(i = 0; i < count; ++i)
    {
        _time = samples[i].time;
        interval = 999;
        memset(player, 0, sizeof(player));
        CHECK(playRecordedInputs());
        CHECK(playrecstatus->status == A_REC_PLAY);
        CHECK(playrecstatus->totsynctime == count);
        CHECK(playrecstatus->synctime == i + 1);
        CHECK(_time == samples[i].time);
        CHECK(interval == samples[i].interval);
        for(p = 0; p < MAX_PLAYERS; ++p)
        {
            CHECK(player[p].keys == samples[i].keys[p]);
            CHECK(player[p].newkeys == samples[i].newkeys[p]);
            CHECK(player[p].releasekeys == samples[i].releasekeys[p]);
            CHECK(player[p].playkeys == samples[i].playkeys[p]);
        }
    }
    if(count)
    {
        CHECK(fixture_seed == UINT64_C(0x12345678abcdef09));
        CHECK(fixture_cseed == samples[0].time);
    }

    /* The last applied record owns its refresh; EOF is processed next time. */
    CHECK(!playRecordedInputs());
    expect_stopped();
    CHECK(stopRecordInputs());
    expect_stopped();
}

static void test_empty_stop(void)
{
    unsigned closes;
    arm_recording(fixture_directory, "empty.inp");
    closes = recorder_closes;
    CHECK(stopRecordInputs());
    expect_stopped();
    CHECK(stopRecordInputs());
    CHECK(recorder_closes == closes + 1);
    check_file_count("empty.inp", 0);
    playback_samples("empty.inp", NULL, 0);
}

static void test_roundtrip(size_t count, const char *filename, int same_time)
{
    size_t i;
    unsigned closes;
    uint64_t time = 100;
    RecKeys *samples = calloc(count, sizeof(*samples));
    CHECK(samples != NULL);
    arm_recording(fixture_directory, filename);
    for(i = 0; i < count; ++i)
    {
        uint64_t elapsed = same_time ? 0 : (uint64_t)(i % 3);
        samples[i] = make_sample(i, time, elapsed);
        record_sample(&samples[i]);
        time += elapsed;
    }
    closes = recorder_closes;
    CHECK(stopRecordInputs());
    expect_stopped();
    CHECK(recorder_closes == closes + 1);
    CHECK(stopRecordInputs());
    CHECK(recorder_closes == closes + 1);
    check_file_count(filename, count);
    playback_samples(filename, samples, count);
    free(samples);
}

/*
 * Damon V. Caskey - 2026-11-30.
 * Loading a recording replaces live pending opportunities. Subsequent
 * zero-tick records and EOF must leave the applied record's opportunity
 * available for its eventual native consumer.
 */
static void test_playback_pending_context(void)
{
    RecKeys samples[2];
    size_t i, p;

    arm_recording(fixture_directory, "pending_context.inp");
    for(i = 0; i < 2; ++i)
    {
        samples[i] = make_sample(i, 100, 0);
        record_sample(&samples[i]);
    }
    CHECK(stopRecordInputs());
    for(p = 0; p < MAX_PLAYERS; ++p)
    {
        player[p].native_input_pending.press = UINT64_MAX;
        player[p].native_input_pending.release = UINT64_MAX;
        player[p].native_input_pending.charge_eligible = UINT64_MAX;
    }
    CHECK(startRecordInputs(A_REC_PLAY, fixture_directory, "pending_context.inp"));
    CHECK(playRecordedInputs());
    for(p = 0; p < MAX_PLAYERS; ++p)
    {
        CHECK(player[p].native_input_pending.press == 0);
        CHECK(player[p].native_input_pending.release == 0);
        CHECK(player[p].native_input_pending.charge_eligible == 0);
        CHECK(player[p].playkeys == samples[0].playkeys[p]);
        player[p].native_input_pending.press = UINT64_C(1) << (40 + p);
        player[p].native_input_pending.release = UINT64_C(1) << (48 + p);
        player[p].native_input_pending.charge_eligible = UINT64_C(1) << (56 + p);
    }
    CHECK(playRecordedInputs());
    for(p = 0; p < MAX_PLAYERS; ++p)
    {
        CHECK(player[p].native_input_pending.press == (UINT64_C(1) << (40 + p)));
        CHECK(player[p].native_input_pending.release == (UINT64_C(1) << (48 + p)));
        CHECK(player[p].native_input_pending.charge_eligible == (UINT64_C(1) << (56 + p)));
        CHECK(player[p].playkeys == samples[1].playkeys[p]);
    }
    CHECK(!playRecordedInputs());
    expect_stopped();
    for(p = 0; p < MAX_PLAYERS; ++p)
    {
        CHECK(player[p].native_input_pending.press == (UINT64_C(1) << (40 + p)));
        CHECK(player[p].native_input_pending.release == (UINT64_C(1) << (48 + p)));
        CHECK(player[p].native_input_pending.charge_eligible == (UINT64_C(1) << (56 + p)));
        CHECK(player[p].playkeys == samples[1].playkeys[p]);
    }
}

static void copy_recording(const char *source_name, const char *target_name,
    size_t omit_tail, const RecKeys *extra, int bad_magic)
{
    char source_path[MAX_ARG_LEN * 2 + 8], target_path[MAX_ARG_LEN * 2 + 8];
    FILE *source, *target;
    long bytes;
    unsigned char *data;
    size_t length;
    file_path(source_path, sizeof(source_path), source_name);
    file_path(target_path, sizeof(target_path), target_name);
    source = fopen(source_path, "rb");
    CHECK(source != NULL);
    CHECK(fseek(source, 0, SEEK_END) == 0);
    bytes = ftell(source);
    CHECK(bytes > 0 && (size_t)bytes >= omit_tail);
    length = (size_t)bytes - omit_tail;
    CHECK(fseek(source, 0, SEEK_SET) == 0);
    data = malloc(length ? length : 1);
    CHECK(data != NULL);
    CHECK(fread(data, 1, length, source) == length);
    CHECK(fclose(source) == 0);
    if(bad_magic)
    {
        CHECK(length >= sizeof("INP10"));
        memcpy(data, "OTHER", sizeof("OTHER"));
    }
    target = fopen(target_path, "wb");
    CHECK(target != NULL);
    CHECK(fwrite(data, 1, length, target) == length);
    if(extra) CHECK(fwrite(extra, sizeof(*extra), 1, target) == 1);
    CHECK(fclose(target) == 0);
    free(data);
}

static void test_historical_extra_record(void)
{
    RecKeys samples[5], extra;
    size_t i;
    uint64_t time = 100;
    for(i = 0; i < 5; ++i)
    {
        samples[i] = make_sample(i, time, (uint64_t)(i % 3));
        time += samples[i].interval;
    }
    extra = make_sample(5, time, 0);
    copy_recording("five.inp", "historical.inp", 0, &extra, 0);
    playback_samples("historical.inp", samples, 5);
}

static void reject_file(const char *filename)
{
    unsigned opens, closes;
    CHECK(stopRecordInputs());
    set_destination(fixture_directory, filename);
    playrecstatus->status = A_REC_PLAY;
    opens = recorder_opens;
    closes = recorder_closes;
    CHECK(!playRecordedInputs());
    CHECK(stopRecordInputs());
    expect_stopped();
    CHECK(recorder_opens - opens == recorder_closes - closes);
    CHECK(stopRecordInputs());
}

static void test_interrupted_files(void)
{
    /* Ordinary interrupted header and payload writes must fail cleanly. */
    copy_recording("one.inp", "short_header.inp", sizeof(RecKeys) + header_size() - 12, NULL, 0);
    copy_recording("one.inp", "short_payload.inp", 1, NULL, 0);
    copy_recording("one.inp", "wrong_magic.inp", 0, NULL, 1);
    reject_file("short_header.inp");
    reject_file("short_payload.inp");
    reject_file("wrong_magic.inp");
}

static void test_interval_representation_limit(void)
{
    char path[MAX_ARG_LEN * 2 + 8];
    uint64_t wide_interval = (uint64_t)UINT32_MAX + UINT64_C(1);
    FILE *file;
    /* The record field is wider than the live interval destination. */
    copy_recording("one.inp", "wide_interval.inp", 0, NULL, 0);
    file_path(path, sizeof(path), "wide_interval.inp");
    file = fopen(path, "rb+");
    CHECK(file != NULL);
    CHECK(fseek(file, (long)(header_size() + offsetof(RecKeys, interval)), SEEK_SET) == 0);
    CHECK(fwrite(&wide_interval, sizeof(wide_interval), 1, file) == 1);
    CHECK(fclose(file) == 0);
    reject_file("wide_interval.inp");
}

static void test_playback_time_mismatch(void)
{
    CHECK(startRecordInputs(A_REC_PLAY, fixture_directory, "five.inp"));
    _time = 100;
    CHECK(playRecordedInputs());
    CHECK(playrecstatus->status == A_REC_PLAY);
    /* The next generated sample is also at time 100; do not repair drift
     * by moving the world clock backward without restoring world state. */
    _time = 101;
    CHECK(!playRecordedInputs());
    CHECK(_time == 101);
    expect_stopped();
    CHECK(stopRecordInputs());
}

static void test_output_failures(void)
{
    RecKeys sample = make_sample(0, 100, 1);
    char unavailable[MAX_ARG_LEN];
    int length;
    unsigned opens, closes;

    length = snprintf(unavailable, sizeof(unavailable), "%s/unavailable", fixture_directory);
    CHECK(length >= 0 && (size_t)length < sizeof(unavailable));
    arm_recording(unavailable, "output.inp");
    record_sample(&sample);
    opens = recorder_opens;
    closes = recorder_closes;
    CHECK(!stopRecordInputs());
    expect_stopped();
    CHECK(recorder_opens == opens);
    CHECK(recorder_closes == closes);
    CHECK(stopRecordInputs());

    /* Controlled stdio failures still close the real temporary file once. */
    arm_recording(fixture_directory, "flush_failure.inp");
    record_sample(&sample);
    closes = recorder_closes;
    fixture_fail_flush = 1;
    CHECK(!stopRecordInputs());
    CHECK(fixture_fail_flush == 0);
    CHECK(recorder_closes == closes + 1);
    expect_stopped();
    CHECK(stopRecordInputs());
    CHECK(recorder_closes == closes + 1);

    arm_recording(fixture_directory, "close_failure.inp");
    record_sample(&sample);
    closes = recorder_closes;
    fixture_fail_close = 1;
    CHECK(!stopRecordInputs());
    CHECK(fixture_fail_close == 0);
    CHECK(recorder_closes == closes + 1);
    expect_stopped();
    CHECK(stopRecordInputs());
    CHECK(recorder_closes == closes + 1);
}

static void test_shutdown_finalizes_recording(void)
{
    RecKeys sample = make_sample(0, 100, 1);
    unsigned closes;
    arm_recording(fixture_directory, "shutdown.inp");
    record_sample(&sample);
    closes = recorder_closes;
    free_input_recorder();
    CHECK(playrecstatus == NULL);
    CHECK(recorder_closes == closes + 1);
    check_file_count("shutdown.inp", 1);
    free_input_recorder();
    CHECK(recorder_closes == closes + 1);
    CHECK(init_input_recorder() != NULL);
    expect_stopped();
}

static void test_path_joins(void)
{
    const char separators[] = {'\0', '/', '\\'};
    size_t i;
    RecKeys sample = make_sample(0, 100, 1);
    for(i = 0; i < sizeof(separators); ++i)
    {
        char directory[MAX_ARG_LEN], filename[40], expected[MAX_ARG_LEN * 2 + 8];
        size_t length;
        strcpy(directory, fixture_directory);
        length = strlen(directory);
        if(separators[i])
        {
            CHECK(length + 1 < sizeof(directory));
            directory[length++] = separators[i];
            directory[length] = '\0';
        }
        CHECK(snprintf(filename, sizeof(filename), "join_%u.inp", (unsigned)i) > 0);
        CHECK(snprintf(expected, sizeof(expected), "%s%s%s", directory,
            separators[i] ? "" : "/", filename) > 0);
        arm_recording(directory, filename);
        record_sample(&sample);
        CHECK(stopRecordInputs());
        CHECK(strcmp(last_open_path, expected) == 0);
        check_file_count(filename, 1);
    }
    arm_recording("", "default_directory.inp");
    record_sample(&sample);
    CHECK(stopRecordInputs());
    check_file_count("default_directory.inp", 1);
}

static void test_restart_and_free(void)
{
    RecKeys sample = make_sample(0, 100, 1);
    unsigned closes;
    arm_recording(fixture_directory, "restart_first.inp");
    record_sample(&sample);
    CHECK(stopRecordInputs());
    check_file_count("restart_first.inp", 1);
    arm_recording(fixture_directory, "restart_second.inp");
    record_sample(&sample);
    CHECK(stopRecordInputs());
    check_file_count("restart_second.inp", 1);
    playback_samples("restart_second.inp", &sample, 1);

    arm_recording(fixture_directory, "discarded.inp");
    record_sample(&sample);
    closes = recorder_closes;
    freeRecordedInputs();
    expect_stopped();
    freeRecordedInputs();
    expect_stopped();
    CHECK(recorder_closes == closes);
}

static HRESULT script_mode(int mode, const char *directory, const char *filename)
{
    ScriptVariant result = {VT_EMPTY, 0, 0};
    ScriptVariant *return_value = &result;
    ScriptVariant values[3] = {{VT_INTEGER, 0, 0}, {VT_STR, 0, 0}, {VT_STR, 0, 1}};
    ScriptVariant *arguments[3] = {&values[0], &values[1], &values[2]};
    values[0].lVal = mode;
    fixture_strings[0] = directory;
    fixture_strings[1] = filename;
    return openbor_recordinputs(arguments, &return_value, 3);
}

static void test_script_start_boundary(void)
{
    RecKeys sample = make_sample(0, 100, 1);
    char oversized[MAX_ARG_LEN + 1];
    ScriptVariant result = {VT_EMPTY, 0, 0};
    ScriptVariant *return_value = &result;
    unsigned opens;

    CHECK(stopRecordInputs());
    _time = 100;
    fixture_seed = UINT64_C(0x12345678abcdef09);
    CHECK(script_mode(A_REC_REC, fixture_directory, "script_first.inp") == S_OK);
    CHECK(playrecstatus->status == A_REC_REC);
    CHECK(playrecstatus->synctime == 0 && playrecstatus->totsynctime == 0);
    CHECK(playrecstatus->buffer == NULL);
    record_sample(&sample);

    /* Rejected requests leave the active destination and recording intact. */
    memset(oversized, 'x', sizeof(oversized) - 1);
    oversized[sizeof(oversized) - 1] = '\0';
    CHECK(script_mode(A_REC_REC, fixture_directory, oversized) == E_FAIL);
    CHECK(playrecstatus->status == A_REC_REC);
    CHECK(playrecstatus->totsynctime == 1);
    CHECK(strcmp(playrecstatus->filename, "script_first.inp") == 0);
    CHECK(script_mode(999, fixture_directory, "unused.inp") == E_FAIL);
    CHECK(playrecstatus->status == A_REC_REC);
    CHECK(openbor_recordinputs(NULL, &return_value, 0) == E_FAIL);
    CHECK(playrecstatus->status == A_REC_REC);

    /* Stopping the old session must use its original destination. */
    CHECK(script_mode(A_REC_REC, fixture_directory, "script_second.inp") == S_OK);
    check_file_count("script_first.inp", 1);
    CHECK(strcmp(playrecstatus->filename, "script_second.inp") == 0);
    CHECK(playrecstatus->totsynctime == 0);
    CHECK(playrecstatus->buffer == NULL);
    CHECK(script_mode(A_REC_STOP, NULL, NULL) == S_OK);
    check_file_count("script_second.inp", 0);

    /* Arming playback cannot apply input or rewind the world inside a script. */
    opens = recorder_opens;
    _time = 4321;
    fixture_seed = 4321;
    player[0].keys = UINT64_C(0x8765432100);
    CHECK(script_mode(A_REC_PLAY, fixture_directory, "script_first.inp") == S_OK);
    CHECK(playrecstatus->status == A_REC_PLAY);
    CHECK(playrecstatus->begin == 0);
    CHECK(playrecstatus->buffer == NULL);
    CHECK(playrecstatus->handle == NULL);
    CHECK(recorder_opens == opens);
    CHECK(_time == 4321);
    CHECK(fixture_seed == 4321);
    CHECK(player[0].keys == UINT64_C(0x8765432100));
    CHECK(playRecordedInputs());
    CHECK(player[0].keys == sample.keys[0]);
    CHECK(playrecstatus->status == A_REC_PLAY);
    CHECK(!playRecordedInputs());
    expect_stopped();
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    CHECK(strlen(argv[1]) < sizeof(fixture_directory));
    strcpy(fixture_directory, argv[1]);
    CHECK(init_input_recorder() != NULL);
    expect_stopped();
    test_empty_stop();
    test_roundtrip(1, "one.inp", 0);
    test_roundtrip(5, "five.inp", 0);
    test_roundtrip(5, "same_time.inp", 1);
    test_roundtrip(4101, "growth.inp", 0);
    test_playback_pending_context();
    test_historical_extra_record();
    test_interrupted_files();
    test_path_joins();
    test_restart_and_free();
    test_script_start_boundary();
    test_interval_representation_limit();
    test_playback_time_mismatch();
    test_output_failures();
    test_shutdown_finalizes_recording();
    CHECK(recorder_opens == recorder_closes);
    free_input_recorder();
    CHECK(playrecstatus == NULL);
    free_input_recorder();
    CHECK(playrecstatus == NULL);
    printf("Input recorder tests passed: %u checks.\n", checks);
    return 0;
}
