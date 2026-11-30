/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-29
 * Exercise the production command parser and control configuration helpers.
 * New actions have physical defaults without automatic gameplay actions.
 */
#include <assert.h>
#include <ctype.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "openbor.h"
#include "bitmask.h"

static unsigned checks;
#define CHECK(value) do { ++checks; assert(value); } while(0)

s_savedata savedata;
s_playercontrols default_control;
int default_keys[MAX_BTN_NUM];
int max_freespecials = 8;
s_global_config global_config;
uint64_t _time;
s_player player[MAX_PLAYERS];
entity *self;
static unsigned special_calls;
static int special_result;
e_screen_status screen_status;
key_mask_t bothnewkeys;
s_level *level;
s_videomodes videomodes;
s_global_sample global_sample_list;
static s_savedata stored_settings;
static unsigned save_calls, load_calls;
static struct { key_mask_t keys; int scan; const char *label; } menu_input[64];
static size_t menu_input_count, menu_input_next;
static int scanned_key;
static char selected_label[64];
static s_playercontrols configured[MAX_PLAYERS];
s_playercontrols *playercontrolpointers[MAX_PLAYERS] = {
    &configured[0], &configured[1], &configured[2], &configured[3]
};

/* Observe binding registrations; SDL input composition is tested separately
 * by test_controls_backend.c against the production backend. */
void control_setkey(s_playercontrols *controls, u64 flag, int key)
{
    unsigned index = 0;
    CHECK(controls && flag && !(flag & (flag - 1)));
    while(!(flag & (UINT64_C(1) << index))) ++index;
    controls->settings[index] = key;
}

int check_special(void)
{
    ++special_calls;
    return special_result;
}

/* Drive keyboard_setup() through its real selection, binding and persistence
 * branches. Filesystem round trips are covered by test_video_settings.c. */
void savesettings(void) { stored_settings = savedata; ++save_calls; }
void loadsettings(void) { savedata = stored_settings; ++load_calls; }
char *ob_gettrans(char *id) { return id; }
int buffer_pakfile(const char *name, char **buffer, size_t *size)
{ (void)name; *buffer = NULL; *size = 0; return 0; }
size_t ParseArgs(ArgList *list, char *input, char *output)
{ (void)list; (void)input; (void)output; assert(!"unexpected menu text parser"); return 0; }
size_t getNewLineStart(char *input)
{ (void)input; assert(!"unexpected menu text traversal"); return 0; }
int fontheight(int which) { return which == 2 ? 18 : which == 1 ? 16 : 12; }
int fontmonowidth(int which) { (void)which; return 7; }
int font_string_width(int which, const char *format, ...)
{
    char text[128];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    return (int)strlen(text) * fontmonowidth(which);
}
void font_printf(int x, int y, int which, int layer, const char *format, ...)
{
    char text[128];
    va_list args;
    (void)x; (void)layer;
    CHECK(y >= 0 && y + fontheight(which) <= videomodes.vRes);
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    if(which == 1 && strcmp(text, "Bound") && strcmp(text, "None"))
        snprintf(selected_label, sizeof(selected_label), "%.63s", text);
}
char *control_getkeyname(unsigned int key)
{ return key == CONTROL_NONE || !key ? "None" : "Bound"; }
int keyboard_getlastkey(void) { return 0; }
int control_scankey(void)
{
    int key = scanned_key;
    scanned_key = 0;
    return key;
}
int sound_play_sample(int sample, unsigned int priority, int left, int right, unsigned int speed)
{ (void)sample; (void)priority; (void)left; (void)right; (void)speed; return 0; }
void update(int ingame, int usevwait)
{
    (void)ingame; (void)usevwait;
    if(!(screen_status & IN_SCREEN_BUTTON_CONFIG_MENU))
    {
        CHECK(menu_input_next == menu_input_count);
        bothnewkeys = 0;
        return;
    }
    CHECK(menu_input_next < menu_input_count);
    if(menu_input[menu_input_next].label)
        CHECK(strcmp(selected_label, menu_input[menu_input_next].label) == 0);
    bothnewkeys = menu_input[menu_input_next].keys;
    scanned_key = menu_input[menu_input_next].scan;
    ++menu_input_next;
    selected_label[0] = '\0';
}

#include "controls_authoring_engine.inc"

static s_com parse_sequence(const char *source, int expected_animation)
{
    s_command_token_reader reader = {.cursor = source};
    s_com sequence = {0};
    int animation;
    char error_buffer[256];
    const char *error = special_command_parse_sequence(
        &reader, &sequence, &animation, error_buffer, sizeof(error_buffer));
    if(error) fprintf(stderr, "%s: %s\n", source, error);
    CHECK(error == NULL);
    CHECK(animation == expected_animation);
    return sequence;
}

