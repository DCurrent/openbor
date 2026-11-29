/*
 * Damon V. Caskey
 * 2026-11-29
 * Verify packed RGB sprites through production encoding, public drawing and
 * real desktop/GLES shaders. Exact pixel oracles cover source color/coverage;
 * equivalent RGB screens check that existing filtered materials are shared.
 */
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL.h>
#include "gpu.h"
#include "gpu_renderer.h"
#include "gpu_test_context.h"
#include "sprite.h"
#include "depthmap.h"
#include "drawmethod_color.h"

#define RGB_BACKGROUND 0x00304050u

const s_drawmethod plainmethod = {
    .config = DRAWMETHOD_CONFIG_ENABLED,
    .alpha = -1, .remap = -1, .scalex = 256, .scaley = 256,
    .xrepeat = 1, .yrepeat = 1,
    .channelr = 255, .channelg = 255, .channelb = 255,
    .affine = {1, 0, 0, 1, 0, 0}, .object_type = OBJECT_TYPE_DRAWMETHOD
};

static unsigned rgb_images_checked;

/* Production allocation checks stay fatal without linking the game logger. */
void *checkAlloc(void *pointer, size_t size, const char *function,
                 const char *file, int line)
{
    (void)size; (void)function; (void)file; (void)line;
    assert(pointer);
    return pointer;
}

/*
 * Damon V. Caskey - 2026-11-29
 * Source construction uses the real encoder for both packed RGB and indexed
 * opacity bytes. Full canvas bounds keep coverage separate from RGB black.
 */
static s_sprite *rgb_sprite(int width, int height, int format, const void *pixels,
                            int centerx, int centery)
{
    size_t bytes = (size_t)width * height * pixelbytes[format];
    s_bitmap *bitmap = calloc(1, sizeof(*bitmap) + bytes);
    s_sprite *sprite;
    unsigned size;
    assert(bitmap);
    bitmap->width = bitmap->clipped_width = width;
    bitmap->height = bitmap->clipped_height = height;
    bitmap->pixelformat = format;
    memcpy(bitmap->data, pixels, bytes);
    size = fakey_encodesprite(bitmap);
    assert(size);
    sprite = calloc(1, size);
    assert(sprite && encodesprite(centerx, centery, bitmap, sprite) == size);
    free(bitmap);
    return sprite;
}

static s_screen *rgb_screen(int width, int height, unsigned color)
{
    s_screen *screen = calloc(1, sizeof(*screen) + (size_t)width * height * sizeof(unsigned));
    int i;
    assert(screen);
    screen->magic = screen_magic;
    screen->width = width;
    screen->height = height;
    screen->pixelformat = PIXEL_32;
    for(i = 0; i < width * height; ++i) ((unsigned *)screen->data)[i] = color;
    return screen;
}

static void rgb_release_screen(s_screen *screen)
{
    gpu_release_screen(screen);
    free(screen);
}

/* Read back only for verification, checking every covered and border pixel. */
static void rgb_verify(s_screen *screen, const unsigned *expected, const char *label)
{
    int i;
    gpu_sync_cpu(screen);
    for(i = 0; i < screen->width * screen->height; ++i)
    {
        unsigned actual = ((unsigned *)screen->data)[i] & 0xffffffu;
        if(actual != (expected[i] & 0xffffffu))
        {
            fprintf(stderr, "%s pixel (%d,%d): %06x != %06x\n", label,
                    i % screen->width, i / screen->width, actual, expected[i] & 0xffffffu);
            abort();
        }
    }
    ++rgb_images_checked;
}

/*
 * Damon V. Caskey - 2026-11-29
 * More than 256 distinct colors, including black, must survive sprite encoding
 * and native upload without a palette. A nonzero pivot verifies sprite origin
 * handling; repeated draws must reuse the texture without readback or copies.
 */
