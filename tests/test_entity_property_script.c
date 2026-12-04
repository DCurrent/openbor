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

/* The checkpoint write classifier uses the configured attack-array extent.
 * This fixture has no indexed defense/offense collections. */
int max_attack_types = 0;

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
static unsigned entity_reference_properties;
entity **ent_list;
int ent_list_size;

#include "entity_producer_native_hooks.inc"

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
    /* Damon V. Caskey - 2026-12-02
     * Sentinel bytes still cover neighboring fields, but lifecycle callbacks
     * and checkpoint classifiers require valid traversable owner pointers
     * and an actual pool registration. */
    object->pool_id = 0;
    object->unique_id = UINT64_C(1);
    object->varlist = NULL;
    object->scripts = NULL;
    object->recursive_effect_collection = NULL;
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
    memset(&overhead, 0, sizeof(overhead));
    overhead.pool_id = 1;
    overhead.unique_id = UINT64_C(2);
    overhead.exists = 1;
    assert(entity_pool_set(overhead.pool_id, &overhead));
    assert(entity_pool_begin_lifetime(overhead.pool_id, &overhead, overhead.unique_id));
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
        assert(ScriptVariant_IsEntityReference(&result) == (values[value] != NULL));
        assert(ScriptVariant_IsCheckpointSafeReference(&result));
        check_entity(&expected);
    }
    assert(entity_pool_set(overhead.pool_id, NULL));
}

/*
 * Function: check_decimal_property
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Verify actual simulation property maps retain complete binary64 values.
 * Parameters: None.
 * Returns: Nothing; whole-entity images expose truncated or oversized writes.
 */
