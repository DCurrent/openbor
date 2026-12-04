/*
 * OpenBOR - http://www.chronocrash.com
 * Copyright (c) OpenBOR Team. All rights reserved. See LICENSE.
 *
 * Numerical traversal only produces records. This adapter retains the exact
 * handler selected for each record and runs it at the simulation boundary.
 * Handlers may consequently replace themselves, remove their node, or load
 * another region without invalidating an active geometry traversal.
 */
#include "openbor.h"
#include "meshmap_events_runtime.h"
#include "entity_pool.h"
#include <stdlib.h>
#include <string.h>

extern s_level *level;
extern entity *self;
extern uint64_t _time;

typedef struct s_meshmap_handler
{
    size_t references;
    Script script;
    char *path;
} s_meshmap_handler;

typedef struct s_meshmap_handlers
{
    s_meshmap_handler *handler[3];
} s_meshmap_handlers;

typedef struct s_meshmap_pending_event
{
    struct s_meshmap_pending_event *next;
    s_meshmap_store *store;
    uint64_t epoch;
    uint64_t tick;
    s_meshmap_handler *handler;
    s_meshmap_event event;
    uint64_t entity_type;
    int64_t playerindex;
} s_meshmap_pending_event;

static s_meshmap_store *runtime_store;
static uint64_t runtime_epoch;
static s_meshmap_pending_event *pending_head, *pending_tail;
static int dispatching;

static int store_observes(const s_meshmap_store *store)
{
    return store && (store->root.event_watch || store->root.event_children);
}

static int handler_index(unsigned kind)
{
    return kind == MESHMAP_EVENT_ENTER ? 0 :
           kind == MESHMAP_EVENT_EXIT ? 1 :
           kind == MESHMAP_EVENT_BLOCK ? 2 : -1;
}

static void handler_release(s_meshmap_handler *handler)
{
    if(!handler || --handler->references) return;
    /* Node lifecycle is described by explicit events. Script_Clear normally
     * invokes a user clear() function; disposal here must not reenter scripts
     * while a bank is being recursively destroyed. This interpreter is owned
     * exclusively by this retained handler. */
    if(handler->script.pinterpreter)
        handler->script.pinterpreter->pClearEntry = NULL;
    Script_Clear(&handler->script, 2);
    free(handler->path);
    free(handler);
}

static void handlers_release(void *opaque)
{
    s_meshmap_handlers *handlers = opaque;
    unsigned i;
    if(!handlers) return;
    for(i = 0; i < 3; ++i) handler_release(handlers->handler[i]);
    free(handlers);
}

static int snapshot_entity(const entity *e, s_meshmap_event_entity *snapshot)
{
    if(!e || e->pool_id == ENTITY_POOL_ID_NONE ||
       entity_pool_get(e->pool_id) != e || !e->unique_id) return 0;
    snapshot->pool_id = e->pool_id;
    snapshot->unique_id = e->unique_id;
    meshmap_entity_range_snapshot(e, &snapshot->position, &snapshot->body);
    return 1;
}

static int lookup_entity(uint64_t pool_id, s_meshmap_event_entity *snapshot, void *context)
{
    entity *e = entity_pool_get(pool_id);
    (void)context;
    return e && e->exists && snapshot_entity(e, snapshot);
}

static void queue_event(const s_meshmap_event *event, void *opaque, void *context)
{
    s_meshmap_handlers *handlers = opaque;
    s_meshmap_pending_event *pending;
    entity *e;
    int index = handler_index(event->kind);
    if(!handlers || index < 0 || !handlers->handler[index]) return;
    /* Gravity may report a crossing and then confirm the same landing after
     * clamping to its base. Keep the first report, which has the fall delta. */
    if(event->kind == MESHMAP_EVENT_BLOCK && event->contact_kind == MESHMAP_CONTACT_LANDING)
    {
        for(pending = pending_head; pending; pending = pending->next)
            if(pending->tick == _time && pending->store == context &&
               pending->event.kind == MESHMAP_EVENT_BLOCK &&
               pending->event.contact_kind == MESHMAP_CONTACT_LANDING &&
               pending->event.entity.pool_id == event->entity.pool_id &&
               pending->event.entity.unique_id == event->entity.unique_id &&
               pending->event.id == event->id && pending->event.generation == event->generation)
                return;
    }
    pending = calloc(1, sizeof(*pending));
    pending->store = context;
    pending->epoch = runtime_epoch;
    pending->tick = _time;
    pending->handler = handlers->handler[index];
    ++pending->handler->references;
    pending->event = *event;
    e = entity_pool_get(event->entity.pool_id);
    if(e && e->unique_id == event->entity.unique_id)
    {
        pending->entity_type = e->modeldata.type;
        pending->playerindex = e->playerindex;
    }
    else pending->playerindex = -1;
    if(pending_tail) pending_tail->next = pending;
    else pending_head = pending;
    pending_tail = pending;
}