static void rgb_test_full_color_and_cache(void)
{
    enum { WIDTH = 33, HEIGHT = 17, TARGET_WIDTH = 37, TARGET_HEIGHT = 21 };
    unsigned pixels[WIDTH * HEIGHT], expected[TARGET_WIDTH * TARGET_HEIGHT];
    unsigned palette[256];
    s_sprite *sprite;
    s_screen *target = rgb_screen(TARGET_WIDTH, TARGET_HEIGHT, RGB_BACKGROUND);
    s_drawmethod method = plainmethod;
    const gpu_renderer_stats *stats = gpu_gl_get_stats();
    unsigned long uploads, copies, reads, palettes, draws;
    int i, x, y;
    for(i = 0; i < WIDTH * HEIGHT; ++i) pixels[i] = (unsigned)i | ((unsigned)(i * 37 & 255) << 16);
    for(i = 0; i < TARGET_WIDTH * TARGET_HEIGHT; ++i) expected[i] = RGB_BACKGROUND;
    for(i = 0; i < 256; ++i) palette[i] = 0xffffff;
    sprite = rgb_sprite(WIDTH, HEIGHT, PIXEL_32, pixels, 3, 4);
    method.table = (unsigned char *)palette;
    for(y = 0; y < HEIGHT; ++y)
        for(x = 0; x < WIDTH; ++x)
            expected[(y + 2) * TARGET_WIDTH + x + 2] = pixels[y * WIDTH + x];
    copies = stats->destination_copies;
    reads = stats->readbacks;
    palettes = stats->palette_uploads;
    draws = stats->draws;
    putsprite(5, 6, sprite, target, &method);
    assert(stats->draws == draws + 1);
    uploads = stats->uploads;
    for(i = 0; i < 8; ++i) assert(gpu_draw_sprite(target, sprite, 5, 6, &method));
    assert(stats->uploads == uploads && stats->readbacks == reads);
    assert(stats->destination_copies == copies && stats->palette_uploads == palettes);
    rgb_verify(target, expected, "full-color sprite, pivot, black and palette independence");
    freesprite(sprite);
    rgb_release_screen(target);
}

/*
 * Damon V. Caskey - 2026-11-29
 * Re-encoding can retain an object's address while replacing its format and
 * pixels. The encoder must retire the old cached texture before either byte
 * RLE or packed RGB replaces that owner, then upload exactly once on reuse.
 */
static void rgb_test_reencoding(void)
{
    unsigned pixels[] = {0, 0x123456, 0xabcdef, 0x406080};
    const unsigned char indices[] = {0, 1, 2, 3};
    unsigned palette[256] = {0xffffff, 0x102030, 0x405060, 0x708090};
    s_sprite *sprite = rgb_sprite(4, 1, PIXEL_32, pixels, 0, 0);
    s_bitmap *bitmap = calloc(1, sizeof(*bitmap) + sizeof(pixels));
    s_drawmethod method = plainmethod;
    unsigned expected[4], size;
    unsigned long uploads, palettes;
    int pass, i;
    assert(bitmap);
    bitmap->width = bitmap->clipped_width = 4;
    bitmap->height = bitmap->clipped_height = 1;
    method.table = (unsigned char *)palette;
    for(pass = 0; pass < 3; ++pass)
    {
        s_screen *target = rgb_screen(4, 1, RGB_BACKGROUND);
        if(pass)
        {
            bitmap->pixelformat = pass == 1 ? PIXEL_8 : PIXEL_32;
            pixels[1] = 0x654321;
            memcpy(bitmap->data, pass == 1 ? (const void *)indices : (const void *)pixels,
                   pass == 1 ? sizeof(indices) : sizeof(pixels));
            size = fakey_encodesprite(bitmap);
            assert(size && size <= sizeof(*sprite) + sizeof(pixels));
            assert(encodesprite(0, 0, bitmap, sprite) == size);
        }
        for(i = 0; i < 4; ++i)
            expected[i] = pass == 1 ? (indices[i] ? palette[indices[i]] : RGB_BACKGROUND)
                                   : pixels[i];
        assert(gpu_draw_box(target, 0, 0, 4, 1, RGB_BACKGROUND, NULL));
        uploads = gpu_gl_get_stats()->uploads;
        palettes = gpu_gl_get_stats()->palette_uploads;
        assert(gpu_draw_sprite(target, sprite, 0, 0, &method));
        assert(gpu_gl_get_stats()->palette_uploads == palettes + (pass == 1));
        assert(gpu_gl_get_stats()->uploads == uploads + 1 + (pass == 1));
        uploads = gpu_gl_get_stats()->uploads;
        assert(gpu_draw_sprite(target, sprite, 0, 0, &method));
        assert(gpu_gl_get_stats()->uploads == uploads);
        rgb_verify(target, expected, "same-owner RGB/indexed sprite re-encoding");
        rgb_release_screen(target);
    }
    free(bitmap);
    freesprite(sprite);
}

