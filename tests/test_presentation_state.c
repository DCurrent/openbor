/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Production platform geometry, tick maintenance, entity/text rendering and
 * HUD bars, with observational graphics/font/script services. The scene is
 * deliberately bounded: it proves render cadence independence for these
 * native fields, not rollback of arbitrary scripts or the complete world.
 */
#include "openbor.h"
#include "drawmethod_color.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef printf
#undef malloc
#undef calloc
#undef realloc
#undef free

enum { ENTITY_COUNT = 4, TEXT_COUNT = 4, QUEUE_CAPACITY = 128, TEXT_CAPACITY = 48 };
static unsigned checks;
#define CHECK(value) do { ++checks; assert(value); } while(0)

static entity entities[ENTITY_COUNT];
static entity *entity_list[ENTITY_COUNT], *entity_stack[ENTITY_COUNT];
static s_anim animations[ENTITY_COUNT];
static int64_t sprite_ids[ENTITY_COUNT][1];
static simulation_real_t platforms[ENTITY_COUNT][1][8];
static s_scripts scripts[ENTITY_COUNT];
static Script draw_scripts[ENTITY_COUNT];
static s_drawmethod methods[ENTITY_COUNT];
static s_level fixture_level;
static s_textobj text_objects[TEXT_COUNT];
static s_meta_data text_metadata;
static s_barstatus hud;
static int custom_colours[11];
static unsigned char fixture_palette[1024];

entity **ent_list = entity_list, **ent_stack = entity_stack;
entity *self, *smartbomber, *textbox;
s_level *level = &fixture_level;
int ent_max, ent_list_size, ent_stack_size;
uint64_t _time, sprites_loaded;
s_global_config global_config;
simulation_real_t advancex, advancey;
int gfx_x_offset, gfx_y_offset, PLAYER_MIN_Z, PLAYER_MAX_Z;
int current_palette;
unsigned char pal[1024];
s_axis_plane_vertical_int light;
int shadowcolor, shadowalpha, shadowopacity, shadowsprites[6];
int colorbars, hpcolourtable[11], color_white, color_black;

typedef enum e_queue_kind { QUEUE_SPRITE, QUEUE_TEXT, QUEUE_BOX, QUEUE_LINE, QUEUE_SCRIPT } e_queue_kind;
typedef struct s_queue_item
{
    e_queue_kind kind;
    int x, y, z, width, height, id, sortid, colour, has_method;
    s_drawmethod method;
    char text[TEXT_CAPACITY];
} s_queue_item;
typedef struct s_queue_snapshot
{
    size_t count;
    s_queue_item items[QUEUE_CAPACITY];
} s_queue_snapshot;
static s_queue_snapshot queue;
static unsigned text_frees, draw_calls[ENTITY_COUNT], callbacks_in_pass;
static int last_callback_index;

static void fixture_free(void *pointer)
{
    if(pointer) ++text_frees;
    free(pointer);
}

/* The only service allowed to release text in the extracted code is native
 * expiry. Track non-NULL frees, including repeated expiry and redraws. */
#define free fixture_free
s_drawmethod *getDrawMethod(s_anim *animation, ptrdiff_t index);
void drawenemystatus(entity *e);
void execute_ondraw_script(entity *e);
/* Existing dying-flash comparisons mix signed health and unsigned thresholds.
 * Keep their production code intact while retaining strict fixture warnings. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "presentation_state.inc"
#pragma GCC diagnostic pop
#undef free

static s_queue_item *queue_add(e_queue_kind kind)
{
    s_queue_item *item;
    CHECK(queue.count < QUEUE_CAPACITY);
    item = &queue.items[queue.count++];
    memset(item, 0, sizeof(*item));
    item->kind = kind;
    return item;
}

static void record_method(s_queue_item *item, const s_drawmethod *method)
{
    item->has_method = method != NULL;
    if(method) item->method = *method;
}

void spriteq_add_sprite(int x, int y, int z, int id, s_drawmethod *method, int sortid)
{
    s_queue_item *item = queue_add(QUEUE_SPRITE);
    CHECK(!callbacks_in_pass); /* Entity OnDraw is deferred until native sprites. */
    item->x = x; item->y = y; item->z = z; item->id = id; item->sortid = sortid;
    record_method(item, method);
}