static void command_contract(void)
{
    s_com sequence = parse_sequence("a5 freespecial1", 1);
    CHECK(sequence.steps == 1 && sequence.numkeys == 1);
    CHECK(sequence.input[0].press == FLAG_ATTACK5);
    CHECK(!sequence.input[0].release && !sequence.input[0].hold);

    sequence = parse_sequence("A6 freespecial2", 2);
    CHECK(sequence.steps == 1 && sequence.input[0].press == FLAG_ATTACK6);
    sequence = parse_sequence("~a5 freespecial1", 1);
    CHECK(sequence.input[0].release == FLAG_ATTACK5 && !sequence.input[0].press);
    sequence = parse_sequence("~a6 freespecial2", 2);
    CHECK(sequence.input[0].release == FLAG_ATTACK6 && !sequence.input[0].press);

    sequence = parse_sequence("a5 + a6 freespecial3", 3);
    CHECK(sequence.steps == 1 && sequence.numkeys == 2);
    CHECK(sequence.input[0].press == (FLAG_ATTACK5 | FLAG_ATTACK6));
    sequence = parse_sequence("a5 + a6 +[8] freespecial3", 3);
    CHECK(sequence.input[0].chord_time == 8);
    CHECK(sequence.input[0].press == (FLAG_ATTACK5 | FLAG_ATTACK6));

    sequence = parse_sequence("a5 -> a6 freespecial2", 2);
    CHECK(sequence.steps == 2 && sequence.numkeys == 2);
    CHECK(sequence.input[0].press == FLAG_ATTACK5 && sequence.input[1].press == FLAG_ATTACK6);
    sequence = parse_sequence("a5[10][30] + a6 freespecial1", 1);
    CHECK(sequence.steps == 1 && sequence.numkeys == 2);
    CHECK(sequence.input[0].hold == FLAG_ATTACK5 && sequence.input[0].press == FLAG_ATTACK6);
    CHECK(sequence.input[0].hold_time == 10 && sequence.input[0].hold_time_maximum == 30);

    sequence = parse_sequence("*a6[12] freespecial2", 2);
    CHECK(sequence.input[0].hold_trigger == FLAG_ATTACK6 && !sequence.input[0].hold);
    CHECK(sequence.input[0].hold_time == 12);
    sequence = parse_sequence("a5*[7] freespecial1", 1);
    CHECK(sequence.input[0].hold_trigger == FLAG_ATTACK5 && sequence.input[0].hold_time == 7);
    sequence = parse_sequence("*a5[10] + *a6[10] freespecial1", 1);
    CHECK(sequence.input[0].hold_trigger == (FLAG_ATTACK5 | FLAG_ATTACK6));
    CHECK(sequence.input[0].hold_time == 10 && sequence.steps == 1);

    sequence = parse_sequence("a5[10] + ~a5 -> a6 :[25] freespecial1", 1);
    CHECK(sequence.steps == 2 && sequence.sequence_grace_time_override);
    CHECK(sequence.sequence_grace_time == 25);
    CHECK(sequence.input[0].hold == FLAG_ATTACK5 && sequence.input[0].release == FLAG_ATTACK5);
    CHECK(sequence.input[1].press == FLAG_ATTACK6);
    sequence = parse_sequence("d -> f -> a5 + a6 freespecial1", 1);
    CHECK(sequence.steps == 3 && sequence.numkeys == 4);
    CHECK(sequence.input[0].press == FLAG_MOVEDOWN && sequence.input[1].press == FLAG_FORWARD);
    CHECK(sequence.input[2].press == (FLAG_ATTACK5 | FLAG_ATTACK6));

    {
        static const char *invalid[] = {"a7 freespecial1", "a50 freespecial1",
            "a5[10] freespecial1", "a5 + freespecial1"};
        size_t index;
        for(index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index)
        {
            s_command_token_reader reader = {.cursor = invalid[index]};
            int animation;
            char error_buffer[256];
            memset(&sequence, 0, sizeof(sequence));
            CHECK(special_command_parse_sequence(&reader, &sequence, &animation,
                error_buffer, sizeof(error_buffer)) != NULL);
        }
    }
}

/* Damon V. Caskey - 2026-11-30
 * Feed physical edges through the production history helpers, then match
 * parsed commands. These cases exercise chronological behavior, including
 * a chord that spans several history entries and wraps around the ring. */
