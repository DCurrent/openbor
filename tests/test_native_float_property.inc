/*
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Exercise actual mapped property access with independent binary32 answers.
 * Included by the existing native storage fixture so production conversions,
 * resource-write guards, diagnostics, and union storage all remain active.
 */
#define NATIVE_FLOAT_TEST_CHECK(condition, label) do { \
    (void)(label); \
    assert(condition); \
} while(0)

#include "native_float_test_environment.h"
#include "native_float_test_vectors.h"

#define NATIVE_PROPERTY_SENTINEL UINT32_C(0x4a123456)
#define NATIVE_PROPERTY_PADDING 0xa5
#define NATIVE_PROPERTY_UNALIGNED_OFFSET 3
#define NATIVE_PROPERTY_UNALIGNED_SIZE 17
#define NATIVE_PROPERTY_FATAL_EXIT 95
#define NATIVE_PROPERTY_UNEXPECTED_RETURN 97
#define NATIVE_PROPERTY_DIAGNOSTIC_SIZE 4096

typedef struct s_native_property_storage
{
    uint64_t first_guard;
    float value;
    uint64_t last_guard;
} s_native_property_storage;

typedef struct s_native_property_pending
{
    const s_native_property_storage *storage;
    s_native_property_storage previous;
    const ScriptVariant *source;
    ScriptVariant previous_source;
    uint64_t resource_epoch;
} s_native_property_pending;

static const s_native_property_pending *native_property_pending;
static unsigned native_property_writes;
static unsigned native_property_reads;
static unsigned native_property_failures;
static unsigned native_property_environments;

/*
 * Function: dc_native_float_fatal_guard
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Observe an invalid property's complete state at the fatal boundary.
 * Parameters: None; the child process installs its pending write beforehand.
 * Returns: One if unchanged, zero if mutated, or negative for older test cases.
 */
static int dc_native_float_fatal_guard(void)
{
    /* Rejecting a value must not publish bytes, edit the source variant, or
     * notify checkpoint resource ownership that a write already happened. */
    if(!native_property_pending)
    {
        return -1;
    }
    return memcmp(native_property_pending->storage, &native_property_pending->previous,
            sizeof(native_property_pending->previous)) == 0
        && memcmp(native_property_pending->source, &native_property_pending->previous_source,
            sizeof(native_property_pending->previous_source)) == 0
        && entity_checkpoint_resource_epoch() == native_property_pending->resource_epoch;
}

/*
 * Function: dc_native_float_property_read
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Read actual mapped storage and inspect the published variant bits.
 * Parameters: map identifies native storage; expected is the exact wide result.
 * Returns: Nothing; the source storage and host environment must stay unchanged.
 */
static void dc_native_float_property_read(const s_property_access_map *map, uint64_t expected)
{
    ScriptVariant result = {0};
    uint64_t result_bits;
    uint32_t previous, actual;
    s_native_float_test_environment environment = dc_native_float_test_environment();

    /* Compare representations with memcpy, including signaling NaNs and
     * subnormals that host casts could quiet or flush under these settings. */
    memcpy(&previous, map->field, sizeof(previous));
    assert(property_access_get_member(map, &result) == S_OK);
    assert(result.vt == VT_DECIMAL);
    memcpy(&result_bits, &result.dblVal, sizeof(result_bits));
    memcpy(&actual, map->field, sizeof(actual));
    assert(result_bits == expected && actual == previous);
    dc_native_float_test_environment_unchanged(environment);
    ScriptVariant_Clear(&result);
    ++native_property_reads;
}

/*
 * Function: dc_native_float_property_write
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Verify one setter preserves adjacent bytes and its source variant.
 * Parameters: source is the argument; expected_native and expected_wide are
 *             independent native storage and getter answers.
 * Returns: Nothing; both setter and getter must preserve the host environment.
 */