void spriteq_add_box(int x, int y, int width, int height, int z, int colour, s_drawmethod *method)
{
    s_queue_item *item = queue_add(QUEUE_BOX);
    item->x = x; item->y = y; item->z = z; item->width = width; item->height = height;
    item->colour = colour;
    record_method(item, method);
}

void spriteq_add_line(int x, int y, int endx, int endy, int z, int colour, s_drawmethod *method)
{
    s_queue_item *item = queue_add(QUEUE_LINE);
    item->x = x; item->y = y; item->z = z; item->width = endx; item->height = endy;
    item->colour = colour;
    record_method(item, method);
}

void font_print_length(int x, int y, int font, int layer, const char *text, size_t length)
{
    s_queue_item *item = queue_add(QUEUE_TEXT);
    CHECK(length < sizeof(item->text));
    item->x = x; item->y = y; item->id = font; item->z = layer;
    memcpy(item->text, text, length);
    item->text[length] = 0;
}

bool Script_IsInitialized(Script *script)
{
    return script != NULL;
}

void execute_ondraw_script(entity *e)
{
    int index;
    ptrdiff_t entity_index = e - entities;
    s_queue_item *item;
    CHECK(entity_index >= 0 && entity_index < ENTITY_COUNT);
    /* Observational creator callback: record the entity and native values
     * visible to OnDraw without writing any world state. */
    for(index = 0; index < ent_max && ent_list[index] != e; ++index) {}
    CHECK(index < ent_max && index > last_callback_index);
    last_callback_index = index;
    ++callbacks_in_pass;
    ++draw_calls[entity_index];
    item = queue_add(QUEUE_SCRIPT);
    item->id = (int)entity_index;
    item->x = (int)e->position.x;
    item->y = (int)e->position.y;
    item->z = (int)e->position.z;
    item->sortid = (int)e->sortid;
}

void drawenemystatus(entity *e) { (void)e; CHECK(0); }
s_drawmethod *getDrawMethod(s_anim *animation, ptrdiff_t index)
{
    (void)animation; (void)index; CHECK(0); return NULL;
}
unsigned char *model_get_colourmap(s_model *model, unsigned index)
{
    (void)model; (void)index; CHECK(0); return NULL;
}
int checkwall_index(simulation_real_t x, simulation_real_t z) { (void)x; (void)z; return WALL_INDEX_NONE; }
int checkwall_below(simulation_real_t x, simulation_real_t z, simulation_real_t y) { (void)x; (void)z; (void)y; return WALL_INDEX_NONE; }
int checkhole(simulation_real_t x, simulation_real_t z) { (void)x; (void)z; return 0; }
simulation_real_t check_basemap(int x, int z) { (void)x; (void)z; return 0.0f; }

static void queue_reset(void)
{
    memset(&queue, 0, sizeof(queue));
    callbacks_in_pass = 0;
    last_callback_index = -1;
}

