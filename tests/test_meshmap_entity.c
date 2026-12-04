/* Exercise the production entity adapter against real sparse terrain stores.
 * These cases describe movement outcomes, rather than repeating its algorithm. */
#include "openbor.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef malloc
#undef calloc
#undef realloc
#undef free

s_level *level;
s_global_config global_config = {.game_speed = 100};
static s_level stage;
static unsigned assertions;
#define REQUIRE(condition) do { ++assertions; if(!(condition)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); exit(1); } } while(0)
#define NEAR(actual, expected) REQUIRE(fabs((double)(actual) - (expected)) < 0.025)

static void scene(void)
{
    if(level) meshmap_store_free(level->meshmaps);
    memset(&stage, 0, sizeof(stage));
    level = &stage;
    level->meshmaps = meshmap_store_create();
    REQUIRE(level->meshmaps != NULL);
}

static entity actor(simulation_real_t x, simulation_real_t y, simulation_real_t z, int height)
{
    entity e;
    memset(&e, 0, sizeof(e));
    meshmap_entity_initialize(&e);
    e.position = (s_axis_principal_real){x, y, z};
    e.modeldata.size.x = 2;
    e.modeldata.size.y = height;
    e.base = MESHMAP_ENTITY_VOID_BASE;
    return e;
}

static s_meshmap *flat(uint32_t id, e_meshmap_axis axis, double x, double y,
                       double z, double spacing_u, double spacing_v, double displacement)
{
    const uint16_t pixels[4] = {1, 1, 1, 1};
    s_meshmap *map = meshmap_create(level->meshmaps, id);
    s_meshmap_config config;
    REQUIRE(map != NULL);
    meshmap_config_default(&config);
    config.axis = axis;
    config.origin = (s_meshmap_vec3){x, y, z};
    config.spacing_u = spacing_u;
    config.spacing_v = spacing_v;
    config.min_height = config.max_height = displacement;
    REQUIRE(meshmap_configure(map, &config));
    REQUIRE(meshmap_set_geometry(map, 2, 2, pixels, "fixture"));
    return map;
}

static void move(entity *e, simulation_real_t dx, simulation_real_t dz)
{
    meshmap_entity_move(e, &dx, &dz);
    e->position.x += dx;
    e->position.z += dz;
}

static void test_ground_and_holes(void)
{
    entity e;
    s_meshmap *map;
    scene();
    map = flat(0, MESHMAP_AXIS_Y, -10, 0, -10, 20, 20, -1200);
    e = actor(0, -1200, 0, 4);
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    NEAR(e.base, -1200);
    REQUIRE(e.meshmap.support_id == 0);
    NEAR(meshmap_entity_pit_depth(&e), -1450);
    e.position.y = -1100;
    e.velocity.y = -200;
    NEAR(meshmap_entity_vertical(&e, -1300), -1200);
    REQUIRE(e.meshmap.support_id == 0);
    REQUIRE(meshmap_set_sample(map, 0, 0, 0));
    e.position.y = -1200;
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    REQUIRE(e.base == MESHMAP_ENTITY_VOID_BASE);
    REQUIRE(e.meshmap.support_id == -1);
    NEAR(meshmap_entity_vertical(&e, -1210), -1210);
}

static void test_slopes(void)
{
    const uint16_t samples[4] = {1, 65535, 1, 65535};
    entity e;
    s_meshmap *map;
    s_meshmap_config config;
    scene();
    map = flat(0, MESHMAP_AXIS_Y, 0, 0, 0, 10, 10, 0);
    config = map->config;
    config.max_height = 2;
    REQUIRE(meshmap_configure(map, &config));
    REQUIRE(meshmap_set_geometry(map, 2, 2, samples, "ramp"));
    e = actor(0, 0, 5, 3);
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    move(&e, 2, 0);
    NEAR(e.position.x, 2);
    NEAR(e.position.y, 0.4);
    REQUIRE(e.meshmap.support_id == 0);

    config.max_height = 20;
    REQUIRE(meshmap_configure(map, &config));
    e = actor(0, 0, 5, 3);
    e.base = 0;
    move(&e, 2, 0);
    REQUIRE(e.position.x < 0.05);
    NEAR(e.position.y, 0);
}

/* Gravity's resting tolerance can finish a fall just before the feet cross
 * a mesh. Support must identify the receiver on that first clamped tick,
 * while a nearby higher legacy floor must keep its independent identity. */
