/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Execute production recording wrappers, constants and compiled scripts.
 * The source adapter supplies explicit boundaries and clock values; session
 * ownership, source records, replay cursors and portable files are real.
 */
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scriptcommon.h"
#include "ImportCache.h"
#include "input_source.h"

char packfile[MAX_FILENAME_LEN];
int BGHEIGHT;
animation_id_t *animspecials, *animattacks, *animfollows, *animpains;
animation_id_t *animfalls, *animrises, *animriseattacks, *animdies;
animation_id_t *animidles, *animwalks, *animbackwalks, *animups, *animdowns;
animation_id_t *animbackpains, *animbackfalls, *animbackdies, *animbackrises;
animation_id_t *animbackriseattacks, *animblkpains, *animbackblkpains;

static unsigned checks, script_checks, bridge_calls;
static int commands_allowed, allocation_failure;
static e_input_recording_session_result adapter_refusal;
static List functions;
static const char *recording_path;

#define CHECK(condition) do { ++checks; assert(condition); } while(0)

#define FIXTURE_FIRST_TICK UINT64_C(0x1000000000000023)
#define FIXTURE_CONTEXT UINT64_C(0x2000000000000041)
#define FIXTURE_WORLD_TIME UINT64_C(0x8000000000000011)

typedef struct s_recording_script_backend
{
    s_input_recording *recording;
    s_input_replay playback;
    uint64_t world_time;
    uint64_t next_tick;
    uint64_t context;
    int idle;
    int fresh;
    int selected;
    int relative;
    int failed;
} s_recording_script_backend;

static s_recording_script_backend backend;
static s_playercontrols control_object;
static s_playercontrols *controls[] = {&control_object};

void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);

/* Failure injection is armed only across a session creation call. Keeping
 * allocation wrapping at link time leaves production safealloc macros intact. */
void *__wrap_malloc(size_t size)
{
    if(allocation_failure && !--allocation_failure)
    {
        return NULL;
    }
    return __real_malloc(size);
}

void *__wrap_calloc(size_t count, size_t size)
{
    if(allocation_failure && !--allocation_failure)
    {
        return NULL;
    }
    return __real_calloc(count, size);
}

void *checkAlloc(void *pointer, size_t size, const char *function,
    const char *file, int line)
{
    (void)size; (void)function; (void)file; (void)line;
    assert(pointer);
    return pointer;
}

void borShutdown(int status, const char *format, ...)
{
    va_list arguments;
    (void)status;
    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);
    abort();
}

void writeToLogFile(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);
}

uint64_t timer_uticks(void) { return 1; }
int openpackfile(const char *path, const char *archive)
{ (void)path; (void)archive; return -1; }
int closepackfile(int handle) { (void)handle; return -1; }
int readpackfile(int handle, void *buffer, int length)
{ (void)handle; (void)buffer; (void)length; return 0; }
int seekpackfile(int handle, int offset, int origin)
{ (void)handle; (void)offset; (void)origin; return -1; }

static void reset_backend(void)
{
    CHECK(!backend.recording && !backend.selected);
    memset(&backend, 0, sizeof(backend));
    backend.idle = 1;
    backend.world_time = FIXTURE_WORLD_TIME;
    backend.next_tick = FIXTURE_FIRST_TICK;
    backend.context = FIXTURE_CONTEXT;
    commands_allowed = 1;
    adapter_refusal = INPUT_SESSION_OK;
}

void control_get_input_source_status(s_input_source_status *status)
{
    if(!status)
    {
        return;
    }
    memset(status, 0, sizeof(*status));
    status->recording = backend.recording;
    status->playback = backend.playback.recording;
    status->playback_generation = backend.playback.generation;
    status->playback_index = backend.playback.index;
    status->playback_state = backend.playback.state;
    status->playback_selected = backend.selected;
    status->playback_context_current = backend.selected;
    status->source_failed = backend.failed;
    status->idle = backend.idle;
}

int control_reset_live_input_context(s_playercontrols **players, int count,
    uint64_t world_time, int relative_supported)
{
    CHECK(players == controls && count == 1);
    CHECK(world_time == backend.world_time);
    if(!backend.idle || backend.recording || backend.selected)
    {
        return 0;
    }
    backend.relative = relative_supported;
    backend.fresh = 1;
    backend.failed = 0;
    return 1;
}