static void dc_native_float_property_write(ScriptVariant *source,
    uint32_t expected_native, uint64_t expected_wide)
{
    s_native_property_storage storage, expected;
    ScriptVariant previous_source;
    s_property_access_map map = {
        .config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
        .id_string = "native float fixture", .field = &storage.value, .type = VT_DECIMAL
    };
    s_native_float_test_environment environment = dc_native_float_test_environment();
    uint32_t sentinel = NATIVE_PROPERTY_SENTINEL;

    /* Initialize padding too: the only permitted publication is four bytes
     * belonging to this float, including when its rounded result is zero. */
    memset(&storage, NATIVE_PROPERTY_PADDING, sizeof(storage));
    memcpy(&storage.value, &sentinel, sizeof(sentinel));
    memcpy(&expected, &storage, sizeof(expected));
    memcpy(&expected.value, &expected_native, sizeof(expected_native));
    memcpy(&previous_source, source, sizeof(previous_source));
    assert(property_access_set_member(NULL, &map, source) == S_OK);
    assert(memcmp(&storage, &expected, sizeof(storage)) == 0);
    assert(memcmp(source, &previous_source, sizeof(previous_source)) == 0);
    dc_native_float_test_environment_unchanged(environment);
    dc_native_float_property_read(&map, expected_wide);
    ++native_property_writes;
}

/*
 * Function: dc_native_float_integer_route
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Verify direct integer-to-binary32 rounding.
 * Parameters: None.
 * Returns: Nothing; midpoint neighbors distinguish direct from double rounding.
 */
static void dc_native_float_integer_route(void)
{
    ScriptVariant source = {0};

    /* Round the original int32 directly to binary32. */
    source.vt = VT_INTEGER;
    source.lVal = INT32_C(16777217);
    dc_native_float_property_write(&source, UINT32_C(0x4b800000), UINT64_C(0x4170000000000000));
    source.lVal = -INT32_C(16777217);
    dc_native_float_property_write(&source, UINT32_C(0xcb800000), UINT64_C(0xc170000000000000));

    /* Damon V. Caskey - 2026-12-05
     * These integers sit one unit above a binary32 halfway magnitude.
     * Round directly to the higher magnitude; an intermediate binary64
     * conversion would lose that unit and incorrectly select the even lower
     * magnitude. The getter must then widen the corrected float exactly. */
    source.vt = VT_INTEGER64;
    source.llVal = INT64_C(0x4000004000000001);
    dc_native_float_property_write(&source, UINT32_C(0x5e800001), UINT64_C(0x43d0000020000000));
    source.llVal = -INT64_C(0x4000004000000001);
    dc_native_float_property_write(&source, UINT32_C(0xde800001), UINT64_C(0xc3d0000020000000));
    source.vt = VT_UINTEGER64;
    source.ullVal = UINT64_C(0x8000008000000001);
    dc_native_float_property_write(&source, UINT32_C(0x5f000001), UINT64_C(0x43e0000020000000));
    source.ullVal = UINT64_MAX;
    dc_native_float_property_write(&source, UINT32_C(0x5f800000), UINT64_C(0x43f0000000000000));
}

/*
 * Function: dc_native_float_unaligned_property
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Check the bridge's byte-copy behavior for packed native owners.
 * Parameters: None.
 * Returns: Nothing; unaligned publication and readback preserve all neighbors.
 */
static void dc_native_float_unaligned_property(void)
{
    unsigned char storage[NATIVE_PROPERTY_UNALIGNED_SIZE];
    unsigned char expected[sizeof(storage)];
    uint32_t native_bits = UINT32_C(1);
    uint64_t wide_bits = UINT64_C(0x36a0000000000000);
    ScriptVariant source = {.vt = VT_DECIMAL};
    s_property_access_map map = {
        .config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
        .id_string = "packed native float", .field = storage + NATIVE_PROPERTY_UNALIGNED_OFFSET,
        .type = VT_DECIMAL
    };
    s_native_float_test_environment environment = dc_native_float_test_environment();

    /* The least subnormal remains nonzero even when host DAZ/FTZ is enabled. */
    memset(storage, NATIVE_PROPERTY_PADDING, sizeof(storage));
    memcpy(expected, storage, sizeof(expected));
    memcpy(expected + NATIVE_PROPERTY_UNALIGNED_OFFSET, &native_bits, sizeof(native_bits));
    memcpy(&source.dblVal, &wide_bits, sizeof(wide_bits));
    assert(property_access_set_member(NULL, &map, &source) == S_OK);
    assert(memcmp(storage, expected, sizeof(storage)) == 0);
    dc_native_float_property_read(&map, wide_bits);
    dc_native_float_test_environment_unchanged(environment);
    ++native_property_writes;
}

/*
 * Function: dc_native_float_property_rejections
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Exercise fatal property conversion without publishing any write.
 * Parameters: None; the current hostile floating environment is inherited.
 * Returns: Nothing; each child must diagnose its exact out-of-contract value.
 */
