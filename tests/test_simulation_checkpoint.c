/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Exercise one coordinated checkpoint against actual compiled callbacks,
 * variable containers, RNG nodes, native world/entity/input state and the
 * applied SDL backend. Actual movement, animation, action, damage and binding
 * functions consume restored native state without a caller clock/counter
 * rewind. This is not general world rollback.
 */
#include "openbor.h"
#include "bitmask.h"
#include "scriptcommon.h"
#include "ImportCache.h"
#include "InterpreterCheckpoint.h"
#include "simulation_checkpoint.h"
#include "native_world_checkpoint_fields.h"
#include "meshmap_events_runtime.h"
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* Observe cache references without exporting production fixture hooks. */
#include "../engine/source/scriptlib/ScriptVariant.c"
#undef printf
#undef malloc
#undef calloc
#undef realloc
#undef strdup

enum { TRACKED_ALLOCATIONS = 65536, OBSERVATIONS = 64, OBSERVATION_VALUES = 13,
       IMAGE_LIMIT = 32, MANIFEST_COUNT = 4, AUTOMATIC_EXTRA_COUNT = 4 };
static unsigned checks, failure_cases, script_observations;
static const char *check_case = "setup", *check_component = "fixture";
static int check_round = -1, check_tick = -1, check_owner = -1, check_slot = -1;
#define CHECK(condition) do { ++checks; if(!(condition)) { \
    fprintf(stderr, "Checkpoint failure: case=%s round=%d tick=%d component=%s owner=%d slot=%d at %s:%d: %s\n", \
        check_case, check_round, check_tick, check_component, check_owner, check_slot, __FILE__, __LINE__, #condition); \
    abort(); } } while(0)

static void *tracked[TRACKED_ALLOCATIONS];
static size_t tracked_count;
static unsigned allocation_calls, allocation_fail_at;
static int allocation_scope;
void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *pointer, size_t size);
void __real_free(void *pointer);

static void track_add(void *pointer)
{
    if(!pointer) return;
    assert(tracked_count < TRACKED_ALLOCATIONS);
    tracked[tracked_count++] = pointer;
}

static void track_remove(void *pointer)
{
    size_t index;
    if(!pointer) return;
    for(index = 0; index < tracked_count; ++index)
        if(tracked[index] == pointer)
        {
            tracked[index] = tracked[--tracked_count];
            return;
        }
}

static int allocation_rejected(void)
{
    if(!allocation_scope) return 0;
    ++allocation_calls;
    return allocation_fail_at && allocation_calls == allocation_fail_at;
}

void *__wrap_malloc(size_t size)
{
    void *result;
    if(allocation_rejected()) return NULL;
    result = __real_malloc(size); track_add(result); return result;
}

void *__wrap_calloc(size_t count, size_t size)
{
    void *result;
    if(allocation_rejected()) return NULL;
    result = __real_calloc(count, size); track_add(result); return result;
}

void *__wrap_realloc(void *pointer, size_t size)
{
    void *result;
    if(allocation_rejected()) return NULL;
    track_remove(pointer);
    result = __real_realloc(pointer, size);
    if(result) track_add(result);
    else if(size) track_add(pointer);
    return result;
}

void __wrap_free(void *pointer) { track_remove(pointer); __real_free(pointer); }

static void allocation_begin(unsigned fail_at)
{
    CHECK(!allocation_scope);
    allocation_calls = 0; allocation_fail_at = fail_at; allocation_scope = 1;
}

static unsigned allocation_end(void)
{
    CHECK(allocation_scope);
    allocation_scope = 0;
    return allocation_calls;
}

void *checkAlloc(void *pointer, size_t size, const char *function, const char *file, int line)
{
    (void)size; (void)function; (void)file; (void)line;
    CHECK(pointer); return pointer;
}

static Uint8 keyboard[SDL_NUM_SCANCODES];
static unsigned keyboard_reads, polls, joystick_polls, tick_reads;
static unsigned mode_calls, fullscreen_calls, shutdown_calls, callbacks, inputall_calls;
static unsigned video_events, vibrations, rumble_calls, keyscript_calls;
static key_mask_t keyscript_consumption;
static const Uint8 *fixture_keyboard(int *count)
{
    ++keyboard_reads;
    if(count) *count = SDL_NUM_SCANCODES;
    return keyboard;
}
static int fixture_poll(SDL_Event *event) { ++polls; return SDL_PollEvent(event); }
static void fixture_joysticks(void) { ++joystick_polls; SDL_JoystickUpdate(); }
static Uint32 fixture_ticks(void) { ++tick_reads; return SDL_GetTicks(); }
static int fixture_relative(SDL_bool enable) { (void)enable; ++mode_calls; return 0; }
static void fixture_start_text(void) { ++mode_calls; }
static void fixture_stop_text(void) { ++mode_calls; }
static int fixture_cursor(int visible) { ++mode_calls; return visible; }
static int fixture_rumble(SDL_Haptic *haptic, float strength, Uint32 length)
{
    (void)haptic; (void)strength; (void)length;
    ++rumble_calls;
    return 0;
}
#define SDL_GetKeyboardState fixture_keyboard
#define SDL_PollEvent fixture_poll
#define SDL_JoystickUpdate fixture_joysticks
#define SDL_GetTicks fixture_ticks
#define SDL_SetRelativeMouseMode fixture_relative
#define SDL_StartTextInput fixture_start_text
#define SDL_StopTextInput fixture_stop_text
#define SDL_ShowCursor fixture_cursor
#define SDL_HapticRumblePlay fixture_rumble
#include "../engine/sdl/control.c"
#undef SDL_GetKeyboardState
#undef SDL_PollEvent
#undef SDL_JoystickUpdate
#undef SDL_GetTicks
#undef SDL_SetRelativeMouseMode
#undef SDL_StartTextInput
#undef SDL_StopTextInput
#undef SDL_ShowCursor
#undef SDL_HapticRumblePlay
#undef main

int default_keys[MAX_BTN_NUM];
s_playercontrols default_control;
SDL_Window *window;
s_videomodes stored_videomodes;
int stretch;
s_player player[MAX_PLAYERS];
static s_playercontrols controls[MAX_PLAYERS];
s_playercontrols *playercontrolpointers[MAX_PLAYERS];
static entity fixture_entities[MAX_PLAYERS];
static entity fixture_reference_entity;
static entity *fixture_population[MAX_PLAYERS + 1];
entity **ent_list = fixture_population;
int ent_list_size, ent_max, ent_count, ent_stack_size;
int max_animations = 1, max_attack_types = MAX_ATKS;
uint64_t entity_attack_id_next = 1;
entity *self, *stalker, *firstplayer;
int stalking;
s_lasthit lasthit;
static s_anim fixture_animation;
static s_scripts fixture_entity_scripts;
static s_anim *fixture_animation_table[] = {&fixture_animation};
static s_move fixture_moves[4];
static s_move *fixture_move_table[4];
static uint64_t fixture_delays[] = {1, 1, 1, 1};
s_attack emptyattack = {0};
const s_defense default_defense = {.factor = 1.0f,
    .damage_min = INT_MIN, .damage_max = INT_MAX};
s_axis_principal_float default_model_dropv;
#define FIXTURE_WORLD_GLOBAL(type, name) type name;
NATIVE_WORLD_ENGINE_GLOBAL_FIELDS(FIXTURE_WORLD_GLOBAL)
#undef FIXTURE_WORLD_GLOBAL
#define FIXTURE_WORLD_ARRAY(type, name, count) type name[count];
NATIVE_WORLD_GLOBAL_ARRAY_FIELDS(FIXTURE_WORLD_ARRAY)
#undef FIXTURE_WORLD_ARRAY
static s_com hold_command;
static s_level fixture_level, other_level;
s_level *level;
static s_set_entry fixture_sets[2];
s_set_entry *levelsets = fixture_sets;
int current_set, _pause, endgame, goto_mainmenu_flag;
int current_level, current_stage = 1, current_spawn, current_palette, num_difficulties = 2;
entity *smartbomber, *textbox;
key_mask_t bothkeys, bothnewkeys;
e_screen_status screen_status;
char *currentScene;
static a_playrecstatus fixture_recorder;
a_playrecstatus *playrecstatus = &fixture_recorder;
Script *pcurrentscript;
static unsigned active_probes, update_calls;
static key_mask_t inputall_consumption;
enum { EVENT_LIMIT = 256, QUEUE_LIMIT = 8, SUFFIX_COUNT = 3 };
static s_player_input_event delivered[EVENT_LIMIT];
static unsigned delivered_count;
static const uint64_t fixture_time = (UINT64_C(1) << 38) + 100;

char packfile[MAX_FILENAME_LEN];
Varlist global_var_list;
List theFunctionList;
int max_script_vars = 8, no_nested_script, no_cmd_compatible;
static List scriptheap;
static Script input_script, input_alias, event_script;
static Varlist *manifest[MANIFEST_COUNT];
static int automatic_variables;
static Varlist automatic_entity_variables;
static Script automatic_alias;
static Varlist *automatic_owners[AUTOMATIC_EXTRA_COUNT];
static uint64_t fixture_rng, fixture_signal;
static s_simulation_checkpoint *active_checkpoint;
static unsigned draw_count, gate_outcomes;
static uint32_t draw_trace[EVENT_LIMIT];
static int callbacks_enabled;

char *ob_gettrans(char *id) { return id; }
void video_fullscreen_flip(void) { ++fullscreen_calls; }
void borShutdown(int status, const char *format, ...)
{
    va_list arguments;
    (void)status;
    va_start(arguments, format); vfprintf(stderr, format, arguments); va_end(arguments);
    abort();
}

void writeToLogFile(const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format); vfprintf(stderr, format, arguments); va_end(arguments);
}

uint64_t timer_uticks(void) { return 1; }
bool Script_MapStringConstants(Instruction *instruction) { (void)instruction; return true; }

int openpackfile(const char *path, const char *archive)
{ (void)path; (void)archive; return -1; }
int closepackfile(int handle) { (void)handle; return -1; }
int readpackfile(int handle, void *buffer, int length)
{ (void)handle; (void)buffer; (void)length; return -1; }
int seekpackfile(int handle, int offset, int origin)
{ (void)handle; (void)offset; (void)origin; return -1; }
void get_now_string(char buffer[], unsigned size, char *pattern)
{ (void)pattern; snprintf(buffer, size, "simulation-checkpoint-test"); }
int is_frozen(entity *object) { (void)object; return 0; }

/* These services are outside the exercised native state paths. Unexpected
 * lifecycle/resource work fails loudly; optional script hooks are observers
 * only. The mutation functions themselves are copied from openbor.c. */
void meshmap_events_runtime_move(entity *object, float *x, float *z)
{ (void)object; (void)x; (void)z; CHECK(!level->meshmaps); }
void execute_onmovea_script(entity *object) { (void)object; CHECK(0); }
void check_link_move(float x, float z) { (void)x; (void)z; CHECK(0); }
void execute_animation_script(entity *object) { CHECK(object == &fixture_entities[0]); }
void execute_takedamage_script(entity *object, entity *other, s_attack *attack)
{ CHECK(object == &fixture_entities[0]); CHECK(other == &fixture_entities[2]); CHECK(attack->attack_force == 1); }
void execute_ondeath_script(entity *object, entity *other, s_attack *attack)
{ (void)object; (void)other; (void)attack; CHECK(0); }
void execute_on_bind_update_other_to_self(entity *object, entity *other, s_bind *bind)
{ CHECK(object == &fixture_entities[0]); CHECK(other == &fixture_entities[1]); CHECK(bind == &other->binding); }
void execute_on_bind_update_self_to_other(entity *object, entity *other, s_bind *bind)
{ CHECK(object == &fixture_entities[1]); CHECK(other == &fixture_entities[0]); CHECK(bind == &object->binding); }
const s_defense *defense_find_current_object(const entity *object, const s_body *body, attack_type_t type)
{ (void)object; (void)body; (void)type; return &default_defense; }
void unfrozen(entity *object) { (void)object; CHECK(0); }
void ent_set_colourmap(entity *object, uint64_t which) { (void)object; (void)which; CHECK(0); }
void kill_entity(entity *object, e_kill_entity_trigger trigger) { (void)object; (void)trigger; CHECK(0); }
void ent_set_anim(entity *object, animation_id_t animation, int resetable)
{ (void)object; (void)animation; (void)resetable; CHECK(0); }
void dropweapon(entity *object, int flag) { (void)object; (void)flag; CHECK(0); }
void set_weapon(entity *object, int weapon, int animation)
{ (void)object; (void)weapon; (void)animation; CHECK(0); }
int set_idle(entity *object) { (void)object; CHECK(0); return 0; }
void ent_spawn_ent(entity *object) { (void)object; CHECK(0); }
void ent_summon_ent(entity *object) { (void)object; CHECK(0); }
void child_spawn_execute_list(s_child_spawn *head, entity *parent)
{ (void)head; (void)parent; CHECK(0); }
void frame_sound_execute_collection(const s_frame_sound_collection *sounds, uint64_t owner)
{ (void)sounds; (void)owner; CHECK(0); }
bool check_jumpframe(entity *object, uint64_t frame)
{ (void)object; (void)frame; return false; }
int star_spawn(entity *parent, s_projectile *projectile)
{ (void)parent; (void)projectile; CHECK(0); return 0; }
entity *knife_spawn(entity *parent, s_projectile *projectile)
{ (void)parent; (void)projectile; CHECK(0); return NULL; }
entity *bomb_spawn(entity *parent, s_projectile *projectile)
{ (void)parent; (void)projectile; CHECK(0); return NULL; }
void anigif_close(anigif_info *info) { (void)info; CHECK(0); }
void freesprite(s_sprite *sprite) { (void)sprite; CHECK(0); }
void freescreen(s_screen **screen) { (void)screen; CHECK(0); }

#include "simulation_checkpoint_entities.inc"

#include "simulation_checkpoint_engine.inc"
static void player_input_early_callback(s_player_input *input,
    s_player_input_event *event, void *context);
static void player_input_event_callback(s_player_input *input,
    s_player_input_event *event, void *context);
static void update_internal(int ingame, int usevwait);
void execute_input_scripts(int index);
void execute_keyscripts(void);
#include "simulation_checkpoint_input.inc"

typedef struct s_host_counts
{
    unsigned keyboard, events, joysticks, ticks, modes, fullscreen, shutdown;
    unsigned callbacks, inputall, video_events, vibrations, rumble, keyscripts;
} s_host_counts;

static s_host_counts host_counts(void)
{
    s_host_counts result = {keyboard_reads, polls, joystick_polls, tick_reads,
        mode_calls, fullscreen_calls, shutdown_calls, callbacks, inputall_calls,
        video_events, vibrations, rumble_calls, keyscript_calls};
    return result;
}
static void host_unchanged(s_host_counts before)
{
    s_host_counts after = host_counts();
    CHECK(memcmp(&before, &after, sizeof(before)) == 0);
}

/* Repeated execution intentionally runs ordinary callbacks. Keep host effect
 * counters separate so those callbacks cannot hide a nested physical poll or
 * text/mouse mode change behind an otherwise deterministic input trace. */
static void host_effects_unchanged(s_host_counts before)
{
    s_host_counts after = host_counts();
    after.callbacks = before.callbacks;
    after.inputall = before.inputall;
    after.keyscripts = before.keyscripts;
    CHECK(memcmp(&before, &after, sizeof(after)) == 0);
}

typedef struct s_native_world_image
{
#define FIXTURE_WORLD_GLOBAL(type, name) type name;
    NATIVE_WORLD_GLOBAL_FIELDS(FIXTURE_WORLD_GLOBAL)
#undef FIXTURE_WORLD_GLOBAL
#define FIXTURE_WORLD_ARRAY(type, name, count) type name[count];
    NATIVE_WORLD_GLOBAL_ARRAY_FIELDS(FIXTURE_WORLD_ARRAY)
#undef FIXTURE_WORLD_ARRAY
#define FIXTURE_WORLD_LEVEL(name) __typeof__(((s_level *)0)->name) level_##name;
    NATIVE_WORLD_LEVEL_VALUE_FIELDS(FIXTURE_WORLD_LEVEL)
#undef FIXTURE_WORLD_LEVEL
    e_screen_status screen;
} s_native_world_image;

