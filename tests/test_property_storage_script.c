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
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "scriptcommon.h"

typedef HRESULT (*storage_getter)(const ScriptVariant *const *, ScriptVariant **const, const int);
typedef HRESULT (*storage_setter)(ScriptVariant **, ScriptVariant **const, const int);
static unsigned storage_roundtrips;
static unsigned storage_rejections;
static unsigned storage_dumps;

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

    /* Existing unsigned conversion rejects negatives without a partial write. */
    memcpy(expected, object, size);
    argument.vt = VT_INTEGER;
    argument.lVal = -1;
    storage_write(object, property, set, argument);
    assert(memcmp(object, expected, size) == 0);
    ++storage_rejections;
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
    assert(storage_roundtrips == 24 && storage_rejections == 3 && storage_dumps == 3);
    printf("property storage script checks passed: %u full-width roundtrips, "
           "%u negative-input preservation checks, %u production dumps; "
           "binding/global neighbors preserved\n",
           storage_roundtrips, storage_rejections, storage_dumps);
    return 0;
}