static unsigned rgb_average(unsigned left, unsigned right)
{
    unsigned result = 0, shift;
    for(shift = 0; shift < 24; shift += 8)
        result |= (((left >> shift & 255) + (right >> shift & 255)) / 2) << shift;
    return result;
}

/* Explicit keying is independent of black's ordinary opaque source color. */
static void rgb_test_color_materials(void)
{
    const unsigned pixels[] = {0, 0x0000ff, 0x00ff00, 0xff0000, 0xff00ff, 0x102030};
    s_sprite *sprite = rgb_sprite(6, 1, PIXEL_32, pixels, 0, 0);
    unsigned expected[6];
    int test, i;
    for(test = 0; test < 6; ++test)
    {
        s_drawmethod method = plainmethod;
        s_screen *target = rgb_screen(6, 1, RGB_BACKGROUND);
        for(i = 0; i < 6; ++i) expected[i] = pixels[i];
        switch(test)
        {
        case 0:
            assert(drawmethod_set_chroma(&method, 0, 0));
            assert(drawmethod_set_chroma(&method, 1, 0xff00ff));
            expected[0] = expected[4] = RGB_BACKGROUND;
            break;
        case 1:
            method.config |= DRAWMETHOD_CONFIG_BACKGROUND_TRANSPARENCY;
            expected[0] = RGB_BACKGROUND;
            break;
        case 2:
            method.fillcolor = 0xaabbcc;
            for(i = 0; i < 6; ++i) expected[i] = method.fillcolor;
            break;
        case 3:
            method.tintmode = 6;
            method.tintcolor = 0x406080;
            for(i = 0; i < 6; ++i) expected[i] = rgb_average(pixels[i], method.tintcolor);
            break;
        case 4:
            method.alpha = 6;
            for(i = 0; i < 6; ++i) expected[i] = rgb_average(pixels[i], RGB_BACKGROUND);
            break;
        case 5:
            assert(drawmethod_set_substitute(&method, 0, 0, 0x123456));
            expected[0] = 0x123456;
            break;
        }
        assert(gpu_draw_sprite(target, sprite, 0, 0, &method));
        rgb_verify(target, expected, "RGB sprite color policy");
        rgb_release_screen(target);
    }
    freesprite(sprite);
}

/*
 * Damon V. Caskey - 2026-11-29
 * Replica shadows inherit the artwork's coverage while applying their own
 * fill and blend. Exercise the production coverage helper before native
 * drawing so RGB keys retain cutouts without copying source color effects,
 * transforms, or stored coverage from a disabled source drawmethod.
 */
static void rgb_test_replica_coverage(void)
{
    const unsigned pixels[] = {0, 0xff00ff, 0x112233, 0x00ffff, 0xaabbcc, 0xff0000};
    const unsigned shadow_fill = 0x204060;
    const unsigned shadow_result = rgb_average(shadow_fill, RGB_BACKGROUND);
    s_sprite *sprite = rgb_sprite(6, 1, PIXEL_32, pixels, 0, 0);
    s_drawmethod source = plainmethod;
    unsigned expected[6];
    int test, i;
    assert(drawmethod_set_chroma(&source, 0, pixels[1]));
    assert(drawmethod_set_chroma(&source, 1, pixels[2]));
    assert(drawmethod_set_chroma(&source, 4, pixels[3]));
    assert(drawmethod_set_chroma_enabled(&source, (1u << 0) | (1u << 4)));
    assert(drawmethod_set_substitute(&source, 0, shadow_result, 0xffffff));
    source.tintmode = 6;
    source.tintcolor = 0x102030;
    source.fillcolor = 0x6090c0;
    source.alpha = 3;
    source.scalex = 768;
    source.scaley = 512;
    source.rotate = 90;
    for(test = 0; test < 3; ++test)
    {
        s_drawmethod shadow = plainmethod;
        s_screen *target = rgb_screen(6, 1, RGB_BACKGROUND);
        source.config = DRAWMETHOD_CONFIG_ENABLED | DRAWMETHOD_CONFIG_FLIP_X;
        if(test) source.config |= DRAWMETHOD_CONFIG_BACKGROUND_TRANSPARENCY;
        if(test == 2) source.config &= ~DRAWMETHOD_CONFIG_ENABLED;
        shadow.fillcolor = shadow_fill;
        shadow.alpha = 6;
        drawmethod_copy_coverage(&shadow, &source);
        assert(shadow.fillcolor == shadow_fill && shadow.alpha == 6);
        assert(shadow.tintmode == 0 && shadow.tintcolor == 0);
        assert(shadow.colors.substitute_enabled == 0);
        assert(shadow.scalex == 256 && shadow.scaley == 256 && shadow.rotate == 0);
        for(i = 0; i < 6; ++i)
            expected[i] = (test < 2 && (i == 1 || i == 3)) || (test == 1 && i == 0)
                        ? RGB_BACKGROUND : shadow_result;
        assert(gpu_draw_sprite(target, sprite, 0, 0, &shadow));
        rgb_verify(target, expected, "replica shadow preserves only active source coverage");
        rgb_release_screen(target);
    }
    freesprite(sprite);
}