void meshmap_events_runtime_discard(s_meshmap_store *store)
{
    s_meshmap_pending_event **link = &pending_head;
    pending_tail = NULL;
    while(*link)
    {
        s_meshmap_pending_event *item = *link;
        if(!store || item->store == store)
        {
            *link = item->next;
            handler_release(item->handler);
            free(item);
        }
        else { pending_tail = item; link = &item->next; }
    }
    if(!store || store == runtime_store)
    {
        if(runtime_store) meshmap_events_reset(runtime_store);
        runtime_store = NULL;
        ++runtime_epoch;
    }
}

static int runtime_attach(s_meshmap_store *store)
{
    if(!store) return 0;
    if(runtime_store != store)
    {
        if(runtime_store) meshmap_events_runtime_discard(runtime_store);
        runtime_store = store;
        ++runtime_epoch;
    }
    return meshmap_events_bind(store, queue_event, lookup_entity, store);
}

static s_meshmap_event_watch *node_watch(const s_meshmap_store *store, unsigned depth,
                                       uint32_t id, uint64_t *generation)
{
    if(depth == MESHMAP_EVENT_SCOPE_MESH)
    {
        const s_meshmap *map = meshmap_get_const(store, id);
        if(generation) *generation = map ? map->generation : 0;
        return map ? map->event_watch : NULL;
    }
    else
    {
        s_meshmap_bank *bank = meshmap_bank_get((s_meshmap_store *)store, depth, id, 0);
        if(generation) *generation = bank ? bank->generation : 0;
        return bank ? bank->event_watch : NULL;
    }
}

const char *meshmap_events_script_get(const s_meshmap_store *store, unsigned depth,
                                     uint32_t id, unsigned kind)
{
    s_meshmap_event_watch *watch = node_watch(store, depth, id, NULL);
    s_meshmap_handlers *handlers = watch ? watch->context : NULL;
    int index = handler_index(kind);
    return handlers && index >= 0 && handlers->handler[index]
        ? handlers->handler[index]->path : "";
}

int meshmap_events_script_set(s_meshmap_store *store, unsigned depth, uint32_t id,
                              unsigned kind, const char *path,
                              char *error, size_t error_capacity)
{
    s_meshmap_handler *handler = NULL;
    s_meshmap_handlers *handlers, *previous;
    s_meshmap_event_watch *watch;
    uint64_t generation, checked_generation, epoch;
    unsigned i, flags = 0;
    int index = handler_index(kind), ok;
    if(error && error_capacity) error[0] = 0;
    if(!store || depth > MESHMAP_EVENT_SCOPE_MESH || index < 0 ||
       (depth != MESHMAP_EVENT_SCOPE_MESH && kind == MESHMAP_EVENT_BLOCK)) return 0;
    node_watch(store, depth, id, &generation);
    if(!generation || !runtime_attach(store)) return 0;
    epoch = runtime_epoch;
    if(path && *path)
    {
        handler = calloc(1, sizeof(*handler));
        handler->references = 1;
        handler->path = malloc(strlen(path) + 1);
        strcpy(handler->path, path);
        Script_Init(&handler->script, "meshmap event", handler->path, 1);
        if(!load_script(&handler->script, handler->path) || !Script_Compile(&handler->script))
        {
            if(error && error_capacity)
                snprintf(error, error_capacity, "could not load meshmap event script '%s'", path);
            handler_release(handler);
            return 0;
        }
        /* init() uses the standard script lifecycle and may run creator code.
         * Re-resolve the node after compilation instead of retaining pointers
         * across that code. */
        if(runtime_store != store || runtime_epoch != epoch || !level || level->meshmaps != store)
        {
            handler_release(handler);
            return 0;
        }
        node_watch(store, depth, id, &checked_generation);
        if(checked_generation != generation) { handler_release(handler); return 0; }
    }
    watch = node_watch(store, depth, id, NULL);
    previous = watch ? watch->context : NULL;
    handlers = calloc(1, sizeof(*handlers));
    for(i = 0; i < 3; ++i)
    {
        if((int)i == index) handlers->handler[i] = handler;
        else if(previous && previous->handler[i])
        {
            handlers->handler[i] = previous->handler[i];
            ++handlers->handler[i]->references;
        }
        if(handlers->handler[i]) flags |= 1u << i;
    }
    if(depth == MESHMAP_EVENT_SCOPE_MESH)
        ok = meshmap_events_set_map_watch(meshmap_get(store, id), flags, handlers, handlers_release);
    else
        ok = meshmap_events_set_bank_watch(meshmap_bank_get(store, depth, id, 0), flags,
                                            handlers, handlers_release);
    if(!ok) handlers_release(handlers);
    return ok;
}