static void check_decimal_property(void)
{
    static const DOUBLE values[] = {-4.25, 0, 17.75, 16777216.25, 0x1.0000000000001p0, 0x1p128};
    static const struct
    {
        int property;
        size_t offset;
    } fields[] = {
        {ENTITY_PROPERTY_KNOCKDOWN_COUNT, offsetof(entity, knockdowncount)},
        {ENTITY_PROPERTY_POSITION_X, offsetof(entity, position.x)},
        {ENTITY_PROPERTY_POSITION_Y, offsetof(entity, position.y)},
        {ENTITY_PROPERTY_POSITION_Z, offsetof(entity, position.z)},
        {ENTITY_PROPERTY_VELOCITY_X, offsetof(entity, velocity.x)},
        {ENTITY_PROPERTY_VELOCITY_Y, offsetof(entity, velocity.y)},
        {ENTITY_PROPERTY_VELOCITY_Z, offsetof(entity, velocity.z)},
        {ENTITY_PROPERTY_POSITION_BASE, offsetof(entity, base)},
        {ENTITY_PROPERTY_POSITION_BASE_ALTERNATE, offsetof(entity, altbase)},
        {ENTITY_PROPERTY_DESTINATION_X, offsetof(entity, destx)},
        {ENTITY_PROPERTY_DESTINATION_Z, offsetof(entity, destz)},
        {ENTITY_PROPERTY_JUMP_VELOCITY_X, offsetof(entity, jump.velocity.x)},
        {ENTITY_PROPERTY_JUMP_VELOCITY_Y, offsetof(entity, jump.velocity.y)},
        {ENTITY_PROPERTY_JUMP_VELOCITY_Z, offsetof(entity, jump.velocity.z)},
        {ENTITY_PROPERTY_MOVE_X, offsetof(entity, movex)},
        {ENTITY_PROPERTY_MOVE_Z, offsetof(entity, movez)},
        {ENTITY_PROPERTY_SPEED_MULTIPLIER, offsetof(entity, speedmul)}
    };
    entity baseline, expected;
    size_t field, value;
    seed_entity(&baseline, 1);

    /* Every listed gameplay property must announce and write eight bytes.
     * Values beyond float precision/range expose a stale binary32 map. */
    for(field = 0; field < sizeof(fields) / sizeof(fields[0]); ++field)
    {
        for(value = 0; value < sizeof(values) / sizeof(values[0]); ++value)
        {
            memcpy(&tested_entity, &baseline, sizeof(tested_entity));
            memcpy(&expected, &baseline, sizeof(expected));
            memcpy((unsigned char *)&expected + fields[field].offset, &values[value], sizeof(values[value]));
            set_decimal(fields[field].property, values[value]);
            prepare_property(fields[field].property);
            assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                              &result_pointer, 2) == S_OK);
            assert(result_pointer == &result && result.vt == VT_DECIMAL);
            assert(memcmp(&result.dblVal, &values[value], sizeof(values[value])) == 0);
            check_entity(&expected);
        }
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
    Varlist variables = {0}, local_variables = {0};
    Script context = {0};
    s_scripts scripts = {0};
    ScriptVariant original = {0}, replacement = {0};
    uint64_t previous_lifetime, previous_context_lifetime;

    seed_entity(&tested_entity, 0);
    tested_entity.varlist = &variables;
    tested_entity.scripts = &scripts;
    context.varlist = &local_variables;
    scripts.onpain_script = &context;
    Varlist_Checkpoint_BeginLifetime(&variables);
    Varlist_Checkpoint_BeginLifetime(&local_variables);
    previous_lifetime = variables.checkpoint_lifetime;
    previous_context_lifetime = local_variables.checkpoint_lifetime;
    remove_calls = refresh_calls = 0;
    set_integer(ENTITY_PROPERTY_EXISTS, 256);
    assert(get_integer(ENTITY_PROPERTY_EXISTS) == (bool)256);
    assert(refresh_calls == 1 && remove_calls == 0);
    assert(variables.checkpoint_lifetime != previous_lifetime);
    assert(local_variables.checkpoint_lifetime != previous_context_lifetime);
    assert(ScriptVariant_SetEntity(&original, &tested_entity) == S_OK);
    previous_lifetime = variables.checkpoint_lifetime;
    previous_context_lifetime = local_variables.checkpoint_lifetime;
    set_integer(ENTITY_PROPERTY_EXISTS, -1);
    assert(refresh_calls == 1 && remove_calls == 0);
    assert(variables.checkpoint_lifetime == previous_lifetime);
    assert(local_variables.checkpoint_lifetime == previous_context_lifetime);
    assert(ScriptVariant_ValidateEntityReference(&original));
    set_integer(ENTITY_PROPERTY_EXISTS, 0);
    assert(refresh_calls == 1 && remove_calls == 1);
    assert(variables.checkpoint_lifetime != previous_lifetime);
    assert(local_variables.checkpoint_lifetime != previous_context_lifetime);
    assert(!ScriptVariant_ValidateEntityReference(&original));
    previous_lifetime = variables.checkpoint_lifetime;
    previous_context_lifetime = local_variables.checkpoint_lifetime;
    set_integer(ENTITY_PROPERTY_EXISTS, 0);
    assert(refresh_calls == 1 && remove_calls == 1);
    assert(variables.checkpoint_lifetime == previous_lifetime);
    assert(local_variables.checkpoint_lifetime == previous_context_lifetime);
    set_integer(ENTITY_PROPERTY_EXISTS, 1);
    assert(refresh_calls == 2 && remove_calls == 1);
    assert(variables.checkpoint_lifetime != previous_lifetime);
    assert(local_variables.checkpoint_lifetime != previous_context_lifetime);
    assert(!ScriptVariant_ValidateEntityReference(&original));
    assert(ScriptVariant_SetEntity(&replacement, &tested_entity) == S_OK);
    assert(original.ptrVal == replacement.ptrVal);
    assert(original.entity_ref.unique_id == replacement.entity_ref.unique_id);
    assert(original.entity_ref.lifetime != replacement.entity_ref.lifetime);
    assert(!ScriptVariant_Eq(&original, &replacement)->lVal);
    assert(ScriptVariant_Ne(&original, &replacement)->lVal);
    ScriptVariant_Clear(&original);
    ScriptVariant_Clear(&replacement);
    tested_entity.varlist = NULL;
    tested_entity.scripts = NULL;
}

/*
 * Damon V. Caskey
 * 2026-12-02
 * Exercise the actual entity and bind getter boundaries. Copying a produced
 * value preserves its original identity, including after the same allocation
 * starts another lifetime. Raw resources remain ineligible for checkpoints.
 */
