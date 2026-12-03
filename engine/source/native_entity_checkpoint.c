/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Entity values and their ownership graph are different checkpoint concerns.
 * Keep an immutable value image, prove that every borrowed owner still lives,
 * then copy values into those existing owners without allocating or invoking
 * callbacks. Never restore an allocation address into a different lifetime.
 */
#include "openbor.h"
#include "native_entity_checkpoint.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

extern entity **ent_list;
extern int ent_list_size, ent_max, ent_count, ent_stack_size;
extern s_level *level;
extern int current_set, max_attack_types, max_animations;
extern entity *self, *textbox, *smartbomber, *stalker, *firstplayer;
extern int stalking;
extern s_lasthit lasthit;
extern uint64_t entity_attack_id_next;

/* Explicit manifests make additions to entity/model/script ownership visible
 * during review. Identity, allocation pointers and script contents are absent
 * from the value publication list. Typed memcpy also preserves native function
 * pointers without converting them to data pointers or integer addresses. */
#define ENTITY_VALUE_FIELDS(X) \
    X(meshmap) X(damage_on_landing) X(binding) X(position) X(velocity) \
    X(energy_state) X(faction) X(modeldata) X(jump) X(rush) X(animation) \
    X(colourmap) X(altbase) X(base) X(base_old) X(destx) X(destz) \
    X(knockdowncount) X(movex) X(movez) X(speedmul) X(combotime) \
    X(guardtime) X(freezetime) X(invinctime) X(knockdowntime) X(magictime) \
    X(maptime) X(command_time) X(mpchargetime) X(next_hit_time) X(nextanim) \
    X(nextattack) X(nextmove) X(nextthink) X(pausetime) X(releasetime) \
    X(sealtime) X(sleeptime) X(stalltime) X(staydown) X(timestamp) \
    X(toss_time) X(turntime) X(recursive_effect_active) X(animpos) \
    X(attack_id_incoming) X(attack_id_outgoing) X(animnum) X(animnum_previous) \
    X(combostep) X(dying) X(dying2) X(escapecount) X(idlemode) X(pathblocked) \
    X(per1) X(per2) X(walkmode) X(guardpoints) X(jugglepoints) \
    X(lifespancountdown) X(map) X(nograb) X(nograb_default) X(playerindex) \
    X(seal) X(sortid) X(death_state) X(last_damage_type) X(spawntype) \
    X(projectile_prime) X(animating) X(idling) X(attacking) X(autokill) \
    X(blocking) X(direction) X(ducking) X(edge) X(invincible) \
    X(normaldamageflipdir) X(projectile) X(rising) X(toexplode) X(running) \
    X(shadow_config_flags) X(update_mark) X(weapon_state) X(arrowon) X(blink) \
    X(boss) X(charging) X(die_on_landing) X(drop) X(falling) X(frozen) \
    X(getting) X(grabwalking) X(hitwall) X(inbackpain) X(inpain) X(jumping) \
    X(noaicontrol) X(tocost) X(turning) X(walking) X(name) X(takeaction) \
    X(think) X(takedamage) X(trymove) X(meta_tag)

#define ENTITY_RELATION_FIELDS(X) \
    X(collided_entity) X(custom_target) X(grabbing) X(hithead) \
    X(landed_on_platform) X(lasthit) X(link) X(opponent) X(owner) \
    X(parent) X(subentity) X(weapent) X(binding.target)

#define MODEL_RESOURCE_FIELDS(X) \
    X(name) X(path) X(child_follow) X(special) X(weapon_properties.weapon_list) \
    X(palette) X(colourmap) X(animation) X(branch) X(defense) X(offense) \
    X(smartbomb) X(hud_popup) X(scripts) X(meta_data) X(test_pointer)

#define ENTITY_OWNER_FIELDS(X) \
    X(drawmethod) X(item_properties) X(defaultmodel) X(defense) X(offense) \
    X(model) X(waypoints) X(scripts) X(recursive_effect_collection) X(varlist) \
    X(meta_data)

#define SCRIPT_OWNER_FIELDS(X) \
    X(animation_script) X(update_script) X(think_script) X(takedamage_script) \
    X(on_bind_update_other_to_self_script) X(on_bind_update_self_to_other_script) \
    X(ondeath_script) X(onkill_script) X(onpain_script) X(onfall_script) \
    X(inhole_script) X(onblocks_script) X(onblockw_script) X(onblockp_script) \
    X(onblocko_script) X(onblockz_script) X(onblocky_script) X(onmovex_script) \
    X(onmovez_script) X(onmovea_script) X(didhit_script) X(onspawn_script) \
    X(key_script) X(didblock_script) X(ondoattack_script) X(onmodelcopy_script) \
    X(ondraw_script) X(onentitycollision_script)

