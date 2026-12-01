/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-30
 * Validate checked input handles and execute real compiled input scripts.
 * SDL window operations are isolated behind owner/mode fixture functions;
 * the input core, script API, constants, parser and interpreter are production.
 */
#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "scriptcommon.h"
#include "ImportCache.h"
#include "engine_profile.h"

s_player player[MAX_PLAYERS];
char packfile[MAX_FILENAME_LEN];
int BGHEIGHT;
animation_id_t *animspecials, *animattacks, *animfollows, *animpains;
animation_id_t *animfalls, *animrises, *animriseattacks, *animdies;
animation_id_t *animidles, *animwalks, *animbackwalks, *animups, *animdowns;
animation_id_t *animbackpains, *animbackfalls, *animbackdies, *animbackrises;
animation_id_t *animbackriseattacks, *animblkpains, *animbackblkpains;

static unsigned checks, script_checks, normal_events, processing_calls;
static int keyboard_owner, mouse_owner;
static void *active_token, *saved_token;
static s_player_input *active_input;
static List functions;
static Interpreter toggle_script, text_script;
static int example_callbacks;
static char example_log[4096];

#define CHECK(condition) do { ++checks; assert(condition); } while(0)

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

int control_input_get_owner(int device)
{ return device == INPUT_DEVICE_KEYBOARD ? keyboard_owner : mouse_owner; }
int control_input_set_processing(int index, uint32_t processing)
{
    if(index < 0 || index >= MAX_PLAYERS) return 0;
    ++processing_calls;
    return player_input_set_processing(&player[index].input, processing);
}
int control_input_set_owner(int device, int index)
{
    if(index < -1 || index >= MAX_PLAYERS) return 0;
    if(device == INPUT_DEVICE_KEYBOARD) keyboard_owner = index;
    else if(device == INPUT_DEVICE_MOUSE) mouse_owner = index;
    else return 0;
    return 1;
}
int control_input_set_text(int index, int enable)
{
    if(index != keyboard_owner) return 0;
    player[index].input.text_active = enable;
    return 1;
}
int control_input_get_text(int index)
{ return index == keyboard_owner && player[index].input.text_active; }
int control_input_set_mouse_mode(int index, int relative)
{
    if(index != mouse_owner) return 0;
    player[index].input.mouse_relative = relative;
    return 1;
}
int control_input_get_mouse_mode(int index)
{ return index == mouse_owner && player[index].input.mouse_relative; }
int control_input_set_cursor(int index, int visible)
{
    if(index != mouse_owner) return 0;
    player[index].input.cursor_visible = visible;
    return 1;
}
int control_input_get_cursor(int index)
{ return index == mouse_owner && player[index].input.cursor_visible; }

/* Use the production constant mapper during compilation. Other input native
 * calls retain their ordinary typed arguments for runtime validation.
 */
bool Script_MapStringConstants(Instruction *instruction)
{
    if(instruction->functionRef == openbor_transconst)
        return mapstrings_transconst(
            (ScriptVariant **)instruction->theRefList->solidlist,
            (int)instruction->theRef->lVal);
    return true;
}

static HRESULT fixture_check(ScriptVariant **arguments,
    ScriptVariant **result, int count)
{
    CHECK(count == 1);
    CHECK(ScriptVariant_IsTrue(arguments[0]));
    ++script_checks;
    ScriptVariant_Clear(*result);
    return S_OK;
}

static HRESULT fixture_getlocalvar(ScriptVariant **arguments,
    ScriptVariant **result, int count)
{
    const char *name;
    CHECK(count == 1 && arguments[0]->vt == VT_STR);
    name = StrCache_Get(arguments[0]->strVal);
    if(strcmp(name, "event") == 0)
    {
        ScriptVariant_ChangeType(*result, VT_PTR);
        (*result)->ptrVal = active_token;
    }
    else if(strcmp(name, "input") == 0)
    {
        ScriptVariant_ChangeType(*result, VT_PTR);
        (*result)->ptrVal = active_input;
    }
    else
    {
        CHECK(strcmp(name, "playerindex") == 0);
        ScriptVariant_ChangeType(*result, VT_INTEGER);
        (*result)->lVal = active_input->player_index;
    }
    return S_OK;
}