static void test_landing_support_identity(void)
{
    const double floor_y = -31.67531677;
    entity e;
    s_meshmap *map;
    scene();
    map = flat(7, MESHMAP_AXIS_Y, -10, 0, -10, 20, 20, floor_y);
    e = actor(0, (floor_y + 3.0), 0, 4);
    e.velocity.y = -2.95;
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    REQUIRE(e.base == floor_y);
    REQUIRE(e.meshmap.support_id == -1);
    e.position.y = meshmap_entity_vertical(&e, (floor_y + 0.05));
    REQUIRE(e.position.y > e.base && e.position.y - e.base < 0.1);
    REQUIRE(e.meshmap.support_id == -1);

    /* check_gravity accepts this resting gap and clamps to the selected base. */
    e.position.y = e.base;
    meshmap_entity_land(&e);
    REQUIRE(e.meshmap.support_id == 7);
    REQUIRE(e.meshmap.support_generation == map->generation);
    REQUIRE(e.meshmap.support_y == e.base);

    /* Even a legacy floor within the contact skin remains distinct. Reusing
     * the actor also proves a former mesh support cannot leak into this land. */
    e.position.y = e.base = (floor_y + 0.005);
    meshmap_entity_land(&e);
    REQUIRE(e.meshmap.support_id == -1);
    REQUIRE(e.meshmap.support_generation == 0);
    REQUIRE(e.position.y == (floor_y + 0.005));
    REQUIRE(e.base == e.position.y);
}

/* Entity positions and terrain queries share binary64 coordinates. Repeated
 * movement must preserve agreement between the accepted support height and
 * the next base refresh, including non-exact decimal movement requests. */
static void test_large_world_resting_contact(void)
{
    const uint16_t samples[4] = {32768, 35000, 32790, 35080};
    entity e;
    s_meshmap *map;
    s_meshmap_config config;
    s_meshmap_sample sample;
    scene();
    map = flat(0, MESHMAP_AXIS_Y, 16384, 0, 0, 16384, 16384, 0);
    config = map->config;
    config.min_height = -32;
    config.max_height = 32;
    REQUIRE(meshmap_configure(map, &config));
    REQUIRE(meshmap_set_geometry(map, 2, 2, samples, "large-world shallow plane"));
    e = actor(18761.123, 0, 4817.456, 22);
    REQUIRE(meshmap_sample_world(map, (s_meshmap_vec3){e.position.x, 0, e.position.z}, &sample));
    e.position.y = sample.position.y;
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    for(unsigned tick = 0; tick < 400; ++tick)
    {
        const simulation_real_t direction = (tick / 100) % 2 ? 1.0 : -1.0;
        const simulation_real_t old_x = e.position.x;
        const simulation_real_t requested_x = direction * 6.29321;
        const simulation_real_t requested_z = direction * 0.21789;
        simulation_real_t dx = requested_x, dz = requested_z;
        meshmap_entity_move(&e, &dx, &dz);
        REQUIRE(dx == requested_x && dz == requested_z);
        e.position.x += dx;
        e.position.z += dz;
        REQUIRE(fabs(e.position.x - old_x) > 6.29);
        REQUIRE(e.position.y == e.base);
        meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
        REQUIRE(e.meshmap.support_id == 0);
        REQUIRE(e.position.y == e.base);
    }
}

/*
 * Damon V. Caskey
 * 2026-12-03
 * Prove that native movement, returned deltas, recorded paths and support
 * refresh all retain subpixel coordinates beyond binary32's integer range.
 */
