/*
 * Damon V. Caskey
 * 2026-11-29
 * Exercise production queue growth, retained storage, sorting and depth
 * playback without requiring a video backend.
 *
 * Build from the repository root:
 * gcc -std=c99 -O2 -D_DEFAULT_SOURCE -DPP_TEST \
 *   -ffunction-sections -fdata-sections \
 *   -Iengine -Iengine/source -Iengine/source/gamelib \
 *   tests/test_spriteq_sort.c engine/source/gamelib/engine_profile.c \
 *   -Wl,--gc-sections -lm -o test_spriteq_sort
 *
 * The linker drops unused drawing functions and their backend references.
 */

#include <assert.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Access the real static queue and sort function in this test translation unit. */
#define PP_TEST 1 /* Keep standard assert/printf instead of engine log wrappers. */
#include "../engine/source/gamelib/spriteq.c"

enum { TEST_MAX_COMMANDS = 16384, TEST_MAX_DEPTH_PASSES = 64 };

const s_drawmethod plainmethod = {
    .config = DRAWMETHOD_CONFIG_ENABLED,
    .alpha = -1, .remap = -1,
    .scalex = 256, .scaley = 256,
    .xrepeat = 1, .yrepeat = 1,
    .channelr = 255, .channelg = 255, .channelb = 255
};
static int depth_begin_count, depth_end_count, depth_layer_count;
static double pass_low[TEST_MAX_DEPTH_PASSES], pass_high[TEST_MAX_DEPTH_PASSES];
static double drawn_layers[TEST_MAX_COMMANDS];
static const s_screen *external_depth_target;
static size_t allocation_calls;

/*
 * Damon V. Caskey
 * 2026-11-29
 * Count the real queue's safealloc calls. Repeated frame playback after peak
 * growth must not allocate; failed allocations retain the engine's fatal rule.
 */
void *checkAlloc(void *pointer, size_t size, const char *function,
                 const char *file, int line)
{
    (void)function; (void)file; (void)line;
    assert(pointer || !size);
    ++allocation_calls;
    return pointer;
}

s_sprite_map *sprite_map;

/*
 * Damon V. Caskey
 * 2026-11-29
 * Native sprite IDs resolve to fixture-owned artwork without file I/O. The
 * mixed-entry test supplies a live cached sprite, so loading is unexpected.
 */
s_sprite *loadsprite_node(s_sprite_list *node)
{
    assert(node && node->sprite);
    return node->sprite;
}

int gpu_depth_active(const s_screen *target)
{
    return external_depth_target && (!target || target == external_depth_target);
}

int gpu_depth_begin(s_screen *target, double low, double high)
{
    (void)target;
    assert(depth_begin_count < TEST_MAX_DEPTH_PASSES);
    pass_low[depth_begin_count] = low;
    pass_high[depth_begin_count++] = high;
    return 1;
}
void gpu_depth_set_layer(double z)
{
    assert(depth_layer_count < TEST_MAX_COMMANDS);
    drawn_layers[depth_layer_count++] = z;
}
void gpu_depth_end(s_screen *target) { (void)target; ++depth_end_count; }
void gpu_report_rejected_operation(const s_screen *target, gpu_operation operation)
{
    (void)target; (void)operation;
    assert(!"unexpected native depth rejection");
}

static uint32_t random_state = UINT32_C(0x5A17B20C);
static int drawn_ordinals[TEST_MAX_COMMANDS], drawn_types[TEST_MAX_COMMANDS];
static size_t draw_count;

/*
 * Damon V. Caskey
 * 2026-11-29
 * Record every command kind through the public playback path. Coordinates
 * carry independent insertion IDs so missing or duplicated draws are visible.
 */
static void record_draw(int kind, int ordinal)
{
    assert(draw_count < TEST_MAX_COMMANDS);
    drawn_types[draw_count] = kind;
    drawn_ordinals[draw_count++] = ordinal;
}

