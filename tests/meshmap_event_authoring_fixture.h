/* Script compilation is covered by the runtime fixture. These captures keep
 * the property/level parser tests focused on routing and argument validation. */
#include "../engine/source/gamelib/meshmap_events_runtime.h"
static unsigned event_script_calls, event_script_depth, event_script_kind;
static uint32_t event_script_id;
static char event_script_path[256];
static unsigned event_entity_removals, event_entity_refreshes;

void meshmap_events_runtime_remove(struct entity *actor)
{
    assert(actor);
    ++event_entity_removals;
}

void meshmap_events_runtime_refresh(struct entity *actor, unsigned reason)
{
    assert(actor && reason == MESHMAP_EVENT_REASON_UPDATE);
    ++event_entity_refreshes;
}

int meshmap_events_script_set(s_meshmap_store *store, unsigned depth, uint32_t id,
                              unsigned kind, const char *path,
                              char *error, size_t capacity)
{
    assert(store);
    ++event_script_calls;
    event_script_depth = depth;
    event_script_id = id;
    event_script_kind = kind;
    snprintf(event_script_path, sizeof(event_script_path), "%s", path ? path : "");
    if(path && !strcmp(path, "invalid-event.c"))
    {
        if(error && capacity) snprintf(error, capacity, "fixture load failure");
        return 0;
    }
    return 1;
}

const char *meshmap_events_script_get(const s_meshmap_store *store, unsigned depth,
                                     uint32_t id, unsigned kind)
{
    assert(store);
    event_script_depth = depth;
    event_script_id = id;
    event_script_kind = kind;
    return "fixture-event.c";
}
