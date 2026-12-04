/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Exercise production RNG nodes, including legacy sequences and registry
 * failure boundaries. Including the implementation exposes only private
 * allocator and identity limits to this fixture, without engine test hooks.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks, allocation_calls, live_allocations;
static unsigned allocation_failure_at;
static int fail_next_allocation;

#define CHECK(condition) do { ++checks; assert(condition); } while(0)

static int fixture_allocation_fails(void)
{
    ++allocation_calls;
    if(fail_next_allocation)
    {
        fail_next_allocation = 0;
        return 1;
    }
    return allocation_failure_at && allocation_calls == allocation_failure_at;
}

static void *fixture_malloc(size_t size)
{
    void *result;
    if(fixture_allocation_fails()) return NULL;
    CHECK(size != 0);
    result = malloc(size);
    if(result) ++live_allocations;
    return result;
}

static void *fixture_realloc(void *pointer, size_t size)
{
    void *result;
    int newly_allocated = pointer == NULL;
    if(fixture_allocation_fails()) return NULL;
    CHECK(size != 0);
    result = realloc(pointer, size);
    if(result && newly_allocated) ++live_allocations;
    return result;
}

static void fixture_free(void *pointer)
{
    if(pointer)
    {
        CHECK(live_allocations > 0);
        --live_allocations;
    }
    free(pointer);
}

#define malloc fixture_malloc
#define realloc fixture_realloc
#define free fixture_free
#include "../engine/source/randlib/rand32.c"
#undef free
#undef realloc
#undef malloc

static uint64_t state_of(uint64_t id)
{
    uint64_t state = UINT64_C(0xbad);
    CHECK(random_node_get_state(id, &state));
    return state;
}

static uint32_t next_of(uint64_t id)
{
    uint32_t value = UINT32_C(0xbad);
    CHECK(random_node_next(id, &value));
    return value;
}

/* Fixed vectors preserve the old generator's unsigned wrap and rotation
 * semantics. Expected values are constants, not a second implementation
 * of the production algorithm executed beside the function under test. */
static void legacy_vector_contract(void)
{
    static const struct
    {
        uint64_t initial;
        uint32_t values[6];
        uint64_t final;
    } vectors[] =
    {
        {UINT64_C(0),
         {UINT32_C(0x36c78ce9), UINT32_C(0x48e34a73), UINT32_C(0x5c4abdf6),
          UINT32_C(0x23bcc27a), UINT32_C(0x3f95b091), UINT32_C(0xdbc9807b)},
         UINT64_C(0x81a8dbc9807b3b00)},
        {UINT64_C(1),
         {UINT32_C(0x5e857ece), UINT32_C(0xa54ea3fc), UINT32_C(0x83cb7d8a),
          UINT32_C(0xf9632129), UINT32_C(0x9df62a3d), UINT32_C(0x4ffc8c11)},
         UINT64_C(0x2c464ffc8c11bd00)},
        {UINT64_C(1234567890),
         {UINT32_C(0x7c81c8c2), UINT32_C(0xbd872a4d), UINT32_C(0xa338ee02),
          UINT32_C(0x0f646367), UINT32_C(0xa9635d91), UINT32_C(0x76820916)},
         UINT64_C(0xb7dd76820916c500)},
        {UINT64_C(0x8000000000000000),
         {UINT32_C(0x36c78ce9), UINT32_C(0x48e34a73), UINT32_C(0x5c4abdf6),
          UINT32_C(0x23bcc27a), UINT32_C(0x3f95b091), UINT32_C(0xdbc9807b)},
         UINT64_C(0x81a8dbc9807b3b00)},
        {UINT64_MAX,
         {UINT32_C(0x2e97c15b), UINT32_C(0x0683df85), UINT32_C(0xdc561540),
          UINT32_C(0x83396ce1), UINT32_C(0xc1f30cab), UINT32_C(0x1f6468c4)},
         UINT64_C(0xaec61f6468c47500)}
    };
    size_t vector, draw;

    CHECK(RANDOM_NODE_NONE == 0 && RANDOM_NODE_GAMEPLAY == 1 && RANDOM_NODE_AUDIO == 2);
    CHECK(RANDOM_NODE_DEFAULT_SEED == UINT64_C(1234567890));
    CHECK(state_of(RANDOM_NODE_GAMEPLAY) == RANDOM_NODE_DEFAULT_SEED);
    CHECK(state_of(RANDOM_NODE_AUDIO) == RANDOM_NODE_DEFAULT_SEED);
    for(vector = 0; vector < sizeof(vectors) / sizeof(vectors[0]); ++vector)
    {
        uint64_t id = random_node_create(vectors[vector].initial);
        CHECK(id > RANDOM_NODE_AUDIO);
        srand32(vectors[vector].initial);
        CHECK(random_node_set_state(RANDOM_NODE_AUDIO, vectors[vector].initial));
        for(draw = 0; draw < 6; ++draw)
        {
            CHECK(rand32() == vectors[vector].values[draw]);
            CHECK(next_of(id) == vectors[vector].values[draw]);
            CHECK(next_of(RANDOM_NODE_AUDIO) == vectors[vector].values[draw]);
        }
        CHECK(getseed() == vectors[vector].final && seed == vectors[vector].final);
        CHECK(state_of(id) == vectors[vector].final);
        CHECK(state_of(RANDOM_NODE_AUDIO) == vectors[vector].final);
        CHECK(random_node_destroy(id));
    }
    random_node_clear_dynamic();
}