int control_start_input_recording(s_input_recording *recording,
    s_playercontrols **players, int count)
{
    s_input_recording_descriptor descriptor;
    int result;

    CHECK(players == controls && count == 1);
    if(!backend.idle || !backend.fresh || backend.recording)
    {
        return 0;
    }
    input_recording_descriptor_init(&descriptor);
    if(backend.selected)
    {
        CHECK(input_recording_descriptor_copy(&descriptor,
            &backend.playback.recording->descriptor));
    }
    else
    {
        CHECK(input_recording_descriptor_resize(&descriptor, 1));
        descriptor.baseline.focused = 1;
        descriptor.baseline.controllers_enabled = 1;
        descriptor.first_tick_id = backend.next_tick;
        descriptor.context_id = backend.context;
        descriptor.world_time = backend.world_time;
        descriptor.keyboard_owner = descriptor.mouse_owner = 0;
        descriptor.relative_mouse_supported = backend.relative;
        descriptor.players[0].processing = INPUT_PROCESS_ALL;
        descriptor.players[0].cursor_visible = 1;
    }
    result = input_recording_start(recording, &descriptor);
    input_recording_descriptor_free(&descriptor);
    if(result)
    {
        backend.recording = recording;
    }
    return result;
}

int control_stop_input_recording(void)
{
    if(!backend.recording)
    {
        return 1;
    }
    if(!input_recording_stop(backend.recording))
    {
        return 0;
    }
    if(!backend.recording->staged_valid)
    {
        backend.recording = NULL;
    }
    return 1;
}

int control_start_input_playback(const s_input_recording *recording,
    s_playercontrols **players, int count, uint64_t world_time)
{
    CHECK(players == controls && count == 1);
    if(!backend.idle || backend.recording || backend.selected ||
       world_time != recording->descriptor.world_time ||
       !input_replay_start(&backend.playback, recording))
    {
        return 0;
    }
    backend.selected = backend.fresh = 1;
    return 1;
}

int control_stop_input_playback(void)
{
    if(!backend.idle || backend.recording)
    {
        return 0;
    }
    input_replay_stop(&backend.playback);
    backend.selected = backend.fresh = 0;
    return 1;
}

int input_recording_script_commands_allowed(void)
{
    return commands_allowed;
}

e_input_recording_session_result input_recording_script_reset_live(
    s_input_recording_session *session, int relative_supported)
{
    ++bridge_calls;
    return adapter_refusal != INPUT_SESSION_OK ? adapter_refusal :
        input_recording_session_reset_live(session, controls, 1,
            backend.world_time, relative_supported);
}

e_input_recording_session_result input_recording_script_start_recording(
    s_input_recording_session *session)
{
    ++bridge_calls;
    return adapter_refusal != INPUT_SESSION_OK ? adapter_refusal :
        input_recording_session_start_recording(session, controls, 1);
}

e_input_recording_session_result input_recording_script_start_playback(
    s_input_recording_session *session)
{
    ++bridge_calls;
    return adapter_refusal != INPUT_SESSION_OK ? adapter_refusal :
        input_recording_session_start_playback(session, controls, 1,
            backend.world_time);
}

e_input_recording_session_result input_recording_script_stop_playback(
    s_input_recording_session *session)
{
    ++bridge_calls;
    return adapter_refusal != INPUT_SESSION_OK ? adapter_refusal :
        input_recording_session_stop_playback(session);
}

static void begin_tick(void)
{
    s_input_frame frame = {0};
    s_input_tick_view view = {0};

    CHECK(backend.idle);
    if(backend.selected)
    {
        CHECK(input_replay_begin(&backend.playback, backend.world_time,
            &view) == INPUT_REPLAY_READY);
    }
    else
    {
        frame.devices.focused = frame.devices.controllers_enabled = 1;
        frame.devices.ticks = backend.world_time;
        view.frame = &frame;
        view.tick_id = backend.next_tick;
        view.context_id = backend.context;
        view.world_time = backend.world_time;
    }
    if(backend.recording)
    {
        CHECK(input_recording_capture(backend.recording, &view));
    }
    backend.idle = backend.fresh = 0;
}