#define FIELD_OFFSET(field) offsetof(entity, field),
static const size_t relation_offsets[] = { ENTITY_RELATION_FIELDS(FIELD_OFFSET) };
#undef FIELD_OFFSET
#define FIELD_OFFSET(field) offsetof(s_scripts, field),
static const size_t script_offsets[] = { SCRIPT_OWNER_FIELDS(FIELD_OFFSET) };
#undef FIELD_OFFSET

enum {
    ENTITY_RELATIONS = sizeof(relation_offsets) / sizeof(relation_offsets[0]),
    ENTITY_SCRIPTS = sizeof(script_offsets) / sizeof(script_offsets[0]),
    GLOBAL_RELATIONS = 7
};

typedef struct s_entity_checkpoint_directory
{
    entity *address;
    uint64_t pool_id;
    s_entity_reference reference;
} s_entity_checkpoint_directory;

typedef struct s_entity_checkpoint_script
{
    Script image;
    uint64_t variable_lifetime;
} s_entity_checkpoint_script;

typedef struct s_entity_checkpoint_value
{
    entity image;
    s_entity_reference reference;
    s_entity_reference relations[ENTITY_RELATIONS];
    s_entity_reference recursive_owners[MAX_RECURSIVE_EFFECTS];
    s_defense *defense;
    s_offense *offense;
    s_recursive_effect *recursive;
    s_drawmethod drawmethod;
    s_item_properties item;
    s_model model, defaultmodel;
    s_scripts scripts;
    s_entity_checkpoint_script contexts[ENTITY_SCRIPTS];
    uint64_t variable_lifetime;
    s_anim **animation_table;
    unsigned char **colourmap_table;
} s_entity_checkpoint_value;

typedef struct s_entity_checkpoint_animation
{
    s_anim *owner;
    s_anim image;
} s_entity_checkpoint_animation;

/* Only retained model graphs may supply these borrowed collision resources.
 * Typed entries distinguish attack/body objects from their containers while
 * allowing last-hit validation by address equality without reading candidates.
 * Smartbombs contribute attack-only entries. */
typedef struct s_entity_checkpoint_collision_resource
{
    s_collision_instance *collision;
    s_attack *attack;
    s_body *body;
} s_entity_checkpoint_collision_resource;

struct s_native_entity_checkpoint
{
    size_t references;
    uint64_t population_epoch, resource_epoch, attack_id_next;
    s_level *level;
    int current_set, list_size, list_max, count, attack_types, animation_slots;
    s_entity_checkpoint_directory *directory;
    s_entity_checkpoint_value *entities;
    s_entity_checkpoint_animation *animations;
    size_t animation_count, animation_capacity;
    unsigned char **palettes;
    size_t palette_count, palette_capacity;
    s_entity_checkpoint_collision_resource *collision_resources;
    size_t collision_resource_count, collision_resource_capacity;
    s_entity_reference globals[GLOBAL_RELATIONS];
    s_lasthit last_hit;
    int stalking;
};

struct s_native_entity_checkpoint_restore
{
    s_native_entity_checkpoint *checkpoint;
};

static int entity_checkpoint_reference_capture(const entity *object,
    s_entity_reference *reference)
{
    memset(reference, 0, sizeof(*reference));
    return !object || entity_reference_capture(object, reference);
}

static int entity_checkpoint_reference_valid(const s_entity_reference *reference)
{
    return !reference->lifetime || entity_reference_resolve(reference) != NULL;
}

static entity *entity_checkpoint_relation(const entity *object, size_t index)
{
    entity *result;
    memcpy(&result, (const char *)object + relation_offsets[index], sizeof(result));
    return result;
}

static Script *entity_checkpoint_script(const s_scripts *scripts, size_t index)
{
    Script *result;
    memcpy(&result, (const char *)scripts + script_offsets[index], sizeof(result));
    return result;
}

/* Resolve registrations without reading the candidate. Registered inactive
 * allocations are valid directory entries too, but never reference targets. */
static int entity_checkpoint_registration(const entity *candidate, uint64_t *slot)
{
    size_t index;
    if(!candidate) return 0;
    for(index = 0; index < entity_pool_capacity(); ++index)
        if(entity_pool_get((uint64_t)index) == candidate)
        {
            *slot = (uint64_t)index;
            return 1;
        }
    return 0;
}