static void test_binary64_subpixel_path_and_support(void)
{
    const simulation_real_t world_origin = 0x1p24;
    const simulation_real_t move_x = 0x1p-3;
    const simulation_real_t move_z = 0x1p-4;
    const unsigned movement_ticks = 16;
    const uint16_t samples[] = {1, 65535, 1, 65535};
    s_meshmap_entity_result report = {0};
    s_meshmap_config configuration;
    s_meshmap_sample support;
    s_meshmap *terrain;
    entity subject;
    unsigned tick;

    /* Place a shallow ramp where a float cannot retain either requested move.
     * Binary fractions make the expected displacement exact and independent
     * of a decimal parser or a tolerance that could conceal lost precision. */
    scene();
    terrain = flat(0, MESHMAP_AXIS_Y, world_origin, -world_origin,
        world_origin, 16.0, 16.0, 0.375);
    configuration = terrain->config;
    configuration.max_height = 0.625;
    REQUIRE(meshmap_configure(terrain, &configuration));
    REQUIRE(meshmap_set_geometry(terrain, 2, 2, samples, "binary64 shallow ramp"));
    subject = actor(world_origin + 0.25, 0.0, world_origin + 0.5, 4);
    REQUIRE(meshmap_sample_world(terrain,
        (s_meshmap_vec3){subject.position.x, 0.0, subject.position.z}, &support));
    subject.position.y = support.position.y;
    meshmap_entity_adjust_base(&subject, MESHMAP_ENTITY_VOID_BASE);
    REQUIRE(subject.base == subject.position.y);

    for(tick = 0; tick < movement_ticks; ++tick)
    {
        const simulation_real_t old_x = subject.position.x;
        const simulation_real_t old_z = subject.position.z;
        simulation_real_t accepted_x = move_x;
        simulation_real_t accepted_z = move_z;
        size_t segment;

        /* The solver describes accepted X/Z movement before the ordinary
         * engine caller publishes it. Its path must name that same endpoint. */
        meshmap_entity_move_result(&subject, &accepted_x, &accepted_z, &report);
        REQUIRE(accepted_x == move_x && accepted_z == move_z);
        REQUIRE(subject.position.x == old_x && subject.position.z == old_z);
        REQUIRE(report.requested.x == move_x && report.requested.z == move_z);
        REQUIRE(report.accepted.x == move_x && report.accepted.z == move_z);
        REQUIRE(report.segment_count >= 2 && !report.path_failed);
        for(segment = 1; segment < report.segment_count; ++segment)
        {
            REQUIRE(report.segments[segment - 1].end.x == report.segments[segment].start.x);
            REQUIRE(report.segments[segment - 1].end.y == report.segments[segment].start.y);
            REQUIRE(report.segments[segment - 1].end.z == report.segments[segment].start.z);
        }
        subject.position.x += accepted_x;
        subject.position.z += accepted_z;
        REQUIRE(subject.position.x == old_x + move_x);
        REQUIRE(subject.position.z == old_z + move_z);
        REQUIRE(report.segments[report.segment_count - 1].end.x == subject.position.x);
        REQUIRE(report.segments[report.segment_count - 1].end.y == subject.position.y);
        REQUIRE(report.segments[report.segment_count - 1].end.z == subject.position.z);

        /* Refreshing terrain at the committed coordinate cannot introduce a
         * different landing height or discard a fractional support value. */
        REQUIRE(meshmap_sample_world(terrain,
            (s_meshmap_vec3){subject.position.x, 0.0, subject.position.z}, &support));
        REQUIRE(subject.position.y == support.position.y);
        REQUIRE(subject.meshmap.support_y == support.position.y);
        meshmap_entity_adjust_base(&subject, MESHMAP_ENTITY_VOID_BASE);
        REQUIRE(subject.meshmap.support_id == 0);
        REQUIRE(subject.position.y == subject.base);
        REQUIRE(subject.meshmap.support_y == subject.base);
    }
    REQUIRE(subject.position.x == world_origin + 0.25 + movement_ticks * move_x);
    REQUIRE(subject.position.z == world_origin + 0.5 + movement_ticks * move_z);
    meshmap_entity_result_clear(&report);
}

/* This is the final shallow cell and first flat cell of a 16-bit banked road.
 * A ray's interpolated contact can retain a signed rounding residue at Y=0.
 * Stored support must agree exactly with the next base query, otherwise native
 * gravity treats continued grounded movement as a fresh landing. */
static void test_shallow_exit_resting_contact(void)
{
    const uint16_t samples[] = {32782, 32783, 32768, 32768, 32768, 32768};
    const double origins[] = {0.0, 0.00390637, -31.67531677};
    for(unsigned variant = 0; variant < sizeof(origins) / sizeof(origins[0]); ++variant)
    {
        entity e;
        s_meshmap_config config;
        s_meshmap_sample sample;
        s_meshmap *map;
        scene();
        map = flat(0, MESHMAP_AXIS_Y, 7168, origins[variant], 7936, 128, 128, 0);
        config = map->config;
        config.min_height = -128;
        config.max_height = 128;
        REQUIRE(meshmap_configure(map, &config));
        REQUIRE(meshmap_set_geometry(map, 2, 3, samples, "shallow road to flat ground"));
        e = actor(7279.8427734375, 0, 7955.044921875, 4);
        REQUIRE(meshmap_sample_world(map, (s_meshmap_vec3){e.position.x, 0, e.position.z}, &sample));
        e.position.y = e.base = sample.position.y;
        meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
        for(unsigned tick = 0; tick < 32; ++tick)
        {
            const simulation_real_t requested_x = -1.6772 * 0.5;
            const simulation_real_t requested_z = 12.617609 * 0.5 + 250 * 0.00001;
            simulation_real_t dx = requested_x, dz = requested_z;
            meshmap_entity_move(&e, &dx, &dz);
            REQUIRE(dx == requested_x && dz == requested_z);
            e.position.x += dx;
            e.position.z += dz;
            REQUIRE(meshmap_sample_world(map, (s_meshmap_vec3){e.position.x, 0, e.position.z}, &sample));
            REQUIRE(e.position.y == sample.position.y);
            meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
            REQUIRE(e.meshmap.support_id == 0);
            REQUIRE(e.position.y == e.base);
        }
        REQUIRE(e.position.z > 8064);
        REQUIRE(e.position.y == origins[variant]);
    }
}