static void finish_tick(void)
{
    CHECK(!backend.idle);
    ++backend.world_time;
    if(backend.selected)
    {
        CHECK(input_replay_complete(&backend.playback, INPUT_TICK_ADVANCED,
            backend.world_time));
    }
    else
    {
        ++backend.next_tick;
    }
    if(backend.recording)
    {
        CHECK(input_recording_complete(backend.recording, INPUT_TICK_ADVANCED,
            backend.world_time));
        if(backend.recording->state != INPUT_RECORDING_ACTIVE)
        {
            backend.recording = NULL;
        }
    }
    backend.idle = 1;
}

static ScriptVariant create_session(void)
{
    ScriptVariant result = {0}, *output = &result;
    CHECK(openbor_create_input_recording_session(NULL, &output, 0) == S_OK);
    CHECK(output == &result && result.vt == VT_UINTEGER64 && result.ullVal);
    return result;
}

static int command(ScriptVariant *handle, int operation, ScriptVariant *argument)
{
    ScriptVariant selector = {.vt = VT_INTEGER, .lVal = operation};
    ScriptVariant result = {0}, *output = &result;
    ScriptVariant *arguments[] = {handle, &selector, argument};
    CHECK(openbor_input_recording_session_command(arguments, &output,
        argument ? 3 : 2) == S_OK);
    CHECK(output == &result && result.vt == VT_INTEGER);
    return result.lVal;
}

static ScriptVariant property(ScriptVariant *handle, int selected)
{
    ScriptVariant selector = {.vt = VT_INTEGER, .lVal = selected};
    ScriptVariant result = {0}, *output = &result;
    ScriptVariant *arguments[] = {handle, &selector};
    CHECK(openbor_get_input_recording_session_property(arguments, &output, 2) == S_OK);
    CHECK(output == &result);
    return result;
}

static void allocation_and_lifetime_contract(void)
{
    ScriptVariant handle, replacement, result = {0}, *output;
    int failure;

    for(failure = 1; failure <= 3; ++failure)
    {
        allocation_failure = failure;
        output = &result;
        CHECK(openbor_create_input_recording_session(NULL, &output, 0) == S_OK);
        CHECK(output == &result && result.vt == VT_EMPTY);
        CHECK(!allocation_failure);
    }
    handle = create_session();
    CHECK(command(&handle, INPUT_SESSION_COMMAND_RESET_LIVE, NULL) == INPUT_SESSION_OK);
    CHECK(command(&handle, INPUT_SESSION_COMMAND_START_RECORDING, NULL) == INPUT_SESSION_OK);
    CHECK(command(&handle, INPUT_SESSION_COMMAND_DESTROY, NULL) == INPUT_SESSION_BUSY);
    script_input_recording_clear();
    CHECK(property(&handle, INPUT_SESSION_PROPERTY_MODE).lVal == INPUT_SESSION_RECORDING);
    CHECK(property(&handle, INPUT_SESSION_PROPERTY_LAST_RESULT).lVal == INPUT_SESSION_BUSY);

    /* Deferred stops must retain both owner and alias until the assigned
     * packet completes. Registry cleanup is deliberately called too early. */
    begin_tick();
    CHECK(command(&handle, INPUT_SESSION_COMMAND_STOP_RECORDING, NULL) == INPUT_SESSION_PENDING);
    CHECK(property(&handle, INPUT_SESSION_PROPERTY_MODE).lVal == INPUT_SESSION_STOPPING);
    script_input_recording_clear();
    finish_tick();
    CHECK(property(&handle, INPUT_SESSION_PROPERTY_MODE).lVal == INPUT_SESSION_IDLE);
    CHECK(property(&handle, INPUT_SESSION_PROPERTY_LAST_RESULT).lVal == INPUT_SESSION_PENDING);
    CHECK(property(&handle, INPUT_SESSION_PROPERTY_RECORD_COUNT).ullVal == 1);
    CHECK(command(&handle, INPUT_SESSION_COMMAND_DESTROY, NULL) == INPUT_SESSION_OK);
    replacement = create_session();
    CHECK(replacement.ullVal > handle.ullVal);
    script_input_recording_clear();
    handle = create_session();
    CHECK(handle.ullVal > replacement.ullVal);
    CHECK(command(&handle, INPUT_SESSION_COMMAND_DESTROY, NULL) == INPUT_SESSION_OK);
}

