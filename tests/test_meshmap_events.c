#include "meshmap_events.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct test_context
{
    s_meshmap_event events[256];
    int handlers[256];
    size_t count;
    s_meshmap_event_entity entities[8];
    size_t entity_count;
    int releases;
} test_context;

typedef struct test_handler
{
    int id;
    test_context *owner;
} test_handler;

static unsigned checks;
#define CHECK(expression) do { ++checks; if(!(expression)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expression); abort(); } } while(0)

static test_handler *handler(test_context *context, int id)
{
    test_handler *result = malloc(sizeof(*result));
    CHECK(result != NULL);
    result->id = id;
    result->owner = context;
    return result;
}

static void release_handler(void *opaque)
{
    test_handler *value = opaque;
    ++value->owner->releases;
    free(value);
}

static void sink(const s_meshmap_event *event, void *handler_context, void *opaque)
{
    test_context *context = opaque;
    test_handler *value = handler_context;
    CHECK(context->count < 256);
    context->events[context->count] = *event;
    context->handlers[context->count++] = value->id;
}

static int lookup(uint64_t pool_id, s_meshmap_event_entity *entity, void *opaque)
{
    test_context *context = opaque;
    size_t i;
    for(i = 0; i < context->entity_count; ++i)
        if(context->entities[i].pool_id == pool_id)
        {
            *entity = context->entities[i];
            return 1;
        }
    return 0;
}

static s_meshmap_event_entity entity_at(uint64_t pool_id, uint64_t unique_id, double x)
{
    s_meshmap_event_entity entity;
    memset(&entity, 0, sizeof(entity));
    entity.pool_id = pool_id;
    entity.unique_id = unique_id;
    entity.position = (s_meshmap_vec3){x, 2, 3};
    entity.body.min = (s_meshmap_vec3){x - 1, 2, 2};
    entity.body.max = (s_meshmap_vec3){x + 1, 6, 4};
    return entity;
}

static s_meshmap_gate gate(double min_x, double max_x, e_meshmap_gate_mode mode)
{
    s_meshmap_gate result;
    result.enabled = 1;
    result.mode = mode;
    result.bounds.min = (s_meshmap_vec3){min_x, -10, -10};
    result.bounds.max = (s_meshmap_vec3){max_x, 20, 20};
    return result;
}

static s_meshmap_store *store(test_context *context)
{
    s_meshmap_store *result = meshmap_store_create();
    CHECK(result != NULL);
    CHECK(meshmap_events_bind(result, sink, lookup, context));
    return result;
}

static void test_empty_inactive_and_laziness(void)
{
    test_context context = {0};
    s_meshmap_store *collection = store(&context);
    uint32_t id;
    s_meshmap_bank *room;
    s_meshmap_event_entity outside = entity_at(5000, 100, -30);
    s_meshmap_event_entity inside = entity_at(5000, 100, 5);
    s_meshmap_gate bounds = gate(0, 10, MESHMAP_GATE_POSITION);
    CHECK(meshmap_pack_id(2, 3, 4, 7, &id));
    room = meshmap_bank_get(collection, 3, id, 1);
    CHECK(room && room->prefix == (id & ~UINT32_C(63)));
    CHECK(meshmap_bank_set_gate(room, &bounds));
    CHECK(meshmap_events_set_bank_watch(room, MESHMAP_EVENTS_RANGE, handler(&context, 40), release_handler));
    CHECK(collection->map_count == 0);
    CHECK(meshmap_bank_set_slot(&collection->root, 2, 0));
    CHECK(meshmap_events_update_entity(collection, &outside, NULL, MESHMAP_EVENT_REASON_UPDATE));
    CHECK(context.count == 0 && room->event_watch->capacity == 0);
    CHECK(meshmap_events_update_entity(collection, &inside, NULL, MESHMAP_EVENT_REASON_SPAWN));
    CHECK(context.count == 1 && context.events[0].kind == MESHMAP_EVENT_ENTER);
    CHECK(context.events[0].reason == MESHMAP_EVENT_REASON_SPAWN);
    CHECK(context.events[0].depth == MESHMAP_EVENT_SCOPE_ROOM && context.events[0].id == room->prefix);
    CHECK(context.events[0].occupants_before == 0 && context.events[0].occupants_after == 1);
    CHECK(room->event_watch->capacity == 5100 && meshmap_event_watch_contains(room->event_watch, 5000));
    CHECK(room->event_watch->occupant_count == 1);
    CHECK(meshmap_events_update_entity(collection, &inside, NULL, MESHMAP_EVENT_REASON_UPDATE));
    CHECK(context.count == 1);
    outside.pool_id = 20000;
    outside.unique_id = 200;
    CHECK(meshmap_events_update_entity(collection, &outside, NULL, MESHMAP_EVENT_REASON_UPDATE));
    CHECK(room->event_watch->capacity == 5100 && context.count == 1);
    outside = entity_at(5000, 100, 11);
    CHECK(meshmap_events_update_entity(collection, &outside, NULL, MESHMAP_EVENT_REASON_TELEPORT));
    CHECK(context.count == 2 && context.events[1].kind == MESHMAP_EVENT_EXIT);
    CHECK(context.events[1].occupants_after == 0 && room->event_watch->occupant_count == 0);
    meshmap_store_free(collection);
    CHECK(context.releases == 1 && context.count == 2);
}