static void fixture_reset(void)
{
    int index;
    for(index = 0; index < TEXT_COUNT; ++index) free(text_objects[index].text);
    memset(entities, 0, sizeof(entities));
    memset(animations, 0, sizeof(animations));
    memset(platforms, 0, sizeof(platforms));
    memset(scripts, 0, sizeof(scripts));
    memset(&fixture_level, 0, sizeof(fixture_level));
    memset(text_objects, 0, sizeof(text_objects));
    memset(&hud, 0, sizeof(hud));
    memset(draw_calls, 0, sizeof(draw_calls));
    memset(&global_config, 0, sizeof(global_config));
    global_config.game_speed = 100;
    level = &fixture_level;
    level->textobjs = text_objects;
    level->numtextobjs = TEXT_COUNT;
    ent_max = ent_list_size = ENTITY_COUNT;
    ent_stack_size = 0;
    _time = 100;
    sprites_loaded = 100;
    PLAYER_MIN_Z = 160;
    PLAYER_MAX_Z = 240;
    advancex = advancey = 0;
    gfx_x_offset = gfx_y_offset = current_palette = 0;
    self = smartbomber = textbox = NULL;
    light.x = 128; light.y = 128;
    shadowcolor = 64; shadowalpha = BLEND_MULTIPLY + 1; shadowopacity = 200;
    for(index = 0; index < 6; ++index) shadowsprites[index] = 50 + index;
    for(index = 0; index < ENTITY_COUNT; ++index)
    {
        entity *e = &entities[index];
        entity_list[index] = e;
        entity_stack[index] = NULL;
        e->animation = &animations[index];
        sprite_ids[index][0] = index + 1;
        animations[index].sprite = sprite_ids[index];
        e->scripts = &scripts[index];
        scripts[index].ondraw_script = &draw_scripts[index];
        methods[index] = plainmethod;
        e->drawmethod = &methods[index];
        e->direction = DIRECTION_RIGHT;
        e->shadow_config_flags = SHADOW_CONFIG_DISABLED;
        e->modeldata.palette = fixture_palette;
        e->position.x = 100.0f;
        e->position.z = 200.0f;
        e->sortid = 10 + index;
    }
    for(index = 0; index < 11; ++index)
    {
        hpcolourtable[index] = 1000 + index;
        custom_colours[index] = 2000 + index;
    }
    color_white = 999; color_black = 111; colorbars = 0;
    hud.config_flags = STATUS_CONFIG_BORDER_DISABLE;
    hud.size.x = 40; hud.size.y = 6;
    hud.barlayer = 7; hud.backlayer = 3; hud.borderlayer = 9;
    text_frees = 0;
    queue_reset();
}

static void set_text(int index, uint64_t deadline, const char *value)
{
    s_textobj *text = &text_objects[index];
    CHECK(!text->text);
    text->time = deadline;
    text->position.x = 20 + index; text->position.y = 30 + index; text->position.z = 40 + index;
    text->font = 2 + index;
    text->meta_tag = 90 + index;
    text->meta_data = &text_metadata;
    if(value)
    {
        text->text = malloc(strlen(value) + 1);
        CHECK(text->text);
        strcpy(text->text, value);
    }
}

static void set_platform(int index, simulation_real_t y, int64_t sortid)
{
    entity *e = &entities[index];
    simulation_real_t *platform = platforms[index][0];
    e->exists = 1;
    e->position.y = y;
    e->position.z = 200;
    e->sortid = sortid;
    animations[index].platform = platforms[index];
    platform[PLATFORM_UPPERLEFT] = platform[PLATFORM_LOWERLEFT] = -20;
    platform[PLATFORM_UPPERRIGHT] = platform[PLATFORM_LOWERRIGHT] = 20;
    platform[PLATFORM_DEPTH] = 40;
    platform[PLATFORM_HEIGHT] = 10;
}

static void set_stack(int reverse)
{
    set_platform(0, 0, 100);
    set_platform(1, 10, 500);
    entities[2].exists = 1;
    entities[2].position.y = 20;
    entities[2].position.z = 190;
    entities[2].sortid = 900;
    if(reverse)
    {
        entity_list[0] = &entities[2];
        entity_list[1] = &entities[1];
        entity_list[2] = &entities[0];
    }
}