static void checked_argument_contract(void)
{
    ScriptVariant handle = create_session();
    ScriptVariant selector = {.vt = VT_INTEGER, .lVal = INPUT_SESSION_COMMAND_RESET_LIVE};
    ScriptVariant option = {.vt = VT_INTEGER, .lVal = 1};
    ScriptVariant bad[] =
    {
        {.vt = VT_EMPTY},
        {.vt = VT_PTR, .ptrVal = (void *)(uintptr_t)1},
        {.vt = VT_INTEGER, .lVal = -1},
        {.vt = VT_INTEGER64, .llVal = INT64_MIN},
        {.vt = VT_UINTEGER64, .ullVal = UINT64_MAX},
        {.vt = VT_DECIMAL, .dblVal = 0.0},
        {.vt = VT_DECIMAL, .dblVal = 0.5},
        {.vt = VT_DECIMAL, .dblVal = INFINITY},
        {.vt = VT_DECIMAL, .dblVal = NAN},
        {.vt = VT_STR, .strVal = -1}
    };
    ScriptVariant result = {0}, *output;
    ScriptVariant *arguments[] = {&handle, &selector, &option};
    unsigned index, before = bridge_calls;

    for(index = 0; index < sizeof(bad) / sizeof(bad[0]); ++index)
    {
        arguments[0] = &bad[index];
        output = &result;
        CHECK(openbor_input_recording_session_command(arguments, &output, 2) == E_FAIL);
        CHECK(!output);
        arguments[0] = &handle;
        arguments[1] = &bad[index];
        output = &result;
        CHECK(openbor_input_recording_session_command(arguments, &output, 2) == E_FAIL);
        CHECK(!output);
        output = &result;
        CHECK(openbor_get_input_recording_session_property(arguments, &output, 2) == E_FAIL);
        CHECK(!output);
        arguments[1] = &selector;
        arguments[2] = &bad[index];
        output = &result;
        CHECK(openbor_input_recording_session_command(arguments, &output, 3) == E_FAIL);
        CHECK(!output);
    }
    CHECK(bridge_calls == before);

    /* Numeric pointer/event tokens and signed copies of valid identities
     * must never acquire a registry owner through implicit conversion. */
    option.vt = VT_PTR;
    option.ptrVal = (void *)(uintptr_t)handle.ullVal;
    arguments[0] = &option;
    output = &result;
    CHECK(openbor_get_input_recording_session_property(arguments, &output, 2) == E_FAIL);
    option.vt = VT_INTEGER64;
    option.llVal = handle.ullVal;
    output = &result;
    CHECK(openbor_get_input_recording_session_property(arguments, &output, 2) == E_FAIL);
    arguments[0] = &handle;

    selector.lVal = INPUT_SESSION_COMMAND_END;
    output = &result;
    CHECK(openbor_input_recording_session_command(arguments, &output, 2) == E_FAIL);
    selector.lVal = INPUT_SESSION_PROPERTY_END;
    output = &result;
    CHECK(openbor_get_input_recording_session_property(arguments, &output, 2) == E_FAIL);
    selector.lVal = INPUT_SESSION_COMMAND_DESTROY;
    output = &result;
    CHECK(openbor_input_recording_session_command(arguments, &output, 3) == E_FAIL);
    output = &result;
    CHECK(openbor_input_recording_session_command(arguments, &output, 1) == E_FAIL);
    output = &result;
    CHECK(openbor_get_input_recording_session_property(arguments, &output, 3) == E_FAIL);
    output = &result;
    CHECK(openbor_create_input_recording_session(arguments, &output, 1) == E_FAIL);
    output = &result;
    CHECK(openbor_input_recording_session_command(NULL, &output, 2) == E_FAIL);
    output = &result;
    arguments[1] = NULL;
    CHECK(openbor_input_recording_session_command(arguments, &output, 2) == E_FAIL);
    CHECK(openbor_create_input_recording_session(NULL, NULL, 0) == E_FAIL);
    arguments[1] = &selector;

    /* Both wide integer selector types work without truncation. Boundary
     * and adapter refusals remain ordinary results and survive queries. */
    selector.vt = VT_UINTEGER64;
    selector.ullVal = INPUT_SESSION_COMMAND_RESET_LIVE;
    commands_allowed = 0;
    output = &result;
    CHECK(openbor_input_recording_session_command(arguments, &output, 2) == S_OK);
    CHECK(result.lVal == INPUT_SESSION_BUSY && bridge_calls == before);
    CHECK(property(&handle, INPUT_SESSION_PROPERTY_LAST_RESULT).lVal == INPUT_SESSION_BUSY);
    CHECK(property(&handle, INPUT_SESSION_PROPERTY_MODE).lVal == INPUT_SESSION_IDLE);
    commands_allowed = 1;
    adapter_refusal = INPUT_SESSION_INVALID_STATE;
    selector.vt = VT_INTEGER64;
    selector.llVal = INPUT_SESSION_COMMAND_RESET_LIVE;
    output = &result;
    CHECK(openbor_input_recording_session_command(arguments, &output, 2) == S_OK);
    CHECK(result.lVal == INPUT_SESSION_INVALID_STATE);
    CHECK(property(&handle, INPUT_SESSION_PROPERTY_LAST_RESULT).lVal == INPUT_SESSION_INVALID_STATE);
    adapter_refusal = INPUT_SESSION_OK;
    CHECK(command(&handle, INPUT_SESSION_COMMAND_DESTROY, NULL) == INPUT_SESSION_OK);

    output = &result;
    CHECK(openbor_input_recording_session_command(arguments, &output, 2) == E_FAIL);
    output = &result;
    CHECK(openbor_get_input_recording_session_property(arguments, &output, 2) == E_FAIL);
    ScriptVariant_Clear(&result);
}