void meshmap_events_runtime_refresh(entity *e, unsigned reason)
{
    s_meshmap_event_entity snapshot;
    if(e && e->exists && level && store_observes(level->meshmaps) &&
       runtime_attach(level->meshmaps) && snapshot_entity(e, &snapshot))
        meshmap_events_update_entity(level->meshmaps, &snapshot, NULL,
                                     (e_meshmap_event_reason)reason);
}

void meshmap_events_runtime_remove(entity *e)
{
    s_meshmap_event_entity snapshot;
    if(level && store_observes(level->meshmaps) && runtime_attach(level->meshmaps) && snapshot_entity(e, &snapshot))
        meshmap_events_remove_entity(level->meshmaps, &snapshot, MESHMAP_EVENT_REASON_REMOVE);
}

static s_meshmap_event_entity translated_snapshot(s_meshmap_event_entity snapshot,
                                                 s_meshmap_vec3 position)
{
    const s_meshmap_vec3 delta = {position.x - snapshot.position.x,
        position.y - snapshot.position.y, position.z - snapshot.position.z};
    snapshot.body.min.x += delta.x; snapshot.body.max.x += delta.x;
    snapshot.body.min.y += delta.y; snapshot.body.max.y += delta.y;
    snapshot.body.min.z += delta.z; snapshot.body.max.z += delta.z;
    snapshot.position = position;
    return snapshot;
}

static void movement_report(entity *e, const s_meshmap_event_entity *before,
                            s_meshmap_vec3 destination, const s_meshmap_entity_result *result)
{
    s_meshmap_event_entity current = *before, previous;
    s_meshmap_store *store = level ? level->meshmaps : NULL;
    size_t i;
    if(!store || !runtime_attach(store)) return;
    if(result->segment_count && !result->path_failed)
    {
        for(i = 0; i < result->segment_count; ++i)
        {
            previous = translated_snapshot(*before, result->segments[i].start);
            current = translated_snapshot(*before, result->segments[i].end);
            meshmap_events_update_entity(store, &current, &previous, MESHMAP_EVENT_REASON_MOVE);
        }
    }
    else
    {
        current = translated_snapshot(*before, destination);
        /* Failed optional trajectory allocation cannot invent a straight path
         * through a blocked corner. Endpoint membership is still reconciled. */
        meshmap_events_update_entity(store, &current, result->path_failed ? NULL : before,
                                     MESHMAP_EVENT_REASON_MOVE);
    }
    current = translated_snapshot(*before, destination);
    for(i = 0; i < result->contact_count; ++i)
    {
        const s_meshmap_entity_contact *contact = &result->contacts[i];
        meshmap_events_emit_block(store, &current, &contact->hit, contact->axis,
            contact->kind, result->requested, result->accepted);
    }
    (void)e;
}

void meshmap_events_runtime_move(entity *e, simulation_real_t *x, simulation_real_t *z)
{
    s_meshmap_event_entity before;
    s_meshmap_entity_result result = {0};
    s_meshmap_vec3 destination;
    if(!e || !e->exists || !level || !store_observes(level->meshmaps) || !snapshot_entity(e, &before))
    { meshmap_entity_move(e, x, z); return; }
    meshmap_entity_move_result(e, x, z, &result);
    /* Damon V. Caskey - 2026-12-03
     * Event collection observes the binary64 endpoint the caller will store.
     * Narrowing it here would make a small accepted move disappear from bank
     * transitions even though the native entity reaches its destination. */
    destination = (s_meshmap_vec3){e->position.x + *x, e->position.y,
                                  e->position.z + *z};
    movement_report(e, &before, destination, &result);
    meshmap_entity_result_clear(&result);
}