static void compare_method(const s_drawmethod *left, const s_drawmethod *right)
{
#define SAME(field) CHECK(left->field == right->field)
    SAME(table); SAME(config); SAME(alpha); SAME(remap); SAME(fillcolor);
    SAME(rotate); SAME(scalex); SAME(scaley); SAME(shiftx); SAME(centerx); SAME(centery);
    SAME(xrepeat); SAME(yrepeat); SAME(xspan); SAME(yspan);
    SAME(channelr); SAME(channelg); SAME(channelb); SAME(tintmode); SAME(tintcolor);
    SAME(clipx); SAME(clipy); SAME(clipw); SAME(cliph); SAME(resample); SAME(tag); SAME(object_type);
    SAME(depth_source); SAME(depth.override); SAME(depth.adjust0); SAME(depth.adjust65535);
    SAME(affine.m00); SAME(affine.m01); SAME(affine.m10); SAME(affine.m11); SAME(affine.tx); SAME(affine.ty);
#undef SAME
}

static void compare_queue(const s_queue_snapshot *left, const s_queue_snapshot *right)
{
    size_t index;
    CHECK(left->count == right->count);
    for(index = 0; index < left->count; ++index)
    {
        const s_queue_item *l = &left->items[index], *r = &right->items[index];
        CHECK(l->kind == r->kind && l->x == r->x && l->y == r->y && l->z == r->z);
        CHECK(l->width == r->width && l->height == r->height);
        CHECK(l->id == r->id && l->sortid == r->sortid && l->colour == r->colour);
        CHECK(l->has_method == r->has_method && strcmp(l->text, r->text) == 0);
        if(l->has_method) compare_method(&l->method, &r->method);
    }
}

typedef struct s_native_snapshot
{
    uint64_t time;
    unsigned frees;
    int stack_size;
    entity values[ENTITY_COUNT];
    s_drawmethod drawmethods[ENTITY_COUNT];
    s_textobj text[TEXT_COUNT];
    char strings[TEXT_COUNT][TEXT_CAPACITY];
    s_barstatus status;
} s_native_snapshot;

static void snapshot_native(s_native_snapshot *snapshot)
{
    int index;
    snapshot->time = _time;
    snapshot->frees = text_frees;
    snapshot->stack_size = ent_stack_size;
    snapshot->status = hud;
    for(index = 0; index < ENTITY_COUNT; ++index)
    {
        snapshot->values[index] = entities[index];
        snapshot->drawmethods[index] = methods[index];
    }
    for(index = 0; index < TEXT_COUNT; ++index)
    {
        snapshot->text[index] = text_objects[index];
        CHECK(!text_objects[index].text || strlen(text_objects[index].text) < TEXT_CAPACITY);
        strcpy(snapshot->strings[index], text_objects[index].text ? text_objects[index].text : "");
    }
}

static void compare_native(const s_native_snapshot *left, const s_native_snapshot *right)
{
    int index;
    CHECK(left->time == right->time && left->frees == right->frees && left->stack_size == right->stack_size);
    CHECK(left->status.colourtable == right->status.colourtable);
    CHECK(left->status.config_flags == right->status.config_flags);
    CHECK(left->status.size.x == right->status.size.x && left->status.size.y == right->status.size.y);
    CHECK(left->status.barlayer == right->status.barlayer && left->status.backlayer == right->status.backlayer);
    CHECK(left->status.borderlayer == right->status.borderlayer && left->status.shadowlayer == right->status.shadowlayer);
    for(index = 0; index < ENTITY_COUNT; ++index)
    {
        const entity *l = &left->values[index], *r = &right->values[index];
        CHECK(l->sortid == r->sortid && l->exists == r->exists && l->animpos == r->animpos);
        CHECK(l->position.x == r->position.x && l->position.y == r->position.y && l->position.z == r->position.z);
        CHECK(l->base == r->base && l->link == r->link && l->owner == r->owner && l->grabbing == r->grabbing);
        CHECK(l->blink == r->blink && l->direction == r->direction && l->shadow_config_flags == r->shadow_config_flags);
        CHECK(l->drawmethod == r->drawmethod && l->animation == r->animation && l->scripts == r->scripts);
        CHECK(l->modeldata.setlayer == r->modeldata.setlayer && l->modeldata.aimove == r->modeldata.aimove);
        CHECK(l->colourmap == r->colourmap && l->modeldata.palette == r->modeldata.palette);
        compare_method(&left->drawmethods[index], &right->drawmethods[index]);
    }
    for(index = 0; index < TEXT_COUNT; ++index)
    {
        const s_textobj *l = &left->text[index], *r = &right->text[index];
        CHECK(l->time == r->time && l->font == r->font);
        CHECK(l->position.x == r->position.x && l->position.y == r->position.y && l->position.z == r->position.z);
        CHECK(l->meta_data == r->meta_data && l->meta_tag == r->meta_tag);
        CHECK((l->text != NULL) == (r->text != NULL));
        CHECK(strcmp(left->strings[index], right->strings[index]) == 0);
    }
}

