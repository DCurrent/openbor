/*
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Exercise binary64 simulation properties beside the retained binary32
 * presentation suite. Byte comparisons expose partial writes and narrowing.
 */
enum
{
    SIMULATION_PROPERTY_STORAGE_SIZE = 23,
    SIMULATION_PROPERTY_FIELD_OFFSET = 3,
    SIMULATION_PROPERTY_PADDING = 0xa7,
    SIMULATION_PROPERTY_FATAL_EXIT = 95,
    SIMULATION_PROPERTY_UNEXPECTED_RETURN = 97,
    SIMULATION_PROPERTY_DIAGNOSTIC_SIZE = 2048
};

typedef struct s_simulation_property_pending
{
    const unsigned char *storage;
    unsigned char previous[SIMULATION_PROPERTY_STORAGE_SIZE];
    const ScriptVariant *source;
    ScriptVariant previous_source;
    uint64_t resource_epoch;
} s_simulation_property_pending;

static const s_simulation_property_pending *simulation_property_pending;
static unsigned simulation_property_writes;
static unsigned simulation_property_reads;
static unsigned simulation_property_failures;
static unsigned simulation_property_environments;
static unsigned simulation_axis_roundtrips;

/*
 * Function: dc_simulation_real_fatal_guard
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Observe rejection before field publication or resource notification.
 * Parameters: None; a child installs its pending write before invoking the API.
 * Returns: One if unchanged, zero if changed, or negative for another fixture.
 */
static int dc_simulation_real_fatal_guard(void)
{
    if(!simulation_property_pending)
    {
        return -1;
    }
    return memcmp(simulation_property_pending->storage,
            simulation_property_pending->previous,
            sizeof(simulation_property_pending->previous)) == 0
        && memcmp(simulation_property_pending->source,
            &simulation_property_pending->previous_source,
            sizeof(simulation_property_pending->previous_source)) == 0
        && entity_checkpoint_resource_epoch() == simulation_property_pending->resource_epoch;
}

/*
 * Function: dc_simulation_real_axis_properties
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Verify historical axis API names access complete binary64 members.
 * Parameters: None.
 * Returns: Nothing; XZ and XYZ string selectors must reach the intended member.
 */
static void dc_simulation_real_axis_properties(void)
{
    const uint64_t bits = UINT64_C(0x4170000004000000);
    int principal;

    /* A string z selector has different integer indices in XZ and XYZ. Check
     * both native layouts, including the adjacent components on each write. */
    for(principal = 0; principal < 2; ++principal)
    {
        s_axis_principal_real axis = {.x = 1, .y = 2, .z = 3}, expected_axis;
        s_axis_plane_lateral_real lateral = {.x = 4, .z = 5}, expected_lateral;
        ScriptVariant arguments[3] = {{.vt = VT_PTR}, {0}, {.vt = VT_DECIMAL}};
        ScriptVariant *pointers[] = {&arguments[0], &arguments[1], &arguments[2]};
        ScriptVariant result = {0}, *output = &result;
        uint64_t result_bits;
        memcpy(&expected_axis, &axis, sizeof(axis));
        memcpy(&expected_lateral, &lateral, sizeof(lateral));
        memcpy(principal ? &expected_axis.z : &expected_lateral.z, &bits, sizeof(bits));
        arguments[0].ptrVal = principal ? (void *)&axis : (void *)&lateral;
        memcpy(&arguments[2].dblVal, &bits, sizeof(bits));
        assert(ScriptVariant_ParseStringConstant(&arguments[1], "z") == S_OK);
        assert((principal ? openbor_set_axis_principal_float_property(pointers, &output, 3)
                          : openbor_set_axis_plane_lateral_float_property(pointers, &output, 3)) == S_OK);
        assert(memcmp(&axis, &expected_axis, sizeof(axis)) == 0);
        assert(memcmp(&lateral, &expected_lateral, sizeof(lateral)) == 0);
        assert((principal ? openbor_get_axis_principal_float_property(pointers, &output, 2)
                          : openbor_get_axis_plane_lateral_float_property(pointers, &output, 2)) == S_OK);
        assert(result.vt == VT_DECIMAL);
        memcpy(&result_bits, &result.dblVal, sizeof(result_bits));
        assert(result_bits == bits);
        ScriptVariant_Clear(&arguments[1]);
        ScriptVariant_Clear(&result);
        ++simulation_axis_roundtrips;
    }
}

/*
 * Function: dc_simulation_real_property_environment
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Preserve all binary64 bits through actual mapped reads and writes.
 * Parameters: None; the host rounding and flushing controls may be hostile.
 * Returns: Nothing; failures terminate this regression fixture.
 */
