/*
 * Damon V. Caskey - 2026-11-28
 * Numerical artwork depth uses real desktop/GLES rendering. Expected colors
 * are independent drawing-Z comparisons; no shader arithmetic is reused.
 */
#define main depth_shared_colors_main
#include "test_gpu_colors.c"
#undef main
#include <limits.h>
#include "depthmap.h"

static unsigned depth_images_checked;

/* Reuse fixture allocation only. Scene calls link the production screen,
 * sprite, primitive and queue implementations, with no routing shims. */
static s_screen *test_screen(int width, int height, int format)
{
    return colors_screen(width, height, format, 0);
}

static s_sprite *test_sprite(const unsigned char values[4])
{
    return colors_sprite(values, 0);
}

static void release_test_screen(s_screen *screen)
{
    colors_release_screen(screen);
}

static s_depthmap depth_test_map(int width, int height, const unsigned short *samples)
{
    s_depthmap map = {0};
    int i;
    map.references = 1;
    map.image = test_screen(width, height, PIXEL_32);
    map.adjust0 = DEPTHMAP_ADJUST0_DEFAULT;
    map.adjust65535 = DEPTHMAP_ADJUST65535_DEFAULT;
    for(i = 0; i < width * height; ++i)
        ((unsigned *)map.image->data)[i] = (samples[i] >> 8) | ((unsigned)(samples[i] & 255) << 8);
    return map;
}

static s_screen *depth_test_color(int width, int height, unsigned color)
{
    s_screen *screen = test_screen(width, height, PIXEL_32);
    int i;
    for(i = 0; i < width * height; ++i) ((unsigned *)screen->data)[i] = color;
    return screen;
}

static void depth_test_pixels(s_screen *target, const unsigned *expected)
{
    int i;
    gpu_sync_cpu(target);
    for(i = 0; i < target->width * target->height; ++i)
    {
        unsigned actual = ((unsigned *)target->data)[i] & 0x00ffffffu;
        if(actual != expected[i])
        {
            fprintf(stderr, "depth pixel %d: %06x != %06x\n", i, actual, expected[i]);
            abort();
        }
    }
    ++depth_images_checked;
}

static void depth_test_default_and_order(void)
{
    const unsigned short samples[4] = {32758, 32768, 32778, 0};
    const unsigned expected[4] = {0xff0000, 0xff0000, 0x0000ff, 0xff0000};
    s_depthmap map = depth_test_map(4, 1, samples);
    s_screen *art = depth_test_color(4, 1, 0x0000ff);
    s_screen *target = test_screen(4, 1, PIXEL_32);
    unsigned order;
    art->depth = &map;
    for(order = 0; order < 2; ++order)
    {
        uint64_t readbacks = gpu_gl_get_stats()->readbacks;
        assert(gpu_clear_screen(target));
        assert(gpu_depth_begin(target, -32668, 110));
        if(order == 0)
        {
            gpu_depth_set_layer(100);
            assert(gpu_draw_screen(target, art, 0, 0, NULL));
        }
        gpu_depth_set_layer(105);
        assert(gpu_draw_box(target, 0, 0, 4, 1, 0xff0000, NULL));
        if(order == 1)
        {
            gpu_depth_set_layer(100);
            assert(gpu_draw_screen(target, art, 0, 0, NULL));
        }
        gpu_depth_end(target);
        assert(gpu_gl_get_stats()->readbacks == readbacks);
        depth_test_pixels(target, expected);
    }
    art->depth = NULL;
    release_test_screen(art);
    release_test_screen(map.image);
    release_test_screen(target);
}

