/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-29
 * Exercise native entity storage through the production script property APIs.
 * Whole-object comparisons catch writes into adjacent flags, padding and names.
 */
#include <assert.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "scriptcommon.h"
#include "meshmap_events_runtime.h"
#include "meshmap_entity.h"

#undef malloc
#undef calloc
#undef realloc

/*
 * Damon V. Caskey - 2026-12-02
 * Numeric faults terminate the engine before an unsafe operation. Preserve
 * that boundary in this standalone host: print the production diagnostic and
 * abort, so an unexpected fault cannot be mistaken for an ordinary API error.
 */
void borShutdown(int status, const char *format, ...)
{
    va_list arguments;
    (void)status;
    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);
    abort();
}

#define ENTITY_BOOL_FIELDS(X) \
    X(ENTITY_PROPERTY_AI_DISABLE, noaicontrol) \
    X(ENTITY_PROPERTY_ARROW_STATE, arrowon) \
    X(ENTITY_PROPERTY_BLINK, blink) \
    X(ENTITY_PROPERTY_BOSS, boss) \
    X(ENTITY_PROPERTY_CHARGE_STATE, charging) \
    X(ENTITY_PROPERTY_DIE_ON_LANDING, die_on_landing) \
    X(ENTITY_PROPERTY_DROP, drop) \
    X(ENTITY_PROPERTY_EXISTS, exists) \
    X(ENTITY_PROPERTY_FALL_STATE, falling) \
    X(ENTITY_PROPERTY_FREEZE_STATE, frozen) \
    X(ENTITY_PROPERTY_GET_STATE, getting) \
    X(ENTITY_PROPERTY_GRAB_WALK_STATE, grabwalking) \
    X(ENTITY_PROPERTY_IN_PAIN_BACK, inbackpain) \
    X(ENTITY_PROPERTY_JUMP_STATE, jumping) \
    X(ENTITY_PROPERTY_OBSTRUCTED, hitwall) \
    X(ENTITY_PROPERTY_TO_COST, tocost) \
    X(ENTITY_PROPERTY_TURN_STATE, turning) \
    X(ENTITY_PROPERTY_WALK_STATE, walking)

/* Native assignments reproduce the established named setter's bool conversion. */
#define ENTITY_BOOL_NATIVE(property, member) \
    static void assign_##member(entity *object, LONG value) { object->member = value; } \
    static LONG read_##member(const entity *object) { return object->member; }
ENTITY_BOOL_FIELDS(ENTITY_BOOL_NATIVE)
#undef ENTITY_BOOL_NATIVE

typedef struct {
    e_entity_properties property;
    const char *name;
    void (*assign)(entity *, LONG);
    LONG (*read)(const entity *);
} entity_bool_case;

#define ENTITY_BOOL_CASE(property, member) {property, #property, assign_##member, read_##member},
static const entity_bool_case bool_cases[] = {ENTITY_BOOL_FIELDS(ENTITY_BOOL_CASE)};
#undef ENTITY_BOOL_CASE
#define BOOL_CASE_COUNT (sizeof(bool_cases) / sizeof(bool_cases[0]))

#define ENTITY_SIGNED_FIELDS(X) \
    X(ENTITY_PROPERTY_COLORSET_DEFAULT, map) \
    X(ENTITY_PROPERTY_LIFESPAN, lifespancountdown) \
    X(ENTITY_PROPERTY_NOGRAB, nograb) \
    X(ENTITY_PROPERTY_NOGRAB_DEFAULT, nograb_default) \
    X(ENTITY_PROPERTY_PLAYER_INDEX, playerindex) \
    X(ENTITY_PROPERTY_SORT_ID, sortid)
