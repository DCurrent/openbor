/*
 * OpenBOR - http://www.chronocrash.com
 * Copyright (c) OpenBOR Team. All rights reserved. See LICENSE.
 *
 * The entity adapter connects native terrain queries to the existing movement
 * and gravity lifecycle. Configuration belongs to each entity; map IDs and
 * generations identify contacts without retaining pointers into removable maps.
 */
#ifndef OPENBOR_MESHMAP_ENTITY_H
#define OPENBOR_MESHMAP_ENTITY_H

#include <stdint.h>
#include "../simulation_types.h"
#include "meshmap.h"
#include "meshmap_events.h"

struct entity;

#define MESHMAP_PLANE_NONE (-1)
#define MESHMAP_ENTITY_VOID_BASE (-SIMULATION_REAL_MAX)

/*
 * Damon V. Caskey - 2026-12-03
 * Terrain contacts retain the same binary64 coordinates as entity movement.
 * Keeping configuration and saved support heights in that representation
 * prevents the adapter from narrowing the geometry solver's accepted state.
 */
typedef struct s_meshmap_entity
{
    int enabled;
    simulation_real_t max_slope_degrees;
    simulation_real_t max_step_height;
    int movement_plane; /* -1 is 3D; otherwise the fixed world axis. */
    int support_id;
    uint32_t support_group;
    uint64_t support_generation;
    simulation_real_t support_y;
    int drop_id;
    uint32_t drop_group;
    uint64_t drop_generation;
    simulation_real_t drop_y;
} s_meshmap_entity;

/* Movement reporting contains values only. Callers collect a result while the
 * solver runs, commit its accepted movement, then consume the contacts and
 * path. AI probes use the original wrappers and never collect this data. */
typedef struct s_meshmap_entity_contact
{
    s_meshmap_hit hit; /* map is cleared: ID and generation identify the source. */
    e_meshmap_axis axis;
    e_meshmap_axis map_axis;
    e_meshmap_contact_kind kind;
} s_meshmap_entity_contact;

typedef struct s_meshmap_entity_segment
{
    s_meshmap_vec3 start, end;
} s_meshmap_entity_segment;

typedef struct s_meshmap_entity_result
{
    s_meshmap_vec3 requested, accepted;
    s_meshmap_entity_contact contacts[3];
    unsigned contact_count;
    s_meshmap_entity_segment *segments;
    size_t segment_count, segment_capacity;
    int path_failed; /* Allocation failed; accepted movement remains valid. */
} s_meshmap_entity_result;

/* Initialize once before first use; reset retains the reusable path buffer.
 * Reporting entry points reset their result automatically. Clear releases it. */
void meshmap_entity_result_initialize(s_meshmap_entity_result *result);
void meshmap_entity_result_reset(s_meshmap_entity_result *result);
void meshmap_entity_result_clear(s_meshmap_entity_result *result);
void meshmap_entity_range_snapshot(const struct entity *entity,
                                  s_meshmap_vec3 *position, s_meshmap_bounds *body);

void meshmap_entity_initialize(struct entity *entity);
int meshmap_entity_drop(struct entity *entity);
void meshmap_entity_adjust_base(struct entity *entity, simulation_real_t legacy_base);
void meshmap_entity_land(struct entity *entity);
void meshmap_entity_land_result(struct entity *entity, s_meshmap_entity_result *result);
simulation_real_t meshmap_entity_vertical(struct entity *entity, simulation_real_t destination_y);
simulation_real_t meshmap_entity_vertical_result(struct entity *entity, simulation_real_t destination_y,
                                     s_meshmap_entity_result *result);
void meshmap_entity_move(struct entity *entity, simulation_real_t *move_x, simulation_real_t *move_z);
void meshmap_entity_move_result(struct entity *entity, simulation_real_t *move_x, simulation_real_t *move_z,
                               s_meshmap_entity_result *result);
int meshmap_entity_test_move(const struct entity *entity,
                            simulation_real_t start_x, simulation_real_t start_z, simulation_real_t x, simulation_real_t z);
simulation_real_t meshmap_entity_check_base(struct entity *entity, simulation_real_t x, simulation_real_t z,
                               simulation_real_t ceiling, simulation_real_t legacy_base);
simulation_real_t meshmap_entity_pit_depth(const struct entity *entity);

#endif