static void test_hierarchy_order_and_overlap(void)
{
    test_context context = {0};
    s_meshmap_store *collection = store(&context);
    s_meshmap_event_entity inside = entity_at(2, 2002, 5), outside = entity_at(2, 2002, 50);
    s_meshmap_gate bounds = gate(0, 10, MESHMAP_GATE_POSITION);
    uint32_t first_id, second_id;
    s_meshmap *first, *second;
    unsigned depth;
    CHECK(meshmap_pack_id(1, 2, 3, 4, &first_id));
    CHECK(meshmap_pack_id(1, 2, 3, 5, &second_id));
    first = meshmap_create(collection, first_id);
    second = meshmap_create(collection, second_id);
    CHECK(first && second);
    for(depth = 0; depth < 4; ++depth)
    {
        s_meshmap_bank *bank = meshmap_bank_get(collection, depth, first_id, 0);
        CHECK(meshmap_bank_set_gate(bank, &bounds));
        CHECK(meshmap_events_set_bank_watch(bank, MESHMAP_EVENTS_RANGE, handler(&context, (int)depth), release_handler));
    }
    CHECK(meshmap_events_set_map_watch(first, MESHMAP_EVENTS_RANGE, handler(&context, 4), release_handler));
    CHECK(meshmap_events_set_map_watch(second, MESHMAP_EVENTS_RANGE, handler(&context, 5), release_handler));
    CHECK(meshmap_events_update_entity(collection, &inside, NULL, MESHMAP_EVENT_REASON_UPDATE));
    CHECK(context.count == 6);
    for(depth = 0; depth < 6; ++depth)
    {
        CHECK(context.handlers[depth] == (int)depth);
        CHECK(context.events[depth].kind == MESHMAP_EVENT_ENTER);
    }
    CHECK(first->event_watch->occupant_count == 1 && second->event_watch->occupant_count == 1);
    CHECK(meshmap_events_update_entity(collection, &outside, NULL, MESHMAP_EVENT_REASON_UPDATE));
    CHECK(context.count == 12);
    CHECK(context.handlers[6] == 4 && context.handlers[7] == 5);
    for(depth = 0; depth < 4; ++depth) CHECK(context.handlers[8 + depth] == 3 - (int)depth);
    for(depth = 6; depth < 12; ++depth) CHECK(context.events[depth].kind == MESHMAP_EVENT_EXIT);
    CHECK(meshmap_events_update_entity(collection, &outside, NULL, MESHMAP_EVENT_REASON_UPDATE));
    CHECK(context.count == 12);
    meshmap_store_free(collection);
    CHECK(context.releases == 6);
}