/*
 * Damon V. Caskey - 2026-11-29
 * Retain authored mask equations and indexed-only opacity storage. Black
 * artwork remains eligible for a full mask sample; no palette is necessary.
 */
static void rgb_test_mask(void)
{
    const unsigned pixels[] = {0, 0x80a0c0, 0xabcdef};
    const unsigned char opacity[] = {255, 128, 0};
    s_sprite *sprite = rgb_sprite(3, 1, PIXEL_32, pixels, 0, 0);
    s_sprite *mask = rgb_sprite(3, 1, PIXEL_8, opacity, 0, 0);
    s_screen *target = rgb_screen(3, 1, RGB_BACKGROUND);
    unsigned expected[3] = {0};
    int i, shift;
    for(i = 0; i < 3; ++i)
        for(shift = 0; shift < 24; shift += 8)
            expected[i] |= (((pixels[i] >> shift & 255) * opacity[i] +
                             (RGB_BACKGROUND >> shift & 255) * (255 - opacity[i])) / 256) << shift;
    sprite->mask = mask;
    assert(gpu_draw_sprite(target, sprite, 0, 0, NULL));
    rgb_verify(target, expected, "RGB artwork with indexed opacity mask");
    sprite->mask = sprite;
    assert(!gpu_draw_sprite(target, sprite, 0, 0, NULL));
    rgb_verify(target, expected, "RGB opacity-mask rejection leaves destination intact");
    sprite->mask = NULL;
    freesprite(mask);
    freesprite(sprite);
    rgb_release_screen(target);
}

/*
 * Damon V. Caskey - 2026-11-29
 * Share the existing screen material path for all filters after RGB sprite
 * admission. Matching pivots/geometry isolate source-format regressions; the
 * broader resampling suite independently verifies the reconstruction kernels.
 */
static void rgb_test_filtered_materials(void)
{
    const unsigned pixels[] = {0, 0xff00ff, 0x406080, 0xffffff,
                               0x112233, 0, 0xabcdef, 0x888888,
                               0xff0000, 0x00ff00, 0x0000ff, 0x102030};
    s_sprite *sprite = rgb_sprite(4, 3, PIXEL_32, pixels, 0, 0);
    s_screen *source = rgb_screen(4, 3, 0);
    int filter;
    memcpy(source->data, pixels, sizeof(pixels));
    for(filter = DC_RESAMPLE_NEAREST; filter < DC_RESAMPLE_END; ++filter)
    {
        s_screen *expected = rgb_screen(16, 12, RGB_BACKGROUND);
        s_screen *actual = rgb_screen(16, 12, RGB_BACKGROUND);
        s_drawmethod method = plainmethod;
        method.resample = filter;
        method.scalex = 448;
        method.scaley = 384;
        assert(drawmethod_set_chroma(&method, 0, 0xff00ff));
        assert(gpu_draw_screen(expected, source, 3, 2, &method));
        assert(gpu_draw_sprite(actual, sprite, 3, 2, &method));
        gpu_sync_cpu(expected);
        rgb_verify(actual, (const unsigned *)expected->data, "RGB sprite filtered screen parity");
        rgb_release_screen(actual);
        rgb_release_screen(expected);
    }
    freesprite(sprite);
    rgb_release_screen(source);
}