static void path_contract(void)
{
    ScriptVariant handle = create_session();
    ScriptVariant selector = {.vt = VT_INTEGER, .lVal = INPUT_SESSION_COMMAND_LOAD};
    ScriptVariant path = {0}, result = {0}, *output;
    ScriptVariant *arguments[] = {&handle, &selector, &path};
    char *long_path = malloc(4097);

    CHECK(long_path);
    output = &result;
    CHECK(openbor_input_recording_session_command(arguments, &output, 2) == E_FAIL);
    CHECK(ScriptVariant_ParseStringConstant(&path, "") == S_OK);
    output = &result;
    CHECK(openbor_input_recording_session_command(arguments, &output, 3) == E_FAIL);
    ScriptVariant_Clear(&path);
    path.vt = VT_STR;
    path.strVal = INT_MAX;
    output = &result;
    CHECK(openbor_input_recording_session_command(arguments, &output, 3) == E_FAIL);
    path.vt = VT_EMPTY;

    /* No script-side pathname cap: filesystem limitations report I/O detail
     * through the ordinary file result rather than malformed arguments. */
    memset(long_path, 'x', 4096);
    long_path[4096] = '\0';
    CHECK(ScriptVariant_ParseStringConstant(&path, long_path) == S_OK);
    CHECK(command(&handle, INPUT_SESSION_COMMAND_LOAD, &path) == INPUT_SESSION_FILE_ERROR);
    CHECK(property(&handle, INPUT_SESSION_PROPERTY_FILE_STATUS).lVal == INPUT_RECORDING_FILE_IO_ERROR);
    CHECK(property(&handle, INPUT_SESSION_PROPERTY_LAST_RESULT).lVal == INPUT_SESSION_FILE_ERROR);
    CHECK(property(&handle, INPUT_SESSION_PROPERTY_RECORDING_STATE).lVal == INPUT_RECORDING_EMPTY);
    ScriptVariant_Clear(&path);
    free(long_path);
    CHECK(command(&handle, INPUT_SESSION_COMMAND_DESTROY, NULL) == INPUT_SESSION_OK);
}

static void constant_contract(void)
{
    static const struct
    {
        const char *name;
        int value;
    } constants[] =
    {
#include "input_recording_constants.inc"
    };
    size_t index;

    for(index = 0; index < sizeof(constants) / sizeof(constants[0]); ++index)
    {
        ScriptVariant name = {0}, result = {0}, *output = &result;
        ScriptVariant *arguments[] = {&name};
        CHECK(ScriptVariant_ParseStringConstant(&name, constants[index].name) == S_OK);
        CHECK(openbor_transconst(arguments, &output, 1) == S_OK);
        CHECK(result.vt == VT_INTEGER && result.lVal == constants[index].value);
        ScriptVariant_Clear(&name);
        ScriptVariant_Clear(&result);
    }
}