static void command_matching_contract(void)
{
    typedef struct {
        key_mask_t press, release, automatic;
        uint64_t time;
    } input_edge;
#define TEST_PRESS(keys, tick) {.press = (keys), .time = (tick)}
#define TEST_RELEASE(keys, tick) {.release = (keys), .time = (tick)}
#define TEST_AUTOMATIC(keys, tick) {.automatic = (keys), .time = (tick)}
#define TEST_CHORD_COMMAND "d -> f -> a5 + a6 +[20] :[60] freespecial1"
    static const struct {
        const char *name, *command;
        input_edge edges[6];
        size_t count;
        bool accepted;
        uint64_t match_time, match_age;
    } cases[] = {
        {"staggered chord after press steps", TEST_CHORD_COMMAND,
            {TEST_PRESS(FLAG_MOVEDOWN, 100), TEST_PRESS(FLAG_FORWARD, 130),
             TEST_PRESS(FLAG_ATTACK5, 150), TEST_PRESS(FLAG_ATTACK6, 160)},
            4, true, 160, 0},
        {"simultaneous chord", TEST_CHORD_COMMAND,
            {TEST_PRESS(FLAG_MOVEDOWN, 100), TEST_PRESS(FLAG_FORWARD, 130),
             TEST_PRESS(FLAG_ATTACK5 | FLAG_ATTACK6, 160)},
            3, true, 160, 0},
        {"chord grace inclusive boundary", TEST_CHORD_COMMAND,
            {TEST_PRESS(FLAG_MOVEDOWN, 100), TEST_PRESS(FLAG_FORWARD, 130),
             TEST_PRESS(FLAG_ATTACK5, 150), TEST_PRESS(FLAG_ATTACK6, 170)},
            4, true, 170, 0},
        {"chord grace exceeded", TEST_CHORD_COMMAND,
            {TEST_PRESS(FLAG_MOVEDOWN, 100), TEST_PRESS(FLAG_FORWARD, 130),
             TEST_PRESS(FLAG_ATTACK5, 150), TEST_PRESS(FLAG_ATTACK6, 171)},
            4, false, 0, 0},
        {"sequence grace inclusive boundary", TEST_CHORD_COMMAND,
            {TEST_PRESS(FLAG_MOVEDOWN, 100), TEST_PRESS(FLAG_FORWARD, 110),
             TEST_PRESS(FLAG_ATTACK5, 150), TEST_PRESS(FLAG_ATTACK6, 170)},
            4, true, 170, 0},
        {"sequence grace exceeded at chord completion", TEST_CHORD_COMMAND,
            {TEST_PRESS(FLAG_MOVEDOWN, 100), TEST_PRESS(FLAG_FORWARD, 109),
             TEST_PRESS(FLAG_ATTACK5, 150), TEST_PRESS(FLAG_ATTACK6, 170)},
            4, false, 0, 0},
        {"released chord member", TEST_CHORD_COMMAND,
            {TEST_PRESS(FLAG_MOVEDOWN, 100), TEST_PRESS(FLAG_FORWARD, 130),
             TEST_PRESS(FLAG_ATTACK5, 150), TEST_RELEASE(FLAG_ATTACK5, 155),
             TEST_PRESS(FLAG_ATTACK6, 160)},
            5, false, 0, 0},
        {"unrelated press between chord members", TEST_CHORD_COMMAND,
            {TEST_PRESS(FLAG_MOVEDOWN, 100), TEST_PRESS(FLAG_FORWARD, 130),
             TEST_PRESS(FLAG_ATTACK5, 150), TEST_PRESS(FLAG_JUMP, 155),
             TEST_PRESS(FLAG_ATTACK6, 160)},
            5, false, 0, 0},
        {"unrelated press before chord start stays visible", TEST_CHORD_COMMAND,
            {TEST_PRESS(FLAG_MOVEDOWN, 100), TEST_PRESS(FLAG_FORWARD, 130),
             TEST_PRESS(FLAG_JUMP, 145), TEST_PRESS(FLAG_ATTACK5, 150),
             TEST_PRESS(FLAG_ATTACK6, 160)},
            5, false, 0, 0},
        {"wrong preceding step order", TEST_CHORD_COMMAND,
            {TEST_PRESS(FLAG_FORWARD, 100), TEST_PRESS(FLAG_MOVEDOWN, 130),
             TEST_PRESS(FLAG_ATTACK5, 150), TEST_PRESS(FLAG_ATTACK6, 160)},
            4, false, 0, 0},
        {"either chord member may be pressed first", TEST_CHORD_COMMAND,
            {TEST_PRESS(FLAG_MOVEDOWN, 100), TEST_PRESS(FLAG_FORWARD, 130),
             TEST_PRESS(FLAG_ATTACK6, 150), TEST_PRESS(FLAG_ATTACK5, 160)},
            4, true, 160, 0},
        {"preceding press may also be a chord member",
            "a5 -> a5 + a6 +[20] freespecial1",
            {TEST_PRESS(FLAG_ATTACK5, 120), TEST_PRESS(FLAG_ATTACK6, 140)},
            2, true, 140, 0},
        {"preceding press may occur inside chord window",
            "f -> a5 + a6 +[20] freespecial1",
            {TEST_PRESS(FLAG_ATTACK5, 120), TEST_PRESS(FLAG_FORWARD, 130),
             TEST_PRESS(FLAG_ATTACK6, 140)},
            3, true, 140, 0},
        {"overlapping previous step still validates its complete chord",
            "f + j -> a5 + a6 +[20] freespecial1",
            {TEST_PRESS(FLAG_ATTACK5, 120), TEST_PRESS(FLAG_FORWARD, 130),
             TEST_PRESS(FLAG_ATTACK6, 140)},
            3, false, 0, 0},
        {"repeated shared-key press retains preceding step behavior",
            "a5 -> a5 + a6 +[20] :[60] freespecial1",
            {TEST_PRESS(FLAG_ATTACK5, 100), TEST_RELEASE(FLAG_ATTACK5, 105),
             TEST_PRESS(FLAG_ATTACK5, 150), TEST_PRESS(FLAG_ATTACK6, 160)},
            4, true, 160, 0},
        {"same-tick chord across separate refreshes",
            "d -> a5 + a6 freespecial1",
            {TEST_PRESS(FLAG_MOVEDOWN, 100), TEST_PRESS(FLAG_ATTACK5, 130),
             TEST_PRESS(FLAG_ATTACK6, 130)},
            3, true, 130, 0},
        {"zero chord grace rejects separate ticks",
            "d -> a5 + a6 freespecial1",
            {TEST_PRESS(FLAG_MOVEDOWN, 100), TEST_PRESS(FLAG_ATTACK5, 130),
             TEST_PRESS(FLAG_ATTACK6, 131)},
            3, false, 0, 0},
        {"direction aliases belong to their matching press",
            "d -> f + a5 +[20] freespecial1",
            {TEST_PRESS(FLAG_MOVEDOWN, 100),
             TEST_PRESS(FLAG_MOVERIGHT | FLAG_FORWARD, 130),
             TEST_PRESS(FLAG_ATTACK5, 140)},
            3, true, 140, 0},
        {"additional flags retain matching-event behavior", TEST_CHORD_COMMAND,
            {TEST_PRESS(FLAG_MOVEDOWN, 100), TEST_PRESS(FLAG_FORWARD, 130),
             TEST_PRESS(FLAG_ATTACK5 | FLAG_JUMP, 150),
             TEST_PRESS(FLAG_ATTACK6, 160)},
            4, true, 160, 0},
        {"completion event keeps its original ranking age", TEST_CHORD_COMMAND,
            {TEST_PRESS(FLAG_MOVEDOWN, 100), TEST_PRESS(FLAG_FORWARD, 130),
             TEST_PRESS(FLAG_ATTACK5, 150), TEST_PRESS(FLAG_ATTACK6, 160),
             TEST_RELEASE(FLAG_FORWARD, 165)},
            5, true, 160, 1},
        {"consecutive staggered chords",
            "a5 + a6 +[20] -> a2 + a3 +[20] :[60] freespecial1",
            {TEST_PRESS(FLAG_ATTACK5, 100), TEST_PRESS(FLAG_ATTACK6, 110),
             TEST_PRESS(FLAG_ATTACK2, 140), TEST_PRESS(FLAG_ATTACK3, 150)},
            4, true, 150, 0},
        {"simple sequence ignores intervening release",
            "a5 -> a6 freespecial1",
            {TEST_PRESS(FLAG_ATTACK5, 100), TEST_RELEASE(FLAG_ATTACK5, 110),
             TEST_PRESS(FLAG_ATTACK6, 130)},
            3, true, 130, 0},
        {"simple sequence rejects unrelated press",
            "a5 -> a6 freespecial1",
            {TEST_PRESS(FLAG_ATTACK5, 100), TEST_PRESS(FLAG_JUMP, 120),
             TEST_PRESS(FLAG_ATTACK6, 130)},
            3, false, 0, 0},
        {"standalone staggered chord",
            "a5 + a6 +[20] freespecial1",
            {TEST_PRESS(FLAG_ATTACK5, 100), TEST_PRESS(FLAG_ATTACK6, 112)},
            2, true, 112, 0},
        {"held release before staggered chord",
            "a5[50] + ~a5 -> a6 + j +[20] freespecial1",
            {TEST_PRESS(FLAG_ATTACK5, 0), TEST_RELEASE(FLAG_ATTACK5, 60),
             TEST_PRESS(FLAG_ATTACK6, 80), TEST_PRESS(FLAG_JUMP, 90)},
            4, true, 90, 0},
        {"preceding release may occur while chord is forming",
            "a5[50] + ~a5 -> a6 + j +[20] freespecial1",
            {TEST_PRESS(FLAG_ATTACK5, 0), TEST_PRESS(FLAG_ATTACK6, 50),
             TEST_RELEASE(FLAG_ATTACK5, 60), TEST_PRESS(FLAG_JUMP, 65)},
            4, true, 65, 0},
        {"preceding automatic hold may occur while chord is forming",
            "a5*[50] -> a6 + j +[20] freespecial1",
            {TEST_PRESS(FLAG_ATTACK5, 0), TEST_PRESS(FLAG_ATTACK6, 40),
             TEST_AUTOMATIC(FLAG_ATTACK5, 50), TEST_PRESS(FLAG_JUMP, 55)},
            4, true, 55, 0},
        {"held release inclusive minimum",
            "a5[50][200] + ~a5 freespecial1",
            {TEST_PRESS(FLAG_ATTACK5, 100), TEST_RELEASE(FLAG_ATTACK5, 150)},
            2, true, 150, 0},
        {"held release below minimum",
            "a5[50][200] + ~a5 freespecial1",
            {TEST_PRESS(FLAG_ATTACK5, 100), TEST_RELEASE(FLAG_ATTACK5, 149)},
            2, false, 0, 0},
        {"automatic hold exact threshold",
            "a6*[50] freespecial1",
            {TEST_PRESS(FLAG_ATTACK6, 100), TEST_AUTOMATIC(FLAG_ATTACK6, 150)},
            2, true, 150, 0},
        {"automatic hold rejects another threshold",
            "a6*[50] freespecial1",
            {TEST_PRESS(FLAG_ATTACK6, 100), TEST_AUTOMATIC(FLAG_ATTACK6, 151)},
            2, false, 0, 0}
    };
    size_t index, edge;
    int wrap;

    for(index = 0; index < sizeof(cases) / sizeof(cases[0]); ++index)
        for(wrap = 0; wrap < 2; ++wrap)
        {
            s_player input = {0}, history_before_match;
            s_com command = parse_sequence(cases[index].command, 1);
            key_mask_t held = 0;
            uint64_t match_time, match_age;
            bool accepted;

            input.command_input_index = wrap ? MAX_SPECIAL_INPUTS - 2 : 0;
            for(edge = 0; edge < cases[index].count; ++edge)
            {
                const input_edge *current = &cases[index].edges[edge];
                s_command_input_event event = {0};
                held = (held | current->press) & ~current->release;
                event.press = current->press;
                event.release = current->release;
                event.hold = current->automatic;
                event.held = held | current->release;
                event.press_chord = current->press ? held : 0;
                event.time = current->time;
                _time = current->time;
                command_input_hold_start_update(&input, event.press, event.time);
                command_input_history_push(&input, &event);
            }
            history_before_match = input;
            accepted = match_special_command(command.input, &input, command.steps,
                command.sequence_grace_time_override ? command.sequence_grace_time : 50,
                &match_time, &match_age);
            if(accepted != cases[index].accepted)
                fprintf(stderr, "Command matching failed: %s (wrap=%d)\n", cases[index].name, wrap);
            CHECK(accepted == cases[index].accepted);
            CHECK(memcmp(&input, &history_before_match, sizeof(input)) == 0);
            if(accepted)
            {
                CHECK(match_time == cases[index].match_time);
                CHECK(match_age == cases[index].match_age);
            }
        }
#undef TEST_PRESS
#undef TEST_RELEASE
#undef TEST_AUTOMATIC
#undef TEST_CHORD_COMMAND
}