#define ENTITY_UNSIGNED_FIELDS(X) \
    X(ENTITY_PROPERTY_ALTERNATE_IDLE, idlemode) \
    X(ENTITY_PROPERTY_ALTERNATE_WALK, walkmode) \
    X(ENTITY_PROPERTY_ATTACK_ID_OUTGOING, attack_id_outgoing) \
    X(ENTITY_PROPERTY_COLORSET_DYING_HEALTH_1, per1) \
    X(ENTITY_PROPERTY_COLORSET_DYING_HEALTH_2, per2) \
    X(ENTITY_PROPERTY_COLORSET_DYING_INDEX_1, dying) \
    X(ENTITY_PROPERTY_COLORSET_DYING_INDEX_2, dying2) \
    X(ENTITY_PROPERTY_COLORSET_TIME, maptime) \
    X(ENTITY_PROPERTY_COMBO_TIME, combotime) \
    X(ENTITY_PROPERTY_COMMAND_TIME, command_time) \
    X(ENTITY_PROPERTY_ESCAPE_COUNT, escapecount) \
    X(ENTITY_PROPERTY_FREEZE_TIME, freezetime) \
    X(ENTITY_PROPERTY_GUARD_TIME, guardtime) \
    X(ENTITY_PROPERTY_INVINCIBLE_TIME, invinctime) \
    X(ENTITY_PROPERTY_KNOCKDOWN_TIME, knockdowntime) \
    X(ENTITY_PROPERTY_LAST_DAMAGE_TYPE, last_damage_type) \
    X(ENTITY_PROPERTY_MOVE_TIME, nextmove) \
    X(ENTITY_PROPERTY_MP_CHARGE_TIME, mpchargetime) \
    X(ENTITY_PROPERTY_MP_TIME, magictime) \
    X(ENTITY_PROPERTY_NEXT_ATTACK_TIME, nextattack) \
    X(ENTITY_PROPERTY_NEXT_HIT_TIME, next_hit_time) \
    X(ENTITY_PROPERTY_PATH_OBSTRUCTED_WAIT, pathblocked) \
    X(ENTITY_PROPERTY_PAUSE_TIME, pausetime) \
    X(ENTITY_PROPERTY_RELEASE_TIME, releasetime) \
    X(ENTITY_PROPERTY_RISE_ATTACK_DELAY, staydown.riseattack) \
    X(ENTITY_PROPERTY_RISE_ATTACK_TIME, staydown.riseattack_stall) \
    X(ENTITY_PROPERTY_RISE_DELAY, staydown.rise) \
    X(ENTITY_PROPERTY_SEAL_TIME, sealtime) \
    X(ENTITY_PROPERTY_SLEEP_TIME, sleeptime) \
    X(ENTITY_PROPERTY_STALL_TIME, stalltime) \
    X(ENTITY_PROPERTY_THINK_TIME, nextthink) \
    X(ENTITY_PROPERTY_TIMESTAMP, timestamp) \
    X(ENTITY_PROPERTY_TOSS_TIME, toss_time) \
    X(ENTITY_PROPERTY_TURN_TIME, turntime) \
    X(ENTITY_PROPERTY_WAYPOINT_COUNT, numwaypoints)

/* Native 64-bit fields must retain their upper half, signedness and script type. */
#define ENTITY_SIGNED_NATIVE(property, member) \
    static void assign_##property(entity *object, int64_t value) { object->member = value; } \
    static int64_t read_##property(const entity *object) { return object->member; }
#define ENTITY_UNSIGNED_NATIVE(property, member) \
    static void assign_##property(entity *object, uint64_t value) { object->member = value; } \
    static uint64_t read_##property(const entity *object) { return object->member; }
ENTITY_SIGNED_FIELDS(ENTITY_SIGNED_NATIVE)
ENTITY_UNSIGNED_FIELDS(ENTITY_UNSIGNED_NATIVE)
#undef ENTITY_SIGNED_NATIVE
#undef ENTITY_UNSIGNED_NATIVE

typedef struct {
    e_entity_properties property;
    const char *name;
    void (*assign)(entity *, int64_t);
    int64_t (*read)(const entity *);
} entity_signed_case;
typedef struct {
    e_entity_properties property;
    const char *name;
    void (*assign)(entity *, uint64_t);
    uint64_t (*read)(const entity *);
} entity_unsigned_case;
#define ENTITY_WIDE_CASE(property, member) {property, #property, assign_##property, read_##property},
static const entity_signed_case signed_cases[] = {ENTITY_SIGNED_FIELDS(ENTITY_WIDE_CASE)};
static const entity_unsigned_case unsigned_cases[] = {ENTITY_UNSIGNED_FIELDS(ENTITY_WIDE_CASE)};
#undef ENTITY_WIDE_CASE
#define SIGNED_CASE_COUNT (sizeof(signed_cases) / sizeof(signed_cases[0]))
#define UNSIGNED_CASE_COUNT (sizeof(unsigned_cases) / sizeof(unsigned_cases[0]))