/* A genuine downward crossing must choose the same stored surface as a later
 * resting query, including a zero-height floor and fractional negative floors.
 * The return value is used directly as the entity's Y by native gravity. */
static void test_vertical_contact_height(void)
{
    const double floors[] = {0.0, 0.00390637, -31.67531677};
    for(unsigned variant = 0; variant < sizeof(floors) / sizeof(floors[0]); ++variant)
    {
        entity e;
        s_meshmap *map;
        scene();
        map = flat(7, MESHMAP_AXIS_Y, -10, 0, -10, 20, 20, floors[variant]);
        for(unsigned fall = 1; fall <= 16; ++fall)
        {
            e = actor(0, (floors[variant] + fall * 0.031), 0, 4);
            e.velocity.y = -3;
            e.position.y = meshmap_entity_vertical(&e, (floors[variant] - fall * 0.179));
            REQUIRE(e.position.y == floors[variant]);
            REQUIRE(e.base == e.position.y);
            REQUIRE(e.meshmap.support_id == 7);
            REQUIRE(e.meshmap.support_generation == map->generation);
            meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
            REQUIRE(e.base == e.position.y);
            meshmap_entity_land(&e);
            REQUIRE(e.meshmap.support_id == 7);
        }
    }
}

static void test_side_platforms(void)
{
    entity e;
    s_meshmap *map;
    s_meshmap_config config;
    scene();
    map = flat(5, MESHMAP_AXIS_Z, 0, 20, 0, 10, 10, 1);
    e = actor(5, 25, 0, 8);
    e.velocity.y = -30;
    NEAR(meshmap_entity_vertical(&e, 0), 20);
    NEAR(e.base, 20);
    REQUIRE(e.meshmap.support_id == 5);

    e = actor(5, 0, 0, 8);
    e.velocity.y = 5;
    NEAR(meshmap_entity_vertical(&e, 5), 2);
    NEAR(e.velocity.y, 0);
    config = map->config;
    config.flags |= MESHMAP_ONE_WAY | MESHMAP_DROP_THROUGH;
    REQUIRE(meshmap_configure(map, &config));
    e.velocity.y = 5;
    NEAR(meshmap_entity_vertical(&e, 25), 25);
    e.position.y = 25;
    e.velocity.y = -30;
    NEAR(meshmap_entity_vertical(&e, 0), 20);
}

static void test_steps_and_intervening_wall(void)
{
    entity e;
    scene();
    flat(0, MESHMAP_AXIS_Y, 0, 0, -10, 30, 20, 0);
    flat(1, MESHMAP_AXIS_Z, 10, 5, 0, 10, 10, 1);
    e = actor(8, 0, 0, 3);
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    move(&e, 4, 0);
    REQUIRE(e.position.x < 10);
    e = actor(8, 0, 0, 3);
    e.meshmap.max_step_height = 6;
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    move(&e, 4, 0);
    NEAR(e.position.x, 12);
    NEAR(e.position.y, 5);

    /* The destination floor is clear, but reaching it crosses a tall wall. */
    scene();
    flat(0, MESHMAP_AXIS_Y, -5, 0, -10, 30, 20, 0);
    flat(1, MESHMAP_AXIS_Z, 5, 10, 0, 1, 10, 1);
    e = actor(0, 0, 0, 20);
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    move(&e, 10, 0);
    REQUIRE(e.position.x < 5);

    /* A beam can fall strictly between the actor's feet and head. */
    scene();
    flat(0, MESHMAP_AXIS_Y, -5, 0, -10, 30, 20, 0);
    flat(1, MESHMAP_AXIS_Z, 5, 8, 0, 1, 2, 1);
    e = actor(0, 0, 0, 20);
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    move(&e, 10, 0);
    REQUIRE(e.position.x < 5);
}

static void test_x_wall_and_gates(void)
{
    s_meshmap *map;
    s_meshmap_config config;
    s_meshmap_gate gate = {0};
    entity e;
    scene();
    map = flat(0, MESHMAP_AXIS_X, 0, 20, -10, 20, 20, 5);
    config = map->config;
    config.side = MESHMAP_SIDE_POSITIVE;
    REQUIRE(meshmap_configure(map, &config));
    e = actor(0, 5, 0, 4);
    move(&e, 10, 0);
    REQUIRE(e.position.x < 5 && e.position.x > 4.9);

    gate.enabled = 1;
    gate.bounds.min = (s_meshmap_vec3){4, -100, -100};
    gate.bounds.max = (s_meshmap_vec3){6, 100, 100};
    gate.mode = MESHMAP_GATE_POSITION;
    REQUIRE(meshmap_bank_set_gate(&level->meshmaps->root, &gate));
    e = actor(0, 5, 0, 4);
    move(&e, 10, 0);
    NEAR(e.position.x, 10); /* Current point is outside the authored bank. */
    gate.mode = MESHMAP_GATE_BODY;
    REQUIRE(meshmap_bank_set_gate(&level->meshmaps->root, &gate));
    e = actor(0, 5, 0, 4);
    e.modeldata.size.x = 10;
    move(&e, 10, 0);
    REQUIRE(e.position.x < 5 && e.position.x > 4.9);
}