static void dc_native_float_property_rejections(void)
{
    static const uint64_t sources[] = {
        UINT64_C(0x47efffffe0000001), UINT64_C(0xc7efffffe0000001),
        UINT64_C(0x7fefffffffffffff), UINT64_C(0xffefffffffffffff),
        UINT64_C(0x7ff0000000000000), UINT64_C(0xfff0000000000000),
        UINT64_C(0x7ff0000000000001), UINT64_C(0xfff8000000000001)
    };
    size_t source_index;

    /* A child can reach real fatal diagnostics while the parent continues
     * checking other modes. The shutdown hook verifies the pre-write image. */
    for(source_index = 0; source_index < sizeof(sources) / sizeof(sources[0]); ++source_index)
    {
        int channels[2], status;
        pid_t child;
        char diagnostic[NATIVE_PROPERTY_DIAGNOSTIC_SIZE];
        size_t used = 0;
        ssize_t count;
        assert(pipe(channels) == 0 && fflush(NULL) == 0);
        child = fork();
        assert(child >= 0);
        if(child == 0)
        {
            s_native_property_storage storage;
            ScriptVariant source = {.vt = VT_DECIMAL};
            s_native_property_pending pending;
            s_property_access_map map = {
                .config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
                .id_string = "rejected native float", .field = &storage.value, .type = VT_DECIMAL
            };
            memset(&storage, NATIVE_PROPERTY_PADDING, sizeof(storage));
            memcpy(&source.dblVal, &sources[source_index], sizeof(source.dblVal));
            pending.storage = &storage;
            memcpy(&pending.previous, &storage, sizeof(storage));
            pending.source = &source;
            memcpy(&pending.previous_source, &source, sizeof(source));
            pending.resource_epoch = entity_checkpoint_resource_epoch();
            native_property_pending = &pending;
            close(channels[0]);
            assert(dup2(channels[1], STDERR_FILENO) >= 0);
            close(channels[1]);
            property_access_set_member(NULL, &map, &source);
            _exit(NATIVE_PROPERTY_UNEXPECTED_RETURN);
        }
        close(channels[1]);
        while((count = read(channels[0], diagnostic + used, sizeof(diagnostic) - used - 1)) > 0)
        {
            used += (size_t)count;
            assert(used < sizeof(diagnostic) - 1);
        }
        diagnostic[used] = '\0';
        assert(count == 0 && close(channels[0]) == 0);
        assert(waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status) && WEXITSTATUS(status) == NATIVE_PROPERTY_FATAL_EXIT);
        assert(strstr(diagnostic, "property float conversion"));
        ++native_property_failures;
    }
}

/*
 * Function: dc_native_float_property_environment
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Run real property access against both independent conversion tables.
 * Parameters: None.
 * Returns: Nothing; accepted writes, arbitrary reads, and failures are covered.
 */
static void dc_native_float_property_environment(void)
{
    size_t index;

    /* All accepted finite narrowing cases use the production setter and then
     * getter. Invalid values are tested separately through the fatal path. */
    for(index = 0; index < sizeof(native_narrow_vectors) / sizeof(native_narrow_vectors[0]); ++index)
    {
        const s_native_narrow_vector *vector = &native_narrow_vectors[index];
        ScriptVariant source = {.vt = VT_DECIMAL};
        if(vector->status != NATIVE_FLOAT_OK)
        {
            continue;
        }
        memcpy(&source.dblVal, &vector->source, sizeof(vector->source));
        dc_native_float_property_write(&source, vector->result, vector->widened_result);
    }
    for(index = 0; index < sizeof(native_wide_vectors) / sizeof(native_wide_vectors[0]); ++index)
    {
        const s_native_wide_vector *vector = &native_wide_vectors[index];
        uint32_t storage = vector->source;
        s_property_access_map map = {
            .config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT,
            .id_string = "native float getter", .field = &storage, .type = VT_DECIMAL
        };
        dc_native_float_property_read(&map, vector->result);
    }
    dc_native_float_integer_route();
    dc_native_float_unaligned_property();
    dc_native_float_property_rejections();
}

/*
 * Function: dc_native_float_property_contract
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Repeat the property contract under every supported host setting.
 * Parameters: None.
 * Returns: Nothing; the inherited floating environment is restored afterward.
 */
static void dc_native_float_property_contract(void)
{
    /* Both the raw helper and actual mapped fields must agree under modes
     * capable of changing ordinary casts, comparisons, and subnormal loads. */
    native_property_environments = dc_native_float_test_visit_environments(dc_native_float_property_environment);
    assert(native_property_failures == native_property_environments * 8);
}