static entity tested_entity;
static ScriptVariant arguments[3], result;
static ScriptVariant *argument_pointers[3], *result_pointer;
static unsigned bool_roundtrips, wide_roundtrips, dump_rows, remove_calls, refresh_calls;

/*
 * Damon V. Caskey
 * 2026-11-29
 * Keep the fixture at the script boundary. The terrain callbacks are observed,
 * while their collision/event implementations retain their separate coverage.
 */
void meshmap_events_runtime_remove(entity *object)
{
    assert(object == &tested_entity && object->exists);
    ++remove_calls;
}

void meshmap_events_runtime_refresh(entity *object, unsigned reason)
{
    assert(object == &tested_entity && object->exists);
    assert(reason == MESHMAP_EVENT_REASON_UPDATE);
    ++refresh_calls;
}

int meshmap_entity_drop(entity *object)
{
    (void)object;
    assert(!"Entity property storage tests must not request a terrain drop");
    return 0;
}

void *__wrap_checkAlloc(void *pointer, size_t size, const char *function,
                        const char *file, int line)
{
    (void)size; (void)function; (void)file; (void)line;
    assert(pointer);
    return pointer;
}

static void prepare_property(e_entity_properties property)
{
    unsigned i;
    for(i = 0; i < 3; ++i)
    {
        ScriptVariant_Clear(&arguments[i]);
        argument_pointers[i] = &arguments[i];
    }
    ScriptVariant_Clear(&result);
    result_pointer = &result;
    ScriptVariant_ChangeType(&arguments[0], VT_PTR);
    arguments[0].ptrVal = &tested_entity;
    ScriptVariant_ChangeType(&arguments[1], VT_INTEGER);
    arguments[1].lVal = property;
}

static LONG get_integer(e_entity_properties property)
{
    prepare_property(property);
    assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                      &result_pointer, 2) == S_OK);
    assert(result_pointer == &result && result.vt == VT_INTEGER);
    return result.lVal;
}

static void set_integer(e_entity_properties property, LONG value)
{
    prepare_property(property);
    ScriptVariant_ChangeType(&arguments[2], VT_INTEGER);
    arguments[2].lVal = value;
    assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == S_OK);
}

static void set_decimal(e_entity_properties property, DOUBLE value)
{
    prepare_property(property);
    ScriptVariant_ChangeType(&arguments[2], VT_DECIMAL);
    arguments[2].dblVal = value;
    assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == S_OK);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Retain conspicuous neighboring bytes without reading invalid bool values.
 * Each bool is assigned natively after the padding sentinel is installed.
 */
static void seed_entity(entity *object, LONG flag_value)
{
    unsigned field;
    memset(object, 0xA5, sizeof(*object));
    for(field = 0; field < BOOL_CASE_COUNT; ++field)
        bool_cases[field].assign(object, flag_value);
    object->object_type = OBJECT_TYPE_ENTITY;
    object->attacking = 0x12345678;
    object->inpain = 0x76543210;
    strcpy(object->name, "Preserve neighboring display name");
}

static void check_entity(const entity *expected)
{
    unsigned field;
    assert(memcmp(&tested_entity, expected, sizeof(tested_entity)) == 0);
    for(field = 0; field < BOOL_CASE_COUNT; ++field)
        assert(get_integer(bool_cases[field].property) == bool_cases[field].read(expected));
}

static void check_boolean_properties(void)
{
    static const LONG integers[] = {INT_MIN, -257, -1, 0, 1, 2, 127, 128, 255, 256, INT_MAX};
    static const DOUBLE decimals[] = {-1.75, -0.75, 0.75, 128.75};
    entity baseline, expected;
    unsigned initial, field, value;
    for(initial = 0; initial < 2; ++initial)
    {
        seed_entity(&baseline, initial);
        memcpy(&tested_entity, &baseline, sizeof(tested_entity));
        for(field = 0; field < BOOL_CASE_COUNT; ++field)
            assert(get_integer(bool_cases[field].property) == bool_cases[field].read(&baseline));
        for(field = 0; field < BOOL_CASE_COUNT; ++field)
        {
            for(value = 0; value < sizeof(integers) / sizeof(integers[0]); ++value)
            {
                memcpy(&tested_entity, &baseline, sizeof(tested_entity));
                memcpy(&expected, &baseline, sizeof(expected));
                bool_cases[field].assign(&expected, integers[value]);
                set_integer(bool_cases[field].property, integers[value]);
                check_entity(&expected);
                ++bool_roundtrips;
            }
            for(value = 0; value < sizeof(decimals) / sizeof(decimals[0]); ++value)
            {
                memcpy(&tested_entity, &baseline, sizeof(tested_entity));
                memcpy(&expected, &baseline, sizeof(expected));
                bool_cases[field].assign(&expected, (LONG)decimals[value]);
                set_decimal(bool_cases[field].property, decimals[value]);
                check_entity(&expected);
                ++bool_roundtrips;
            }
        }
    }
}