static HRESULT fixture_log(ScriptVariant **arguments,
    ScriptVariant **result, int count)
{
    const char *text;
    size_t used, length;
    CHECK(count == 1 && arguments[0]->vt == VT_STR);
    text = StrCache_Get(arguments[0]->strVal);
    used = strlen(example_log);
    length = strlen(text);
    CHECK(used + length < sizeof(example_log));
    memcpy(example_log + used, text, length + 1);
    ScriptVariant_Clear(*result);
    return S_OK;
}

static void prepare_players(void)
{
    int index;
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        player_input_free(&player[index].input);
        player_input_init(&player[index].input, index);
    }
    keyboard_owner = mouse_owner = 0;
}

static void compile_script(Interpreter *interpreter, const char *name,
    const char *source)
{
    char *text = strdup(source);
    Interpreter_Init(interpreter, name, &functions);
    CHECK(SUCCEEDED(Interpreter_ParseText(interpreter, text, 1, name)));
    CHECK(SUCCEEDED(Interpreter_CompileInstructions(interpreter)));
    free(text);
}

static void execute_callback(s_player_input *input, s_player_input_event *event,
    Interpreter *interpreter)
{
    active_input = input;
    active_token = player_input_script_event_begin(input, event);
    CHECK(active_token != NULL && active_token != saved_token);
    Interpreter_Reset(interpreter);
    CHECK(SUCCEEDED(Interpreter_EvaluateImmediate(interpreter)));
    saved_token = active_token;
    player_input_script_event_end();
    active_token = NULL;
    active_input = NULL;
}

static void early_script(s_player_input *input, s_player_input_event *event,
    void *context)
{
    (void)context;
    execute_callback(input, event, &toggle_script);
}

static void normal_script(s_player_input *input, s_player_input_event *event,
    void *context)
{
    (void)context;
    ++normal_events;
    if(example_callbacks || event->type == INPUT_EVENT_TEXT_INPUT)
        execute_callback(input, event, &text_script);
}

static void runtime_contract(void)
{
    s_player_input_event event = {0};
    unsigned calls_before = processing_calls;
    const char *toggle_source =
        "void main() {\n"
        " void input = getlocalvar(\"input\");\n"
        " void event = getlocalvar(\"event\");\n"
        " check(input == get_player_input_object(getlocalvar(\"playerindex\")));\n"
        " if(get_input_event_property(event, openborconstant(\"INPUT_EVENT_PROPERTY_TYPE\"))"
        " == openborconstant(\"INPUT_EVENT_CONTROLLER_PRESS\")) {\n"
        "  int property = openborconstant(\"PLAYER_INPUT_PROPERTY_PROCESSING\");\n"
        "  int flags = get_player_input_property(input, property);\n"
        "  check(get_input_controller_state(input, 0, 5, openborconstant(\"INPUT_STATE_HELD\"), 1));\n"
        "  check(set_player_input_property(input, property, flags ^ openborconstant(\"INPUT_PROCESS_CONTROLLER\")));\n"
        "  check(set_input_event_property(event, openborconstant(\"INPUT_EVENT_PROPERTY_HANDLED\"), 1));\n"
        " }\n"
        "}\n";
    const char *text_source =
        "void main() {\n"
        " void event = getlocalvar(\"event\");\n"
        " check(get_input_event_property(event, openborconstant(\"INPUT_EVENT_PROPERTY_TEXT\")) == \"é漢\");\n"
        " check(get_input_event_property(event, openborconstant(\"INPUT_EVENT_PROPERTY_TYPE\")) == openborconstant(\"INPUT_EVENT_TEXT_INPUT\"));\n"
        "}\n";
    prepare_players();
    compile_script(&toggle_script, "inputearly.c", toggle_source);
    compile_script(&text_script, "inputevent.c", text_source);
    event.type = INPUT_EVENT_CONTROLLER_PRESS;
    event.device = INPUT_DEVICE_CONTROLLER;
    event.device_index = 0;
    event.code = 5;
    event.ticks = 100;
    CHECK(player_input_enqueue(&player[1].input, &event));
    player_input_dispatch(&player[1].input, 10, 100, early_script, normal_script, NULL);
    CHECK(!(player[1].input.processing & INPUT_PROCESS_CONTROLLER));
    CHECK(normal_events == 0);
    event.type = INPUT_EVENT_CONTROLLER_RELEASE;
    event.ticks = 101;
    CHECK(player_input_enqueue(&player[1].input, &event));
    player_input_dispatch(&player[1].input, 11, 101, early_script, normal_script, NULL);
    CHECK(normal_events == 0);
    event.type = INPUT_EVENT_CONTROLLER_PRESS;
    event.ticks = 102;
    CHECK(player_input_enqueue(&player[1].input, &event));
    player_input_dispatch(&player[1].input, 12, 102, early_script, normal_script, NULL);
    CHECK(player[1].input.processing & INPUT_PROCESS_CONTROLLER);
    CHECK(normal_events == 0);
    CHECK(!(player_input_controller_allowed(&player[1].input, 0) & (UINT64_C(1) << 5)));
    CHECK(processing_calls == calls_before + 2);

    CHECK(player_input_set_processing(&player[1].input, INPUT_PROCESS_KEYBOARD_EVENTS));
    player[1].input.text_active = 1;
    memset(&event, 0, sizeof(event));
    event.type = INPUT_EVENT_TEXT_INPUT;
    event.device = INPUT_DEVICE_KEYBOARD;
    strcpy(event.text, "é漢");
    CHECK(player_input_enqueue(&player[1].input, &event));
    player_input_dispatch(&player[1].input, 13, 103, early_script, normal_script, NULL);
    CHECK(normal_events == 1);
    CHECK(script_checks >= 12);
    Interpreter_Clear(&toggle_script);
    Interpreter_Clear(&text_script);
}