static void test_body_and_transient_motion(void)
{
    test_context context = {0};
    s_meshmap_store *collection = store(&context);
    s_meshmap *map = meshmap_create(collection, 0);
    s_meshmap_bank *room = meshmap_bank_get(collection, 3, 0, 0);
    s_meshmap_gate bounds = gate(0, 10, MESHMAP_GATE_BODY);
    s_meshmap_event_entity previous = entity_at(0, 99, -5), current = entity_at(0, 99, 15);
    CHECK(meshmap_bank_set_gate(room, &bounds));
    CHECK(meshmap_set_gate(map, &bounds));
    CHECK(meshmap_events_set_bank_watch(room, MESHMAP_EVENTS_RANGE, handler(&context, 3), release_handler));
    CHECK(meshmap_events_set_map_watch(map, MESHMAP_EVENTS_RANGE, handler(&context, 4), release_handler));
    CHECK(meshmap_events_update_entity(collection, &previous, NULL, MESHMAP_EVENT_REASON_UPDATE));
    CHECK(context.count == 0);
    CHECK(meshmap_events_update_entity(collection, &current, &previous, MESHMAP_EVENT_REASON_MOVE));
    CHECK(context.count == 4);
    CHECK(context.handlers[0] == 3 && context.handlers[1] == 4);
    CHECK(context.handlers[2] == 4 && context.handlers[3] == 3);
    CHECK(fabs(context.events[0].fraction - 0.2) < 1e-12);
    CHECK(fabs(context.events[2].fraction - 0.8) < 1e-12);
    /*
     * Damon V. Caskey
     * 2026-11-29
     * Event positions are interpolated from non-exact binary fractions.
     * Fused multiply-add and separate arithmetic may round differently.
     * Use the same tight tolerance as the fraction checks above so a
     * correct crossing passes on either floating-point implementation.
     */
    CHECK(fabs(context.events[0].entity.position.x + 1.0) < 1e-12);
    CHECK(fabs(context.events[2].entity.position.x - 11.0) < 1e-12);
    CHECK(map->event_watch->occupant_count == 0 && room->event_watch->occupant_count == 0);
    current = entity_at(0, 99, -1);
    CHECK(meshmap_events_update_entity(collection, &current, NULL, MESHMAP_EVENT_REASON_UPDATE));
    CHECK(context.count == 6 && map->event_watch->occupant_count == 1);
    /* Endpoint-only teleport skips the intervening volumes. */
    previous = entity_at(0, 99, -5);
    CHECK(meshmap_events_update_entity(collection, &previous, NULL, MESHMAP_EVENT_REASON_TELEPORT));
    current = entity_at(0, 99, 15);
    CHECK(meshmap_events_update_entity(collection, &current, NULL, MESHMAP_EVENT_REASON_TELEPORT));
    CHECK(context.count == 8 && map->event_watch->occupant_count == 0);
    /* Ancestor clipping excludes a leaf range outside the parent. */
    bounds = gate(30, 40, MESHMAP_GATE_POSITION);
    CHECK(meshmap_bank_set_gate(room, &bounds));
    CHECK(meshmap_events_update_entity(collection, &current, &previous, MESHMAP_EVENT_REASON_MOVE));
    CHECK(context.count == 8);
    meshmap_store_free(collection);
}