static void render_scene(void)
{
    queue_reset();
    display_ents();
    CHECK(ent_stack_size == 0);
    draw_textobjs();
    bar(5, 7, 20, 100, &hud);
}

static void platform_geometry_and_sort_contract(void)
{
    int index;
    static const struct { int linked, grabback, grabbing, partner_back, partner_grabbing, offset; } cases[] =
    {
        {0,0,0,0,0,1}, {0,0,1,0,0,1}, {1,0,0,0,0,1},
        {1,1,0,0,0,2}, {1,0,1,0,0,2}, {1,0,0,1,1,2}, {1,0,0,1,0,1}
    };
    fixture_reset();
    set_platform(0, 0, 1000);
    CHECK(testplatform(&entities[0], 100, 190, NULL));
    CHECK(!testplatform(&entities[0], 100, 190, &entities[0]));
    CHECK(!testplatform(&entities[0], 121, 190, NULL));
    CHECK(!testplatform(&entities[0], 100, 201, NULL));
    CHECK(!testplatform(&entities[0], 100, 159, NULL));
    CHECK(check_platform_below(100, 190, 10, NULL) == &entities[0]);
    CHECK(!check_platform_below(100, 190, 9, NULL));
    for(index = 0; index < (int)(sizeof(cases) / sizeof(cases[0])); ++index)
    {
        entity *rider = &entities[1];
        rider->exists = 1; rider->position.y = 10; rider->position.z = 190; rider->sortid = 77;
        rider->link = cases[index].linked ? &entities[2] : NULL;
        rider->modeldata.grabback = cases[index].grabback;
        rider->grabbing = cases[index].grabbing ? &entities[2] : NULL;
        entities[2].modeldata.grabback = cases[index].partner_back;
        entities[2].grabbing = cases[index].partner_grabbing ? rider : NULL;
        update_entity_sort_ids();
        CHECK(rider->sortid == 1030 + cases[index].offset);
    }
    entities[1].link = NULL;
    entities[1].blink = 1;
    sprite_ids[1][0] = 500;
    entities[1].sortid = 77;
    update_entity_sort_ids();
    CHECK(entities[1].sortid == 1031); /* Hidden and unloaded entities still receive maintenance. */
    entities[0].modeldata.setlayer = 5;
    entities[1].sortid = 77;
    update_entity_sort_ids();
    CHECK(entities[1].sortid == 77);
    entities[0].modeldata.setlayer = 0;
    entities[1].position.y = 9;
    update_entity_sort_ids();
    CHECK(entities[1].sortid == 77);
    entities[1].position.y = 10;
    entities[0].exists = 0;
    update_entity_sort_ids();
    CHECK(entities[1].sortid == 77);
    entities[0].exists = 1;
    level = NULL;
    update_entity_sort_ids();
    CHECK(entities[1].sortid == 77 && !check_platform_below(100, 190, 50, NULL));
    level = &fixture_level;
}