static void check_entity_reference_properties(void)
{
    static const e_entity_properties properties[] = {
        ENTITY_PROPERTY_AI_TARGET_ENTITY, ENTITY_PROPERTY_CHILD,
        ENTITY_PROPERTY_GRAB_TARGET, ENTITY_PROPERTY_LAST_HIT,
        ENTITY_PROPERTY_LINK, ENTITY_PROPERTY_OBSTRUCTION_OVERHEAD,
        ENTITY_PROPERTY_OPPONENT, ENTITY_PROPERTY_OWNER, ENTITY_PROPERTY_PARENT,
        ENTITY_PROPERTY_PLATFORM_LAND, ENTITY_PROPERTY_SPACE_OTHER,
        ENTITY_PROPERTY_WEAPON_ITEM
    };
    entity target = {0};
    ScriptVariant original = {0}, copy = {0};
    s_bind binding = {0};
    unsigned index;
    s_meta_data other_resource = {0};

    seed_entity(&tested_entity, 1);
    target.pool_id = 1;
    target.unique_id = UINT64_C(3);
    target.exists = 1;
    assert(entity_pool_set(target.pool_id, &target));
    assert(entity_pool_begin_lifetime(target.pool_id, &target, target.unique_id));
    for(index = 0; index < sizeof(properties) / sizeof(properties[0]); ++index)
    {
        prepare_property(properties[index]);
        assert(ScriptVariant_SetEntity(&arguments[2], &target) == S_OK);
        assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == S_OK);
        prepare_property(properties[index]);
        assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                          &result_pointer, 2) == S_OK);
        assert(result.vt == VT_PTR && result.ptrVal == &target);
        assert(ScriptVariant_IsEntityReference(&result));
        assert(ScriptVariant_IsCheckpointSafeReference(&result));
        ScriptVariant_Copy(&copy, &result);
        assert(ScriptVariant_Eq(&copy, &result)->lVal);
        assert(copy.entity_ref.lifetime == result.entity_ref.lifetime);
        ++entity_reference_properties;
    }
    ScriptVariant_Copy(&original, &result);
    entity_pool_end_lifetime(target.pool_id, &target);
    assert(!ScriptVariant_IsCheckpointSafeReference(&original));
    assert(!ScriptVariant_ValidateEntityReference(&copy));
    prepare_property(ENTITY_PROPERTY_WEAPON_ITEM);
    assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                      &result_pointer, 2) == E_FAIL);
    assert(entity_pool_begin_lifetime(target.pool_id, &target, target.unique_id));
    prepare_property(ENTITY_PROPERTY_WEAPON_ITEM);
    assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                      &result_pointer, 2) == S_OK);
    assert(ScriptVariant_IsCheckpointSafeReference(&result));
    assert(!ScriptVariant_Eq(&original, &result)->lVal);
    assert(!ScriptVariant_IsCheckpointSafeReference(&copy));

    binding.object_type = OBJECT_TYPE_BIND;
    binding.target = &target;
    prepare_property(ENTITY_PROPERTY_AI_DISABLE);
    arguments[0].ptrVal = &binding;
    arguments[1].lVal = BIND_PROPERTY_TARGET;
    assert(openbor_get_bind_property((const ScriptVariant *const *)argument_pointers,
                                    &result_pointer, 2) == S_OK);
    assert(ScriptVariant_IsCheckpointSafeReference(&result));
    assert(result.ptrVal == &target && ScriptVariant_IsEntityReference(&result));
    entity_pool_end_lifetime(target.pool_id, &target);
    assert(openbor_get_bind_property((const ScriptVariant *const *)argument_pointers,
                                    &result_pointer, 2) == E_FAIL);

    arguments[1].lVal = BIND_PROPERTY_META_DATA;
    binding.meta_data = &other_resource;
    assert(openbor_get_bind_property((const ScriptVariant *const *)argument_pointers,
                                    &result_pointer, 2) == S_OK);
    assert(result.ptrVal == &other_resource && !ScriptVariant_IsEntityReference(&result));
    assert(!ScriptVariant_IsCheckpointSafeReference(&result));
    binding.target = NULL;
    arguments[1].lVal = BIND_PROPERTY_TARGET;
    assert(openbor_get_bind_property((const ScriptVariant *const *)argument_pointers,
                                    &result_pointer, 2) == S_OK);
    assert(result.vt == VT_PTR && !result.ptrVal);
    assert(!ScriptVariant_IsEntityReference(&result));
    assert(ScriptVariant_IsCheckpointSafeReference(&result));
    assert(entity_pool_set(target.pool_id, NULL));
    ScriptVariant_Clear(&original);
    ScriptVariant_Clear(&copy);
}

/* Production getentity retains dormant-slot compatibility without granting
 * a raw saved address a new identity when the same slot becomes active. */