/* Capture complete player/world structs as an independent observation. This
 * catches accidental restoration of non-input fields as well as omissions.
 * Queue ownership is normalized only for successful semantic comparisons;
 * refused operations must preserve the original pointers and capacities. */
typedef struct s_fixture_image
{
    s_player players[MAX_PLAYERS];
    entity entities[MAX_PLAYERS];
    entity reference_entity;
    s_native_world_image world;
    s_player_input_event queued[MAX_PLAYERS][QUEUE_LIMIT];
    s_playercontrols controls[MAX_PLAYERS], defaults;
    s_input_device_state safe, last;
    s_input_native_sources native[MAX_PLAYERS], preview[MAX_PLAYERS];
    s_input_native_blocks blocks[MAX_PLAYERS], preview_blocks[MAX_PLAYERS];
    uint32_t previous[MAX_PLAYERS];
    unsigned char consumed_keys[MAX_PLAYERS][PLAYER_INPUT_KEY_COUNT];
    uint64_t consumed_controllers[MAX_PLAYERS][JOY_LIST_TOTAL];
    unsigned char shortcuts[PLAYER_INPUT_KEY_COUNT], safe_shortcuts[PLAYER_INPUT_KEY_COUNT];
    uint64_t world_time;
    key_mask_t keys, fresh;
    int keyboard_owner, mouse_owner;
} s_fixture_image;

static void image_capture(s_fixture_image *image, int normalize)
{
    int index;
    size_t event;
    memset(image, 0, sizeof(*image));
#define FIXTURE_WORLD_GLOBAL(type, name) memcpy(&image->world.name, &name, sizeof(name));
    NATIVE_WORLD_GLOBAL_FIELDS(FIXTURE_WORLD_GLOBAL)
#undef FIXTURE_WORLD_GLOBAL
#define FIXTURE_WORLD_ARRAY(type, name, count) memcpy(image->world.name, name, sizeof(name));
    NATIVE_WORLD_GLOBAL_ARRAY_FIELDS(FIXTURE_WORLD_ARRAY)
#undef FIXTURE_WORLD_ARRAY
#define FIXTURE_WORLD_LEVEL(name) memcpy(&image->world.level_##name, &level->name, sizeof(level->name));
    NATIVE_WORLD_LEVEL_VALUE_FIELDS(FIXTURE_WORLD_LEVEL)
#undef FIXTURE_WORLD_LEVEL
    image->world.screen = screen_status;
    memcpy(image->players, player, sizeof(player));
    memcpy(image->entities, fixture_entities, sizeof(fixture_entities));
    image->reference_entity = fixture_reference_entity;
    memcpy(image->controls, controls, sizeof(controls));
    image->defaults = default_control;
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        const s_player_input *input = &player[index].input;
        CHECK(input->event_count <= QUEUE_LIMIT);
        for(event = 0; event < input->event_count; ++event)
            image->queued[index][event] = input->events[
                (input->event_head + event) % input->event_capacity];
        if(normalize)
        {
            image->players[index].input.events = NULL;
            image->players[index].input.event_head = 0;
            image->players[index].input.event_capacity = 0;
        }
    }
    image->safe = input_safe_devices;
    image->last = input_last_devices;
    memcpy(image->native, input_native_sources, sizeof(image->native));
    memcpy(image->preview, input_preview_sources, sizeof(image->preview));
    memcpy(image->blocks, input_safe_blocks, sizeof(image->blocks));
    memcpy(image->preview_blocks, input_preview_blocks, sizeof(image->preview_blocks));
    memcpy(image->previous, input_previous_processing, sizeof(image->previous));
    memcpy(image->consumed_keys, input_consumed_keys, sizeof(image->consumed_keys));
    memcpy(image->consumed_controllers, input_consumed_controllers, sizeof(image->consumed_controllers));
    memcpy(image->shortcuts, input_shortcut_keys, sizeof(image->shortcuts));
    memcpy(image->safe_shortcuts, input_safe_shortcuts, sizeof(image->safe_shortcuts));
    image->world_time = _time;
    image->keys = bothkeys;
    image->fresh = bothnewkeys;
    image->keyboard_owner = input_keyboard_player;
    image->mouse_owner = input_mouse_player;
}
/* Exact scalar/array comparisons form the successful continuation oracle.
 * Aggregate bytes remain useful for failed-transaction identity assertions,
 * where the contract also prohibits changing storage addresses or capacity. */
#define SAME(field) CHECK(left->field == right->field)
#define SAME_BYTES(field) CHECK(memcmp(&left->field, &right->field, sizeof(left->field)) == 0)

static void compare_event(const s_player_input_event *left, const s_player_input_event *right)
{
    SAME(type); SAME(device); SAME(device_index); SAME(code); SAME(keycode);
    SAME(modifiers); SAME(value); SAME(length); SAME(inside); SAME(handled);
    SAME_BYTES(x); SAME_BYTES(y); SAME_BYTES(dx); SAME_BYTES(dy); SAME_BYTES(text);
    SAME(time); SAME(ticks); SAME(sequence); SAME(queued_sequence); SAME(held_ticks);
}

static void compare_device(const s_input_device_state *left, const s_input_device_state *right)
{
    SAME_BYTES(keyboard); SAME_BYTES(keyboard_suppressed); SAME_BYTES(controllers);
    SAME(touch); SAME(ticks); SAME(focused); SAME(focus_regained); SAME(controllers_enabled);
}

static void compare_button(const s_player_input_button *left, const s_player_input_button *right)
{
    SAME(raw); SAME(raw_pressed); SAME(raw_released); SAME(down); SAME(pressed);
    SAME(released); SAME(blocked); SAME(game_blocked); SAME(keycode); SAME(since);
}

static void compare_player_input(const s_player_input *left, const s_player_input *right)
{
    int index, controller;
    SAME(processing); SAME(player_index); SAME(initialized); SAME(text_active);
    SAME(mouse_relative); SAME(cursor_visible); SAME(reset_game); SAME(native_cancel_sources);
    SAME(cancellation_serial); SAME_BYTES(device_generation); SAME(modifiers);
    SAME_BYTES(mouse_x); SAME_BYTES(mouse_y); SAME_BYTES(mouse_dx); SAME_BYTES(mouse_dy);
    SAME_BYTES(raw_mouse_x); SAME_BYTES(raw_mouse_y); SAME_BYTES(wheel_x); SAME_BYTES(wheel_y);
    SAME(mouse_inside); SAME(raw_mouse_inside);
    SAME(event_count); SAME(next_sequence); SAME(next_queued_sequence);
    SAME(dispatch_time); SAME(dispatch_ticks); SAME(dispatch_boundary); SAME(dispatching);
    CHECK(!left->current_event && !right->current_event);
    for(index = 0; index < PLAYER_INPUT_KEY_COUNT; ++index)
    {
        check_slot = index; compare_button(&left->keys[index], &right->keys[index]);
    }
    for(index = 0; index < PLAYER_INPUT_MOUSE_BUTTON_COUNT; ++index)
    {
        check_slot = index; compare_button(&left->mouse_buttons[index], &right->mouse_buttons[index]);
    }
    for(controller = 0; controller < PLAYER_INPUT_CONTROLLER_COUNT; ++controller)
        for(index = 0; index < PLAYER_INPUT_CONTROLLER_BUTTON_COUNT; ++index)
        {
            check_slot = controller * PLAYER_INPUT_CONTROLLER_BUTTON_COUNT + index;
            compare_button(&left->controllers[controller][index], &right->controllers[controller][index]);
        }
    check_slot = -1;
}

static void compare_controls(const s_playercontrols *left, const s_playercontrols *right)
{
    SAME_BYTES(settings); SAME(keyflags); SAME(newkeyflags); SAME(releasedkeyflags);
    SAME(cancelledkeyflags); SAME(kb_break);
}

static void compare_native_sources(const s_input_native_sources *left, const s_input_native_sources *right)
{
    SAME(controls); SAME(keyboard); SAME_BYTES(controllers); SAME(touch);
    SAME_BYTES(keyboard_codes); SAME_BYTES(controller_codes);
}

static void compare_native_blocks(const s_input_native_blocks *left, const s_input_native_blocks *right)
{
    SAME_BYTES(keyboard); SAME_BYTES(controllers); SAME(touch);
}

static void compare_player(const s_player *left, const s_player *right)
{
    int index;
    SAME(ent); SAME(score); SAME(lives); SAME(credits);
    SAME_BYTES(name); SAME(colourmap); SAME(spawnhealth); SAME(spawnmp);
    SAME(joining); SAME(hasplayed); SAME(weapnum); SAME(status); SAME(meta_tag); SAME(meta_data);
    SAME(keys); SAME(newkeys); SAME(playkeys); SAME(releasekeys); SAME(prevkeys); SAME(disablekeys);
    SAME(native_input_entity); SAME(native_input_retaining);
    SAME(native_input_pending.press); SAME(native_input_pending.release); SAME(native_input_pending.charge_eligible);
    SAME(command_input_count); SAME(command_input_index);
    SAME(command_input_hold_start_valid); SAME(command_input_hold_trigger_valid);
    SAME_BYTES(command_input_hold_start_time); SAME_BYTES(command_input_hold_trigger_time);
    for(index = 0; index < MAX_SPECIAL_INPUTS; ++index)
    {
        check_slot = index;
        SAME(command_input_history[index].press); SAME(command_input_history[index].press_chord);
        SAME(command_input_history[index].hold); SAME(command_input_history[index].release);
        SAME(command_input_history[index].held); SAME(command_input_history[index].time);
        SAME(command_input_history[index].ticks);
    }
    check_slot = -1;
    compare_player_input(&left->input, &right->input);
}

static void compare_world_entity(const entity *left, const entity *right)
{
    /* Fixed outer owners and resource addresses make the complete entity
     * image comparable, including fields absent from the input checkpoint. */
    CHECK(memcmp(left, right, sizeof(*left)) == 0);
}

static void image_matches(const s_fixture_image *expected, int normalize)
{
    static s_fixture_image actual;
    const s_fixture_image *left = expected, *right = &actual;
    int index;
    size_t event;
    image_capture(&actual, normalize);
    compare_world_entity(&expected->reference_entity, &actual.reference_entity);
    if(!normalize)
    {
        CHECK(memcmp(&actual, expected, sizeof(actual)) == 0);
        return;
    }
    SAME(world_time); SAME(keys); SAME(fresh); SAME(keyboard_owner); SAME(mouse_owner);
    SAME_BYTES(world);
    SAME_BYTES(previous); SAME_BYTES(consumed_keys); SAME_BYTES(consumed_controllers);
    SAME_BYTES(shortcuts); SAME_BYTES(safe_shortcuts);
    compare_controls(&expected->defaults, &actual.defaults);
    compare_device(&expected->safe, &actual.safe); compare_device(&expected->last, &actual.last);
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        check_owner = index;
        compare_player(&expected->players[index], &actual.players[index]);
        compare_world_entity(&expected->entities[index], &actual.entities[index]);
        compare_controls(&expected->controls[index], &actual.controls[index]);
        compare_native_sources(&expected->native[index], &actual.native[index]);
        compare_native_sources(&expected->preview[index], &actual.preview[index]);
        compare_native_blocks(&expected->blocks[index], &actual.blocks[index]);
        compare_native_blocks(&expected->preview_blocks[index], &actual.preview_blocks[index]);
        for(event = 0; event < expected->players[index].input.event_count; ++event)
        {
            check_slot = (int)event;
            compare_event(&expected->queued[index][event], &actual.queued[index][event]);
        }
    }
    check_owner = check_slot = -1;
}
#undef SAME
#undef SAME_BYTES

typedef struct s_value_image
{
    ScriptVariant value;
    char *text;
    size_t length;
} s_value_image;

typedef struct s_instruction_image
{
    Instruction *address;
    Instruction instruction;
    s_value_image value;
    List arguments;
} s_instruction_image;

typedef struct s_vm_image
{
    Interpreter *address;
    Interpreter interpreter;
    s_instruction_image *instructions;
    size_t count;
} s_vm_image;

typedef struct s_observation
{
    int count;
    s_value_image values[OBSERVATION_VALUES];
} s_observation;
static s_observation observations[OBSERVATIONS];

static char *copy_text(const char *text, size_t length)
{
    char *result = malloc(length + 1);
    CHECK(result); memcpy(result, text, length); result[length] = 0; return result;
}

static void value_image(s_value_image *image, const ScriptVariant *value)
{
    ScriptVariantStringView view;
    memset(image, 0, sizeof(*image)); image->value = *value;
    if(value->vt == VT_STR)
    {
        CHECK(ScriptVariant_GetStringView(value, NULL, 0, &view) == S_OK);
        image->length = view.length; image->text = copy_text(view.string, view.length);
    }
}

static void value_compare(const s_value_image *image, const ScriptVariant *value, int identity)
{
    ScriptVariantStringView view;
    CHECK(image->value.vt == value->vt);
    CHECK(image->value.reference_kind == value->reference_kind);
    CHECK(memcmp(&image->value.entity_ref, &value->entity_ref,
        sizeof(value->entity_ref)) == 0);
    switch(value->vt)
    {
        case VT_EMPTY: break;
        case VT_INTEGER: CHECK(image->value.lVal == value->lVal); break;
        case VT_INTEGER64: CHECK(image->value.llVal == value->llVal); break;
        case VT_UINTEGER64: CHECK(image->value.ullVal == value->ullVal); break;
        case VT_PTR:
            CHECK(image->value.ptrVal == value->ptrVal);
            break;
        case VT_DECIMAL: CHECK(memcmp(&image->value.dblVal, &value->dblVal, sizeof(value->dblVal)) == 0); break;
        case VT_STR:
            CHECK(ScriptVariant_GetStringView(value, NULL, 0, &view) == S_OK);
            CHECK(image->length == view.length && memcmp(image->text, view.string, view.length) == 0);
            if(identity) CHECK(image->value.strVal == value->strVal);
            break;
        default: CHECK(0);
    }
}

static void take_vm_image(s_vm_image *image, Interpreter *interpreter)
{
    size_t index;
    memset(image, 0, sizeof(*image));
    image->address = interpreter; image->interpreter = *interpreter;
    CHECK(interpreter->theInstructionList.size >= 0);
    image->count = (size_t)interpreter->theInstructionList.size;
    image->instructions = calloc(image->count ? image->count : 1, sizeof(*image->instructions));
    CHECK(image->instructions);
    for(index = 0; index < image->count; ++index)
    {
        s_instruction_image *saved = &image->instructions[index];
        Instruction *instruction = interpreter->theInstructionList.solidlist[index];
        CHECK(instruction); saved->address = instruction; saved->instruction = *instruction;
        if(instruction->theVal) value_image(&saved->value, instruction->theVal);
        if(instruction->theRefList) saved->arguments = *instruction->theRefList;
    }
}