static void default_binding_contract(void)
{
    int player, action, other;
    memset(&savedata, 0x5a, sizeof(savedata));
    memset(&default_control, 0x5a, sizeof(default_control));
    memset(default_keys, 0x5a, sizeof(default_keys));
    for(player = 0; player < MAX_PLAYERS; ++player) clearbuttons(player);
    for(player = 0; player < MAX_PLAYERS; ++player)
    {
        CHECK(savedata.keys[player][SDID_ATTACK5] == (player == 0 ? SDL_SCANCODE_C : CONTROL_NONE));
        CHECK(savedata.keys[player][SDID_ATTACK6] == (player == 0 ? SDL_SCANCODE_V : CONTROL_NONE));
        CHECK(savedata.joyrumble[player] == 0);
    }
    CHECK(CONTROL_DEFAULT1_FIRE7 == SDL_SCANCODE_C && CONTROL_DEFAULT1_FIRE8 == SDL_SCANCODE_V);
    CHECK(default_keys[SDID_ATTACK5] == SDL_SCANCODE_C && default_keys[SDID_ATTACK6] == SDL_SCANCODE_V);
    CHECK(default_control.settings[SDID_ATTACK5] == SDL_SCANCODE_C);
    CHECK(default_control.settings[SDID_ATTACK6] == SDL_SCANCODE_V);
    CHECK(savedata.keys[0][SDID_JUMP] == SDL_SCANCODE_D);
    CHECK(savedata.keys[0][SDID_SPECIAL] == SDL_SCANCODE_F);
    CHECK(default_keys[SDID_JUMP] == SDL_SCANCODE_D && default_keys[SDID_SPECIAL] == SDL_SCANCODE_F);
    CHECK(default_control.settings[SDID_JUMP] == SDL_SCANCODE_D);
    CHECK(default_control.settings[SDID_SPECIAL] == SDL_SCANCODE_F);
    for(action = 0; action < MAX_BTN_NUM; ++action)
        if(savedata.keys[0][action] != CONTROL_NONE && savedata.keys[0][action] != 0)
            for(other = action + 1; other < MAX_BTN_NUM; ++other)
                CHECK(savedata.keys[0][action] != savedata.keys[0][other]);

    /* Give each player distinct registrations, then observe the actual
     * apply_controls() calls without assuming contiguous attack IDs. */
    for(player = 0; player < MAX_PLAYERS; ++player)
        for(action = 0; action < MAX_BTN_NUM; ++action)
            savedata.keys[player][action] = 1000 + player * 100 + action;
    memset(configured, 0, sizeof(configured));
    apply_controls();
    for(player = 0; player < MAX_PLAYERS; ++player)
        for(action = 0; action < MAX_BTN_NUM; ++action)
            CHECK(configured[player].settings[action] ==
                (action == SDID_ESC ? CONTROL_ESC : savedata.keys[player][action]));

    CHECK(translate_SDID("attack5") == SDID_ATTACK5);
    CHECK(translate_SDID("ATTACK6") == SDID_ATTACK6);
    CHECK(translate_SDID("jump") == SDID_JUMP);
    CHECK(translate_SDID("attack7") == -1);
}

