/*
 * OpenBOR - http://www.chronocrash.com
 * Copyright (c) OpenBOR Team. All rights reserved. See LICENSE.
 *
 * Event observation follows authored ranges independently of collision/draw
 * participation. Handlers remain opaque and the sink only queues copied
 * records; arbitrary script execution belongs to the engine adapter.
 */
#include "meshmap_events.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MESHMAP_EVENT_SLOT_BATCH 150u

typedef struct s_meshmap_pending_event
{
    s_meshmap_event event;
    void *handler_context;
    size_t sequence;
} s_meshmap_pending_event;

struct s_meshmap_events
{
    meshmap_event_sink_fn sink;
    meshmap_event_entity_lookup_fn lookup;
    void *context;
    size_t watch_count;
    s_meshmap_pending_event *pending;
    size_t pending_capacity, pending_count;
    int busy;
};

typedef struct s_meshmap_event_interval
{
    double begin, end;
    int present;
} s_meshmap_event_interval;

typedef struct s_meshmap_event_walk
{
    s_meshmap_store *store;
    const s_meshmap_event_entity *current, *previous;
    e_meshmap_event_reason reason;
    int reserve_only;
    size_t pending_needed;
} s_meshmap_event_walk;

static int events_entity_valid(const s_meshmap_event_entity *entity)
{
    return entity && entity->pool_id != UINT64_MAX && entity->unique_id
        && entity->pool_id <= SIZE_MAX - MESHMAP_EVENT_SLOT_BATCH
        && isfinite(entity->position.x) && isfinite(entity->position.y)
        && isfinite(entity->position.z)
        && isfinite(entity->body.min.x) && isfinite(entity->body.min.y)
        && isfinite(entity->body.min.z) && isfinite(entity->body.max.x)
        && isfinite(entity->body.max.y) && isfinite(entity->body.max.z)
        && entity->body.min.x <= entity->body.max.x
        && entity->body.min.y <= entity->body.max.y
        && entity->body.min.z <= entity->body.max.z;
}

static struct s_meshmap_events *events_get(s_meshmap_store *store)
{
    if(store && !store->events) store->events = calloc(1, sizeof(*store->events));
    return store ? store->events : NULL;
}

int meshmap_events_bind(s_meshmap_store *store, meshmap_event_sink_fn sink,
                        meshmap_event_entity_lookup_fn lookup, void *context)
{
    struct s_meshmap_events *events = events_get(store);
    if(!events || events->busy) return 0;
    events->sink = sink;
    events->lookup = lookup;
    events->context = context;
    return 1;
}

int meshmap_event_watch_contains(const s_meshmap_event_watch *watch, uint64_t pool_id)
{
    return watch && pool_id < watch->capacity
        && (watch->occupants[(size_t)pool_id / 64] & (UINT64_C(1) << (pool_id % 64))) != 0;
}

static int events_reserve_slot(s_meshmap_event_watch *watch, uint64_t pool_id)
{
    size_t capacity, words, previous_words;
    uint64_t *occupants;
    if(pool_id < watch->capacity) return 1;
    if(pool_id > SIZE_MAX - MESHMAP_EVENT_SLOT_BATCH) return 0;
    capacity = ((size_t)pool_id / MESHMAP_EVENT_SLOT_BATCH + 1) * MESHMAP_EVENT_SLOT_BATCH;
    if(capacity > SIZE_MAX - 63) return 0;
    words = (capacity + 63) / 64;
    if(words > SIZE_MAX / sizeof(*occupants)) return 0;
    previous_words = (watch->capacity + 63) / 64;
    occupants = realloc(watch->occupants, words * sizeof(*occupants));
    if(!occupants) return 0;
    memset(occupants + previous_words, 0, (words - previous_words) * sizeof(*occupants));
    watch->occupants = occupants;
    watch->capacity = capacity;
    return 1;
}