static void sort_width_and_invalid_arithmetic(void)
{
    size_t index;
    static const struct { int64_t base; simulation_real_t offset; int valid; int64_t expected; } cases[] =
    {
        {INT64_C(1) << 50, 1.75f, 1, (INT64_C(1) << 50) + 1},
        {10, -0.75f, 1, 9}, {-10, 0.75f, 1, -9},
        {-2, 2.75f, 1, 0}, {2, -2.75f, 1, 0},
        {INT64_MAX, 1.0f, 0, 0}, {INT64_MIN, -1.0f, 0, 0},
        {INT64_MAX, 0.75f, 1, INT64_MAX}, {INT64_MIN, -0.75f, 1, INT64_MIN},
        {0, -0x1p63f, 1, INT64_MIN}, {-1, -0x1p63f, 0, 0},
        {0, 0x1p63f, 0, 0}, {0, INFINITY, 0, 0}, {0, -INFINITY, 0, 0}, {0, NAN, 0, 0}
    };
    for(index = 0; index < sizeof(cases) / sizeof(cases[0]); ++index)
    {
        int64_t value = 123;
        CHECK(entity_sort_id_add_offset(cases[index].base, cases[index].offset, &value) == cases[index].valid);
        CHECK(value == (cases[index].valid ? cases[index].expected : 123));
    }
    fixture_reset();
    set_platform(0, 0, INT64_C(1) << 50);
    entities[1].exists = 1; entities[1].position.y = 10; entities[1].position.z = 190;
    update_entity_sort_ids();
    CHECK(entities[1].sortid == (INT64_C(1) << 50) + 31);
    entities[0].sortid = INT64_MAX;
    entities[1].sortid = 123;
    update_entity_sort_ids();
    CHECK(entities[1].sortid == 123);
}

static void stack_traversal_contract(void)
{
    int reverse;
    for(reverse = 0; reverse < 2; ++reverse)
    {
        s_native_snapshot before, after;
        fixture_reset();
        set_stack(reverse);
        update_entity_sort_ids();
        CHECK(entities[0].sortid == 100 && entities[1].sortid == 141);
        CHECK(entities[2].sortid == (reverse ? 531 : 172));
        snapshot_native(&before);
        render_scene();
        render_scene();
        snapshot_native(&after);
        compare_native(&before, &after);
        update_entity_sort_ids();
        CHECK(entities[1].sortid == 141 && entities[2].sortid == 172);
    }
}

static void text_lifetime_contract(void)
{
    s_native_snapshot before, after;
    char *expired, *future;
    uint64_t resource_epoch;
    fixture_reset();
    set_text(0, 0, "persistent");
    set_text(1, 101, "future");
    set_text(2, 100, "expired");
    set_text(3, 101, NULL);
    expired = text_objects[2].text; future = text_objects[1].text;
    resource_epoch = entity_checkpoint_resource_epoch();
    snapshot_native(&before);
    draw_textobjs();
    CHECK(queue.count == 2 && strcmp(queue.items[0].text, "persistent") == 0);
    CHECK(strcmp(queue.items[1].text, "future") == 0);
    queue_reset(); draw_textobjs();
    snapshot_native(&after);
    compare_native(&before, &after);
    CHECK(text_objects[2].text == expired && text_objects[1].text == future && text_frees == 0);
    CHECK(entity_checkpoint_resource_epoch() == resource_epoch);
    expire_textobjs();
    CHECK(entity_checkpoint_resource_epoch() != resource_epoch);
    CHECK(text_frees == 1 && !text_objects[2].text && !text_objects[2].time);
    CHECK(!text_objects[2].font && !text_objects[2].position.x && !text_objects[2].position.y && !text_objects[2].position.z);
    CHECK(text_objects[2].meta_tag == 92 && text_objects[2].meta_data == &text_metadata);
    CHECK(text_objects[1].time == 101 && text_objects[1].text == future);
    _time = 101;
    expire_textobjs();
    CHECK(text_frees == 2 && !text_objects[1].text && !text_objects[1].time);
    CHECK(!text_objects[3].time && !text_objects[3].font && !text_objects[3].position.x);
    CHECK(text_objects[3].meta_tag == 93 && text_objects[3].meta_data == &text_metadata);
    resource_epoch = entity_checkpoint_resource_epoch();
    expire_textobjs();
    CHECK(entity_checkpoint_resource_epoch() == resource_epoch);
    queue_reset(); draw_textobjs();
    CHECK(text_frees == 2 && queue.count == 1 && strcmp(queue.items[0].text, "persistent") == 0);
    level = NULL;
    expire_textobjs(); queue_reset(); draw_textobjs();
    CHECK(text_frees == 2 && !queue.count);
    level = &fixture_level;
}

