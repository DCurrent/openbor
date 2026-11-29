#include "entity_pool.h"
#include <stdlib.h>
#include <string.h>

static struct entity **entity_pool_slots;
static size_t entity_pool_slot_count;

int entity_pool_reserve(size_t capacity)
{
    struct entity **replacement;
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
    return pool_id < entity_pool_slot_count ? entity_pool_slots[pool_id] : NULL;
}

int entity_pool_set(uint64_t pool_id, struct entity *object)
{
    if(pool_id >= entity_pool_slot_count) return 0;
    if(object && entity_pool_slots[pool_id] && entity_pool_slots[pool_id] != object)
        return 0;
    entity_pool_slots[pool_id] = object;
    return 1;
}

void entity_pool_reset(void)
{
    free(entity_pool_slots);
    entity_pool_slots = NULL;
    entity_pool_slot_count = 0;
}