static void test_drop_through(void)
{
    entity e;
    s_meshmap *map;
    s_meshmap_config config;
    scene();
    map = flat(3, MESHMAP_AXIS_Y, -10, 0, -10, 20, 20, 10);
    config = map->config;
    config.flags |= MESHMAP_ONE_WAY | MESHMAP_DROP_THROUGH;
    config.support_group = 17;
    REQUIRE(meshmap_configure(map, &config));
    /* The lower ungrouped map ID equals the upper explicit group number. */
    flat(17, MESHMAP_AXIS_Y, -10, 0, -10, 20, 20, 0);
    e = actor(0, 10, 0, 2);
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    REQUIRE(e.meshmap.support_id == 3);
    REQUIRE(meshmap_entity_drop(&e));
    REQUIRE(e.meshmap.drop_group == 17);
    NEAR(meshmap_entity_vertical(&e, -5), 0);
    REQUIRE(e.meshmap.support_id == 17);
    e.position.y = 0;
    e.velocity.y = 0;
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    REQUIRE(e.meshmap.drop_id == -1);
    REQUIRE(!meshmap_entity_drop(&e));
}

static void test_hypothetical_move_origin(void)
{
    entity e;
    s_meshmap *wall;
    s_meshmap_config config;
    s_meshmap_gate gate = {0};
    scene();
    flat(0, MESHMAP_AXIS_Y, -5, 0, -10, 30, 20, 0);
    wall = flat(1, MESHMAP_AXIS_Z, 5, 20, 0, 1, 20, 1);
    e = actor(0, 0, 0, 4);
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    /* The actor cannot cross the wall, but an A* edge wholly beyond it is
     * clear. Testing that edge must not trace from the actor's real origin. */
    REQUIRE(!meshmap_entity_test_move(&e, 0, 0, 12, 0));
    REQUIRE(meshmap_entity_test_move(&e, 10, 0, 12, 0));
    NEAR(e.position.x, 0);
    NEAR(e.position.y, 0);
    REQUIRE(e.meshmap.support_id == 0);

    /* Bank admission also belongs to the hypothetical start. The actor's
     * actual position is outside this gate; the requested edge enters a wall
     * in an eligible bank and must still be rejected. */
    config = wall->config;
    config.origin.x = 11;
    REQUIRE(meshmap_configure(wall, &config));
    gate.enabled = 1;
    gate.bounds.min = (s_meshmap_vec3){9, -100, -100};
    gate.bounds.max = (s_meshmap_vec3){13, 100, 100};
    REQUIRE(meshmap_bank_set_gate(&level->meshmaps->root, &gate));
    REQUIRE(!meshmap_entity_test_move(&e, 10, 0, 12, 0));
    NEAR(e.position.x, 0);
    REQUIRE(e.meshmap.support_id == 0);
}

static void test_curves_edges_and_headroom(void)
{
    const uint16_t hill[6] = {1, 65535, 1, 1, 65535, 1};
    const uint16_t edge[6] = {1, 1, 0, 1, 1, 0};
    entity e;
    s_meshmap *map;
    s_meshmap_config config;
    scene();
    map = flat(0, MESHMAP_AXIS_Y, 0, 0, 0, 5, 10, 0);
    config = map->config;
    config.max_height = 2;
    REQUIRE(meshmap_configure(map, &config));
    REQUIRE(meshmap_set_geometry(map, 3, 2, hill, "hill"));
    e = actor(0, 0, 5, 3);
    e.meshmap.max_step_height = 0;
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    move(&e, 10, 0);
    NEAR(e.position.x, 10);
    NEAR(e.position.y, 0);
    REQUIRE(e.meshmap.support_id == 0);

    /* Without top contacts in lateral queries, the straight path would cut
     * through this one-way crest and pass beneath a beam. Following the crest
     * raises the body into the beam and must stop the move. */
    config.flags |= MESHMAP_ONE_WAY;
    REQUIRE(meshmap_configure(map, &config));
    flat(1, MESHMAP_AXIS_Z, 4, 6, 5, 2, 2, 1);
    e = actor(0, 0, 5, 3);
    e.meshmap.max_step_height = 0;
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    move(&e, 10, 0);
    REQUIRE(e.position.x < 4);
    REQUIRE(e.position.y > 0);
    REQUIRE(meshmap_remove(level->meshmaps, 1));

    /* Missing cells release support instead of leaving a remembered floor. */
    config.max_height = 0;
    REQUIRE(meshmap_configure(map, &config));
    REQUIRE(meshmap_set_geometry(map, 3, 2, edge, "edge"));
    e = actor(4, 0, 5, 3);
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    move(&e, 4, 0);
    NEAR(e.position.x, 8);
    REQUIRE(e.meshmap.support_id == -1);
    REQUIRE(e.base == MESHMAP_ENTITY_VOID_BASE);

    /* Enough leg clearance is insufficient when a step puts the head/body
     * into a ceiling. Test the actual route as well as its final support. */
    scene();
    flat(0, MESHMAP_AXIS_Y, 0, 0, -10, 30, 20, 0);
    flat(1, MESHMAP_AXIS_Z, 10, 5, 0, 10, 10, 1);
    flat(2, MESHMAP_AXIS_Z, 6, 7, 0, 10, 1, 1);
    e = actor(8, 0, 0, 3);
    e.meshmap.max_step_height = 6;
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    move(&e, 4, 0);
    REQUIRE(e.position.x < 10);
    NEAR(e.position.y, 0);
}

