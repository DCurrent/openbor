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

/* Damon V. Caskey - 2026-12-02
 * Entity references identify one active incarnation, not reusable allocation
 * storage. The independent lifetime also retires references when EXISTS is
 * toggled or an allocation is unregistered and registered again with the same
 * spawn ID. None of these operations needs to dereference a supplied pointer.
 */
typedef struct s_entity_reference
{
    uint64_t pool_id;
    uint64_t unique_id;
    uint64_t lifetime;
} s_entity_reference;

/* Capture accepts only a registered active allocation and preserves the
 * output on failure. NULL is handled by the caller's ordinary null value.
 * Resolve returns NULL for retired or malformed references, including after
 * pool teardown. Directory growth and active-list compaction preserve them.
 */
int entity_reference_capture(const void *pointer, s_entity_reference *reference);
struct entity *entity_reference_resolve(const s_entity_reference *reference);

/* Allocation registration and active incarnation are separate. Begin creates
 * a new process-lifetime token after native spawn state has been initialized,
 * before any creator callback can receive the entity. End is idempotent and
 * retires the token before the entity leaves play. Zero and UINT64_MAX are
 * reserved spawn IDs. Failure leaves the old registration/lifetime unchanged;
 * the engine must stop if it cannot establish a new incarnation. Tokens never
 * wrap or reset, including when the directory is empty or recreated.
 */
int entity_pool_begin_lifetime(uint64_t pool_id, struct entity *object,
    uint64_t unique_id);
void entity_pool_end_lifetime(uint64_t pool_id, const struct entity *object);

/* Damon V. Caskey - 2026-12-02
 * Fixed-population checkpoints also reject transient population changes which
 * leave their original actors intact. The population epoch advances on actual
 * registration/lifetime changes and every reset; reserve growth and no-op or
 * failed calls preserve it. Resource owners invalidate their separate epoch
 * before replacing, releasing or editing borrowed assets that the checkpoint
 * does not own. Neither epoch is simulation state or may be restored/reset.
 * Zero is terminal exhaustion: checkpoints fail closed, engine cleanup works.
 */
uint64_t entity_pool_checkpoint_epoch(void);
uint64_t entity_checkpoint_resource_epoch(void);
void entity_checkpoint_resources_changed(void);

/* Reserve the pointer directory without changing existing entries. New slots
 * are empty. The directory owns no entity objects, and growth is transactional. */
int entity_pool_reserve(size_t capacity);
size_t entity_pool_capacity(void);
struct entity *entity_pool_get(uint64_t pool_id);

/* Only allocation/teardown code registers objects. Occupied slots cannot be
 * replaced until explicitly cleared; an allocation cannot occupy two slots.
 * Registering the same pointer in its existing slot preserves its lifetime.
 * Ordinary spawn reuses the same object through the lifetime operations above.
 */
int entity_pool_set(uint64_t pool_id, struct entity *object);
void entity_pool_reset(void);

#endif