static void independent_continuation_contract(void)
{
    uint64_t first = random_node_create(UINT64_C(0xfedcba9876543210));
    uint64_t second = random_node_create(UINT64_C(0xfedcba9876543210));
    uint64_t noise = random_node_create(UINT64_C(17));
    uint32_t expected[48], repeated[24];
    uint64_t end, continuation, repeated_end, audio, unrelated;
    size_t index;

    CHECK(first && second && noise && first != second && second != noise);
    for(index = 0; index < 48; ++index) expected[index] = next_of(first);
    end = state_of(first);
    for(index = 0; index < 48; ++index)
    {
        (void)rand32();
        (void)next_of(RANDOM_NODE_AUDIO);
        (void)next_of(noise);
        if(index % 3 == 0) CHECK(random_node_set_state(noise, index));
        CHECK(next_of(second) == expected[index]);
    }
    CHECK(state_of(first) == end && state_of(second) == end);

    continuation = state_of(second);
    for(index = 0; index < 24; ++index) repeated[index] = next_of(second);
    repeated_end = state_of(second);
    CHECK(random_node_set_state(second, continuation));
    for(index = 0; index < 24; ++index) CHECK(next_of(second) == repeated[index]);
    CHECK(state_of(second) == repeated_end);

    audio = state_of(RANDOM_NODE_AUDIO);
    unrelated = state_of(noise);
    seed = UINT64_C(0xf000000000000023);
    CHECK(getseed() == seed && state_of(RANDOM_NODE_GAMEPLAY) == seed);
    CHECK(random_node_set_state(RANDOM_NODE_GAMEPLAY, UINT64_MAX));
    CHECK(seed == UINT64_MAX && getseed() == UINT64_MAX);
    CHECK(next_of(RANDOM_NODE_GAMEPLAY) == UINT32_C(0x2e97c15b));
    CHECK(rand32() == UINT32_C(0x0683df85));
    srand32(RANDOM_NODE_DEFAULT_SEED);
    CHECK(state_of(RANDOM_NODE_GAMEPLAY) == RANDOM_NODE_DEFAULT_SEED);
    CHECK(state_of(RANDOM_NODE_AUDIO) == audio && state_of(noise) == unrelated);

    /* Mixed legacy integer/float draws restore from the same gameplay state.
     * Zero bounds remain a non-consuming legacy convenience. */
    continuation = getseed();
    CHECK(randf(0.0f) == 0.0f && getseed() == continuation);
    {
        simulation_real_t expected_float = randf(7.25f);
        uint32_t expected_integer = rand32();
        simulation_real_t expected_negative = randf(-3.5f);
        uint64_t expected_end = getseed();
        CHECK(expected_float >= 0.0f && expected_float < 7.25f);
        CHECK(expected_negative <= 0.0f && expected_negative > -3.5f);
        CHECK(random_node_set_state(RANDOM_NODE_GAMEPLAY, continuation));
        CHECK(randf(7.25f) == expected_float);
        CHECK(rand32() == expected_integer);
        CHECK(randf(-3.5f) == expected_negative);
        CHECK(getseed() == expected_end);
    }
    random_node_clear_dynamic();
}