static void test_movement_planes_and_one_way_ramps(void)
{
    const uint16_t ramp[4] = {1, 65535, 1, 65535};
    entity e;
    s_meshmap *map;
    s_meshmap_config config;
    scene();
    map = flat(0, MESHMAP_AXIS_Y, 0, 0, 0, 10, 10, 0);
    config = map->config;
    config.max_height = 2;
    config.flags |= MESHMAP_ONE_WAY;
    REQUIRE(meshmap_configure(map, &config));
    REQUIRE(meshmap_set_geometry(map, 2, 2, ramp, "one-way ramp"));
    e = actor(0, 0, 5, 3);
    e.meshmap.max_step_height = 0;
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    move(&e, 10, 0);
    NEAR(e.position.x, 10);
    NEAR(e.position.y, 2);
    move(&e, -10, 0);
    NEAR(e.position.y, 0);

    e = actor(2, 15, 5, 3);
    e.meshmap.movement_plane = MESHMAP_AXIS_Y;
    e.velocity.y = -4;
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    NEAR(e.base, 15);
    NEAR(e.velocity.y, 0);
    NEAR(meshmap_entity_vertical(&e, -50), 15);
    move(&e, 1, 1);
    NEAR(e.position.x, 3);
    NEAR(e.position.y, 15);
    NEAR(e.position.z, 6);
    e.meshmap.movement_plane = MESHMAP_AXIS_Z;
    move(&e, 1, 1);
    NEAR(e.position.x, 4);
    NEAR(e.position.z, 6);
    e.meshmap.movement_plane = MESHMAP_AXIS_X;
    move(&e, 1, 1);
    NEAR(e.position.x, 4);
    NEAR(e.position.z, 7);
}

static void test_disconnected_support(void)
{
    const uint16_t islands[14] = {
        65535, 65535, 0, 0, 1, 1, 1,
        65535, 65535, 0, 0, 1, 1, 1
    };
    entity e;
    s_meshmap *map;
    s_meshmap_config config;
    scene();
    map = flat(0, MESHMAP_AXIS_Y, 0, 0, 0, 2, 4, 0);
    config = map->config;
    config.max_height = 8;
    REQUIRE(meshmap_configure(map, &config));
    REQUIRE(meshmap_set_geometry(map, 7, 2, islands, "disconnected islands"));
    e = actor(1, 8, 2, 3);
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    move(&e, 10, 0);
    NEAR(e.position.x, 11);
    NEAR(e.position.y, 8); /* Walk off, then fall through normal gravity. */
    REQUIRE(e.meshmap.support_id == -1);
    REQUIRE(e.base == MESHMAP_ENTITY_VOID_BASE);
}

