/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-29
 * Exercise full-width binding and global configuration properties through
 * their production script entry points, including diagnostic property dumps.
 */
#include <assert.h>
#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "scriptcommon.h"

/* No indexed defense/offense collections are owned by this fixture. */
int max_attack_types = 0;

typedef HRESULT (*storage_getter)(const ScriptVariant *const *, ScriptVariant **const, const int);
typedef HRESULT (*storage_setter)(ScriptVariant **, ScriptVariant **const, const int);
static unsigned storage_roundtrips;
static unsigned storage_rejections;
static unsigned storage_dumps;
static unsigned storage_fatal_conversions;
static const float *storage_pending_float;
static float storage_previous_float;
static int dc_native_float_fatal_guard(void);
static int dc_simulation_real_fatal_guard(void);

/* The production numeric guard must reach shutdown before its field changes.
 * Child processes isolate the fatal path from the rest of this fixture. */
void borShutdown(int status, const char *format, ...)
{
    va_list arguments;
    int native_guard = dc_simulation_real_fatal_guard();
    if(native_guard < 0)
    {
        native_guard = dc_native_float_fatal_guard();
    }
    (void)status;
    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);
    if(native_guard == 0 || (native_guard < 0 && (!storage_pending_float ||
       memcmp(storage_pending_float, &storage_previous_float, sizeof(storage_previous_float)) != 0)))
    {
        _exit(96);
    }
    _exit(95);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Keep the production allocator guard available without linking game startup.
 */
void *__wrap_checkAlloc(void *pointer, size_t size, const char *function,
                        const char *file, int line)
{
    (void)size; (void)function; (void)file; (void)line;
    assert(pointer);
    return pointer;
}

static uint64_t storage_read(void *object, int property, storage_getter get)
{
    ScriptVariant args[] = {
        {.vt = VT_PTR, .ptrVal = object},
        {.vt = VT_INTEGER, .lVal = property}
    };
    const ScriptVariant *pointers[] = {&args[0], &args[1]};
    ScriptVariant result = {0}, *result_pointer = &result;
    uint64_t value;
    assert(get(pointers, &result_pointer, 2) == S_OK);
    assert(result_pointer == &result && result.vt == VT_UINTEGER64);
    value = result.ullVal;
    ScriptVariant_Clear(&result);
    return value;
}