/*
 * Function: simulation_fraction_contract
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Check fixed binary64 samples, including endpoints outside binary32 range,
 * without changing the existing gameplay generator's draw count or sequence.
 */
static void simulation_fraction_contract(void)
{
    static const struct
    {
        simulation_real_t maximum;
        uint64_t expected_bits;
    } vectors[] =
    {
        {1.0, UINT64_C(0x3fe7aee631f8a090)},
        {0x1.0000002p24, UINT64_C(0x4167aee634ee7d56)},
        {-0x1.0000002p24, UINT64_C(0xc167aee634ee7d56)},
        {0x1.fffffffffffffp1023, UINT64_C(0x7fe7aee631f8a08f)},
        {0x1p-1022, UINT64_C(0x000bd77318fc5048)},
        {0x0.0000000000001p-1022, UINT64_C(0x0000000000000001)}
    };
    size_t index;

    /* Seed zero selects bucket 7401. These constants encode a nearest/even
     * binary64 7401/10000 followed by one binary64 endpoint multiplication.
     */
    for(index = 0; index < sizeof(vectors) / sizeof(vectors[0]); ++index)
    {
        simulation_real_t sample;
        uint64_t bits;
        srand32(0);
        sample = randf(vectors[index].maximum);
        memcpy(&bits, &sample, sizeof(bits));
        CHECK(bits == vectors[index].expected_bits);
        CHECK(rand32() == UINT32_C(0x48e34a73));
    }

    /* Even negative zero keeps the historical non-consuming zero interval. */
    srand32(0);
    CHECK(randf(-0.0) == 0.0);
    CHECK(getseed() == 0);
    CHECK(rand32() == UINT32_C(0x36c78ce9));
}

static void rejected_operation_contract(void)
{
    static const uint64_t invalid[] = {RANDOM_NODE_NONE, UINT64_MAX, UINT64_MAX - 7};
    uint64_t id = random_node_create(UINT64_C(71));
    uint64_t gameplay = getseed(), audio = state_of(RANDOM_NODE_AUDIO);
    unsigned calls = allocation_calls;
    size_t index;

    for(index = 0; index < sizeof(invalid) / sizeof(invalid[0]); ++index)
    {
        uint32_t value = UINT32_C(0xa5a5a5a5);
        uint64_t state = UINT64_C(0x5a5a5a5a5a5a5a5a);
        CHECK(!random_node_next(invalid[index], &value));
        CHECK(value == UINT32_C(0xa5a5a5a5));
        CHECK(!random_node_get_state(invalid[index], &state));
        CHECK(state == UINT64_C(0x5a5a5a5a5a5a5a5a));
        CHECK(!random_node_set_state(invalid[index], UINT64_C(99)));
        CHECK(!random_node_destroy(invalid[index]));
    }
    CHECK(!random_node_next(id, NULL));
    CHECK(!random_node_get_state(id, NULL));
    CHECK(!random_node_next(RANDOM_NODE_GAMEPLAY, NULL));
    CHECK(!random_node_get_state(RANDOM_NODE_AUDIO, NULL));
    CHECK(!random_node_destroy(RANDOM_NODE_GAMEPLAY));
    CHECK(!random_node_destroy(RANDOM_NODE_AUDIO));
    CHECK(state_of(id) == 71 && getseed() == gameplay);
    CHECK(state_of(RANDOM_NODE_AUDIO) == audio);
    CHECK(allocation_calls == calls);
    CHECK(random_node_destroy(id));
    CHECK(!random_node_destroy(id));
    {
        uint64_t state = UINT64_MAX;
        CHECK(!random_node_get_state(id, &state) && state == UINT64_MAX);
    }
    random_node_clear_dynamic();
}