static void events_fill(s_meshmap_event *event, const s_meshmap_event_entity *entity,
                        unsigned depth, uint32_t id, uint64_t generation,
                        e_meshmap_event_kind kind, e_meshmap_event_reason reason)
{
    memset(event, 0, sizeof(*event));
    event->entity = *entity;
    event->depth = depth;
    event->id = id;
    event->generation = generation;
    event->kind = kind;
    event->reason = reason;
}

static void events_deliver(s_meshmap_store *store, const s_meshmap_event *event,
                           void *handler_context)
{
    struct s_meshmap_events *events = store ? store->events : NULL;
    if(events && events->sink) events->sink(event, handler_context, events->context);
}

/* Clearing a descriptor is also a membership transition. Resolve entity
 * identities while their pool allocations are still alive, before releasing
 * the opaque handler context. The sink retains whichever handler it needs. */
static void events_retire_watch(s_meshmap_store *store, s_meshmap_event_watch *watch,
                                unsigned depth, uint32_t id, uint64_t generation,
                                e_meshmap_event_reason reason, int notify)
{
    struct s_meshmap_events *events = store ? store->events : NULL;
    size_t word;
    if(!watch) return;
    for(word = 0; word < (watch->capacity + 63) / 64; ++word)
    {
        uint64_t bits = watch->occupants[word];
        while(bits)
        {
            unsigned bit = 0;
            uint64_t selected;
            s_meshmap_event_entity entity;
            s_meshmap_event event;
            while(!(bits & (UINT64_C(1) << bit))) ++bit;
            selected = UINT64_C(1) << bit;
            bits &= ~selected;
            watch->occupants[word] &= ~selected;
            memset(&entity, 0, sizeof(entity));
            entity.pool_id = (uint64_t)word * 64 + bit;
            events_fill(&event, &entity, depth, id, generation, MESHMAP_EVENT_EXIT, reason);
            event.occupants_before = watch->occupant_count;
            if(watch->occupant_count) --watch->occupant_count;
            event.occupants_after = watch->occupant_count;
            if(notify && (watch->flags & MESHMAP_EVENT_EXIT) && events && events->lookup
               && events->lookup(entity.pool_id, &entity, events->context))
            {
                event.entity = entity;
                events_deliver(store, &event, watch->context);
            }
        }
    }
    free(watch->occupants);
    watch->occupants = NULL;
    watch->capacity = watch->occupant_count = 0;
}

void meshmap_events_refresh_path(s_meshmap_store *store, uint32_t id)
{
    int depth;
    if(!store || id > MESHMAP_ID_MAX) return;
    for(depth = 3; depth >= 0; --depth)
    {
        s_meshmap_bank *bank = meshmap_bank_get(store, (unsigned)depth, id, 0);
        unsigned slot = meshmap_id_slot(id, (unsigned)depth);
        uint64_t bit = UINT64_C(1) << slot;
        int observed = 0;
        if(!bank) continue;
        if(bank->present_mask & bit)
        {
            if(depth == 3)
            {
                const s_meshmap *map = bank->children[slot];
                observed = map && map->event_watch != NULL;
            }
            else
            {
                const s_meshmap_bank *child = bank->children[slot];
                observed = child && (child->event_watch || child->event_children);
            }
        }
        if(observed) bank->event_children |= bit;
        else bank->event_children &= ~bit;
        if(!bank->event_children && bank->event_observation)
        {
            free(bank->event_observation->occupants);
            free(bank->event_observation);
            bank->event_observation = NULL;
        }
    }
}