static void storage_write(void *object, int property, storage_setter set, ScriptVariant value)
{
    ScriptVariant args[] = {
        {.vt = VT_PTR, .ptrVal = object},
        {.vt = VT_INTEGER, .lVal = property},
        value
    };
    ScriptVariant *pointers[] = {&args[0], &args[1], &args[2]};
    ScriptVariant result = {0}, *result_pointer = &result;
    assert(set(pointers, &result_pointer, 3) == S_OK);
    ScriptVariant_Clear(&result);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Every write starts with a nonzero high word. Small replacement values must
 * clear that word, while large values must retain it. Compare the complete
 * structure so ordinary integer fields, other 64-bit fields and padding are
 * preserved throughout each actual script operation.
 */
static void storage_contract(void *object, size_t size, size_t field_offset,
                             int property, storage_getter get, storage_setter set)
{
    static const uint64_t values[] = {
        0, 1, UINT32_MAX, UINT64_C(0x100000000),
        UINT64_C(0x123456789ABCDEF0), UINT64_MAX
    };
    const uint64_t seed = UINT64_C(0xFEDCBA9876543210);
    unsigned char expected[size];
    unsigned i;
    uint64_t value;
    ScriptVariant argument = {0};

    memcpy((unsigned char *)object + field_offset, &seed, sizeof(seed));
    assert(storage_read(object, property, get) == seed);
    for(i = 0; i < sizeof(values) / sizeof(values[0]); ++i)
    {
        memcpy((unsigned char *)object + field_offset, &seed, sizeof(seed));
        memcpy(expected, object, size);
        memcpy(expected + field_offset, &values[i], sizeof(values[i]));
        argument.vt = VT_UINTEGER64;
        argument.ullVal = values[i];
        storage_write(object, property, set, argument);
        assert(memcmp(object, expected, size) == 0);
        assert(storage_read(object, property, get) == values[i]);
        ++storage_roundtrips;
    }

    value = 17;
    memcpy(expected, object, size);
    memcpy(expected + field_offset, &value, sizeof(value));
    argument.vt = VT_INTEGER;
    argument.lVal = (LONG)value;
    storage_write(object, property, set, argument);
    assert(memcmp(object, expected, size) == 0);
    assert(storage_read(object, property, get) == value);
    ++storage_roundtrips;

    value = UINT64_C(4294967311);
    memcpy(expected, object, size);
    memcpy(expected + field_offset, &value, sizeof(value));
    argument.vt = VT_DECIMAL;
    argument.dblVal = 4294967311.75;
    storage_write(object, property, set, argument);
    assert(memcmp(object, expected, size) == 0);
    assert(storage_read(object, property, get) == value);
    ++storage_roundtrips;

    /* Integer-to-unsigned conversion follows C modulo arithmetic. */
    memcpy(expected, object, size);
    value = UINT64_MAX;
    memcpy(expected + field_offset, &value, sizeof(value));
    argument.vt = VT_INTEGER;
    argument.lVal = -1;
    storage_write(object, property, set, argument);
    assert(memcmp(object, expected, size) == 0);
    assert(storage_read(object, property, get) == value);
    ++storage_roundtrips;
}

/*
 * Damon V. Caskey
 * 2026-12-02
 * Rejected property conversion must be visible to native dispatch and
 * leave its complete destination unchanged. Exercise actual union types and
 * storage bounds without allowing a rejected write to look successful.
 */
static void storage_reject(const s_property_access_map *map,
    ScriptVariant *value, const void *storage, size_t size)
{
    unsigned char before[size];
    memcpy(before, storage, size);
    assert(property_access_set_member(NULL, map, value) == E_FAIL);
    assert(memcmp(before, storage, size) == 0);
    ++storage_rejections;
}

static void storage_conversion_contract(void)
{
    struct
    {
        uint64_t first_guard;
        LONG integer;
        void *pointer;
        unsigned char channel;
        bool enabled;
        float decimal;
        char text[MAX_NAME_LEN];
        uint64_t last_guard;
    } storage = {
        .first_guard = UINT64_MAX, .integer = 123, .pointer = NULL,
        .channel = 17, .enabled = false, .decimal = 1.25f,
        .text = "initial", .last_guard = UINT64_C(0x0123456789ABCDEF)
    };
    s_property_access_map map = {
        .config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
        .id_string = "fixture field", .field = &storage.integer, .type = VT_INTEGER
    };
    ScriptVariant value = {.vt = VT_UINTEGER64, .ullVal = UINT64_MAX};
    char full[MAX_NAME_LEN + 1];
    char dynamic_text[8] = "abcdefg", *dynamic = dynamic_text;
    void *pointer_value = &storage;

    storage_reject(&map, &value, &storage, sizeof(storage));
    value.vt = VT_PTR; value.ptrVal = pointer_value;
    storage_reject(&map, &value, &storage, sizeof(storage));
    storage_reject(&map, NULL, &storage, sizeof(storage));
    map.type = VT_INTEGER | VT_DECIMAL;
    storage_reject(&map, &value, &storage, sizeof(storage));

    map.type = VT_PTR; map.field = &storage.pointer;
    value.vt = VT_INTEGER; value.lVal = 1;
    storage_reject(&map, &value, &storage, sizeof(storage));
    value.vt = VT_PTR; value.ptrVal = pointer_value;
    assert(property_access_set_member(NULL, &map, &value) == S_OK);
    assert(storage.pointer == pointer_value);
    value.ptrVal = NULL;
    assert(property_access_set_member(NULL, &map, &value) == S_OK);
    assert(storage.pointer == NULL);

    map.type = VT_INTEGER; map.field = &storage.channel;
    map.config_flags |= PROPERTY_ACCESS_CONFIG_UNSIGNED_BYTE;
    value.vt = VT_INTEGER; value.lVal = -1;
    assert(property_access_set_member(NULL, &map, &value) == S_OK && storage.channel == 255);
    value.lVal = 300;
    assert(property_access_set_member(NULL, &map, &value) == S_OK && storage.channel == 44);
    map.field = &storage.enabled;
    map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BOOLEAN;
    value.lVal = -3;
    assert(property_access_set_member(NULL, &map, &value) == S_OK && storage.enabled == (bool)-3);
    value.lVal = 0;
    assert(property_access_set_member(NULL, &map, &value) == S_OK && storage.enabled == (bool)0);

    map.type = VT_DECIMAL; map.field = &storage.decimal;
    map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
    value.vt = VT_DECIMAL; value.dblVal = (double)FLT_MAX;
    assert(property_access_set_member(NULL, &map, &value) == S_OK && storage.decimal == FLT_MAX);
    value.vt = VT_PTR; value.ptrVal = pointer_value;
    storage_reject(&map, &value, &storage, sizeof(storage));

    map.type = VT_STR; map.field = &storage.text;
    map.config_flags |= PROPERTY_ACCESS_CONFIG_STATIC_LENGTH;
    value.vt = VT_INTEGER; value.lVal = 17;
    storage_reject(&map, &value, &storage, sizeof(storage));
    memset(full, 'x', sizeof(full)); full[MAX_NAME_LEN] = '\0';
    ScriptVariant_Init(&value);
    assert(ScriptVariant_ParseStringConstant(&value, full) == S_OK);
    storage_reject(&map, &value, &storage, sizeof(storage));
    ScriptVariant_Clear(&value);
    full[MAX_NAME_LEN - 1] = '\0';
    assert(ScriptVariant_ParseStringConstant(&value, full) == S_OK);
    assert(property_access_set_member(NULL, &map, &value) == S_OK);
    assert(strcmp(storage.text, full) == 0);
    ScriptVariant_Clear(&value);
    assert(ScriptVariant_ParseStringConstant(&value, "short") == S_OK);
    assert(property_access_set_member(NULL, &map, &value) == S_OK);
    assert(strcmp(storage.text, "short") == 0 && storage.text[MAX_NAME_LEN - 1] == 0);

    map.field = &dynamic; map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
    assert(property_access_set_member(NULL, &map, &value) == S_OK);
    assert(dynamic == dynamic_text && strcmp(dynamic, "short") == 0);
    ScriptVariant_Clear(&value);
    assert(ScriptVariant_ParseStringConstant(&value, "regrowth") == S_OK);
    storage_reject(&map, &value, dynamic_text, sizeof(dynamic_text));
    dynamic = NULL;
    storage_reject(&map, &value, &dynamic, sizeof(dynamic));
    ScriptVariant_Clear(&value);
    assert(storage.first_guard == UINT64_MAX);
    assert(storage.last_guard == UINT64_C(0x0123456789ABCDEF));
}

static void storage_fatal_float_contract(void)
{
    const double values[] = {
        nextafter((double)FLT_MAX, INFINITY), -(double)FLT_MAX * 2.0,
        INFINITY, -INFINITY, NAN
    };
    unsigned index;

    for(index = 0; index < sizeof(values) / sizeof(values[0]); ++index)
    {
        int output[2], status;
        pid_t child;
        char diagnostic[4096];
        size_t used = 0;
        ssize_t count;
        assert(pipe(output) == 0);
        assert(fflush(NULL) == 0);
        child = fork();
        assert(child >= 0);
        if(!child)
        {
            float field = 17.25f;
            s_property_access_map map = {
                .config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
                .id_string = "fixture float", .field = &field, .type = VT_DECIMAL
            };
            ScriptVariant argument = {.vt = VT_DECIMAL, .dblVal = values[index]};
            close(output[0]);
            assert(dup2(output[1], STDERR_FILENO) >= 0);
            close(output[1]);
            storage_pending_float = &field;
            storage_previous_float = field;
            property_access_set_member(NULL, &map, &argument);
            _exit(97);
        }
        close(output[1]);
        while((count = read(output[0], diagnostic + used, sizeof(diagnostic) - used - 1)) > 0)
        {
            used += (size_t)count;
            assert(used < sizeof(diagnostic) - 1);
        }
        diagnostic[used] = '\0';
        assert(count == 0 && close(output[0]) == 0);
        assert(waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status) && WEXITSTATUS(status) == 95);
        assert(strstr(diagnostic, "property float conversion"));
        ++storage_fatal_conversions;
    }
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Capture the production dump rather than formatting a test-side substitute.
 * The printed type and complete unsigned value must agree with getter output.
 */
static void storage_dump(void *object, size_t size, size_t field_offset,
                         const char *property_name, storage_getter get)
{
    const uint64_t expected_value = UINT64_MAX;
    unsigned char expected[size];
    ScriptVariant args[] = {
        {.vt = VT_PTR, .ptrVal = object},
        {.vt = VT_INTEGER, .lVal = PROPERTY_ACCESS_DUMP}
    };
    const ScriptVariant *pointers[] = {&args[0], &args[1]};
    ScriptVariant result = {0}, *result_pointer = &result;
    FILE *capture = tmpfile();
    int saved_stdout, found = 0;
    HRESULT status;
    char line[512];
    assert(capture);
    memcpy((unsigned char *)object + field_offset, &expected_value, sizeof(expected_value));
    memcpy(expected, object, size);
    assert(fflush(stdout) == 0);
    saved_stdout = dup(STDOUT_FILENO);
    assert(saved_stdout >= 0 && dup2(fileno(capture), STDOUT_FILENO) >= 0);
    status = get(pointers, &result_pointer, 2);
    assert(fflush(stdout) == 0 && dup2(saved_stdout, STDOUT_FILENO) >= 0);
    assert(close(saved_stdout) == 0 && status == S_OK);
    rewind(capture);
    while(fgets(line, sizeof(line), capture))
    {
        if(strstr(line, property_name))
        {
            char *column = strrchr(line, '|'), *end;
            unsigned long long value;
            assert(column && strstr(line, "VT_UINTEGER64"));
            value = strtoull(column + 1, &end, 10);
            assert(end != column + 1 && value == expected_value);
            ++found;
        }
    }
    assert(found == 1 && fclose(capture) == 0);
    assert(memcmp(object, expected, size) == 0);
    ScriptVariant_Clear(&result);
    ++storage_dumps;
}

#include "test_native_float_property.inc"
#include "test_simulation_real_property.inc"

int main(void)
{
    s_bind binding = {
        .object_type = OBJECT_TYPE_BIND, .frame = -17, .sortid = 123456789,
        .config = BIND_CONFIG_ANIMATION_DEFINED,
        .offset = {.x = -1001, .y = 223344, .z = 5678}, .meta_tag = -98765
    };
    s_global_config config = {
        .object_type = OBJECT_TYPE_GLOBAL_CONFIG,
        .block_ratio = UINT64_C(0x1122334455667788),
        .showgo = UINT64_C(0x7766554433221100),
        .game_speed = 200, .counter_speed = 100, .grab_stall = 13579,
        .command_time = UINT64_C(0x100000007)
    };
    static const int global_properties[] = {
        GLOBAL_CONFIG_PROPERTY_BLOCK_RATIO, GLOBAL_CONFIG_PROPERTY_SHOW_GO
    };
    static const size_t global_offsets[] = {
        offsetof(s_global_config, block_ratio), offsetof(s_global_config, showgo)
    };
    static const char *const global_names[] = {
        "GLOBAL_CONFIG_PROPERTY_BLOCK_RATIO", "GLOBAL_CONFIG_PROPERTY_SHOW_GO"
    };
    unsigned i;
    storage_contract(&binding, sizeof(binding), offsetof(s_bind, animation),
                     BIND_PROPERTY_ANIMATION_ID, openbor_get_bind_property,
                     openbor_set_bind_property);
    storage_dump(&binding, sizeof(binding), offsetof(s_bind, animation),
                 "BIND_PROPERTY_ANIMATION_ID", openbor_get_bind_property);
    for(i = 0; i < sizeof(global_properties) / sizeof(global_properties[0]); ++i)
    {
        storage_contract(&config, sizeof(config), global_offsets[i], global_properties[i],
                         openbor_get_global_config_property, openbor_set_global_config_property);
        storage_dump(&config, sizeof(config), global_offsets[i], global_names[i],
                     openbor_get_global_config_property);
    }
    storage_conversion_contract();
    storage_fatal_float_contract();
    dc_native_float_property_contract();
    dc_simulation_real_property_contract();
    assert(storage_roundtrips == 27 && storage_rejections == 10 && storage_dumps == 3 && storage_fatal_conversions == 5);
    StrCache_Clear();
    printf("property storage script checks passed: %u full-width roundtrips, "
           "%u rejected writes, %u production dumps, %u fatal float conversions; "
           "%u native float writes, %u native float reads, %u guarded failures in %u environments; "
           "%u simulation writes, %u simulation reads, %u guarded simulation failures, %u axis roundtrips; "
           "binding/global neighbors preserved\n",
           storage_roundtrips, storage_rejections, storage_dumps, storage_fatal_conversions,
           native_property_writes, native_property_reads, native_property_failures, native_property_environments,
           simulation_property_writes, simulation_property_reads, simulation_property_failures, simulation_axis_roundtrips);
    return 0;
}