static void dc_simulation_real_property_environment(void)
{
    static const uint64_t finite_values[] = {
        UINT64_C(0x0000000000000000), UINT64_C(0x8000000000000000),
        UINT64_C(0x0000000000000001), UINT64_C(0x8000000000000001),
        UINT64_C(0x0010000000000000), UINT64_C(0x3ff0000000000001),
        UINT64_C(0x4170000004000000), UINT64_C(0x47efffffe0000001),
        UINT64_C(0x47f0000000000000), UINT64_C(0x7fefffffffffffff),
        UINT64_C(0xffefffffffffffff)
    };
    static const uint64_t nonfinite_values[] = {
        UINT64_C(0x7ff0000000000000), UINT64_C(0xfff0000000000000),
        UINT64_C(0x7ff0000000000001), UINT64_C(0xfff8000000000001)
    };
    unsigned char storage[SIMULATION_PROPERTY_STORAGE_SIZE];
    unsigned char expected[SIMULATION_PROPERTY_STORAGE_SIZE];
    s_property_access_map map = {
        .config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
        .id_string = "unaligned simulation decimal",
        .field = storage + SIMULATION_PROPERTY_FIELD_OFFSET,
        .type = VT_DECIMAL
    };
    s_native_float_test_environment environment = dc_native_float_test_environment();
    size_t index;

    dc_simulation_real_axis_properties();
    dc_native_float_test_environment_unchanged(environment);

    /* Place the field between sentinel bytes at an intentionally unaligned
     * address. Only the complete eight-byte value may change on each write. */
    for(index = 0; index < sizeof(finite_values) / sizeof(finite_values[0]); ++index)
    {
        ScriptVariant source = {.vt = VT_DECIMAL}, result = {0}, previous_source;
        uint64_t result_bits;
        memset(storage, SIMULATION_PROPERTY_PADDING, sizeof(storage));
        memcpy(expected, storage, sizeof(expected));
        memcpy(expected + SIMULATION_PROPERTY_FIELD_OFFSET, &finite_values[index], sizeof(uint64_t));
        memcpy(&source.dblVal, &finite_values[index], sizeof(uint64_t));
        memcpy(&previous_source, &source, sizeof(source));
        assert(property_access_set_member(NULL, &map, &source) == S_OK);
        assert(memcmp(storage, expected, sizeof(storage)) == 0);
        assert(memcmp(&source, &previous_source, sizeof(source)) == 0);
        assert(property_access_get_member(&map, &result) == S_OK && result.vt == VT_DECIMAL);
        memcpy(&result_bits, &result.dblVal, sizeof(result_bits));
        assert(result_bits == finite_values[index]);
        dc_native_float_test_environment_unchanged(environment);
        ++simulation_property_writes;
        ++simulation_property_reads;
    }

    /* Reads are observational, including native nonfinite encodings. They
     * retain NaN payloads without evaluating or quieting a signaling value. */
    for(index = 0; index < sizeof(nonfinite_values) / sizeof(nonfinite_values[0]); ++index)
    {
        ScriptVariant result = {0};
        uint64_t result_bits;
        memcpy(storage + SIMULATION_PROPERTY_FIELD_OFFSET, &nonfinite_values[index], sizeof(uint64_t));
        assert(property_access_get_member(&map, &result) == S_OK && result.vt == VT_DECIMAL);
        memcpy(&result_bits, &result.dblVal, sizeof(result_bits));
        assert(result_bits == nonfinite_values[index]);
        dc_native_float_test_environment_unchanged(environment);
        ++simulation_property_reads;
    }

    /* Rejection must leave both storage and the checkpoint resource epoch
     * unchanged. Child processes allow the real fatal path to execute. */
    for(index = 0; index < sizeof(nonfinite_values) / sizeof(nonfinite_values[0]); ++index)
    {
        int channels[2], status;
        pid_t child;
        char diagnostic[SIMULATION_PROPERTY_DIAGNOSTIC_SIZE];
        size_t used = 0;
        ssize_t count;
        assert(pipe(channels) == 0 && fflush(NULL) == 0);
        child = fork();
        assert(child >= 0);
        if(child == 0)
        {
            ScriptVariant source = {.vt = VT_DECIMAL};
            s_simulation_property_pending pending;
            memset(storage, SIMULATION_PROPERTY_PADDING, sizeof(storage));
            memcpy(&source.dblVal, &nonfinite_values[index], sizeof(uint64_t));
            pending.storage = storage;
            memcpy(pending.previous, storage, sizeof(storage));
            pending.source = &source;
            memcpy(&pending.previous_source, &source, sizeof(source));
            pending.resource_epoch = entity_checkpoint_resource_epoch();
            simulation_property_pending = &pending;
            close(channels[0]);
            assert(dup2(channels[1], STDERR_FILENO) >= 0);
            close(channels[1]);
            property_access_set_member(NULL, &map, &source);
            _exit(SIMULATION_PROPERTY_UNEXPECTED_RETURN);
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
        assert(WIFEXITED(status) && WEXITSTATUS(status) == SIMULATION_PROPERTY_FATAL_EXIT);
        assert(strstr(diagnostic, "property simulation conversion"));
        ++simulation_property_failures;
    }
}

/*
 * Function: dc_simulation_real_property_contract
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Repeat binary64 property publication under each supported host mode.
 * Parameters: None.
 * Returns: Nothing; the inherited floating environment is restored afterward.
 */
static void dc_simulation_real_property_contract(void)
{
    simulation_property_environments = dc_native_float_test_visit_environments(
        dc_simulation_real_property_environment);
    assert(simulation_property_writes == simulation_property_environments * 11);
    assert(simulation_property_reads == simulation_property_environments * 15);
    assert(simulation_property_failures == simulation_property_environments * 4);
    assert(simulation_axis_roundtrips == simulation_property_environments * 2);
}