static int events_set_watch(s_meshmap_store *store, s_meshmap_event_watch **target,
                            unsigned depth, uint32_t id, uint64_t generation,
                            unsigned flags, void *context,
                            meshmap_event_context_release_fn release)
{
    struct s_meshmap_events *events;
    s_meshmap_event_watch *watch;
    void *old_context;
    meshmap_event_context_release_fn old_release;
    if(!store || (flags & ~MESHMAP_EVENTS_ALL)
       || (depth != MESHMAP_EVENT_SCOPE_MESH && (flags & MESHMAP_EVENT_BLOCK))) return 0;
    events = events_get(store);
    if(!events || events->busy) return 0;
    watch = *target;
    if(!watch && flags)
    {
        watch = calloc(1, sizeof(*watch));
        if(!watch) return 0;
        *target = watch;
        ++events->watch_count;
    }
    if(!watch)
    {
        if(context && release) release(context);
        return 1;
    }
    old_context = watch->context;
    old_release = watch->release;
    if((watch->flags & MESHMAP_EVENTS_RANGE) && !(flags & MESHMAP_EVENTS_RANGE))
        events_retire_watch(store, watch, depth, id, generation,
                            MESHMAP_EVENT_REASON_RECONFIGURE, 1);
    watch->flags = flags;
    watch->context = context;
    watch->release = release;
    if(old_context != context && old_context && old_release) old_release(old_context);
    if(!flags)
    {
        free(watch->occupants);
        if(context && release) release(context);
        free(watch);
        *target = NULL;
        --events->watch_count;
    }
    meshmap_events_refresh_path(store, id);
    return 1;
}

int meshmap_events_set_map_watch(s_meshmap *map, unsigned flags, void *context,
                                 meshmap_event_context_release_fn release)
{
    return map && events_set_watch(map->owner, &map->event_watch, 4, map->id,
                                   map->generation, flags, context, release);
}

int meshmap_events_set_bank_watch(s_meshmap_bank *bank, unsigned flags, void *context,
                                  meshmap_event_context_release_fn release)
{
    return bank && events_set_watch(bank->owner, &bank->event_watch, bank->depth,
                                    bank->prefix, bank->generation, flags, context, release);
}

static int events_clip_positive(long double first, long double last, s_meshmap_event_interval *interval)
{
    double crossing;
    if(first >= 0.0 && last >= 0.0) return 1;
    if(first < 0.0 && last < 0.0) return 0;
    crossing = (double)(first / (first - last));
    if(first < 0.0) interval->begin = fmax(interval->begin, crossing);
    else interval->end = fmin(interval->end, crossing);
    return interval->begin <= interval->end;
}

static s_meshmap_event_interval events_clip_gate(const s_meshmap_gate *gate,
                                                 const s_meshmap_event_entity *first,
                                                 const s_meshmap_event_entity *last,
                                                 s_meshmap_event_interval interval)
{
    const double a_min[3] = {first->body.min.x, first->body.min.y, first->body.min.z};
    const double a_max[3] = {first->body.max.x, first->body.max.y, first->body.max.z};
    const double b_min[3] = {last->body.min.x, last->body.min.y, last->body.min.z};
    const double b_max[3] = {last->body.max.x, last->body.max.y, last->body.max.z};
    const double a_pos[3] = {first->position.x, first->position.y, first->position.z};
    const double b_pos[3] = {last->position.x, last->position.y, last->position.z};
    const double low[3] = {gate->bounds.min.x, gate->bounds.min.y, gate->bounds.min.z};
    const double high[3] = {gate->bounds.max.x, gate->bounds.max.y, gate->bounds.max.z};
    unsigned axis;
    if(!interval.present || !gate->enabled) return interval;
    for(axis = 0; axis < 3; ++axis)
    {
        double first_low = gate->mode == MESHMAP_GATE_BODY ? a_max[axis] : a_pos[axis];
        double last_low = gate->mode == MESHMAP_GATE_BODY ? b_max[axis] : b_pos[axis];
        double first_high = gate->mode == MESHMAP_GATE_BODY ? a_min[axis] : a_pos[axis];
        double last_high = gate->mode == MESHMAP_GATE_BODY ? b_min[axis] : b_pos[axis];
        if(!events_clip_positive((long double)first_low - low[axis], (long double)last_low - low[axis], &interval)
           || !events_clip_positive((long double)high[axis] - first_high, (long double)high[axis] - last_high, &interval))
        {
            interval.present = 0;
            break;
        }
    }
    return interval;
}