static void lifecycle_contract(void)
{
    uint64_t ids[32], replacement[4];
    int alive[32];
    uint64_t gameplay = getseed(), audio = state_of(RANDOM_NODE_AUDIO);
    size_t index, survivor;

    for(index = 0; index < 32; ++index)
    {
        ids[index] = random_node_create(UINT64_C(0x1234000000000000) + index);
        CHECK(ids[index] > RANDOM_NODE_AUDIO);
        if(index) CHECK(ids[index] > ids[index - 1]);
        alive[index] = 1;
    }
    /* Non-adjacent removals exercise first, middle and final lookups while
     * the compact registry repeatedly moves surviving records. */
    for(index = 0; index < 16; ++index)
    {
        size_t removed = (index * 17) % 32;
        uint32_t untouched = 99;
        CHECK(random_node_destroy(ids[removed]));
        alive[removed] = 0;
        CHECK(!random_node_next(ids[removed], &untouched) && untouched == 99);
        for(survivor = 0; survivor < 32; ++survivor)
            if(alive[survivor])
                CHECK(state_of(ids[survivor]) == UINT64_C(0x1234000000000000) + survivor);
    }
    for(index = 0; index < 4; ++index)
    {
        replacement[index] = random_node_create(index);
        CHECK(replacement[index] > ids[31]);
        for(survivor = 0; survivor < 32; ++survivor)
            CHECK(replacement[index] != ids[survivor]);
    }
    CHECK(getseed() == gameplay && state_of(RANDOM_NODE_AUDIO) == audio);
    random_node_clear_dynamic();
    random_node_clear_dynamic();
    for(index = 0; index < 32; ++index)
    {
        uint64_t state = UINT64_MAX;
        CHECK(!random_node_get_state(ids[index], &state) && state == UINT64_MAX);
    }
    for(index = 0; index < 4; ++index) CHECK(!random_node_destroy(replacement[index]));
    CHECK(getseed() == gameplay && state_of(RANDOM_NODE_AUDIO) == audio);
    CHECK(live_allocations == 0);
    {
        uint64_t next = random_node_create(7);
        CHECK(next > replacement[3]);
        CHECK(random_node_destroy(next));
    }
    random_node_clear_dynamic();
}

static void allocation_failure_contract(void)
{
    uint64_t next_id, gameplay = getseed(), audio = state_of(RANDOM_NODE_AUDIO);
    uint64_t ids[64];
    s_random_node *original;
    size_t index, count, capacity;
    unsigned calls;

    CHECK(random_nodes == NULL && random_node_count == 0 && random_node_capacity == 0);
    next_id = random_node_next_id;
    calls = allocation_calls;
    fail_next_allocation = 1;
    CHECK(random_node_create(123) == RANDOM_NODE_NONE);
    CHECK(allocation_calls == calls + 1 && !fail_next_allocation);
    CHECK(random_nodes == NULL && random_node_count == 0 && random_node_capacity == 0);
    CHECK(random_node_next_id == next_id && live_allocations == 0);
    ids[0] = random_node_create(1000);
    CHECK(ids[0] == next_id);

    /* Fill exactly to the current growth boundary. The failure must preserve
     * every live record as well as the identity promised to the next caller. */
    CHECK(random_node_capacity < sizeof(ids) / sizeof(ids[0]));
    for(index = 1; index < random_node_capacity; ++index)
        ids[index] = random_node_create(1000 + index);
    original = random_nodes;
    count = random_node_count;
    capacity = random_node_capacity;
    next_id = random_node_next_id;
    calls = allocation_calls;
    fail_next_allocation = 1;
    CHECK(random_node_create(UINT64_MAX) == RANDOM_NODE_NONE);
    CHECK(allocation_calls == calls + 1 && !fail_next_allocation);
    CHECK(random_nodes == original && random_node_count == count);
    CHECK(random_node_capacity == capacity && random_node_next_id == next_id);
    for(index = 0; index < count; ++index) CHECK(state_of(ids[index]) == 1000 + index);
    CHECK(random_node_create(UINT64_MAX) == next_id);
    CHECK(state_of(next_id) == UINT64_MAX);
    CHECK(getseed() == gameplay && state_of(RANDOM_NODE_AUDIO) == audio);
    random_node_clear_dynamic();
    CHECK(live_allocations == 0);
}

typedef struct s_registry_image
{
    uint64_t gameplay, audio, next_id, lifecycle;
    int lifecycle_exhausted;
    size_t count, capacity;
    s_random_node *storage;
    s_random_node nodes[32];
} s_registry_image;

static void registry_image_capture(s_registry_image *image)
{
    CHECK(random_node_count <= sizeof(image->nodes) / sizeof(image->nodes[0]));
    image->gameplay = getseed();
    image->audio = state_of(RANDOM_NODE_AUDIO);
    image->next_id = random_node_next_id;
    image->lifecycle = random_node_checkpoint_lifecycle;
    image->lifecycle_exhausted = random_node_checkpoint_lifecycle_exhausted;
    image->count = random_node_count;
    image->capacity = random_node_capacity;
    image->storage = random_nodes;
    if(image->count)
        memcpy(image->nodes, random_nodes, image->count * sizeof(*random_nodes));
}