static void test_block_reports_and_committed_paths(void)
{
    s_meshmap_entity_result result = {0};
    entity e;
    s_meshmap *wall;
    s_meshmap_config config;
    simulation_real_t dx, dz;
    uint64_t generation;
    scene();
    wall = flat(11, MESHMAP_AXIS_X, 0, 20, -10, 20, 20, 5);
    config = wall->config;
    config.side = MESHMAP_SIDE_POSITIVE;
    REQUIRE(meshmap_configure(wall, &config));
    generation = wall->generation;
    e = actor(0, 5, 0, 4);
    dx = 10; dz = 2;
    meshmap_entity_move_result(&e, &dx, &dz, &result);
    REQUIRE(result.contact_count == 1);
    REQUIRE(result.contacts[0].hit.id == 11);
    REQUIRE(result.contacts[0].hit.generation == generation);
    REQUIRE(result.contacts[0].hit.map == NULL);
    REQUIRE(result.contacts[0].axis == MESHMAP_AXIS_X);
    REQUIRE(result.contacts[0].map_axis == MESHMAP_AXIS_X);
    REQUIRE(result.contacts[0].kind == MESHMAP_CONTACT_SIDE);
    NEAR(result.contacts[0].hit.position.x, 5);
    REQUIRE(result.contacts[0].hit.normal.x < -0.99);
    REQUIRE(dx > 4.9 && dx < 5);
    NEAR(result.requested.x, 10);
    NEAR(result.accepted.x, dx);
    NEAR(result.accepted.z, 2);
    REQUIRE(result.segment_count == 2);
    NEAR(result.segments[0].start.x, 0);
    NEAR(result.segments[0].end.x, dx);
    NEAR(result.segments[1].start.x, dx);
    NEAR(result.segments[1].end.z, 2);
    NEAR(e.position.x, 0); /* Caller commits the accepted lateral coordinates. */
    NEAR(e.position.z, 0);

    /* A read-only pathfinding probe cannot alter a real report or actor. */
    REQUIRE(!meshmap_entity_test_move(&e, 0, 0, 10, 0));
    REQUIRE(result.contact_count == 1 && result.segment_count == 2);
    NEAR(e.position.x, 0);

    /* Values remain safe to inspect after the source geometry is removed. */
    REQUIRE(meshmap_remove(level->meshmaps, 11));
    REQUIRE(result.contacts[0].hit.id == 11);
    REQUIRE(result.contacts[0].hit.generation == generation);
    NEAR(result.contacts[0].hit.position.x, 5);

    /* Distinct faces at a corner keep both blocking axes and their sources. */
    scene();
    wall = flat(11, MESHMAP_AXIS_X, 0, 20, -10, 20, 20, 5);
    config = wall->config;
    config.side = MESHMAP_SIDE_POSITIVE;
    REQUIRE(meshmap_configure(wall, &config));
    wall = flat(12, MESHMAP_AXIS_Z, -10, 20, 0, 20, 20, 5);
    config = wall->config;
    config.side = MESHMAP_SIDE_POSITIVE;
    REQUIRE(meshmap_configure(wall, &config));
    e = actor(0, 5, 0, 4);
    dx = dz = 10;
    meshmap_entity_move_result(&e, &dx, &dz, &result);
    REQUIRE(result.contact_count == 2);
    REQUIRE(result.contacts[0].axis == MESHMAP_AXIS_X);
    REQUIRE(result.contacts[0].hit.id == 11);
    REQUIRE(result.contacts[1].axis == MESHMAP_AXIS_Z);
    REQUIRE(result.contacts[1].hit.id == 12);
    REQUIRE(dx > 4.9 && dx < 5 && dz > 4.9 && dz < 5);

    /* Successful steps may hit a speculative direct route, but report only
     * their accepted up/across/down path, with no final blocking contact. */
    scene();
    flat(0, MESHMAP_AXIS_Y, 0, 0, -10, 30, 20, 0);
    flat(1, MESHMAP_AXIS_Z, 10, 5, 0, 10, 10, 1);
    e = actor(8, 0, 0, 3);
    e.meshmap.max_step_height = 6;
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    dx = 4; dz = 0;
    meshmap_entity_move_result(&e, &dx, &dz, &result);
    NEAR(dx, 4);
    NEAR(e.position.y, 5);
    REQUIRE(result.contact_count == 0);
    REQUIRE(result.segment_count == 3);
    NEAR(result.segments[0].start.x, 8);
    NEAR(result.segments[0].end.x, 8);
    NEAR(result.segments[0].end.y, 6);
    NEAR(result.segments[1].end.x, 12);
    NEAR(result.segments[1].end.y, 6);
    NEAR(result.segments[2].end.y, 5);

    /* Plane locks restrict movement without inventing a mesh obstruction. */
    e = actor(0, 10, 0, 3);
    e.meshmap.movement_plane = MESHMAP_AXIS_X;
    dx = 4; dz = 0;
    meshmap_entity_move_result(&e, &dx, &dz, &result);
    NEAR(dx, 0);
    REQUIRE(result.contact_count == 0 && result.segment_count == 0);

    /* Range observers still need the path while terrain collision is off. */
    e.meshmap.enabled = 0;
    dx = 4; dz = 2;
    meshmap_entity_move_result(&e, &dx, &dz, &result);
    REQUIRE(result.contact_count == 0 && result.segment_count == 1);
    NEAR(result.segments[0].end.x, 4);
    NEAR(result.segments[0].end.z, 2);
    REQUIRE(!result.path_failed);
    meshmap_entity_result_clear(&result);
    REQUIRE(result.segments == NULL && result.segment_capacity == 0);
}