static s_meshmap_vec3 events_lerp_vec(s_meshmap_vec3 a, s_meshmap_vec3 b, double fraction)
{
    s_meshmap_vec3 result = {a.x * (1.0 - fraction) + b.x * fraction,
                            a.y * (1.0 - fraction) + b.y * fraction,
                            a.z * (1.0 - fraction) + b.z * fraction};
    return result;
}

static void events_transition(s_meshmap_event_walk *walk, s_meshmap_event_watch *watch,
                              unsigned depth, uint32_t id, uint64_t generation,
                              int inside, double fraction)
{
    struct s_meshmap_events *events = walk->store->events;
    s_meshmap_event event;
    e_meshmap_event_kind kind = inside ? MESHMAP_EVENT_ENTER : MESHMAP_EVENT_EXIT;
    uint64_t bit = UINT64_C(1) << (walk->current->pool_id % 64);
    size_t word = (size_t)walk->current->pool_id / 64;
    if(meshmap_event_watch_contains(watch, walk->current->pool_id) == inside) return;
    events_fill(&event, walk->current, depth, id, generation, kind, walk->reason);
    event.occupants_before = watch->occupant_count;
    if(inside)
    {
        watch->occupants[word] |= bit;
        ++watch->occupant_count;
    }
    else
    {
        watch->occupants[word] &= ~bit;
        --watch->occupant_count;
    }
    event.occupants_after = watch->occupant_count;
    event.fraction = fraction;
    if(walk->previous)
    {
        event.entity.position = events_lerp_vec(walk->previous->position, walk->current->position, fraction);
        event.entity.body.min = events_lerp_vec(walk->previous->body.min, walk->current->body.min, fraction);
        event.entity.body.max = events_lerp_vec(walk->previous->body.max, walk->current->body.max, fraction);
    }
    if((watch->flags & kind) && events->sink)
    {
        s_meshmap_pending_event *pending = &events->pending[events->pending_count];
        pending->event = event;
        pending->handler_context = watch->context;
        pending->sequence = events->pending_count++;
    }
}

static int events_update_watch(s_meshmap_event_walk *walk, s_meshmap_event_watch *watch,
                               unsigned depth, uint32_t id, uint64_t generation,
                               s_meshmap_event_interval interval)
{
    int starts_inside, ends_inside, visits;
    if(!watch || !(watch->flags & MESHMAP_EVENTS_RANGE)) return 1;
    starts_inside = interval.present && interval.begin <= 0.0;
    ends_inside = interval.present && interval.end >= 1.0;
    visits = interval.present && (interval.end > interval.begin || starts_inside || ends_inside);
    if(walk->reserve_only)
    {
        int was_inside = meshmap_event_watch_contains(watch, walk->current->pool_id);
        if(visits && !events_reserve_slot(watch, walk->current->pool_id)) return 0;
        if(!walk->previous)
        {
            if(was_inside != ends_inside
               && (watch->flags & (ends_inside ? MESHMAP_EVENT_ENTER : MESHMAP_EVENT_EXIT)))
                ++walk->pending_needed;
        }
        else
        {
            if(was_inside != starts_inside
               && (watch->flags & (starts_inside ? MESHMAP_EVENT_ENTER : MESHMAP_EVENT_EXIT)))
                ++walk->pending_needed;
            if(visits && !starts_inside && (watch->flags & MESHMAP_EVENT_ENTER)) ++walk->pending_needed;
            if(visits && !ends_inside && (watch->flags & MESHMAP_EVENT_EXIT)) ++walk->pending_needed;
        }
        return 1;
    }
    if(!walk->previous)
    {
        events_transition(walk, watch, depth, id, generation, ends_inside, 1.0);
        return 1;
    }
    /* Reconcile stale start state first. This also initializes observers
     * installed around an entity before its first committed movement. */
    events_transition(walk, watch, depth, id, generation, starts_inside, 0.0);
    if(visits && !starts_inside)
        events_transition(walk, watch, depth, id, generation, 1, interval.begin);
    if(visits && !ends_inside)
        events_transition(walk, watch, depth, id, generation, 0, interval.end);
    return 1;
}