static void check_regular_integer(void)
{
    entity expected;
    seed_entity(&tested_entity, 1);
    memcpy(&expected, &tested_entity, sizeof(expected));
    expected.attacking = 0x13579BDF;
    set_integer(ENTITY_PROPERTY_ATTACK_STATE, 0x13579BDF);
    assert(get_integer(ENTITY_PROPERTY_ATTACK_STATE) == 0x13579BDF);
    check_entity(&expected);
}

static int64_t get_signed(e_entity_properties property)
{
    prepare_property(property);
    assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                      &result_pointer, 2) == S_OK);
    assert(result_pointer == &result && result.vt == VT_INTEGER64);
    return result.llVal;
}

static uint64_t get_unsigned(e_entity_properties property)
{
    prepare_property(property);
    assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                      &result_pointer, 2) == S_OK);
    assert(result_pointer == &result && result.vt == VT_UINTEGER64);
    return result.ullVal;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Both wide inputs and ordinary script integers must replace the entire native
 * field. Signed sentinels and values above 32 bits expose stale upper bytes.
 */
static void check_wide_properties(void)
{
    static const int64_t signed_values[] = {
        INT64_MIN, -INT64_C(0x123456789AB), -1, 0, 1,
        INT64_C(0x123456789AB), INT64_MAX
    };
    static const uint64_t unsigned_values[] = {
        0, 1, UINT64_C(0x123456789AB), UINT64_C(0xFEDCBA9876543210), UINT64_MAX
    };
    entity baseline, expected;
    unsigned field, value;
    seed_entity(&baseline, 1);
    for(field = 0; field < SIGNED_CASE_COUNT; ++field)
    {
        for(value = 0; value < sizeof(signed_values) / sizeof(signed_values[0]); ++value)
        {
            memcpy(&tested_entity, &baseline, sizeof(tested_entity));
            memcpy(&expected, &baseline, sizeof(expected));
            signed_cases[field].assign(&expected, signed_values[value]);
            prepare_property(signed_cases[field].property);
            ScriptVariant_ChangeType(&arguments[2], VT_INTEGER64);
            arguments[2].llVal = signed_values[value];
            assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == S_OK);
            assert(get_signed(signed_cases[field].property) == signed_cases[field].read(&expected));
            check_entity(&expected);
            ++wide_roundtrips;
        }
        for(value = 0; value < 2; ++value)
        {
            LONG number = value ? -1 : 0;
            memcpy(&tested_entity, &baseline, sizeof(tested_entity));
            memcpy(&expected, &baseline, sizeof(expected));
            signed_cases[field].assign(&expected, number);
            set_integer(signed_cases[field].property, number);
            assert(get_signed(signed_cases[field].property) == number);
            check_entity(&expected);
            ++wide_roundtrips;
        }
    }
    for(field = 0; field < UNSIGNED_CASE_COUNT; ++field)
    {
        for(value = 0; value < sizeof(unsigned_values) / sizeof(unsigned_values[0]); ++value)
        {
            memcpy(&tested_entity, &baseline, sizeof(tested_entity));
            memcpy(&expected, &baseline, sizeof(expected));
            unsigned_cases[field].assign(&expected, unsigned_values[value]);
            prepare_property(unsigned_cases[field].property);
            ScriptVariant_ChangeType(&arguments[2], VT_UINTEGER64);
            arguments[2].ullVal = unsigned_values[value];
            assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == S_OK);
            assert(get_unsigned(unsigned_cases[field].property) == unsigned_cases[field].read(&expected));
            check_entity(&expected);
            ++wide_roundtrips;
        }
        for(value = 0; value < 2; ++value)
        {
            LONG number = value ? 127 : 0;
            memcpy(&tested_entity, &baseline, sizeof(tested_entity));
            memcpy(&expected, &baseline, sizeof(expected));
            unsigned_cases[field].assign(&expected, number);
            set_integer(unsigned_cases[field].property, number);
            assert(get_unsigned(unsigned_cases[field].property) == (uint64_t)number);
            check_entity(&expected);
            ++wide_roundtrips;
        }
    }
}