static void test_replacement_entity_cleanup_and_context(void)
{
    test_context context = {0};
    s_meshmap_store *collection = store(&context);
    s_meshmap *map = meshmap_create(collection, 0);
    uint64_t old_generation = map->generation, old_bank_generation;
    s_meshmap_bank *room = meshmap_bank_get(collection, 3, 0, 0);
    context.entities[0] = entity_at(3, 1000, 5);
    context.entities[1] = entity_at(4, 1001, 6);
    context.entity_count = 2;
    CHECK(meshmap_events_set_map_watch(map, MESHMAP_EVENTS_RANGE, handler(&context, 1), release_handler));
    CHECK(meshmap_events_update_entity(collection, &context.entities[0], NULL, MESHMAP_EVENT_REASON_SPAWN));
    CHECK(meshmap_events_update_entity(collection, &context.entities[1], NULL, MESHMAP_EVENT_REASON_SPAWN));
    CHECK(map->event_watch->occupant_count == 2 && context.count == 2);
    /* Swapping handlers keeps memberships intact. */
    CHECK(meshmap_events_set_map_watch(map, MESHMAP_EVENTS_RANGE, handler(&context, 2), release_handler));
    CHECK(context.releases == 1 && map->event_watch->occupant_count == 2);
    CHECK(meshmap_events_update_entity(collection, &context.entities[0], NULL, MESHMAP_EVENT_REASON_UPDATE));
    CHECK(context.count == 2);
    meshmap_events_remove_entity(collection, &context.entities[0], MESHMAP_EVENT_REASON_REMOVE);
    CHECK(context.count == 3 && context.handlers[2] == 2);
    CHECK(context.events[2].entity.unique_id == 1000 && context.events[2].occupants_after == 1);
    context.entities[0].unique_id = 2000;
    CHECK(meshmap_events_update_entity(collection, &context.entities[0], NULL, MESHMAP_EVENT_REASON_SPAWN));
    CHECK(context.count == 4 && context.events[3].entity.unique_id == 2000);
    CHECK(meshmap_remove(collection, 0));
    CHECK(context.count == 6 && context.releases == 2);
    CHECK(context.events[4].generation == old_generation && context.events[5].generation == old_generation);
    CHECK(context.events[4].occupants_after == 1 && context.events[5].occupants_after == 0);
    CHECK(meshmap_bank_get(collection, 3, 0, 0) == room);
    map = meshmap_create(collection, 0);
    CHECK(map && map->generation != old_generation);
    CHECK(meshmap_events_set_map_watch(map, MESHMAP_EVENTS_RANGE, handler(&context, 3), release_handler));
    CHECK(meshmap_events_update_entity(collection, &context.entities[0], NULL, MESHMAP_EVENT_REASON_UPDATE));
    CHECK(context.count == 7 && context.events[6].generation == map->generation);
    old_bank_generation = room->generation;
    CHECK(meshmap_events_set_bank_watch(room, MESHMAP_EVENTS_RANGE, handler(&context, 4), release_handler));
    CHECK(meshmap_events_update_entity(collection, &context.entities[0], NULL, MESHMAP_EVENT_REASON_UPDATE));
    CHECK(context.count == 8);
    CHECK(meshmap_bank_remove(collection, 3, 0));
    CHECK(context.count == 10 && context.handlers[8] == 3 && context.handlers[9] == 4);
    CHECK(context.events[9].generation == old_bank_generation);
    room = meshmap_bank_get(collection, 3, 0, 1);
    CHECK(room && room->generation != old_bank_generation);
    CHECK(collection->root.event_children == 0);
    meshmap_store_free(collection);
}

static void test_reconfigure_reset_block_and_teardown(void)
{
    test_context context = {0};
    s_meshmap_store *collection = store(&context);
    s_meshmap *map = meshmap_create(collection, 0);
    s_meshmap_hit hit;
    s_meshmap_vec3 requested = {5, 0, 0}, accepted = {2, 0, 0};
    context.entities[0] = entity_at(1, 88, 1);
    context.entity_count = 1;
    CHECK(meshmap_events_set_map_watch(map, MESHMAP_EVENTS_ALL, handler(&context, 1), release_handler));
    CHECK(meshmap_events_update_entity(collection, &context.entities[0], NULL, MESHMAP_EVENT_REASON_UPDATE));
    memset(&hit, 0, sizeof(hit));
    hit.id = map->id;
    hit.generation = map->generation;
    hit.position = (s_meshmap_vec3){3, 4, 5};
    hit.normal = (s_meshmap_vec3){-1, 0, 0};
    hit.boundary = 1;
    meshmap_events_emit_block(collection, &context.entities[0], &hit, MESHMAP_AXIS_X,
                              MESHMAP_CONTACT_SIDE, requested, accepted);
    CHECK(context.count == 2 && context.events[1].kind == MESHMAP_EVENT_BLOCK);
    CHECK(context.events[1].contact.y == 4 && context.events[1].normal.x == -1);
    CHECK(context.events[1].requested.x == 5 && context.events[1].accepted.x == 2);
    CHECK(context.events[1].occupants_before == 1 && context.events[1].boundary);
    --hit.generation;
    meshmap_events_emit_block(collection, &context.entities[0], &hit, MESHMAP_AXIS_X,
                              MESHMAP_CONTACT_SIDE, requested, accepted);
    CHECK(context.count == 2);
    CHECK(meshmap_events_set_map_watch(map, MESHMAP_EVENT_BLOCK, handler(&context, 2), release_handler));
    CHECK(context.count == 3 && context.events[2].reason == MESHMAP_EVENT_REASON_RECONFIGURE);
    CHECK(context.handlers[2] == 1 && map->event_watch->capacity == 0);
    CHECK(meshmap_events_set_map_watch(map, MESHMAP_EVENTS_RANGE, handler(&context, 3), release_handler));
    CHECK(meshmap_events_update_entity(collection, &context.entities[0], NULL, MESHMAP_EVENT_REASON_UPDATE));
    CHECK(context.count == 4);
    meshmap_events_reset(collection);
    CHECK(context.count == 4 && map->event_watch->capacity == 0 && map->event_watch->occupant_count == 0);
    CHECK(meshmap_events_update_entity(collection, &context.entities[0], NULL, MESHMAP_EVENT_REASON_SPAWN));
    CHECK(context.count == 5);
    meshmap_store_free(collection);
    CHECK(context.count == 5 && context.releases == 3);
}