static void registry_image_matches(const s_registry_image *image)
{
    CHECK(getseed() == image->gameplay && state_of(RANDOM_NODE_AUDIO) == image->audio);
    CHECK(random_node_next_id == image->next_id);
    CHECK(random_node_checkpoint_lifecycle == image->lifecycle);
    CHECK(random_node_checkpoint_lifecycle_exhausted == image->lifecycle_exhausted);
    CHECK(random_node_count == image->count && random_node_capacity == image->capacity);
    CHECK(random_nodes == image->storage);
    if(image->count)
        CHECK(memcmp(random_nodes, image->nodes, image->count * sizeof(*random_nodes)) == 0);
}

static void registry_image_reseed(const s_registry_image *image)
{
    size_t index;
    CHECK(random_node_set_state(RANDOM_NODE_GAMEPLAY, image->gameplay));
    CHECK(random_node_set_state(RANDOM_NODE_AUDIO, image->audio));
    for(index = 0; index < image->count; ++index)
        CHECK(random_node_set_state(image->nodes[index].id, image->nodes[index].state));
}

static void checkpoint_restore_refused(const s_random_node_checkpoint *owner)
{
    s_registry_image before;
    unsigned calls = allocation_calls, allocations = live_allocations;
    registry_image_capture(&before);
    fail_next_allocation = 1;
    CHECK(!random_node_checkpoint_validate(owner));
    registry_image_matches(&before);
    CHECK(!random_node_checkpoint_restore(owner));
    CHECK(allocation_calls == calls && live_allocations == allocations);
    CHECK(fail_next_allocation);
    fail_next_allocation = 0;
    registry_image_matches(&before);
}

static void checkpoint_continuation_contract(void)
{
    s_random_node_checkpoint *first = NULL, *second = NULL;
    s_registry_image original, changed;
    uint64_t ids[4], restored_end[6];
    uint32_t values[12][6];
    simulation_real_t floats[12];
    size_t index, step, pass;
    unsigned calls, owned;

    /* Include full-width IDs and states in an otherwise ordinary registry.
     * This private counter adjustment cannot be made through the public API. */
    random_node_next_id = UINT64_C(0x8000000000000023);
    for(index = 0; index < 4; ++index)
        ids[index] = random_node_create(UINT64_MAX - index);
    srand32(UINT64_C(0xfedcba9876543210));
    CHECK(random_node_set_state(RANDOM_NODE_AUDIO, UINT64_C(0x8000000000000001)));
    registry_image_capture(&original);
    CHECK(random_node_checkpoint_capture(&first));
    registry_image_matches(&original);
    CHECK(first != NULL);
    CHECK(random_node_checkpoint_capture(&second));
    CHECK(first != second);
    registry_image_matches(&original);

    for(step = 0; step < 12; ++step)
    {
        values[step][0] = rand32();
        floats[step] = randf(step & 1 ? -7.25f : 3.5f);
        values[step][1] = next_of(RANDOM_NODE_AUDIO);
        for(index = 0; index < 4; ++index)
        {
            if(step == 5) CHECK(random_node_set_state(ids[index], step + index));
            values[step][index + 2] = next_of(ids[index]);
        }
    }
    restored_end[0] = getseed();
    restored_end[1] = state_of(RANDOM_NODE_AUDIO);
    for(index = 0; index < 4; ++index) restored_end[index + 2] = state_of(ids[index]);
    registry_image_capture(&changed);
    CHECK(random_node_checkpoint_capture(&second));
    registry_image_matches(&changed);

    for(pass = 0; pass < 3; ++pass)
    {
        calls = allocation_calls;
        owned = live_allocations;
        fail_next_allocation = 1;
        /* Coordinator validation must not rewind any generator, and the
         * separately published commit must retain the allocation-free path. */
        CHECK(random_node_checkpoint_validate(first));
        registry_image_matches(&changed);
        if(pass == 0)
            random_node_checkpoint_commit(first);
        else
            CHECK(random_node_checkpoint_restore(first));
        CHECK(allocation_calls == calls && live_allocations == owned && fail_next_allocation);
        fail_next_allocation = 0;
        registry_image_matches(&original);
        for(step = 0; step < 12; ++step)
        {
            CHECK(rand32() == values[step][0]);
            CHECK(randf(step & 1 ? -7.25f : 3.5f) == floats[step]);
            CHECK(next_of(RANDOM_NODE_AUDIO) == values[step][1]);
            for(index = 0; index < 4; ++index)
            {
                if(step == 5) CHECK(random_node_set_state(ids[index], step + index));
                CHECK(next_of(ids[index]) == values[step][index + 2]);
            }
        }
        CHECK(getseed() == restored_end[0]);
        CHECK(state_of(RANDOM_NODE_AUDIO) == restored_end[1]);
        for(index = 0; index < 4; ++index)
            CHECK(state_of(ids[index]) == restored_end[index + 2]);
    }
    CHECK(random_node_checkpoint_restore(first));
    registry_image_matches(&original);
    CHECK(random_node_checkpoint_restore(second));
    registry_image_matches(&changed);
    random_node_checkpoint_free(&first);
    CHECK(first == NULL);
    random_node_checkpoint_free(&first);
    random_node_checkpoint_free(NULL);
    /* Releasing one owner cannot invalidate another independent copy. */
    CHECK(random_node_set_state(ids[0], 1));
    CHECK(random_node_checkpoint_restore(second));
    registry_image_matches(&changed);
    random_node_checkpoint_free(&second);
    random_node_clear_dynamic();
    CHECK(live_allocations == 0);
}