/* Capture the public spriteq_draw() order without an actual display. */
void putpixel(unsigned x, unsigned y, int colour, s_screen *screen, s_drawmethod *method)
{
    (void)y;
    (void)colour;
    (void)screen;
    (void)method;
    record_draw(SQT_DOT, (int)x);
}

void putsprite(int x, int y, s_sprite *frame, s_screen *screen, s_drawmethod *method)
{
    (void)y;
    (void)frame;
    (void)screen;
    (void)method;
    record_draw(SQT_SPRITE, x);
}

void putscreen(s_screen *dest, s_screen *src, int x, int y, s_drawmethod *method)
{
    (void)dest;
    (void)src;
    (void)y;
    (void)method;
    record_draw(SQT_SCREEN, x);
}

void putline(int sx, int sy, int ex, int ey, int colour, s_screen *screen, s_drawmethod *method)
{
    (void)sy;
    (void)ex;
    (void)ey;
    (void)colour;
    (void)screen;
    (void)method;
    record_draw(SQT_LINE, sx);
}

void putbox(int x, int y, int width, int height, int colour, s_screen *screen, s_drawmethod *method)
{
    (void)y;
    (void)width;
    (void)height;
    (void)colour;
    (void)screen;
    (void)method;
    record_draw(SQT_BOX, x);
}

