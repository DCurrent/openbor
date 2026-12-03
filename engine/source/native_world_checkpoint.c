/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-03
 * Restore native gameplay values in the same retained world. Stage ownership
 * and resource identity first; publishing the saved clock early would leave
 * live entities and input at different boundaries after a later rejection.
 */
#include "openbor.h"
#include "native_world_checkpoint.h"
#include "native_world_checkpoint_fields.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

extern s_player player[MAX_PLAYERS];
extern s_level *level;
extern s_set_entry *levelsets;
extern int num_difficulties, current_set, current_level, current_stage;
extern int current_spawn, current_palette;
extern e_screen_status screen_status;

#define DECLARE_GLOBAL(type, name) extern type name;
NATIVE_WORLD_GLOBAL_FIELDS(DECLARE_GLOBAL)
#undef DECLARE_GLOBAL
#define DECLARE_GLOBAL(type, name, count) extern type name[count];
NATIVE_WORLD_GLOBAL_ARRAY_FIELDS(DECLARE_GLOBAL)
#undef DECLARE_GLOBAL

typedef struct s_world_checkpoint_globals
{
#define DECLARE_VALUE(type, name) type name;
    NATIVE_WORLD_GLOBAL_FIELDS(DECLARE_VALUE)
#undef DECLARE_VALUE
#define DECLARE_VALUE(type, name, count) type name[count];
    NATIVE_WORLD_GLOBAL_ARRAY_FIELDS(DECLARE_VALUE)
#undef DECLARE_VALUE
} s_world_checkpoint_globals;

/* This value image deliberately has no input queue, entity pointer or metadata
 * owner. The field manifest is shared with capture and publication below. */
typedef struct s_world_checkpoint_player
{
    char name[MAX_NAME_LEN];
    int colourmap;
    uint64_t score, lives, credits;
    int spawnhealth, spawnmp, joining, hasplayed, weapnum, status, meta_tag;
} s_world_checkpoint_player;

#define SCRIPT_OFFSET(field) offsetof(s_level, field),
static const size_t level_script_offsets[] = {
    NATIVE_WORLD_LEVEL_SCRIPT_FIELDS(SCRIPT_OFFSET)
};
#undef SCRIPT_OFFSET

enum { WORLD_SCRIPTS = sizeof(level_script_offsets) / sizeof(level_script_offsets[0]) };

struct s_native_world_checkpoint
{
    size_t references;
    uint64_t population_epoch, resource_epoch;
    s_level *level_owner;
    s_set_entry *set_owner;
    int difficulty_count, set_index, level_index, stage_index;
    int spawn_cursor, palette;
    e_screen_status screen;
    s_world_checkpoint_globals globals;
    s_world_checkpoint_player players[MAX_PLAYERS];
    s_entity_reference player_references[MAX_PLAYERS];
    int input_initialized[MAX_PLAYERS], input_player_index[MAX_PLAYERS];
    s_level level_image;
    s_set_entry set_image;
    uint64_t script_variable_lifetimes[WORLD_SCRIPTS];
};

struct s_native_world_checkpoint_restore
{
    s_native_world_checkpoint *checkpoint;
};

static const Script *world_checkpoint_script(const s_level *image, size_t index)
{
    return (const Script *)((const char *)image + level_script_offsets[index]);
}

static int world_checkpoint_variable(const Varlist *variables, uint64_t *lifetime)
{
    *lifetime = 0;
    if(!variables) return 1;
    if(variables->magic != varlist_magic || !variables->checkpoint_lifetime) return 0;
    *lifetime = variables->checkpoint_lifetime;
    return 1;
}

static int world_checkpoint_level_supported(void)
{
    int index;
    if(!level || !levelsets || num_difficulties <= 0 || current_set < 0 ||
       current_set >= num_difficulties || current_level < 0 || current_stage < 0 ||
       levelsets[current_set].maxplayers < 1 ||
       levelsets[current_set].maxplayers > MAX_PLAYERS ||
       level->meta_data || level->meshmaps) return 0;
#define CHECK_COLLECTION(pointer, count) \
    if(level->count < 0 || (level->count && !level->pointer)) return 0;
    NATIVE_WORLD_LEVEL_COLLECTION_FIELDS(CHECK_COLLECTION)
#undef CHECK_COLLECTION
    if(current_spawn < 0 || current_spawn > level->numspawns ||
       current_palette < 0 || current_palette > level->numpalettes) return 0;
    /* Empty allocated text collections are common after ordinary expiration.
     * Retain those owners, but never resurrect a released text allocation or
     * discard a newly created string by publishing an old pointer. */
    for(index = 0; index < level->numtextobjs; ++index)
        if(level->textobjs[index].text || level->textobjs[index].time ||
           level->textobjs[index].meta_data) return 0;
    return 1;
}

