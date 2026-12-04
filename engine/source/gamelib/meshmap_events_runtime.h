/* Bank-owned event scripts and their engine lifecycle adapter. */
#ifndef OPENBOR_MESHMAP_EVENTS_RUNTIME_H
#define OPENBOR_MESHMAP_EVENTS_RUNTIME_H

#include "meshmap_events.h"
#include "../simulation_types.h"

struct entity;

/* Paths are copied and compiled before replacing a handler. NULL or an empty
 * path removes that handler. Depth 0..3 selects a bank; depth 4 selects a mesh. */
int meshmap_events_script_set(s_meshmap_store *store, unsigned depth, uint32_t id,
                              unsigned kind, const char *path,
                              char *error, size_t error_capacity);
const char *meshmap_events_script_get(const s_meshmap_store *store, unsigned depth,
                                     uint32_t id, unsigned kind);

void meshmap_events_runtime_refresh(struct entity *entity, unsigned reason);
void meshmap_events_runtime_remove(struct entity *entity);
void meshmap_events_runtime_update(void);
void meshmap_events_runtime_discard(s_meshmap_store *store);
void meshmap_events_runtime_move(struct entity *entity, simulation_real_t *x, simulation_real_t *z);
simulation_real_t meshmap_events_runtime_vertical(struct entity *entity, simulation_real_t destination_y);
void meshmap_events_runtime_land(struct entity *entity);

#endif