static void binding_swap_contract(void)
{
    int bindings[MAX_BTN_NUM], expected[MAX_BTN_NUM], index;
    for(index = 0; index < MAX_BTN_NUM; ++index) bindings[index] = CONTROL_NONE;
    bindings[SDID_ATTACK] = SDL_SCANCODE_A;
    bindings[SDID_ATTACK5] = SDL_SCANCODE_E;
    bindings[SDID_ATTACK6] = SDL_SCANCODE_R;
    bindings[SDID_ESC] = CONTROL_ESC;

    memcpy(expected, bindings, sizeof(expected));
    expected[SDID_ATTACK5] = SDL_SCANCODE_R;
    expected[SDID_ATTACK6] = SDL_SCANCODE_E;
    safe_set(bindings, SDID_ATTACK5, SDL_SCANCODE_R, SDL_SCANCODE_E);
    CHECK(memcmp(bindings, expected, sizeof(bindings)) == 0);
    expected[SDID_ATTACK] = SDL_SCANCODE_E;
    expected[SDID_ATTACK6] = SDL_SCANCODE_A;
    safe_set(bindings, SDID_ATTACK, SDL_SCANCODE_E, SDL_SCANCODE_A);
    CHECK(memcmp(bindings, expected, sizeof(bindings)) == 0);

    expected[SDID_ATTACK6] = CONTROL_NONE;
    safe_set(bindings, SDID_ATTACK6, CONTROL_NONE, SDL_SCANCODE_A);
    CHECK(memcmp(bindings, expected, sizeof(bindings)) == 0);
    expected[SDID_ATTACK6] = SDL_SCANCODE_R;
    expected[SDID_ATTACK5] = CONTROL_NONE;
    safe_set(bindings, SDID_ATTACK6, SDL_SCANCODE_R, CONTROL_NONE);
    CHECK(memcmp(bindings, expected, sizeof(bindings)) == 0);

    safe_set(bindings, SDID_ESC, SDL_SCANCODE_G, CONTROL_ESC);
    safe_set(bindings, -1, SDL_SCANCODE_G, CONTROL_NONE);
    safe_set(bindings, MAX_BTN_NUM, SDL_SCANCODE_G, CONTROL_NONE);
    CHECK(memcmp(bindings, expected, sizeof(bindings)) == 0);
}