simulation_real_t meshmap_events_runtime_vertical(entity *e, simulation_real_t destination_y)
{
    s_meshmap_event_entity before;
    s_meshmap_entity_result result = {0};
    s_meshmap_vec3 destination;
    simulation_real_t accepted;
    if(!e || !e->exists || !level || !store_observes(level->meshmaps) || !snapshot_entity(e, &before))
        return meshmap_entity_vertical(e, destination_y);
    accepted = meshmap_entity_vertical_result(e, destination_y, &result);
    destination = before.position;
    destination.y = accepted;
    movement_report(e, &before, destination, &result);
    meshmap_entity_result_clear(&result);
    return accepted;
}

void meshmap_events_runtime_land(entity *e)
{
    s_meshmap_event_entity before;
    s_meshmap_entity_result result = {0};
    if(!e || !e->exists || !level || !store_observes(level->meshmaps) || !snapshot_entity(e, &before))
    { meshmap_entity_land(e); return; }
    meshmap_entity_land_result(e, &result);
    movement_report(e, &before, before.position, &result);
    meshmap_entity_result_clear(&result);
}

static void local_integer(Script *script, const char *name, int64_t value)
{
    ScriptVariant variant;
    ScriptVariant_Init(&variant);
    ScriptVariant_ChangeType(&variant, VT_INTEGER64);
    variant.llVal = value;
    Script_Set_Local_Variant(script, (char *)name, &variant);
    ScriptVariant_Clear(&variant);
}

static void local_unsigned(Script *script, const char *name, uint64_t value)
{
    ScriptVariant variant;
    ScriptVariant_Init(&variant);
    ScriptVariant_ChangeType(&variant, VT_UINTEGER64);
    variant.ullVal = value;
    Script_Set_Local_Variant(script, (char *)name, &variant);
    ScriptVariant_Clear(&variant);
}

static void local_decimal(Script *script, const char *name, double value)
{
    ScriptVariant variant;
    ScriptVariant_Init(&variant);
    ScriptVariant_ChangeType(&variant, VT_DECIMAL);
    variant.dblVal = value;
    Script_Set_Local_Variant(script, (char *)name, &variant);
    ScriptVariant_Clear(&variant);
}

static void local_pointer(Script *script, const char *name, void *pointer)
{
    ScriptVariant variant;
    ScriptVariant_Init(&variant);
    if(pointer) { ScriptVariant_ChangeType(&variant, VT_PTR); variant.ptrVal = pointer; }
    Script_Set_Local_Variant(script, (char *)name, &variant);
    ScriptVariant_Clear(&variant);
}

/*
 * Damon V. Caskey
 * 2026-12-02
 * Live event subjects use the same stamped identity as other entity locals.
 * EXIT may intentionally expose a retired allocation for callback inspection;
 * preserve that borrowed legacy handle as raw and checkpoint-ineligible.
 */
static void local_entity(Script *script, const char *name, entity *object)
{
    ScriptVariant variant;
    ScriptVariant_Init(&variant);
    if(object && object->exists)
    {
        if(FAILED(ScriptVariant_SetEntity(&variant, object)))
            borShutdown(1, "Fatal: meshmap callback received an entity outside its live pool lifetime.\n");
    }
    else if(object)
    {
        ScriptVariant_ChangeType(&variant, VT_PTR);
        variant.ptrVal = object;
    }
    Script_Set_Local_Variant(script, (char *)name, &variant);
    ScriptVariant_Clear(&variant);
}