static int events_walk_bank(s_meshmap_event_walk *walk, s_meshmap_bank *bank,
                            s_meshmap_event_interval parent)
{
    s_meshmap_event_interval interval;
    const s_meshmap_event_entity *first = walk->previous ? walk->previous : walk->current;
    int ends_inside;
    unsigned slot;
    if(!bank->event_watch && !bank->event_children) return 1;
    interval = events_clip_gate(&bank->gate, first, walk->current, parent);
    if(!events_update_watch(walk, bank->event_watch, bank->depth, bank->prefix,
                            bank->generation, interval)) return 0;
    /* A rejected ancestor has no new child visits. Its private range bit tells
     * us whether this entity could have old child memberships to retire. */
    if(!interval.present && !meshmap_event_watch_contains(bank->event_observation, walk->current->pool_id))
        return 1;
    ends_inside = interval.present && interval.end >= 1.0;
    if(walk->reserve_only && bank->event_children && ends_inside)
    {
        if(!bank->event_observation)
        {
            bank->event_observation = calloc(1, sizeof(*bank->event_observation));
            if(!bank->event_observation) return 0;
        }
        if(!events_reserve_slot(bank->event_observation, walk->current->pool_id)) return 0;
    }
    for(slot = 0; slot < MESHMAP_BANK_SLOTS; ++slot)
    {
        uint64_t bit = UINT64_C(1) << slot;
        if(!(bank->present_mask & bank->event_children & bit)) continue;
        if(bank->depth == 3)
        {
            s_meshmap *map = bank->children[slot];
            s_meshmap_event_interval map_interval = events_clip_gate(&map->gate, first, walk->current, interval);
            if(!events_update_watch(walk, map->event_watch, 4, map->id, map->generation, map_interval)) return 0;
        }
        else if(!events_walk_bank(walk, bank->children[slot], interval)) return 0;
    }
    if(!walk->reserve_only && bank->event_observation)
    {
        s_meshmap_event_watch *observation = bank->event_observation;
        int was_inside = meshmap_event_watch_contains(observation, walk->current->pool_id);
        if(was_inside != ends_inside)
        {
            uint64_t bit = UINT64_C(1) << (walk->current->pool_id % 64);
            size_t word = (size_t)walk->current->pool_id / 64;
            if(ends_inside)
            {
                observation->occupants[word] |= bit;
                ++observation->occupant_count;
            }
            else
            {
                observation->occupants[word] &= ~bit;
                --observation->occupant_count;
            }
        }
    }
    return 1;
}

static int events_compare_pending(const void *left, const void *right)
{
    const s_meshmap_pending_event *a = left, *b = right;
    if(a->event.fraction < b->event.fraction) return -1;
    if(a->event.fraction > b->event.fraction) return 1;
    if(a->event.kind != b->event.kind)
        return a->event.kind == MESHMAP_EVENT_EXIT ? -1 : 1;
    if(a->event.depth != b->event.depth)
    {
        if(a->event.kind == MESHMAP_EVENT_ENTER)
            return a->event.depth < b->event.depth ? -1 : 1;
        return a->event.depth > b->event.depth ? -1 : 1;
    }
    return a->sequence < b->sequence ? -1 : a->sequence != b->sequence;
}

