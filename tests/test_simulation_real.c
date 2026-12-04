/*
 * OpenBOR - http://www.chronocrash.com
 * Copyright (c) OpenBOR Team. All rights reserved. See LICENSE.
 *
 * Damon V. Caskey
 * 2026-12-03
 * Exercise actual native authoring, basemap replacement and delay calculation.
 * Fault injection observes allocation and shutdown without replacing arithmetic.
 */
#include "openbor.h"
#include "NumericText.h"
#include "native_numeric.h"
#include <fenv.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    DC_TEST_ALLOCATION_SLOTS = 32,
    DC_TEST_DIRECTORY_LIMIT = 8,
    DC_TEST_SAMPLE_LIMIT = 256,
    DC_TEST_DIAGNOSTIC_CAPACITY = 1024
};

typedef struct dc_test_allocation
{
    void *pointer;
    size_t bytes;
} dc_test_allocation;

typedef struct dc_test_snapshot
{
    s_level state;
    s_basemap directory[DC_TEST_DIRECTORY_LIMIT];
    unsigned char samples[DC_TEST_DIRECTORY_LIMIT][DC_TEST_SAMPLE_LIMIT * sizeof(simulation_real_t)];
    size_t sample_bytes[DC_TEST_DIRECTORY_LIMIT];
    unsigned live_allocations;
    uint64_t generation;
} dc_test_snapshot;

typedef struct dc_test_basemap_request
{
    int index;
    simulation_real_t x, z, width, depth, minimum, maximum;
    int connection;
} dc_test_basemap_request;

s_level *level;
static s_level dc_stage;
static dc_test_allocation dc_allocations[DC_TEST_ALLOCATION_SLOTS];
static unsigned dc_checks, dc_rejections, dc_allocation_attempts;
static unsigned dc_fail_allocation, dc_live_allocations;
static uint64_t dc_resource_generation;
static jmp_buf dc_shutdown_jump;
static int dc_shutdown_expected;
static char dc_diagnostic[DC_TEST_DIAGNOSTIC_CAPACITY];
static simulation_real_t dc_authoring_destination;