static void check_entity_list_producer(void)
{
    entity *objects[] = {&tested_entity};
    ScriptVariant index = {.vt = VT_INTEGER, .lVal = 0};
    ScriptVariant original = {0}, dormant = {0}, current = {0};
    ScriptVariant *parameters[] = {&index};
    ScriptVariant *output = &current;

    seed_entity(&tested_entity, 1);
    assert(entity_pool_begin_lifetime(0, &tested_entity, tested_entity.unique_id));
    ent_list = objects;
    ent_list_size = 1;
    assert(openbor_getentity(parameters, &output, 1) == S_OK);
    assert(current.ptrVal == &tested_entity && ScriptVariant_IsEntityReference(&current));
    assert(ScriptVariant_IsCheckpointSafeReference(&current));
    ScriptVariant_Copy(&original, &current);

    tested_entity.exists = 0;
    entity_pool_end_lifetime(0, &tested_entity);
    assert(openbor_getentity(parameters, &output, 1) == S_OK);
    assert(current.ptrVal == &tested_entity && !ScriptVariant_IsEntityReference(&current));
    assert(!ScriptVariant_IsCheckpointSafeReference(&current));
    ScriptVariant_Copy(&dormant, &current);
    tested_entity.exists = 1;
    assert(entity_pool_begin_lifetime(0, &tested_entity, tested_entity.unique_id));
    assert(openbor_getentity(parameters, &output, 1) == S_OK);
    assert(ScriptVariant_IsCheckpointSafeReference(&current));
    assert(!ScriptVariant_IsCheckpointSafeReference(&original));
    assert(!ScriptVariant_IsCheckpointSafeReference(&dormant));
    assert(!ScriptVariant_Eq(&original, &current)->lVal);
    assert(!ScriptVariant_Eq(&dormant, &current)->lVal);
    index.lVal = 1;
    assert(openbor_getentity(parameters, &output, 1) == S_OK && current.vt == VT_EMPTY);
    ent_list = NULL;
    ent_list_size = 0;
    ScriptVariant_Clear(&current);
    ScriptVariant_Clear(&original);
    ScriptVariant_Clear(&dormant);
}

/* Damon V. Caskey - 2026-12-02
 * Property tests need genuine registered owners, including initialized list
 * and indexed storage. Stack backing keeps this fixture independent of game
 * startup while preserving the production registration and retirement order. */
static void init_property_varlist(Varlist *owner, List *names, ScriptVariant *size)
{
    memset(owner, 0, sizeof(*owner));
    Varlist_Checkpoint_BeginLifetime(owner);
    owner->magic = varlist_magic;
    List_Init(names);
    owner->list = names;
    ScriptVariant_Init(size);
    ScriptVariant_ChangeType(size, VT_INTEGER);
    size->lVal = 0;
    owner->vars = size;
    Varlist_Checkpoint_Register(owner);
}

static void clear_property_varlist(Varlist *owner)
{
    assert(owner->list->size == 0 && owner->vars->lVal == 0);
    Varlist_Checkpoint_Unregister(owner);
    owner->checkpoint_lifetime = 0;
    ScriptVariant_Clear(owner->vars);
    owner->magic = 0;
    owner->list = NULL;
    owner->vars = NULL;
}

/* Damon V. Caskey - 2026-12-02
 * The public entity container getter stamps identity. Its setter must reject
 * stale or foreign values before changing ownership or retiring any lifetime;
 * repeated use of a valid current owner leaves its identity intact. */