static void compare_vm_image(const s_vm_image *image, int identity)
{
    size_t index;
    const Interpreter *interpreter = image->address;
    /* Raw bytes are useful only for a rejected transaction's no-change
     * assertion. Successful replay compares logical execution fields and
     * separately verifies stable compiled addresses, without using padding
     * or incidental parser state as the continuation oracle. */
    if(identity) CHECK(memcmp(&image->interpreter, interpreter, sizeof(*interpreter)) == 0);
    CHECK(image->interpreter.pCurrentInstruction == interpreter->pCurrentInstruction);
    CHECK(image->interpreter.pCurrentCall == interpreter->pCurrentCall);
    CHECK(image->interpreter.pReturnEntry == interpreter->pReturnEntry);
    CHECK(image->interpreter.bCallCompleted == interpreter->bCallCompleted);
    CHECK(image->interpreter.bMainCompleted == interpreter->bMainCompleted);
    CHECK(image->interpreter.bReset == interpreter->bReset);
    CHECK(image->interpreter.theInstructionList.size == interpreter->theInstructionList.size);
    CHECK(image->interpreter.theInstructionList.index == interpreter->theInstructionList.index);
    CHECK(image->interpreter.theInstructionList.current == interpreter->theInstructionList.current);
    CHECK(image->interpreter.pMainEntry == interpreter->pMainEntry);
    CHECK(image->interpreter.pClearEntry == interpreter->pClearEntry);
    CHECK(image->interpreter.pInitEntry == interpreter->pInitEntry);
    for(index = 0; index < image->count; ++index)
    {
        const s_instruction_image *saved = &image->instructions[index];
        Instruction *instruction = interpreter->theInstructionList.solidlist[index];
        check_slot = (int)index;
        CHECK(instruction == saved->address);
        if(identity) CHECK(memcmp(&saved->instruction, instruction, sizeof(*instruction)) == 0);
        CHECK(saved->instruction.OpCode == instruction->OpCode);
        CHECK(saved->instruction.theVal == instruction->theVal);
        CHECK(saved->instruction.theRef == instruction->theRef);
        CHECK(saved->instruction.theRef2 == instruction->theRef2);
        CHECK(saved->instruction.functionRef == instruction->functionRef);
        CHECK(saved->instruction.theRefList == instruction->theRefList);
        if(instruction->theVal) value_compare(&saved->value, instruction->theVal, identity);
        if(instruction->theRefList)
        {
            if(identity) CHECK(memcmp(&saved->arguments, instruction->theRefList, sizeof(*instruction->theRefList)) == 0);
            CHECK(saved->arguments.index == instruction->theRefList->index);
            CHECK(saved->arguments.current == instruction->theRefList->current);
            CHECK(saved->arguments.size == instruction->theRefList->size);
            CHECK(saved->arguments.solidlist == instruction->theRefList->solidlist);
        }
    }
    check_slot = -1;
}

static void release_vm_image(s_vm_image *image)
{
    size_t index;
    for(index = 0; index < image->count; ++index) free(image->instructions[index].value.text);
    free(image->instructions); memset(image, 0, sizeof(*image));
}

static size_t string_references(void)
{
    int index;
    size_t result = 0;
    for(index = 0; index < strcache_size; ++index)
    {
        CHECK(strcache[index].ref >= 0);
        CHECK(!!strcache[index].ref == !!strcache[index].str);
        result += (size_t)strcache[index].ref;
    }
    return result;
}

static HRESULT fixture_observe(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    s_observation *observation;
    int index;
    CHECK(script_observations < OBSERVATIONS && count <= OBSERVATION_VALUES);
    observation = &observations[script_observations++]; observation->count = count;
    for(index = 0; index < count; ++index) value_image(&observation->values[index], arguments[index]);
    ScriptVariant_Clear(*result); return S_OK;
}

static void clear_observations(void)
{
    unsigned observation;
    int index;
    for(observation = 0; observation < script_observations; ++observation)
        for(index = 0; index < observations[observation].count; ++index)
            free(observations[observation].values[index].text);
    memset(observations, 0, sizeof(observations)); script_observations = 0;
}

static void compare_observations(const s_observation *expected, unsigned count)
{
    unsigned observation;
    int index;
    CHECK(script_observations == count);
    for(observation = 0; observation < count; ++observation)
    {
        check_owner = (int)observation;
        CHECK(expected[observation].count == observations[observation].count);
        for(index = 0; index < observations[observation].count; ++index)
        {
            const s_value_image *reference = &expected[observation].values[index];
            const s_value_image *actual = &observations[observation].values[index];
            check_slot = index;
            CHECK(reference->value.vt == actual->value.vt);
            if(actual->value.vt == VT_STR)
                CHECK(reference->length == actual->length && memcmp(reference->text, actual->text, actual->length) == 0);
            else value_compare(reference, &actual->value, 0);
        }
    }
    check_owner = check_slot = -1;
}

static void retain_observations(s_observation *destination)
{
    unsigned observation;
    int index;
    for(observation = 0; observation < script_observations; ++observation)
    {
        destination[observation] = observations[observation];
        for(index = 0; index < observations[observation].count; ++index)
            destination[observation].values[index].text = observations[observation].values[index].text
                ? copy_text(observations[observation].values[index].text, observations[observation].values[index].length) : NULL;
    }
}

static void release_observations(s_observation *saved, unsigned count)
{
    unsigned observation;
    int index;
    for(observation = 0; observation < count; ++observation)
        for(index = 0; index < saved[observation].count; ++index) free(saved[observation].values[index].text);
}

static void compile_script(Script *script, const char *source)
{
    char *text = copy_text(source, strlen(source));
    Script_Init(script, "simulation-checkpoint.c", NULL, 1);
    CHECK(SUCCEEDED(Interpreter_ParseText(script->pinterpreter, text, 1, "simulation-checkpoint.c")));
    CHECK(SUCCEEDED(Interpreter_CompileInstructions(script->pinterpreter)));
    free(text);
}

static ScriptVariant integer_value(int value)
{
    ScriptVariant result = {0}; result.vt = VT_INTEGER; result.lVal = value; return result;
}

static void clear_string_cache(void)
{
    ScriptVariant zero = integer_value(0);
    /* The legacy concatenation helper retains one scratch result outside
     * the VM. Retire that temporary reference before synthetic cache teardown
     * so the next isolated fixture does not inherit an invalid cache handle. */
    ScriptVariant_Add(&zero, &zero);
    StrCache_Clear();
}

typedef struct s_varlist_image
{
    int magic, length, named_count, list_index, cursor;
    uint64_t lifetime;
    List *list_address;
    ScriptVariant *vars_address;
    Node *current_address;
    s_value_image indexed[IMAGE_LIMIT], named[IMAGE_LIMIT];
    char *names[IMAGE_LIMIT];
    Node *nodes[IMAGE_LIMIT];
    ScriptVariant *values[IMAGE_LIMIT];
} s_varlist_image;

static void take_var_image(s_varlist_image *image, const Varlist *list)
{
    Node *node;
    int index;
    memset(image, 0, sizeof(*image));
    image->magic = list->magic; image->lifetime = list->checkpoint_lifetime;
    image->list_address = list->list; image->vars_address = list->vars;
    image->length = list->vars->lVal; image->named_count = list->list->size;
    image->list_index = list->list->index; image->current_address = list->list->current;
    image->cursor = -1;
    CHECK(image->length >= 0 && image->length < IMAGE_LIMIT);
    CHECK(image->named_count >= 0 && image->named_count < IMAGE_LIMIT);
    for(index = 0; index < image->length; ++index) value_image(&image->indexed[index], list->vars + index + 1);
    for(index = 0, node = list->list->first; node; node = node->next, ++index)
    {
        CHECK(index < image->named_count && node->name && node->value);
        image->names[index] = copy_text(node->name, strlen(node->name));
        image->nodes[index] = node; image->values[index] = node->value;
        value_image(&image->named[index], node->value);
        if(node == list->list->current) image->cursor = index;
    }
    CHECK(index == image->named_count);
}

static void compare_var_image(const s_varlist_image *image, const Varlist *list, int identity)
{
    Node *node;
    int index, cursor = -1;
    CHECK(image->magic == list->magic && image->lifetime == list->checkpoint_lifetime);
    CHECK(list->vars->vt == VT_INTEGER && image->length == list->vars->lVal);
    CHECK(image->named_count == list->list->size && image->list_index == list->list->index);
    if(identity) CHECK(image->list_address == list->list && image->vars_address == list->vars && image->current_address == list->list->current);
    for(index = 0; index < image->length; ++index)
    {
        check_slot = index;
        value_compare(&image->indexed[index], list->vars + index + 1, identity);
    }
    for(index = 0, node = list->list->first; node; node = node->next, ++index)
    {
        check_slot = index;
        CHECK(index < image->named_count);
        CHECK(strcmp(image->names[index], node->name) == 0);
        if(identity) CHECK(image->nodes[index] == node && image->values[index] == node->value);
        value_compare(&image->named[index], node->value, identity);
        if(node == list->list->current) cursor = index;
    }
    CHECK(index == image->named_count && cursor == image->cursor);
    check_slot = -1;
}

static void release_var_image(s_varlist_image *image)
{
    int index;
    for(index = 0; index < image->length; ++index) free(image->indexed[index].text);
    for(index = 0; index < image->named_count; ++index)
    {
        free(image->named[index].text); free(image->names[index]);
    }
    memset(image, 0, sizeof(*image));
}

static void setup_input(void)
{
    int index, key;
    CHECK(SDL_Init(SDL_INIT_EVENTS | SDL_INIT_JOYSTICK) == 0);
    control_init(0);
    memset(&hold_command, 0, sizeof(hold_command));
    hold_command.steps = 2;
    hold_command.input[0].hold_trigger = FLAG_ATTACK;
    hold_command.input[0].hold_time = 1;
    hold_command.input[1].hold_trigger = FLAG_ATTACK;
    hold_command.input[1].hold_time = 3;
    global_config.command_time = 100;
    global_config.game_speed = 100;
    timeleft = 900;
    credits = 10;
    groupmin = 1; groupmax = 4;
    advancex = 12.5f; advancey = 4.25f;
    bgtravelled = 3.5f; vbgtravelled = 1.25f;
    fixture_level.settime = 90;
    fixture_level.counter_speed = 10;
    fixture_level.width = 1000;
    fixture_level.scrollspeed = 1.0f;
    fixture_level.cameraxoffset = 7;
    fixture_level.camerazoffset = 9;
    fixture_level.pos = 12;
    fixture_sets[0].maxplayers = MAX_PLAYERS;
    fixture_sets[1].maxplayers = MAX_PLAYERS;
    _time = fixture_time;
    level = &fixture_level;
    ent_list_size = ent_max = ent_count = MAX_PLAYERS + 1;
    fixture_animation.numframes = 4;
    fixture_animation.move = fixture_move_table;
    fixture_animation.delay = fixture_delays;
    fixture_animation.loop.mode = 1;
    fixture_animation.flipframe = 2;
    fixture_animation.quakeframe.framestart = -100;
    fixture_animation.sub_entity_unsummon = -1;
    for(index = 0; index < 4; ++index)
    {
        fixture_move_table[index] = &fixture_moves[index];
        fixture_moves[index].axis.x = index + 1;
        fixture_moves[index].axis.z = 1;
    }
    CHECK(entity_pool_reserve(MAX_PLAYERS + 1));
    for(key = 0; key < JOY_MAX_INPUTS; ++key) default_control.settings[key] = CONTROL_NONE;
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        entity *object = &fixture_entities[index];
        object->exists = 1;
        object->pool_id = (uint64_t)index;
        object->unique_id = (UINT64_C(1) << 40) + (uint64_t)index;
        object->playerindex = index;
        object->direction = DIRECTION_RIGHT;
        object->command_time = _time + 100;
        object->stalltime = _time - 100;
        object->position.x = 20.0f + index;
        object->energy_state.health_current = 100 + index;
        object->modeldata.health = 100 + index;
        object->animation = &fixture_animation;
        object->modeldata.animation = fixture_animation_table;
        object->modeldata.edelay.range.max = -1;
        object->animating = ANIMATING_FORWARD;
        object->nextanim = fixture_time + 1;
        fixture_population[index] = object;
        object->modeldata.special = &hold_command;
        object->modeldata.specials_loaded = 1;
        CHECK(entity_pool_set(index, object));
        CHECK(entity_pool_begin_lifetime(index, object, object->unique_id));
        player[index].ent = object;
        player[index].native_input_entity = object;
        player[index].score = 300 + index;
        player[index].lives = 5 + index;
        player[index].credits = 2 + index;
        snprintf(player[index].name, sizeof(player[index].name), "player-%d", index);
        player[index].spawnhealth = 100 + index;
        player[index].spawnmp = 50 + index;
        player_input_init(&player[index].input, index);
        CHECK(player_input_set_processing(&player[index].input, INPUT_PROCESS_ALL));
        control_set_player_input(index, &player[index].input);
        playercontrolpointers[index] = &controls[index];
        for(key = 0; key < JOY_MAX_INPUTS; ++key) controls[index].settings[key] = CONTROL_NONE;
        control_setkey(&controls[index], FLAG_ATTACK, SDL_SCANCODE_A);
        control_setkey(&controls[index], FLAG_JUMP, SDL_SCANCODE_B);
        control_setkey(&controls[index], FLAG_ATTACK2, SDL_SCANCODE_C);
        control_setkey(&controls[index], FLAG_MOVERIGHT, SDL_SCANCODE_RIGHT);
    }
    fixture_reference_entity.pool_id = MAX_PLAYERS;
    fixture_reference_entity.unique_id = UINT64_C(0x123456789abc);
    fixture_reference_entity.exists = 1;
    fixture_reference_entity.playerindex = -1;
    fixture_population[MAX_PLAYERS] = &fixture_reference_entity;
    fixture_entities[1].binding.target = &fixture_entities[0];
    fixture_entities[1].binding.config = BIND_CONFIG_AXIS_X_TARGET |
        BIND_CONFIG_AXIS_Y_TARGET | BIND_CONFIG_AXIS_Z_TARGET;
    fixture_entities[1].binding.direction_adjust = DIRECTION_ADJUST_SAME;
    fixture_entities[1].binding.offset.x = 4;
    fixture_entities[2].takeaction = common_drop;
    CHECK(entity_pool_set(MAX_PLAYERS, &fixture_reference_entity));
    CHECK(entity_pool_begin_lifetime(MAX_PLAYERS, &fixture_reference_entity,
        fixture_reference_entity.unique_id));
    control_set_input_callbacks(player_input_early_callback, player_input_event_callback, NULL);
    CHECK(control_input_set_owner(INPUT_DEVICE_KEYBOARD, 0));
    CHECK(control_input_set_owner(INPUT_DEVICE_MOUSE, 0));
    CHECK(control_reset_live_input_context(playercontrolpointers, MAX_PLAYERS, _time, 0));
}

static void cleanup_input(void)
{
    int index;
    control_set_input_callbacks(NULL, NULL, NULL);
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        control_set_player_input(index, NULL);
        player_input_free(&player[index].input);
    }
    control_exit();
    entity_pool_reset();
    SDL_Quit();
}

static void queue_each(int value)
{
    int index;
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        s_player_input_event event = {0};
        event.type = INPUT_EVENT_TEXT_INPUT;
        event.ticks = (UINT64_C(1) << 35) + value;
        event.value = value + index;
        strcpy(event.text, "retained input");
        CHECK(player_input_enqueue(&player[index].input, &event));
    }
}

static void frame_init(s_input_frame *frame, const s_input_device_state *baseline)
{
    input_frame_init(frame);
    frame->devices = *baseline;
    frame->devices.focused = frame->devices.controllers_enabled = 1;
    frame->devices.focus_regained = 0;
    frame->devices.ticks = (UINT64_C(1) << 35) + 100;
}
static void frame_key(s_input_frame *frame, int code, int down)
{
    s_input_observation observation = {0};
    s_player_input_event *event = &observation.data.event;
    size_t origin;
    observation.type = INPUT_OBSERVATION_EVENT;
    observation.focused = 1;
    observation.ticks = ++frame->devices.ticks;
    event->type = down ? INPUT_EVENT_KEY_PRESS : INPUT_EVENT_KEY_RELEASE;
    event->device = INPUT_DEVICE_KEYBOARD;
    event->code = code;
    event->keycode = code + 1000;
    frame->devices.keyboard[code] = down != 0;
    CHECK(input_frame_append_observation(frame, &observation, &origin));
    CHECK(input_frame_append_linked(frame, 0, &frame->observations[origin].data.event, origin));
}
static void frame_end(s_input_frame *frame)
{
    s_input_observation observation = {0};
    observation.type = INPUT_OBSERVATION_SNAPSHOT;
    observation.focused = 1;
    observation.ticks = ++frame->devices.ticks;
    observation.data.snapshot = frame->devices;
    CHECK(input_frame_append_observation(frame, &observation, NULL));
}
static void apply_frame(const s_input_frame *frame, uint64_t time, uint64_t id)
{
    s_input_tick_view view = {0};
    _time = time;
    view.frame = frame;
    view.world_time = time;
    view.tick_id = id;
    view.context_id = input_tick_timeline.context_id;
    CHECK(control_apply_input_tick(playercontrolpointers, MAX_PLAYERS, &view));
    inputrefresh_native(A_REC_STOP, 1);
}