static void test_recursive_bank_removal(void)
{
    test_context context = {0};
    s_meshmap_store *collection = store(&context);
    uint32_t ids[2];
    s_meshmap_bank *area;
    size_t i;
    uint64_t root_generation = collection->root.generation;
    context.entities[0] = entity_at(0, 500, 0);
    context.entity_count = 1;
    CHECK(meshmap_pack_id(0, 0, 0, 0, &ids[0]));
    CHECK(meshmap_pack_id(0, 1, 1, 1, &ids[1]));
    for(i = 0; i < 2; ++i)
    {
        s_meshmap *map = meshmap_create(collection, ids[i]);
        CHECK(map != NULL);
        CHECK(meshmap_events_set_map_watch(map, MESHMAP_EVENTS_RANGE, handler(&context, (int)i), release_handler));
    }
    area = meshmap_bank_get(collection, 1, 0, 0);
    CHECK(meshmap_events_set_bank_watch(area, MESHMAP_EVENTS_RANGE, handler(&context, 2), release_handler));
    CHECK(meshmap_events_set_bank_watch(&collection->root, MESHMAP_EVENTS_RANGE, handler(&context, 3), release_handler));
    CHECK(meshmap_events_update_entity(collection, &context.entities[0], NULL, MESHMAP_EVENT_REASON_UPDATE));
    CHECK(context.count == 4);
    CHECK(meshmap_bank_remove(collection, 0, 0));
    CHECK(context.count == 8 && context.releases == 4);
    CHECK(context.handlers[4] == 0 && context.handlers[5] == 1 && context.handlers[6] == 2 && context.handlers[7] == 3);
    CHECK(collection->map_count == 0 && collection->bank_count == 1);
    CHECK(collection->root.generation != root_generation);
    CHECK(collection->root.event_children == 0 && collection->root.event_watch == NULL);
    CHECK(meshmap_events_set_bank_watch(&collection->root, MESHMAP_EVENTS_RANGE, handler(&context, 4), release_handler));
    CHECK(meshmap_events_update_entity(collection, &context.entities[0], NULL, MESHMAP_EVENT_REASON_UPDATE));
    CHECK(context.count == 9 && context.handlers[8] == 4);
    meshmap_store_free(collection);
    CHECK(context.releases == 5 && context.count == 9);
}

int main(void)
{
    test_empty_inactive_and_laziness();
    test_hierarchy_order_and_overlap();
    test_body_and_transient_motion();
    test_replacement_entity_cleanup_and_context();
    test_reconfigure_reset_block_and_teardown();
    test_recursive_bank_removal();
    printf("meshmap events: %u checks passed\n", checks);
    return 0;
}