static int entity_checkpoint_population_valid(void)
{
    int index, previous, active = 0;
    size_t registered = 0, slot;
    if(ent_list_size < 0 || ent_max < 0 || ent_count < 0 ||
       ent_count > ent_max || ent_max > ent_list_size || ent_stack_size ||
       (ent_list_size && !ent_list)) return 0;
    for(index = 0; index < ent_list_size; ++index)
    {
        uint64_t registered_slot;
        s_entity_reference reference;
        const entity *object = ent_list[index];
        int active_reference;
        if(!entity_checkpoint_registration(object, &registered_slot)) return 0;
        for(previous = 0; previous < index; ++previous)
            if(ent_list[previous] == object) return 0;
        if(object->pool_id != registered_slot) return 0;
        active_reference = entity_reference_capture(object, &reference);
        if(object->exists)
        {
            if(index >= ent_max || !active_reference ||
               object->unique_id != reference.unique_id) return 0;
            ++active;
        }
        else if(active_reference) return 0;
    }
    for(slot = 0; slot < entity_pool_capacity(); ++slot)
        if(entity_pool_get((uint64_t)slot)) ++registered;
    return registered == (size_t)ent_list_size && active == ent_count;
}

static int entity_checkpoint_boundary(void)
{
    if(!native_input_checkpoint_idle() || !entity_pool_checkpoint_epoch() ||
       !entity_checkpoint_resource_epoch() || (level && level->meshmaps) ||
       !entity_attack_id_next || max_attack_types < 0 || max_animations < 0 ||
       (size_t)max_attack_types + 1 > SIZE_MAX / sizeof(s_defense) ||
       (size_t)max_attack_types + 1 > SIZE_MAX / sizeof(s_offense) ||
       (size_t)max_animations > SIZE_MAX / sizeof(s_anim *)) return 0;
    return entity_checkpoint_population_valid();
}

static void *entity_checkpoint_copy(const void *source, size_t size)
{
    void *result;
    if(!source || !size) return NULL;
    result = (malloc)(size);
    if(result) memcpy(result, source, size);
    return result;
}

static int entity_checkpoint_variable(const Varlist *variables, uint64_t *lifetime)
{
    *lifetime = 0;
    if(!variables) return 1;
    if(variables->magic != varlist_magic || !variables->checkpoint_lifetime) return 0;
    *lifetime = variables->checkpoint_lifetime;
    return 1;
}

static int entity_checkpoint_variable_matches(const Varlist *variables,
    uint64_t lifetime)
{
    if(!variables) return !lifetime;
    return lifetime && variables->magic == varlist_magic &&
        variables->checkpoint_lifetime == lifetime;
}

static int entity_checkpoint_colour_known(const s_native_entity_checkpoint *checkpoint,
    const unsigned char *colour)
{
    size_t index;
    if(!colour) return 1;
    for(index = 0; index < checkpoint->palette_count; ++index)
        if(colour == checkpoint->palettes[index]) return 1;
    return 0;
}

static int entity_checkpoint_add_palette(s_native_entity_checkpoint *checkpoint,
    unsigned char *palette)
{
    size_t capacity;
    unsigned char **replacement;
    if(entity_checkpoint_colour_known(checkpoint, palette)) return 1;
    if(checkpoint->palette_count == checkpoint->palette_capacity)
    {
        capacity = checkpoint->palette_capacity ? checkpoint->palette_capacity : 8;
        if(capacity > SIZE_MAX / 2 / sizeof(*replacement)) return 0;
        capacity *= 2;
        replacement = (realloc)(checkpoint->palettes, capacity * sizeof(*replacement));
        if(!replacement) return 0;
        checkpoint->palettes = replacement;
        checkpoint->palette_capacity = capacity;
    }
    checkpoint->palettes[checkpoint->palette_count++] = palette;
    return 1;
}

static int entity_checkpoint_model_palettes(s_native_entity_checkpoint *checkpoint,
    const s_model *model)
{
    int index;
    if(!model) return 1;
    if(model->maps_loaded < 0 || (model->maps_loaded && !model->colourmap) ||
       (size_t)model->maps_loaded > SIZE_MAX / sizeof(unsigned char *) ||
       !entity_checkpoint_add_palette(checkpoint, model->palette)) return 0;
    for(index = 0; index < model->maps_loaded; ++index)
        if(!entity_checkpoint_add_palette(checkpoint, model->colourmap[index])) return 0;
    return 1;
}

static int entity_checkpoint_animation_known(const s_native_entity_checkpoint *checkpoint,
    const s_anim *animation)
{
    size_t index;
    if(!animation) return 1;
    for(index = 0; index < checkpoint->animation_count; ++index)
        if(checkpoint->animations[index].owner == animation) return 1;
    return 0;
}