static void special_mapping_contract(void)
{
    const key_mask_t flags[] = {FLAG_ATTACK5, FLAG_ATTACK6};
    const e_ajspecial_config mappings[] = {AJSPECIAL_KEY_ATTACK5, AJSPECIAL_KEY_ATTACK6};
    entity actor = {0};
    int active, button, target;
    self = &actor;
    for(active = 0; active < MAX_PLAYERS; ++active)
    {
        memset(player, 0, sizeof(player));
        actor.playerindex = active;
        actor.stalltime = 77;
        global_config.ajspecial = AJSPECIAL_KEY_SPECIAL;
        player[active].playkeys = FLAG_ATTACK5 | FLAG_ATTACK6;
        special_calls = 0;
        special_result = 1;
        CHECK(player_check_special() == 0);
        CHECK(special_calls == 0 && actor.stalltime == 77);
        CHECK(player[active].playkeys == (FLAG_ATTACK5 | FLAG_ATTACK6));

        player[active].playkeys |= FLAG_SPECIAL;
        CHECK(player_check_special() == 1 && special_calls == 1);
        CHECK(player[active].playkeys == (FLAG_ATTACK5 | FLAG_ATTACK6));

        for(button = 0; button < 2; ++button)
        {
            global_config.ajspecial = mappings[button];
            for(target = 0; target < MAX_PLAYERS; ++target)
                player[target].playkeys = FLAG_ATTACK5 | FLAG_ATTACK6 | FLAG_JUMP;
            actor.stalltime = 77;
            special_calls = 0;
            special_result = 1;
            CHECK(player_check_special() == 1);
            CHECK(special_calls == 1 && actor.stalltime == 0);
            for(target = 0; target < MAX_PLAYERS; ++target)
                CHECK(player[target].playkeys == ((FLAG_ATTACK5 | FLAG_ATTACK6 | FLAG_JUMP)
                    & (target == active ? ~flags[button] : UINT64_MAX)));

            player[active].playkeys |= flags[button];
            actor.stalltime = 77;
            special_calls = 0;
            special_result = 0;
            CHECK(player_check_special() == 0);
            CHECK(special_calls == 1 && actor.stalltime == 77);
            CHECK(player[active].playkeys == (FLAG_ATTACK5 | FLAG_ATTACK6 | FLAG_JUMP));

            player[active].playkeys = flags[button ^ 1];
            special_calls = 0;
            special_result = 1;
            CHECK(player_check_special() == 0 && special_calls == 0);
            CHECK(player[active].playkeys == flags[button ^ 1]);
        }
    }
    self = NULL;
}