static void test_curved_path_report(void)
{
    const uint16_t hill[6] = {1, 65535, 1, 1, 65535, 1};
    s_meshmap_entity_result result = {0};
    s_meshmap *map;
    s_meshmap_config config;
    entity e;
    simulation_real_t dx = 10, dz = 0;
    double peak = 0;
    size_t segment;
    scene();
    map = flat(0, MESHMAP_AXIS_Y, 0, 0, 0, 5, 10, 0);
    config = map->config;
    config.max_height = 2;
    REQUIRE(meshmap_configure(map, &config));
    REQUIRE(meshmap_set_geometry(map, 3, 2, hill, "reported hill"));
    e = actor(0, 0, 5, 3);
    e.meshmap.max_step_height = 0;
    meshmap_entity_adjust_base(&e, MESHMAP_ENTITY_VOID_BASE);
    meshmap_entity_move_result(&e, &dx, &dz, &result);
    NEAR(dx, 10);
    REQUIRE(result.contact_count == 0);
    REQUIRE(result.segment_count > 1);
    for(segment = 0; segment < result.segment_count; ++segment)
    {
        peak = fmax(peak, result.segments[segment].end.y);
        if(segment)
        {
            NEAR(result.segments[segment].start.x, result.segments[segment - 1].end.x);
            NEAR(result.segments[segment].start.y, result.segments[segment - 1].end.y);
            NEAR(result.segments[segment].start.z, result.segments[segment - 1].end.z);
        }
    }
    NEAR(peak, 2);
    NEAR(result.segments[result.segment_count - 1].end.x, 10);
    NEAR(result.segments[result.segment_count - 1].end.y, 0);
    meshmap_entity_result_clear(&result);
}

static void test_vertical_reports_and_range_snapshots(void)
{
    s_meshmap_entity_result result = {0};
    s_meshmap_vec3 position;
    s_meshmap_bounds body;
    entity e;
    scene();
    flat(5, MESHMAP_AXIS_Z, 0, 20, 0, 10, 10, 1);
    e = actor(5, 0, 0, 8);
    e.velocity.y = 5;
    NEAR(meshmap_entity_vertical_result(&e, 5, &result), 2);
    REQUIRE(result.contact_count == 1);
    REQUIRE(result.contacts[0].hit.id == 5);
    REQUIRE(result.contacts[0].axis == MESHMAP_AXIS_Y);
    REQUIRE(result.contacts[0].kind == MESHMAP_CONTACT_CEILING);
    REQUIRE(result.contacts[0].hit.map == NULL);
    NEAR(result.requested.y, 5);
    NEAR(result.accepted.y, 2);
    REQUIRE(result.segment_count == 1);
    NEAR(result.segments[0].end.y, 2);

    e = actor(5, 25, 0, 8);
    e.velocity.y = -30;
    e.position.y = meshmap_entity_vertical_result(&e, 0, &result);
    NEAR(e.position.y, 20);
    REQUIRE(result.contact_count == 1);
    REQUIRE(result.contacts[0].kind == MESHMAP_CONTACT_LANDING);
    REQUIRE(result.contacts[0].hit.walkable);
    NEAR(result.accepted.y, -5);
    meshmap_entity_land_result(&e, &result);
    REQUIRE(result.contact_count == 1);
    REQUIRE(result.contacts[0].kind == MESHMAP_CONTACT_LANDING);
    REQUIRE(result.segment_count == 0);

    /* Selecting a prospective base does not claim a landing contact. */
    e = actor(5, 20.05, 0, 8);
    e.base = 20;
    meshmap_entity_land_result(&e, &result);
    REQUIRE(result.contact_count == 0);
    e.position.y = e.base;
    meshmap_entity_land_result(&e, &result);
    REQUIRE(result.contact_count == 1);

    e.meshmap.enabled = 0;
    e.modeldata.size.x = 6;
    meshmap_entity_range_snapshot(&e, &position, &body);
    NEAR(position.x, 5);
    NEAR(position.y, 20);
    NEAR(body.min.x, 2);
    NEAR(body.max.x, 8);
    NEAR(body.min.y, 20);
    NEAR(body.max.y, 28);
    meshmap_entity_result_clear(&result);
}

int main(void)
{
    test_ground_and_holes();
    test_slopes();
    test_landing_support_identity();
    test_large_world_resting_contact();
    test_binary64_subpixel_path_and_support();
    test_shallow_exit_resting_contact();
    test_vertical_contact_height();
    test_side_platforms();
    test_steps_and_intervening_wall();
    test_x_wall_and_gates();
    test_drop_through();
    test_curves_edges_and_headroom();
    test_movement_planes_and_one_way_ramps();
    test_disconnected_support();
    test_hypothetical_move_origin();
    test_block_reports_and_committed_paths();
    test_curved_path_report();
    test_vertical_reports_and_range_snapshots();
    meshmap_store_free(level->meshmaps);
    level = NULL;
    printf("meshmap entity: %u outcome checks passed\n", assertions);
    return 0;
}
