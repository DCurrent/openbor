/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Existing INP10 native-action recordings and their single session owner.
 * The fixed dimensions below preserve the legacy structures and file layout;
 * a future portable tick format has its own types and lifetime.
 */
#ifndef OPENBOR_LEGACY_INPUT_RECORDER_H
#define OPENBOR_LEGACY_INPUT_RECORDER_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

enum
{
    LEGACY_INPUT_RECORDER_PLAYER_COUNT = 4,
    LEGACY_INPUT_RECORDER_NAME_CAPACITY = 512,
    LEGACY_INPUT_RECORDER_DEFAULT_PATH_CAPACITY = 512
};

/* INP10 stores this host-native representation, including its existing
 * field widths and ordering. Do not add fields or apply packing here. */
typedef struct InputKeys
{
    uint64_t keys[LEGACY_INPUT_RECORDER_PLAYER_COUNT];
    uint64_t newkeys[LEGACY_INPUT_RECORDER_PLAYER_COUNT];
    uint64_t releasekeys[LEGACY_INPUT_RECORDER_PLAYER_COUNT];
    uint64_t playkeys[LEGACY_INPUT_RECORDER_PLAYER_COUNT];
    uint64_t time;
    uint64_t interval;
    uint64_t synctime;
} RecKeys;

typedef enum
{
    A_REC_STOP,
    A_REC_REC,
    A_REC_PLAY,
    A_REC_FREE
} a_recstatus;

typedef struct PlayRecStatus
{
    char filename[LEGACY_INPUT_RECORDER_NAME_CAPACITY];
    char path[LEGACY_INPUT_RECORDER_NAME_CAPACITY];
    int status;
    int begin;
    uint64_t starttime;
    uint64_t endtime;
    uint64_t synctime; /* Next playback record; equals count while recording. */
    uint64_t totsynctime; /* Initialized records, never a last index. */
    uint64_t cseed;
    uint64_t seed;
    unsigned ticks;
    FILE *handle;
    RecKeys *buffer;
    size_t buffer_capacity;
} a_playrecstatus;

extern a_playrecstatus *playrecstatus;

int stopRecordInputs(void);
int startRecordInputs(a_recstatus status, const char *path, const char *filename);
int recordInputs(void);
int playRecordedInputs(void);
int freeRecordedInputs(void);
a_playrecstatus *init_input_recorder(void);
void free_input_recorder(void);

/* Engine bridge. These operations never own recorder buffers or files and
 * never collect input or execute creator hooks. The engine supplies them;
 * standalone tests use the same adapter with fixture application state. */
typedef struct s_legacy_input_recorder_clock
{
    uint64_t time;
    uint64_t seed;
    unsigned ticks;
} s_legacy_input_recorder_clock;

void legacy_input_recorder_clock(s_legacy_input_recorder_clock *clock);
uint64_t legacy_input_recorder_world_time(void);
void legacy_input_recorder_capture(RecKeys *record);
void legacy_input_recorder_apply(const RecKeys *record);
/* Called only after a successful first load, even for an empty recording.
 * It clears older native opportunities; clock/RNG restoration requires at
 * least one record. EOF and later records must not repeat that operation. */
void legacy_input_recorder_begin_playback(const a_playrecstatus *recorder);
/* destination has LEGACY_INPUT_RECORDER_DEFAULT_PATH_CAPACITY bytes. */
void legacy_input_recorder_default_path(char *destination);
void legacy_input_recorder_log(const char *message, ...);

#endif