static void depth_test_range_and_ties(void)
{
    const unsigned short samples[4] = {0, 32768, 32769, 65535};
    const unsigned flat[4] = {0xff0000, 0xff0000, 0xff0000, 0xff0000};
    const unsigned reversed[4] = {0x0000ff, 0xff0000, 0xff0000, 0xff0000};
    s_depthmap map = depth_test_map(4, 1, samples);
    s_screen *art = depth_test_color(4, 1, 0x0000ff);
    s_screen *target = test_screen(4, 1, PIXEL_32);
    s_drawmethod method = plainmethod;
    art->depth = &map;
    method.depth.override = 1;
    method.depth.adjust0 = method.depth.adjust65535 = 0;
    assert(gpu_depth_begin(target, INT_MAX - 20.0, INT_MAX));
    gpu_depth_set_layer(INT_MAX - 10.0);
    assert(gpu_draw_screen(target, art, 0, 0, &method));
    assert(gpu_draw_box(target, 0, 0, 4, 1, 0xff0000, NULL));
    gpu_depth_end(target);
    depth_test_pixels(target, flat);
    method.depth.adjust0 = 10;
    method.depth.adjust65535 = -10;
    assert(gpu_depth_begin(target, INT_MIN, INT_MIN + 20.0));
    gpu_depth_set_layer(INT_MIN + 10.0);
    assert(gpu_draw_screen(target, art, 0, 0, &method));
    assert(gpu_draw_box(target, 0, 0, 4, 1, 0xff0000, NULL));
    gpu_depth_end(target);
    depth_test_pixels(target, reversed);
    art->depth = NULL;
    release_test_screen(art);
    release_test_screen(map.image);
    release_test_screen(target);
}

static void depth_test_numeric_bytes(void)
{
    /* Adjacent raw values must straddle an ordinary drawing layer correctly.
     * Asymmetric bytes catch an endian/channel swap in upload or sampling. */
    const unsigned short samples[4] = {0x1233, 0x1234, 0x1235, 0x3412};
    const unsigned expected[4] = {0xff0000, 0xff0000, 0x0000ff, 0x0000ff};
    s_depthmap map = depth_test_map(4, 1, samples);
    s_screen *art = depth_test_color(4, 1, 0x0000ff);
    s_screen *target = test_screen(4, 1, PIXEL_32);
    art->depth = &map;
    assert(gpu_depth_begin(target, -32768, 32767));
    gpu_depth_set_layer(0);
    assert(gpu_draw_screen(target, art, 0, 0, NULL));
    gpu_depth_set_layer(0x1234 - 32768);
    assert(gpu_draw_box(target, 0, 0, 4, 1, 0xff0000, NULL));
    gpu_depth_end(target);
    depth_test_pixels(target, expected);
    art->depth = NULL;
    release_test_screen(art);
    release_test_screen(map.image);
    release_test_screen(target);
}

static void depth_test_sprite_crop_and_mask(void)
{
    const unsigned char indices[4] = {1, 1, 1, 1};
    const unsigned char opacity[4] = {0, 255, 128, 255};
    const unsigned short samples[6] = {0, 32778, 32778, 32778, 32758, 65535};
    /* Legacy opacity arithmetic is /256 even for the fully opaque byte 255. */
    const unsigned expected[4] = {0xff0000, 0x0000fe, 0xff0000, 0xff0000};
    s_depthmap map = depth_test_map(6, 1, samples);
    s_sprite *sprite = test_sprite(indices), *mask = test_sprite(opacity);
    s_screen *target = test_screen(4, 1, PIXEL_32);
    sprite->depth = &map;
    sprite->offsetx = 1;
    sprite->canvas_width = 6;
    sprite->canvas_height = 1;
    sprite->mask = (struct spritestruct *)mask;
    ((unsigned *)sprite->palette)[1] = 0x0000ff;
    assert(gpu_depth_begin(target, 0, 30));
    gpu_depth_set_layer(10);
    assert(gpu_draw_sprite(target, sprite, 0, 0, NULL));
    gpu_depth_set_layer(15);
    assert(gpu_draw_box(target, 0, 0, 4, 1, 0xff0000, NULL));
    gpu_depth_end(target);
    depth_test_pixels(target, expected);
    gpu_release_sprite(sprite);
    gpu_release_sprite(mask);
    free(sprite); free(mask);
    release_test_screen(map.image);
    release_test_screen(target);
}