static int world_checkpoint_player_reference(int index, s_entity_reference *reference)
{
    const s_player *current = &player[index];
    entity *object;
    memset(reference, 0, sizeof(*reference));
    if(current->meta_data || current->native_input_entity != current->ent) return 0;
    if(!current->ent) return 1;
    /* Resolve pool identity before dereferencing an association. Borrowed
     * player addresses do not prove that their old allocation still lives. */
    if(!entity_reference_capture(current->ent, reference) ||
       !(object = entity_reference_resolve(reference))) return 0;
    return object->exists && object->pool_id == reference->pool_id &&
        object->unique_id == reference->unique_id && object->playerindex == index;
}

static void world_checkpoint_release(s_native_world_checkpoint *checkpoint)
{
    if(!checkpoint || --checkpoint->references) return;
    (free)(checkpoint);
}

void native_world_checkpoint_free(s_native_world_checkpoint **owner)
{
    if(!owner || !*owner) return;
    world_checkpoint_release(*owner);
    *owner = NULL;
}

int native_world_checkpoint_capture(s_native_world_checkpoint **owner)
{
    s_native_world_checkpoint *captured;
    size_t index;
    if(!native_input_checkpoint_idle() || !owner ||
       !entity_pool_checkpoint_epoch() || !entity_checkpoint_resource_epoch() ||
       !world_checkpoint_level_supported()) return 0;
    captured = (calloc)(1, sizeof(*captured));
    if(!captured) return 0;
    captured->references = 1;
    captured->population_epoch = entity_pool_checkpoint_epoch();
    captured->resource_epoch = entity_checkpoint_resource_epoch();
    captured->level_owner = level;
    captured->set_owner = levelsets;
    captured->difficulty_count = num_difficulties;
    captured->set_index = current_set;
    captured->level_index = current_level;
    captured->stage_index = current_stage;
    captured->spawn_cursor = current_spawn;
    captured->palette = current_palette;
    captured->screen = screen_status;
    memcpy(&captured->level_image, level, sizeof(captured->level_image));
    memcpy(&captured->set_image, &levelsets[current_set], sizeof(captured->set_image));
#define CAPTURE_GLOBAL(type, name) memcpy(&captured->globals.name, &name, sizeof(name));
    NATIVE_WORLD_GLOBAL_FIELDS(CAPTURE_GLOBAL)
#undef CAPTURE_GLOBAL
#define CAPTURE_GLOBAL(type, name, count) memcpy(captured->globals.name, name, sizeof(name));
    NATIVE_WORLD_GLOBAL_ARRAY_FIELDS(CAPTURE_GLOBAL)
#undef CAPTURE_GLOBAL
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        if(!world_checkpoint_player_reference((int)index,
            &captured->player_references[index])) goto failed;
#define CAPTURE_PLAYER(field) \
        memcpy(&captured->players[index].field, &player[index].field, sizeof(player[index].field));
        NATIVE_WORLD_PLAYER_VALUE_FIELDS(CAPTURE_PLAYER)
#undef CAPTURE_PLAYER
        captured->input_initialized[index] = player[index].input.initialized;
        captured->input_player_index[index] = player[index].input.player_index;
    }
    for(index = 0; index < WORLD_SCRIPTS; ++index)
        if(!world_checkpoint_variable(world_checkpoint_script(level, index)->varlist,
            &captured->script_variable_lifetimes[index])) goto failed;
    native_world_checkpoint_free(owner);
    *owner = captured;
    return 1;
failed:
    native_world_checkpoint_free(&captured);
    return 0;
}

static int world_checkpoint_matches(const s_native_world_checkpoint *checkpoint)
{
    size_t index;
    s_level fixed;
    /* Both monotonic generations precede every evaluation of a saved owner.
     * A freed/reused level or script must not be read to discover that its
     * lifetime ended. Native resource mutators invalidate before release. */
    if(!native_input_checkpoint_idle() || !checkpoint ||
       !checkpoint->population_epoch || !checkpoint->resource_epoch ||
       checkpoint->population_epoch != entity_pool_checkpoint_epoch() ||
       checkpoint->resource_epoch != entity_checkpoint_resource_epoch()) return 0;
    if(checkpoint->level_owner != level || checkpoint->set_owner != levelsets ||
       checkpoint->difficulty_count != num_difficulties ||
       checkpoint->set_index != current_set || checkpoint->level_index != current_level ||
       checkpoint->stage_index != current_stage || checkpoint->spawn_cursor != current_spawn ||
       checkpoint->palette != current_palette ||
       (checkpoint->screen & ~IN_SCREEN_SHOW_GO_ARROW) !=
           (screen_status & ~IN_SCREEN_SHOW_GO_ARROW)) return 0;
    /* Check all root owners and counts before inspecting a child allocation.
     * The full fixed image below also covers script-owner structures and
     * future struct members until their ownership is explicitly reviewed. */
#define CHECK_COLLECTION(pointer, count) \
    if(level->pointer != checkpoint->level_image.pointer || \
       level->count != checkpoint->level_image.count) return 0;
    NATIVE_WORLD_LEVEL_COLLECTION_FIELDS(CHECK_COLLECTION)
#undef CHECK_COLLECTION
#define CHECK_OWNER(field) if(level->field != checkpoint->level_image.field) return 0;
    NATIVE_WORLD_LEVEL_OWNER_FIELDS(CHECK_OWNER)
#undef CHECK_OWNER
    if(!world_checkpoint_level_supported() ||
       memcmp(&levelsets[current_set], &checkpoint->set_image, sizeof(checkpoint->set_image))) return 0;
    memcpy(&fixed, level, sizeof(fixed));
#define FIX_VALUE(field) \
    memcpy(&fixed.field, &checkpoint->level_image.field, sizeof(fixed.field));
    NATIVE_WORLD_LEVEL_VALUE_FIELDS(FIX_VALUE)
#undef FIX_VALUE
    if(memcmp(&fixed, &checkpoint->level_image, sizeof(fixed))) return 0;
    for(index = 0; index < WORLD_SCRIPTS; ++index)
    {
        uint64_t lifetime;
        if(!world_checkpoint_variable(world_checkpoint_script(level, index)->varlist, &lifetime) ||
           lifetime != checkpoint->script_variable_lifetimes[index]) return 0;
    }
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
        s_entity_reference current;
        const s_entity_reference *saved = &checkpoint->player_references[index];
        if(!world_checkpoint_player_reference((int)index, &current) ||
           saved->pool_id != current.pool_id || saved->unique_id != current.unique_id ||
           saved->lifetime != current.lifetime ||
           checkpoint->input_initialized[index] != player[index].input.initialized ||
           checkpoint->input_player_index[index] != player[index].input.player_index) return 0;
    }
    return 1;
}