static int entity_checkpoint_add_collision_resource(s_native_entity_checkpoint *checkpoint,
    s_collision_instance *collision, s_attack *attack, s_body *body)
{
    s_entity_checkpoint_collision_resource *replacement;
    size_t index, capacity;
    if(!collision && !attack && !body) return 1;
    for(index = 0; index < checkpoint->collision_resource_count; ++index)
    {
        const s_entity_checkpoint_collision_resource *entry = &checkpoint->collision_resources[index];
        if(entry->collision == collision && entry->attack == attack && entry->body == body)
            return 1;
    }
    if(checkpoint->collision_resource_count == checkpoint->collision_resource_capacity)
    {
        capacity = checkpoint->collision_resource_capacity ? checkpoint->collision_resource_capacity : 8;
        if(capacity > SIZE_MAX / 2 / sizeof(*replacement)) return 0;
        capacity *= 2;
        replacement = (realloc)(checkpoint->collision_resources, capacity * sizeof(*replacement));
        if(!replacement) return 0;
        checkpoint->collision_resources = replacement;
        checkpoint->collision_resource_capacity = capacity;
    }
    replacement = &checkpoint->collision_resources[checkpoint->collision_resource_count++];
    replacement->collision = collision;
    replacement->attack = attack;
    replacement->body = body;
    return 1;
}

static int entity_checkpoint_last_hit_supported(const s_native_entity_checkpoint *checkpoint,
    const s_lasthit *hit)
{
    size_t index;
    int collision = !hit->collision_attack;
    int attack = !hit->attack;
    int body_collision = !hit->detect_collision_body;
    int body = !hit->detect_body;
    int attack_collision = !hit->detect_collision_attack;
    if(collision && attack && body_collision && body && attack_collision) return 1;
    for(index = 0; index < checkpoint->collision_resource_count; ++index)
    {
        const s_entity_checkpoint_collision_resource *entry = &checkpoint->collision_resources[index];
        collision |= entry->collision == hit->collision_attack;
        attack |= entry->attack == hit->attack;
        body_collision |= entry->collision == hit->detect_collision_body;
        body |= entry->body == hit->detect_body;
        attack_collision |= entry->collision == hit->detect_collision_attack;
        if(collision && attack && body_collision && body && attack_collision) return 1;
    }
    return 0;
}

static int entity_checkpoint_supported(const entity *object,
    const s_native_entity_checkpoint *checkpoint)
{
    size_t index;
    if(object->waypoints || object->numwaypoints || object->meta_data ||
       object->binding.meta_data || object->modeldata.meta_data ||
       object->modeldata.maps_loaded < 0 ||
       (object->modeldata.maps_loaded && !object->modeldata.colourmap) ||
       (size_t)object->modeldata.maps_loaded > SIZE_MAX / sizeof(unsigned char *) ||
       (object->modeldata.animation && !max_animations) ||
       (!object->recursive_effect_collection && object->recursive_effect_active) ||
       !entity_checkpoint_animation_known(checkpoint, object->animation))
        return 0;
    if(object->defense)
        for(index = 0; index < (size_t)max_attack_types + 1; ++index)
            if(object->defense[index].meta_data) return 0;
    if(object->drawmethod && (object->drawmethod->depth_source ||
       !entity_checkpoint_colour_known(checkpoint, object->drawmethod->table))) return 0;
    return entity_checkpoint_colour_known(checkpoint, object->colourmap);
}

static int entity_checkpoint_add_animation(s_native_entity_checkpoint *checkpoint,
    s_anim *animation)
{
    s_entity_checkpoint_animation *replacement;
    s_collision_collection **tables[3];
    size_t index, capacity, table, frame, slot;
    if(!animation) return 1;
    for(index = 0; index < checkpoint->animation_count; ++index)
        if(checkpoint->animations[index].owner == animation) return 1;
    if(animation->meta_data || animation->numframes < 0 ||
       (uint64_t)animation->numframes > SIZE_MAX / sizeof(*tables[0])) return 0;
    if(checkpoint->animation_count == checkpoint->animation_capacity)
    {
        capacity = checkpoint->animation_capacity ? checkpoint->animation_capacity : 8;
        if(capacity > SIZE_MAX / 2 / sizeof(*replacement)) return 0;
        capacity *= 2;
        replacement = (realloc)(checkpoint->animations, capacity * sizeof(*replacement));
        if(!replacement) return 0;
        checkpoint->animations = replacement;
        checkpoint->animation_capacity = capacity;
    }
    replacement = &checkpoint->animations[checkpoint->animation_count++];
    replacement->owner = animation;
    memcpy(&replacement->image, animation, sizeof(*animation));
    tables[0] = animation->collision_attack;
    tables[1] = animation->collision_body;
    tables[2] = animation->collision_space;
    for(table = 0; table < sizeof(tables) / sizeof(*tables); ++table)
    {
        if(!tables[table]) continue;
        for(frame = 0; frame < (size_t)animation->numframes; ++frame)
        {
            const s_collision_collection *collection = tables[table][frame];
            if(!collection) continue;
            /* Inactive slots retain script-visible resources too. Their
             * allocation identity cannot depend on the current active mask. */
            for(slot = 0; slot < MAX_COLLISION_BOXES_PER_FRAME; ++slot)
            {
                s_collision_instance *collision = collection->slots[slot];
                if(collision && !entity_checkpoint_add_collision_resource(checkpoint,
                    collision, collision->attack, collision->body)) return 0;
            }
        }
    }
    return 1;
}

