/*
 * Damon V. Caskey
 * 2026-11-29
 * Verify native RGB/RGBA sprites through production trimming, encoding,
 * public drawing and desktop/GLES shaders. Independent integer oracles cover
 * opacity and material arithmetic. Full-canvas/cropped pairs check that stored
 * transparent margins never change geometry, filtering or depth alignment.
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
#include "bitmap.h"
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

/*
 * Damon V. Caskey
 * 2026-11-29
 * Supply an authored pivot to both representations of one source canvas.
 * Production clipping decides the retained rectangle; production encoding
 * receives the corresponding local pivot. The untrimmed twin preserves every
 * invisible texel and serves as the independent geometric reference.
 */
static s_sprite *rgba_sprite(int width, int height, const unsigned *pixels,
                             e_sprite_alpha alpha, int trim, int centerx, int centery)
{
    s_bitmap *bitmap = allocbitmap(width, height, PIXEL_32);
    s_sprite *sprite;
    unsigned size;
    int left = 0, top = 0;
    assert(bitmap);
    bitmap->source_alpha = alpha;
    memcpy(bitmap->data, pixels, (size_t)width * height * sizeof(*pixels));
    if(trim) clipbitmap(bitmap, &left, NULL, &top, NULL);
    size = fakey_encodesprite(bitmap);
    assert(size);
    sprite = calloc(1, size);
    assert(sprite && encodesprite(centerx - left, centery - top, bitmap, sprite) == size);
    assert(sprite->source_alpha == alpha);
    freebitmap(bitmap);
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

/*
 * Damon V. Caskey
 * 2026-11-29
 * File alpha is ordinary source-over coverage with exact endpoints. Round the
 * complete rational channel result to its nearest output byte. Legacy masks
 * retain their separate 255-complement/256-divisor equation, even when PNG
 * alpha subsequently covers that material result. No renderer helper is used
 * to derive these expectations.
 */
static unsigned rgba_over(unsigned source, unsigned destination, unsigned alpha)
{
    unsigned result = 0, shift;
    for(shift = 0; shift < 24; shift += 8)
        result |= ((((source >> shift & 255) * alpha +
                      (destination >> shift & 255) * (255 - alpha) + 127) / 255) << shift);
    return result;
}

static unsigned rgba_mask_material(unsigned source, unsigned destination,
                                    unsigned numerator, unsigned denominator)
{
    unsigned result = 0, shift;
    for(shift = 0; shift < 24; shift += 8)
        result |= ((((source >> shift & 255) * numerator +
                      (destination >> shift & 255) * (255 * denominator - numerator)) /
                     (256 * denominator)) << shift);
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

static const unsigned rgba_samples[] = {
    0x00ff00ff, 0x010000ff, 0x7f00ff00, 0x80123456, 0xfea0c0e0, 0xff000000
};

/*
 * Damon V. Caskey
 * 2026-11-29
 * Native opacity gates the completed material operation. Alpha one must
 * survive; alpha zero must neither draw nor activate Substitute. Full opacity
 * retains existing fill/tint/blend/channel results exactly, while intermediate
 * values composite once against the original destination.
 */
static void rgba_test_materials(void)
{
    s_sprite *sprite = rgba_sprite(6, 1, rgba_samples, SPRITE_ALPHA_PARTIAL, 0, 0, 0);
    unsigned expected[6];
    int test, i;
    for(test = 0; test < 8; ++test)
    {
        s_drawmethod method = plainmethod;
        s_screen *target = rgb_screen(6, 1, RGB_BACKGROUND);
        if(test == 1) method.fillcolor = 0x90b0d0;
        if(test == 2 || test == 4) { method.tintmode = 6; method.tintcolor = 0x406080; }
        if(test == 3 || test == 4 || test == 5) method.alpha = 6;
        if(test == 5) method.channelr = method.channelg = method.channelb = 128;
        if(test == 6) assert(drawmethod_set_chroma(&method, 0, rgba_samples[3] & 0xffffff));
        for(i = 0; i < 6; ++i)
        {
            unsigned material = rgba_samples[i] & 0xffffff, alpha = rgba_samples[i] >> 24;
            if(test == 1) material = method.fillcolor;
            if(test == 2 || test == 4) material = rgb_average(material, method.tintcolor);
            if(test == 3 || test == 4) material = rgb_average(material, RGB_BACKGROUND);
            if(test == 5) material = rgba_mask_material(material, RGB_BACKGROUND, 128, 1);
            expected[i] = test == 6 && i == 3 ? RGB_BACKGROUND
                                             : rgba_over(material, RGB_BACKGROUND, alpha);
        }
        if(test == 7)
        {
            assert(drawmethod_set_substitute(&method, 0, RGB_BACKGROUND, 0xff00ff));
            assert(drawmethod_set_substitute(&method, 1, expected[3], 0x89abcd));
            expected[3] = 0x89abcd;
        }
        assert(gpu_draw_sprite(target, sprite, 0, 0, &method));
        rgb_verify(target, expected, "native alpha endpoints and completed material coverage");
        rgb_release_screen(target);
    }
    {
        s_drawmethod source = plainmethod, shadow = plainmethod;
        s_screen *target = rgb_screen(6, 1, RGB_BACKGROUND);
        assert(drawmethod_set_chroma(&source, 0, rgba_samples[2] & 0xffffff));
        drawmethod_copy_coverage(&shadow, &source);
        shadow.fillcolor = 0x204060;
        shadow.alpha = 6;
        for(i = 0; i < 6; ++i)
            expected[i] = i == 2 ? RGB_BACKGROUND
                         : rgba_over(rgb_average(shadow.fillcolor, RGB_BACKGROUND),
                                      RGB_BACKGROUND, rgba_samples[i] >> 24);
        assert(gpu_draw_sprite(target, sprite, 0, 0, &shadow));
        rgb_verify(target, expected, "replica shadow preserves intrinsic and material coverage");
        rgb_release_screen(target);
    }
    freesprite(sprite);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Separate binary source transparency requires no destination snapshot. Its
 * opaque black is still visible, and its fully hidden texels remain holes.
 * Unmarked RGB/screens keep ignoring their high byte, regardless of a previous
 * draw's alpha uniforms. Empty trimmed artwork performs no native draw.
 */
static void rgba_test_metadata_isolation(void)
{
    const unsigned pixels[] = {0x00abcdef, 0xff000000, 0xff123456, 0x00ff00ff};
    const unsigned expected[] = {RGB_BACKGROUND, 0, 0x123456, RGB_BACKGROUND};
    const unsigned invisible[] = {0x00ff00ff, 0x00112233};
    s_sprite *binary = rgba_sprite(4, 1, pixels, SPRITE_ALPHA_BINARY, 1, 0, 0);
    s_sprite *ordinary = rgba_sprite(4, 1, pixels, SPRITE_ALPHA_OPAQUE, 0, 0, 0);
    s_sprite *empty = rgba_sprite(2, 1, invisible, SPRITE_ALPHA_BINARY, 1, 0, 0);
    s_screen *source = rgb_screen(4, 1, 0);
    s_screen *target = rgb_screen(4, 1, RGB_BACKGROUND);
    unsigned long copies = gpu_gl_get_stats()->destination_copies, draws;
    memcpy(source->data, pixels, sizeof(pixels));
    assert(binary->width == 2 && binary->offsetx == 1 && !empty->width && !empty->height);
    assert(gpu_draw_sprite(target, binary, 0, 0, NULL));
    assert(gpu_gl_get_stats()->destination_copies == copies);
    rgb_verify(target, expected, "binary alpha and opaque black");
    assert(gpu_draw_sprite(target, ordinary, 0, 0, NULL));
    rgb_verify(target, pixels, "ordinary RGB ignores prior native alpha state");
    assert(gpu_draw_sprite(target, binary, 0, 0, NULL));
    assert(gpu_draw_screen(target, source, 0, 0, NULL));
    rgb_verify(target, pixels, "RGB screen high byte stays unused after alpha sprite");
    draws = gpu_gl_get_stats()->draws;
    assert(gpu_draw_sprite(target, empty, 0, 0, NULL));
    assert(gpu_gl_get_stats()->draws == draws);
    rgb_verify(target, pixels, "fully transparent trimmed sprite leaves destination intact");
    freesprite(binary); freesprite(ordinary); freesprite(empty);
    rgb_release_screen(source); rgb_release_screen(target);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Cross the complete source-alpha endpoint set with zero, half and full legacy
 * mask values. Mask material precedence and arithmetic remain unchanged; PNG
 * alpha covers that material result once. The bilinear oracle uses exact
 * quarter weights and hidden blue RGB to expose color leakage or double alpha.
 */
static void rgba_test_masks(void)
{
    unsigned pixels[18], expected[18];
    unsigned char opacity[18];
    s_sprite *sprite, *mask;
    s_screen *target;
    s_drawmethod method = plainmethod;
    int i;
    for(i = 0; i < 18; ++i)
    {
        unsigned mask_value = i / 6 == 0 ? 0 : i / 6 == 1 ? 128 : 255;
        pixels[i] = rgba_samples[i % 6];
        opacity[i] = (unsigned char)mask_value;
        expected[i] = rgba_over(rgba_mask_material(pixels[i] & 0xffffff, RGB_BACKGROUND,
                                                   mask_value, 1),
                                 RGB_BACKGROUND, pixels[i] >> 24);
    }
    sprite = rgba_sprite(18, 1, pixels, SPRITE_ALPHA_PARTIAL, 0, 0, 0);
    mask = rgb_sprite(18, 1, PIXEL_8, opacity, 0, 0);
    sprite->mask = mask;
    method.tintmode = 6; method.tintcolor = 0x406080; method.alpha = 3;
    target = rgb_screen(18, 1, RGB_BACKGROUND);
    assert(gpu_draw_sprite(target, sprite, 0, 0, &method));
    rgb_verify(target, expected, "native alpha covers legacy mask material exactly once");
    sprite->mask = NULL;
    freesprite(mask); freesprite(sprite); rgb_release_screen(target);
    {
        const unsigned filtered_pixels[] = {0x800000ff, 0x00ff0000, 0xff00ff00};
        const unsigned char filtered_mask[] = {255, 255, 128};
        unsigned actual, golden;
        sprite = rgba_sprite(3, 1, filtered_pixels, SPRITE_ALPHA_PARTIAL, 0, 0, 0);
        mask = rgb_sprite(3, 1, PIXEL_8, filtered_mask, 0, 0);
        sprite->mask = mask;
        target = rgb_screen(6, 1, RGB_BACKGROUND);
        method = plainmethod;
        method.scalex = 512;
        method.resample = DC_RESAMPLE_BILINEAR;
        assert(gpu_draw_sprite(target, sprite, 0, 0, &method));
        gpu_sync_cpu(target);
        actual = ((unsigned *)target->data)[1] & 0xffffff;
        golden = rgba_over(rgba_mask_material(0x0000ff, RGB_BACKGROUND, 255 * 3, 4),
                            RGB_BACKGROUND, 128);
        if(actual != golden)
        {
            fprintf(stderr, "filtered alpha/mask interior: %06x != %06x\n", actual, golden);
            abort();
        }
        actual = ((unsigned *)target->data)[3] & 0xffffff;
        golden = rgba_mask_material(0x00ff00, RGB_BACKGROUND, 128, 4);
        if(actual != golden)
        {
            fprintf(stderr, "filtered opaque-alpha/partial-mask edge: %06x != %06x\n", actual, golden);
            abort();
        }
        ++rgb_images_checked;
        sprite->mask = NULL;
        freesprite(mask); freesprite(sprite); rgb_release_screen(target);
    }
}

/* Opaque texels write depth; fractional and absent coverage do not. */
static void rgba_test_depth(void)
{
    const unsigned pixels[] = {0x00ff00ff, 0x010000ff, 0x80123456, 0xff000000};
    const unsigned rear = 0x90a0b0;
    s_sprite *sprite = rgba_sprite(4, 1, pixels, SPRITE_ALPHA_PARTIAL, 0, 0, 0);
    int order, i;
    for(order = 0; order < 2; ++order)
    {
        unsigned expected[4];
        s_screen *target = rgb_screen(4, 1, RGB_BACKGROUND);
        assert(gpu_depth_begin(target, 0, 20));
        if(!order)
        {
            gpu_depth_set_layer(0);
            assert(gpu_draw_box(target, 0, 0, 4, 1, rear, NULL));
        }
        gpu_depth_set_layer(10);
        assert(gpu_draw_sprite(target, sprite, 0, 0, NULL));
        if(order)
        {
            gpu_depth_set_layer(0);
            assert(gpu_draw_box(target, 0, 0, 4, 1, rear, NULL));
        }
        gpu_depth_end(target);
        for(i = 0; i < 4; ++i)
            expected[i] = order && i != 3 ? rear : rgba_over(pixels[i], rear, pixels[i] >> 24);
        rgb_verify(target, expected, "native alpha opaque/partial/transparent depth ownership");
        rgb_release_screen(target);
    }
    freesprite(sprite);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Reuse one sprite address while changing native-alpha classification and
 * storage format. Each encode must retire the previous texture; later draws
 * of the replacement must reuse it. Indexed draws following alpha artwork
 * must restore index-zero coverage and palette lookup without stale alpha.
 */
static void rgba_test_reencoding(void)
{
    unsigned pixels[] = {0x00ff00ff, 0x80123456, 0xff000000};
    const unsigned char indices[] = {0, 1, 2};
    unsigned palette[256] = {0xffffff, 0x123456, 0};
    s_bitmap *bitmap = allocbitmap(3, 1, PIXEL_32);
    s_sprite *sprite = calloc(1, sizeof(*sprite) + 64);
    s_drawmethod method = plainmethod;
    int pass, i;
    assert(bitmap && sprite);
    method.table = (unsigned char *)palette;
    for(pass = 0; pass < 5; ++pass)
    {
        s_screen *target = rgb_screen(3, 1, RGB_BACKGROUND);
        unsigned expected[3], size;
        unsigned long uploads, copies;
        bitmap->pixelformat = pass == 3 ? PIXEL_8 : PIXEL_32;
        bitmap->source_alpha = pass == 0 || pass == 4 ? SPRITE_ALPHA_PARTIAL
                             : pass == 2 ? SPRITE_ALPHA_BINARY : SPRITE_ALPHA_OPAQUE;
        pixels[1] = (pass == 2 ? 0xff000000 : 0x80000000) | 0x123456;
        memcpy(bitmap->data, pass == 3 ? (const void *)indices : (const void *)pixels,
                pass == 3 ? sizeof(indices) : sizeof(pixels));
        size = fakey_encodesprite(bitmap);
        assert(size && size <= sizeof(*sprite) + 64);
        assert(encodesprite(0, 0, bitmap, sprite) == size);
        for(i = 0; i < 3; ++i)
            expected[i] = pass == 3 ? (indices[i] ? palette[indices[i]] : RGB_BACKGROUND)
                        : bitmap->source_alpha == SPRITE_ALPHA_OPAQUE ? pixels[i] & 0xffffff
                        : rgba_over(pixels[i], RGB_BACKGROUND, pixels[i] >> 24);
        assert(gpu_draw_box(target, 0, 0, 3, 1, RGB_BACKGROUND, NULL));
        uploads = gpu_gl_get_stats()->uploads;
        copies = gpu_gl_get_stats()->destination_copies;
        assert(gpu_draw_sprite(target, sprite, 0, 0, &method));
        assert(gpu_gl_get_stats()->uploads >= uploads + 1);
        assert(gpu_gl_get_stats()->destination_copies == copies +
                 (bitmap->source_alpha == SPRITE_ALPHA_PARTIAL));
        uploads = gpu_gl_get_stats()->uploads;
        assert(gpu_draw_box(target, 0, 0, 3, 1, RGB_BACKGROUND, NULL));
        assert(gpu_draw_sprite(target, sprite, 0, 0, &method));
        assert(gpu_gl_get_stats()->uploads == uploads);
        rgb_verify(target, expected, "same-owner partial/opaque/binary/indexed re-encoding");
        rgb_release_screen(target);
    }
    freesprite(sprite);
    freebitmap(bitmap);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Crop equivalence is observable authoring behavior, independent of shader
 * implementation: discarding fully invisible storage cannot move the sprite,
 * extend its edge colors, change filtering, or shift the depth companion.
 * Keep hidden RGB/mask noise in the full reference so equality also checks
 * virtual transparent taps outside the smaller uploaded rectangle.
 */
static void rgba_test_crop_equivalence(void)
{
    enum { WIDTH = 7, HEIGHT = 6, TARGET = 40 };
    unsigned pixels[WIDTH * HEIGHT];
    unsigned char opacity[WIDTH * HEIGHT], cropped_opacity[3 * 4];
    s_sprite *full, *cropped, *full_mask, *cropped_mask;
    s_depthmap depth = {0};
    int x, y, filter, pose, masked, mapped;
    for(y = 0; y < HEIGHT; ++y)
        for(x = 0; x < WIDTH; ++x)
        {
            unsigned alpha = 0;
            if(x >= 2 && x <= 4 && y >= 1 && y <= 4)
                alpha = (x == 2 && y == 1) ? 1 : (x + y) % 3 == 0 ? 128 : 255;
            if(x == 3 && y == 2) alpha = 0;
            pixels[y * WIDTH + x] = (alpha << 24) | (alpha ? (unsigned)(x * 53) |
                                       ((unsigned)(y * 47) << 8) | 0x00330000 : 0x00ff00ff);
            opacity[y * WIDTH + x] = (unsigned char)((x + y) % 2 ? 255 : 128);
            if(x >= 2 && x <= 4 && y >= 1 && y <= 4)
                cropped_opacity[(y - 1) * 3 + x - 2] = opacity[y * WIDTH + x];
        }
    full = rgba_sprite(WIDTH, HEIGHT, pixels, SPRITE_ALPHA_PARTIAL, 0, 3, 3);
    cropped = rgba_sprite(WIDTH, HEIGHT, pixels, SPRITE_ALPHA_PARTIAL, 1, 3, 3);
    assert(cropped->width == 3 && cropped->height == 4 &&
           cropped->offsetx == 2 && cropped->offsety == 1);
    full_mask = rgb_sprite(WIDTH, HEIGHT, PIXEL_8, opacity, 0, 0);
    cropped_mask = rgb_sprite(3, 4, PIXEL_8, cropped_opacity, 0, 0);
    depth.image = rgb_screen(WIDTH, HEIGHT, 0);
    depth.adjust0 = DEPTHMAP_ADJUST0_DEFAULT;
    depth.adjust65535 = DEPTHMAP_ADJUST65535_DEFAULT;
    for(y = 0; y < HEIGHT; ++y)
        for(x = 0; x < WIDTH; ++x)
        {
            unsigned value = 32768 + x - y;
            ((unsigned *)depth.image->data)[y * WIDTH + x] = colour32((unsigned char)(value >> 8),
                                                                     (unsigned char)value, 0);
        }
    for(masked = 0; masked < 2; ++masked)
        for(mapped = 0; mapped < 2; ++mapped)
            for(filter = DC_RESAMPLE_NEAREST; filter < DC_RESAMPLE_END; ++filter)
                for(pose = 0; pose < 8; ++pose)
                {
                    s_drawmethod method = plainmethod;
                    s_screen *expected = rgb_screen(TARGET, TARGET, RGB_BACKGROUND);
                    s_screen *actual = rgb_screen(TARGET, TARGET, RGB_BACKGROUND);
                    s_screen *targets[] = {expected, actual};
                    s_sprite *sprites[] = {full, cropped};
                    int which;
                    char label[100];
                    if(mapped && pose != 0 && pose != 4 && pose != 5 && pose != 7)
                    {
                        rgb_release_screen(expected); rgb_release_screen(actual);
                        continue;
                    }
                    method.resample = filter;
                    if(pose) { method.scalex = 448; method.scaley = 384; }
                    if(pose == 2 || pose == 3) method.config |= DRAWMETHOD_CONFIG_FLIP_X;
                    if(pose == 3) method.config |= DRAWMETHOD_CONFIG_FLIP_Y;
                    if(pose == 4) method.rotate = 29;
                    if(pose == 5)
                    {
                        method.config |= DRAWMETHOD_CONFIG_AFFINE | DRAWMETHOD_CONFIG_FLIP_Y;
                        method.affine = (affine_transform){1.5f, -0.375f, 0.25f, 1.25f, 0.3125f, -0.1875f};
                    }
                    if(pose == 6) method.shiftx = 96;
                    if(pose == 7)
                    {
                        method.config |= DRAWMETHOD_CONFIG_CURVE;
                        method.curve = (s_drawmethod_curve)DRAWMETHOD_CURVE_INITIALIZER;
                        method.curve.angle = 60;
                        method.curve.axis = 25;
                        method.curve.perspective = 2;
                        method.curve.scrollx = -1.125f;
                        method.curve.scrolly = 0.75f;
                        method.curve.wrap = DC_CURVE_WRAP_REPEAT;
                    }
                    full->mask = masked ? full_mask : NULL;
                    cropped->mask = masked ? cropped_mask : NULL;
                    full->depth = cropped->depth = mapped ? &depth : NULL;
                    for(which = 0; which < 2; ++which)
                    {
                        if(mapped)
                        {
                            assert(gpu_depth_begin(targets[which], 90, 110));
                            gpu_depth_set_layer(100);
                        }
                        assert(gpu_draw_sprite(targets[which], sprites[which], 20, 20, &method));
                        if(mapped)
                        {
                            gpu_depth_set_layer(101);
                            assert(gpu_draw_box(targets[which], 0, 0, TARGET, TARGET, 0x223344, NULL));
                            gpu_depth_end(targets[which]);
                        }
                    }
                    gpu_sync_cpu(expected);
                    if(mapped && filter == DC_RESAMPLE_NEAREST && pose == 0)
                    {
                        unsigned surviving = 0;
                        for(which = 0; which < TARGET * TARGET; ++which)
                            surviving += (((unsigned *)expected->data)[which] & 0xffffff) != 0x223344;
                        assert(surviving > 0 && surviving < 3 * 4);
                    }
                    snprintf(label, sizeof(label), "alpha crop parity filter=%d pose=%d mask=%d depth=%d",
                              filter, pose, masked, mapped);
                    rgb_verify(actual, (const unsigned *)expected->data, label);
                    rgb_release_screen(expected); rgb_release_screen(actual);
                }
    full->mask = cropped->mask = NULL;
    full->depth = cropped->depth = NULL;
    freesprite(full_mask); freesprite(cropped_mask);
    freesprite(full); freesprite(cropped);
    rgb_release_screen(depth.image);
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
    s_sprite *retained, *alpha_retained;
    s_screen *target, *alpha_target;
    unsigned alpha_expected[6];
    int i;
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
    rgba_test_materials();
    rgba_test_metadata_isolation();
    rgba_test_masks();
    rgba_test_depth();
    rgba_test_reencoding();
    rgba_test_crop_equivalence();
    assert(gpu_gl_get_stats()->fallback_draws == 0);
    retained = rgb_sprite(4, 1, PIXEL_32, pixels, 0, 0);
    target = rgb_screen(4, 1, RGB_BACKGROUND);
    assert(gpu_draw_sprite(target, retained, 0, 0, NULL));
    rgb_verify(target, pixels, "RGB source high byte ignored");
    alpha_retained = rgba_sprite(6, 1, rgba_samples, SPRITE_ALPHA_PARTIAL, 1, 0, 0);
    alpha_target = rgb_screen(6, 1, RGB_BACKGROUND);
    for(i = 0; i < 6; ++i)
        alpha_expected[i] = rgba_over(rgba_samples[i], RGB_BACKGROUND, rgba_samples[i] >> 24);
    assert(gpu_draw_sprite(alpha_target, alpha_retained, 0, 0, NULL));
    rgb_verify(alpha_target, alpha_expected, "native alpha before context replacement");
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
    assert(gpu_draw_box(alpha_target, 0, 0, 6, 1, RGB_BACKGROUND, NULL));
    uploads = gpu_gl_get_stats()->uploads;
    assert(gpu_draw_sprite(alpha_target, alpha_retained, 0, 0, NULL));
    assert(gpu_gl_get_stats()->uploads == uploads + 1);
    uploads = gpu_gl_get_stats()->uploads;
    assert(gpu_draw_box(alpha_target, 0, 0, 6, 1, RGB_BACKGROUND, NULL));
    assert(gpu_draw_sprite(alpha_target, alpha_retained, 0, 0, NULL));
    assert(gpu_gl_get_stats()->uploads == uploads);
    rgb_verify(alpha_target, alpha_expected, "trimmed native alpha context reconstruction and reuse");
    freesprite(retained);
    freesprite(alpha_retained);
    rgb_release_screen(target);
    rgb_release_screen(alpha_target);
    gpu_gl_shutdown();
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    printf("GPU RGB/alpha sprite tests passed: %u image checks, independent opacity/material oracles, trim/filter/depth parity and context replacement.\n",
           rgb_images_checked);
    return 0;
}
