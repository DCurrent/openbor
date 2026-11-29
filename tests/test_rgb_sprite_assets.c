/*
 * Damon V. Caskey
 * 2026-11-29
 * Decode real PNG artwork through production sprite loading and encoding.
 * Independent authored pixels verify RGB channels, PNG opacity, alpha trim,
 * palette identities, geometry, font/mask rejection and failure cleanup.
 */
#include <assert.h>
#include <fcntl.h>
#include <limits.h>
#include <png.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "types.h"
#include "bitmap.h"
#include "loadimg.h"
#include "sprite.h"
#include "screen.h"
#include "gpu.h"
#include "depthmap.h"

#undef malloc
#undef calloc
#undef realloc

static int open_handles, pack_forwarded, submitted, rejected;
static unsigned sprite_releases;

void *checkAlloc(void *pointer, size_t size, const char *function,
                 const char *file, int line)
{
    (void)function; (void)file; (void)line;
    assert(pointer || !size);
    return pointer;
}

int openpackfile(const char *filename, const char *packfilename)
{
    int handle;
    if(packfilename)
    {
        assert(!strcmp(packfilename, "fixture.pak"));
        pack_forwarded = 1;
    }
    handle = open(filename, O_RDONLY);
    if(handle >= 0) ++open_handles;
    return handle;
}

int readpackfile(int handle, void *buffer, int length)
{
    return (int)read(handle, buffer, (size_t)length);
}

int seekpackfile(int handle, int offset, int whence)
{
    return (int)lseek(handle, offset, whence);
}

int closepackfile(int handle)
{
    assert(open_handles > 0);
    --open_handles;
    return close(handle);
}

void gpu_release_sprite(s_sprite *sprite) { (void)sprite; ++sprite_releases; }
void gpu_release_screen(s_screen *screen) { (void)screen; }
void gpu_sync_cpu(s_screen *screen) { (void)screen; }
void depthmap_release(s_depthmap *depth) { assert(!depth); }

int gpu_draw_sprite(s_screen *screen, s_sprite *sprite, int x, int y,
                    const s_drawmethod *method)
{
    (void)method;
    assert(screen && screen->pixelformat == PIXEL_32);
    assert(sprite && pixel_format_supported(sprite->pixelformat));
    assert(x == 7 && y == 11);
    ++submitted;
    return 1;
}

void gpu_report_rejected_image_operation(const s_screen *screen, gpu_operation operation,
                                         const s_drawmethod *method)
{
    (void)screen; (void)operation; (void)method;
    ++rejected;
}

static uint32_t expected_rgb(const unsigned char *rgb)
{
#if REVERSE_COLOR
    return ((uint32_t)rgb[0] << 16) | ((uint32_t)rgb[1] << 8) | rgb[2];
#else
    return ((uint32_t)rgb[2] << 16) | ((uint32_t)rgb[1] << 8) | rgb[0];
#endif
}

static uint32_t *bitmap_pixels(s_bitmap *bitmap)
{
    return (uint32_t *)((unsigned char *)bitmap + offsetof(s_bitmap, data));
}

static uint32_t expected_rgba(const unsigned char *rgba)
{
    return expected_rgb(rgba) | ((uint32_t)rgba[3] << 24);
}

