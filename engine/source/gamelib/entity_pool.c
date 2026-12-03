#include "entity_pool.h"
#include <stdlib.h>
#include <string.h>

/*
 * Damon V. Caskey
 * 2026-12-02
 * Keep reference identity outside reusable entity storage. A foreign or stale
 * pointer is only compared with registrations here; dereferencing it to read a
 * pool ID, object type or generation would defeat the lifetime check itself.
 */
typedef struct s_entity_pool_slot
{
    struct entity *object;
    uint64_t unique_id;
    uint64_t lifetime;
} s_entity_pool_slot;

static s_entity_pool_slot *entity_pool_slots;
static size_t entity_pool_slot_count;
static uint64_t entity_pool_next_lifetime = UINT64_C(1);
static uint64_t entity_pool_population_epoch = UINT64_C(1);
static uint64_t entity_resource_epoch = UINT64_C(1);

/*
 * Damon V. Caskey
 * 2026-12-02
 * A fixed-population checkpoint must notice even a spawn followed by removal
 * between its boundaries. Resource identity needs the same protection before
 * an allocator can reuse a borrowed address. Keep both clocks independent of
 * restored simulation values; zero permanently disables checkpoint admission
 * after exhaustion without preventing ordinary engine operation or cleanup.
 */
static void entity_checkpoint_epoch_advance(uint64_t *epoch)
{
    if(*epoch) *epoch = *epoch == UINT64_MAX ? 0 : *epoch + UINT64_C(1);
}

uint64_t entity_pool_checkpoint_epoch(void)
{
    return entity_pool_population_epoch;
}

uint64_t entity_checkpoint_resource_epoch(void)
{
    return entity_resource_epoch;
}

void entity_checkpoint_resources_changed(void)
{
    entity_checkpoint_epoch_advance(&entity_resource_epoch);
}

int entity_pool_reserve(size_t capacity)
{
    s_entity_pool_slot *replacement;
    if(capacity <= entity_pool_slot_count) return 1;
    if(capacity > SIZE_MAX / sizeof(*replacement)) return 0;
    replacement = calloc(capacity, sizeof(*replacement));
    if(!replacement) return 0;
    if(entity_pool_slot_count)
        memcpy(replacement, entity_pool_slots,
               entity_pool_slot_count * sizeof(*replacement));
    free(entity_pool_slots);
    entity_pool_slots = replacement;
    entity_pool_slot_count = capacity;
    return 1;
}

size_t entity_pool_capacity(void)
{
    return entity_pool_slot_count;
}

struct entity *entity_pool_get(uint64_t pool_id)
{
    return pool_id < entity_pool_slot_count ? entity_pool_slots[pool_id].object : NULL;
}

int entity_pool_set(uint64_t pool_id, struct entity *object)
{
    s_entity_pool_slot *slot;
    size_t index;
    if(pool_id >= entity_pool_slot_count) return 0;
    slot = entity_pool_slots + pool_id;
    if(slot->object == object) return 1;
    if(object && slot->object)
        return 0;
    if(object)
    {
        for(index = 0; index < entity_pool_slot_count; ++index)
            if(entity_pool_slots[index].object == object) return 0;
    }
    entity_checkpoint_epoch_advance(&entity_pool_population_epoch);
    slot->object = object;
    slot->unique_id = 0;
    slot->lifetime = 0;
    return 1;
}

int entity_pool_begin_lifetime(uint64_t pool_id, struct entity *object,
    uint64_t unique_id)
{
    s_entity_pool_slot *slot;
    if(!object || !unique_id || unique_id == UINT64_MAX ||
       pool_id >= entity_pool_slot_count || !entity_pool_next_lifetime)
        return 0;
    slot = entity_pool_slots + pool_id;
    if(slot->object != object) return 0;
    entity_checkpoint_epoch_advance(&entity_pool_population_epoch);
    slot->unique_id = unique_id;
    slot->lifetime = entity_pool_next_lifetime;
    entity_pool_next_lifetime = entity_pool_next_lifetime == UINT64_MAX
        ? 0 : entity_pool_next_lifetime + 1;
    return 1;
}

void entity_pool_end_lifetime(uint64_t pool_id, const struct entity *object)
{
    s_entity_pool_slot *slot;
    if(!object || pool_id >= entity_pool_slot_count) return;
    slot = entity_pool_slots + pool_id;
    if(slot->object != object || !slot->lifetime) return;
    entity_checkpoint_epoch_advance(&entity_pool_population_epoch);
    slot->unique_id = 0;
    slot->lifetime = 0;
}

int entity_reference_capture(const void *pointer, s_entity_reference *reference)
{
    size_t index;
    if(!pointer || !reference) return 0;
    for(index = 0; index < entity_pool_slot_count; ++index)
    {
        const s_entity_pool_slot *slot = entity_pool_slots + index;
        if(slot->object == pointer && slot->lifetime)
        {
            reference->pool_id = (uint64_t)index;
            reference->unique_id = slot->unique_id;
            reference->lifetime = slot->lifetime;
            return 1;
        }
    }
    return 0;
}

struct entity *entity_reference_resolve(const s_entity_reference *reference)
{
    const s_entity_pool_slot *slot;
    if(!reference || !reference->lifetime || !reference->unique_id ||
       reference->unique_id == UINT64_MAX ||
       reference->pool_id >= entity_pool_slot_count) return NULL;
    slot = entity_pool_slots + reference->pool_id;
    return slot->lifetime == reference->lifetime &&
        slot->unique_id == reference->unique_id ? slot->object : NULL;
}

void entity_pool_reset(void)
{
    entity_checkpoint_epoch_advance(&entity_pool_population_epoch);
    free(entity_pool_slots);
    entity_pool_slots = NULL;
    entity_pool_slot_count = 0;
}