static void menu_contract(void)
{
    const int expected[] = {SDID_MOVEUP, SDID_MOVEDOWN, SDID_MOVELEFT, SDID_MOVERIGHT,
        SDID_ATTACK, SDID_ATTACK2, SDID_ATTACK3, SDID_ATTACK4, SDID_ATTACK5, SDID_ATTACK6,
        SDID_JUMP, SDID_SPECIAL, SDID_START, SDID_SCREENSHOT,
        MAX_BTN_NUM, MAX_BTN_NUM + 1, MAX_BTN_NUM + 2, MAX_BTN_NUM + 3};
    int disabled[MAX_BTN_NUM] = {0}, entries[MAX_BTN_NUM + 4];
    int count, row, visible, first, direction;
    disabled[SDID_ESC] = 1;
    count = control_menu_entries(disabled, entries);
    CHECK(count == (int)(sizeof(expected) / sizeof(expected[0])));
    CHECK(memcmp(entries, expected, sizeof(expected)) == 0);
    disabled[SDID_ATTACK5] = 1;
    CHECK(control_menu_entries(disabled, entries) == count - 1);
    for(row = 0; row < count - 1; ++row) CHECK(entries[row] != SDID_ATTACK5);
    for(row = 0; row < MAX_BTN_NUM; ++row) disabled[row] = 1;
    CHECK(control_menu_entries(disabled, entries) == 4);
    for(row = 0; row < 4; ++row) CHECK(entries[row] == MAX_BTN_NUM + row);

    /* Every selectable row, including all footers, remains visible while
     * moving in either direction through a clipped menu. */
    for(visible = 1; visible <= count; ++visible)
        for(direction = -1; direction <= 1; direction += 2)
        {
            first = direction > 0 ? 0 : count - visible;
            for(row = direction > 0 ? 0 : count - 1;
                row >= 0 && row < count; row += direction)
            {
                first = control_menu_scroll_start(first, row, visible, count);
                CHECK(first >= 0 && first <= count - visible);
                CHECK(row >= first && row < first + visible);
                CHECK(control_menu_scroll_start(first, row, visible, count) == first);
            }
        }

    visible = control_menu_visible_rows(240, 12, 18, count);
    CHECK(visible >= 1 && visible < count);
    CHECK(visible * 12 + 18 + 4 * 12 <= 240);
    CHECK(control_menu_visible_rows(1080, 12, 18, count) == count);
    CHECK(control_menu_visible_rows(1, 12, 18, count) == 1);
    CHECK(control_menu_visible_rows(240, 0, 18, count) >= 1);
    first = control_menu_scroll_start(-20, 0, visible, count);
    CHECK(first == 0);
    first = control_menu_scroll_start(count + 20, count - 1, visible, count);
    CHECK(first == count - visible);
}

static void menu_frame(key_mask_t keys, int scan, const char *label)
{
    CHECK(menu_input_count < sizeof(menu_input) / sizeof(menu_input[0]));
    menu_input[menu_input_count].keys = keys;
    menu_input[menu_input_count].scan = scan;
    menu_input[menu_input_count].label = label;
    ++menu_input_count;
}

static void menu_move(key_mask_t direction, int count)
{
    while(count-- > 0) menu_frame(direction, 0, NULL);
}

static void menu_prepare(void)
{
    int active;
    memset(&savedata, 0, sizeof(savedata));
    for(active = 0; active < MAX_PLAYERS; ++active) clearbuttons(active);
    apply_controls();
    save_calls = load_calls = 0;
    menu_input_count = menu_input_next = 0;
    scanned_key = 0;
    selected_label[0] = '\0';
    screen_status = IN_SCREEN_NONE;
    videomodes.hRes = 320;
    videomodes.vRes = 240;
}