static void prime_native(void)
{
    s_input_frame frame;
    int index, entry;
    /* Retire the controlled-context reset before seeding an already-running
     * native history. The first admission otherwise intentionally cancels it. */
    inputrefresh_native(A_REC_STOP, 1);
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        /* Fill through a wrap so restore must preserve physical ring slots
         * and the cursor, not merely the recent events in display order. */
        for(entry = 0; entry < MAX_SPECIAL_INPUTS + 5; ++entry)
        {
            s_command_input_event event = {0};
            event.press = FLAG_ATTACK6;
            event.time = fixture_time - 1;
            event.ticks = (UINT64_C(1) << 34) + entry;
            command_input_history_push(&player[index], &event);
        }
        player[index].prevkeys = UINT64_C(1) << 63;
        player[index].disablekeys = UINT64_C(1) << 62;
        player[index].command_input_hold_start_time[63] = fixture_time - 20;
        player[index].command_input_hold_start_valid = UINT64_C(1) << 63;
        player[index].command_input_hold_trigger_time[63] = fixture_time - 10;
        player[index].command_input_hold_trigger_valid = UINT64_C(1) << 63;
    }
    frame_init(&frame, &input_safe_devices);
    frame_key(&frame, SDL_SCANCODE_A, 1);
    frame_key(&frame, SDL_SCANCODE_B, 1);
    frame_key(&frame, SDL_SCANCODE_B, 0);
    frame_key(&frame, SDL_SCANCODE_C, 1);
    frame_key(&frame, SDL_SCANCODE_C, 0);
    frame_key(&frame, SDL_SCANCODE_RIGHT, 1);
    frame_end(&frame);
    inputall_consumption = FLAG_ATTACK2;
    apply_frame(&frame, fixture_time, UINT64_C(1) << 40);
    CHECK(player[0].native_input_pending.press & FLAG_JUMP);
    CHECK(!(player[0].native_input_pending.press & FLAG_ATTACK2));
    CHECK(!(player[0].playkeys & FLAG_ATTACK2));
    CHECK(player[0].native_input_pending.release & FLAG_JUMP);
    CHECK(player[0].command_input_count == MAX_SPECIAL_INPUTS);
    CHECK(player[0].command_input_index == 6);
    player_native_input_charge_start(&player[0], player[0].ent);
    CHECK(player[0].native_input_pending.charge_eligible & FLAG_ATTACK);
    input_frame_free(&frame);
    _time = fixture_time + 1;
}

static void compare_frame(const s_input_frame *left, const s_input_frame *right)
{
    CHECK(memcmp(&left->devices, &right->devices, sizeof(left->devices)) == 0);
    CHECK(left->event_count == right->event_count);
    CHECK(left->observation_count == right->observation_count);
    if(left->event_count)
        CHECK(memcmp(left->events, right->events, left->event_count * sizeof(*left->events)) == 0);
    if(left->observation_count)
        CHECK(memcmp(left->observations, right->observations,
            left->observation_count * sizeof(*left->observations)) == 0);
}

enum { FORWARD_PACKET_COUNT = 3, FORWARD_FENCE_LIMIT = 16 };
typedef struct s_forward_image
{
    s_input_timeline timeline;
    s_input_frame packets[FORWARD_PACKET_COUNT], legacy, live;
    s_input_tick_fence fences[FORWARD_PACKET_COUNT][FORWARD_FENCE_LIMIT];
    s_input_device_state observed;
    s_input_source_status source;
    s_input_tick_view assigned;
    unsigned char shortcuts[PLAYER_INPUT_KEY_COUNT];
    uint64_t controllers[JOY_LIST_TOTAL], lifecycle, context_time;
    int observed_valid, focused, regained, tick_enabled, tick_applied;
    int assigned_active, controlled, fresh, collecting_failed, releasing;
} s_forward_image;

static const s_input_tick_packet *forward_packet(int index)
{
    if(index == 0) return &input_tick_timeline.pending;
    if(index == 1) return &input_tick_timeline.future;
    return &input_tick_timeline.active;
}

static void forward_capture(s_forward_image *image)
{
    int index;
    memset(image, 0, sizeof(*image));
    image->timeline = input_tick_timeline;
    for(index = 0; index < FORWARD_PACKET_COUNT; ++index)
    {
        const s_input_tick_packet *packet = forward_packet(index);
        CHECK(packet->fence_count <= FORWARD_FENCE_LIMIT);
        CHECK(input_frame_copy(&image->packets[index], &packet->frame));
        if(packet->fence_count) memcpy(image->fences[index], packet->fences,
            packet->fence_count * sizeof(*packet->fences));
    }
    CHECK(input_frame_copy(&image->legacy, &input_legacy_pending));
    CHECK(input_frame_copy(&image->live, &input_live_frame));
    image->observed = input_observed_devices;
    control_get_input_source_status(&image->source);
    image->assigned = input_assigned_view;
    memcpy(image->shortcuts, input_host_shortcut_keys, sizeof(image->shortcuts));
    memcpy(image->controllers, input_controller_physical, sizeof(image->controllers));
    image->lifecycle = input_checkpoint_lifecycle;
    image->context_time = input_context_world_time;
    image->observed_valid = input_have_observed_devices;
    image->focused = input_window_focused;
    image->regained = input_focus_regained;
    image->tick_enabled = input_tick_enabled;
    image->tick_applied = input_tick_applied;
    image->assigned_active = input_assigned_active;
    image->controlled = input_controlled_context;
    image->fresh = input_context_fresh;
    image->collecting_failed = input_collection_failed;
    image->releasing = input_release_pending;
}

static void forward_matches(const s_forward_image *image)
{
    s_input_source_status source;
    int index;
    CHECK(memcmp(&image->timeline, &input_tick_timeline, sizeof(image->timeline)) == 0);
    for(index = 0; index < FORWARD_PACKET_COUNT; ++index)
    {
        const s_input_tick_packet *packet = forward_packet(index);
        compare_frame(&image->packets[index], &packet->frame);
        if(packet->fence_count) CHECK(memcmp(image->fences[index], packet->fences,
            packet->fence_count * sizeof(*packet->fences)) == 0);
    }
    compare_frame(&image->legacy, &input_legacy_pending);
    compare_frame(&image->live, &input_live_frame);
    CHECK(memcmp(&image->observed, &input_observed_devices, sizeof(image->observed)) == 0);
    control_get_input_source_status(&source);
    CHECK(memcmp(&image->source, &source, sizeof(source)) == 0);
    CHECK(memcmp(&image->assigned, &input_assigned_view, sizeof(image->assigned)) == 0);
    CHECK(memcmp(image->shortcuts, input_host_shortcut_keys, sizeof(image->shortcuts)) == 0);
    CHECK(memcmp(image->controllers, input_controller_physical, sizeof(image->controllers)) == 0);
    CHECK(image->lifecycle == input_checkpoint_lifecycle);
    CHECK(image->context_time == input_context_world_time);
    CHECK(image->observed_valid == input_have_observed_devices);
    CHECK(image->focused == input_window_focused && image->regained == input_focus_regained);
    CHECK(image->tick_enabled == input_tick_enabled && image->tick_applied == input_tick_applied);
    CHECK(image->assigned_active == input_assigned_active);
    CHECK(image->controlled == input_controlled_context && image->fresh == input_context_fresh);
    CHECK(image->collecting_failed == input_collection_failed && image->releasing == input_release_pending);
}

static void forward_free(s_forward_image *image)
{
    int index;
    for(index = 0; index < FORWARD_PACKET_COUNT; ++index) input_frame_free(&image->packets[index]);
    input_frame_free(&image->legacy);
    input_frame_free(&image->live);
}

static void push_live_key(SDL_Scancode code)
{
    SDL_Event event = {0};
    event.type = SDL_KEYDOWN;
    event.key.keysym.scancode = code;
    keyboard[code] = 1;
    CHECK(SDL_PushEvent(&event) == 1);
}

static void seed_forward_input(void)
{
    SDL_Event event = {0};
    CHECK(control_input_set_text(0, 1));
    push_live_key(SDL_SCANCODE_P);
    event.type = SDL_TEXTINPUT;
    strcpy(event.text.text, "forward text");
    CHECK(SDL_PushEvent(&event) == 1);
    CHECK(control_capture_tick_input(playercontrolpointers, MAX_PLAYERS));
    push_live_key(SDL_SCANCODE_Q);
    memset(&event, 0, sizeof(event));
    event.type = SDL_MOUSEMOTION;
    event.motion.x = 123; event.motion.y = 45;
    event.motion.xrel = 7; event.motion.yrel = -3;
    CHECK(SDL_PushEvent(&event) == 1);
    control_update(playercontrolpointers, MAX_PLAYERS);
    CHECK(input_timeline_cancel_native(&input_tick_timeline, 2, INPUT_NATIVE_SOURCE_KEYBOARD));
    CHECK(input_tick_timeline.pending.frame.event_count > 0);
    CHECK(input_tick_timeline.future.frame.event_count > 0);
    CHECK(input_tick_timeline.pending.fence_count > 0);
    CHECK(input_tick_timeline.future.fence_count > 0);
}

/* Retain the starting boundary as a continuation oracle. Production native
 * owners perform every restoration, including the clock and player values. */
typedef struct s_fixture_world
{
    uint64_t time, score[MAX_PLAYERS], lives[MAX_PLAYERS];
} s_fixture_world;

typedef struct s_state_image
{
    s_fixture_image input;
    s_varlist_image variables[MANIFEST_COUNT + AUTOMATIC_EXTRA_COUNT];
    s_vm_image interpreters[2];
    uint64_t random[3];
    uint64_t variable_epoch;
    size_t variable_count;
} s_state_image;

static s_fixture_world saved_world;
static s_forward_image saved_forward;
static s_input_frame suffix[SUFFIX_COUNT], original_suffix[SUFFIX_COUNT];
static s_simulation_checkpoint *checkpoint;

/*
 * Damon V. Caskey
 * 2026-12-02
 * Reuse the same continuation and failure oracle for both enrollment modes.
 * The extra owners never appear in the explicit manifest: their inclusion
 * must come from production Varlist registration, including the heap array
 * and the separately copied script context which shares an interpreter.
 */
static int fixture_variable_count(void)
{
    return MANIFEST_COUNT + (automatic_variables ? AUTOMATIC_EXTRA_COUNT : 0);
}

static Varlist *fixture_variable_owner(int index)
{
    CHECK(index >= 0 && index < fixture_variable_count());
    return index < MANIFEST_COUNT ? manifest[index] : automatic_owners[index - MANIFEST_COUNT];
}

static e_simulation_checkpoint_result capture_fixture(s_simulation_checkpoint **owner)
{
    return automatic_variables ? simulation_checkpoint_capture_all(owner)
        : simulation_checkpoint_capture(owner, manifest, MANIFEST_COUNT);
}

static e_simulation_checkpoint_result restore_fixture(const s_simulation_checkpoint *owner)
{
    return automatic_variables ? simulation_checkpoint_restore_all(owner)
        : simulation_checkpoint_restore(owner, manifest, MANIFEST_COUNT);
}

static void world_capture(s_fixture_world *image)
{
    int index;
    memset(image, 0, sizeof(*image)); image->time = _time;
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        image->score[index] = player[index].score;
        image->lives[index] = player[index].lives;
    }
}


static void take_state_image(s_state_image *image, int identity)
{
    int index;
    memset(image, 0, sizeof(*image)); image_capture(&image->input, !identity);
    for(index = 0; index < fixture_variable_count(); ++index)
        take_var_image(&image->variables[index], fixture_variable_owner(index));
    if(automatic_variables)
    {
        image->variable_epoch = Varlist_Checkpoint_RegistryEpoch();
        image->variable_count = Varlist_Checkpoint_RegistryCount();
    }
    take_vm_image(&image->interpreters[0], input_script.pinterpreter);
    take_vm_image(&image->interpreters[1], event_script.pinterpreter);
    CHECK(random_node_get_state(RANDOM_NODE_GAMEPLAY, &image->random[0]));
    CHECK(random_node_get_state(RANDOM_NODE_AUDIO, &image->random[1]));
    CHECK(random_node_get_state(fixture_rng, &image->random[2]));
}

static void compare_state_image(const s_state_image *image, int identity)
{
    int index;
    uint64_t state;
    check_component = "native/applied input"; check_owner = -1;
    image_matches(&image->input, !identity);
    check_component = "Varlist";
    for(index = 0; index < fixture_variable_count(); ++index)
    {
        check_owner = index;
        compare_var_image(&image->variables[index], fixture_variable_owner(index), identity);
    }
    if(automatic_variables)
    {
        CHECK(image->variable_epoch == Varlist_Checkpoint_RegistryEpoch());
        CHECK(image->variable_count == Varlist_Checkpoint_RegistryCount());
    }
    check_component = "interpreter"; check_owner = 0;
    compare_vm_image(&image->interpreters[0], identity);
    check_owner = 1;
    compare_vm_image(&image->interpreters[1], identity);
    check_component = "RNG"; check_owner = -1;
    CHECK(random_node_get_state(RANDOM_NODE_GAMEPLAY, &state) && state == image->random[0]);
    CHECK(random_node_get_state(RANDOM_NODE_AUDIO, &state) && state == image->random[1]);
    CHECK(random_node_get_state(fixture_rng, &state) && state == image->random[2]);
    check_component = "fixture";
}

static void release_state_image(s_state_image *image)
{
    int index;
    for(index = 0; index < fixture_variable_count(); ++index) release_var_image(&image->variables[index]);
    for(index = 0; index < 2; ++index) release_vm_image(&image->interpreters[index]);
    memset(image, 0, sizeof(*image));
}

static HRESULT fixture_signal_value(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    (void)arguments; CHECK(count == 0);
    ScriptVariant_Clear(*result); (*result)->vt = VT_UINTEGER64;
    (*result)->ullVal = fixture_signal; return S_OK;
}

static HRESULT fixture_gate(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    int gate = !!(player[0].playkeys & FLAG_ATTACK);
    (void)arguments; CHECK(count == 0); gate_outcomes |= 1u << gate;
    ScriptVariant_Clear(*result); (*result)->vt = VT_INTEGER;
    (*result)->lVal = gate; return S_OK;
}

static HRESULT fixture_draw(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    (void)arguments; CHECK(count == 0 && draw_count < EVENT_LIMIT);
    CHECK(random_node_next(RANDOM_NODE_GAMEPLAY, &draw_trace[draw_count++]));
    ScriptVariant_Clear(*result); (*result)->vt = VT_INTEGER;
    (*result)->lVal = 1; return S_OK;
}

static HRESULT fixture_null(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    (void)arguments; CHECK(count == 0);
    ScriptVariant_Clear(*result); (*result)->vt = VT_PTR;
    (*result)->ptrVal = NULL; return S_OK;
}

static HRESULT fixture_entity_value(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    (void)arguments; CHECK(count == 0);
    return ScriptVariant_SetEntity(*result, &fixture_reference_entity);
}

static HRESULT fixture_probe(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    (void)arguments; CHECK(count == 0);
    if(active_checkpoint)
    {
        s_simulation_checkpoint *owner = active_checkpoint;
        CHECK(capture_fixture(&active_checkpoint)
            == SIMULATION_CHECKPOINT_INPUT_REJECTED);
        CHECK(active_checkpoint == owner);
        CHECK(restore_fixture(active_checkpoint)
            == SIMULATION_CHECKPOINT_INPUT_REJECTED);
        ++active_probes;
    }
    ScriptVariant_Clear(*result); return S_OK;
}

void execute_input_scripts(int index)
{
    unsigned before = draw_count;
    ++inputall_calls;
    if(index != 0) return;
    if(callbacks_enabled)
    {
        fixture_signal = player[index].playkeys;
        CHECK(Script_Execute(&input_script));
        /* Each reached branch pair calls draw exactly once; both constant
         * short circuits skip it. This catches hidden RNG consumption. */
        CHECK(draw_count == before + 1);
    }
    player[index].playkeys &= ~inputall_consumption;
}