static void owner_mirror_and_drawmethod_contract(void)
{
    int star, global_self;
    for(star = 0; star < 2; ++star)
    {
        s_native_snapshot before, after;
        s_queue_snapshot expected;
        fixture_reset();
        entities[0].exists = entities[1].exists = 1;
        entities[0].sortid = 700;
        entities[1].sortid = 50;
        entities[1].owner = &entities[0];
        entities[1].modeldata.aimove = star ? AIMOVE1_STAR : 0;
        entities[1].direction = DIRECTION_LEFT;
        methods[1].clipw = 20; methods[1].cliph = 30;
        methods[1].clipx = 2; methods[1].clipy = 3;
        methods[1].config |= DRAWMETHOD_CONFIG_FLIP_ROTATE;
        methods[1].rotate = 45;
        level->mirror = 1;
        snapshot_native(&before);
        render_scene(); expected = queue;
        CHECK(expected.items[2].kind == QUEUE_SPRITE && expected.items[2].id == 2);
        CHECK(expected.items[2].sortid == (star ? 50 : 701));
        CHECK(expected.items[3].sortid == ent_list_size * 100 - (star ? 50 : 701));
        CHECK(expected.items[2].method.rotate == 315 && expected.items[2].method.clipx == 102);
        for(global_self = 0; global_self < 3; ++global_self)
        {
            self = global_self ? &entities[3] : NULL;
            entities[3].position.z = global_self == 1 ? MIRROR_Z - 20 : MIRROR_Z + 20;
            entities[3].modeldata.aimove = global_self == 1 ? AIMOVE1_STAR : 0;
            snapshot_native(&before);
            render_scene();
            compare_queue(&expected, &queue);
            snapshot_native(&after);
            compare_native(&before, &after);
        }
        self = NULL;
        entities[1].position.z = MIRROR_Z - 1;
        queue_reset(); display_ents();
        CHECK(queue.count == 4); /* Owner's two sprites and both deferred callbacks. */
        CHECK(queue.items[2].kind == QUEUE_SCRIPT && queue.items[3].kind == QUEUE_SCRIPT);
    }
    fixture_reset();
    entities[0].exists = 1;
    entities[0].shadow_config_flags = SHADOW_CONFIG_GRAPHIC_REPLICA_GROUND | SHADOW_CONFIG_GRAPHIC_STATIC_GROUND;
    entities[0].modeldata.shadow = 1;
    methods[0].config |= DRAWMETHOD_CONFIG_FLIP_Y;
    methods[0].scaley = 300;
    {
        s_native_snapshot before, after;
        s_queue_snapshot expected;
        snapshot_native(&before);
        render_scene(); expected = queue;
        CHECK(queue.items[0].sortid == 10 && queue.items[1].sortid == 0 && queue.items[2].sortid == 0);
        CHECK(queue.items[2].id == shadowsprites[0]);
        render_scene(); compare_queue(&expected, &queue);
        snapshot_native(&after); compare_native(&before, &after);
    }
}