static char *read_example(const char *path)
{
    FILE *file = fopen(path, "rb");
    long length;
    char *text;
    CHECK(file != NULL);
    CHECK(fseek(file, 0, SEEK_END) == 0);
    length = ftell(file);
    CHECK(length >= 0);
    CHECK(fseek(file, 0, SEEK_SET) == 0);
    text = malloc((size_t)length + 1);
    CHECK(text != NULL);
    CHECK(fread(text, 1, (size_t)length, file) == (size_t)length);
    text[length] = 0;
    CHECK(fclose(file) == 0);
    return text;
}

/* Compile the exact creator-facing examples and execute their mode toggles.
 * This catches both unsupported sample syntax and divergence between the
 * documented control flow and the native API's actual behavior.
 */
static void example_contract(void)
{
    s_player_input_event event = {0};
    char *early = read_example("docs/examples/player-input/inputearly.c");
    char *normal = read_example("docs/examples/player-input/inputevent.c");
    prepare_players();
    example_callbacks = 1;
    compile_script(&toggle_script, "example_inputearly.c", early);
    compile_script(&text_script, "example_inputevent.c", normal);
    free(early);
    free(normal);
    event.type = INPUT_EVENT_KEY_PRESS;
    event.code = INPUT_KEY_F8;
    CHECK(player_input_enqueue(&player[0].input, &event));
    player_input_dispatch(&player[0].input, 20, 200, early_script, normal_script, NULL);
    CHECK(player[0].input.text_active);
    CHECK(!(player[0].input.processing & INPUT_PROCESS_KEYBOARD_BINDINGS));
    CHECK(player[0].input.processing & INPUT_PROCESS_CONTROLLER);
    CHECK(player[0].input.cursor_visible);
    event.type = INPUT_EVENT_KEY_RELEASE;
    CHECK(player_input_enqueue(&player[0].input, &event));
    player_input_dispatch(&player[0].input, 21, 201, early_script, normal_script, NULL);

    event.type = INPUT_EVENT_CONTROLLER_PRESS;
    event.device = INPUT_DEVICE_CONTROLLER;
    event.device_index = 0;
    event.code = 0;
    CHECK(player_input_enqueue(&player[0].input, &event));
    event.code = 1;
    CHECK(player_input_enqueue(&player[0].input, &event));
    player_input_dispatch(&player[0].input, 22, 202, early_script, normal_script, NULL);
    CHECK(!(player[0].input.processing & INPUT_PROCESS_CONTROLLER));
    event.type = INPUT_EVENT_CONTROLLER_RELEASE;
    CHECK(player_input_enqueue(&player[0].input, &event));
    player_input_dispatch(&player[0].input, 23, 203, early_script, normal_script, NULL);
    event.type = INPUT_EVENT_CONTROLLER_PRESS;
    CHECK(player_input_enqueue(&player[0].input, &event));
    player_input_dispatch(&player[0].input, 24, 204, early_script, normal_script, NULL);
    CHECK(player[0].input.processing & INPUT_PROCESS_CONTROLLER);
    CHECK(!(player_input_controller_allowed(&player[0].input, 0) & UINT64_C(2)));

    memset(&event, 0, sizeof(event));
    event.type = INPUT_EVENT_TEXT_INPUT;
    strcpy(event.text, "é漢");
    CHECK(player_input_enqueue(&player[0].input, &event));
    event.type = INPUT_EVENT_MOUSE_BUTTON_PRESS;
    event.code = INPUT_MOUSE_BUTTON_LEFT;
    event.x = 12.5;
    event.y = 24.5;
    CHECK(player_input_enqueue(&player[0].input, &event));
    event.type = INPUT_EVENT_MOUSE_WHEEL;
    event.dx = 1;
    event.dy = -2;
    CHECK(player_input_enqueue(&player[0].input, &event));
    event.type = INPUT_EVENT_KEY_PRESS;
    event.code = INPUT_KEY_BACKSPACE;
    CHECK(player_input_enqueue(&player[0].input, &event));
    player_input_dispatch(&player[0].input, 25, 205, early_script, normal_script, NULL);
    CHECK(strstr(example_log, "Text: é漢\n") != NULL);
    CHECK(strstr(example_log, "Mouse button at ") != NULL);
    CHECK(strstr(example_log, "Wheel: ") != NULL);
    CHECK(strstr(example_log, "Editing key: ") != NULL);
    CHECK(strstr(example_log, "controller processing = 0") != NULL);
    CHECK(strstr(example_log, "controller processing = 1") != NULL);

    event.type = INPUT_EVENT_KEY_PRESS;
    event.code = INPUT_KEY_F8;
    CHECK(player_input_enqueue(&player[0].input, &event));
    player_input_dispatch(&player[0].input, 26, 206, early_script, normal_script, NULL);
    CHECK(!player[0].input.text_active);
    CHECK(player[0].input.processing & INPUT_PROCESS_KEYBOARD_BINDINGS);
    CHECK(!player[0].input.cursor_visible);
    Interpreter_Clear(&toggle_script);
    Interpreter_Clear(&text_script);
    example_callbacks = 0;
}