bool Script_MapStringConstants(Instruction *instruction)
{
    if(instruction->functionRef == openbor_transconst)
    {
        return mapstrings_transconst(
            (ScriptVariant **)instruction->theRefList->solidlist,
            (int)instruction->theRef->lVal);
    }
    return true;
}

static HRESULT fixture_check(ScriptVariant **arguments,
    ScriptVariant **result, int count)
{
    CHECK(count == 1 && ScriptVariant_IsTrue(arguments[0]));
    ++script_checks;
    ScriptVariant_Clear(*result);
    return S_OK;
}

static HRESULT fixture_tick(ScriptVariant **arguments,
    ScriptVariant **result, int count)
{
    (void)arguments;
    CHECK(!count);
    begin_tick();
    finish_tick();
    ScriptVariant_Clear(*result);
    return S_OK;
}

static HRESULT fixture_restore_world(ScriptVariant **arguments,
    ScriptVariant **result, int count)
{
    (void)arguments;
    CHECK(!count);
    backend.world_time = FIXTURE_WORLD_TIME;
    ScriptVariant_Clear(*result);
    return S_OK;
}

static HRESULT fixture_path(ScriptVariant **arguments,
    ScriptVariant **result, int count)
{
    (void)arguments;
    CHECK(!count);
    return ScriptVariant_ParseStringConstant(*result, recording_path);
}

static HRESULT fixture_initial_world(ScriptVariant **arguments,
    ScriptVariant **result, int count)
{
    (void)arguments;
    CHECK(!count);
    ScriptVariant_ChangeType(*result, VT_UINTEGER64);
    (*result)->ullVal = FIXTURE_WORLD_TIME;
    return S_OK;
}