int meshmap_events_update_entity(s_meshmap_store *store,
                                 const s_meshmap_event_entity *current,
                                 const s_meshmap_event_entity *previous,
                                 e_meshmap_event_reason reason)
{
    struct s_meshmap_events *events = store ? store->events : NULL;
    s_meshmap_event_walk walk;
    s_meshmap_event_interval interval = {0.0, 1.0, 1};
    size_t needed, i;
    if(!events || !events->watch_count) return 1;
    if(events->busy || !events_entity_valid(current)
       || (previous && (!events_entity_valid(previous)
                       || previous->pool_id != current->pool_id
                       || previous->unique_id != current->unique_id))) return 0;
    if(events->watch_count > SIZE_MAX / 3) return 0;
    walk.store = store;
    walk.current = current;
    walk.previous = previous;
    walk.reason = reason;
    walk.reserve_only = 1;
    walk.pending_needed = 0;
    /* Reserve only the entering slots and actual transition records. Observed
     * nodes outside this entity's branches do not enlarge the event scratch
     * buffer merely because they exist in a large world. */
    if(!events_walk_bank(&walk, &store->root, interval)) return 0;
    needed = walk.pending_needed;
    if(events->sink && needed > events->pending_capacity)
    {
        s_meshmap_pending_event *pending;
        if(needed > SIZE_MAX / sizeof(*pending)) return 0;
        pending = realloc(events->pending, needed * sizeof(*pending));
        if(!pending) return 0;
        events->pending = pending;
        events->pending_capacity = needed;
    }
    /* Allocation failure may increase capacity, but leaves state unchanged. */
    events->busy = 1;
    events->pending_count = 0;
    walk.reserve_only = 0;
    events_walk_bank(&walk, &store->root, interval);
    if(events->pending_count > 1)
        qsort(events->pending, events->pending_count, sizeof(*events->pending), events_compare_pending);
    for(i = 0; i < events->pending_count; ++i)
        events_deliver(store, &events->pending[i].event, events->pending[i].handler_context);
    events->pending_count = 0;
    events->busy = 0;
    return 1;
}

static void events_remove_entity_bank(s_meshmap_store *store, s_meshmap_bank *bank,
                                      const s_meshmap_event_entity *entity,
                                      e_meshmap_event_reason reason)
{
    unsigned slot;
    s_meshmap_event_watch *watch = bank->event_watch;
    if(bank->event_observation && meshmap_event_watch_contains(bank->event_observation, entity->pool_id))
    {
        bank->event_observation->occupants[(size_t)entity->pool_id / 64] &= ~(UINT64_C(1) << (entity->pool_id % 64));
        --bank->event_observation->occupant_count;
    }
    for(slot = 0; slot < MESHMAP_BANK_SLOTS; ++slot)
    {
        uint64_t bit = UINT64_C(1) << slot;
        if(!(bank->present_mask & bank->event_children & bit)) continue;
        if(bank->depth == 3)
        {
            s_meshmap *map = bank->children[slot];
            s_meshmap_event_watch *map_watch = map->event_watch;
            if(meshmap_event_watch_contains(map_watch, entity->pool_id))
            {
                s_meshmap_event event;
                events_fill(&event, entity, 4, map->id, map->generation, MESHMAP_EVENT_EXIT, reason);
                event.occupants_before = map_watch->occupant_count;
                map_watch->occupants[(size_t)entity->pool_id / 64] &= ~(UINT64_C(1) << (entity->pool_id % 64));
                event.occupants_after = --map_watch->occupant_count;
                if(map_watch->flags & MESHMAP_EVENT_EXIT) events_deliver(store, &event, map_watch->context);
            }
        }
        else events_remove_entity_bank(store, bank->children[slot], entity, reason);
    }
    if(meshmap_event_watch_contains(watch, entity->pool_id))
    {
        s_meshmap_event event;
        events_fill(&event, entity, bank->depth, bank->prefix, bank->generation, MESHMAP_EVENT_EXIT, reason);
        event.occupants_before = watch->occupant_count;
        watch->occupants[(size_t)entity->pool_id / 64] &= ~(UINT64_C(1) << (entity->pool_id % 64));
        event.occupants_after = --watch->occupant_count;
        if(watch->flags & MESHMAP_EVENT_EXIT) events_deliver(store, &event, watch->context);
    }
}

void meshmap_events_remove_entity(s_meshmap_store *store,
                                  const s_meshmap_event_entity *entity,
                                  e_meshmap_event_reason reason)
{
    if(!store || !store->events || store->events->busy || !entity) return;
    store->events->busy = 1;
    events_remove_entity_bank(store, &store->root, entity, reason);
    store->events->busy = 0;
}