static void checkpoint_registry_guards_contract(void)
{
    s_random_node_checkpoint *owner = NULL;
    uint64_t first, last, transient, saved_id, saved_frontier;
    unsigned calls;

    first = random_node_create(10);
    last = random_node_create(20);
    CHECK(random_node_checkpoint_capture(&owner));
    (void)next_of(first);
    (void)rand32();
    (void)next_of(RANDOM_NODE_AUDIO);
    CHECK(!random_node_destroy(RANDOM_NODE_NONE));
    CHECK(!random_node_destroy(UINT64_MAX));
    CHECK(!random_node_destroy(RANDOM_NODE_GAMEPLAY));
    CHECK(!random_node_set_state(UINT64_MAX, 17));
    CHECK(random_node_checkpoint_restore(owner));
    CHECK(state_of(first) == 10 && state_of(last) == 20);

    /* A late unexpected ID must be validated before gameplay, audio or an
     * earlier node can be rewound. Counts and frontier deliberately match. */
    (void)next_of(first);
    (void)rand32();
    (void)next_of(RANDOM_NODE_AUDIO);
    saved_id = random_nodes[random_node_count - 1].id;
    random_nodes[random_node_count - 1].id = saved_id + 10;
    checkpoint_restore_refused(owner);
    random_nodes[random_node_count - 1].id = saved_id;
    CHECK(random_node_checkpoint_restore(owner));

    transient = random_node_create(30);
    checkpoint_restore_refused(owner);
    CHECK(random_node_destroy(transient));
    /* Same members and count again; the issued identity still retires this
     * checkpoint because subsequent allocation would follow another branch. */
    checkpoint_restore_refused(owner);
    CHECK(random_node_checkpoint_capture(&owner));
    CHECK(random_node_destroy(last));
    checkpoint_restore_refused(owner);
    last = random_node_create(40);
    checkpoint_restore_refused(owner);
    CHECK(random_node_checkpoint_capture(&owner));

    /* Exhausted allocation does not change the guarded registry. Simulate
     * only the frontier so the ordinary lifetime-limit test remains last. */
    saved_frontier = random_node_next_id;
    random_node_next_id = UINT64_MAX;
    CHECK(random_node_checkpoint_capture(&owner));
    CHECK(random_node_create(50) == RANDOM_NODE_NONE);
    (void)next_of(first);
    CHECK(random_node_checkpoint_restore(owner));
    CHECK(state_of(first) == 10 && state_of(last) == 40);
    random_node_checkpoint_free(&owner);
    random_node_next_id = saved_frontier;

    CHECK(random_node_checkpoint_capture(&owner));
    random_node_clear_dynamic();
    checkpoint_restore_refused(owner);
    CHECK(random_node_create(60) > last);
    checkpoint_restore_refused(owner);
    random_node_checkpoint_free(&owner);
    random_node_clear_dynamic();

    CHECK(random_node_checkpoint_capture(&owner));
    calls = allocation_calls;
    fail_next_allocation = 1;
    CHECK(!random_node_checkpoint_capture(NULL));
    CHECK(allocation_calls == calls && fail_next_allocation);
    fail_next_allocation = 0;
    checkpoint_restore_refused(NULL);
    (void)rand32();
    (void)next_of(RANDOM_NODE_AUDIO);
    CHECK(random_node_checkpoint_restore(owner));
    random_node_clear_dynamic(); /* Even an empty clear crosses a lifetime. */
    checkpoint_restore_refused(owner);
    random_node_checkpoint_free(&owner);
    CHECK(live_allocations == 0);
}