static void depth_test_flip_and_isolation(void)
{
    const unsigned short samples[4] = {32758, 32758, 32778, 32778};
    const unsigned flipped[4] = {0x0000ff, 0x0000ff, 0xff0000, 0xff0000};
    const unsigned fresh[4] = {0x00ff00, 0x00ff00, 0x00ff00, 0x00ff00};
    s_depthmap map = depth_test_map(4, 1, samples);
    s_screen *art = depth_test_color(4, 1, 0x0000ff);
    s_screen *target = test_screen(4, 1, PIXEL_32), *other = test_screen(4, 1, PIXEL_32);
    s_drawmethod method = plainmethod;
    method.config |= DRAWMETHOD_CONFIG_FLIP_X;
    art->depth = &map;
    assert(gpu_depth_begin(target, 0, 30));
    gpu_depth_set_layer(10);
    assert(gpu_draw_screen(target, art, 4, 0, &method));
    gpu_depth_set_layer(15);
    assert(gpu_draw_box(target, 0, 0, 4, 1, 0xff0000, NULL));
    gpu_depth_end(target);
    depth_test_pixels(target, flipped);
    assert(gpu_depth_begin(other, -100, 100));
    gpu_depth_set_layer(-100);
    assert(gpu_draw_box(other, 0, 0, 4, 1, 0x00ff00, NULL));
    gpu_depth_end(other);
    depth_test_pixels(other, fresh);
    /* New playback keeps color but begins a fresh depth field. */
    assert(gpu_depth_begin(target, -100, 100));
    gpu_depth_set_layer(-100);
    assert(gpu_draw_box(target, 0, 0, 4, 1, 0x00ff00, NULL));
    gpu_depth_end(target);
    depth_test_pixels(target, fresh);
    art->depth = NULL;
    release_test_screen(art); release_test_screen(map.image);
    release_test_screen(target); release_test_screen(other);
}

static void depth_test_filtered_coverage(void)
{
    const unsigned char indices[4] = {0, 1, 1, 0};
    const unsigned short samples[4] = {32778, 32778, 32778, 32778};
    const unsigned expected[8] = {
        0xff0000, 0xff0000, 0xff0000, 0x0000ff,
        0x0000ff, 0xff0000, 0xff0000, 0xff0000
    };
    s_depthmap map = depth_test_map(4, 1, samples);
    s_sprite *sprite = test_sprite(indices);
    s_screen *target = test_screen(8, 1, PIXEL_32);
    s_drawmethod method = plainmethod;
    method.scalex = 512;
    method.resample = DC_RESAMPLE_BILINEAR;
    sprite->depth = &map;
    ((unsigned *)sprite->palette)[1] = 0x0000ff;
    assert(gpu_depth_begin(target, 0, 30));
    gpu_depth_set_layer(10);
    assert(gpu_draw_sprite(target, sprite, 0, 0, &method));
    gpu_depth_set_layer(15);
    assert(gpu_draw_box(target, 0, 0, 8, 1, 0xff0000, NULL));
    gpu_depth_end(target);
    /* Only the fully covered interior blocks the later intermediate layer.
     * Keyed and partially reconstructed edge pixels leave depth unwritten. */
    depth_test_pixels(target, expected);
    gpu_release_sprite(sprite);
    free(sprite);
    release_test_screen(map.image);
    release_test_screen(target);
}

static void depth_test_pass_lifecycle(void)
{
    const unsigned red[4] = {0x0000ff, 0x0000ff, 0x0000ff, 0x0000ff};
    const unsigned blue[4] = {0xff0000, 0xff0000, 0xff0000, 0xff0000};
    const unsigned green[4] = {0x00ff00, 0x00ff00, 0x00ff00, 0x00ff00};
    static unsigned char font_rows[160 * 10];
    const unsigned char glyph = 0;
    s_screen *target = test_screen(4, 1, PIXEL_32), *other = test_screen(4, 1, PIXEL_32);
    assert(!gpu_depth_active(NULL));
    assert(gpu_depth_begin(target, 0, 30));
    assert(gpu_depth_active(NULL) && gpu_depth_active(target) && !gpu_depth_active(other));
    assert(!gpu_depth_begin(other, 0, 30));
    gpu_depth_end(other);
    assert(gpu_depth_active(target));
    gpu_depth_set_layer(20);
    /* Internal atlas owner keys are not sprite/screen metadata. */
    memset(font_rows, 31, 10);
    assert(gpu_gl_draw_launcher_text(target, 0, 0, 0x0000ff, 0, 0,
                                     &glyph, 1, font_rows, 160));
    gpu_depth_set_layer(15);
    assert(gpu_draw_box(other, 0, 0, 4, 1, 0xff0000, NULL));
    assert(gpu_draw_box(target, 0, 0, 4, 1, 0xff0000, NULL));
    depth_test_pixels(target, red);
    depth_test_pixels(other, blue);
    /* Explicit target clearing also resets its depth attachment. */
    assert(gpu_clear_screen(target));
    assert(gpu_depth_active(target));
    gpu_depth_set_layer(0);
    assert(gpu_draw_box(target, 0, 0, 4, 1, 0x00ff00, NULL));
    depth_test_pixels(target, green);
    gpu_depth_end(target);
    assert(!gpu_depth_active(NULL));
    assert(gpu_draw_box(target, 0, 0, 4, 1, 0xff0000, NULL));
    depth_test_pixels(target, blue);
    assert(gpu_depth_begin(target, 0, 30));
    release_test_screen(target);
    assert(!gpu_depth_active(NULL));
    release_test_screen(other);
}