static void write_png(const char *path, unsigned width, unsigned height, int depth,
                       int color, int interlace, const unsigned char *pixels,
                       const png_color *palette, int color_count, int transparency)
{
    FILE *file = fopen(path, "wb");
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png_create_info_struct(png);
    unsigned row;
    int channels = color == PNG_COLOR_TYPE_RGB ? 3 : color == PNG_COLOR_TYPE_RGBA ? 4 : 1;
    size_t stride = (size_t)width * (size_t)channels * (size_t)depth / 8u;
    png_bytep *rows = malloc((size_t)height * sizeof(*rows));
    assert(file && png && info && rows);
    assert(!setjmp(png_jmpbuf(png)));
    png_init_io(png, file);
    png_set_IHDR(png, info, width, height, depth, color, interlace,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    if(palette) png_set_PLTE(png, info, palette, color_count);
    if(transparency)
    {
        if(color == PNG_COLOR_TYPE_PALETTE)
        {
            unsigned char opacity[256];
            memset(opacity, 255, sizeof(opacity));
            opacity[1] = 0;
            opacity[128] = 127;
            png_set_tRNS(png, info, opacity, color_count, NULL);
        }
        else
        {
            png_color_16 key = {0};
            /* Fixture 1 keys black; fixture 2 keys a nonblack RGB triple. */
            if(transparency == 2) { key.red = 17; key.green = 34; key.blue = 51; }
            png_set_tRNS(png, info, NULL, 0, &key);
        }
    }
    png_set_gAMA(png, info, 0.45455);
    png_write_info(png, info);
    for(row = 0; row < height; ++row) rows[row] = (png_bytep)(pixels + row * stride);
    png_write_image(png, rows);
    png_write_end(png, info);
    png_destroy_write_struct(&png, &info);
    free(rows);
    assert(!fclose(file));
}

static void damage_file(const char *source, const char *destination, int mode)
{
    FILE *file = fopen(source, "rb");
    unsigned char *bytes;
    long length;
    assert(file && !fseek(file, 0, SEEK_END));
    length = ftell(file);
    assert(length > 40 && !fseek(file, 0, SEEK_SET));
    bytes = malloc((size_t)length);
    assert(bytes && fread(bytes, 1, (size_t)length, file) == (size_t)length);
    assert(!fclose(file));
    if(mode == 0) bytes[29] ^= 0x80; /* IHDR CRC. */
    else if(mode == 1) --length; /* Final IEND CRC, after pixels were allocated. */
    else length /= 2; /* Truncated IDAT. */
    file = fopen(destination, "wb");
    assert(file && fwrite(bytes, 1, (size_t)length, file) == (size_t)length);
    assert(!fclose(file));
    free(bytes);
}

static s_sprite *encode(s_bitmap *bitmap)
{
    unsigned size = fakey_encodesprite(bitmap);
    s_sprite *sprite;
    assert(size >= sizeof(*sprite));
    sprite = malloc((size_t)size + 32u);
    assert(sprite);
    /* Font and mask allocation also use malloc: encoding must initialize
     * opacity metadata rather than inheriting bytes from the prior owner. */
    memset(sprite, 0x5B, size);
    memset((unsigned char *)sprite + size, 0xA7, 32);
    assert(encodesprite(19, 23, bitmap, sprite) == size);
    {
        unsigned index;
        for(index = 0; index < 32; ++index)
            assert(((unsigned char *)sprite)[size + index] == 0xA7);
    }
    return sprite;
}

static void test_rgb(const char *directory)
{
    enum { WIDTH = 257, HEIGHT = 3, COUNT = WIDTH * HEIGHT };
    unsigned char pixels[COUNT * 3];
    char path[1024], base[1024], folder[1024];
    s_bitmap *bitmap;
    s_sprite *sprite;
    s_screen target = {.pixelformat = PIXEL_32};
    int index, left, right, top, bottom, before;

    for(index = 0; index < COUNT; ++index)
    {
        pixels[index * 3] = (unsigned char)index;
        pixels[index * 3 + 1] = (unsigned char)(index >> 8);
        pixels[index * 3 + 2] = (unsigned char)(index * 37);
    }
    snprintf(folder, sizeof(folder), "%s/rgb-assets.v1", directory);
    assert(!mkdir(folder, 0700) || access(folder, F_OK) == 0);
    assert(snprintf(base, sizeof(base), "%s/rgb", folder) < (int)sizeof(base));
    assert(snprintf(path, sizeof(path), "%s.png", base) < (int)sizeof(path));
    write_png(path, WIDTH, HEIGHT, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
              pixels, NULL, 0, 0);
    bitmap = loadspritebitmap(base, "fixture.pak", PIXEL_x8);
    assert(bitmap && pack_forwarded && !open_handles);
    assert(bitmap->pixelformat == PIXEL_32 && !bitmap->palette);
    assert(bitmap->source_alpha == SPRITE_ALPHA_OPAQUE);
    assert(bitmap->width == WIDTH && bitmap->height == HEIGHT);
    for(index = 0; index < COUNT; ++index)
        assert(bitmap_pixels(bitmap)[index] == expected_rgb(pixels + index * 3));

    /* Ordinary RGB has no implicit transparent color, including black. */
    left = right = top = bottom = -1;
    clipbitmap(bitmap, &left, &right, &top, &bottom);
    assert(left == 0 && right == 0 && top == 0 && bottom == 0);
    assert(bitmap->clipped_width == WIDTH && bitmap->clipped_height == HEIGHT);
    sprite = encode(bitmap);
    assert(sprite->pixelformat == PIXEL_32 && !sprite->palette && !sprite->mask && !sprite->depth);
    assert(sprite->source_alpha == SPRITE_ALPHA_OPAQUE);
    assert(sprite->centerx == 19 && sprite->centery == 23);
    assert(sprite->canvas_width == WIDTH && sprite->canvas_height == HEIGHT);
    assert(sprite->width == WIDTH && sprite->height == HEIGHT && sprite->offsetx == 0 && sprite->offsety == 0);
    for(index = 0; index < COUNT; ++index)
        assert(sprite_get_pixel(sprite, index % WIDTH, index / WIDTH) == expected_rgb(pixels + index * 3));
    assert(sprite_get_pixel(sprite, -1, 0) == 0 && sprite_get_pixel(sprite, WIDTH, 0) == 0);
    before = submitted;
    putsprite(7, 11, sprite, &target, NULL);
    assert(submitted == before + 1 && rejected == 0);
    freesprite(sprite);

    flipbitmap(bitmap);
    for(index = 0; index < COUNT; ++index)
    {
        int original = (index / WIDTH) * WIDTH + WIDTH - 1 - index % WIDTH;
        assert(bitmap_pixels(bitmap)[index] == expected_rgb(pixels + original * 3));
    }
    flipbitmap(bitmap);
    bitmap->clipped_x_offset = 5;
    bitmap->clipped_y_offset = 1;
    bitmap->clipped_width = 3;
    bitmap->clipped_height = 2;
    sprite = encode(bitmap);
    assert(sprite->width == 3 && sprite->height == 2 && sprite->offsetx == 5 && sprite->offsety == 1);
    assert(sprite->canvas_width == WIDTH && sprite->canvas_height == HEIGHT);
    for(index = 0; index < 6; ++index)
        assert(sprite_get_pixel(sprite, index % 3, index / 3) ==
               expected_rgb(pixels + ((index / 3 + 1) * WIDTH + index % 3 + 5) * 3));
    freesprite(sprite);
    freebitmap(bitmap);

    /* Interlaced and one-pixel RGB inputs use exact four-byte runtime rows. */
    snprintf(path, sizeof(path), "%s/rgb-adam7.png", directory);
    write_png(path, 3, 5, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_ADAM7, pixels, NULL, 0, 0);
    bitmap = loadspritebitmap(path, NULL, PIXEL_8);
    assert(bitmap && bitmap->width == 3 && bitmap->height == 5 && !bitmap->palette);
    for(index = 0; index < 15; ++index) assert(bitmap_pixels(bitmap)[index] == expected_rgb(pixels + index * 3));
    freebitmap(bitmap);
    snprintf(path, sizeof(path), "%s/rgb-one.PNG", directory);
    write_png(path, 1, 1, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE, pixels, NULL, 0, 0);
    bitmap = loadspritebitmap(path, NULL, PIXEL_x8);
    assert(bitmap && bitmap->width == 1 && bitmap->height == 1);
    sprite = encode(bitmap);
    assert(sprite->width == 1 && sprite->height == 1 && sprite_get_pixel(sprite, 0, 0) == 0);
    freesprite(sprite);
    freebitmap(bitmap);
}

static void test_partial_alpha(const char *directory)
{
    enum { WIDTH = 7, HEIGHT = 5, COUNT = WIDTH * HEIGHT };
    unsigned char pixels[COUNT * 4];
    char path[1024];
    int index, interlace, left, right, top, bottom;
    s_bitmap *bitmap;
    s_sprite *sprite;
    for(index = 0; index < COUNT; ++index)
    {
        pixels[index * 4] = (unsigned char)(31 + index);
        pixels[index * 4 + 1] = (unsigned char)(73 + index * 3);
        pixels[index * 4 + 2] = (unsigned char)(199 - index * 2);
        pixels[index * 4 + 3] = 0;
    }
    pixels[(WIDTH + 1) * 4 + 3] = 1;   /* Barely visible edge must remain. */
    memset(pixels + (WIDTH + 2) * 4, 0, 3);
    pixels[(WIDTH + 2) * 4 + 3] = 255; /* Opaque black must remain. */
    pixels[(WIDTH + 3) * 4 + 3] = 127;
    pixels[(3 * WIDTH + 1) * 4 + 3] = 255;
    pixels[(3 * WIDTH + 3) * 4 + 3] = 254;

    for(interlace = PNG_INTERLACE_NONE; interlace <= PNG_INTERLACE_ADAM7; ++interlace)
    {
        snprintf(path, sizeof(path), "%s/rgba-partial-%d.png", directory, interlace);
        write_png(path, WIDTH, HEIGHT, 8, PNG_COLOR_TYPE_RGBA, interlace, pixels, NULL, 0, 0);
        bitmap = loadspritebitmap(path, NULL, PIXEL_x8);
        assert(bitmap && bitmap->pixelformat == PIXEL_32 && !bitmap->palette && !open_handles);
        assert(bitmap->source_alpha == SPRITE_ALPHA_PARTIAL);
        for(index = 0; index < COUNT; ++index)
            assert(bitmap_pixels(bitmap)[index] == expected_rgba(pixels + index * 4));
        clipbitmap(bitmap, &left, &right, &top, &bottom);
        assert(left == 1 && right == 3 && top == 1 && bottom == 1);
        assert(bitmap->width == WIDTH && bitmap->height == HEIGHT);
        assert(bitmap->clipped_width == 3 && bitmap->clipped_height == 3);
        sprite = encode(bitmap);
        assert(sprite->source_alpha == SPRITE_ALPHA_PARTIAL);
        assert(sprite->centerx == 19 && sprite->centery == 23);
        assert(sprite->canvas_width == WIDTH && sprite->canvas_height == HEIGHT);
        assert(sprite->offsetx == 1 && sprite->offsety == 1 && sprite->width == 3 && sprite->height == 3);
        for(index = 0; index < 9; ++index)
        {
            const unsigned char *original = pixels + ((index / 3 + 1) * WIDTH + index % 3 + 1) * 4;
            assert(((const uint32_t *)sprite->data)[index] == expected_rgba(original));
            assert(sprite_get_pixel(sprite, index % 3, index / 3) == expected_rgb(original));
        }
        /* The loader subtracts this crop from the authored origin. Native
         * opacity survives re-encoding without altering that coordinate rule. */
        assert(encodesprite(-left, -top, bitmap, sprite) == fakey_encodesprite(bitmap));
        assert(sprite->centerx + sprite->offsetx == 0 && sprite->centery + sprite->offsety == 0);
        assert(sprite_get_pixel(sprite, 1, 0) == 0);
        assert(sprite_get_pixel(sprite, 1, 1) == expected_rgb(pixels + (2 * WIDTH + 2) * 4));
        freesprite(sprite);

        flipbitmap(bitmap);
        for(index = 0; index < COUNT; ++index)
        {
            int original = (index / WIDTH) * WIDTH + WIDTH - 1 - index % WIDTH;
            assert(bitmap_pixels(bitmap)[index] == expected_rgba(pixels + original * 4));
        }
        clipbitmap(bitmap, &left, &right, &top, &bottom);
        assert(left == 3 && right == 1 && top == 1 && bottom == 1);
        assert(bitmap->source_alpha == SPRITE_ALPHA_PARTIAL);
        freebitmap(bitmap);
    }
}

static void test_binary_alpha(const char *directory)
{
    unsigned char pixels[5 * 3 * 3];
    unsigned char keyed_black[3 * 3] = {0, 0, 0, 255, 64, 32, 0, 0, 0};
    char path[1024];
    int index, left, right, top, bottom;
    s_bitmap *bitmap;
    s_sprite *sprite;
    for(index = 0; index < 15; ++index)
    {
        pixels[index * 3] = 17;
        pixels[index * 3 + 1] = 34;
        pixels[index * 3 + 2] = 51;
    }
    memset(pixels + 6 * 3, 0, 3); /* Visible black beside the keyed color. */
    pixels[7 * 3 + 2] = 50;       /* One-channel near match stays opaque. */
    memset(pixels + 8 * 3, 255, 3);
    snprintf(path, sizeof(path), "%s/rgb-trns.png", directory);
    write_png(path, 5, 3, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE, pixels, NULL, 0, 2);
    bitmap = loadspritebitmap(path, NULL, PIXEL_8);
    assert(bitmap && bitmap->source_alpha == SPRITE_ALPHA_BINARY && !open_handles);
    for(index = 0; index < 15; ++index)
    {
        uint32_t opacity = index >= 6 && index <= 8 ? 0xFF000000u : 0;
        assert(bitmap_pixels(bitmap)[index] == (expected_rgb(pixels + index * 3) | opacity));
    }
    clipbitmap(bitmap, &left, &right, &top, &bottom);
    assert(left == 1 && right == 1 && top == 1 && bottom == 1);
    sprite = encode(bitmap);
    assert(sprite->width == 3 && sprite->height == 1 && sprite->source_alpha == SPRITE_ALPHA_BINARY);
    assert(sprite->canvas_width == 5 && sprite->canvas_height == 3);
    for(index = 0; index < 3; ++index)
    {
        assert(((const uint32_t *)sprite->data)[index] >> 24 == 255);
        assert(sprite_get_pixel(sprite, index, 0) == expected_rgb(pixels + (index + 6) * 3));
    }
    freesprite(sprite);
    freebitmap(bitmap);

    snprintf(path, sizeof(path), "%s/rgb-trns-black.png", directory);
    write_png(path, 3, 1, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE, keyed_black, NULL, 0, 1);
    bitmap = loadspritebitmap(path, NULL, PIXEL_8);
    assert(bitmap && bitmap->source_alpha == SPRITE_ALPHA_BINARY);
    clipbitmap(bitmap, &left, &right, &top, &bottom);
    assert(left == 1 && right == 1 && top == 0 && bottom == 0);
    assert(bitmap->clipped_width == 1 && bitmap->clipped_height == 1);
    freebitmap(bitmap);

    /* An unused transparency key does not force blending or make RGB black
     * disappear. Classification uses decoded pixels rather than chunk type. */
    snprintf(path, sizeof(path), "%s/rgb-trns-unused.png", directory);
    write_png(path, 3, 1, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE, keyed_black, NULL, 0, 2);
    bitmap = loadspritebitmap(path, NULL, PIXEL_8);
    assert(bitmap && bitmap->source_alpha == SPRITE_ALPHA_OPAQUE);
    clipbitmap(bitmap, &left, &right, &top, &bottom);
    assert(left == 0 && right == 0 && top == 0 && bottom == 0);
    assert(bitmap_pixels(bitmap)[0] == 0xFF000000u);
    freebitmap(bitmap);
}

static void test_alpha_endpoints(const char *directory)
{
    unsigned char pixels[3 * 5 * 4];
    char path[1024];
    int index, left, right, top, bottom;
    s_bitmap *bitmap;
    s_sprite *sprite;
    for(index = 0; index < 15; ++index)
    {
        pixels[index * 4] = (unsigned char)(index * 17);
        pixels[index * 4 + 1] = 64;
        pixels[index * 4 + 2] = 128;
        pixels[index * 4 + 3] = 0;
    }
    snprintf(path, sizeof(path), "%s/rgba-empty.png", directory);
    write_png(path, 3, 5, 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_ADAM7, pixels, NULL, 0, 0);
    bitmap = loadspritebitmap(path, NULL, PIXEL_8);
    assert(bitmap && bitmap->source_alpha == SPRITE_ALPHA_BINARY);
    left = right = top = bottom = -1;
    clipbitmap(bitmap, &left, &right, &top, &bottom);
    assert(left == 0 && right == 0 && top == 0 && bottom == 0);
    assert(bitmap->clipped_width == 0 && bitmap->clipped_height == 0);
    assert(bitmap->width == 3 && bitmap->height == 5);
    assert(fakey_encodesprite(bitmap) == sizeof(s_sprite));
    sprite = encode(bitmap);
    assert(sprite->width == 0 && sprite->height == 0 && sprite->source_alpha == SPRITE_ALPHA_BINARY);
    assert(sprite->canvas_width == 3 && sprite->canvas_height == 5);
    assert(sprite->centerx == 0 && sprite->centery == 0 && sprite->offsetx == 0 && sprite->offsety == 0);
    assert(sprite_get_pixel(sprite, 0, 0) == 0);
    freesprite(sprite);
    freebitmap(bitmap);

    memset(pixels, 0, 3);
    pixels[3] = 255;
    snprintf(path, sizeof(path), "%s/rgba-opaque-black.png", directory);
    write_png(path, 1, 1, 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE, pixels, NULL, 0, 0);
    bitmap = loadspritebitmap(path, NULL, PIXEL_8);
    assert(bitmap && bitmap->source_alpha == SPRITE_ALPHA_OPAQUE);
    assert(bitmap_pixels(bitmap)[0] == 0xFF000000u);
    clipbitmap(bitmap, &left, &right, &top, &bottom);
    sprite = encode(bitmap);
    assert(sprite->width == 1 && sprite->height == 1 && sprite->source_alpha == SPRITE_ALPHA_OPAQUE);
    assert(sprite_get_pixel(sprite, 0, 0) == 0);
    freesprite(sprite);
    freebitmap(bitmap);
}

static void test_indexed(const char *directory)
{
    unsigned char indices[15] = {0, 0, 0, 0, 0, 0, 1, 128, 255, 0, 0, 0, 0, 0, 0};
    png_color colors[256];
    char path[1024];
    s_bitmap *bitmap, *legacy;
    s_sprite *sprite;
    unsigned index;
    int left, right, top, bottom;
    for(index = 0; index < 256; ++index)
    {
        colors[index].red = (unsigned char)index;
        colors[index].green = (unsigned char)(index * 3);
        colors[index].blue = (unsigned char)(index * 7);
    }
    snprintf(path, sizeof(path), "%s/indexed.png", directory);
    write_png(path, 5, 3, 8, PNG_COLOR_TYPE_PALETTE, PNG_INTERLACE_NONE, indices, colors, 256, 0);
    bitmap = loadspritebitmap(path, NULL, PIXEL_x8);
    legacy = loadbitmap(path, NULL, PIXEL_x8);
    assert(bitmap && legacy && bitmap->pixelformat == PIXEL_x8 && !open_handles);
    assert(bitmap->source_alpha == SPRITE_ALPHA_OPAQUE && legacy->source_alpha == SPRITE_ALPHA_OPAQUE);
    assert(!memcmp(bitmap->data, indices, sizeof(indices)));
    assert(!memcmp(bitmap->data, legacy->data, sizeof(indices)));
    assert(!memcmp(bitmap->palette, legacy->palette, PAL_BYTES));
    clipbitmap(bitmap, &left, &right, &top, &bottom);
    assert(left == 1 && right == 1 && top == 1 && bottom == 1);
    sprite = encode(bitmap);
    assert(sprite->width == 3 && sprite->height == 1 && sprite->palette);
    assert(sprite->source_alpha == SPRITE_ALPHA_OPAQUE);
    assert(sprite_get_pixel(sprite, 0, 0) == 1);
    assert(sprite_get_pixel(sprite, 1, 0) == 128);
    assert(sprite_get_pixel(sprite, 2, 0) == 255);
    assert(!memcmp(sprite->palette, legacy->palette, PAL_BYTES));
    freesprite(sprite);
    freebitmap(bitmap);
    freebitmap(legacy);
    bitmap = loadspritebitmap(path, NULL, PIXEL_8);
    assert(bitmap && bitmap->pixelformat == PIXEL_8 && !bitmap->palette);
    freebitmap(bitmap);

    /* Indexed tRNS must not redefine the engine's legacy index-zero rule:
     * this file marks zero opaque, index 1 transparent and 128 partial. */
    snprintf(path, sizeof(path), "%s/indexed-trns.png", directory);
    write_png(path, 5, 3, 8, PNG_COLOR_TYPE_PALETTE, PNG_INTERLACE_NONE, indices, colors, 256, 1);
    bitmap = loadspritebitmap(path, NULL, PIXEL_x8);
    assert(bitmap && bitmap->source_alpha == SPRITE_ALPHA_OPAQUE);
    clipbitmap(bitmap, &left, &right, &top, &bottom);
    assert(left == 1 && right == 1 && top == 1 && bottom == 1);
    sprite = encode(bitmap);
    assert(sprite->width == 3 && sprite->height == 1 && sprite->source_alpha == SPRITE_ALPHA_OPAQUE);
    assert(sprite_get_pixel(sprite, 0, 0) == 1 && sprite_get_pixel(sprite, 1, 0) == 128);
    freesprite(sprite);
    freebitmap(bitmap);

    snprintf(path, sizeof(path), "%s/gray.png", directory);
    write_png(path, 5, 3, 8, PNG_COLOR_TYPE_GRAY, PNG_INTERLACE_NONE, indices, NULL, 0, 0);
    bitmap = loadspritebitmap(path, NULL, PIXEL_8);
    assert(bitmap && !memcmp(bitmap->data, indices, sizeof(indices)));
    assert(bitmap->source_alpha == SPRITE_ALPHA_OPAQUE);
    memset(bitmap->data, 0, sizeof(indices));
    clipbitmap(bitmap, NULL, NULL, NULL, NULL);
    sprite = encode(bitmap);
    assert(sprite->width == 0 && sprite->height == 0);
    assert(sprite->source_alpha == SPRITE_ALPHA_OPAQUE);
    freesprite(sprite);
    freebitmap(bitmap);
}

static void test_rejections(const char *directory)
{
    unsigned char pixels[3 * 2 * 8] = {0};
    char path[1024], broken[1024];
    s_screen *screen = NULL;
    s_bitmap invalid = {0};
    s_bitmap *bitmap;
    int mode;
    snprintf(path, sizeof(path), "%s/rgb-rejection.png", directory);
    write_png(path, 3, 2, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE, pixels, NULL, 0, 0);
    assert(!loadbitmap(path, NULL, PIXEL_8));
    assert(!loadbitmap(path, NULL, PIXEL_x8));
    assert(!loadscreen(path, NULL, NULL, PIXEL_x8, &screen) && !screen && !open_handles);
    for(mode = 0; mode < 3; ++mode)
    {
        snprintf(broken, sizeof(broken), "%s/rgb-broken-%d.png", directory, mode);
        damage_file(path, broken, mode);
        assert(!loadspritebitmap(broken, NULL, PIXEL_x8) && !open_handles);
    }
    snprintf(path, sizeof(path), "%s/rgba.png", directory);
    write_png(path, 3, 2, 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE, pixels, NULL, 0, 0);
    assert(!loadbitmap(path, NULL, PIXEL_8));
    assert(!loadbitmap(path, NULL, PIXEL_x8));
    assert(!loadscreen(path, NULL, NULL, PIXEL_x8, &screen) && !screen && !open_handles);
    for(mode = 0; mode < 3; ++mode)
    {
        snprintf(broken, sizeof(broken), "%s/rgba-broken-%d.png", directory, mode);
        damage_file(path, broken, mode);
        assert(!loadspritebitmap(broken, NULL, PIXEL_x8) && !open_handles);
    }
    snprintf(path, sizeof(path), "%s/rgb16.png", directory);
    write_png(path, 3, 2, 16, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE, pixels, NULL, 0, 0);
    assert(!loadspritebitmap(path, NULL, PIXEL_x8) && !open_handles);
    snprintf(path, sizeof(path), "%s/rgba16.png", directory);
    write_png(path, 3, 2, 16, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE, pixels, NULL, 0, 0);
    assert(!loadspritebitmap(path, NULL, PIXEL_x8) && !open_handles);
    assert(!loadspritebitmap(NULL, NULL, PIXEL_x8));
    assert(!loadspritebitmap("", NULL, PIXEL_x8));
    assert(!loadspritebitmap("unsupported.bmp", NULL, PIXEL_x8));
    assert(!loadspritebitmap(path, NULL, PIXEL_32));
    assert(!allocbitmap(-1, 1, PIXEL_32) && !allocbitmap(1, -1, PIXEL_32));
    assert(!allocbitmap(0, 1, PIXEL_32) && !allocbitmap(1, 1, -1));
    invalid.pixelformat = PIXEL_32;
    invalid.width = invalid.height = invalid.clipped_width = invalid.clipped_height = INT_MAX;
    assert(fakey_encodesprite(&invalid) == 0);
    invalid.width = invalid.height = invalid.clipped_width = invalid.clipped_height = 1;
    invalid.clipped_x_offset = INT_MAX;
    assert(fakey_encodesprite(&invalid) == 0);
    invalid.clipped_x_offset = 0;
    invalid.clipped_height = -1;
    assert(fakey_encodesprite(&invalid) == 0);
    bitmap = allocbitmap(1, 1, PIXEL_32);
    assert(bitmap && bitmap->source_alpha == SPRITE_ALPHA_OPAQUE);
    bitmap_pixels(bitmap)[0] = 0; /* The unused high byte does not hide RGB. */
    clipbitmap(bitmap, NULL, NULL, NULL, NULL);
    assert(bitmap->clipped_width == 1 && bitmap->clipped_height == 1);
    bitmap->clipped_height = 0;
    {
        s_sprite *sprite = encode(bitmap);
        assert(sprite->width == 0 && sprite->height == 0 && !sprite->palette);
        assert(sprite->source_alpha == SPRITE_ALPHA_OPAQUE);
        freesprite(sprite);
    }
    freebitmap(bitmap);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    test_rgb(argv[1]);
    test_partial_alpha(argv[1]);
    test_binary_alpha(argv[1]);
    test_alpha_endpoints(argv[1]);
    test_indexed(argv[1]);
    test_rejections(argv[1]);
    assert(!open_handles && sprite_releases > 0);
    puts("RGB sprite asset tests passed: exact RGB/RGBA/indexed pixels, native tRNS and alpha, opaque black, alpha-aware trim, origins, empty sprites, odd widths, interlace, flipping, RGB queries, rejection and cleanup.");
    return 0;
}