static void check_varlist_reference_properties(void)
{
    Varlist owner = {0};
    List names = {0};
    ScriptVariant size = {0}, saved = {0}, copy = {0}, current = {0};
    ScriptVariant legacy = {.vt = VT_PTR, .ptrVal = &owner};
    uint64_t lifetime;
    size_t registry_count = Varlist_Checkpoint_RegistryCount();

    seed_entity(&tested_entity, 1);
    assert(entity_pool_begin_lifetime(0, &tested_entity, tested_entity.unique_id));
    init_property_varlist(&owner, &names, &size);
    tested_entity.varlist = &owner;
    prepare_property(ENTITY_PROPERTY_ENTVAR_COLLECTION);
    assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                      &result_pointer, 2) == S_OK);
    assert(result.ptrVal == &owner && ScriptVariant_IsVarlistReference(&result));
    assert(!ScriptVariant_IsEntityReference(&result));
    assert(ScriptVariant_IsCheckpointSafeReference(&result));
    ScriptVariant_Copy(&saved, &result);
    ScriptVariant_Copy(&copy, &saved);
    assert(ScriptVariant_GetVarlist(&copy) == &owner);
    assert(ScriptVariant_GetVarlist(&legacy) == &owner);
    assert(!ScriptVariant_IsCheckpointSafeReference(&legacy));

    Varlist_Checkpoint_BeginLifetime(&owner);
    lifetime = owner.checkpoint_lifetime;
    assert(!ScriptVariant_ValidateReference(&saved));
    assert(!ScriptVariant_GetVarlist(&copy));
    prepare_property(ENTITY_PROPERTY_ENTVAR_COLLECTION);
    ScriptVariant_Copy(&arguments[2], &saved);
    assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == E_FAIL);
    assert(tested_entity.varlist == &owner && owner.checkpoint_lifetime == lifetime);

    prepare_property(ENTITY_PROPERTY_ENTVAR_COLLECTION);
    ScriptVariant_ChangeType(&arguments[2], VT_PTR);
    arguments[2].ptrVal = (void *)(uintptr_t)1;
    assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == E_FAIL);
    assert(tested_entity.varlist == &owner && owner.checkpoint_lifetime == lifetime);
    assert(ScriptVariant_SetEntity(&arguments[2], &tested_entity) == S_OK);
    assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == E_FAIL);
    assert(tested_entity.varlist == &owner && owner.checkpoint_lifetime == lifetime);
    ScriptVariant_ChangeType(&arguments[2], VT_INTEGER);
    arguments[2].lVal = 0;
    assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == E_FAIL);
    assert(tested_entity.varlist == &owner && owner.checkpoint_lifetime == lifetime);

    prepare_property(ENTITY_PROPERTY_ENTVAR_COLLECTION);
    assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                      &result_pointer, 2) == S_OK);
    ScriptVariant_Copy(&current, &result);
    assert(!ScriptVariant_Eq(&saved, &current)->lVal);
    ScriptVariant_Copy(&arguments[2], &current);
    assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == S_OK);
    assert(owner.checkpoint_lifetime == lifetime && ScriptVariant_ValidateReference(&current));

    /* Both property entry points reject a container as their entity object. */
    prepare_property(ENTITY_PROPERTY_AI_DISABLE);
    ScriptVariant_Copy(&arguments[0], &current);
    arguments[2].vt = VT_INTEGER;
    arguments[2].lVal = 1;
    assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                      &result_pointer, 2) == E_FAIL);
    result_pointer = &result;
    assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == E_FAIL);
    assert(owner.checkpoint_lifetime == lifetime && tested_entity.varlist == &owner);

    prepare_property(ENTITY_PROPERTY_ENTVAR_COLLECTION);
    assert(ScriptVariant_SetVarlist(&arguments[2], NULL) == S_OK);
    assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == S_OK);
    assert(!tested_entity.varlist && !ScriptVariant_ValidateReference(&current));
    prepare_property(ENTITY_PROPERTY_ENTVAR_COLLECTION);
    assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                      &result_pointer, 2) == S_OK);
    assert(result.vt == VT_PTR && !result.ptrVal && !ScriptVariant_IsVarlistReference(&result));
    assert(ScriptVariant_IsCheckpointSafeReference(&result));

    ScriptVariant_Copy(&arguments[2], &legacy);
    assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == S_OK);
    assert(tested_entity.varlist == &owner && !ScriptVariant_IsVarlistReference(&arguments[2]));
    prepare_property(ENTITY_PROPERTY_ENTVAR_COLLECTION);
    assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                      &result_pointer, 2) == S_OK);
    ScriptVariant_Copy(&current, &result);
    clear_property_varlist(&owner);
    assert(!ScriptVariant_ValidateReference(&current));
    assert(!ScriptVariant_GetVarlist(&legacy));
    prepare_property(ENTITY_PROPERTY_ENTVAR_COLLECTION);
    assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                      &result_pointer, 2) == E_FAIL);

    /* Reinitializing the same address must not revive any retained handle. */
    init_property_varlist(&owner, &names, &size);
    prepare_property(ENTITY_PROPERTY_ENTVAR_COLLECTION);
    assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                      &result_pointer, 2) == S_OK);
    assert(ScriptVariant_IsCheckpointSafeReference(&result));
    assert(!ScriptVariant_Eq(&current, &result)->lVal);
    assert(!ScriptVariant_ValidateReference(&saved) && !ScriptVariant_ValidateReference(&copy));
    assert(!ScriptVariant_ValidateReference(&current));
    assert(!ScriptVariant_IsCheckpointSafeReference(&legacy));

    prepare_property(ENTITY_PROPERTY_AI_DISABLE);
    ScriptVariant_Copy(&arguments[0], &current);
    arguments[2].vt = VT_INTEGER;
    assert(openbor_get_entity_property((const ScriptVariant *const *)argument_pointers,
                                      &result_pointer, 2) == E_FAIL);
    result_pointer = &result;
    assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == E_FAIL);
    tested_entity.varlist = NULL;
    clear_property_varlist(&owner);
    ScriptVariant_Clear(&saved);
    ScriptVariant_Clear(&copy);
    ScriptVariant_Clear(&current);
    assert(Varlist_Checkpoint_RegistryCount() == registry_count);
}