void execute_keyscripts(void)
{
    unsigned before = draw_count;
    ++keyscript_calls;
    CHECK(control_input_execution_mode() == INPUT_EXECUTION_REPEAT);
    if(callbacks_enabled)
    {
        fixture_signal = player[0].playkeys;
        CHECK(Script_Execute(&input_alias));
        CHECK(draw_count == before + 1);
    }
    player[0].playkeys &= ~keyscript_consumption;
}

static void player_input_early_callback(s_player_input *input,
    s_player_input_event *event, void *context)
{
    (void)context; ++callbacks;
    CHECK(player_input_event_is_current(input, event));
}

static void player_input_event_callback(s_player_input *input,
    s_player_input_event *event, void *context)
{
    (void)input; (void)context; ++callbacks;
    CHECK(delivered_count < EVENT_LIMIT); delivered[delivered_count++] = *event;
    if(callbacks_enabled && (event->type == INPUT_EVENT_KEY_PRESS || event->type == INPUT_EVENT_KEY_RELEASE))
    {
        fixture_signal = (uint64_t)event->code * 2 + (event->type == INPUT_EVENT_KEY_PRESS);
        CHECK(Script_Execute(&event_script));
    }
}

static void update_internal(int ingame, int usevwait)
{
    (void)ingame; (void)usevwait; ++update_calls;
    CHECK(native_input_update_depth);
    CHECK(restore_fixture(checkpoint)
        == SIMULATION_CHECKPOINT_INPUT_REJECTED);
}

static const char input_source[] =
    "void main() { void retained; void text; void gate; void left; void right; void p; void q; void graph; "
    "if(isempty(retained)) { retained = 0; text = \"input\"; } "
    "if(isempty(graph)) graph = getglobalvar(\"graph\"); "
    "if(!isempty(graph)) { setlocalvar(\"graph_alias\", graph); set(graph, \"tick\", get(graph, \"tick\") + 1); } "
    "retained++; text = text + \"i\"; gate = fixture_gate(); "
    "left = gate && fixture_draw(); right = gate || fixture_draw(); "
    "0 && fixture_draw(); 1 || fixture_draw(); p = fixture_null(); q = fixture_entity(); "
    "setlocalvar(\"count\", getlocalvar(\"count\") + 1); "
    "setglobalvar(\"total\", getglobalvar(\"total\") + 1); "
    "observe(1, fixture_signal(), retained, text, getlocalvar(\"count\"), "
    "random_node_next(getglobalvar(\"rng\")), gate, left, right, "
    "q, -9223372036854775808L, p, graph); probe(); }";

static const char event_source[] =
    "void main() { void events; void text; if(isempty(events)) { events = 0; text = \"event\"; } "
    "events++; text = text + \"e\"; "
    "setlocalvar(\"count\", getlocalvar(\"count\") + 1); "
    "setglobalvar(\"trace\", getglobalvar(\"trace\") + \"e\"); "
    "observe(2, fixture_signal(), events, text, getlocalvar(\"count\"), "
    "random_node_next(getglobalvar(\"audio_rng\")), 18446744073709551615U, -0.0); probe(); }";

static void seed_variables(Varlist *list, int count)
{
    ScriptVariant value = integer_value(count);
    CHECK(Varlist_SetByName(list, "count", &value));
    value.vt = VT_INTEGER64; value.llVal = INT64_MIN;
    CHECK(Varlist_SetByIndex(list, 0, &value));
    value.vt = VT_UINTEGER64; value.ullVal = UINT64_MAX;
    CHECK(Varlist_SetByIndex(list, 1, &value));
    value.vt = VT_DECIMAL; value.dblVal = -0.0;
    CHECK(Varlist_SetByIndex(list, 2, &value));
    value.vt = VT_PTR; value.ptrVal = NULL;
    CHECK(Varlist_SetByIndex(list, 3, &value));
    value.vt = VT_EMPTY;
    CHECK(Varlist_SetByIndex(list, 4, &value));
    CHECK(ScriptVariant_TrySetString(&value, "retained variable", 17));
    CHECK(Varlist_SetByIndex(list, 5, &value));
    ScriptVariant_Clear(&value);
}

static void setup_automatic_variables(void)
{
    ScriptVariant size = integer_value(8), result, parent = {0}, child = {0};
    ScriptVariant *arguments[] = {&size}, *returned = &result;
    size_t index;
    ScriptVariant_Init(&result);
    Varlist_Init(&automatic_entity_variables, 8);
    fixture_entities[1].varlist = &automatic_entity_variables;
    automatic_owners[0] = &automatic_entity_variables;
    CHECK(openbor_array(arguments, &returned, 1) == S_OK);
    CHECK(returned == &result && ScriptVariant_IsVarlistReference(&result));
    automatic_owners[1] = result.ptrVal;
    CHECK(ScriptVariant_GetVarlist(&result) == automatic_owners[1]);
    ScriptVariant_Copy(&parent, &result);
    CHECK(openbor_array(arguments, &returned, 1) == S_OK);
    CHECK(returned == &result && ScriptVariant_IsVarlistReference(&result));
    automatic_owners[3] = result.ptrVal;
    ScriptVariant_Copy(&child, &result);
    ScriptVariant_Clear(&result);
    Script_Init(&automatic_alias, NULL, NULL, 1);
    Script_Copy(&automatic_alias, &input_script, 0);
    automatic_owners[2] = automatic_alias.varlist;
    CHECK(automatic_alias.pinterpreter == input_script.pinterpreter);
    CHECK(!automatic_alias.interpreterowner);
    for(index = 0; index < AUTOMATIC_EXTRA_COUNT; ++index)
        seed_variables(automatic_owners[index], 2000 + (int)index * 1000);

    /* Real script-visible handles form nested, shared and cyclic graphs.
     * Container edges borrow identity; their values never own the target. */
    CHECK(Varlist_SetByName(&global_var_list, "graph", &parent));
    CHECK(Varlist_SetByName(&global_var_list, "graph_alias", &parent));
    CHECK(Varlist_SetByName(&global_var_list, "graph_child", &child));
    CHECK(Varlist_SetByName(automatic_owners[0], "graph", &parent));
    CHECK(Varlist_SetByName(automatic_owners[2], "graph", &child));
    CHECK(Varlist_SetByName(automatic_owners[1], "self", &parent));
    CHECK(Varlist_SetByName(automatic_owners[1], "child", &child));
    CHECK(Varlist_SetByName(automatic_owners[1], "shared", &child));
    CHECK(Varlist_SetByName(automatic_owners[3], "parent", &parent));
    CHECK(Varlist_SetByName(automatic_owners[3], "self", &child));
    result = integer_value(0);
    CHECK(Varlist_SetByName(automatic_owners[1], "tick", &result));
    ScriptVariant_Clear(&parent); ScriptVariant_Clear(&child);
    CHECK(Varlist_Checkpoint_RegistryCount() == MANIFEST_COUNT + AUTOMATIC_EXTRA_COUNT);
}

static void advance_automatic_variables(int step)
{
    int index;
    unsigned before = draw_count;
    CHECK(Script_Execute(&automatic_alias));
    CHECK(draw_count == before + 1);
    for(index = 0; index < AUTOMATIC_EXTRA_COUNT; ++index)
    {
        if(index == 2) continue; /* Executed locals use the compiled script. */
        ScriptVariant *previous = Varlist_GetByName(automatic_owners[index], "count");
        ScriptVariant value;
        CHECK(previous && previous->vt == VT_INTEGER);
        value = integer_value(previous->lVal + step + 1);
        CHECK(Varlist_SetByName(automatic_owners[index], "count", &value));
        CHECK(Varlist_SetByIndex(automatic_owners[index], 6, &value));
        CHECK(ScriptVariant_SetEntity(&value, &fixture_entities[index % MAX_PLAYERS]) == S_OK);
        CHECK(Varlist_SetByIndex(automatic_owners[index], 7, &value));
        CHECK(ScriptVariant_TrySetString(&value, "advanced automatic owner", 24));
        CHECK(Varlist_SetByName(automatic_owners[index], "advanced", &value));
        ScriptVariant_Clear(&value);
    }
    {
        ScriptVariant edge = {0};
        /* Rewrite existing graph edges without creating or retiring owners. */
        CHECK(ScriptVariant_SetVarlist(&edge, automatic_owners[step % 2 ? 1 : 3]) == S_OK);
        CHECK(Varlist_SetByName(automatic_owners[1], "shared", &edge));
        CHECK(Varlist_SetByName(automatic_owners[3], "parent", &edge));
        CHECK(Varlist_SetByName(&global_var_list, "graph_alias", &edge));
        ScriptVariant_Clear(&edge);
    }
}

static void reset_trace(void)
{
    clear_observations(); delivered_count = draw_count = gate_outcomes = 0;
    memset(draw_trace, 0, sizeof(draw_trace)); memset(delivered, 0, sizeof(delivered));
}

static void build_suffix(void)
{
    int step;
    for(step = 0; step < SUFFIX_COUNT; ++step)
    {
        frame_init(&suffix[step], step ? &suffix[step - 1].devices : &input_safe_devices);
        if(step == 1)
        {
            frame_key(&suffix[step], SDL_SCANCODE_B, 1);
            frame_key(&suffix[step], SDL_SCANCODE_B, 0);
            frame_key(&suffix[step], SDL_SCANCODE_C, 1);
            frame_key(&suffix[step], SDL_SCANCODE_C, 0);
        }
        if(step == 2)
        {
            frame_key(&suffix[step], SDL_SCANCODE_A, 0);
            frame_key(&suffix[step], SDL_SCANCODE_RIGHT, 0);
        }
        frame_end(&suffix[step]); input_frame_init(&original_suffix[step]);
        CHECK(input_frame_copy(&original_suffix[step], &suffix[step]));
    }
}

static void setup(void)
{
    ScriptVariant value = integer_value(10);
    List_Init(&theFunctionList); List_Init(&scriptheap);
#include "simulation_checkpoint_registration.inc"
    List_InsertAfter(&theFunctionList, (void *)fixture_observe, "observe");
    List_InsertAfter(&theFunctionList, (void *)fixture_signal_value, "fixture_signal");
    List_InsertAfter(&theFunctionList, (void *)fixture_gate, "fixture_gate");
    List_InsertAfter(&theFunctionList, (void *)fixture_draw, "fixture_draw");
    List_InsertAfter(&theFunctionList, (void *)fixture_null, "fixture_null");
    List_InsertAfter(&theFunctionList, (void *)fixture_entity_value, "fixture_entity");
    List_InsertAfter(&theFunctionList, (void *)fixture_probe, "probe");
    ImportCache_Init(&theFunctionList); Varlist_Init(&global_var_list, 8);
    setup_input();
    CHECK(control_reset_live_input_context(playercontrolpointers, MAX_PLAYERS, _time, 1));
    compile_script(&input_script, input_source);
    Script_Init(&input_alias, NULL, NULL, 1); Script_Copy(&input_alias, &input_script, 0);
    compile_script(&event_script, event_source);
    CHECK(input_script.pinterpreter == input_alias.pinterpreter);
    CHECK(input_script.interpreterowner && !input_alias.interpreterowner);
    manifest[0] = &global_var_list; manifest[1] = input_script.varlist;
    manifest[2] = input_alias.varlist; manifest[3] = event_script.varlist;
    fixture_entities[0].varlist = input_script.varlist;
    fixture_entities[0].scripts = &fixture_entity_scripts;
    fixture_entity_scripts.update_script = &input_script;
    fixture_entity_scripts.think_script = &input_alias;
    seed_variables(manifest[0], 0); seed_variables(manifest[1], 10);
    seed_variables(manifest[2], 100); seed_variables(manifest[3], 1000);
    CHECK(Varlist_SetByName(&global_var_list, "total", &value));
    CHECK(ScriptVariant_SetEntity(&value, &fixture_reference_entity) == S_OK);
    CHECK(Varlist_SetByIndex(manifest[MANIFEST_COUNT - 1], 7, &value));
    CHECK(Varlist_SetByName(manifest[MANIFEST_COUNT - 1], "entity_alias", &value));
    CHECK(ScriptVariant_TrySetString(&value, "root", 4));
    CHECK(Varlist_SetByName(&global_var_list, "trace", &value)); ScriptVariant_Clear(&value);
    fixture_rng = random_node_create(UINT64_C(0x8000000000000009));
    CHECK(fixture_rng != RANDOM_NODE_NONE);
    CHECK(random_node_set_state(RANDOM_NODE_GAMEPLAY, UINT64_C(0x123456789abcdef0)));
    CHECK(random_node_set_state(RANDOM_NODE_AUDIO, UINT64_C(0xfedcba9876543210)));
    value.vt = VT_UINTEGER64; value.ullVal = fixture_rng;
    CHECK(Varlist_SetByName(&global_var_list, "rng", &value));
    value.ullVal = RANDOM_NODE_AUDIO;
    CHECK(Varlist_SetByName(&global_var_list, "audio_rng", &value));
    if(automatic_variables) setup_automatic_variables();
    callbacks_enabled = 1; prime_native(); queue_each(100);
    CHECK(script_observations && draw_count);
    world_capture(&saved_world); build_suffix();
    CHECK(capture_fixture(&checkpoint) == SIMULATION_CHECKPOINT_OK);
    seed_forward_input();
    CHECK(restore_fixture(checkpoint) == SIMULATION_CHECKPOINT_OK);
    forward_capture(&saved_forward); push_live_key(SDL_SCANCODE_Z);
    reset_trace();
}

static void restore_checkpoint(void)
{
    s_host_counts host = host_counts();
    CHECK(restore_fixture(checkpoint) == SIMULATION_CHECKPOINT_OK);
    host_unchanged(host); forward_matches(&saved_forward);
    reset_trace();
}

static void run_tick(int step)
{
    s_input_tick_view view = {0}, original;
    s_host_counts host = host_counts();
    int index;
    check_tick = step;
    view.frame = &suffix[step]; view.world_time = _time;
    view.tick_id = (UINT64_C(1) << 45) + step;
    view.context_id = input_tick_timeline.context_id; original = view;
    CHECK(native_input_repeat_tick(&view));
    CHECK(control_input_execution_mode() == INPUT_EXECUTION_FORWARD);
    CHECK(!control_input_execution_failed());
    CHECK(memcmp(&view, &original, sizeof(view)) == 0);
    host_effects_unchanged(host); forward_matches(&saved_forward);
    compare_frame(&suffix[step], &original_suffix[step]);
    if(step == 0) command_input_history_consume_hold_trigger(&player[0], 0, FLAG_ATTACK);
    if(step == 1) command_input_history_consume_latest_press(&player[0]);
    if(step == 2) CHECK(player_native_input_charge_ready(&player[0], player[0].ent, 1));
    for(index = 0; index < MAX_PLAYERS; ++index) player_native_input_finish(&player[index]);
    /* Advance actual native code from the restored entity image. Services
     * that could spawn, kill, rebind resources or emit host effects assert
     * above if accidentally reached by this fixed-population suffix. */
    {
        s_attack attack = {.attack_force = 1, .attack_type = ATK_NORMAL, .no_kill = 1};
        entity *acting = &fixture_entities[0];
        int64_t previous_health = acting->energy_state.health_current;
        uint64_t expected_frame = acting->animpos;
        if(acting->nextanim <= _time)
            expected_frame = (expected_frame + 1) % (uint64_t)acting->animation->numframes;
        CHECK(self == NULL);
        self = acting;
        acting->update_mark = UPDATE_MARK_NONE;
        acting->movex = acting->movez = 0;
        update_animation();
        check_move(acting);
        checkdamage(acting, &fixture_entities[2], &attack, &default_defense);
        adjust_bind(&fixture_entities[1]);
        self = &fixture_entities[2];
        if(self->takeaction) self->takeaction();
        CHECK(!self->takeaction && self->idling == IDLING_PREPARED);
        self = NULL;
        CHECK(acting->energy_state.health_current == previous_health - 1);
        CHECK(fixture_entities[1].binding.target == acting);
        CHECK(fixture_entities[1].direction == acting->direction);
        CHECK(fixture_entities[1].position.z == acting->position.z);
        CHECK(acting->animpos == expected_frame);
    }
    player[0].score += 3;
    /* These additional native values belong to the same fixed world even
     * though this fixture's continuation invokes only selected native entity
     * routines. Their advanced values must survive any late rejection and
     * return together on successful coordinator restore. */
    ++player[1].lives;
    player[2].credits += 2;
    ++player[3].meta_tag;
    --timeleft;
    ++credits;
    advancex += 0.25f; advancey += 0.5f;
    bgtravelled += 1.5f; vbgtravelled += 0.75f;
    ++native_world_scroll_phase;
    level->pos += 2;
    level->advancetime = _time + 2;
    level->quaketime = _time + 3;
    ++level->cameraxoffset;
    ++level->camerazoffset;
    ++global_config.command_time;
    script_profiler_mask ^= SCRIPT_PROFILER_FLOAT_CARRIER;
    ++neontable[0];
    reached[0] = !reached[0];
    screen_status ^= IN_SCREEN_SHOW_GO_ARROW;
    if(automatic_variables) advance_automatic_variables(step);
    ++_time;
}