static void checkpoint_allocation_contract(void)
{
    s_random_node_checkpoint *owner = NULL, *original;
    s_registry_image first, changed;
    uint64_t ids[9];
    unsigned attempt, calls, owned, rejected = 0;
    size_t index, count;
    int captured;

    for(index = 0; index < 8; ++index) ids[index] = random_node_create(100 + index);
    registry_image_capture(&first);
    CHECK(random_node_checkpoint_capture(&owner));
    original = owner;
    for(index = 0; index < 8; ++index) (void)next_of(ids[index]);
    (void)rand32();
    (void)next_of(RANDOM_NODE_AUDIO);
    registry_image_capture(&changed);

    for(attempt = 1; attempt < 16; ++attempt)
    {
        calls = allocation_calls;
        owned = live_allocations;
        allocation_failure_at = calls + attempt;
        captured = random_node_checkpoint_capture(&owner);
        allocation_failure_at = 0;
        registry_image_matches(&changed);
        if(captured)
        {
            CHECK(allocation_calls - calls < attempt && owner != original);
            CHECK(live_allocations == owned);
            break;
        }
        ++rejected;
        CHECK(allocation_calls - calls == attempt && owner == original);
        CHECK(live_allocations == owned);
        CHECK(random_node_checkpoint_restore(owner));
        registry_image_matches(&first);
        registry_image_reseed(&changed);
    }
    CHECK(rejected > 0 && attempt < 16);
    CHECK(random_node_checkpoint_restore(owner));
    registry_image_matches(&changed);
    /* The registry's largest representable element count still leaves no
     * room for a checkpoint header. Validate that checked sizing rejects it
     * before allocation or copying, then immediately restore the fixture. */
    original = owner;
    count = random_node_count;
    calls = allocation_calls;
    owned = live_allocations;
    fail_next_allocation = 1;
    random_node_count = SIZE_MAX / sizeof(*random_nodes);
    captured = random_node_checkpoint_capture(&owner);
    random_node_count = count;
    CHECK(!captured && owner == original);
    CHECK(allocation_calls == calls && live_allocations == owned && fail_next_allocation);
    fail_next_allocation = 0;
    registry_image_matches(&changed);
    CHECK(random_node_checkpoint_restore(owner));
    registry_image_matches(&changed);
    random_node_checkpoint_free(&owner);
    CHECK(owner == NULL);

    calls = allocation_calls;
    fail_next_allocation = 1;
    CHECK(!random_node_checkpoint_capture(&owner));
    CHECK(owner == NULL && allocation_calls == calls + 1 && !fail_next_allocation);
    registry_image_matches(&changed);
    CHECK(random_node_checkpoint_capture(&owner));

    /* Fail a real registry growth after capture. No membership or frontier
     * was published, so the checkpoint must remain eligible to restore. */
    CHECK(random_node_count == random_node_capacity);
    fail_next_allocation = 1;
    CHECK(random_node_create(999) == RANDOM_NODE_NONE);
    CHECK(!fail_next_allocation);
    (void)next_of(ids[7]);
    CHECK(random_node_checkpoint_restore(owner));
    registry_image_matches(&changed);
    random_node_checkpoint_free(&owner);
    random_node_clear_dynamic();

    /* Empty capture owns its native state too, and replacement failure must
     * preserve that owner without requiring any dynamic backing allocation. */
    CHECK(random_node_checkpoint_capture(&owner));
    original = owner;
    registry_image_capture(&first);
    (void)rand32();
    registry_image_capture(&changed);
    fail_next_allocation = 1;
    CHECK(!random_node_checkpoint_capture(&owner) && owner == original);
    CHECK(!fail_next_allocation);
    registry_image_matches(&changed);
    CHECK(random_node_checkpoint_restore(owner));
    registry_image_matches(&first);
    random_node_checkpoint_free(&owner);
    CHECK(live_allocations == 0);
}