static int entity_checkpoint_model_resources(s_native_entity_checkpoint *checkpoint,
    const s_model *model)
{
    size_t index;
    if(!model) return 1;
    if(!entity_checkpoint_model_palettes(checkpoint, model) ||
       (model->animation && !max_animations) ||
       !entity_checkpoint_add_collision_resource(checkpoint, NULL, model->smartbomb, NULL))
        return 0;
    if(model->animation)
        for(index = 0; index < (size_t)max_animations; ++index)
            if(!entity_checkpoint_add_animation(checkpoint, model->animation[index])) return 0;
    return 1;
}

static int entity_checkpoint_capture_value(s_native_entity_checkpoint *checkpoint,
    s_entity_checkpoint_value *saved, entity *object)
{
    size_t index;
    size_t attack_count = (size_t)max_attack_types + 1;
    if(!entity_checkpoint_supported(object, checkpoint) ||
       !entity_reference_capture(object, &saved->reference)) return 0;
    memcpy(&saved->image, object, sizeof(*object));
    for(index = 0; index < ENTITY_RELATIONS; ++index)
        if(!entity_checkpoint_reference_capture(entity_checkpoint_relation(object, index),
            &saved->relations[index])) return 0;
    if(object->defense)
    {
        saved->defense = entity_checkpoint_copy(object->defense,
            attack_count * sizeof(*saved->defense));
        if(!saved->defense) return 0;
    }
    if(object->offense)
    {
        saved->offense = entity_checkpoint_copy(object->offense,
            attack_count * sizeof(*saved->offense));
        if(!saved->offense) return 0;
    }
    if(object->drawmethod) memcpy(&saved->drawmethod, object->drawmethod, sizeof(saved->drawmethod));
    if(object->item_properties) memcpy(&saved->item, object->item_properties, sizeof(saved->item));
    if(object->recursive_effect_collection)
    {
        saved->recursive = entity_checkpoint_copy(object->recursive_effect_collection,
            MAX_RECURSIVE_EFFECTS * sizeof(*saved->recursive));
        if(!saved->recursive) return 0;
        for(index = 0; index < MAX_RECURSIVE_EFFECTS; ++index)
            if(!entity_checkpoint_reference_capture(saved->recursive[index].owner,
                &saved->recursive_owners[index])) return 0;
    }
    if(object->model) memcpy(&saved->model, object->model, sizeof(saved->model));
    if(object->defaultmodel) memcpy(&saved->defaultmodel, object->defaultmodel, sizeof(saved->defaultmodel));
    if(!entity_checkpoint_variable(object->varlist, &saved->variable_lifetime)) return 0;
    if(object->scripts)
    {
        memcpy(&saved->scripts, object->scripts, sizeof(saved->scripts));
        for(index = 0; index < ENTITY_SCRIPTS; ++index)
        {
            Script *context = entity_checkpoint_script(object->scripts, index);
            if(!context) continue;
            memcpy(&saved->contexts[index].image, context, sizeof(*context));
            if(!entity_checkpoint_variable(context->varlist,
                &saved->contexts[index].variable_lifetime)) return 0;
        }
    }
    if(object->modeldata.animation)
    {
        saved->animation_table = entity_checkpoint_copy(object->modeldata.animation,
            (size_t)max_animations * sizeof(*saved->animation_table));
        if(!saved->animation_table) return 0;
    }
    if(object->modeldata.maps_loaded)
    {
        saved->colourmap_table = entity_checkpoint_copy(object->modeldata.colourmap,
            (size_t)object->modeldata.maps_loaded * sizeof(*saved->colourmap_table));
        if(!saved->colourmap_table) return 0;
    }
    return 1;
}

static void entity_checkpoint_globals(entity *objects[GLOBAL_RELATIONS])
{
    objects[0] = self;
    objects[1] = textbox;
    objects[2] = smartbomber;
    objects[3] = stalker;
    objects[4] = firstplayer;
    objects[5] = lasthit.target;
    objects[6] = lasthit.attacker;
}

static void entity_checkpoint_release(s_native_entity_checkpoint *checkpoint)
{
    int index;
    if(!checkpoint || --checkpoint->references) return;
    for(index = 0; checkpoint->entities && index < checkpoint->count; ++index)
    {
        s_entity_checkpoint_value *saved = &checkpoint->entities[index];
        (free)(saved->defense);
        (free)(saved->offense);
        (free)(saved->recursive);
        (free)(saved->animation_table);
        (free)(saved->colourmap_table);
    }
    (free)(checkpoint->animations);
    (free)(checkpoint->palettes);
    (free)(checkpoint->collision_resources);
    (free)(checkpoint->entities);
    (free)(checkpoint->directory);
    (free)(checkpoint);
}