int native_world_checkpoint_prepare(const s_native_world_checkpoint *checkpoint,
    s_native_world_checkpoint_restore **owner)
{
    s_native_world_checkpoint_restore *plan;
    if(!world_checkpoint_matches(checkpoint) || !owner || checkpoint->references == SIZE_MAX) return 0;
    plan = (malloc)(sizeof(*plan));
    if(!plan) return 0;
    plan->checkpoint = (s_native_world_checkpoint *)checkpoint;
    ++plan->checkpoint->references;
    native_world_checkpoint_discard(owner);
    *owner = plan;
    return 1;
}

int native_world_checkpoint_validate(const s_native_world_checkpoint_restore *plan)
{
    return world_checkpoint_matches(plan ? plan->checkpoint : NULL);
}

int native_world_checkpoint_input_matches(const s_native_world_checkpoint_restore *plan,
    uint64_t time, const void *level, int current_set)
{
    if(!native_world_checkpoint_validate(plan)) return 0;
    return plan->checkpoint->globals._time == time &&
        plan->checkpoint->level_owner == level && plan->checkpoint->set_index == current_set;
}

void native_world_checkpoint_discard(s_native_world_checkpoint_restore **owner)
{
    s_native_world_checkpoint_restore *plan;
    if(!owner || !(plan = *owner)) return;
    world_checkpoint_release(plan->checkpoint);
    (free)(plan);
    *owner = NULL;
}

void native_world_checkpoint_commit(s_native_world_checkpoint_restore **owner)
{
    const s_native_world_checkpoint *checkpoint;
    size_t index;
    if(!owner || !*owner) return;
    checkpoint = (*owner)->checkpoint;
#define PUBLISH_GLOBAL(type, name) memcpy(&name, &checkpoint->globals.name, sizeof(name));
    NATIVE_WORLD_GLOBAL_FIELDS(PUBLISH_GLOBAL)
#undef PUBLISH_GLOBAL
#define PUBLISH_GLOBAL(type, name, count) memcpy(name, checkpoint->globals.name, sizeof(name));
    NATIVE_WORLD_GLOBAL_ARRAY_FIELDS(PUBLISH_GLOBAL)
#undef PUBLISH_GLOBAL
    for(index = 0; index < MAX_PLAYERS; ++index)
    {
#define PUBLISH_PLAYER(field) \
        memcpy(&player[index].field, &checkpoint->players[index].field, sizeof(player[index].field));
        NATIVE_WORLD_PLAYER_VALUE_FIELDS(PUBLISH_PLAYER)
#undef PUBLISH_PLAYER
    }
#define PUBLISH_LEVEL(field) \
    memcpy(&level->field, &checkpoint->level_image.field, sizeof(level->field));
    NATIVE_WORLD_LEVEL_VALUE_FIELDS(PUBLISH_LEVEL)
#undef PUBLISH_LEVEL
    screen_status = (screen_status & ~IN_SCREEN_SHOW_GO_ARROW) |
        (checkpoint->screen & IN_SCREEN_SHOW_GO_ARROW);
    native_world_checkpoint_discard(owner);
}

int native_world_checkpoint_restore(const s_native_world_checkpoint *checkpoint)
{
    s_native_world_checkpoint_restore *plan = NULL;
    if(!native_world_checkpoint_prepare(checkpoint, &plan)) return 0;
    if(!native_world_checkpoint_validate(plan))
    {
        native_world_checkpoint_discard(&plan);
        return 0;
    }
    native_world_checkpoint_commit(&plan);
    return 1;
}