static void checkpoint_lifecycle_exhaustion_contract(void)
{
    s_random_node_checkpoint *owner = NULL, *original;
    uint64_t id = random_node_create(10), fresh;
    uint64_t gameplay = getseed(), audio = state_of(RANDOM_NODE_AUDIO);
    unsigned calls, owned;

    random_node_checkpoint_lifecycle = UINT64_MAX;
    CHECK(!random_node_checkpoint_lifecycle_exhausted);
    CHECK(random_node_checkpoint_capture(&owner));
    original = owner;
    (void)rand32();
    CHECK(random_node_checkpoint_restore(owner));
    CHECK(getseed() == gameplay);
    random_node_clear_dynamic();
    CHECK(random_node_checkpoint_lifecycle == UINT64_MAX);
    CHECK(random_node_checkpoint_lifecycle_exhausted);
    calls = allocation_calls;
    owned = live_allocations;
    fail_next_allocation = 1;
    CHECK(!random_node_checkpoint_capture(&owner) && owner == original);
    CHECK(allocation_calls == calls && live_allocations == owned && fail_next_allocation);
    fail_next_allocation = 0;
    checkpoint_restore_refused(owner);

    /* Checkpoint exhaustion is not RNG exhaustion. Existing native streams
     * and fresh creator nodes remain usable and do not revive retired IDs. */
    fresh = random_node_create(20);
    CHECK(fresh > id && !random_node_destroy(id));
    CHECK(random_node_set_state(fresh, 21));
    (void)next_of(fresh);
    CHECK(random_node_set_state(RANDOM_NODE_GAMEPLAY, gameplay));
    CHECK(random_node_set_state(RANDOM_NODE_AUDIO, audio));
    (void)rand32();
    (void)next_of(RANDOM_NODE_AUDIO);
    CHECK(random_node_destroy(fresh));
    random_node_clear_dynamic();
    CHECK(random_node_checkpoint_lifecycle_exhausted);
    CHECK(random_node_checkpoint_lifecycle == UINT64_MAX);
    checkpoint_restore_refused(owner);
    random_node_checkpoint_free(&owner);
    CHECK(owner == NULL && live_allocations == 0);
    CHECK(!random_node_checkpoint_capture(&owner) && owner == NULL);
    random_node_checkpoint_free(&owner);
}

static void identity_exhaustion_contract(void)
{
    uint64_t earlier = random_node_create(10), last;
    uint64_t gameplay = getseed(), audio = state_of(RANDOM_NODE_AUDIO);
    unsigned calls;

    /* Reach an otherwise impractical process-lifetime limit directly through
     * fixture-local access. Production exports no identity mutation API. */
    random_node_next_id = UINT64_MAX - 1;
    last = random_node_create(UINT64_C(0x8000000000000011));
    CHECK(last == UINT64_MAX - 1 && last != earlier);
    CHECK(random_node_next_id == UINT64_MAX);
    calls = allocation_calls;
    fail_next_allocation = 1;
    CHECK(random_node_create(11) == RANDOM_NODE_NONE);
    CHECK(allocation_calls == calls && fail_next_allocation);
    CHECK(random_node_next_id == UINT64_MAX);
    CHECK(state_of(earlier) == 10 && state_of(last) == UINT64_C(0x8000000000000011));
    CHECK(random_node_destroy(last));
    CHECK(random_node_create(12) == RANDOM_NODE_NONE);
    random_node_clear_dynamic();
    CHECK(random_node_create(13) == RANDOM_NODE_NONE);
    CHECK(allocation_calls == calls && fail_next_allocation);
    CHECK(getseed() == gameplay && state_of(RANDOM_NODE_AUDIO) == audio);
    fail_next_allocation = 0;
    CHECK(live_allocations == 0);
}

int main(void)
{
    legacy_vector_contract();
    independent_continuation_contract();
    simulation_fraction_contract();
    rejected_operation_contract();
    lifecycle_contract();
    allocation_failure_contract();
    checkpoint_continuation_contract();
    checkpoint_registry_guards_contract();
    checkpoint_allocation_contract();
    checkpoint_lifecycle_exhaustion_contract();
    identity_exhaustion_contract();
    printf("Random node tests passed: %u checks.\n", checks);
    return 0;
}