static void mutate_all(void)
{
    reset_trace(); run_tick(0); run_tick(1);
    /* Keep every component at its advanced boundary. No clock, player or
     * entity value may rewind until the complete transaction commits. */
}

static void continuation_contract(void)
{
    static s_state_image expected[SUFFIX_COUNT], origin;
    s_observation expected_script[OBSERVATIONS] = {0};
    s_player_input_event expected_events[EVENT_LIMIT];
    uint32_t expected_draws[EVENT_LIMIT], extra;
    unsigned events = 0, scripts = 0, draws = 0;
    unsigned event_prefix[SUFFIX_COUNT], script_prefix[SUFFIX_COUNT], draw_prefix[SUFFIX_COUNT];
    int round, step;
    take_state_image(&origin, 0);
    for(round = 0; round < 4; ++round)
    {
        check_round = round;
        for(step = 0; step < SUFFIX_COUNT; ++step)
        {
            CHECK(_time == saved_world.time + (uint64_t)step);
            run_tick(step);
            CHECK(fixture_entities[0].energy_state.health_current == 99 - step);
            CHECK(fixture_entities[0].animpos == (uint64_t)step + 1);
            CHECK(fixture_entities[0].position.z == (float)step + 1);
            if(!round)
            {
                take_state_image(&expected[step], 0);
                event_prefix[step] = delivered_count;
                script_prefix[step] = script_observations;
                draw_prefix[step] = draw_count;
            }
            else
            {
                unsigned event;
                compare_state_image(&expected[step], 0);
                check_component = "event trace";
                CHECK(delivered_count == event_prefix[step]);
                for(event = 0; event < event_prefix[step]; ++event)
                {
                    check_slot = (int)event;
                    compare_event(&expected_events[event], &delivered[event]);
                }
                check_component = "RNG draw trace"; check_slot = -1;
                CHECK(draw_count == draw_prefix[step]);
                CHECK(memcmp(expected_draws, draw_trace, draw_prefix[step] * sizeof(*draw_trace)) == 0);
                check_component = "script observations";
                compare_observations(expected_script, script_prefix[step]);
                check_component = "fixture";
            }
        }
        CHECK(gate_outcomes == 3 && draw_count == (unsigned)(automatic_variables ? 3 : 2) * SUFFIX_COUNT);
        if(!round)
        {
            events = delivered_count; scripts = script_observations; draws = draw_count;
            memcpy(expected_events, delivered, events * sizeof(*delivered));
            memcpy(expected_draws, draw_trace, draws * sizeof(*draw_trace));
            retain_observations(expected_script);
        }
        restore_checkpoint(); compare_state_image(&origin, 0);
    }
    /* Negative control: an omitted gameplay RNG restore is observable on the
     * first callback, even when the reached logical branches are unchanged. */
    CHECK(random_node_next(RANDOM_NODE_GAMEPLAY, &extra));
    run_tick(0); CHECK(draw_count && draw_trace[0] != expected_draws[0]);
    restore_checkpoint(); compare_state_image(&origin, 0);
    CHECK(SDL_HasEvent(SDL_KEYDOWN));
    release_observations(expected_script, scripts); release_state_image(&origin);
    for(step = 0; step < SUFFIX_COUNT; ++step) release_state_image(&expected[step]);
}

static void capture_failures_contract(void)
{
    static s_state_image origin, changed;
    s_simulation_checkpoint *temporary = NULL, *previous = checkpoint;
    unsigned total, failure, rejected[SIMULATION_CHECKPOINT_WORLD_REJECTED + 1] = {0};
    size_t references, allocations;
    s_host_counts host;
    take_state_image(&origin, 0); mutate_all(); take_state_image(&changed, 1);
    allocation_begin(0);
    CHECK(capture_fixture(&temporary) == SIMULATION_CHECKPOINT_OK);
    total = allocation_end(); simulation_checkpoint_free(&temporary);
    CHECK(total > 10);
    for(failure = 1; failure <= total; ++failure)
    {
        e_simulation_checkpoint_result result;
        references = string_references(); allocations = tracked_count; host = host_counts();
        allocation_begin(failure);
        result = capture_fixture(&checkpoint);
        CHECK(allocation_end() >= failure);
        CHECK(result > SIMULATION_CHECKPOINT_OK && result <= SIMULATION_CHECKPOINT_WORLD_REJECTED);
        ++rejected[result]; ++failure_cases;
        CHECK(checkpoint == previous && tracked_count == allocations);
        CHECK(string_references() == references); compare_state_image(&changed, 1);
        host_unchanged(host); forward_matches(&saved_forward);
    }
    CHECK(rejected[SIMULATION_CHECKPOINT_ALLOCATION_FAILED]);
    CHECK(rejected[SIMULATION_CHECKPOINT_INPUT_REJECTED]);
    CHECK(rejected[SIMULATION_CHECKPOINT_VARIABLES_REJECTED]);
    CHECK(rejected[SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED]);
    CHECK(rejected[SIMULATION_CHECKPOINT_RNG_REJECTED]);
    CHECK(rejected[SIMULATION_CHECKPOINT_ENTITIES_REJECTED]);
    CHECK(rejected[SIMULATION_CHECKPOINT_WORLD_REJECTED]);
    restore_checkpoint(); compare_state_image(&origin, 0);
    /* Replacement succeeds only after all new owners are complete. */
    mutate_all(); release_state_image(&changed); take_state_image(&changed, 0);
    CHECK(capture_fixture(&checkpoint) == SIMULATION_CHECKPOINT_OK);
    CHECK(checkpoint != previous);
    CHECK(Script_Execute(&input_script));
    CHECK(restore_fixture(checkpoint) == SIMULATION_CHECKPOINT_OK);
    compare_state_image(&changed, 0);
    release_state_image(&origin); release_state_image(&changed);
}

static void restore_failures_contract(void)
{
    static s_state_image origin, changed;
    unsigned total, failure, rejected[SIMULATION_CHECKPOINT_WORLD_REJECTED + 1] = {0};
    size_t references;
    s_host_counts host;
    take_state_image(&origin, 0);
    /* Warm optional cache capacity before counting the stable staged paths.
     * Existing component fixtures cover cache-growth failures separately. */
    mutate_all(); restore_checkpoint(); mutate_all();
    allocation_begin(0);
    CHECK(restore_fixture(checkpoint) == SIMULATION_CHECKPOINT_OK);
    total = allocation_end(); CHECK(total > 10);
    mutate_all(); take_state_image(&changed, 1);
    for(failure = 1; failure <= total; ++failure)
    {
        e_simulation_checkpoint_result result;
        references = string_references(); host = host_counts();
        allocation_begin(failure);
        result = restore_fixture(checkpoint);
        CHECK(allocation_end() >= failure);
        CHECK(result > SIMULATION_CHECKPOINT_OK && result <= SIMULATION_CHECKPOINT_WORLD_REJECTED);
        ++rejected[result]; ++failure_cases;
        CHECK(string_references() == references); compare_state_image(&changed, 1);
        host_unchanged(host); forward_matches(&saved_forward);
    }
    CHECK(rejected[SIMULATION_CHECKPOINT_INPUT_REJECTED]);
    CHECK(rejected[SIMULATION_CHECKPOINT_ALLOCATION_FAILED]);
    CHECK(rejected[SIMULATION_CHECKPOINT_VARIABLES_REJECTED]);
    CHECK(rejected[SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED]);
    CHECK(rejected[SIMULATION_CHECKPOINT_ENTITIES_REJECTED]);
    CHECK(rejected[SIMULATION_CHECKPOINT_WORLD_REJECTED]);
    restore_checkpoint(); compare_state_image(&origin, 0);
    release_state_image(&origin); release_state_image(&changed);
}

static void restore_refused(e_simulation_checkpoint_result expected)
{
    static s_state_image image;
    s_host_counts host = host_counts();
    size_t references = string_references();
    take_state_image(&image, 1);
    CHECK(restore_fixture(checkpoint) == expected);
    compare_state_image(&image, 1); CHECK(string_references() == references);
    host_unchanged(host); forward_matches(&saved_forward); release_state_image(&image);
}

static void recapture_refused(e_simulation_checkpoint_result expected)
{
    static s_state_image image;
    s_simulation_checkpoint *previous = checkpoint;
    s_host_counts host = host_counts();
    size_t references = string_references();
    take_state_image(&image, 1);
    CHECK(capture_fixture(&checkpoint) == expected);
    CHECK(checkpoint == previous); compare_state_image(&image, 1);
    CHECK(string_references() == references); host_unchanged(host);
    forward_matches(&saved_forward); release_state_image(&image);
}

static int invalid_repeat_operation(void *context)
{
    if(context)
        CHECK(simulation_checkpoint_capture(NULL, NULL, 1) == SIMULATION_CHECKPOINT_INPUT_REJECTED);
    else
        CHECK(simulation_checkpoint_restore(NULL, NULL, 1) == SIMULATION_CHECKPOINT_INPUT_REJECTED);
    CHECK(control_input_execution_failed()); return 1;
}