static void compiled_script_contract(void)
{
    Interpreter interpreter;
    const char *source =
        "void main() {\n"
        " void recording = create_input_recording_session();\n"
        " int ok = openborconstant(\"INPUT_SESSION_OK\");\n"
        " check(recording);\n"
        " check(input_recording_session_command(recording, openborconstant(\"INPUT_SESSION_COMMAND_RESET_LIVE\"), 1) == ok);\n"
        " check(input_recording_session_command(recording, openborconstant(\"INPUT_SESSION_COMMAND_START_RECORDING\")) == ok);\n"
        " check(get_input_recording_session_property(recording, openborconstant(\"INPUT_SESSION_PROPERTY_RELATIVE_MOUSE_SUPPORTED\")) == 1);\n"
        " check(get_input_recording_session_property(recording, openborconstant(\"INPUT_SESSION_PROPERTY_FIRST_TICK_ID\")) == 0x1000000000000023);\n"
        " check(get_input_recording_session_property(recording, openborconstant(\"INPUT_SESSION_PROPERTY_CONTEXT_ID\")) == 0x2000000000000041);\n"
        " check(get_input_recording_session_property(recording, openborconstant(\"INPUT_SESSION_PROPERTY_WORLD_TIME\")) == fixture_initial_world());\n"
        " fixture_tick();\n"
        " check(input_recording_session_command(recording, openborconstant(\"INPUT_SESSION_COMMAND_STOP_RECORDING\")) == ok);\n"
        " check(input_recording_session_command(recording, openborconstant(\"INPUT_SESSION_COMMAND_SAVE\"), fixture_path()) == ok);\n"
        " void loaded = create_input_recording_session();\n"
        " check(input_recording_session_command(loaded, openborconstant(\"INPUT_SESSION_COMMAND_LOAD\"), fixture_path()) == ok);\n"
        " check(get_input_recording_session_property(loaded, openborconstant(\"INPUT_SESSION_PROPERTY_MODE\")) == openborconstant(\"INPUT_SESSION_IDLE\"));\n"
        " check(get_input_recording_session_property(loaded, openborconstant(\"INPUT_SESSION_PROPERTY_RECORD_COUNT\")) == 1);\n"
        " check(get_input_recording_session_property(loaded, openborconstant(\"INPUT_SESSION_PROPERTY_WORLD_TIME\")) == fixture_initial_world());\n"
        " fixture_restore_world();\n"
        " check(input_recording_session_command(loaded, openborconstant(\"INPUT_SESSION_COMMAND_START_PLAYBACK\")) == ok);\n"
        " check(get_input_recording_session_property(loaded, openborconstant(\"INPUT_SESSION_PROPERTY_PLAYBACK_RESULT\")) == openborconstant(\"INPUT_REPLAY_READY\"));\n"
        " void observer = create_input_recording_session();\n"
        " check(input_recording_session_command(observer, openborconstant(\"INPUT_SESSION_COMMAND_START_RECORDING\")) == ok);\n"
        " fixture_tick();\n"
        " check(get_input_recording_session_property(loaded, openborconstant(\"INPUT_SESSION_PROPERTY_PLAYBACK_RESULT\")) == openborconstant(\"INPUT_REPLAY_EOF\"));\n"
        " check(get_input_recording_session_property(loaded, openborconstant(\"INPUT_SESSION_PROPERTY_COMPLETION\")) == openborconstant(\"INPUT_SESSION_COMPLETION_EOF\"));\n"
        " check(get_input_recording_session_property(loaded, openborconstant(\"INPUT_SESSION_PROPERTY_MODE\")) == openborconstant(\"INPUT_SESSION_PLAYBACK\"));\n"
        " check(input_recording_session_command(loaded, openborconstant(\"INPUT_SESSION_COMMAND_DESTROY\")) == openborconstant(\"INPUT_SESSION_BUSY\"));\n"
        " check(input_recording_session_command(observer, openborconstant(\"INPUT_SESSION_COMMAND_STOP_RECORDING\")) == ok);\n"
        " check(get_input_recording_session_property(observer, openborconstant(\"INPUT_SESSION_PROPERTY_RECORD_COUNT\")) == 1);\n"
        " check(input_recording_session_command(loaded, openborconstant(\"INPUT_SESSION_COMMAND_STOP_PLAYBACK\")) == ok);\n"
        " check(input_recording_session_command(recording, openborconstant(\"INPUT_SESSION_COMMAND_DESTROY\")) == ok);\n"
        " check(input_recording_session_command(loaded, openborconstant(\"INPUT_SESSION_COMMAND_DESTROY\")) == ok);\n"
        " check(input_recording_session_command(observer, openborconstant(\"INPUT_SESSION_COMMAND_DESTROY\")) == ok);\n"
        "}\n";
    char *text = strdup(source);

    CHECK(text);
    reset_backend();
    Interpreter_Init(&interpreter, "inputsession.c", &functions);
    CHECK(SUCCEEDED(Interpreter_ParseText(&interpreter, text, 1, "inputsession.c")));
    CHECK(SUCCEEDED(Interpreter_CompileInstructions(&interpreter)));
    Interpreter_Reset(&interpreter);
    CHECK(SUCCEEDED(Interpreter_EvaluateImmediate(&interpreter)));
    CHECK(script_checks > 0);
    Interpreter_Clear(&interpreter);
    free(text);
    CHECK(!backend.recording && !backend.selected);
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    recording_path = argv[1];
    reset_backend();
    List_Init(&functions);
#define theFunctionList functions
#include "input_recording_registration.inc"
#undef theFunctionList
    List_InsertAfter(&functions, openbor_transconst, "openborconstant");
    List_InsertAfter(&functions, fixture_check, "check");
    List_InsertAfter(&functions, fixture_tick, "fixture_tick");
    List_InsertAfter(&functions, fixture_restore_world, "fixture_restore_world");
    List_InsertAfter(&functions, fixture_path, "fixture_path");
    List_InsertAfter(&functions, fixture_initial_world, "fixture_initial_world");
    ImportCache_Init(&functions);
    allocation_and_lifetime_contract();
    checked_argument_contract();
    path_contract();
    constant_contract();
    compiled_script_contract();
    script_input_recording_clear();
    ImportCache_Clear();
    List_Clear(&functions);
    StrCache_Clear();
    printf("Input recording script tests passed: %u checks, %u compiled-script checks.\n",
        checks, script_checks);
    return 0;
}