static void depth_test_queue_integration(void)
{
    const unsigned char indices[4] = {1, 1, 1, 1};
    const unsigned short samples[4] = {32768, 32769, 32770, 32766};
    const unsigned automatic[4] = {0xff0000, 0xff0000, 0x0000ff, 0x00ff00};
    const unsigned joined[4] = {0x00ff00, 0xff0000, 0x0000ff, 0xff0000};
    s_depthmap map = depth_test_map(4, 1, samples);
    s_sprite *mapped = test_sprite(indices), *ordinary = test_sprite(indices);
    s_screen *target = test_screen(4, 1, PIXEL_32);
    uint64_t passes = gpu_gl_get_stats()->depth_passes;
    uint64_t readbacks = gpu_gl_get_stats()->readbacks;
    mapped->depth = &map;
    ((unsigned *)mapped->palette)[1] = 0x0000ff;
    ((unsigned *)ordinary->palette)[1] = 0xff0000;
    spriteq_unlock();
    spriteq_clear();
    /* Extreme background/HUD layers must not dilute the central group's
     * one-unit sample distinction or its equal-depth painter tie. */
    spriteq_add_box(0, 0, 4, 1, INT_MIN, 0x404040, NULL);
    spriteq_add_frame(0, 0, 100, mapped, NULL, 0);
    spriteq_add_frame(0, 0, 101, ordinary, NULL, 0);
    spriteq_add_box(3, 0, 1, 1, INT_MAX, 0x00ff00, NULL);
    spriteq_draw(target, 0, INT_MIN, INT_MAX, 0, 0);
    assert(!gpu_depth_active(NULL));
    assert(gpu_gl_get_stats()->depth_passes == passes + 1);
    assert(gpu_gl_get_stats()->readbacks == readbacks);
    depth_test_pixels(target, automatic);

    assert(gpu_clear_screen(target));
    assert(gpu_depth_begin(target, -32668, 32867));
    gpu_depth_set_layer(103);
    putbox(0, 0, 1, 1, 0x00ff00, target, NULL);
    passes = gpu_gl_get_stats()->depth_passes;
    readbacks = gpu_gl_get_stats()->readbacks;
    spriteq_draw(target, 0, 100, 101, 0, 0);
    assert(gpu_depth_active(target));
    assert(gpu_gl_get_stats()->depth_passes == passes);
    assert(gpu_gl_get_stats()->readbacks == readbacks);
    gpu_depth_end(target);
    depth_test_pixels(target, joined);
    spriteq_clear();
    gpu_release_sprite(mapped); gpu_release_sprite(ordinary);
    free(mapped); free(ordinary);
    release_test_screen(map.image);
    release_test_screen(target);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Cross two command-block boundaries with overlapping native drawing kinds.
 * The mapped sprite appears after the first boundary, while the final HUD
 * pixel appears after the second. Their independent expected colors expose
 * truncated playback and broken depth grouping without CPU render fallbacks.
 */
static void depth_test_queue_growth(void)
{
    const unsigned char indices[4] = {1, 1, 1, 1};
    const unsigned short samples[4] = {32768, 32769, 32770, 32766};
    const unsigned expected[4] = {0xff0000, 0xff0000, 0x0000ff, 0x00ff00};
    s_depthmap map = depth_test_map(4, 1, samples);
    s_sprite *mapped = test_sprite(indices), *ordinary = test_sprite(indices);
    s_screen *source = depth_test_color(4, 1, 0xff0000);
    s_screen *target = test_screen(4, 1, PIXEL_32);
    uint64_t passes = gpu_gl_get_stats()->depth_passes;
    uint64_t readbacks = gpu_gl_get_stats()->readbacks;
    int i;
    mapped->depth = &map;
    ((unsigned *)mapped->palette)[1] = 0x0000ff;
    ((unsigned *)ordinary->palette)[1] = 0xff0000;
    spriteq_unlock();
    spriteq_clear();
    for(i = 0; i < 513; ++i)
    {
        if(i == 256)
        {
            spriteq_add_frame(0, 0, 100, mapped, NULL, 0);
            continue;
        }
        switch(i % 4)
        {
        case 0: spriteq_add_box(0, 0, 4, 1, 101, 0xff0000, NULL); break;
        case 1: spriteq_add_line(0, 0, 3, 0, 101, 0xff0000, NULL); break;
        case 2: spriteq_add_screen(0, 0, 101, source, NULL, 0); break;
        case 3: spriteq_add_frame(0, 0, 101, ordinary, NULL, 0); break;
        }
    }
    spriteq_add_dot(3, 0, INT_MAX, 0x00ff00, NULL);
    assert(spriteq_get_sprite_count() == 514 && spriteq_get_sprite_max() == 768);
    spriteq_draw(target, 0, INT_MIN, INT_MAX, 0, 0);
    assert(!gpu_depth_active(NULL));
    assert(gpu_gl_get_stats()->depth_passes == passes + 1);
    assert(gpu_gl_get_stats()->readbacks == readbacks);
    depth_test_pixels(target, expected);

    /* Discard commands before releasing borrowed artwork. Capacity persists
     * through clearing and the later renderer context renewal in main. */
    spriteq_clear();
    assert(spriteq_get_sprite_max() == 768);
    gpu_release_sprite(mapped); gpu_release_sprite(ordinary);
    free(mapped); free(ordinary);
    release_test_screen(map.image);
    release_test_screen(source);
    release_test_screen(target);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Keep drawing command storage through GPU recreation, then release it at
 * fixture shutdown just as the engine does at process shutdown.
 */
int main(void)
{
    SDL_Window *window;
    SDL_GLContext context;
    pixelformat = PIXEL_32;
    if(SDL_Init(SDL_INIT_VIDEO) != 0) return 77;
    gpu_test_context_attributes();
    window = SDL_CreateWindow("OpenBOR artwork depth tests", 0, 0, 64, 64,
                              SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    context = window ? SDL_GL_CreateContext(window) : NULL;
    if(!context) { if(window) SDL_DestroyWindow(window); SDL_Quit(); return 77; }
    assert(LoadGLFunctions() && gpu_gl_init());
    spriteq_init();
    depth_test_default_and_order();
    depth_test_range_and_ties();
    depth_test_numeric_bytes();
    depth_test_sprite_crop_and_mask();
    depth_test_flip_and_isolation();
    depth_test_filtered_coverage();
    depth_test_pass_lifecycle();
    depth_test_queue_integration();
    depth_test_queue_growth();
    assert(gpu_gl_get_stats()->fallback_draws == 0);
    assert(gpu_gl_get_stats()->depth_mapped_draws >= 6);
    gpu_gl_shutdown();
    assert(gpu_gl_init());
    assert(spriteq_get_sprite_max() == 768);
    depth_test_default_and_order();
    spriteq_shutdown();
    gpu_gl_shutdown();
    SDL_GL_DeleteContext(context); SDL_DestroyWindow(window); SDL_Quit();
    printf("GPU artwork depth passed: %u images; numeric endpoints, order independence, ties, remapping, full-canvas crops, opacity, flips, targets and context renewal.\n", depth_images_checked);
    return 0;
}