static uint32_t next_random(void)
{
    uint32_t x = random_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    random_state = x;
    return x;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Populate through real admission rather than fabricating a fixed backing
 * array. Later key edits isolate the existing sort tests from draw geometry.
 */
static void prepare_queue(int count)
{
    int i;
    spriteq_unlock();
    spriteq_clear();
    spriteq_init();
    for(i = 0; i < count; i++)
    {
        spriteq_add_dot(i, 0, 0, 0, NULL);
    }
    assert(spriteq_get_sprite_count() == (size_t)count);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Check identity through an insertion index, since command blocks are separate
 * allocations and pointer subtraction across blocks would be undefined.
 */
static void verify_queue(int count)
{
    unsigned char seen[TEST_MAX_COMMANDS] = {0};
    qstruct *before[TEST_MAX_COMMANDS];
    int i;

    assert(count <= TEST_MAX_COMMANDS);
    assert(spritequeue_len == (size_t)count);
    for(i = 0; i < count; i++)
    {
        size_t index = order[i]->index;
        assert(index < (size_t)count);
        assert(order[i] == spriteq_entry_at(index));
        assert(!seen[index]);
        seen[index] = 1;
        assert(spriteq_entry_at(index)->x == (int)index);
        if(i > 0)
        {
            int comparison = spriteq_compare(order[i - 1], order[i]);
            assert(comparison <= 0);
            if(comparison == 0)
            {
                assert(order[i - 1]->x < order[i]->x); /* Stable ties. */
            }
        }
        before[i] = order[i];
    }

    spriteq_sort(); /* Sorting an unchanged queue must be idempotent. */
    assert(memcmp(before, order, (size_t)count * sizeof(*order)) == 0);
}

static void test_small_queues(void)
{
    int count, i;
    for(count = 0; count <= 64; count++)
    {
        prepare_queue(count);
        for(i = 0; i < count; i++)
        {
            spriteq_entry_at(i)->z = (count - i) % 5 - 2;
            spriteq_entry_at(i)->sortid = (count - i) % 3 - 1;
        }
        spriteq_sort();
        verify_queue(count);
    }
}

static void test_large_queues(void)
{
    const int lengths[] = {480, 1000, 2000, 5000, 8193};
    unsigned size_index;
    int iteration, i, count;

    for(size_index = 0; size_index < sizeof(lengths) / sizeof(lengths[0]); size_index++)
    {
        count = lengths[size_index];
        for(iteration = 0; iteration < 25; iteration++)
        {
            prepare_queue(count);
            for(i = 0; i < count; i++)
            {
                spriteq_entry_at(i)->z = (int)(next_random() % 97) - 48;
                spriteq_entry_at(i)->sortid = (int)(next_random() % 7) - 3;
            }
            spriteq_entry_at(0)->z = INT_MIN;
            spriteq_entry_at(count - 1)->z = INT_MAX;
            spriteq_sort();
            verify_queue(count);
        }

        /* Already sorted, all-equal, and reverse-key input distributions. */
        for(iteration = 0; iteration < 3; iteration++)
        {
            prepare_queue(count);
            for(i = 0; i < count; i++)
            {
                spriteq_entry_at(i)->z = iteration == 0 ? i : iteration == 1 ? 7 : count - i;
                spriteq_entry_at(i)->sortid = iteration == 1 ? 0 : i;
            }
            spriteq_sort();
            verify_queue(count);
        }
    }
}

static void test_locked_queue(void)
{
    int i;
    prepare_queue(4);
    for(i = 0; i < 4; i++)
    {
        spriteq_entry_at(i)->z = 4 - i;
        spriteq_entry_at(i)->sortid = i;
    }
    spriteq_lock();
    spriteq_add_dot(4, 0, 2, 0, NULL);
    spriteq_entry_at(4)->sortid = 10;
    spriteq_sort();
    verify_queue(5);

    spriteq_clear(); /* Retains the first four entries and resets pointers. */
    assert(spritequeue_len == 4);
    for(i = 0; i < 4; i++) assert(order[i] == spriteq_entry_at((size_t)i));
    spriteq_sort();
    verify_queue(4);

    spriteq_unlock();
    spriteq_clear();
    assert(spritequeue_len == 0);
}

static void test_draw_order_and_filters(void)
{
    const int expected_all[] = {11, 12, 13, 10};
    const int expected_layer[] = {12, 13};
    int i;

    prepare_queue(4);
    for(i = 0; i < 4; i++)
    {
        spriteq_entry_at(i)->type = SQT_DOT;
        spriteq_entry_at(i)->sortid = 0;
        spriteq_entry_at(i)->y = 0;
        spriteq_entry_at(i)->params[0] = 0;
    }
    spriteq_entry_at(0)->z = 2;
    spriteq_entry_at(1)->z = 0;
    spriteq_entry_at(2)->z = 1;
    spriteq_entry_at(3)->z = 1;

    /* Drawing twice cannot change equal-key composition. */
    for(i = 0; i < 2; i++)
    {
        draw_count = 0;
        spriteq_draw(NULL, 0, INT_MIN, INT_MAX, 10, 0);
        assert(draw_count == 4);
        assert(memcmp(drawn_ordinals, expected_all, sizeof(expected_all)) == 0);
    }

    draw_count = 0;
    spriteq_draw(NULL, 0, 1, 1, 10, 0);
    assert(draw_count == 2);
    assert(memcmp(drawn_ordinals, expected_layer, sizeof(expected_layer)) == 0);

    spriteq_lock();
    spriteq_add_dot(4, 0, 1, 0, NULL);

    draw_count = 0;
    spriteq_draw(NULL, 1, INT_MIN, INT_MAX, 10, 0);
    assert(draw_count == 1 && drawn_ordinals[0] == 14);

    spriteq_unlock();
    spriteq_clear();
}

static void reset_depth_fixture(void)
{
    spriteq_unlock();
    spriteq_clear();
    depth_begin_count = depth_end_count = depth_layer_count = 0;
    draw_count = 0;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Start storage-sensitive cases from a fresh lifetime. Ordinary frame clearing
 * deliberately does not serve this purpose because it retains the peak.
 */
static void reset_queue_lifetime(void)
{
    spriteq_shutdown();
    spriteq_shutdown();
    assert(spriteq_get_sprite_count() == 0);
    assert(spriteq_get_sprite_max() == 0);
    assert(!spriteq_islocked());
    spriteq_init();
    assert(spriteq_get_sprite_count() == 0);
    assert(spriteq_get_sprite_max() == 256);
    reset_depth_fixture();
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Fill both sides of the first two growth boundaries through public admission.
 * Every earlier record must retain its address as later blocks are acquired.
 */
static void test_growth_boundaries(void)
{
    qstruct *addresses[513];
    size_t i, before, initial_calls;
    reset_queue_lifetime();
    initial_calls = allocation_calls;
    spriteq_init();
    assert(allocation_calls == initial_calls);
    for(i = 0; i < 513; ++i)
    {
        size_t old_capacity = spriteq_get_sprite_max();
        before = allocation_calls;
        spriteq_add_dot((int)i, 0, 0, 0, NULL);
        addresses[i] = spriteq_entry_at(i);
        assert(spriteq_get_sprite_count() == i + 1);
        assert(spriteq_get_sprite_max() == ((i / 256) + 1) * 256);
        if(i < old_capacity) assert(allocation_calls == before);
        else assert(allocation_calls > before);
    }
    for(i = 0; i < 513; ++i)
    {
        assert(addresses[i] == spriteq_entry_at(i));
        assert(addresses[i]->index == i && addresses[i]->x == (int)i);
    }
    before = allocation_calls;
    spriteq_clear();
    spriteq_init();
    assert(spriteq_get_sprite_count() == 0);
    assert(spriteq_get_sprite_max() == 768);
    assert(allocation_calls == before);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Exceed the former drawing ceiling and verify every command reaches playback.
 * Reuse the resulting peak for several frame sizes without another allocation,
 * then prove only shutdown returns the queue to its baseline allocation.
 */
static void test_large_playback_and_retention(void)
{
    enum { COUNT = 8193 };
    const int reused_counts[] = {1, 257, 513, COUNT};
    qstruct *addresses[COUNT];
    size_t i, iteration, peak_calls;
    reset_queue_lifetime();
    for(i = 0; i < COUNT; ++i)
    {
        spriteq_add_dot((int)i, 0, COUNT - (int)i, 0, NULL);
        addresses[i] = spriteq_entry_at(i);
    }
    assert(spriteq_get_sprite_count() == COUNT);
    assert(spriteq_get_sprite_max() == 8448);
    for(i = 0; i < COUNT; ++i) assert(addresses[i] == spriteq_entry_at(i));
    peak_calls = allocation_calls;
    for(iteration = 0; iteration < 2; ++iteration)
    {
        draw_count = 0;
        spriteq_draw(NULL, 0, INT_MIN, INT_MAX, 0, 0);
        assert(draw_count == COUNT);
        for(i = 0; i < COUNT; ++i) assert(drawn_ordinals[i] == COUNT - 1 - (int)i);
    }
    spriteq_init();
    assert(spriteq_get_sprite_count() == COUNT);
    assert(spriteq_get_sprite_max() == 8448);
    for(iteration = 0; iteration < 3; ++iteration)
    {
        size_t frame;
        for(frame = 0; frame < sizeof(reused_counts) / sizeof(reused_counts[0]); ++frame)
        {
            int count = reused_counts[frame];
            spriteq_clear();
            for(i = 0; i < (size_t)count; ++i) spriteq_add_dot((int)i, 0, 4, 0, NULL);
            draw_count = 0;
            spriteq_draw(NULL, 0, INT_MIN, INT_MAX, 0, 0);
            assert(draw_count == (size_t)count);
            for(i = 0; i < (size_t)count; ++i) assert(drawn_ordinals[i] == (int)i);
            assert(spriteq_get_sprite_max() == 8448);
        }
    }
    spriteq_clear();
    assert(allocation_calls == peak_calls);
    reset_queue_lifetime();
    assert(allocation_calls > peak_calls);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Extend an already sorted and replayed queue across three block boundaries.
 * Independent expected keys verify ties still follow submission order after
 * the sort pointers and growth metadata have both changed.
 */
static void test_append_after_sorted_replay(void)
{
    int i, phase, replay;
    reset_queue_lifetime();
    for(phase = 0; phase < 2; ++phase)
    {
        int first = phase ? 255 : 0;
        int count = phase ? 769 : 255;
        for(i = first; i < count; ++i)
        {
            spriteq_add_dot(i, 0, i % 3, 0, NULL);
            spriteq_entry_at((size_t)i)->sortid = i % 2;
        }
        for(replay = 0; replay < 2; ++replay)
        {
            size_t position = 0;
            int z, sortid;
            draw_count = 0;
            spriteq_draw(NULL, 0, INT_MIN, INT_MAX, 0, 0);
            assert(draw_count == (size_t)count);
            for(z = 0; z < 3; ++z)
                for(sortid = 0; sortid < 2; ++sortid)
                    for(i = 0; i < count; ++i)
                        if(i % 3 == z && i % 2 == sortid)
                            assert(drawn_ordinals[position++] == i);
            assert(position == (size_t)count);
            verify_queue(count);
        }
    }
    assert(spriteq_get_sprite_max() == 1024);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Retain a locked prefix larger than one block while new commands force growth.
 * New-only replay combines the insertion boundary with layer filtering and
 * offsets; locked clearing restores only that prefix without freeing capacity.
 */
static void test_locked_growth_and_filters(void)
{
    enum { PREFIX = 300, TOTAL = 1061 };
    qstruct *addresses[PREFIX];
    size_t i, position, peak_calls;
    reset_queue_lifetime();
    for(i = 0; i < PREFIX; ++i)
    {
        spriteq_add_dot((int)i, 0, (int)i % 3, 0, NULL);
        addresses[i] = spriteq_entry_at(i);
    }
    spriteq_lock();
    for(i = PREFIX; i < TOTAL; ++i) spriteq_add_dot((int)i, 0, (int)i % 3, 0, NULL);
    assert(spriteq_get_sprite_max() == 1280);
    for(i = 0; i < PREFIX; ++i) assert(addresses[i] == spriteq_entry_at(i));
    peak_calls = allocation_calls;
    draw_count = 0;
    spriteq_draw(NULL, 1, 1, 1, 7, 0);
    position = 0;
    for(i = PREFIX; i < TOTAL; ++i)
        if(i % 3 == 1) assert(drawn_ordinals[position++] == (int)i + 7);
    assert(draw_count == position);
    spriteq_clear();
    assert(spriteq_get_sprite_count() == PREFIX);
    assert(spriteq_get_sprite_max() == 1280);
    for(i = 0; i < PREFIX; ++i) assert(order[i] == addresses[i]);
    draw_count = 0;
    spriteq_draw(NULL, 1, INT_MIN, INT_MAX, 0, 0);
    assert(draw_count == 0);
    spriteq_draw(NULL, 0, 1, 1, 0, 0);
    assert(draw_count == 100);
    for(i = 0; i < 100; ++i) assert(drawn_ordinals[i] == (int)i * 3 + 1);
    for(i = PREFIX; i < PREFIX * 2; ++i) spriteq_add_dot((int)i, 0, 1, 0, NULL);
    spriteq_init();
    assert(spriteq_islocked() && spriteq_get_sprite_count() == PREFIX * 2);
    draw_count = 0;
    spriteq_draw(NULL, 1, INT_MIN, INT_MAX, 0, 0);
    assert(draw_count == PREFIX);
    for(i = 0; i < PREFIX; ++i) assert(drawn_ordinals[i] == (int)i + PREFIX);
    spriteq_unlock();
    draw_count = 0;
    spriteq_draw(NULL, 1, INT_MIN, INT_MAX, 0, 0);
    assert(draw_count == PREFIX * 2);
    spriteq_clear();
    assert(spriteq_get_sprite_max() == 1280 && allocation_calls == peak_calls);
}

typedef struct fixture_mesh_owner
{
    const s_depthmap *depth;
    size_t draws;
} fixture_mesh_owner;

/*
 * Damon V. Caskey
 * 2026-11-29
 * Native mesh playback borrows its owner and records the same insertion ID
 * used by the image and primitive fixtures, allowing one mixed-order oracle.
 */
static void fixture_mesh_draw(s_screen *target, void *owner, unsigned id,
                              int offset_x, int offset_y, const s_drawmethod *method)
{
    fixture_mesh_owner *mesh = owner;
    (void)target; (void)offset_y;
    assert(mesh && id == 0 && method);
    ++mesh->draws;
    record_draw(SQT_MESH, offset_x);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Resolve the mesh's current companion at playback rather than capturing it
 * when enqueued, matching the lifetime contract for native mesh commands.
 */
static const s_depthmap *fixture_mesh_depth(const void *owner, unsigned id)
{
    const fixture_mesh_owner *mesh = owner;
    assert(mesh && id == 0);
    return mesh->depth;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Exercise every public admission function through repeated block growth.
 * Settings are copied per command while source objects remain borrowed.
 * Native meshes preserve the enabled plain method; ordinary NULL methods
 * preserve their established disabled-method semantics.
 */
static void test_mixed_commands_and_defaults(void)
{
    enum { COUNT = 1025 };
    const int kinds[] = {SQT_DOT, SQT_LINE, SQT_BOX, SQT_SPRITE,
                         SQT_SPRITE, SQT_SCREEN, SQT_MESH, SQT_MESH};
    s_sprite frame = {0};
    s_screen screen = {0};
    s_sprite_list node = {0};
    s_sprite_map mapping = {0};
    fixture_mesh_owner mesh = {0};
    s_drawmethod method;
    int i;
    reset_queue_lifetime();
    node.sprite = &frame;
    mapping.node = &node;
    mapping.centerx = 3;
    mapping.centery = 5;
    sprite_map = &mapping;
    for(i = 0; i < COUNT; ++i)
    {
        qstruct *entry;
        s_drawmethod *selected;
        method = plainmethod;
        method.scalex = 256 + i;
        selected = (i / 8) % 2 ? &method : NULL;
        switch(i % 8)
        {
        case 0: spriteq_add_dot(i, 0, 7, 1, selected); break;
        case 1: spriteq_add_line(i, 0, i + 1, 1, 7, 1, selected); break;
        case 2: spriteq_add_box(i, 0, 1, 1, 7, 1, selected); break;
        case 3: spriteq_add_frame(i, 0, 7, &frame, selected, 0); break;
        case 4: spriteq_add_sprite(i, 0, 7, 0, selected, 0); break;
        case 5: spriteq_add_screen(i, 0, 7, &screen, selected, 0); break;
        case 6: spriteq_add_mesh(&mesh, 0, i, 0, 7, selected, fixture_mesh_draw); break;
        case 7: spriteq_add_mesh_depth(&mesh, 0, i, 0, 7, selected,
                                       fixture_mesh_draw, fixture_mesh_depth); break;
        }
        entry = spriteq_entry_at((size_t)i);
        method.scalex = -1;
        assert(entry->type == kinds[i % 8] && entry->index == (size_t)i);
        assert(entry->drawmethod.scalex == (selected ? 256 + i : 256));
        assert(!!(entry->drawmethod.config & DRAWMETHOD_CONFIG_ENABLED)
               == !!(selected || i % 8 >= 6));
        if(i % 8 < 3) assert(!entry->frame && !entry->mesh_draw && !entry->mesh_depth);
    }
    assert(spriteq_get_sprite_count() == COUNT && spriteq_get_sprite_max() == 1280);
    spriteq_draw(NULL, 0, INT_MIN, INT_MAX, 0, 0);
    assert(draw_count == COUNT && mesh.draws == 256);
    for(i = 0; i < COUNT; ++i)
    {
        assert(drawn_ordinals[i] == i && drawn_types[i] == kinds[i % 8]);
    }
    assert(frame.centerx == 3 && frame.centery == 5);
    spriteq_clear();
    sprite_map = NULL;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Place depth companions on opposite sides of two growth boundaries. The later
 * mesh reaches behind intervening ordinary commands, so suffix grouping must
 * keep the full overlap in one pass without pulling unrelated HUD/background
 * layers into it. Filtered replay must rebuild only the accepted subset.
 */
static void test_depth_grouping_across_growth(void)
{
    s_depthmap image_depth = {.adjust0 = -20.0f, .adjust65535 = 20.0f};
    s_depthmap mesh_depth = {.adjust0 = -150.0f, .adjust65535 = 10.0f};
    s_sprite frame = {.depth = &image_depth};
    fixture_mesh_owner mesh = {0};
    int i;
    reset_queue_lifetime();
    for(i = 0; i < 255; ++i) spriteq_add_dot(i, 0, 0, 0, NULL);
    spriteq_add_frame(255, 0, 100, &frame, NULL, 0);
    for(i = 256; i < 513; ++i) spriteq_add_dot(i, 0, 101, 0, NULL);
    spriteq_add_mesh_depth(&mesh, 0, 513, 0, 200, NULL,
                           fixture_mesh_draw, fixture_mesh_depth);
    spriteq_add_dot(514, 0, 500, 0, NULL);
    mesh.depth = &mesh_depth;
    assert(spriteq_get_sprite_count() == 515 && spriteq_get_sprite_max() == 768);
    spriteq_draw(NULL, 0, INT_MIN, INT_MAX, 0, 0);
    assert(draw_count == 515 && mesh.draws == 1);
    for(i = 0; i < 515; ++i) assert(drawn_ordinals[i] == i);
    assert(depth_begin_count == 1 && depth_end_count == 1);
    assert(pass_low[0] == 50.0 && pass_high[0] == 210.0);
    assert(depth_layer_count == 259);
    depth_begin_count = depth_end_count = depth_layer_count = 0;
    draw_count = 0;
    spriteq_draw(NULL, 0, 101, 101, 0, 0);
    assert(draw_count == 257 && depth_begin_count == 0 && depth_end_count == 0);
    for(i = 0; i < 257; ++i) assert(drawn_ordinals[i] == i + 256);
    spriteq_clear();
}

static void test_depth_intervals_and_snapshots(void)
{
    s_depthmap depth = {.adjust0 = -20.0f, .adjust65535 = 20.0f};
    s_sprite sprite = {.depth = &depth};
    s_drawmethod method = plainmethod;
    reset_depth_fixture();
    spriteq_add_dot(0, 0, INT_MIN, 0, NULL);
    spriteq_add_dot(1, 0, 100, 0, NULL);
    spriteq_add_frame(2, 0, 110, &sprite, NULL, 0);
    spriteq_add_dot(3, 0, INT_MAX, 0, NULL);
    spriteq_draw(NULL, 0, INT_MIN, INT_MAX, 0, 0);
    assert(depth_begin_count == 1 && depth_end_count == 1);
    assert(pass_low[0] == 90.0 && pass_high[0] == 130.0);
    assert(depth_layer_count == 2 && drawn_layers[0] == 100.0 && drawn_layers[1] == 110.0);

    /* A later mask reaches behind both earlier base layers. Group detection
     * must look ahead before allowing either early layer to bypass depth. */
    reset_depth_fixture();
    depth.adjust0 = -40.0f; depth.adjust65535 = 40.0f;
    spriteq_add_dot(0, 0, 0, 0, NULL);
    spriteq_add_dot(1, 0, 10, 0, NULL);
    spriteq_add_frame(2, 0, 20, &sprite, NULL, 0);
    spriteq_draw(NULL, 0, INT_MIN, INT_MAX, 0, 0);
    assert(depth_begin_count == 1 && depth_end_count == 1 && depth_layer_count == 3);
    assert(pass_low[0] == -20.0 && pass_high[0] == 60.0);

    /* The complete signed16 range retains its width at a large drawing Z.
     * CPU range setup uses double before the GPU receives relative values. */
    reset_depth_fixture();
    depth.adjust0 = DEPTHMAP_ADJUST0_DEFAULT;
    depth.adjust65535 = DEPTHMAP_ADJUST65535_DEFAULT;
    spriteq_add_frame(0, 0, 1500000000, &sprite, NULL, 0);
    spriteq_add_dot(1, 0, 1500000001, 0, NULL);
    spriteq_draw(NULL, 0, INT_MIN, INT_MAX, 0, 0);
    assert(pass_high[0] - pass_low[0] == 65535.0);
    assert(drawn_layers[1] - drawn_layers[0] == 1.0);

    reset_depth_fixture();
    method.config = DRAWMETHOD_CONFIG_ENABLED;
    method.depth.override = 1;
    method.depth.adjust0 = 12.0f; method.depth.adjust65535 = -8.0f;
    spriteq_add_frame(0, 0, 100, &sprite, &method, 0);
    method.depth.adjust0 = method.depth.adjust65535 = 0.0f;
    spriteq_add_frame(1, 0, 200, &sprite, &method, 0);
    method.depth.override = 0;
    spriteq_draw(NULL, 0, INT_MIN, INT_MAX, 0, 0);
    assert(depth_begin_count == 2 && depth_end_count == 2);
    assert(pass_low[0] == 92.0 && pass_high[0] == 112.0);
    assert(pass_low[1] == 200.0 && pass_high[1] == 200.0);
    assert(spriteq_entry_at(0)->drawmethod.depth.override && spriteq_entry_at(1)->drawmethod.depth.override);

    /* Range filtering excludes a mask, so it cannot activate or widen this
     * independent playback pass. Old locked commands obey the same rule. */
    depth_begin_count = depth_end_count = depth_layer_count = 0;
    spriteq_draw(NULL, 0, 201, INT_MAX, 0, 0);
    assert(depth_begin_count == 0);
    spriteq_lock();
    spriteq_add_dot(2, 0, 100, 0, NULL);
    spriteq_draw(NULL, 1, INT_MIN, INT_MAX, 0, 0);
    assert(depth_begin_count == 0);
    reset_depth_fixture();

    /* An explicit pass owns its target/range and survives queued replay. */
    {
        s_screen target = {.pixelformat = PIXEL_32};
        external_depth_target = &target;
        spriteq_add_frame(0, 0, 40, &sprite, NULL, 0);
        spriteq_add_dot(1, 0, 41, 0, NULL);
        spriteq_draw(&target, 0, INT_MIN, INT_MAX, 0, 0);
        assert(depth_begin_count == 0 && depth_end_count == 0);
        assert(depth_layer_count == 2 && drawn_layers[0] == 40.0 && drawn_layers[1] == 41.0);
        assert(gpu_depth_active(&target));
        external_depth_target = NULL;
    }
    reset_depth_fixture();
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Cover storage lifetime before the existing sorting and depth contracts,
 * then close the final lifetime twice to check idempotent shutdown.
 */
int main(void)
{
    spriteq_init();
    test_growth_boundaries();
    test_large_playback_and_retention();
    test_append_after_sorted_replay();
    test_locked_growth_and_filters();
    test_mixed_commands_and_defaults();
    test_depth_grouping_across_growth();
    test_small_queues();
    test_large_queues();
    test_locked_queue();
    test_draw_order_and_filters();
    test_depth_intervals_and_snapshots();
    spriteq_shutdown();
    spriteq_shutdown();
    assert(spriteq_get_sprite_count() == 0 && spriteq_get_sprite_max() == 0);
    puts("spriteq growth, retention, stable-sort and depth tests passed");
    return 0;
}