static void hud_configuration_contract(void)
{
    unsigned flags;
    int custom;
    for(flags = 0; flags < 16; ++flags)
    {
        for(custom = 0; custom < 2; ++custom)
        {
            s_native_snapshot before, after;
            s_queue_snapshot expected;
            int index;
            fixture_reset();
            hud.config_flags = flags;
            hud.colourtable = custom ? &custom_colours : NULL;
            colorbars = flags & 1;
            snapshot_native(&before);
            bar(5, 7, 20, 100, &hud); expected = queue;
            CHECK(queue.count == ((flags & STATUS_CONFIG_BORDER_DISABLE) ? 2u : 8u));
            CHECK(queue.items[0].colour >= (custom ? 2000 : 1000));
            CHECK(queue.items[1].colour >= (custom ? 2000 : 1000));
            queue_reset(); bar(5, 7, 20, 100, &hud);
            compare_queue(&expected, &queue);
            snapshot_native(&after); compare_native(&before, &after);
            for(index = 0; index < 11; ++index)
                CHECK(hpcolourtable[index] == 1000 + index && custom_colours[index] == 2000 + index);
            if(!custom)
            {
                hud.colourtable = &hpcolourtable;
                queue_reset(); bar(5, 7, 20, 100, &hud);
                compare_queue(&expected, &queue);
            }
        }
    }
    fixture_reset();
    bar(5, 7, 20, 100, &hud);
    CHECK(queue.items[0].x == 6 && queue.items[0].y == 8 && queue.items[0].width == 40 && queue.items[0].height == 6);
    CHECK(queue.items[0].colour == 1001 && queue.items[0].method.alpha == BLEND_MULTIPLY + 1);
    CHECK(queue.items[1].width == 20 && queue.items[1].colour == 1002 && !queue.items[1].has_method);
    CHECK(!hud.colourtable);
}

static void render_cadence_contract(void)
{
    static s_native_snapshot baseline[3];
    static s_queue_snapshot baseline_queue;
    int reverse, renders, tick, pass, index;
    for(reverse = 0; reverse < 2; ++reverse)
    {
        for(renders = 0; renders <= 3; renders += renders ? 2 : 1)
        {
            fixture_reset();
            set_stack(reverse);
            set_text(0, 0, "persistent");
            set_text(1, 101, "one tick");
            set_text(2, 103, "three ticks");
            set_text(3, 105, "later");
            for(tick = 0; tick < 3; ++tick)
            {
                s_native_snapshot before, after;
                /* Controlled postlogic scene changes. Tick integration/order
                 * is separately exercised by test_input_tick_engine.c. */
                entities[0].sortid = 100 + tick * 10;
                entities[2].position.z = 190 + tick;
                ++_time;
                update_entity_sort_ids();
                expire_textobjs();
                snapshot_native(&before);
                for(pass = 0; pass < renders; ++pass) render_scene();
                snapshot_native(&after);
                compare_native(&before, &after);
                if(!renders) baseline[tick] = after;
                else compare_native(&baseline[tick], &after);
            }
            CHECK(_time == 103 && text_frees == 2);
            for(index = 0; index < 3; ++index) CHECK(draw_calls[index] == (unsigned)(renders * 3));
            CHECK(!draw_calls[3]);
            /* One common presentation probe after identical native ticks. */
            render_scene();
            if(!renders) baseline_queue = queue;
            else compare_queue(&baseline_queue, &queue);
            for(index = 0; index < 3; ++index) CHECK(draw_calls[index] == (unsigned)(renders * 3 + 1));
        }
    }
}

int main(void)
{
    platform_geometry_and_sort_contract();
    sort_width_and_invalid_arithmetic();
    stack_traversal_contract();
    text_lifetime_contract();
    owner_mirror_and_drawmethod_contract();
    hud_configuration_contract();
    render_cadence_contract();
    fixture_reset();
    printf("Presentation state tests passed (%u checks).\n", checks);
    return 0;
}