/* Rebinding entity and context containers retires both sides without
 * clearing their ordinary values or relying on shared interpreter ownership. */
static void check_owner_rebinding(void)
{
    Varlist original = {0}, replacement = {0};
    List old_names = {0}, new_names = {0};
    ScriptVariant old_size = {0}, new_size = {0};
    Script old_context = {0}, new_context = {0};
    s_scripts old_scripts = {0}, new_scripts = {0};
    uint64_t old_lifetime, new_lifetime;

    seed_entity(&tested_entity, 1);
    init_property_varlist(&original, &old_names, &old_size);
    init_property_varlist(&replacement, &new_names, &new_size);
    old_lifetime = original.checkpoint_lifetime;
    new_lifetime = replacement.checkpoint_lifetime;
    tested_entity.varlist = &original;
    prepare_property(ENTITY_PROPERTY_ENTVAR_COLLECTION);
    ScriptVariant_ChangeType(&arguments[2], VT_PTR);
    arguments[2].ptrVal = &replacement;
    assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == S_OK);
    assert(tested_entity.varlist == &replacement);
    assert(original.checkpoint_lifetime != old_lifetime);
    assert(replacement.checkpoint_lifetime != new_lifetime);
    old_lifetime = original.checkpoint_lifetime;
    new_lifetime = replacement.checkpoint_lifetime;
    assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == S_OK);
    assert(original.checkpoint_lifetime == old_lifetime);
    assert(replacement.checkpoint_lifetime == new_lifetime);

    old_context.varlist = &original;
    new_context.varlist = &replacement;
    old_scripts.animation_script = &old_context;
    new_scripts.onentitycollision_script = &new_context;
    tested_entity.scripts = &old_scripts;
    prepare_property(ENTITY_PROPERTY_SCRIPT);
    ScriptVariant_ChangeType(&arguments[2], VT_PTR);
    arguments[2].ptrVal = &new_scripts;
    assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == S_OK);
    assert(tested_entity.scripts == &new_scripts);
    assert(original.checkpoint_lifetime != old_lifetime);
    assert(replacement.checkpoint_lifetime != new_lifetime);
    old_lifetime = original.checkpoint_lifetime;
    new_lifetime = replacement.checkpoint_lifetime;
    assert(openbor_set_entity_property(argument_pointers, &result_pointer, 3) == S_OK);
    assert(original.checkpoint_lifetime == old_lifetime);
    assert(replacement.checkpoint_lifetime == new_lifetime);
    tested_entity.varlist = NULL;
    tested_entity.scripts = NULL;
    clear_property_varlist(&original);
    clear_property_varlist(&replacement);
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
    assert(entity_pool_reserve(2));
    assert(entity_pool_set(0, &tested_entity));
    check_boolean_properties();
    check_regular_integer();
    check_wide_properties();
    check_pointer_property();
    check_decimal_property();
    check_exists_lifecycle();
    check_entity_reference_properties();
    check_entity_list_producer();
    check_varlist_reference_properties();
    check_owner_rebinding();
    check_property_dump();
    assert(bool_roundtrips == 540 && wide_roundtrips == 299 && dump_rows == 61);
    prepare_property(ENTITY_PROPERTY_AI_DISABLE);
    StrCache_Clear();
    entity_pool_reset();
    assert(entity_reference_properties == 12);
    printf("entity property script checks passed: %u bool roundtrips across 18 fields, "
           "%u wide integer roundtrips across 41 fields, pointer/decimal properties, "
           "%u dump rows, neighboring storage and integer preservation, existence lifecycle, "
           "%u entity reference properties, bind lifetime, dormant lookup, container references "
           "and owner rebinding\n",
           bool_roundtrips, wide_roundtrips, dump_rows, entity_reference_properties);
    return 0;
}