void native_entity_checkpoint_free(s_native_entity_checkpoint **owner)
{
    if(!owner || !*owner) return;
    entity_checkpoint_release(*owner);
    *owner = NULL;
}

int native_entity_checkpoint_capture(s_native_entity_checkpoint **owner)
{
    s_native_entity_checkpoint *captured;
    entity *globals[GLOBAL_RELATIONS];
    int index, active = 0;
    if(!entity_checkpoint_boundary() || !owner ||
       (size_t)ent_count > SIZE_MAX / sizeof(*captured->entities) ||
       (size_t)ent_list_size > SIZE_MAX / sizeof(*captured->directory)) return 0;
    captured = (calloc)(1, sizeof(*captured));
    if(!captured) return 0;
    captured->references = 1;
    captured->population_epoch = entity_pool_checkpoint_epoch();
    captured->resource_epoch = entity_checkpoint_resource_epoch();
    captured->level = level;
    captured->current_set = current_set;
    captured->list_size = ent_list_size;
    captured->list_max = ent_max;
    captured->count = ent_count;
    captured->attack_types = max_attack_types;
    captured->animation_slots = max_animations;
    captured->attack_id_next = entity_attack_id_next;
    captured->stalking = stalking;
    memcpy(&captured->last_hit, &lasthit, sizeof(lasthit));
    if(ent_list_size)
    {
        captured->directory = (calloc)((size_t)ent_list_size, sizeof(*captured->directory));
        if(!captured->directory) goto failed;
    }
    if(ent_count)
    {
        captured->entities = (calloc)((size_t)ent_count, sizeof(*captured->entities));
        if(!captured->entities) goto failed;
    }
    /* Damon V. Caskey - 2026-12-02
     * Children can inherit a different resident model's palette. Catalog the
     * complete fixed population before checking palette/animation selections.
     * Current/default source models also contribute their complete tables and
     * smartbomb/collision resources. Never establish ownership by dereferencing
     * a current selection or last-hit candidate: landing damage can leave a
     * stack-local attack pointer in lasthit after its function has returned.
     * Restore uses the owned catalogs after checking generation lifetimes.
     */
    for(index = 0; index < ent_max; ++index)
    {
        const entity *object = ent_list[index];
        if(!object->exists) continue;
        if(!entity_checkpoint_model_resources(captured, &object->modeldata) ||
           !entity_checkpoint_model_resources(captured, object->model) ||
           !entity_checkpoint_model_resources(captured, object->defaultmodel)) goto failed;
    }
    if(!entity_checkpoint_last_hit_supported(captured, &captured->last_hit)) goto failed;
    for(index = 0; index < ent_list_size; ++index)
    {
        s_entity_checkpoint_directory *entry = &captured->directory[index];
        entry->address = ent_list[index];
        entry->pool_id = ent_list[index]->pool_id;
        if(!entry->address->exists) continue;
        if(!entity_reference_capture(entry->address, &entry->reference) ||
           !entity_checkpoint_capture_value(captured, &captured->entities[active++],
               entry->address)) goto failed;
    }
    entity_checkpoint_globals(globals);
    for(index = 0; index < GLOBAL_RELATIONS; ++index)
        if(!entity_checkpoint_reference_capture(globals[index], &captured->globals[index])) goto failed;
    native_entity_checkpoint_free(owner);
    *owner = captured;
    return 1;
failed:
    native_entity_checkpoint_free(&captured);
    return 0;
}