static void check_pointer_property(void)
{
    entity baseline, expected, overhead;
    entity *values[] = {&overhead, NULL};
    unsigned value;
    seed_entity(&baseline, 1);
    for(value = 0; value < sizeof(values) / sizeof(values[0]); ++value)
    {
        memcpy(&tested_entity, &baseline, sizeof(tested_entity));
        memcpy(&expected, &baseline, sizeof(expected));
        expected.hithead = values[value];
        prepare_property(ENTITY_PROPERTY_OBSTRUCTION_OVERHEAD);
        ScriptVariant_ChangeType(&arguments[2], VT_PTR);
        arguments[2].ptrVal = values[value];
        assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == S_OK);
        prepare_property(ENTITY_PROPERTY_OBSTRUCTION_OVERHEAD);
        assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                          &result_pointer, 2) == S_OK);
        assert(result_pointer == &result && result.vt == VT_PTR && result.ptrVal == values[value]);
        check_entity(&expected);
    }
}

static void check_decimal_property(void)
{
    static const DOUBLE values[] = {-4.25, 0, 17.75};
    entity baseline, expected;
    unsigned value;
    seed_entity(&baseline, 1);
    for(value = 0; value < sizeof(values) / sizeof(values[0]); ++value)
    {
        memcpy(&tested_entity, &baseline, sizeof(tested_entity));
        memcpy(&expected, &baseline, sizeof(expected));
        expected.knockdowncount = values[value];
        set_decimal(ENTITY_PROPERTY_KNOCKDOWN_COUNT, values[value]);
        prepare_property(ENTITY_PROPERTY_KNOCKDOWN_COUNT);
        assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                          &result_pointer, 2) == S_OK);
        assert(result_pointer == &result && result.vt == VT_DECIMAL);
        assert(result.dblVal == (double)expected.knockdowncount);
        check_entity(&expected);
    }
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Existence changes must retain lifecycle notification order and conversion.
 * Nonzero integer256 is true for native bool and must trigger refresh once.
 */
static void check_exists_lifecycle(void)
{
    seed_entity(&tested_entity, 0);
    remove_calls = refresh_calls = 0;
    set_integer(ENTITY_PROPERTY_EXISTS, 256);
    assert(get_integer(ENTITY_PROPERTY_EXISTS) == (bool)256);
    assert(refresh_calls == 1 && remove_calls == 0);
    set_integer(ENTITY_PROPERTY_EXISTS, -1);
    assert(refresh_calls == 1 && remove_calls == 0);
    set_integer(ENTITY_PROPERTY_EXISTS, 0);
    assert(refresh_calls == 1 && remove_calls == 1);
    set_integer(ENTITY_PROPERTY_EXISTS, 0);
    assert(refresh_calls == 1 && remove_calls == 1);
}

/* Require a complete property token so NOGRAB also checks NOGRAB_DEFAULT once. */
static int dump_names_property(const char *line, const char *name)
{
    const char *match = strstr(line, name);
    return match && (match[strlen(name)] == ' ' || match[strlen(name)] == '|');
}