static void menu_interaction_contract(void)
{
    s_savedata expected;
    s_playercontrols previous_controls[MAX_PLAYERS];
    int active;

    /* Row 8/9 display Attack5/6, while their stored IDs are appended after
     * Escape. Rebinding through the actual menu must target those stored IDs. */
    menu_prepare();
    savedata.keys[2][SDID_JUMP] = SDL_SCANCODE_J;
    savedata.keys[2][SDID_SPECIAL] = SDL_SCANCODE_S;
    expected = savedata;
    expected.keys[2][SDID_ATTACK5] = SDL_SCANCODE_K;
    expected.keys[2][SDID_ATTACK6] = SDL_SCANCODE_L;
    menu_move(FLAG_MOVEDOWN, 8);
    menu_frame(FLAG_ATTACK, 0, "Attack 5");
    menu_frame(0, SDL_SCANCODE_K, "Attack 5");
    menu_move(FLAG_MOVEDOWN, 1);
    menu_frame(FLAG_ATTACK, 0, "Attack 6");
    menu_frame(0, SDL_SCANCODE_L, "Attack 6");
    menu_move(FLAG_MOVEDOWN, 6);
    menu_frame(FLAG_ATTACK, 0, "OK");
    keyboard_setup(2);
    CHECK(memcmp(&savedata, &expected, sizeof(savedata)) == 0);
    CHECK(memcmp(&stored_settings, &expected, sizeof(savedata)) == 0);
    CHECK(configured[2].settings[SDID_ATTACK5] == SDL_SCANCODE_K);
    CHECK(configured[2].settings[SDID_ATTACK6] == SDL_SCANCODE_L);
    CHECK(configured[2].settings[SDID_JUMP] == SDL_SCANCODE_J);
    CHECK(configured[2].settings[SDID_SPECIAL] == SDL_SCANCODE_S);
    CHECK(save_calls == 2 && load_calls == 0);
    CHECK(screen_status == IN_SCREEN_NONE && bothnewkeys == 0);

    menu_prepare();
    expected = savedata;
    memcpy(previous_controls, configured, sizeof(configured));
    menu_move(FLAG_MOVEDOWN, 8);
    menu_frame(FLAG_ATTACK, 0, "Attack 5");
    menu_frame(0, SDL_SCANCODE_K, "Attack 5");
    menu_move(FLAG_MOVEDOWN, 8);
    menu_frame(FLAG_ATTACK, 0, "Cancel");
    keyboard_setup(0);
    CHECK(memcmp(&savedata, &expected, sizeof(savedata)) == 0);
    CHECK(memcmp(configured, previous_controls, sizeof(configured)) == 0);
    CHECK(save_calls == 1 && load_calls == 1);
    CHECK(screen_status == IN_SCREEN_NONE && bothnewkeys == 0);

    menu_prepare();
    expected = savedata;
    menu_move(FLAG_MOVEDOWN, 8);
    menu_frame(FLAG_ATTACK, 0, "Attack 5");
    menu_frame(0, SDL_SCANCODE_K, "Attack 5");
    menu_move(FLAG_MOVEDOWN, 1);
    menu_frame(FLAG_ATTACK, 0, "Attack 6");
    menu_frame(0, SDL_SCANCODE_L, "Attack 6");
    menu_move(FLAG_MOVEDOWN, 8);
    menu_frame(FLAG_ATTACK, 0, "Default");
    menu_move(FLAG_MOVEUP, 2);
    menu_frame(FLAG_ATTACK, 0, "OK");
    keyboard_setup(0);
    CHECK(memcmp(&savedata, &expected, sizeof(savedata)) == 0);
    CHECK(memcmp(&stored_settings, &expected, sizeof(savedata)) == 0);
    CHECK(configured[0].settings[SDID_ATTACK5] == SDL_SCANCODE_C);
    CHECK(configured[0].settings[SDID_ATTACK6] == SDL_SCANCODE_V);
    CHECK(configured[0].settings[SDID_JUMP] == SDL_SCANCODE_D);
    CHECK(configured[0].settings[SDID_SPECIAL] == SDL_SCANCODE_F);
    CHECK(save_calls == 2 && load_calls == 0);
    for(active = 1; active < MAX_PLAYERS; ++active)
        CHECK(savedata.keys[active][SDID_ATTACK5] == CONTROL_NONE &&
              savedata.keys[active][SDID_ATTACK6] == CONTROL_NONE);
    CHECK(screen_status == IN_SCREEN_NONE && bothnewkeys == 0);
}

int main(void)
{
    command_contract();
    command_matching_contract();
    default_binding_contract();
    binding_swap_contract();
    special_mapping_contract();
    menu_contract();
    menu_interaction_contract();
    printf("Controls authoring passed: %u checks; command parsing and matching, Attack5/6 physical defaults, bindings, optional special mapping and actual menu navigation/save/cancel/default.\n", checks);
    return 0;
}