/* Numeric depth must keep opaque black in front of lower-depth geometry. */
static void rgb_test_depth(void)
{
    const unsigned pixels[] = {0, 0};
    const unsigned expected[] = {0x334455, 0};
    s_sprite *sprite = rgb_sprite(2, 1, PIXEL_32, pixels, 0, 0);
    s_screen *target = rgb_screen(2, 1, RGB_BACKGROUND);
    s_depthmap depth = {0};
    int order;
    depth.image = rgb_screen(2, 1, 0);
    depth.adjust0 = DEPTHMAP_ADJUST0_DEFAULT;
    depth.adjust65535 = DEPTHMAP_ADJUST65535_DEFAULT;
    ((unsigned *)depth.image->data)[0] = 0x00fe7f; /* Numeric 32766 = layer - 2. */
    ((unsigned *)depth.image->data)[1] = 0x000280; /* Numeric 32770 = layer + 2. */
    sprite->depth = &depth;
    for(order = 0; order < 2; ++order)
    {
        assert(gpu_clear_screen(target));
        assert(gpu_depth_begin(target, 98, 102));
        if(!order)
        {
            gpu_depth_set_layer(100);
            assert(gpu_draw_sprite(target, sprite, 0, 0, NULL));
        }
        gpu_depth_set_layer(101);
        assert(gpu_draw_box(target, 0, 0, 2, 1, 0x334455, NULL));
        if(order)
        {
            gpu_depth_set_layer(100);
            assert(gpu_draw_sprite(target, sprite, 0, 0, NULL));
        }
        gpu_depth_end(target);
        rgb_verify(target, expected, "opaque black RGB depth coverage");
    }
    sprite->depth = NULL;
    freesprite(sprite);
    rgb_release_screen(depth.image);
    rgb_release_screen(target);
}

/*
 * Damon V. Caskey - 2026-11-29
 * Preserve CPU sprite payload across an actual context replacement and require
 * one fresh cached upload. Unused packed high bytes have no coverage meaning.
 */
int main(void)
{
    SDL_Window *window;
    SDL_GLContext context;
    const unsigned pixels[] = {0x00000000, 0xff000000, 0x00123456, 0xffabcdef};
    s_sprite *retained;
    s_screen *target;
    unsigned long uploads;
    if(SDL_Init(SDL_INIT_VIDEO) != 0) return 77;
    gpu_test_context_attributes();
    window = SDL_CreateWindow("OpenBOR RGB sprite tests", 0, 0, 64, 64,
                              SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    context = window ? SDL_GL_CreateContext(window) : NULL;
    if(!context)
    {
        if(window) SDL_DestroyWindow(window);
        SDL_Quit();
        return 77;
    }
    assert(LoadGLFunctions() && gpu_gl_init());
    rgb_test_full_color_and_cache();
    rgb_test_reencoding();
    rgb_test_color_materials();
    rgb_test_replica_coverage();
    rgb_test_mask();
    rgb_test_filtered_materials();
    rgb_test_depth();
    assert(gpu_gl_get_stats()->fallback_draws == 0);
    retained = rgb_sprite(4, 1, PIXEL_32, pixels, 0, 0);
    target = rgb_screen(4, 1, RGB_BACKGROUND);
    assert(gpu_draw_sprite(target, retained, 0, 0, NULL));
    rgb_verify(target, pixels, "RGB source high byte ignored");
    gpu_gl_shutdown();
    SDL_GL_DeleteContext(context);
    context = SDL_GL_CreateContext(window);
    assert(context && LoadGLFunctions() && gpu_gl_init());
    assert(gpu_draw_box(target, 0, 0, 4, 1, RGB_BACKGROUND, NULL));
    uploads = gpu_gl_get_stats()->uploads;
    assert(gpu_draw_sprite(target, retained, 0, 0, NULL));
    assert(gpu_gl_get_stats()->uploads == uploads + 1);
    uploads = gpu_gl_get_stats()->uploads;
    assert(gpu_draw_sprite(target, retained, 0, 0, NULL));
    assert(gpu_gl_get_stats()->uploads == uploads);
    rgb_verify(target, pixels, "RGB sprite context reconstruction");
    freesprite(retained);
    rgb_release_screen(target);
    gpu_gl_shutdown();
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    printf("GPU RGB sprite tests passed: %u complete images, cached RGB upload and context replacement.\n",
           rgb_images_checked);
    return 0;
}
