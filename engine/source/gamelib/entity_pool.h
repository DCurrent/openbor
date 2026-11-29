/*
 * OpenBOR - http://www.chronocrash.com
 * Copyright (c) OpenBOR Team. All rights reserved. See LICENSE.
 *
 * Stable allocation slots are independent of the compacted active entity list.
 * Slots identify reusable objects; entity.unique_id identifies each spawn.
 */
#ifndef OPENBOR_ENTITY_POOL_H
#define OPENBOR_ENTITY_POOL_H

#include <stddef.h>
#include <stdint.h>

struct entity;

#define ENTITY_POOL_ID_NONE UINT64_MAX

/* Reserve the pointer directory without changing existing entries. New slots
 * are empty. The directory owns no entity objects, and growth is transactional. */
int entity_pool_reserve(size_t capacity);
size_t entity_pool_capacity(void);
struct entity *entity_pool_get(uint64_t pool_id);

/* Only allocation/teardown code registers objects. Occupied slots cannot be
 * replaced until explicitly cleared; ordinary spawn reuses the same object. */
int entity_pool_set(uint64_t pool_id, struct entity *object);
void entity_pool_reset(void);

#endif
