/*
 * Test the production sprite queue sorter without requiring a video backend.
 *
 * Build from the repository root:
 * gcc -std=c99 -O2 -ffunction-sections -fdata-sections \
 *   -Iengine -Iengine/source -Iengine/source/gamelib \
 *   tests/test_spriteq_sort.c -Wl,--gc-sections -o test_spriteq_sort
 *
 * The linker drops unused drawing functions and their backend references.
 */

#include <assert.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Access the real static queue and sort function in this test translation unit. */
#define PP_TEST 1 /* Keep standard assert/printf instead of engine log wrappers. */
#include "../engine/source/gamelib/spriteq.c"

const s_drawmethod plainmethod = {.scalex = 256, .scaley = 256};
static int depth_begin_count, depth_end_count, depth_layer_count;
static double pass_low[8], pass_high[8], drawn_layers[16];
static const s_screen *external_depth_target;

int gpu_depth_active(const s_screen *target)
{
    return external_depth_target && (!target || target == external_depth_target);
}

int gpu_depth_begin(s_screen *target, double low, double high)
{
    (void)target;
    assert(depth_begin_count < 8);
    pass_low[depth_begin_count] = low;
    pass_high[depth_begin_count++] = high;
    return 1;
}
void gpu_depth_set_layer(double z)
{
    assert(depth_layer_count < 16);
    drawn_layers[depth_layer_count++] = z;
}
void gpu_depth_end(s_screen *target) { (void)target; ++depth_end_count; }
void gpu_report_rejected_operation(const s_screen *target, gpu_operation operation)
{
    (void)target; (void)operation;
    assert(!"unexpected native depth rejection");
}

static uint32_t random_state = UINT32_C(0x5A17B20C);
static int drawn_ordinals[MAXQSPRITES];
static int draw_count = 0;

/* Capture the public spriteq_draw() order without an actual display. */
void putpixel(unsigned x, unsigned y, int colour, s_screen *screen, s_drawmethod *method)
{
    (void)y;
    (void)colour;
    (void)screen;
    (void)method;
    drawn_ordinals[draw_count++] = (int)x;
}

void putsprite(int x, int y, s_sprite *frame, s_screen *screen, s_drawmethod *method)
{
    (void)x;
    (void)y;
    (void)frame;
    (void)screen;
    (void)method;
}

void putscreen(s_screen *dest, s_screen *src, int x, int y, s_drawmethod *method)
{
    (void)dest;
    (void)src;
    (void)x;
    (void)y;
    (void)method;
}

void putline(int sx, int sy, int ex, int ey, int colour, s_screen *screen, s_drawmethod *method)
{
    (void)sx;
    (void)sy;
    (void)ex;
    (void)ey;
    (void)colour;
    (void)screen;
    (void)method;
}

void putbox(int x, int y, int width, int height, int colour, s_screen *screen, s_drawmethod *method)
{
    (void)x;
    (void)y;
    (void)width;
    (void)height;
    (void)colour;
    (void)screen;
    (void)method;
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

static void prepare_queue(int count)
{
    int i;
    spritequeue_len = count;
    spriteq_old_len = 0;
    spriteq_locked = 0;
    for(i = 0; i < count; i++)
    {
        queue[i].x = i; /* Insertion ordinal and mutation sentinel. */
        order[i] = &queue[i];
    }
}

static void verify_queue(int count)
{
    unsigned char seen[MAXQSPRITES] = {0};
    qstruct *before[MAXQSPRITES];
    int i;

    assert(spritequeue_len == count);
    for(i = 0; i < count; i++)
    {
        ptrdiff_t index = order[i] - queue;
        assert(index >= 0 && index < count);
        assert(!seen[index]);
        seen[index] = 1;
        assert(queue[index].x == index); /* Records were never moved. */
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
            queue[i].z = (count - i) % 5 - 2;
            queue[i].sortid = (count - i) % 3 - 1;
        }
        spriteq_sort();
        verify_queue(count);
    }
}

static void test_large_queues(void)
{
    const int lengths[] = {480, 1000, 2000, MAXQSPRITES};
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
                queue[i].z = (int)(next_random() % 97) - 48;
                queue[i].sortid = (int)(next_random() % 7) - 3;
            }
            queue[0].z = INT_MIN;
            queue[count - 1].z = INT_MAX;
            spriteq_sort();
            verify_queue(count);
        }

        /* Already sorted, all-equal, and reverse-key input distributions. */
        for(iteration = 0; iteration < 3; iteration++)
        {
            prepare_queue(count);
            for(i = 0; i < count; i++)
            {
                queue[i].z = iteration == 0 ? i : iteration == 1 ? 7 : count - i;
                queue[i].sortid = iteration == 1 ? 0 : i;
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
        queue[i].z = 4 - i;
        queue[i].sortid = i;
    }
    spriteq_lock();
    queue[4].x = 4;
    queue[4].z = 2;
    queue[4].sortid = 10;
    order[4] = &queue[4];
    spritequeue_len = 5;
    spriteq_sort();
    verify_queue(5);

    spriteq_clear(); /* Retains the first four entries and resets pointers. */
    assert(spritequeue_len == 4);
    for(i = 0; i < 4; i++) assert(order[i] == queue + i);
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
        queue[i].type = SQT_DOT;
        queue[i].sortid = 0;
        queue[i].y = 0;
        queue[i].params[0] = 0;
    }
    queue[0].z = 2;
    queue[1].z = 0;
    queue[2].z = 1;
    queue[3].z = 1;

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
    queue[4].x = 4;
    queue[4].y = 0;
    queue[4].z = 1;
    queue[4].sortid = 0;
    queue[4].type = SQT_DOT;
    queue[4].params[0] = 0;
    order[4] = &queue[4];
    spritequeue_len = 5;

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
    assert(queue[0].drawmethod.depth.override && queue[1].drawmethod.depth.override);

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

int main(void)
{
    test_small_queues();
    test_large_queues();
    test_locked_queue();
    test_draw_order_and_filters();
    test_depth_intervals_and_snapshots();
    puts("spriteq stable-sort tests passed");
    return 0;
}