#define DC_CHECK(condition) do { \
    ++dc_checks; \
    if(!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while(0)

void *__real_calloc(size_t count, size_t size);
void __real_free(void *pointer);

/* Damon V. Caskey - 2026-12-03
 * Wrap the real allocator symbol, preserving production safealloc macros and
 * the distinction between fatal safeCalloc and explicitly nullable calloc. */
void *__wrap_calloc(size_t count, size_t size)
{
    void *pointer;
    unsigned slot;
    ++dc_allocation_attempts;
    if(dc_fail_allocation && dc_allocation_attempts == dc_fail_allocation)
    {
        return NULL;
    }
    DC_CHECK(!count || size <= SIZE_MAX / count);
    DC_CHECK(count * size <= DC_TEST_SAMPLE_LIMIT * sizeof(simulation_real_t));
    pointer = __real_calloc(count, size);
    DC_CHECK(pointer != NULL);
    for(slot = 0; slot < DC_TEST_ALLOCATION_SLOTS; ++slot)
    {
        if(!dc_allocations[slot].pointer)
        {
            dc_allocations[slot] = (dc_test_allocation){pointer, count * size};
            ++dc_live_allocations;
            return pointer;
        }
    }
    DC_CHECK(0);
    return NULL;
}

/* Damon V. Caskey - 2026-12-03
 * Track released staging as well as retired live storage. Unknown or duplicate
 * frees are fixture failures before the underlying allocator is touched. */
void __wrap_free(void *pointer)
{
    unsigned slot;
    if(!pointer)
    {
        return;
    }
    for(slot = 0; slot < DC_TEST_ALLOCATION_SLOTS; ++slot)
    {
        if(dc_allocations[slot].pointer == pointer)
        {
            dc_allocations[slot] = (dc_test_allocation){0};
            DC_CHECK(dc_live_allocations > 0);
            --dc_live_allocations;
            __real_free(pointer);
            return;
        }
    }
    DC_CHECK(0);
}

/* Damon V. Caskey - 2026-12-03
 * Trap only expected fatal calls so tests can inspect publication after failure.
 * Unexpected shutdowns retain their diagnostic and fail the whole executable. */
void borShutdown(int status, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(dc_diagnostic, sizeof(dc_diagnostic), format, arguments);
    va_end(arguments);
    DC_CHECK(status != 0);
    if(dc_shutdown_expected)
    {
        ++dc_rejections;
        longjmp(dc_shutdown_jump, 1);
    }
    fprintf(stderr, "Unexpected native shutdown: %s\n", dc_diagnostic);
    exit(1);
}

/* Damon V. Caskey - 2026-12-03
 * Keep the production fatal allocator behavior observable. Staged allocations
 * must bypass this helper to release temporary storage before their own error. */
void *checkAlloc(void *pointer, size_t size, const char *function,
    const char *file, int line)
{
    if(!pointer && size)
    {
        borShutdown(1, "Fatal safe allocation in %s at %s:%d", function, file, line);
    }
    return pointer;
}

/* Damon V. Caskey - 2026-12-03
 * Resource retirement is observable independently of pointer or byte changes. */
void entity_checkpoint_resources_changed(void)
{
    ++dc_resource_generation;
}

#include "simulation_real_production.inc"

/* Damon V. Caskey - 2026-12-03
 * Read exact storage bits without numerical comparison masking signed zero. */
static uint64_t dc_real_bits(simulation_real_t value)
{
    uint64_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

/* Damon V. Caskey - 2026-12-03
 * Obtain the allocator's actual capacity for complete retained-byte snapshots. */
static size_t dc_allocation_bytes(const void *pointer)
{
    unsigned slot;
    for(slot = 0; slot < DC_TEST_ALLOCATION_SLOTS; ++slot)
    {
        if(dc_allocations[slot].pointer == pointer)
        {
            return dc_allocations[slot].bytes;
        }
    }
    DC_CHECK(0);
    return 0;
}

/* Damon V. Caskey - 2026-12-03
 * Dispose the previous scene and ensure no staging allocation was abandoned. */
static void dc_reset_scene(void)
{
    int index;
    dc_fail_allocation = 0;
    for(index = 0; index < dc_stage.numbasemaps; ++index)
    {
        free(dc_stage.basemaps[index].map);
    }
    free(dc_stage.basemaps);
    DC_CHECK(dc_live_allocations == 0);
    memset(&dc_stage, 0, sizeof(dc_stage));
    level = &dc_stage;
    dc_resource_generation = 0;
    dc_allocation_attempts = 0;
}

/* Damon V. Caskey - 2026-12-03
 * Retain directory identity, metadata, all sample bytes and resource generation
 * before a rejected replacement, rather than checking only one selected value. */
static void dc_capture_snapshot(dc_test_snapshot *snapshot)
{
    int index;
    memset(snapshot, 0, sizeof(*snapshot));
    memcpy(&snapshot->state, &dc_stage, sizeof(dc_stage));
    snapshot->live_allocations = dc_live_allocations;
    snapshot->generation = dc_resource_generation;
    DC_CHECK(dc_stage.numbasemaps <= DC_TEST_DIRECTORY_LIMIT);
    for(index = 0; index < dc_stage.numbasemaps; ++index)
    {
        memcpy(&snapshot->directory[index], &dc_stage.basemaps[index], sizeof(s_basemap));
        if(dc_stage.basemaps[index].map)
        {
            size_t bytes = dc_allocation_bytes(dc_stage.basemaps[index].map);
            DC_CHECK(bytes <= sizeof(snapshot->samples[index]));
            snapshot->sample_bytes[index] = bytes;
            memcpy(snapshot->samples[index], dc_stage.basemaps[index].map, bytes);
        }
    }
}

/* Damon V. Caskey - 2026-12-03
 * Invalid authored data must reach the fatal diagnostic before its value can
 * overwrite a destination. Creator-entered input has separate preflight APIs. */
static void dc_expect_rejected_authoring(const char *text)
{
    const simulation_real_t sentinel = 13.75;
    dc_authoring_destination = sentinel;
    dc_diagnostic[0] = '\0';
    dc_shutdown_expected = 1;
    if(setjmp(dc_shutdown_jump) == 0)
    {
        dc_authoring_destination = getValidFloat(text, "data/levels/precision.txt", "gravity");
        DC_CHECK(0);
    }
    dc_shutdown_expected = 0;
    DC_CHECK(dc_authoring_destination == sentinel);
    DC_CHECK(strstr(dc_diagnostic, "data/levels/precision.txt") != NULL);
    DC_CHECK(strstr(dc_diagnostic, "gravity") != NULL);
    DC_CHECK(strstr(dc_diagnostic, text) != NULL);
}

/* Damon V. Caskey - 2026-12-03
 * Compare the retained scene after fatal validation or allocation failure. */
static void dc_assert_snapshot(const dc_test_snapshot *snapshot)
{
    int index;
    DC_CHECK(memcmp(&snapshot->state, &dc_stage, sizeof(dc_stage)) == 0);
    DC_CHECK(dc_resource_generation == snapshot->generation);
    DC_CHECK(dc_live_allocations == snapshot->live_allocations);
    for(index = 0; index < dc_stage.numbasemaps; ++index)
    {
        DC_CHECK(memcmp(&snapshot->directory[index], &dc_stage.basemaps[index],
            sizeof(s_basemap)) == 0);
        if(snapshot->sample_bytes[index])
        {
            DC_CHECK(memcmp(snapshot->samples[index], dc_stage.basemaps[index].map,
                snapshot->sample_bytes[index]) == 0);
        }
    }
}

/* Damon V. Caskey - 2026-12-03
 * Invoke one real failing request and require its diagnostic before inspecting
 * unchanged world state. Expected allocation attempts distinguish validation
 * rejection from a partially allocated replacement. */
static void dc_expect_rejected_basemap(const dc_test_basemap_request *request,
    unsigned failure_ordinal, const char *reason)
{
    dc_test_snapshot snapshot;
    dc_capture_snapshot(&snapshot);
    dc_allocation_attempts = 0;
    dc_fail_allocation = failure_ordinal;
    dc_diagnostic[0] = '\0';
    dc_shutdown_expected = 1;
    if(setjmp(dc_shutdown_jump) == 0)
    {
        generate_basemap(request->index, request->x, request->z,
            request->width, request->depth, request->minimum,
            request->maximum, request->connection);
        DC_CHECK(0);
    }
    dc_shutdown_expected = 0;
    dc_fail_allocation = 0;
    DC_CHECK(strstr(dc_diagnostic, reason) != NULL);
    DC_CHECK(dc_allocation_attempts == failure_ordinal);
    dc_assert_snapshot(&snapshot);
}

/* Damon V. Caskey - 2026-12-03
 * Authoring must reach binary64 directly, retain subnormals and negative zero,
 * and apply percent syntax only after the complete numeric text is accepted. */
static void dc_test_authoring_precision(void)
{
    static const struct
    {
        const char *text;
        uint64_t expected_bits;
    } examples[] = {
        {"16777216.125", UINT64_C(0x4170000002000000)},
        {"1.0000000000000002", UINT64_C(0x3ff0000000000001)},
        {"0.1", UINT64_C(0x3fb999999999999a)},
        {".5", UINT64_C(0x3fe0000000000000)},
        {" 1.25 ", UINT64_C(0x3ff4000000000000)},
        {"4.9406564584124654e-324", UINT64_C(0x0000000000000001)},
        {"2.2250738585072014e-308", UINT64_C(0x0010000000000000)},
        {"1.7976931348623157e308", UINT64_C(0x7fefffffffffffff)},
        {"-0", UINT64_C(0x8000000000000000)},
        {"12.5%", UINT64_C(0x3fc0000000000000)},
        {"-12.5%", UINT64_C(0xbfc0000000000000)},
        {"100.00000000000003%", UINT64_C(0x3ff0000000000001)},
        {"-0%", UINT64_C(0x8000000000000000)},
        {NULL, UINT64_C(0)},
        {"", UINT64_C(0)}
    };
    static const char *const rejected[] = {
        "12oops", "12%oops", "12%%", "%", "nan", "inf", "1e309", "1e-9999"
    };
    size_t index;
    for(index = 0; index < sizeof(examples) / sizeof(examples[0]); ++index)
    {
        DC_CHECK(dc_real_bits(getValidFloat(examples[index].text,
            "data/levels/precision.txt", "gravity")) == examples[index].expected_bits);
    }
    for(index = 0; index < sizeof(rejected) / sizeof(rejected[0]); ++index)
    {
        dc_expect_rejected_authoring(rejected[index]);
    }
}

/* Damon V. Caskey - 2026-12-03
 * Generate real grids, query their heights and resize their allocations. Exact
 * binary fractions expose accidental float storage and row-stride corruption. */
static void dc_test_basemap_precision_and_replacement(void)
{
    const simulation_real_t minimum = 0x1p24 + 0.125;
    const simulation_real_t maximum = 0x1p24 + 0.375;
    static s_meta_data metadata;
    simulation_real_t *previous_samples;
    uintptr_t previous_sample_address;
    size_t column, row, count;
    unsigned generation;

    dc_reset_scene();
    generate_basemap(0, 10.0, 22.0, 3.0, 2.0, minimum, maximum, 0);
    DC_CHECK(level->numbasemaps == 1 && dc_resource_generation == 1);
    DC_CHECK(level->basemaps[0].position.x == 10 && level->basemaps[0].position.z == 20);
    for(row = 0; row < 2; ++row)
    {
        DC_CHECK(check_basemap(10, 20 + (int)row) == minimum);
        DC_CHECK(check_basemap(11, 20 + (int)row) == minimum + 0.125);
        DC_CHECK(check_basemap(12, 20 + (int)row) == maximum);
        DC_CHECK(check_basemap_index(12, 20 + (int)row) == 0);
    }
    DC_CHECK(check_basemap_index(13, 20) == -1);

    /* Growing an existing grid must replace its allocation and retain its
     * owner metadata. Touch every cell so sanitizers cover the widened stride. */
    level->basemaps[0].meta_data = &metadata;
    level->basemaps[0].meta_tag = 73;
    previous_sample_address = (uintptr_t)level->basemaps[0].map;
    generate_basemap(0, -3.75, 4.75, 7.0, 3.0, minimum, maximum, 0);
    DC_CHECK((uintptr_t)level->basemaps[0].map != previous_sample_address);
    DC_CHECK(level->basemaps[0].meta_data == &metadata && level->basemaps[0].meta_tag == 73);
    DC_CHECK(level->basemaps[0].position.x == -3 && level->basemaps[0].position.z == 1);
    DC_CHECK(dc_resource_generation == 2 && dc_live_allocations == 2);
    for(row = 0; row < 3; ++row)
    {
        DC_CHECK(level->basemaps[0].map[row * 7] == minimum);
        DC_CHECK(level->basemaps[0].map[row * 7 + 6] == maximum);
        for(column = 0; column < 7; ++column)
        {
            DC_CHECK(isfinite(level->basemaps[0].map[row * 7 + column]));
            DC_CHECK(check_basemap(-3 + (int)column, 1 + (int)row)
                == level->basemaps[0].map[row * 7 + column]);
        }
    }

    /* Sparse directory growth initializes intervening entries without changing
     * the prior grid's storage; later replacement can safely shrink it again. */
    previous_samples = level->basemaps[0].map;
    generate_basemap(3, 100.0, 102.0, 2.0, 2.0, maximum, minimum, 0);
    DC_CHECK(level->numbasemaps == 4 && level->basemaps[0].map == previous_samples);
    DC_CHECK(level->basemaps[1].map == NULL && level->basemaps[2].map == NULL);
    DC_CHECK(check_basemap(100, 100) == maximum && check_basemap(101, 100) == minimum);
    DC_CHECK(check_basemap_index(101, 100) == 3);
    generation = (unsigned)dc_resource_generation;
    feclearexcept(FE_ALL_EXCEPT);
    generate_basemap(0, 0.0, 2.0, 1.0, 2.0, minimum, maximum, 0);
    DC_CHECK((fetestexcept(FE_DIVBYZERO | FE_INVALID)) == 0);
    DC_CHECK(check_basemap(0, 0) == maximum && check_basemap(0, 1) == maximum);
    DC_CHECK(dc_resource_generation == generation + 1);

    /* Either zero dimension describes an empty grid. Opposite extreme heights
     * cannot trigger an unused slope calculation or create a phantom surface. */
    generate_basemap(0, 0.0, 0.0, 4.0, 0.0, -DBL_MAX, DBL_MAX, 0);
    count = dc_allocation_bytes(level->basemaps[0].map) / sizeof(simulation_real_t);
    for(column = 0; column < count; ++column)
    {
        DC_CHECK(level->basemaps[0].map[column] == 0.0);
    }
    DC_CHECK(check_basemap_index(0, 0) == -1);
    generate_basemap(0, 0.0, 0.0, 0.0, 4.0, -DBL_MAX, DBL_MAX, 0);
    count = dc_allocation_bytes(level->basemaps[0].map) / sizeof(simulation_real_t);
    for(column = 0; column < count; ++column)
    {
        DC_CHECK(level->basemaps[0].map[column] == 0.0);
    }
    DC_CHECK(check_basemap_index(0, -1) == -1);

    /* Valid grids can end one past INT_MAX. Native queries must not overflow
     * their bound sums when testing the last addressable world coordinate. */
    generate_basemap(0, INT_MAX, (simulation_real_t)INT_MAX + 1.0,
        1.0, 1.0, minimum, maximum, 0);
    DC_CHECK(check_basemap(INT_MAX, INT_MAX) == maximum);
    DC_CHECK(check_basemap_index(INT_MAX, INT_MAX) == 0);
    generate_basemap(0, INT_MIN, (simulation_real_t)INT_MIN + 1.0,
        1.0, 1.0, minimum, maximum, 0);
    DC_CHECK(check_basemap(INT_MIN, INT_MIN) == maximum);
    DC_CHECK(check_basemap_index(INT_MIN, INT_MIN) == 0);
}

/* Damon V. Caskey - 2026-12-03
 * Reject malformed dimensions, origins, footprint/size overflow and failed
 * allocations before any live grid or checkpoint resource identity changes. */
static void dc_test_basemap_failure_atomicity(void)
{
    static const struct
    {
        dc_test_basemap_request request;
        const char *reason;
    } invalid[] = {
        {{-1, 0, 2, 2, 2, 1, 2, 0}, "index"},
        {{INT_MAX, 0, 2, 2, 2, 1, 2, 0}, "index"},
        {{0, 0, 2, -1, 2, 1, 2, 0}, "dimensions"},
        {{0, 0, 2, 2, -1, 1, 2, 0}, "dimensions"},
        {{0, 0, 2, 1.5, 2, 1, 2, 0}, "dimensions"},
        {{0, 0, 2, 2, 1.5, 1, 2, 0}, "dimensions"},
        {{0, 0, 2, NAN, 2, 1, 2, 0}, "dimensions"},
        {{0, 0, 2, 2, INFINITY, 1, 2, 0}, "dimensions"},
        {{0, 0, 2, (double)INT_MAX + 1, 2, 1, 2, 0}, "dimensions"},
        {{0, 0, 2, 2, (double)INT_MAX + 1, 1, 2, 0}, "dimensions"},
        {{0, NAN, 2, 2, 2, 1, 2, 0}, "origin"},
        {{0, 0, INFINITY, 2, 2, 1, 2, 0}, "origin"},
        {{0, (double)INT_MAX + 1, 2, 2, 2, 1, 2, 0}, "origin"},
        {{0, (double)INT_MIN - 1, 2, 2, 2, 1, 2, 0}, "origin"},
        {{0, 0, INT_MIN, 2, 2, 1, 2, 0}, "origin"},
        {{0, INT_MAX, 2, 2, 2, 1, 2, 0}, "footprint"},
        {{0, 0, (double)INT_MAX + 2, 2, 2, 1, 2, 0}, "footprint"},
        {{0, 0, 2, 2, 2, NAN, 2, 0}, "finite"},
        {{0, 0, 2, 2, 2, 1, INFINITY, 0}, "finite"},
        {{0, 0, 2, 2, 2, -DBL_MAX, DBL_MAX, 0}, "height difference"},
        {{0, 0, 0, INT_MAX, INT_MAX, 1, 2, 0}, "allocation size"}
    };
    dc_test_basemap_request replacement = {0, -10, 8, 7, 3, 0x1p24 + 0.125, 0x1p24 + 0.375, 0};
    size_t index;
    dc_reset_scene();
    generate_basemap(0, 1, 3, 3, 2, 0x1p24 + 0.125, 0x1p24 + 0.375, 0);
    level->basemaps[0].meta_tag = 91;
    for(index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index)
    {
        dc_expect_rejected_basemap(&invalid[index].request, 0, invalid[index].reason);
    }

    /* Existing-grid replacement has one staging allocation. Directory growth
     * has two; failure at its second allocation must release staged samples. */
    dc_expect_rejected_basemap(&replacement, 1, "height samples");
    replacement.index = 3;
    dc_expect_rejected_basemap(&replacement, 1, "height samples");
    dc_expect_rejected_basemap(&replacement, 2, "grid entries");
    level = NULL;
    dc_expect_rejected_basemap(&replacement, 0, "invalid level");
    level = &dc_stage;
}

/* Damon V. Caskey - 2026-12-03
 * Binary64 enhanced-delay factors must survive calculation while integer
 * behavior flags, exclusions, signed caps and finite output bounds persist. */
static void dc_test_enhanced_delay(void)
{
    static const uint64_t flags[] = {
        0, DELAY_FLAG_INFINITE, UINT64_C(1) << 40, DELAY_BEHAVIOR_MASK
    };
    entity subject = {0};
    s_anim animation = {0};
    uint64_t delays[1];
    size_t index;
    subject.animation = &animation;
    animation.delay = delays;
    for(index = 0; index < sizeof(flags) / sizeof(flags[0]); ++index)
    {
        subject.modeldata.edelay = (s_edelay){
            .cap = {.min = 0, .max = INT64_MAX},
            .factor = 1.0 + 0x1p-24,
            .modifier = 0,
            .range = {.min = 0, .max = INT64_MAX}
        };
        delays[0] = flags[index] | (UINT64_C(1) << 24);
        DC_CHECK(calculate_edelay(&subject, 0) == (flags[index] | ((UINT64_C(1) << 24) + 1)));

        subject.modeldata.edelay.factor = 0.5;
        subject.modeldata.edelay.modifier = 1;
        delays[0] = flags[index] | 3;
        DC_CHECK(calculate_edelay(&subject, 0) == (flags[index] | 2));
        subject.modeldata.edelay.cap.min = 7;
        DC_CHECK(calculate_edelay(&subject, 0) == (flags[index] | 7));
        subject.modeldata.edelay.cap.min = 0;
        subject.modeldata.edelay.cap.max = 23;
        subject.modeldata.edelay.factor = 100.0;
        DC_CHECK(calculate_edelay(&subject, 0) == (flags[index] | 23));
        subject.modeldata.edelay.factor = -1.0;
        subject.modeldata.edelay.modifier = 0;
        subject.modeldata.edelay.cap.min = -100;
        DC_CHECK(calculate_edelay(&subject, 0) == flags[index]);

        /* Exempt frames retain their original delay even with a different
         * factor. Non-number factors preserve the same established fallback. */
        subject.modeldata.edelay.range.min = 5;
        DC_CHECK(calculate_edelay(&subject, 0) == delays[0]);
        subject.modeldata.edelay.range.min = 0;
        subject.modeldata.edelay.range.max = -1;
        DC_CHECK(calculate_edelay(&subject, 0) == delays[0]);
        subject.modeldata.edelay.range.max = INT64_MAX;
        subject.modeldata.edelay.factor = NAN;
        DC_CHECK(calculate_edelay(&subject, 0) == delays[0]);

        /* Saturation never invents behavior bits or the infinite flag. */
        subject.modeldata.edelay.factor = DBL_MAX;
        subject.modeldata.edelay.cap.max = INT64_MAX;
        DC_CHECK(calculate_edelay(&subject, 0) == (flags[index] | DELAY_FINITE_MAX));
        subject.modeldata.edelay.factor = 1.0;
        subject.modeldata.edelay.modifier = INT64_MAX;
        DC_CHECK(calculate_edelay(&subject, 0) == (flags[index] | DELAY_FINITE_MAX));
    }
}

/* Damon V. Caskey - 2026-12-03
 * Run the real native functions inside their required floating-point profile,
 * then verify that every test-owned allocation was released before returning. */
int main(void)
{
    s_native_numeric_scope numeric_scope = {0};
    DC_CHECK(native_numeric_scope_begin(&numeric_scope));
    dc_test_authoring_precision();
    dc_test_basemap_precision_and_replacement();
    dc_test_basemap_failure_atomicity();
    dc_test_enhanced_delay();
    dc_reset_scene();
    level = NULL;
    DC_CHECK(native_numeric_scope_end(&numeric_scope));
    printf("native simulation binary64: %u checks, %u fatal guards, direct authoring, staged basemaps and bounded delays passed\n",
        dc_checks, dc_rejections);
    return 0;
}