static void dispatch_event(s_meshmap_pending_event *pending)
{
    const s_meshmap_event *event = &pending->event;
    Script *script = &pending->handler->script;
    entity *e, *saved_self;
    uint64_t generation, saved_pool, saved_unique;
    static const char *const locals[] = {
        "self", "collection", "event", "reason", "scope", "bank", "id", "generation",
        "area", "sector", "room", "index", "pool_id", "unique_id", "entity_type",
        "playerindex", "occupants_before", "occupants_after", "x", "y", "z",
        "axis", "contact_kind", "contact_x", "contact_y", "contact_z",
        "normal_x", "normal_y", "normal_z", "requested_x", "requested_y", "requested_z",
        "accepted_x", "accepted_y", "accepted_z", "boundary", "walkable", "fraction"
    };
    size_t i;
    if(!level || level->meshmaps != pending->store || runtime_store != pending->store ||
       runtime_epoch != pending->epoch) return;
    if(event->kind != MESHMAP_EVENT_EXIT)
    {
        node_watch(pending->store, event->depth, event->id, &generation);
        if(generation != event->generation) return;
    }
    e = entity_pool_get(event->entity.pool_id);
    if(!e || e->unique_id != event->entity.unique_id) e = NULL;
    if(event->kind != MESHMAP_EVENT_EXIT && (!e || !e->exists)) return;
    saved_self = self;
    saved_pool = saved_self ? saved_self->pool_id : ENTITY_POOL_ID_NONE;
    saved_unique = saved_self ? saved_self->unique_id : 0;
    self = e;
    local_entity(script, "self", e);
    local_pointer(script, "collection", pending->store);
    local_integer(script, "event", event->kind);
    local_integer(script, "reason", event->reason);
    local_integer(script, "scope", event->depth);
    /* Public selectors identify this owner, including individual meshes. */
    local_integer(script, "bank", meshmap_bank_type_from_depth(event->depth));
    local_unsigned(script, "id", event->id);
    local_unsigned(script, "generation", event->generation);
    local_integer(script, "area", event->depth >= 1 ? (int)meshmap_id_slot(event->id, 0) : -1);
    local_integer(script, "sector", event->depth >= 2 ? (int)meshmap_id_slot(event->id, 1) : -1);
    local_integer(script, "room", event->depth >= 3 ? (int)meshmap_id_slot(event->id, 2) : -1);
    local_integer(script, "index", event->depth == 4 ? (int)meshmap_id_slot(event->id, 3) : -1);
    local_unsigned(script, "pool_id", event->entity.pool_id);
    local_unsigned(script, "unique_id", event->entity.unique_id);
    local_unsigned(script, "entity_type", pending->entity_type);
    local_integer(script, "playerindex", pending->playerindex);
    local_unsigned(script, "occupants_before", event->occupants_before);
    local_unsigned(script, "occupants_after", event->occupants_after);
    local_decimal(script, "x", event->entity.position.x);
    local_decimal(script, "y", event->entity.position.y);
    local_decimal(script, "z", event->entity.position.z);
    local_integer(script, "axis", event->axis);
    local_integer(script, "contact_kind", event->contact_kind);
    local_decimal(script, "contact_x", event->contact.x);
    local_decimal(script, "contact_y", event->contact.y);
    local_decimal(script, "contact_z", event->contact.z);
    local_decimal(script, "normal_x", event->normal.x);
    local_decimal(script, "normal_y", event->normal.y);
    local_decimal(script, "normal_z", event->normal.z);
    local_decimal(script, "requested_x", event->requested.x);
    local_decimal(script, "requested_y", event->requested.y);
    local_decimal(script, "requested_z", event->requested.z);
    local_decimal(script, "accepted_x", event->accepted.x);
    local_decimal(script, "accepted_y", event->accepted.y);
    local_decimal(script, "accepted_z", event->accepted.z);
    local_integer(script, "boundary", event->boundary);
    local_integer(script, "walkable", event->walkable);
    local_decimal(script, "fraction", event->fraction);
    Script_Execute(script);
    for(i = 0; i < sizeof(locals) / sizeof(locals[0]); ++i) local_pointer(script, locals[i], NULL);
    self = saved_self && entity_pool_get(saved_pool) == saved_self &&
        saved_self->unique_id == saved_unique ? saved_self : NULL;
}

void meshmap_events_runtime_update(void)
{
    size_t i, capacity;
    s_meshmap_pending_event *batch;
    if(dispatching || !level || !level->meshmaps) return;
    if(!runtime_attach(level->meshmaps)) return;
    capacity = store_observes(level->meshmaps) ? entity_pool_capacity() : 0;
    for(i = 0; i < capacity; ++i)
    {
        entity *e = entity_pool_get(i);
        if(e && e->exists) meshmap_events_runtime_refresh(e, MESHMAP_EVENT_REASON_UPDATE);
    }
    /* Detach a finite batch. Events created by handlers run at the next safe
     * update, avoiding recursive entry loops when scripts move/create nodes. */
    batch = pending_head;
    pending_head = pending_tail = NULL;
    dispatching = 1;
    while(batch)
    {
        s_meshmap_pending_event *next = batch->next;
        dispatch_event(batch);
        handler_release(batch->handler);
        free(batch);
        batch = next;
    }
    dispatching = 0;
}