void meshmap_events_emit_block(s_meshmap_store *store,
                               const s_meshmap_event_entity *entity,
                               const s_meshmap_hit *hit, e_meshmap_axis axis,
                               e_meshmap_contact_kind contact_kind,
                               s_meshmap_vec3 requested, s_meshmap_vec3 accepted)
{
    s_meshmap *map;
    s_meshmap_event event;
    if(!store || !entity || !hit || !(map = meshmap_get(store, hit->id))
       || map->generation != hit->generation || !map->event_watch
       || !(map->event_watch->flags & MESHMAP_EVENT_BLOCK)) return;
    events_fill(&event, entity, 4, map->id, map->generation, MESHMAP_EVENT_BLOCK, MESHMAP_EVENT_REASON_MOVE);
    event.occupants_before = event.occupants_after = map->event_watch->occupant_count;
    event.axis = axis;
    event.contact_kind = contact_kind;
    event.contact = hit->position;
    event.normal = hit->normal;
    event.requested = requested;
    event.accepted = accepted;
    event.boundary = hit->boundary;
    event.walkable = hit->walkable;
    events_deliver(store, &event, map->event_watch->context);
}

void meshmap_events_remove_map(s_meshmap *map)
{
    s_meshmap_event_watch *watch;
    if(!map || !(watch = map->event_watch)) return;
    events_retire_watch(map->owner, watch, 4, map->id, map->generation, MESHMAP_EVENT_REASON_REMOVE, 1);
    if(watch->context && watch->release) watch->release(watch->context);
    free(watch);
    map->event_watch = NULL;
    if(map->owner && map->owner->events) --map->owner->events->watch_count;
    meshmap_events_refresh_path(map->owner, map->id);
}

void meshmap_events_remove_bank(s_meshmap_bank *bank)
{
    s_meshmap_event_watch *watch;
    if(!bank) return;
    if(bank->event_observation)
    {
        free(bank->event_observation->occupants);
        free(bank->event_observation);
        bank->event_observation = NULL;
    }
    if(!(watch = bank->event_watch)) return;
    events_retire_watch(bank->owner, watch, bank->depth, bank->prefix, bank->generation,
                        MESHMAP_EVENT_REASON_REMOVE, 1);
    if(watch->context && watch->release) watch->release(watch->context);
    free(watch);
    bank->event_watch = NULL;
    if(bank->owner && bank->owner->events) --bank->owner->events->watch_count;
    meshmap_events_refresh_path(bank->owner, bank->prefix);
}

static void events_reset_bank(s_meshmap_bank *bank)
{
    unsigned slot;
    if(bank->event_watch)
        events_retire_watch(bank->owner, bank->event_watch, bank->depth, bank->prefix,
                            bank->generation, MESHMAP_EVENT_REASON_REMOVE, 0);
    if(bank->event_observation)
        events_retire_watch(bank->owner, bank->event_observation, bank->depth, bank->prefix,
                            bank->generation, MESHMAP_EVENT_REASON_REMOVE, 0);
    for(slot = 0; slot < MESHMAP_BANK_SLOTS; ++slot)
    {
        uint64_t bit = UINT64_C(1) << slot;
        if(!(bank->present_mask & bank->event_children & bit)) continue;
        if(bank->depth == 3)
        {
            s_meshmap *map = bank->children[slot];
            events_retire_watch(bank->owner, map->event_watch, 4, map->id,
                                map->generation, MESHMAP_EVENT_REASON_REMOVE, 0);
        }
        else events_reset_bank(bank->children[slot]);
    }
}

void meshmap_events_reset(s_meshmap_store *store)
{
    if(store && (!store->events || !store->events->busy)) events_reset_bank(&store->root);
}

void meshmap_events_destroy(s_meshmap_store *store)
{
    if(!store || !store->events) return;
    free(store->events->pending);
    free(store->events);
    store->events = NULL;
}
