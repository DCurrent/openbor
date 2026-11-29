/*
 * OpenBOR - http://www.chronocrash.com
 * Copyright (c) OpenBOR Team. All rights reserved. See LICENSE.
 *
 * Range membership belongs to the observed bank or mesh. Each observer stores
 * one bit per stable entity allocation slot; the adapter supplies entity
 * lifetime identity only when producing an event. No script VM is required.
 */
#ifndef OPENBOR_MESHMAP_EVENTS_H
#define OPENBOR_MESHMAP_EVENTS_H

#include "meshmap.h"

typedef enum e_meshmap_event_kind
{
    MESHMAP_EVENT_ENTER = 1u << 0,
    MESHMAP_EVENT_EXIT = 1u << 1,
    MESHMAP_EVENT_BLOCK = 1u << 2
} e_meshmap_event_kind;

#define MESHMAP_EVENTS_NONE 0u
#define MESHMAP_EVENTS_RANGE (MESHMAP_EVENT_ENTER | MESHMAP_EVENT_EXIT)
#define MESHMAP_EVENTS_ALL (MESHMAP_EVENTS_RANGE | MESHMAP_EVENT_BLOCK)

typedef enum e_meshmap_event_scope
{
    MESHMAP_EVENT_SCOPE_LEVEL = 0,
    MESHMAP_EVENT_SCOPE_AREA,
    MESHMAP_EVENT_SCOPE_SECTOR,
    MESHMAP_EVENT_SCOPE_ROOM,
    MESHMAP_EVENT_SCOPE_MESH
} e_meshmap_event_scope;

typedef enum e_meshmap_event_reason
{
    MESHMAP_EVENT_REASON_UPDATE = 0,
    MESHMAP_EVENT_REASON_MOVE,
    MESHMAP_EVENT_REASON_SPAWN,
    MESHMAP_EVENT_REASON_TELEPORT,
    MESHMAP_EVENT_REASON_REMOVE,
    MESHMAP_EVENT_REASON_RECONFIGURE
} e_meshmap_event_reason;

typedef enum e_meshmap_contact_kind
{
    MESHMAP_CONTACT_SIDE = 0,
    MESHMAP_CONTACT_CEILING,
    MESHMAP_CONTACT_LANDING
} e_meshmap_contact_kind;

typedef struct s_meshmap_event_entity
{
    uint64_t pool_id, unique_id;
    s_meshmap_vec3 position;
    s_meshmap_bounds body;
} s_meshmap_event_entity;

typedef struct s_meshmap_event
{
    e_meshmap_event_kind kind;
    e_meshmap_event_reason reason;
    unsigned depth; /* e_meshmap_event_scope, including mesh=4. */
    uint32_t id; /* Normalized bank prefix, or complete mesh address. */
    uint64_t generation;
    s_meshmap_event_entity entity;
    size_t occupants_before, occupants_after;
    double fraction; /* Position along the supplied committed movement segment. */
    /* BLOCK data; range events leave these fields zero. */
    e_meshmap_axis axis; /* Blocked movement axis, not the map's orientation. */
    e_meshmap_contact_kind contact_kind;
    s_meshmap_vec3 contact, normal, requested, accepted;
    int boundary, walkable;
} s_meshmap_event;

typedef void (*meshmap_event_context_release_fn)(void *handler_context);
typedef void (*meshmap_event_sink_fn)(const s_meshmap_event *event,
                                      void *handler_context, void *context);
typedef int (*meshmap_event_entity_lookup_fn)(uint64_t pool_id,
                                             s_meshmap_event_entity *entity,
                                             void *context);

typedef struct s_meshmap_event_watch
{
    uint64_t *occupants;
    size_t capacity; /* Logical slots, grown in batches of 150. */
    size_t occupant_count;
    unsigned flags;
    void *context;
    meshmap_event_context_release_fn release;
} s_meshmap_event_watch;

/* Sinks copy/retain records and handlers only. They must not execute scripts,
 * modify the collection, or recursively enter this API during traversal.
 * The adapter dispatches its retained queue after native traversal finishes. */
int meshmap_events_bind(s_meshmap_store *store, meshmap_event_sink_fn sink,
                        meshmap_event_entity_lookup_fn lookup, void *context);
int meshmap_events_set_map_watch(s_meshmap *map, unsigned flags, void *context,
                                 meshmap_event_context_release_fn release);
int meshmap_events_set_bank_watch(s_meshmap_bank *bank, unsigned flags, void *context,
                                  meshmap_event_context_release_fn release);
int meshmap_event_watch_contains(const s_meshmap_event_watch *watch, uint64_t pool_id);

/* NULL previous performs endpoint reconciliation. A previous snapshot enables
 * committed movement crossings, including entry and exit within one update.
 * Parent gates clip child intervals. Boundary-only tangencies between two
 * outside endpoints do not become zero-duration visits. */
int meshmap_events_update_entity(s_meshmap_store *store,
                                 const s_meshmap_event_entity *current,
                                 const s_meshmap_event_entity *previous,
                                 e_meshmap_event_reason reason);
void meshmap_events_remove_entity(s_meshmap_store *store,
                                  const s_meshmap_event_entity *entity,
                                  e_meshmap_event_reason reason);
void meshmap_events_emit_block(s_meshmap_store *store,
                               const s_meshmap_event_entity *entity,
                               const s_meshmap_hit *hit, e_meshmap_axis axis,
                               e_meshmap_contact_kind contact_kind,
                               s_meshmap_vec3 requested, s_meshmap_vec3 accepted);

/* Clear all memberships without emitting events; keep configured handlers.
 * Use before resetting the entity pool or tearing down a level. */
void meshmap_events_reset(s_meshmap_store *store);

/* Numerical-core ownership hooks. Retire children before parents. Store free
 * suppresses exit delivery and releases observer contexts and scratch state. */
void meshmap_events_remove_map(s_meshmap *map);
void meshmap_events_remove_bank(s_meshmap_bank *bank);
void meshmap_events_destroy(s_meshmap_store *store);
void meshmap_events_refresh_path(s_meshmap_store *store, uint32_t id);

#endif