static void check_property_dump(void)
{
    entity expected;
    FILE *capture = tmpfile();
    int saved_stdout;
    unsigned field, found[BOOL_CASE_COUNT] = {0};
    unsigned signed_found[SIGNED_CASE_COUNT] = {0};
    unsigned unsigned_found[UNSIGNED_CASE_COUNT] = {0};
    unsigned pointer_found = 0, decimal_found = 0;
    char line[512];
    assert(capture);
    memset(&tested_entity, 0, sizeof(tested_entity));
    tested_entity.object_type = OBJECT_TYPE_ENTITY;
    for(field = 0; field < BOOL_CASE_COUNT; ++field)
        bool_cases[field].assign(&tested_entity, field % 2);
    for(field = 0; field < SIGNED_CASE_COUNT; ++field)
        signed_cases[field].assign(&tested_entity, -INT64_C(0x123456789AB) + field);
    for(field = 0; field < UNSIGNED_CASE_COUNT; ++field)
        unsigned_cases[field].assign(&tested_entity, UINT64_C(0xFEDCBA9876543210) + field);
    tested_entity.hithead = &tested_entity;
    tested_entity.knockdowncount = 12.5f;
    memcpy(&expected, &tested_entity, sizeof(expected));
    prepare_property(PROPERTY_ACCESS_DUMP);
    assert(fflush(stdout) == 0);
    saved_stdout = dup(STDOUT_FILENO);
    assert(saved_stdout >= 0 && dup2(fileno(capture), STDOUT_FILENO) >= 0);
    assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                      &result_pointer, 2) == S_OK);
    assert(fflush(stdout) == 0 && dup2(saved_stdout, STDOUT_FILENO) >= 0);
    assert(close(saved_stdout) == 0);
    rewind(capture);
    while(fgets(line, sizeof(line), capture))
    {
        for(field = 0; field < BOOL_CASE_COUNT; ++field)
        {
            if(dump_names_property(line, bool_cases[field].name))
            {
                char *column = strrchr(line, '|'), *end;
                long value;
                assert(column && strstr(line, "VT_INTEGER"));
                value = strtol(column + 1, &end, 10);
                assert(end != column + 1 && value == bool_cases[field].read(&expected));
                assert(found[field]++ == 0);
                ++dump_rows;
            }
        }
        for(field = 0; field < SIGNED_CASE_COUNT; ++field)
        {
            if(dump_names_property(line, signed_cases[field].name))
            {
                char *column = strrchr(line, '|'), *end;
                intmax_t value;
                assert(column && strstr(line, "VT_INTEGER64"));
                value = strtoimax(column + 1, &end, 10);
                assert(end != column + 1 && value == signed_cases[field].read(&expected));
                assert(signed_found[field]++ == 0);
                ++dump_rows;
            }
        }
        for(field = 0; field < UNSIGNED_CASE_COUNT; ++field)
        {
            if(dump_names_property(line, unsigned_cases[field].name))
            {
                char *column = strrchr(line, '|'), *end;
                uintmax_t value;
                assert(column && strstr(line, "VT_UINTEGER64"));
                value = strtoumax(column + 1, &end, 10);
                assert(end != column + 1 && value == unsigned_cases[field].read(&expected));
                assert(unsigned_found[field]++ == 0);
                ++dump_rows;
            }
        }
        if(dump_names_property(line, "ENTITY_PROPERTY_OBSTRUCTION_OVERHEAD"))
        {
            char *column = strrchr(line, '|');
            void *value;
            assert(column && strstr(line, "VT_PTR"));
            assert(sscanf(column + 1, "%p", &value) == 1 && value == expected.hithead);
            assert(pointer_found++ == 0);
            ++dump_rows;
        }
        if(dump_names_property(line, "ENTITY_PROPERTY_KNOCKDOWN_COUNT"))
        {
            char *column = strrchr(line, '|'), *end;
            double value;
            assert(column && strstr(line, "VT_DECIMAL"));
            value = strtod(column + 1, &end);
            assert(end != column + 1 && value == expected.knockdowncount);
            assert(decimal_found++ == 0);
            ++dump_rows;
        }
    }
    for(field = 0; field < BOOL_CASE_COUNT; ++field)
        assert(found[field] == 1);
    for(field = 0; field < SIGNED_CASE_COUNT; ++field)
        assert(signed_found[field] == 1);
    for(field = 0; field < UNSIGNED_CASE_COUNT; ++field)
        assert(unsigned_found[field] == 1);
    assert(pointer_found == 1 && decimal_found == 1);
    assert(fclose(capture) == 0);
    check_entity(&expected);
}

int main(void)
{
    assert(BOOL_CASE_COUNT == 18 && SIGNED_CASE_COUNT == 6 && UNSIGNED_CASE_COUNT == 35);
    check_boolean_properties();
    check_regular_integer();
    check_wide_properties();
    check_pointer_property();
    check_decimal_property();
    check_exists_lifecycle();
    check_property_dump();
    assert(bool_roundtrips == 540 && wide_roundtrips == 299 && dump_rows == 61);
    prepare_property(ENTITY_PROPERTY_AI_DISABLE);
    StrCache_Clear();
    printf("entity property script checks passed: %u bool roundtrips across 18 fields, "
           "%u wide integer roundtrips across 41 fields, pointer/decimal properties, "
           "%u dump rows, neighboring storage and integer preservation, existence lifecycle\n",
           bool_roundtrips, wide_roundtrips, dump_rows);
    return 0;
}