static int entity_checkpoint_value_matches(const s_entity_checkpoint_value *saved,
    const entity *current, const s_native_entity_checkpoint *checkpoint)
{
    size_t index;
    s_entity_reference current_reference;
    if(!current || !current->exists || current->pool_id != saved->reference.pool_id ||
       current->unique_id != saved->reference.unique_id ||
       current->object_type != saved->image.object_type) return 0;
#define CHECK_OWNER(field) if(current->field != saved->image.field) return 0;
    ENTITY_OWNER_FIELDS(CHECK_OWNER)
#undef CHECK_OWNER
#define CHECK_RESOURCE(field) if(current->modeldata.field != saved->image.modeldata.field) return 0;
    MODEL_RESOURCE_FIELDS(CHECK_RESOURCE)
#undef CHECK_RESOURCE
    if(current->modeldata.maps_loaded != saved->image.modeldata.maps_loaded ||
       !entity_checkpoint_supported(current, checkpoint)) return 0;
    if(current->model && memcmp(current->model, &saved->model, sizeof(saved->model))) return 0;
    if(current->defaultmodel && memcmp(current->defaultmodel, &saved->defaultmodel, sizeof(saved->defaultmodel))) return 0;
    if(current->drawmethod && current->drawmethod->table != saved->drawmethod.table) return 0;
    if(current->modeldata.animation && memcmp(current->modeldata.animation,
        saved->animation_table, (size_t)max_animations * sizeof(*saved->animation_table))) return 0;
    if(current->modeldata.maps_loaded && memcmp(current->modeldata.colourmap,
        saved->colourmap_table, (size_t)current->modeldata.maps_loaded * sizeof(*saved->colourmap_table))) return 0;
    for(index = 0; index < ENTITY_RELATIONS; ++index)
        if(!entity_checkpoint_reference_valid(&saved->relations[index]) ||
           !entity_checkpoint_reference_capture(entity_checkpoint_relation(current, index),
               &current_reference)) return 0;
    if(current->recursive_effect_collection)
        for(index = 0; index < MAX_RECURSIVE_EFFECTS; ++index)
            if(!entity_checkpoint_reference_valid(&saved->recursive_owners[index]) ||
               !entity_checkpoint_reference_capture(current->recursive_effect_collection[index].owner,
                   &current_reference)) return 0;
    if(!entity_checkpoint_variable_matches(current->varlist, saved->variable_lifetime)) return 0;
    if(current->scripts)
    {
        if(memcmp(current->scripts, &saved->scripts, sizeof(saved->scripts))) return 0;
        for(index = 0; index < ENTITY_SCRIPTS; ++index)
        {
            Script *context = entity_checkpoint_script(current->scripts, index);
            if(!context) continue;
            if(memcmp(context, &saved->contexts[index].image, sizeof(*context)) ||
               !entity_checkpoint_variable_matches(context->varlist,
                   saved->contexts[index].variable_lifetime)) return 0;
        }
    }
    return 1;
}

static int entity_checkpoint_matches(const s_native_entity_checkpoint *checkpoint)
{
    entity *globals[GLOBAL_RELATIONS];
    s_entity_reference reference;
    size_t index;
    int active = 0;
    /* Check epochs before even evaluating retained allocation addresses. Freed
     * resource pointers must not be dereferenced to discover their retirement.
     * Current directory contents are independently checked against the pool. */
    if(!native_input_checkpoint_idle() || !checkpoint ||
       !checkpoint->population_epoch || !checkpoint->resource_epoch ||
       checkpoint->population_epoch != entity_pool_checkpoint_epoch() ||
       checkpoint->resource_epoch != entity_checkpoint_resource_epoch() ||
       checkpoint->level != level || checkpoint->current_set != current_set ||
       checkpoint->list_size != ent_list_size || checkpoint->list_max != ent_max ||
       checkpoint->count != ent_count || checkpoint->attack_types != max_attack_types ||
       checkpoint->animation_slots != max_animations || !entity_attack_id_next ||
       (level && level->meshmaps) ||
       !entity_checkpoint_population_valid()) return 0;
    if(!entity_checkpoint_last_hit_supported(checkpoint, &checkpoint->last_hit) ||
       !entity_checkpoint_last_hit_supported(checkpoint, &lasthit)) return 0;
    for(index = 0; index < (size_t)ent_list_size; ++index)
    {
        const s_entity_checkpoint_directory *entry = &checkpoint->directory[index];
        entity *current = entity_pool_get(entry->pool_id);
        if(!current || current != entry->address || ent_list[index] != current) return 0;
        if(!entry->reference.lifetime)
        {
            if(current->exists) return 0;
            continue;
        }
        if(entity_reference_resolve(&entry->reference) != current ||
           !entity_checkpoint_value_matches(&checkpoint->entities[active++], current, checkpoint)) return 0;
    }
    for(index = 0; index < checkpoint->animation_count; ++index)
    {
        const s_entity_checkpoint_animation *saved = &checkpoint->animations[index];
        s_anim fixed;
        memcpy(&fixed, saved->owner, sizeof(fixed));
        fixed.hit_count = saved->image.hit_count;
        fixed.attack_one = saved->image.attack_one;
        fixed.quakeframe.cnt = saved->image.quakeframe.cnt;
        if(memcmp(&fixed, &saved->image, sizeof(fixed))) return 0;
    }
    entity_checkpoint_globals(globals);
    for(index = 0; index < GLOBAL_RELATIONS; ++index)
        if(!entity_checkpoint_reference_valid(&checkpoint->globals[index]) ||
           !entity_checkpoint_reference_capture(globals[index], &reference)) return 0;
    return 1;
}

int native_entity_checkpoint_prepare(const s_native_entity_checkpoint *checkpoint,
    s_native_entity_checkpoint_restore **owner)
{
    s_native_entity_checkpoint_restore *plan;
    if(!entity_checkpoint_matches(checkpoint) || !owner || checkpoint->references == SIZE_MAX) return 0;
    plan = (malloc)(sizeof(*plan));
    if(!plan) return 0;
    plan->checkpoint = (s_native_entity_checkpoint *)checkpoint;
    ++plan->checkpoint->references;
    native_entity_checkpoint_discard(owner);
    *owner = plan;
    return 1;
}