static void guards_contract(void)
{
    static s_state_image original;
    Varlist *different[MANIFEST_COUNT], foreign;
    Interpreter transient;
    ScriptVariant saved, *slot = NULL;
    s_simulation_checkpoint *empty = NULL, *previous = checkpoint;
    s_native_input_checkpoint *strict_input = NULL;
    uint64_t transient_rng;
    int index;
    CHECK(simulation_checkpoint_capture(NULL, manifest, MANIFEST_COUNT) == SIMULATION_CHECKPOINT_INVALID_ARGUMENT);
    CHECK(simulation_checkpoint_capture(&empty, NULL, 1) == SIMULATION_CHECKPOINT_INVALID_ARGUMENT);
    CHECK(simulation_checkpoint_capture(&empty, manifest, SIZE_MAX) == SIMULATION_CHECKPOINT_INVALID_ARGUMENT);
    CHECK(simulation_checkpoint_restore(NULL, manifest, MANIFEST_COUNT) == SIMULATION_CHECKPOINT_INVALID_ARGUMENT);
    CHECK(simulation_checkpoint_restore(checkpoint, NULL, 1) == SIMULATION_CHECKPOINT_INVALID_ARGUMENT);
    CHECK(simulation_checkpoint_restore(checkpoint, manifest, MANIFEST_COUNT - 1) == SIMULATION_CHECKPOINT_INVALID_ARGUMENT);
    memcpy(different, manifest, sizeof(different)); different[1] = different[0];
    CHECK(simulation_checkpoint_capture(&empty, different, MANIFEST_COUNT) == SIMULATION_CHECKPOINT_INVALID_ARGUMENT);
    CHECK(simulation_checkpoint_restore(checkpoint, different, MANIFEST_COUNT) == SIMULATION_CHECKPOINT_INVALID_ARGUMENT);
    memcpy(different, manifest, sizeof(different)); different[1] = NULL;
    CHECK(simulation_checkpoint_capture(&empty, different, MANIFEST_COUNT) == SIMULATION_CHECKPOINT_INVALID_ARGUMENT);
    CHECK(simulation_checkpoint_restore(checkpoint, different, MANIFEST_COUNT) == SIMULATION_CHECKPOINT_INVALID_ARGUMENT);
    memcpy(different, manifest, sizeof(different)); different[0] = manifest[1]; different[1] = manifest[0];
    CHECK(simulation_checkpoint_restore(checkpoint, different, MANIFEST_COUNT) == SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    Varlist_Init(&foreign, 0); different[0] = &foreign; different[1] = manifest[1];
    CHECK(simulation_checkpoint_restore(checkpoint, different, MANIFEST_COUNT) == SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    Varlist_Clear(&foreign);
    CHECK(simulation_checkpoint_capture(&empty, NULL, 0) == SIMULATION_CHECKPOINT_OK);
    CHECK(simulation_checkpoint_restore(empty, NULL, 0) == SIMULATION_CHECKPOINT_OK);
    simulation_checkpoint_free(&empty); simulation_checkpoint_free(&empty); simulation_checkpoint_free(NULL);
    CHECK(checkpoint == previous);

    CHECK(native_input_checkpoint_capture(&strict_input));
    mutate_all();
    ++_time;
    CHECK(!native_input_checkpoint_restore(strict_input));
    CHECK(restore_fixture(checkpoint) == SIMULATION_CHECKPOINT_OK);
    CHECK(_time == saved_world.time);
    mutate_all();
    fixture_entities[0].direction = DIRECTION_LEFT;
    ++fixture_entities[0].stalltime;
    CHECK(!native_input_checkpoint_restore(strict_input));
    restore_checkpoint();
    CHECK(fixture_entities[0].direction == DIRECTION_RIGHT);
    CHECK(native_input_checkpoint_restore(strict_input));
    native_input_checkpoint_free(&strict_input);
    mutate_all();
    level = &other_level; restore_refused(SIMULATION_CHECKPOINT_ENTITIES_REJECTED); level = &fixture_level;
    ++current_spawn;
    restore_refused(SIMULATION_CHECKPOINT_WORLD_REJECTED);
    --current_spawn;
    ++current_palette;
    restore_refused(SIMULATION_CHECKPOINT_WORLD_REJECTED);
    --current_palette;
    player[3].meta_data = (s_meta_data *)(uintptr_t)1;
    recapture_refused(SIMULATION_CHECKPOINT_WORLD_REJECTED);
    restore_refused(SIMULATION_CHECKPOINT_WORLD_REJECTED);
    player[3].meta_data = NULL;
    update(1, 0); CHECK(update_calls == 1);
    /* Reject a pointer in the final enrolled Varlist after earlier lists
     * have already prepared their replacements. */
    slot = manifest[MANIFEST_COUNT - 1]->vars + 4; saved = *slot;
    slot->vt = VT_PTR; slot->ptrVal = &foreign;
    recapture_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    restore_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED); *slot = saved;
    /* Instruction-owned native results must participate in the same strict
     * pointer policy, including values that no named variable references. */
    slot = NULL;
    for(index = 0; index < input_script.pinterpreter->theInstructionList.size; ++index)
    {
        Instruction *instruction = input_script.pinterpreter->theInstructionList.solidlist[index];
        if(instruction->functionRef == fixture_null) { slot = instruction->theVal; break; }
    }
    CHECK(slot && slot->vt == VT_PTR && !slot->ptrVal); saved = *slot;
    slot->ptrVal = &foreign;
    recapture_refused(SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED);
    restore_refused(SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED); *slot = saved;
    Interpreter_Checkpoint_EnterExecution();
    recapture_refused(SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED);
    restore_refused(SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED);
    Interpreter_Checkpoint_LeaveExecution();
    active_checkpoint = checkpoint; CHECK(Script_Execute(&input_script)); active_checkpoint = NULL;
    CHECK(active_probes == 1);
    restore_checkpoint();

    /* Invalid calls still latch a repeated scope violation before argument
     * validation. No partially applied caller-supplied tick can be accepted. */
    take_state_image(&original, 1);
    CHECK(!control_input_run_repeat(playercontrolpointers, MAX_PLAYERS, invalid_repeat_operation, NULL));
    CHECK(!control_input_run_repeat(playercontrolpointers, MAX_PLAYERS, invalid_repeat_operation, &foreign));
    compare_state_image(&original, 1); forward_matches(&saved_forward);
    release_state_image(&original);

    /* Late RNG rejection must unwind prepared input, all Varlists and all VM
     * values together, preserving the current state rather than the capture. */
    mutate_all(); transient_rng = random_node_create(123); CHECK(transient_rng != RANDOM_NODE_NONE);
    CHECK(random_node_destroy(transient_rng)); restore_refused(SIMULATION_CHECKPOINT_RNG_REJECTED);
    CHECK(capture_fixture(&checkpoint) == SIMULATION_CHECKPOINT_OK);
    Interpreter_Init(&transient, "transient-checkpoint-owner", &theFunctionList);
    recapture_refused(SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED);
    Interpreter_Clear(&transient);
    restore_refused(SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED);
    CHECK(capture_fixture(&checkpoint) == SIMULATION_CHECKPOINT_OK);
    Varlist_Clear(manifest[MANIFEST_COUNT - 1]); Varlist_Init(manifest[MANIFEST_COUNT - 1], 8);
    seed_variables(manifest[MANIFEST_COUNT - 1], 2000);
    restore_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    for(index = SIMULATION_CHECKPOINT_OK; index <= SIMULATION_CHECKPOINT_WORLD_REJECTED; ++index)
        CHECK(simulation_checkpoint_result_name((e_simulation_checkpoint_result)index)[0]);
    CHECK(strcmp(simulation_checkpoint_result_name((e_simulation_checkpoint_result)999), "unknown checkpoint result") == 0);
}

static int invalid_automatic_repeat_operation(void *context)
{
    if(context)
        CHECK(simulation_checkpoint_capture_all(NULL) == SIMULATION_CHECKPOINT_INPUT_REJECTED);
    else
        CHECK(simulation_checkpoint_restore_all(NULL) == SIMULATION_CHECKPOINT_INPUT_REJECTED);
    CHECK(control_input_execution_failed());
    return 1;
}

static void array_consumers_reject(ScriptVariant *handle,
    ScriptVariant *key, ScriptVariant *value)
{
    static const SCRIPTFUNCTION consumers[] = {
        openbor_size, openbor_get, openbor_set, openbor_delete, openbor_add,
        openbor_reset, openbor_next, openbor_previous, openbor_islast,
        openbor_isfirst, openbor_key, openbor_value
    };
    ScriptVariant result = {0}, *returned, *arguments[] = {handle, key, value};
    size_t index;
    for(index = 0; index < sizeof(consumers) / sizeof(consumers[0]); ++index)
    {
        returned = &result;
        CHECK(consumers[index](arguments, &returned, 3) == E_FAIL);
        CHECK(returned == NULL);
    }
    returned = &result;
    CHECK(openbor_isarray(arguments, &returned, 1) == S_OK);
    CHECK(returned == &result && result.vt == VT_INTEGER && !result.lVal);
    returned = &result;
    CHECK(system_free(arguments, &returned, 1) == E_FAIL && returned == NULL);
    ScriptVariant_Clear(&result);
}

/* Test the production native APIs directly as well as through the compiled
 * continuation. The same allocation is deliberately reused while its heap
 * entry survives, so stale free cannot succeed through address coincidence. */
static void array_native_contract(void)
{
    ScriptVariant parent = {0}, child = {0}, result = {0}, raw = {0}, stale;
    ScriptVariant size = integer_value(2), key = integer_value(0), value = integer_value(123);
    ScriptVariant *arguments[] = {&size, &key, &value}, *returned;
    Varlist *owner;
    s_varlist_image before;
    size_t owners = Varlist_Checkpoint_RegistryCount();
    int heap_count = scriptheap.size;
    uint64_t lifetime;

    returned = &parent;
    CHECK(openbor_array(arguments, &returned, 1) == S_OK && returned == &parent);
    returned = &child;
    CHECK(openbor_array(arguments, &returned, 1) == S_OK && returned == &child);
    CHECK(ScriptVariant_IsVarlistReference(&parent) && ScriptVariant_IsVarlistReference(&child));
    owner = ScriptVariant_GetVarlist(&parent);
    CHECK(owner && owner != ScriptVariant_GetVarlist(&child));
    CHECK(Varlist_Checkpoint_RegistryCount() == owners + 2 && scriptheap.size == heap_count + 2);
    arguments[0] = &parent; arguments[2] = &child; returned = &result;
    CHECK(openbor_set(arguments, &returned, 3) == S_OK && !returned);
    returned = &result;
    CHECK(openbor_get(arguments, &returned, 2) == S_OK && returned == &result);
    CHECK(ScriptVariant_GetVarlist(&result) == ScriptVariant_GetVarlist(&child));
    CHECK(result.varlist_ref.lifetime == child.varlist_ref.lifetime);

    take_var_image(&before, owner);
    returned = &result;
    CHECK(openbor_add(arguments, &returned, 2) == E_FAIL && !returned);
    compare_var_image(&before, owner, 1); release_var_image(&before);
    arguments[2] = &parent; returned = &result;
    CHECK(openbor_add(arguments, &returned, 3) == S_OK && !returned);
    CHECK(ScriptVariant_GetVarlist(Varlist_GetByIndex(owner, 0)) == owner);
    returned = &result;
    CHECK(openbor_delete(arguments, &returned, 2) == S_OK && !returned);
    CHECK(ScriptVariant_GetVarlist(Varlist_GetByIndex(owner, 0)) == ScriptVariant_GetVarlist(&child));
    CHECK(ScriptVariant_TrySetString(&key, "edge", 4));
    arguments[2] = &child; returned = &result;
    CHECK(openbor_set(arguments, &returned, 3) == S_OK && !returned);
    returned = &result;
    CHECK(openbor_reset(arguments, &returned, 1) == S_OK && result.lVal == 1);
    CHECK(openbor_key(arguments, &returned, 1) == S_OK && result.vt == VT_STR);
    CHECK(strcmp(StrCache_Get(result.strVal), "edge") == 0);
    CHECK(openbor_value(arguments, &returned, 1) == S_OK);
    CHECK(ScriptVariant_GetVarlist(&result) == ScriptVariant_GetVarlist(&child));
    CHECK(openbor_size(arguments, &returned, 1) == S_OK && result.lVal == 1);
    CHECK(openbor_isfirst(arguments, &returned, 1) == S_OK && result.lVal == 1);
    CHECK(openbor_islast(arguments, &returned, 1) == S_OK && result.lVal == 1);
    CHECK(openbor_next(arguments, &returned, 1) == S_OK);
    CHECK(openbor_previous(arguments, &returned, 1) == S_OK);
    CHECK(openbor_isarray(arguments, &returned, 1) == S_OK && result.lVal == 1);

    ScriptVariant_ChangeType(&raw, VT_PTR); raw.ptrVal = owner;
    arguments[0] = &raw;
    CHECK(openbor_get(arguments, &returned, 2) == S_OK);
    CHECK(ScriptVariant_GetVarlist(&result) == ScriptVariant_GetVarlist(&child));
    CHECK(raw.reference_kind == SCRIPT_REFERENCE_NONE);
    CHECK(openbor_isarray(arguments, &returned, 1) == S_OK && result.lVal == 1);

    stale = parent; lifetime = owner->checkpoint_lifetime;
    Varlist_Clear(owner); Varlist_Init(owner, 2);
    CHECK(owner->checkpoint_lifetime != lifetime);
    CHECK(Varlist_SetByIndex(owner, 0, &value));
    CHECK(ScriptVariant_SetVarlist(&parent, owner) == S_OK);
    take_var_image(&before, owner);
    array_consumers_reject(&stale, &key, &child);
    compare_var_image(&before, owner, 1);
    CHECK(scriptheap.size == heap_count + 2 && Varlist_Checkpoint_RegistryCount() == owners + 2);
    stale = parent; stale.reference_kind = UINT32_MAX;
    array_consumers_reject(&stale, &key, &child); compare_var_image(&before, owner, 1);
    stale = parent; stale.vt = VT_INTEGER; stale.lVal = 7;
    array_consumers_reject(&stale, &key, &child); compare_var_image(&before, owner, 1);
    ScriptVariant_ChangeType(&raw, VT_PTR); raw.ptrVal = (void *)(uintptr_t)1;
    array_consumers_reject(&raw, &key, &child); compare_var_image(&before, owner, 1);
    release_var_image(&before);

    /* The argument itself may live inside the array being destroyed. */
    CHECK(Varlist_SetByIndex(owner, 1, &parent));
    stale = parent; arguments[0] = Varlist_GetByIndex(owner, 1); returned = &result;
    CHECK(system_free(arguments, &returned, 1) == S_OK && !returned);
    CHECK(scriptheap.size == heap_count + 1 && Varlist_Checkpoint_RegistryCount() == owners + 1);
    array_consumers_reject(&stale, &key, &child);
    ScriptVariant_ChangeType(&raw, VT_PTR); raw.ptrVal = child.ptrVal;
    arguments[0] = &raw; returned = &result;
    CHECK(system_free(arguments, &returned, 1) == S_OK && !returned);
    CHECK(scriptheap.size == heap_count && Varlist_Checkpoint_RegistryCount() == owners);
    ScriptVariant_Clear(&parent); ScriptVariant_Clear(&child); ScriptVariant_Clear(&result);
    ScriptVariant_Clear(&raw); ScriptVariant_Clear(&key);
}

static void automatic_guards_contract(void)
{
    static s_state_image origin;
    s_varlist_image retained;
    Varlist transient, *removed;
    s_simulation_checkpoint *manual = NULL;
    ScriptVariant *slot, saved, edge = {0};
    uint64_t epoch = Varlist_Checkpoint_RegistryEpoch(), lifetime;
    size_t count = Varlist_Checkpoint_RegistryCount();
    int index;

    CHECK(automatic_variables && epoch && count == MANIFEST_COUNT + AUTOMATIC_EXTRA_COUNT);
    take_state_image(&origin, 1);
    CHECK(simulation_checkpoint_capture_all(NULL) == SIMULATION_CHECKPOINT_INVALID_ARGUMENT);
    CHECK(simulation_checkpoint_restore_all(NULL) == SIMULATION_CHECKPOINT_INVALID_ARGUMENT);
    CHECK(simulation_checkpoint_restore(checkpoint, manifest, MANIFEST_COUNT)
        == SIMULATION_CHECKPOINT_INVALID_ARGUMENT);
    CHECK(simulation_checkpoint_restore(checkpoint, NULL, 0)
        == SIMULATION_CHECKPOINT_INVALID_ARGUMENT);
    CHECK(simulation_checkpoint_capture(&manual, NULL, 0) == SIMULATION_CHECKPOINT_OK);
    CHECK(simulation_checkpoint_restore_all(manual) == SIMULATION_CHECKPOINT_INVALID_ARGUMENT);
    CHECK(simulation_checkpoint_restore(manual, NULL, 0) == SIMULATION_CHECKPOINT_OK);
    simulation_checkpoint_free(&manual);
    compare_state_image(&origin, 0);
    CHECK(Varlist_Checkpoint_RegistryEpoch() == epoch && Varlist_Checkpoint_RegistryCount() == count);
    release_state_image(&origin);

    /* Value cleanup retains owner identity. Every live container, including
     * the omitted entity and heap owners, must return in the same transaction. */
    take_state_image(&origin, 0);
    mutate_all();
    for(index = 0; index < fixture_variable_count(); ++index)
        Varlist_Cleanup(fixture_variable_owner(index));
    CHECK(Varlist_Checkpoint_RegistryEpoch() == epoch && Varlist_Checkpoint_RegistryCount() == count);
    restore_checkpoint();
    compare_state_image(&origin, 0);
    release_state_image(&origin);

    /* Automatic enrollment retains the same idle/repeated execution rules,
     * including malformed calls made from an active compiled callback. */
    update(1, 0);
    CHECK(update_calls == 1);
    active_checkpoint = checkpoint;
    CHECK(Script_Execute(&input_script));
    active_checkpoint = NULL;
    CHECK(active_probes == 1);
    restore_checkpoint();
    take_state_image(&origin, 1);
    CHECK(!control_input_run_repeat(playercontrolpointers, MAX_PLAYERS,
        invalid_automatic_repeat_operation, NULL));
    CHECK(!control_input_run_repeat(playercontrolpointers, MAX_PLAYERS,
        invalid_automatic_repeat_operation, &transient));
    compare_state_image(&origin, 1);
    forward_matches(&saved_forward);
    release_state_image(&origin);

    /* Registered array contents are enrolled, but an ordinary raw handle
     * is not thereby a supported checkpoint reference. Failed replacement
     * and failed restoration preserve the previous owner and all domains. */
    slot = global_var_list.vars + 7;
    saved = *slot;
    ScriptVariant_ChangeType(slot, VT_PTR);
    slot->ptrVal = automatic_owners[1];
    recapture_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    restore_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    *slot = saved;

    slot = Varlist_GetByName(automatic_owners[1], "child");
    CHECK(slot && ScriptVariant_IsVarlistReference(slot));
    saved = *slot;
    slot->reference_kind = UINT32_MAX;
    recapture_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    restore_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    *slot = saved;

    mutate_all();
    Varlist_Init(&transient, 8);
    seed_variables(&transient, 7000);
    take_var_image(&retained, &transient);
    restore_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    compare_var_image(&retained, &transient, 1);
    release_var_image(&retained);
    Varlist_Clear(&transient);
    CHECK(Varlist_Checkpoint_RegistryCount() == count);
    /* Returning to the previous set must not hide the intervening owner. */
    restore_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    CHECK(capture_fixture(&checkpoint) == SIMULATION_CHECKPOINT_OK);

    /* The checkpoint now contains this address. Free it before restore; an
     * ASan run verifies rejection precedes every retained-owner dereference. */
    removed = malloc(sizeof(*removed));
    CHECK(removed);
    Varlist_Init(removed, 8);
    seed_variables(removed, 8000);
    CHECK(ScriptVariant_SetVarlist(&edge, removed) == S_OK);
    CHECK(Varlist_SetByName(automatic_owners[1], "retired", &edge));
    CHECK(capture_fixture(&checkpoint) == SIMULATION_CHECKPOINT_OK);
    edge = integer_value(41);
    CHECK(Varlist_SetByName(automatic_owners[1], "retired", &edge));
    Varlist_Clear(removed);
    free(removed);
    mutate_all();
    restore_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    CHECK(capture_fixture(&checkpoint) == SIMULATION_CHECKPOINT_OK);

    /* Reinitialization at the same address has the same directory shape,
     * but it cannot be mistaken for the captured container lifetime. */
    Varlist_Init(&transient, 8);
    seed_variables(&transient, 9000);
    CHECK(ScriptVariant_SetVarlist(&edge, &transient) == S_OK);
    CHECK(Varlist_SetByName(automatic_owners[1], "retired", &edge));
    CHECK(capture_fixture(&checkpoint) == SIMULATION_CHECKPOINT_OK);
    edge = integer_value(42);
    CHECK(Varlist_SetByName(automatic_owners[1], "retired", &edge));
    lifetime = transient.checkpoint_lifetime;
    Varlist_Clear(&transient);
    Varlist_Init(&transient, 8);
    seed_variables(&transient, 10000);
    CHECK(transient.checkpoint_lifetime != lifetime);
    restore_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    Varlist_Clear(&transient);
    CHECK(capture_fixture(&checkpoint) == SIMULATION_CHECKPOINT_OK);

    /* Native ownership rebinding retires a lifetime without moving storage.
     * Complete enrollment rejects before the entity component follows it. */
    CHECK(ScriptVariant_SetVarlist(&edge, &automatic_entity_variables) == S_OK);
    CHECK(Varlist_SetByName(automatic_owners[1], "retired", &edge));
    CHECK(capture_fixture(&checkpoint) == SIMULATION_CHECKPOINT_OK);
    edge = integer_value(43);
    CHECK(Varlist_SetByName(automatic_owners[1], "retired", &edge));
    lifetime = automatic_entity_variables.checkpoint_lifetime;
    Varlist_Checkpoint_BeginLifetime(&automatic_entity_variables);
    CHECK(automatic_entity_variables.checkpoint_lifetime != lifetime);
    CHECK(Varlist_Checkpoint_RegistryCount() == count);
    restore_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    CHECK(capture_fixture(&checkpoint) == SIMULATION_CHECKPOINT_OK);

    /* Production Script_Copy preserves locals when localclear is zero and
     * may keep the same shared VM, yet changes the context which owns them. */
    take_var_image(&retained, automatic_alias.varlist);
    lifetime = automatic_alias.varlist->checkpoint_lifetime;
    Script_Copy(&automatic_alias, &input_script, 0);
    CHECK(automatic_alias.varlist->checkpoint_lifetime != lifetime);
    CHECK(automatic_alias.pinterpreter == input_script.pinterpreter);
    retained.lifetime = automatic_alias.varlist->checkpoint_lifetime;
    compare_var_image(&retained, automatic_alias.varlist, 1);
    release_var_image(&retained);
    restore_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    CHECK(capture_fixture(&checkpoint) == SIMULATION_CHECKPOINT_OK);

    Script_Clear(&automatic_alias, 0);
    CHECK(!automatic_alias.initialized && automatic_alias.varlist == automatic_owners[2]);
    restore_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    CHECK(capture_fixture(&checkpoint) == SIMULATION_CHECKPOINT_OK);
    CHECK(restore_fixture(checkpoint) == SIMULATION_CHECKPOINT_OK);
    CHECK(Varlist_Checkpoint_RegistryCount() == count);
}

/* Input's proposed-world path must depend on an actual validated entity plan.
 * Pairing unrelated snapshots or losing a live association cannot turn it
 * into a general bypass for the strict standalone guards. */
static void entity_plans_contract(void)
{
    static s_state_image origin, changed;
    s_native_input_checkpoint *input = NULL;
    s_native_input_checkpoint_restore *input_plan = NULL;
    s_native_entity_checkpoint *entities = NULL, *different = NULL;
    s_native_entity_checkpoint_restore *entity_plan = NULL, *different_plan = NULL;
    s_native_world_checkpoint *world = NULL;
    s_host_counts host;

    take_state_image(&origin, 0);
    CHECK(native_input_checkpoint_capture(&input));
    CHECK(native_entity_checkpoint_capture(&entities));
    CHECK(native_world_checkpoint_capture(&world));
    /* Both components restore command_time. Matching facing/stalltime alone
     * cannot permit a newer entity image to overwrite the input expiration. */
    ++fixture_entities[0].command_time;
    CHECK(native_entity_checkpoint_capture(&different));
    CHECK(native_entity_checkpoint_prepare(different, &different_plan));
    CHECK(!native_input_checkpoint_prepare_entities(input, different_plan, &input_plan));
    CHECK(!input_plan);
    native_entity_checkpoint_discard(&different_plan);
    native_entity_checkpoint_free(&different);
    CHECK(native_entity_checkpoint_restore(entities));
    compare_state_image(&origin, 0);
    mutate_all();
    /* This isolated component test intentionally uses the strict entity-only
     * input path. Restore its external boundary with the production world
     * owner; the coordinated cases never perform this separate operation. */
    CHECK(native_world_checkpoint_restore(world));
    ++fixture_entities[0].stalltime;
    take_state_image(&changed, 1);
    host = host_counts();
    CHECK(!native_input_checkpoint_prepare(input, &input_plan) && !input_plan);
    CHECK(!native_input_checkpoint_prepare_entities(input, NULL, &input_plan) && !input_plan);

    /* The advanced entity snapshot is valid in isolation, but cannot satisfy
     * the older input owner's facing and shared charge timer. */
    CHECK(native_entity_checkpoint_capture(&different));
    CHECK(native_entity_checkpoint_prepare(different, &different_plan));
    CHECK(!native_input_checkpoint_prepare_entities(input, different_plan, &input_plan));
    CHECK(!input_plan);
    native_entity_checkpoint_discard(&different_plan);
    native_entity_checkpoint_free(&different);
    compare_state_image(&changed, 1);

    CHECK(native_entity_checkpoint_prepare(entities, &entity_plan));
    CHECK(native_input_checkpoint_prepare_entities(input, entity_plan, &input_plan));
    /* Entity plans retain their immutable images independently of the public
     * snapshot owner. Input continues borrowing the still-live plan itself. */
    native_entity_checkpoint_free(&entities);
    CHECK(native_input_checkpoint_validate(input_plan));
    compare_state_image(&changed, 1);
    player[0].ent = NULL;
    CHECK(!native_input_checkpoint_validate(input_plan));
    player[0].ent = &fixture_entities[0];
    ++_time; CHECK(!native_input_checkpoint_validate(input_plan)); --_time;
    CHECK(native_entity_checkpoint_validate(entity_plan));
    CHECK(native_input_checkpoint_validate(input_plan));
    compare_state_image(&changed, 1);

    native_input_checkpoint_commit(&input_plan);
    native_entity_checkpoint_commit(&entity_plan);
    CHECK(!input_plan && !entity_plan);
    image_matches(&origin.input, 1);
    host_unchanged(host);
    forward_matches(&saved_forward);
    native_input_checkpoint_free(&input);
    native_world_checkpoint_free(&world);
    release_state_image(&origin);
    release_state_image(&changed);
}

/* Damon V. Caskey - 2026-12-02
 * World projection permits advanced live clock/player values only when the
 * saved input boundary agrees with the validated proposed world. Preparation
 * must publish nothing, and failed replacement must preserve an existing plan. */
static void world_plans_contract(void)
{
    static s_state_image origin, changed;
    s_native_input_checkpoint *input = NULL;
    s_native_input_checkpoint_restore *input_plan = NULL, *previous;
    s_native_entity_checkpoint *entities = NULL;
    s_native_entity_checkpoint_restore *entity_plan = NULL;
    s_native_world_checkpoint *world = NULL, *different = NULL;
    s_native_world_checkpoint_restore *world_plan = NULL, *different_plan = NULL;
    s_host_counts host;

    take_state_image(&origin, 0);
    CHECK(native_input_checkpoint_capture(&input));
    CHECK(native_entity_checkpoint_capture(&entities));
    CHECK(native_world_checkpoint_capture(&world));
    ++_time;
    CHECK(native_world_checkpoint_capture(&different));
    --_time;
    mutate_all();
    CHECK(_time != saved_world.time && player[0].score != saved_world.score[0]);
    take_state_image(&changed, 1);
    host = host_counts();
    CHECK(native_entity_checkpoint_prepare(entities, &entity_plan));
    CHECK(native_world_checkpoint_prepare(world, &world_plan));
    CHECK(native_world_checkpoint_prepare(different, &different_plan));
    CHECK(!native_input_checkpoint_prepare(input, &input_plan) && !input_plan);
    CHECK(!native_input_checkpoint_prepare_entities(input, entity_plan, &input_plan) && !input_plan);
    CHECK(!native_input_checkpoint_prepare_simulation(input, NULL, world_plan, &input_plan));
    CHECK(!native_input_checkpoint_prepare_simulation(input, entity_plan, NULL, &input_plan));
    CHECK(!native_input_checkpoint_prepare_simulation(input, entity_plan, different_plan, &input_plan));
    CHECK(!input_plan);
    CHECK(native_input_checkpoint_prepare_simulation(input, entity_plan, world_plan, &input_plan));
    previous = input_plan;
    CHECK(!native_input_checkpoint_prepare_simulation(input, entity_plan, different_plan, &input_plan));
    CHECK(input_plan == previous);
    native_world_checkpoint_discard(&different_plan);
    native_world_checkpoint_free(&different);
    native_world_checkpoint_free(&world);
    native_entity_checkpoint_free(&entities);
    CHECK(native_world_checkpoint_validate(world_plan));
    CHECK(native_entity_checkpoint_validate(entity_plan));
    CHECK(native_input_checkpoint_validate(input_plan));
    compare_state_image(&changed, 1);

    level = &other_level;
    CHECK(!native_input_checkpoint_validate(input_plan));
    level = &fixture_level;
    ++current_set;
    CHECK(!native_input_checkpoint_validate(input_plan));
    --current_set;
    player[0].ent = NULL;
    CHECK(!native_input_checkpoint_validate(input_plan));
    player[0].ent = &fixture_entities[0];
    CHECK(native_input_checkpoint_validate(input_plan));
    compare_state_image(&changed, 1);

    allocation_begin(1);
    native_input_checkpoint_commit(&input_plan);
    native_entity_checkpoint_commit(&entity_plan);
    native_world_checkpoint_commit(&world_plan);
    CHECK(allocation_end() == 0);
    CHECK(!input_plan && !entity_plan && !world_plan);
    image_matches(&origin.input, 1);
    host_unchanged(host);
    forward_matches(&saved_forward);
    native_input_checkpoint_free(&input);
    release_state_image(&origin);
    release_state_image(&changed);
}

/* Damon V. Caskey - 2026-12-02
 * Remove current references to distinguish saved-reference rejection from a
 * rejection caused only by current values. This does not alter VM structure. */
static void clear_entity_values(void)
{
    Interpreter *owners[] = {input_script.pinterpreter, event_script.pinterpreter};
    size_t owner;
    int index;
    Node *node;
    for(owner = 0; owner < MANIFEST_COUNT; ++owner)
    {
        Varlist *list = manifest[owner];
        for(index = 1; index <= list->vars->lVal; ++index)
            if(ScriptVariant_IsEntityReference(list->vars + index))
            {
                ScriptVariant_ChangeType(list->vars + index, VT_INTEGER);
                list->vars[index].lVal = 222;
            }
        for(node = list->list->first; node; node = node->next)
        {
            ScriptVariant *value = node->value;
            if(ScriptVariant_IsEntityReference(value))
            {
                ScriptVariant_ChangeType(value, VT_INTEGER);
                value->lVal = 333;
            }
        }
    }
    for(owner = 0; owner < sizeof(owners) / sizeof(*owners); ++owner)
        for(index = 0; index < owners[owner]->theInstructionList.size; ++index)
        {
            Instruction *instruction = owners[owner]->theInstructionList.solidlist[index];
            if(ScriptVariant_IsEntityReference(instruction->theVal))
            {
                ScriptVariant_ChangeType(instruction->theVal, VT_INTEGER);
                instruction->theVal->lVal = 444;
            }
        }
}

static void entity_references_contract(void)
{
    ScriptVariant saved = {0}, scalar = integer_value(999), *result_slot = NULL;
    int index;

    CHECK(ScriptVariant_SetEntity(&saved, &fixture_reference_entity) == S_OK);
    CHECK(ScriptVariant_Eq(&saved, manifest[MANIFEST_COUNT - 1]->vars + 8)->lVal);
    mutate_all();
    fixture_reference_entity.energy_state.health_current = 1234;
    restore_checkpoint();
    CHECK(fixture_reference_entity.energy_state.health_current == 0);
    CHECK(ScriptVariant_Eq(&saved, manifest[MANIFEST_COUNT - 1]->vars + 8)->lVal);
    mutate_all();

    fixture_reference_entity.exists = 0;
    entity_pool_end_lifetime(MAX_PLAYERS, &fixture_reference_entity);
    ent_max = ent_count = MAX_PLAYERS;
    /* Capturing the smaller coherent population reaches stale script values;
     * restoring the original fixed population rejects at the entity owner. */
    recapture_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    restore_refused(SIMULATION_CHECKPOINT_ENTITIES_REJECTED);
    clear_entity_values();
    restore_refused(SIMULATION_CHECKPOINT_ENTITIES_REJECTED);

    fixture_reference_entity.exists = 1;
    ++fixture_reference_entity.unique_id;
    CHECK(entity_pool_begin_lifetime(MAX_PLAYERS, &fixture_reference_entity,
        fixture_reference_entity.unique_id));
    ent_max = ent_count = MAX_PLAYERS + 1;
    CHECK(!ScriptVariant_ValidateEntityReference(&saved));
    restore_refused(SIMULATION_CHECKPOINT_ENTITIES_REJECTED);
    /* Fresh native production is explicit. VM slots now retain the new
     * incarnation; containers deliberately keep their scalar replacements. */
    CHECK(Script_Execute(&input_script));
    CHECK(ScriptVariant_SetEntity(&saved, &fixture_reference_entity) == S_OK);
    CHECK(capture_fixture(&checkpoint)
        == SIMULATION_CHECKPOINT_OK);
    mutate_all();
    entity_pool_end_lifetime(MAX_PLAYERS, &fixture_reference_entity);
    fixture_reference_entity.exists = 0;
    ent_max = ent_count = MAX_PLAYERS;
    clear_entity_values();
    restore_refused(SIMULATION_CHECKPOINT_ENTITIES_REJECTED);
    CHECK(capture_fixture(&checkpoint)
        == SIMULATION_CHECKPOINT_OK);

    CHECK(Varlist_SetByIndex(manifest[MANIFEST_COUNT - 1], 7, &saved));
    recapture_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    restore_refused(SIMULATION_CHECKPOINT_VARIABLES_REJECTED);
    CHECK(Varlist_SetByIndex(manifest[MANIFEST_COUNT - 1], 7, &scalar));
    for(index = 0; index < input_script.pinterpreter->theInstructionList.size; ++index)
    {
        Instruction *instruction = input_script.pinterpreter->theInstructionList.solidlist[index];
        if(instruction->functionRef == fixture_entity_value)
        {
            result_slot = instruction->theVal;
            break;
        }
    }
    CHECK(result_slot);
    ScriptVariant_Copy(result_slot, &saved);
    recapture_refused(SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED);
    restore_refused(SIMULATION_CHECKPOINT_INTERPRETERS_REJECTED);
    ScriptVariant_Clear(&saved);
}

static void cleanup(void)
{
    int step;
    reset_trace(); callbacks_enabled = 0; active_checkpoint = NULL;
    for(step = 0; step < SUFFIX_COUNT; ++step)
    {
        input_frame_free(&suffix[step]); input_frame_free(&original_suffix[step]);
    }
    forward_free(&saved_forward);
    if(automatic_variables)
    {
        Script_Clear(&automatic_alias, 2);
        Varlist_Clear(automatic_owners[1]);
        free(automatic_owners[1]);
        Varlist_Clear(automatic_owners[3]);
        free(automatic_owners[3]);
        Varlist_Clear(&automatic_entity_variables);
        memset(automatic_owners, 0, sizeof(automatic_owners));
    }
    Script_Clear(&input_alias, 2); Script_Clear(&event_script, 2); Script_Clear(&input_script, 2);
    ImportCache_Clear(); List_Clear(&scriptheap); List_Clear(&theFunctionList);
    Varlist_Clear(&global_var_list); random_node_clear_dynamic(); clear_string_cache();
    cleanup_input();
    /* Free owns no borrowed runtime strings or owner storage and remains safe
     * after every participating interpreter, variable, RNG and input teardown. */
    simulation_checkpoint_free(&checkpoint); CHECK(!checkpoint);
}

int main(int argc, char **argv)
{
    size_t baseline = tracked_count;
    CHECK(argc == 2); check_case = argv[1];
    automatic_variables = strncmp(argv[1], "all_", 4) == 0;
    setup();
    if(strcmp(argv[1], "continuation") == 0 || strcmp(argv[1], "all_continuation") == 0) continuation_contract();
    else if(strcmp(argv[1], "capture_failures") == 0 || strcmp(argv[1], "all_capture_failures") == 0) capture_failures_contract();
    else if(strcmp(argv[1], "restore_failures") == 0 || strcmp(argv[1], "all_restore_failures") == 0) restore_failures_contract();
    else if(strcmp(argv[1], "guards") == 0) guards_contract();
    else if(strcmp(argv[1], "all_guards") == 0) automatic_guards_contract();
    else if(strcmp(argv[1], "all_arrays") == 0) array_native_contract();
    else if(strcmp(argv[1], "entity_plans") == 0) entity_plans_contract();
    else if(strcmp(argv[1], "world_plans") == 0) world_plans_contract();
    else if(strcmp(argv[1], "entities") == 0) entity_references_contract();
    else CHECK(0);
    cleanup(); CHECK(tracked_count == baseline);
    printf("Simulation checkpoint %s passed (%u checks, %u injected allocation failures).\n",
        argv[1], checks, failure_cases);
    return 0;
}