static HRESULT get_property(void *object, int property, ScriptVariant *result)
{
    ScriptVariant args[] = {{.vt = VT_PTR, .ptrVal = object},
        {.vt = VT_INTEGER, .lVal = property}};
    ScriptVariant *arguments[] = {&args[0], &args[1]}, *output = result;
    return openbor_get_player_input_property(arguments, &output, 2);
}

static HRESULT set_property(void *object, int property, ScriptVariant value,
    ScriptVariant *result)
{
    ScriptVariant args[] = {{.vt = VT_PTR, .ptrVal = object},
        {.vt = VT_INTEGER, .lVal = property}, value};
    ScriptVariant *arguments[] = {&args[0], &args[1], &args[2]}, *output = result;
    return openbor_set_player_input_property(arguments, &output, 3);
}

static void checked_api_contract(void)
{
    static const ScriptVariant invalid[] = {
        {.vt = VT_INTEGER, .lVal = -1},
        {.vt = VT_INTEGER64, .llVal = INT64_MIN},
        {.vt = VT_UINTEGER64, .ullVal = UINT64_MAX},
        {.vt = VT_UINTEGER64, .ullVal = UINT64_C(0x100000001)},
        {.vt = VT_DECIMAL, .dblVal = NAN},
        {.vt = VT_DECIMAL, .dblVal = INFINITY},
        {.vt = VT_DECIMAL, .dblVal = -INFINITY},
        {.vt = VT_DECIMAL, .dblVal = 1e100},
        {.vt = VT_DECIMAL, .dblVal = 0.5},
        {.vt = VT_PTR, .ptrVal = (void *)(uintptr_t)1},
        {.vt = VT_EMPTY}
    };
    ScriptVariant result = {0}, *output;
    ScriptVariant value = {.vt = VT_INTEGER, .lVal = 1};
    ScriptVariant index = {.vt = VT_INTEGER}, *arguments[] = {&index};
    unsigned i;
    prepare_players();
    for(i = 0; i < MAX_PLAYERS; ++i)
    {
        index.lVal = i;
        output = &result;
        CHECK(openbor_get_player_input_object(arguments, &output, 1) == S_OK);
        CHECK(result.vt == VT_PTR && result.ptrVal == &player[i].input);
    }
    for(i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
    {
        index = invalid[i];
        output = &result;
        CHECK(openbor_get_player_input_object(arguments, &output, 1) == E_FAIL);
        CHECK(output == NULL);
        CHECK(set_property(&player[0].input, PLAYER_INPUT_PROPERTY_PROCESSING,
            invalid[i], &result) == E_FAIL);
        CHECK(player[0].input.processing == INPUT_PROCESS_DEFAULT);
    }
    CHECK(get_property((void *)(uintptr_t)1, PLAYER_INPUT_PROPERTY_PROCESSING, &result) == E_FAIL);
    CHECK(get_property(NULL, PLAYER_INPUT_PROPERTY_PROCESSING, &result) == E_FAIL);
    CHECK(get_property(&player[0], PLAYER_INPUT_PROPERTY_PROCESSING, &result) == E_FAIL);
    CHECK(get_property(&player[0].input, PLAYER_INPUT_PROPERTY_END, &result) == E_FAIL);
    CHECK(set_property(&player[0].input, PLAYER_INPUT_PROPERTY_MOUSE_X, value, &result) == E_FAIL);
    CHECK(set_property(&player[2].input, PLAYER_INPUT_PROPERTY_KEYBOARD_OWNER, value, &result) == S_OK);
    CHECK(keyboard_owner == 2 && result.lVal == 1);
    CHECK(set_property(&player[2].input, PLAYER_INPUT_PROPERTY_TEXT_ENABLED, value, &result) == S_OK);
    CHECK(result.lVal == 1 && player[2].input.text_active);
    CHECK(set_property(&player[0].input, PLAYER_INPUT_PROPERTY_TEXT_ENABLED, value, &result) == S_OK);
    CHECK(result.lVal == 0);
    value.lVal = 0;
    CHECK(set_property(&player[0].input, PLAYER_INPUT_PROPERTY_KEYBOARD_OWNER, value, &result) == S_OK);
    CHECK(keyboard_owner == 2);
    CHECK(get_property(&player[2].input, PLAYER_INPUT_PROPERTY_PLAYER_INDEX, &result) == S_OK);
    CHECK(result.lVal == 2);
    output = &result;
    CHECK(openbor_get_player_input_object(NULL, &output, 0) == E_FAIL);
    ScriptVariant_Clear(&result);
}

static void event_handle_contract(void)
{
    s_player_input_event event = {0};
    ScriptVariant args[] = {{.vt = VT_PTR},
        {.vt = VT_INTEGER, .lVal = INPUT_EVENT_PROPERTY_TEXT},
        {.vt = VT_INTEGER, .lVal = 1}};
    ScriptVariant *arguments[] = {&args[0], &args[1], &args[2]};
    ScriptVariant result = {0}, *output = &result;
    void *first;
    prepare_players();
    event.type = INPUT_EVENT_TEXT_INPUT;
    strcpy(event.text, "é漢");
    player[0].input.current_event = &event;
    player[0].input.dispatching = 1;
    first = player_input_script_event_begin(&player[0].input, &event);
    CHECK(first != NULL);
    args[0].ptrVal = first;
    CHECK(openbor_get_input_event_property(arguments, &output, 2) == S_OK);
    CHECK(result.vt == VT_STR && strcmp(StrCache_Get(result.strVal), "é漢") == 0);
    event.text[0] = 'x';
    CHECK(strcmp(StrCache_Get(result.strVal), "é漢") == 0);
    ScriptVariant_Clear(&result);
    output = &result;
    CHECK(openbor_set_input_event_property(arguments, &output, 3) == E_FAIL);
    output = &result;
    args[1].lVal = INPUT_EVENT_PROPERTY_HANDLED;
    CHECK(openbor_set_input_event_property(arguments, &output, 3) == S_OK && event.handled);
    player_input_script_event_end();
    output = &result;
    CHECK(openbor_get_input_event_property(arguments, &output, 2) == E_FAIL);
    args[0].ptrVal = player_input_script_event_begin(&player[0].input, &event);
    CHECK(args[0].ptrVal != NULL && args[0].ptrVal != first);
    args[0].ptrVal = first;
    output = &result;
    CHECK(openbor_get_input_event_property(arguments, &output, 2) == E_FAIL);
    args[0].ptrVal = &event;
    output = &result;
    CHECK(openbor_get_input_event_property(arguments, &output, 2) == E_FAIL);
    player_input_script_event_end();
    player[0].input.current_event = NULL;
    player[0].input.dispatching = 0;
    ScriptVariant_Clear(&result);
}

static void constant_contract(void)
{
    static const struct {const char *name; uint64_t value;} constants[] = {
#include "player_input_constants.inc"
    };
    unsigned i;
    for(i = 0; i < sizeof(constants) / sizeof(constants[0]); ++i)
    {
        ScriptVariant name = {0}, result = {0}, *output = &result;
        ScriptVariant *arguments[] = {&name};
        CHECK(ScriptVariant_ParseStringConstant(&name, constants[i].name) == S_OK);
        CHECK(openbor_transconst(arguments, &output, 1) == S_OK);
        CHECK(result.vt == VT_INTEGER && (uint64_t)result.lVal == constants[i].value);
        ScriptVariant_Clear(&name);
        ScriptVariant_Clear(&result);
    }
    CHECK((int)INPUT_KEY_A == (int)SDL_SCANCODE_A);
    CHECK((int)INPUT_KEY_ENTER == (int)SDL_SCANCODE_RETURN);
    CHECK((int)INPUT_KEY_F24 == (int)SDL_SCANCODE_F24);
    CHECK((int)INPUT_MODIFIER_CTRL == (int)KMOD_CTRL);
    CHECK(INPUT_MOUSE_BUTTON_X2 == SDL_BUTTON_X2);
}

/*
 * Damon V. Caskey
 * 2026-11-30
 * Parsing real callbacks exposed a lookup-table construction overrun.
 * Guard the complete structure in ordinary runs, and use an exact allocation
 * so AddressSanitizer also detects a write past its final pointer.
 */
static void parser_bounds_contract(void)
{
    const uint64_t guard = UINT64_C(0x145ea6c7fd89023b);
    struct
    {
        uint64_t before;
        ParserSet set;
        uint64_t after;
    } guarded = {.before = guard, .after = guard};
    ParserSet *allocated = calloc(1, sizeof(*allocated));
    int production;
    CHECK(allocated != NULL);
    ParserSet_Buildup(&guarded.set);
    CHECK(guarded.before == guard && guarded.after == guard);
    ParserSet_Buildup(allocated);
    for(production = 0; production < NUMPRODUCTIONS; ++production)
    {
        CHECK(guarded.set.FirstSet[production] != NULL);
        CHECK(guarded.set.FollowSet[production] != NULL);
    }
    CHECK(ParserSet_First(allocated, constant, TOKEN_HEXCONSTANT));
    CHECK(ParserSet_Follow(allocated, constant, TOKEN_MOD));
    CHECK(!ParserSet_First(allocated, switch_body, TOKEN_CASE));
    CHECK(ParserSet_First(allocated, case_label, TOKEN_CASE));
    CHECK(ParserSet_Follow(allocated, switch_body, TOKEN_RCURLY));
    CHECK(!ParserSet_Follow(allocated, case_label, TOKEN_RCURLY));
    ParserSet_Clear(&guarded.set);
    CHECK(guarded.before == guard && guarded.after == guard);
    free(allocated);
}

int main(void)
{
    int index;
    parser_bounds_contract();
    List_Init(&functions);
    /* These registrations are extracted from the production function index. */
#define theFunctionList functions
#include "player_input_registration.inc"
#undef theFunctionList
    List_InsertAfter(&functions, openbor_transconst, "openborconstant");
    List_InsertAfter(&functions, fixture_getlocalvar, "getlocalvar");
    List_InsertAfter(&functions, fixture_check, "check");
    List_InsertAfter(&functions, fixture_log, "log");
    ImportCache_Init(&functions);
    checked_api_contract();
    event_handle_contract();
    constant_contract();
    runtime_contract();
    example_contract();
    ImportCache_Clear();
    List_Clear(&functions);
    for(index = 0; index < MAX_PLAYERS; ++index)
        player_input_free(&player[index].input);
    StrCache_Clear();
    printf("Player input script tests passed: %u checks, %u compiled-script checks.\n",
        checks, script_checks);
    return 0;
}