int native_entity_checkpoint_validate(const s_native_entity_checkpoint_restore *plan)
{
    return entity_checkpoint_matches(plan ? plan->checkpoint : NULL);
}

int native_entity_checkpoint_player_matches(const s_native_entity_checkpoint_restore *plan,
    const s_entity_reference *reference, int playerindex, int direction,
    uint64_t stalltime, uint64_t command_time)
{
    int index;
    if(!reference || !native_entity_checkpoint_validate(plan)) return 0;
    for(index = 0; index < plan->checkpoint->count; ++index)
    {
        const s_entity_checkpoint_value *saved = &plan->checkpoint->entities[index];
        if(reference->pool_id == saved->reference.pool_id &&
           reference->unique_id == saved->reference.unique_id &&
           reference->lifetime == saved->reference.lifetime)
            return saved->image.playerindex == playerindex &&
                saved->image.direction == direction && saved->image.stalltime == stalltime &&
                saved->image.command_time == command_time;
    }
    return 0;
}

void native_entity_checkpoint_discard(s_native_entity_checkpoint_restore **owner)
{
    s_native_entity_checkpoint_restore *plan;
    if(!owner || !(plan = *owner)) return;
    entity_checkpoint_release(plan->checkpoint);
    (free)(plan);
    *owner = NULL;
}

void native_entity_checkpoint_commit(s_native_entity_checkpoint_restore **owner)
{
    s_native_entity_checkpoint *checkpoint;
    size_t index, relation;
    if(!owner || !*owner) return;
    checkpoint = (*owner)->checkpoint;
    for(index = 0; index < (size_t)checkpoint->count; ++index)
    {
        const s_entity_checkpoint_value *saved = &checkpoint->entities[index];
        entity *current = entity_reference_resolve(&saved->reference);
#define COPY_VALUE(field) memcpy(&current->field, &saved->image.field, sizeof(current->field));
        ENTITY_VALUE_FIELDS(COPY_VALUE)
#undef COPY_VALUE
        for(relation = 0; relation < ENTITY_RELATIONS; ++relation)
        {
            entity *target = entity_reference_resolve(&saved->relations[relation]);
            memcpy((char *)current + relation_offsets[relation], &target, sizeof(target));
        }
        if(saved->defense) memcpy(current->defense, saved->defense,
            ((size_t)checkpoint->attack_types + 1) * sizeof(*saved->defense));
        if(saved->offense) memcpy(current->offense, saved->offense,
            ((size_t)checkpoint->attack_types + 1) * sizeof(*saved->offense));
        if(current->drawmethod) memcpy(current->drawmethod, &saved->drawmethod, sizeof(saved->drawmethod));
        if(current->item_properties) memcpy(current->item_properties, &saved->item, sizeof(saved->item));
        if(saved->recursive)
        {
            memcpy(current->recursive_effect_collection, saved->recursive,
                MAX_RECURSIVE_EFFECTS * sizeof(*saved->recursive));
            for(relation = 0; relation < MAX_RECURSIVE_EFFECTS; ++relation)
                current->recursive_effect_collection[relation].owner =
                    entity_reference_resolve(&saved->recursive_owners[relation]);
        }
    }
    for(index = 0; index < checkpoint->animation_count; ++index)
    {
        const s_entity_checkpoint_animation *saved = &checkpoint->animations[index];
        saved->owner->hit_count = saved->image.hit_count;
        saved->owner->attack_one = saved->image.attack_one;
        saved->owner->quakeframe.cnt = saved->image.quakeframe.cnt;
    }
    self = entity_reference_resolve(&checkpoint->globals[0]);
    textbox = entity_reference_resolve(&checkpoint->globals[1]);
    smartbomber = entity_reference_resolve(&checkpoint->globals[2]);
    stalker = entity_reference_resolve(&checkpoint->globals[3]);
    firstplayer = entity_reference_resolve(&checkpoint->globals[4]);
    memcpy(&lasthit, &checkpoint->last_hit, sizeof(lasthit));
    lasthit.target = entity_reference_resolve(&checkpoint->globals[5]);
    lasthit.attacker = entity_reference_resolve(&checkpoint->globals[6]);
    stalking = checkpoint->stalking;
    entity_attack_id_next = checkpoint->attack_id_next;
    native_entity_checkpoint_discard(owner);
}

int native_entity_checkpoint_restore(const s_native_entity_checkpoint *checkpoint)
{
    s_native_entity_checkpoint_restore *plan = NULL;
    if(!native_entity_checkpoint_prepare(checkpoint, &plan)) return 0;
    if(!native_entity_checkpoint_validate(plan))
    {
        native_entity_checkpoint_discard(&plan);
        return 0;
    }
    native_entity_checkpoint_commit(&plan);
    return 1;
}
