/*
 * Damon V. Caskey - 2026-11-28
 * 2026-11-29 - Cover native PNG transparency, trimming and mixed source formats.
 * Exercise actual sprite/frame/script authoring with deterministic indexed
 * and RGB artwork plus real RGBA, RGB+tRNS and grayscale16 PNG files. GPU stubs isolate resource
 * ownership from rendering, which has its own image comparison suite.
 */
#include <assert.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <png.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "scriptcommon.h"
#include "depthmap.h"
#include "drawmethod_depth.h"
#include "gpu.h"
#include "font.h"

#undef malloc
#undef calloc
#undef realloc

int pixelformat = PIXEL_8;
int pixelbytes[5] = {1, 1, 0, 0, 4};
char packfile[MAX_FILENAME_LEN] = "";
s_sprite_list *sprite_list;
s_sprite_map *sprite_map;
s_level *level;
uint64_t sprites_loaded;
int sprite_map_max_items;
static unsigned bitmap_live, screen_releases;
static unsigned palette_loads;
static int expected_shutdown;
static jmp_buf shutdown_jump;
static char shutdown_message[512];
static s_screen *depth_target;
static unsigned depth_begins, depth_sets, depth_ends;
static double drawing_depth;

void *__wrap_checkAlloc(void *pointer, size_t size, const char *function,
                        const char *file, int line)
{
    (void)size; (void)function; (void)file; (void)line;
    assert(pointer);
    return pointer;
}

void borShutdown(int status, const char *format, ...)
{
    va_list values;
    (void)status;
    va_start(values, format);
    if(expected_shutdown)
    {
        vsnprintf(shutdown_message, sizeof(shutdown_message), format, values);
        va_end(values);
        longjmp(shutdown_jump, 1);
    }
    vfprintf(stderr, format, values);
    va_end(values);
    abort();
}

void gpu_release_sprite(s_sprite *sprite) { (void)sprite; }
void gpu_release_screen(s_screen *screen) { if(screen) ++screen_releases; }
void gpu_mark_cpu_dirty(s_screen *screen) { (void)screen; }
void gpu_sync_cpu(s_screen *screen) { (void)screen; }
int gpu_clear_screen(s_screen *screen) { (void)screen; return 1; }
void gpu_report_rejected_operation(const s_screen *screen, gpu_operation operation)
{ (void)screen; (void)operation; assert(!"unexpected GPU rejection"); }
int gpu_depth_active(const s_screen *screen)
{ return depth_target && (!screen || depth_target == screen); }
int gpu_depth_begin(s_screen *screen, double minimum, double maximum)
{
    assert(!depth_target && isfinite(minimum) && isfinite(maximum) && minimum < maximum);
    depth_target = screen;
    ++depth_begins;
    return 1;
}
void gpu_depth_set_layer(double depth)
{ assert(depth_target && isfinite(depth)); drawing_depth = depth; ++depth_sets; }
void gpu_depth_end(s_screen *screen)
{ assert(depth_target == screen); depth_target = NULL; ++depth_ends; }
void Interpreter_Clear(Interpreter *interpreter)
{ (void)interpreter; assert(!"unexpected interpreter disposal"); }
void Interpreter_Reset(Interpreter *interpreter)
{ (void)interpreter; assert(!"unexpected interpreter reset"); }
HRESULT Interpreter_EvaluateCall(Interpreter *interpreter)
{ (void)interpreter; assert(!"unexpected interpreter evaluation"); return E_FAIL; }
void anigif_close(anigif_info *info) { (void)info; assert(!"unexpected GIF disposal"); }

/* Sanitizer metadata retains the unused action/think pointer tables in
 * openborscript.c. Resolve their callbacks without linking gameplay; invoking
 * any of them would be a fixture failure, never a simulated engine action. */
#define UNUSED_GAME_CALLBACK(name) \
    void name(void) { assert(!"unexpected gameplay callback: " #name); }
UNUSED_GAME_CALLBACK(common_think)
UNUSED_GAME_CALLBACK(player_think)
UNUSED_GAME_CALLBACK(steam_think)
UNUSED_GAME_CALLBACK(steamer_think)
UNUSED_GAME_CALLBACK(text_think)
UNUSED_GAME_CALLBACK(trap_think)
UNUSED_GAME_CALLBACK(bomb_explode)
UNUSED_GAME_CALLBACK(common_animation_normal)
UNUSED_GAME_CALLBACK(common_attack_proc)
UNUSED_GAME_CALLBACK(common_block)
UNUSED_GAME_CALLBACK(common_drop)
UNUSED_GAME_CALLBACK(common_fall)
UNUSED_GAME_CALLBACK(common_get)
UNUSED_GAME_CALLBACK(common_grab)
UNUSED_GAME_CALLBACK(common_grabattack)
UNUSED_GAME_CALLBACK(common_grabbed)
UNUSED_GAME_CALLBACK(common_jump)
UNUSED_GAME_CALLBACK(common_land)
UNUSED_GAME_CALLBACK(common_lie)
UNUSED_GAME_CALLBACK(common_pain)
UNUSED_GAME_CALLBACK(common_prejump)
UNUSED_GAME_CALLBACK(common_rise)
UNUSED_GAME_CALLBACK(common_spawn)
UNUSED_GAME_CALLBACK(common_turn)
UNUSED_GAME_CALLBACK(normal_prepare)
UNUSED_GAME_CALLBACK(npc_recall)
UNUSED_GAME_CALLBACK(player_blink)
UNUSED_GAME_CALLBACK(suicide)
#undef UNUSED_GAME_CALLBACK

int openpackfile(const char *filename, const char *archive)
{ (void)archive; return open(filename, O_RDONLY); }
int readpackfile(int handle, void *buffer, int length)
{ return (int)read(handle, buffer, (size_t)length); }
int seekpackfile(int handle, int offset, int whence)
{ return (int)lseek(handle, offset, whence); }
int closepackfile(int handle) { return close(handle); }

unsigned colour32(unsigned char red, unsigned char green, unsigned char blue)
{
#if REVERSE_COLOR
    return ((unsigned)red << 16) | ((unsigned)green << 8) | blue;
#else
    return ((unsigned)blue << 16) | ((unsigned)green << 8) | red;
#endif
}

s_bitmap *__real_allocbitmap(int width, int height, int format);
s_bitmap *__real_loadbitmap(char *filename, char *archive, int format);
s_bitmap *__real_loadspritebitmap(char *filename, char *archive, int indexed_format);
int __real_loadscreen(char *filename, char *archive, unsigned char *palette,
                       int format, s_screen **screen);
int __real_loadimagepalette(char *filename, char *archive, unsigned char *palette);

/*
 * Damon V. Caskey
 * 2026-11-29
 * Count actual decoder allocations as well as deterministic authoring fixtures.
 * Paths name real PNG files; short fixture tokens keep earlier failure cases
 * independent of a particular decoder. Link wrapping preserves production
 * loader calls and makes their failure cleanup part of the ownership checks.
 */
s_bitmap *__wrap_allocbitmap(int width, int height, int format)
{
    s_bitmap *bitmap = __real_allocbitmap(width, height, format);
    if(bitmap) ++bitmap_live;
    return bitmap;
}

/* Artwork has transparent borders; alpha intentionally has different borders. */
s_bitmap *__wrap_loadbitmap(char *filename, char *archive, int format)
{
    s_bitmap *bitmap;
    int x, y, width = strcmp(filename, "wrong-alpha") == 0 ? 5 : 6;
    (void)archive;
    if(strchr(filename, '/')) return __real_loadbitmap(filename, archive, format);
    if(strcmp(filename, "missing") == 0 || strncmp(filename, "rgb", 3) == 0)
    {
        return NULL;
    }
    bitmap = allocbitmap(width, 4, format);
    assert(bitmap);
    memset(bitmap->data, 0, (size_t)width * 4);
    if(strcmp(filename, "art") == 0)
    {
        for(y = 1; y <= 2; ++y)
            for(x = 1; x <= 3; ++x) bitmap->data[y * width + x] = 1;
    }
    else
    {
        memset(bitmap->data, strcmp(filename, "alpha-b") == 0 ? 128 : 255,
               (size_t)width * 4);
        bitmap->data[width + 2] = 0;
    }
    return bitmap;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Keep indexed-only asset loading separate from ordinary sprite loading.
 * Black borders are opaque RGB pixels and must survive the sprite crop. The
 * PNG decoder has its own real-file tests; these fixtures isolate authoring.
 */
static unsigned rgb_fixture_color(unsigned x, unsigned y)
{
    if(x == 0 || x == 5 || y == 0 || y == 3) { return 0; }
    return colour32((unsigned char)(0x81 + x * 7), (unsigned char)(0x40 + y * 13),
                    (unsigned char)(0xc0 + x + y));
}

s_bitmap *__wrap_loadspritebitmap(char *filename, char *archive, int indexed_format)
{
    s_bitmap *bitmap;
    unsigned x, y;
    assert(pixel_format_indexed(indexed_format));
    if(strchr(filename, '/')) return __real_loadspritebitmap(filename, archive, indexed_format);
    if(strncmp(filename, "rgb", 3) != 0)
    {
        return __wrap_loadbitmap(filename, archive, indexed_format);
    }
    bitmap = allocbitmap(6, 4, PIXEL_32);
    assert(bitmap && !bitmap->palette);
    for(y = 0; y < 4; ++y)
        for(x = 0; x < 6; ++x)
            ((unsigned *)bitmap->data)[y * 6 + x] = rgb_fixture_color(x, y);
    return bitmap;
}

int __wrap_loadscreen(char *filename, char *archive, unsigned char *palette,
                int format, s_screen **screen)
{
    if(strchr(filename, '/')) return __real_loadscreen(filename, archive, palette, format, screen);
    (void)filename; (void)archive; (void)palette; (void)format; (void)screen;
    assert(!"sprite layer unexpectedly used the screen loader");
    return 0;
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Count automatic model palette reads independently from sprite decoding.
 * RGB frames must never request a palette; failures must not publish one.
 */
int __wrap_loadimagepalette(char *filename, char *archive, unsigned char *palette)
{
    unsigned index;
    (void)archive;
    ++palette_loads;
    if(strchr(filename, '/')) return __real_loadimagepalette(filename, archive, palette);
    if(strncmp(filename, "rgb", 3) == 0 || strcmp(filename, "bad-palette") == 0)
    {
        return 0;
    }
    for(index = 0; index < 256; ++index)
        ((unsigned *)palette)[index] = colour32((unsigned char)index,
                                                (unsigned char)(255 - index), 37);
    return 1;
}

void __real_freebitmap(s_bitmap *bitmap);
void __wrap_freebitmap(s_bitmap *bitmap)
{
    if(bitmap) { assert(bitmap_live); --bitmap_live; }
    __real_freebitmap(bitmap);
}

/* The runner extracts these complete function bodies from production source. */
#include "depth_authoring_loader.inc"

static void write_depth(const char *path, unsigned width, unsigned height, unsigned seed)
{
    FILE *file = fopen(path, "wb");
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png_create_info_struct(png);
    unsigned char *pixels = malloc((size_t)width * height * 2);
    png_bytep *rows = malloc((size_t)height * sizeof(*rows));
    unsigned i;
    assert(file && png && info && pixels && rows && !setjmp(png_jmpbuf(png)));
    for(i = 0; i < width * height; ++i)
    {
        unsigned value = i == 0 ? 0 : i == 1 ? 65535 : (32768 + seed + i) & 65535;
        pixels[i * 2] = (unsigned char)(value >> 8);
        pixels[i * 2 + 1] = (unsigned char)value;
    }
    for(i = 0; i < height; ++i) rows[i] = pixels + (size_t)i * width * 2;
    png_init_io(png, file);
    png_set_IHDR(png, info, width, height, 16, PNG_COLOR_TYPE_GRAY,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);
    png_write_image(png, rows);
    png_write_end(png, info);
    png_destroy_write_struct(&png, &info);
    fclose(file);
    free(rows);
    free(pixels);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * These files cross the actual PNG decoder and authoring boundary. Transparent
 * borders contain visible RGB noise, while the retained rectangle includes
 * opaque black, alpha one, fractional opacity and an interior transparent
 * texel. The companion mask deliberately covers the complete original canvas.
 */
static const unsigned char native_colors[6][3] = {
    {0, 0, 0}, {25, 125, 225}, {255, 255, 255},
    {255, 0, 255}, {12, 34, 56}, {17, 221, 39}
};
static const unsigned char native_alpha[6] = {255, 128, 1, 0, 254, 127};

static void write_native_sprite(const char *path, unsigned mode)
{
    FILE *file = fopen(path, "wb");
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png_create_info_struct(png);
    unsigned char pixels[6 * 4 * 4];
    png_bytep rows[4];
    png_color_16 transparent = {0};
    unsigned x, y, channels = mode == 3 ? 1 : mode == 1 ? 3 : 4;
    int color = mode == 3 ? PNG_COLOR_TYPE_GRAY : mode == 1 ? PNG_COLOR_TYPE_RGB : PNG_COLOR_TYPE_RGBA;
    assert(file && png && info && !setjmp(png_jmpbuf(png)));
    for(y = 0; y < 4; ++y)
    {
        rows[y] = pixels + y * 6 * channels;
        for(x = 0; x < 6; ++x)
        {
            unsigned char *pixel = rows[y] + x * channels;
            int inside = x >= 1 && x <= 3 && y >= 1 && y <= 2;
            unsigned index = inside ? (y - 1) * 3 + x - 1 : 0;
            if(mode == 3) { pixel[0] = x == 2 && y == 1 ? 0 : 255; continue; }
            pixel[0] = 255; pixel[1] = 0; pixel[2] = 255;
            if(inside && native_alpha[index]) memcpy(pixel, native_colors[index], 3);
            if(channels == 4) pixel[3] = inside && mode != 2 ? native_alpha[index] : 0;
        }
    }
    png_init_io(png, file);
    png_set_IHDR(png, info, 6, 4, 8, color, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    if(mode == 1)
    {
        transparent.red = transparent.blue = 255;
        png_set_tRNS(png, info, NULL, 0, &transparent);
    }
    png_write_info(png, info);
    png_write_image(png, rows);
    png_write_end(png, info);
    png_destroy_write_struct(&png, &info);
    fclose(file);
}

static void check_native_sprite(const s_sprite *sprite, e_sprite_alpha alpha)
{
    assert(sprite && sprite->pixelformat == PIXEL_32 && sprite->source_alpha == alpha);
    assert(sprite->width == 3 && sprite->height == 2 && !sprite->palette);
    assert(sprite->srcwidth == 3 && sprite->srcheight == 2);
    assert(sprite->offsetx == 1 && sprite->offsety == 1);
    assert(sprite->canvas_width == 6 && sprite->canvas_height == 4);
    assert(sprite_get_pixel((s_sprite *)sprite, 0, 0) == 0);
    assert(sprite_get_pixel((s_sprite *)sprite, 1, 0) == colour32(25, 125, 225));
    assert(sprite_get_pixel((s_sprite *)sprite, 2, 0) == colour32(255, 255, 255));
    assert(((const uint32_t *)sprite->data)[0] >> 24 == 255);
    assert(((const uint32_t *)sprite->data)[2] >> 24 == (alpha == SPRITE_ALPHA_PARTIAL ? 1u : 255u));
    if(sprite->mask)
    {
        assert(sprite->mask_owned && pixel_format_indexed(sprite->mask->pixelformat));
        assert(sprite->mask->width == 3 && sprite->mask->height == 2);
        assert(sprite_get_pixel(sprite->mask, 0, 0) == 255);
        assert(sprite_get_pixel(sprite->mask, 1, 0) == 0);
    }
    if(sprite->depth) assert(depthmap_matches_dimensions(sprite->depth, 6, 4));
}

static void check_companions(const s_sprite *sprite)
{
    assert(sprite && sprite->width == 3 && sprite->height == 2);
    assert(sprite->offsetx == 1 && sprite->offsety == 1);
    assert(sprite->canvas_width == 6 && sprite->canvas_height == 4);
    assert(sprite->mask_owned && sprite->mask && sprite->mask->width == 3 &&
           sprite->mask->height == 2);
    assert((unsigned char)sprite_get_pixel(sprite->mask, 0, 0) == 255);
    assert((unsigned char)sprite_get_pixel(sprite->mask, 1, 0) == 0);
    assert(depthmap_matches_dimensions(sprite->depth, 6, 4));
    assert(sprite->depth->adjust0 == -32768.0f && sprite->depth->adjust65535 == 32767.0f);
}

static void test_assets_and_cache(const char *depth_a, const char *depth_b, const char *odd)
{
    char error[512];
    s_sprite *sprite = loadsprite_with_companions("art", "alpha", depth_a, PIXEL_8,
                                                  error, sizeof(error));
    int first, same, offset, other_alpha, other_depth;
    uint64_t count;
    check_companions(sprite);
    freesprite(sprite);
    assert(!bitmap_live);
    assert(!loadsprite_with_companions("art", "missing", depth_a, PIXEL_8, error, sizeof(error)));
    assert(!loadsprite_with_companions("art", "wrong-alpha", depth_a, PIXEL_8, error, sizeof(error)));
    assert(!loadsprite_with_companions("art", "alpha", odd, PIXEL_8, error, sizeof(error)));
    assert(!loadsprite_with_companions("art", "alpha", "missing", PIXEL_8, error, sizeof(error)));
    assert(!bitmap_live);

    first = loadsprite_cached("art", 0, 0, PIXEL_8, "alpha", depth_a, error, sizeof(error));
    same = loadsprite_cached("art", 0, 0, PIXEL_8, "alpha", depth_a, error, sizeof(error));
    offset = loadsprite_cached("art", 10, 5, PIXEL_8, "alpha", depth_a, error, sizeof(error));
    other_alpha = loadsprite_cached("art", 0, 0, PIXEL_8, "alpha-b", depth_a, error, sizeof(error));
    other_depth = loadsprite_cached("art", 0, 0, PIXEL_8, "alpha", depth_b, error, sizeof(error));
    assert(first >= 0 && same == first && offset != first);
    assert(sprite_map[first].node == sprite_map[offset].node);
    assert(sprite_map[first].node != sprite_map[other_alpha].node);
    assert(sprite_map[first].node != sprite_map[other_depth].node);
    check_companions(sprite_map[first].node->sprite);
    assert((unsigned char)sprite_get_pixel(sprite_map[other_alpha].node->sprite->mask, 0, 0) == 128);
    count = sprites_loaded;
    assert(loadsprite_cached("art", 0, 0, PIXEL_8, "alpha", "missing", error, sizeof(error)) < 0);
    assert(sprites_loaded == count);
    check_companions(sprite_map[first].node->sprite);
    cachesprite(first, 0);
    assert(!sprite_map[first].node->sprite && !sprite_map[offset].node->sprite);
    assert(loadsprite_node(sprite_map[first].node));
    check_companions(sprite_map[first].node->sprite);
    assert(strcmp(sprite_map[first].node->depth_filename, depth_a) == 0);
    assert(loadsprite_cached("art", 0, 0, PIXEL_8, "alpha", depth_a, error, sizeof(error)) == first);
    assert(!bitmap_live);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Verify complete RGB canvases and independent companions through the public
 * cache/reload path. Request format remains the indexed fallback in the cache;
 * reloading must recover the decoded RGB format without changing map origins.
 */
static void check_rgb_sprite(const s_sprite *sprite)
{
    unsigned x, y;
    assert(sprite && sprite->pixelformat == PIXEL_32 && !sprite->palette);
    assert(sprite->width == 6 && sprite->height == 4 &&
           sprite->srcwidth == 6 && sprite->srcheight == 4);
    assert(sprite->offsetx == 0 && sprite->offsety == 0);
    assert(sprite->canvas_width == 6 && sprite->canvas_height == 4);
    for(y = 0; y < 4; ++y)
        for(x = 0; x < 6; ++x)
            assert(sprite_get_pixel((s_sprite *)sprite, (int)x, (int)y) == rgb_fixture_color(x, y));
}

static void check_rgb_companions(const s_sprite *sprite)
{
    check_rgb_sprite(sprite);
    assert(sprite->mask_owned && sprite->mask &&
           pixel_format_indexed(sprite->mask->pixelformat));
    assert(sprite->mask->width == 6 && sprite->mask->height == 4);
    assert(sprite_get_pixel(sprite->mask, 0, 0) == 255);
    assert(sprite_get_pixel(sprite->mask, 2, 1) == 0);
    assert(depthmap_matches_dimensions(sprite->depth, 6, 4));
}

static void test_rgb_assets_and_cache(const char *depth, const char *odd)
{
    char error[512];
    s_sprite *sprite = loadsprite_with_companions("rgb", "alpha", depth, PIXEL_8,
                                                  error, sizeof(error));
    int first, same, offset, indexed, width = -1, height = -1;
    int saved_format = pixelformat;
    uint64_t count;
    check_rgb_companions(sprite);
    freesprite(sprite);
    assert(!loadsprite_with_companions("rgb", "rgb", depth, PIXEL_8, error, sizeof(error)));
    assert(!loadsprite_with_companions("rgb", "wrong-alpha", depth, PIXEL_8, error, sizeof(error)));
    assert(!loadsprite_with_companions("rgb", "alpha", odd, PIXEL_8, error, sizeof(error)));
    assert(!bitmap_live);

    first = loadsprite_cached("rgb", 0, 0, PIXEL_8, "alpha", depth, error, sizeof(error));
    same = loadsprite_cached("rgb", 0, 0, PIXEL_8, "alpha", depth, error, sizeof(error));
    offset = loadsprite_cached("rgb", 11, 7, PIXEL_8, "alpha", depth, error, sizeof(error));
    indexed = loadsprite_cached("art", 0, 0, PIXEL_8, "alpha", depth, error, sizeof(error));
    assert(first >= 0 && first == same && first != offset && first != indexed);
    assert(sprite_map[first].node == sprite_map[offset].node);
    assert(sprite_map[first].node != sprite_map[indexed].node);
    assert(sprite_map[offset].centerx == 11 && sprite_map[offset].centery == 7);
    check_companions(sprite_map[indexed].node->sprite);
    check_rgb_companions(sprite_map[first].node->sprite);
    count = sprites_loaded;
    assert(loadsprite_cached("rgb", 0, 0, PIXEL_8, "rgb", depth, error, sizeof(error)) < 0);
    assert(sprites_loaded == count);
    cachesprite(first, 0);
    assert(!sprite_map[first].node->sprite && !sprite_map[offset].node->sprite);
    assert(loadsprite_node(sprite_map[first].node));
    check_rgb_companions(sprite_map[first].node->sprite);
    assert(loadsprite_cached("rgb", 11, 7, PIXEL_8, "alpha", depth, error, sizeof(error)) == offset);

    /* Layers/icons use the ordinary non-cache loader and report source size. */
    pixelformat = PIXEL_x8;
    sprite = loadsprite2("rgb", &width, &height);
    check_rgb_sprite(sprite);
    assert(width == 6 && height == 4);
    freesprite(sprite);
    sprite = loadsprite2("art", &width, &height);
    assert(sprite && pixel_format_indexed(sprite->pixelformat));
    assert(width == 6 && height == 4 && sprite->width == 3 && sprite->height == 2);
    freesprite(sprite);
    pixelformat = saved_format;
    assert(!bitmap_live);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Layer loading owns one complete sprite/companion set. Invalid masks must
 * leave the pending authoring path and empty layer intact for failure cleanup.
 */
static void expect_layer_mask_failure(char *mask)
{
    expected_shutdown = 1;
    if(setjmp(shutdown_jump) == 0)
    {
        load_layer("rgb", mask, 1);
        assert(!"invalid layer mask accepted");
    }
    expected_shutdown = 0;
    assert(strstr(shutdown_message, "Alpha mask"));
    assert(!level->layers[1].gfx.handle && !bitmap_live);
}

static void test_sprite_layers(void)
{
    s_level scene = {0};
    s_layer layers[3] = {{0}};
    int saved_format = pixelformat;
    char mask[32] = "alpha";
    scene.layers = layers;
    level = &scene;
    pixelformat = PIXEL_x8;
    load_layer("rgb", mask, 0);
    check_rgb_sprite(layers[0].gfx.sprite);
    assert(!mask[0] && layers[0].size.x == 6 && layers[0].size.y == 4);
    assert(layers[0].gfx.sprite->mask_owned && layers[0].gfx.sprite->mask);
    assert(layers[0].gfx.sprite->mask->width == 6 &&
           layers[0].gfx.sprite->mask->height == 4);

    strcpy(mask, "rgb");
    expect_layer_mask_failure(mask);
    assert(strcmp(mask, "rgb") == 0);
    strcpy(mask, "wrong-alpha");
    expect_layer_mask_failure(mask);
    assert(strcmp(mask, "wrong-alpha") == 0);

    strcpy(mask, "alpha");
    load_layer("art", mask, 1);
    assert(!mask[0] && layers[1].size.x == 6 && layers[1].size.y == 4);
    assert(layers[1].gfx.sprite->width == 3 && layers[1].gfx.sprite->height == 2);
    assert(layers[1].gfx.sprite->mask_owned && layers[1].gfx.sprite->mask);
    assert(layers[1].gfx.sprite->mask->width == 3 &&
           layers[1].gfx.sprite->mask->height == 2);
    assert(sprite_get_pixel(layers[1].gfx.sprite->mask, 1, 0) == 0);

    layers[2].drawmethod.config = DRAWMETHOD_CONFIG_BACKGROUND_TRANSPARENCY;
    load_layer("rgb", mask, 2);
    check_rgb_sprite(layers[2].gfx.sprite);
    assert(!layers[2].gfx.sprite->mask);
    freesprite(layers[0].gfx.sprite);
    freesprite(layers[1].gfx.sprite);
    freesprite(layers[2].gfx.sprite);
    level = NULL;
    pixelformat = saved_format;
    assert(!bitmap_live);
}

static int frame_line(const char *text, int *pending, int *index, char *error)
{
    char input[1024], tokens[1024];
    ArgList arguments;
    strcpy(input, text);
    assert(ParseArgs(&arguments, input, tokens));
    assert(strcmp(arguments.args[0], "frame") == 0);
    return loadframe_command(input, 0, 0, PIXEL_8, pending, index, error, 512);
}

static void test_frames(const char *depth)
{
    char line[1024], error[512];
    int pending = -1, index = -1, previous;
    snprintf(line, sizeof(line), "frame art alpha %s", depth);
    assert(frame_line(line, &pending, &index, error));
    check_companions(sprite_map[index].node->sprite);
    snprintf(line, sizeof(line), "frame art none %s", depth);
    assert(frame_line(line, &pending, &index, error));
    assert(!sprite_map[index].node->sprite->mask && sprite_map[index].node->sprite->depth);
    assert(frame_line("frame art", &pending, &index, error));
    assert(!sprite_map[index].node->sprite->mask && !sprite_map[index].node->sprite->depth);
    pending = loadsprite_cached("alpha", 0, 0, PIXEL_8, NULL, NULL, error, sizeof(error));
    assert(pending >= 0 && frame_line("frame art", &pending, &index, error) && pending == -1);
    assert(sprite_map[index].node->sprite->mask_owned);
    pending = loadsprite_cached("alpha", 0, 0, PIXEL_8, NULL, NULL, error, sizeof(error));
    assert(frame_line("frame art none", &pending, &index, error) && pending == -1);
    assert(!sprite_map[index].node->sprite->mask);
    previous = index;
    assert(!frame_line("frame art none missing", &pending, &index, error) && index == previous);
    assert(!frame_line("frame art none none extra", &pending, &index, error));
    assert(!frame_line("frame none alpha", &pending, &index, error));
    assert(frame_line("frame none none none", &pending, &index, error) && index == -1);
    {
        char long_alpha[480];
        memset(long_alpha, 'x', sizeof(long_alpha) - 1);
        long_alpha[sizeof(long_alpha) - 1] = 0;
        snprintf(line, sizeof(line), "frame art %s %s", long_alpha, depth);
        assert(strlen(line) > MAX_ARG_LEN);
        assert(frame_line(line, &pending, &index, error));
        assert(strcmp(sprite_map[index].node->alpha_filename, long_alpha) == 0);
        check_companions(sprite_map[index].node->sprite);
        strcat(line, " extra");
        previous = index;
        assert(!frame_line(line, &pending, &index, error) && index == previous);
    }
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Exercise the actual frame parser with both representations and optional
 * companions. Failed RGB mask authoring leaves the previous frame published.
 */
static void test_rgb_frames(const char *depth)
{
    char line[1024], error[512];
    int pending = -1, index = -1, previous;
    snprintf(line, sizeof(line), "frame rgb alpha %s", depth);
    assert(frame_line(line, &pending, &index, error));
    check_rgb_companions(sprite_map[index].node->sprite);
    previous = index;
    assert(!frame_line("frame rgb rgb", &pending, &index, error));
    assert(index == previous && pending == -1);
    assert(frame_line("frame art", &pending, &index, error));
    assert(pixel_format_indexed(sprite_map[index].node->sprite->pixelformat));
    assert(frame_line("frame rgb", &pending, &index, error));
    check_rgb_sprite(sprite_map[index].node->sprite);
    assert(!sprite_map[index].node->sprite->mask && !sprite_map[index].node->sprite->depth);
    pending = loadsprite_cached("alpha", 0, 0, PIXEL_8, NULL, NULL, error, sizeof(error));
    assert(pending >= 0 && frame_line("frame rgb", &pending, &index, error) && pending == -1);
    assert(sprite_map[index].node->sprite->mask_owned);
    check_rgb_sprite(sprite_map[index].node->sprite);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * RGB-first models establish their shared palette from the first indexed
 * frame. Later RGB frames retain direct color even after that palette exists.
 * Failed indexed palette reads must leave the model and source unmodified.
 */
static void test_mixed_model_palettes(void)
{
    s_model model = {0}, failed = {0};
    char error[512];
    int saved_format = pixelformat;
    int rgb, indexed, independent, bad;
    unsigned before = palette_loads;
    unsigned char *own_palette;
    pixelformat = PIXEL_x8;
    rgb = loadsprite_cached("rgb", 0, 0, PIXEL_8, NULL, NULL, error, sizeof(error));
    assert(rgb >= 0 && loadframe_palette(&model, rgb, "rgb", 0));
    assert(!model.palette && palette_loads == before);
    check_rgb_sprite(sprite_map[rgb].node->sprite);

    indexed = loadsprite_cached("art", 0, 0, PIXEL_8, NULL, NULL, error, sizeof(error));
    assert(indexed >= 0 && loadframe_palette(&model, indexed, "art", 0));
    assert(model.palette && palette_loads == before + 1);
    assert(sprite_map[indexed].node->sprite->pixelformat == PIXEL_x8);
    assert(sprite_map[indexed].node->sprite->palette == model.palette);
    assert(((unsigned *)model.palette)[1] == colour32(1, 254, 37));
    assert(loadframe_palette(&model, rgb, "rgb", 0));
    assert(palette_loads == before + 1);
    check_rgb_sprite(sprite_map[rgb].node->sprite);

    independent = loadsprite_cached("art", 0, 0, PIXEL_x8, NULL, NULL, error, sizeof(error));
    assert(independent >= 0);
    own_palette = sprite_map[independent].node->sprite->palette;
    assert(own_palette && own_palette != model.palette);
    assert(loadframe_palette(&model, independent, "art", 1));
    assert(sprite_map[independent].node->sprite->palette == own_palette);
    assert(palette_loads == before + 1);

    bad = loadsprite_cached("bad-palette", 0, 0, PIXEL_8, NULL, NULL, error, sizeof(error));
    assert(bad >= 0 && !loadframe_palette(&failed, bad, "bad-palette", 0));
    assert(!failed.palette && !sprite_map[bad].node->sprite->palette);
    assert(sprite_map[bad].node->sprite->pixelformat == PIXEL_8);
    assert(palette_loads == before + 2);
    pixelformat = saved_format;

    /* Release cached borrowers before releasing the model-owned palette. */
    freesprites();
    free(model.palette);
    assert(!bitmap_live);
}

static ScriptVariant arguments[4];
static ScriptVariant *argument_ptrs[4];

static void args_clear(void)
{
    unsigned i;
    for(i = 0; i < 4; ++i)
    {
        ScriptVariant_Clear(&arguments[i]);
        argument_ptrs[i] = &arguments[i];
    }
}
static void arg_string(unsigned index, const char *value)
{
    ScriptVariant_ChangeType(&arguments[index], VT_STR);
    arguments[index].strVal = StrCache_CreateNewFrom(value);
}
static void arg_integer(unsigned index, LONG value)
{
    ScriptVariant_ChangeType(&arguments[index], VT_INTEGER);
    arguments[index].lVal = value;
}
static void arg_pointer(unsigned index, void *value)
{
    ScriptVariant_ChangeType(&arguments[index], VT_PTR);
    arguments[index].ptrVal = value;
}
static void arg_decimal(unsigned index, double value)
{
    ScriptVariant_ChangeType(&arguments[index], VT_DECIMAL);
    arguments[index].dblVal = value;
}
static void script_free(void *pointer)
{
    ScriptVariant result = {0}, *result_pointer = &result;
    args_clear();
    ScriptVariant_ChangeType(&arguments[0], VT_PTR);
    arguments[0].ptrVal = pointer;
    assert(system_free(argument_ptrs, &result_pointer, 1) == S_OK);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Script image access returns complete packed RGB values and the actual
 * source format. Optional masks do not change the stored artwork pixels.
 */
static void check_rgb_script_properties(s_sprite *sprite)
{
    ScriptVariant result = {0}, *result_pointer = &result;
    args_clear(); arg_pointer(0, sprite); arg_string(1, "pixelformat");
    assert(openbor_getgfxproperty(argument_ptrs, &result_pointer, 2) == S_OK);
    assert(result.vt == VT_INTEGER && result.lVal == PIXEL_32);
    args_clear(); arg_pointer(0, sprite); arg_string(1, "palette");
    assert(openbor_getgfxproperty(argument_ptrs, &result_pointer, 2) == S_OK);
    assert(result.vt == VT_PTR && !result.ptrVal);
    args_clear(); arg_pointer(0, sprite); arg_string(1, "pixel");
    arg_integer(2, 2); arg_integer(3, 1);
    assert(openbor_getgfxproperty(argument_ptrs, &result_pointer, 4) == S_OK);
    assert(result.vt == VT_INTEGER && result.lVal == (LONG)rgb_fixture_color(2, 1));
    arg_integer(2, 0); arg_integer(3, 0);
    assert(openbor_getgfxproperty(argument_ptrs, &result_pointer, 4) == S_OK && result.lVal == 0);
    arg_integer(2, 6);
    assert(openbor_getgfxproperty(argument_ptrs, &result_pointer, 4) == S_OK && result.lVal == 0);
    arg_integer(2, -1);
    assert(openbor_getgfxproperty(argument_ptrs, &result_pointer, 4) == S_OK && result.lVal == 0);
    args_clear(); ScriptVariant_Clear(&result);
}

static void test_script_loads(const char *depth, const char *odd)
{
    ScriptVariant result = {0}, *result_pointer;
    s_sprite *sprite;
    s_screen *screen;
    int count;
    for(count = 1; count <= 3; ++count)
    {
        args_clear(); arg_string(0, "art");
        if(count == 3) arg_string(2, depth);
        result_pointer = &result;
        assert(openbor_loadsprite(argument_ptrs, &result_pointer, count) == S_OK);
        sprite = result.ptrVal;
        assert(sprite && !sprite->mask && (!!sprite->depth == (count == 3)));
        script_free(sprite);
    }
    args_clear(); arg_string(0, "art"); arg_string(1, "alpha"); arg_string(2, depth);
    result_pointer = &result;
    assert(openbor_loadsprite(argument_ptrs, &result_pointer, 3) == S_OK);
    sprite = result.ptrVal;
    check_companions(sprite);
    script_free(sprite);

    for(count = 1; count <= 3; ++count)
    {
        args_clear(); arg_string(0, "rgb");
        if(count == 3) { arg_string(1, "alpha"); arg_string(2, depth); }
        result_pointer = &result;
        assert(openbor_loadsprite(argument_ptrs, &result_pointer, count) == S_OK);
        sprite = result.ptrVal;
        if(count == 3) { check_rgb_companions(sprite); }
        else { check_rgb_sprite(sprite); assert(!sprite->mask && !sprite->depth); }
        check_rgb_script_properties(sprite);
        script_free(sprite);
    }
    args_clear(); arg_string(0, "rgb"); arg_string(1, "rgb");
    result_pointer = &result;
    assert(FAILED(openbor_loadsprite(argument_ptrs, &result_pointer, 2)) && !result_pointer);

    args_clear(); arg_string(0, "art"); arg_integer(1, 4);
    result_pointer = &result;
    assert(FAILED(openbor_loadsprite(argument_ptrs, &result_pointer, 2)) && !result_pointer);
    args_clear(); arg_string(0, "art"); arg_string(1, "missing");
    result_pointer = &result;
    assert(FAILED(openbor_loadsprite(argument_ptrs, &result_pointer, 2)) && !result_pointer);
    args_clear(); arg_string(0, "art"); arg_string(2, odd);
    result_pointer = &result;
    assert(FAILED(openbor_loadsprite(argument_ptrs, &result_pointer, 3)) && !result_pointer);
    assert(!bitmap_live);

    args_clear(); arg_integer(0, 5); arg_integer(1, 3); arg_string(2, odd);
    result_pointer = &result;
    assert(openbor_allocscreen(argument_ptrs, &result_pointer, 3) == S_OK);
    screen = result.ptrVal;
    assert(screen && screen->width == 5 && screen->height == 3 &&
           depthmap_matches_dimensions(screen->depth, 5, 3));
    script_free(screen);
    args_clear(); arg_integer(0, 5); arg_integer(1, 3);
    result_pointer = &result;
    assert(openbor_allocscreen(argument_ptrs, &result_pointer, 3) == S_OK);
    screen = result.ptrVal;
    assert(screen && !screen->depth);
    script_free(screen);
    args_clear(); arg_integer(0, 5); arg_integer(1, 3); arg_string(2, depth);
    result_pointer = &result;
    assert(FAILED(openbor_allocscreen(argument_ptrs, &result_pointer, 3)) && !result_pointer);
    args_clear(); arg_integer(0, 0); arg_integer(1, 3);
    result_pointer = &result;
    assert(FAILED(openbor_allocscreen(argument_ptrs, &result_pointer, 2)));
    arg_integer(0, -1); result_pointer = &result;
    assert(FAILED(openbor_allocscreen(argument_ptrs, &result_pointer, 2)));
    arg_integer(0, INT_MIN); result_pointer = &result;
    assert(FAILED(openbor_allocscreen(argument_ptrs, &result_pointer, 2)));
    args_clear(); ScriptVariant_Clear(&result);
}

static void expect_script_pixel(void *image, int x, int y, unsigned expected)
{
    ScriptVariant result = {0}, *result_pointer = &result;
    args_clear(); arg_pointer(0, image); arg_string(1, "pixel");
    arg_integer(2, x); arg_integer(3, y);
    assert(openbor_getgfxproperty(argument_ptrs, &result_pointer, 4) == S_OK);
    assert(result.vt == VT_INTEGER && result.lVal == (LONG)expected);
    args_clear(); ScriptVariant_Clear(&result);
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Follow genuine PNG files through production frame, cache, layer and script
 * loading. Every consumer must retain the authored canvas while sampling the
 * same trimmed pixels and companion region. Reloading must recover intrinsic
 * opacity without relying on a drawmethod or a model palette. Font loading
 * intentionally retains its indexed input contract.
 */
static void test_native_png_authoring(const char *directory, const char *depth, const char *odd)
{
    char rgba[512], trns[512], empty[512], mask[512], error[512], line[1800];
    char pending_mask[512];
    s_sprite *sprite;
    s_bitmap *bitmap;
    s_model model = {0};
    s_level scene = {0};
    s_layer layer = {0};
    ScriptVariant result = {0}, *result_pointer = &result;
    int saved_format = pixelformat, first, index, pending = -1, width, height;
    unsigned before = palette_loads;
    snprintf(rgba, sizeof(rgba), "%s/native-rgba.png", directory);
    snprintf(trns, sizeof(trns), "%s/native-trns.png", directory);
    snprintf(empty, sizeof(empty), "%s/native-empty.png", directory);
    snprintf(mask, sizeof(mask), "%s/native-mask.png", directory);
    write_native_sprite(rgba, 0);
    write_native_sprite(trns, 1);
    write_native_sprite(empty, 2);
    write_native_sprite(mask, 3);
    pixelformat = PIXEL_x8;

    sprite = loadsprite_with_companions(rgba, mask, depth, PIXEL_8, error, sizeof(error));
    check_native_sprite(sprite, SPRITE_ALPHA_PARTIAL);
    assert(sprite->centerx == -1 && sprite->centery == -1);
    freesprite(sprite);
    assert(!loadsprite_with_companions(rgba, rgba, depth, PIXEL_8, error, sizeof(error)));
    assert(!loadsprite_with_companions(rgba, mask, odd, PIXEL_8, error, sizeof(error)));
    assert(!bitmap_live);

    first = loadsprite_cached(rgba, 11, 7, PIXEL_8, mask, depth, error, sizeof(error));
    assert(first >= 0 && sprite_map[first].centerx == 10 && sprite_map[first].centery == 6);
    check_native_sprite(sprite_map[first].node->sprite, SPRITE_ALPHA_PARTIAL);
    assert(loadframe_palette(&model, first, rgba, 0));
    assert(!model.palette && palette_loads == before);
    assert(loadsprite_cached(rgba, 11, 7, PIXEL_8, mask, depth, error, sizeof(error)) == first);
    cachesprite(first, 0);
    assert(!sprite_map[first].node->sprite);
    check_native_sprite(loadsprite_node(sprite_map[first].node), SPRITE_ALPHA_PARTIAL);
    snprintf(line, sizeof(line), "frame %s %s %s", rgba, mask, depth);
    assert(loadframe_command(line, 11, 7, PIXEL_8, &pending, &index, error, sizeof(error)));
    assert(index == first && pending == -1);

    sprite = loadsprite2(trns, &width, &height);
    check_native_sprite(sprite, SPRITE_ALPHA_BINARY);
    assert(width == 6 && height == 4);
    freesprite(sprite);

    scene.layers = &layer;
    level = &scene;
    strcpy(pending_mask, mask);
    load_layer(rgba, pending_mask, 0);
    check_native_sprite(layer.gfx.sprite, SPRITE_ALPHA_PARTIAL);
    assert(!pending_mask[0] && layer.size.x == 6 && layer.size.y == 4);
    freesprite(layer.gfx.sprite);
    level = NULL;

    args_clear(); arg_string(0, rgba); arg_string(1, mask); arg_string(2, depth);
    assert(openbor_loadsprite(argument_ptrs, &result_pointer, 3) == S_OK);
    sprite = result.ptrVal;
    check_native_sprite(sprite, SPRITE_ALPHA_PARTIAL);
    expect_script_pixel(sprite, 1, 0, colour32(25, 125, 225));
    expect_script_pixel(sprite, 2, 0, colour32(255, 255, 255));
    expect_script_pixel(sprite, 3, 0, 0);
    script_free(sprite);
    ScriptVariant_Clear(&result);

    sprite = loadsprite_with_companions(empty, mask, depth, PIXEL_x8, error, sizeof(error));
    assert(sprite && !sprite->width && !sprite->height);
    assert(sprite->canvas_width == 6 && sprite->canvas_height == 4);
    assert(sprite->source_alpha == SPRITE_ALPHA_BINARY);
    assert(sprite->mask && !sprite->mask->width && !sprite->mask->height);
    assert(depthmap_matches_dimensions(sprite->depth, 6, 4));
    freesprite(sprite);

    bitmap = loadspritebitmap(rgba, packfile, PIXEL_x8);
    assert(bitmap && bitmap->source_alpha == SPRITE_ALPHA_PARTIAL);
    expect_script_pixel(bitmap, 2, 1, colour32(25, 125, 225));
    expect_script_pixel(bitmap, 3, 1, colour32(255, 255, 255));
    expect_script_pixel(bitmap, -1, 1, 0);
    expect_script_pixel(bitmap, 6, 1, 0);
    expect_script_pixel(bitmap, 2, 4, 0);
    freebitmap(bitmap);
    bitmap = loadbitmap(mask, packfile, PIXEL_8);
    assert(bitmap && bitmap->source_alpha == SPRITE_ALPHA_OPAQUE);
    expect_script_pixel(bitmap, 1, 1, 255);
    expect_script_pixel(bitmap, 2, 1, 0);
    expect_script_pixel(bitmap, 0, -1, 0);
    freebitmap(bitmap);
    assert(!font_load(0, rgba, packfile, 0));
    assert(!font_load(0, trns, packfile, 0));
    assert(!bitmap_live);
    pixelformat = saved_format;
}

static void test_text_ranges(void)
{
    s_drawmethod method = {0}, before;
    const char *pair[] = {"-40.5", "80.25"};
    const char *inherit[] = {"InHeRiT"};
    const char *invalid[] = {"10", "nan"};
    assert(drawmethod_depth_range_parse(&method, pair, 2));
    assert(method.depth.override && method.depth.adjust0 == -40.5f && method.depth.adjust65535 == 80.25f);
    before = method;
    assert(!drawmethod_depth_range_parse(&method, invalid, 2));
    assert(!drawmethod_depth_range_parse(&method, pair, 1));
    assert(memcmp(&method, &before, sizeof(method)) == 0);
    assert(drawmethod_depth_range_parse(&method, inherit, 1) && !method.depth.override);
}

/* Golden RLE bytes cover long visible/transparent runs, row offsets, palette
 * alignment and empty sprites. Sizing must match writing without an object. */
static void test_sprite_encoding_layout(void)
{
    s_bitmap *bitmap = allocbitmap(520, 3, PIXEL_x8);
    unsigned char expected[542], *cursor = expected, *palette;
    unsigned mode, i;
    size_t raw_size = offsetof(s_sprite, data) + 3 * sizeof(int) + sizeof(expected);
    assert(bitmap);
    memset(bitmap->data, 0, 520 * 3);
    for(i = 0; i < 520; ++i) bitmap->data[i] = (unsigned char)(i % 253 + 1);
    bitmap->data[1040 + 260] = 9;
    bitmap->data[1040 + 261] = 8;
    bitmap->data[1040 + 262] = 7;
    palette = bitmap->palette;
    for(i = 0; i < PAL_BYTES; ++i) palette[i] = (unsigned char)i;
    *cursor++ = 0; *cursor++ = 255;
    memcpy(cursor, bitmap->data, 255); cursor += 255;
    *cursor++ = 0; *cursor++ = 255;
    memcpy(cursor, bitmap->data + 255, 255); cursor += 255;
    *cursor++ = 0; *cursor++ = 10;
    memcpy(cursor, bitmap->data + 510, 10); cursor += 10;
    *cursor++ = 255;
    *cursor++ = 254; *cursor++ = 0; *cursor++ = 254; *cursor++ = 0; *cursor++ = 255;
    *cursor++ = 254; *cursor++ = 0; *cursor++ = 6; *cursor++ = 3;
    *cursor++ = 9; *cursor++ = 8; *cursor++ = 7;
    *cursor++ = 254; *cursor++ = 0; *cursor++ = 255;
    assert(cursor == expected + sizeof(expected));

    for(mode = 0; mode < 2; ++mode)
    {
        size_t padding = mode ? (4 - raw_size % 4) % 4 : 0;
        size_t size = raw_size + padding + (mode ? PAL_BYTES : 0) + ANYNUMBER;
        s_sprite *sprite = calloc(1, size + 16);
        bitmap->pixelformat = mode ? PIXEL_x8 : PIXEL_8;
        bitmap->palette = mode ? palette : NULL;
        assert(sprite && fakey_encodesprite(bitmap) == size);
        memset((unsigned char *)sprite + size, 0xA5, 16);
        assert(encodesprite(3, 4, bitmap, sprite) == size);
        assert(sprite->data[0] == 12 && sprite->data[1] == 535 && sprite->data[2] == 536);
        assert(memcmp(sprite->data + 3, expected, sizeof(expected)) == 0);
        if(mode)
        {
            assert(sprite->palette == (unsigned char *)sprite + raw_size + padding);
            assert((uintptr_t)sprite->palette % 4 == 0);
            assert(memcmp(sprite->palette, palette, PAL_BYTES) == 0);
        }
        else { assert(!sprite->palette); }
        for(i = 0; i < 16; ++i) assert(((unsigned char *)sprite)[size + i] == 0xA5);
        freesprite(sprite);
    }
    bitmap->clipped_width = bitmap->clipped_height = 0;
    assert(fakey_encodesprite(bitmap) == sizeof(s_sprite));
    freebitmap(bitmap);
}

typedef HRESULT (*depth_script_function)(ScriptVariant **, ScriptVariant **, int);
static void expect_depth_call(depth_script_function function, int count, int expected)
{
    ScriptVariant result = {0}, *result_pointer = &result;
    HRESULT status = function(argument_ptrs, &result_pointer, count);
    if(expected < 0) { assert(FAILED(status) && !result_pointer); }
    else { assert(status == S_OK && result_pointer == &result && result.vt == VT_INTEGER && result.lVal == expected); }
    ScriptVariant_Clear(&result);
}

static void test_explicit_depth_composition(void)
{
    s_screen screen = {.magic = screen_magic, .width = 5, .height = 3, .pixelformat = PIXEL_32};
    s_screen other = screen;
    args_clear(); arg_integer(0, 10);
    expect_depth_call(openbor_set_draw_depth, 1, 0);
    assert(!depth_sets);
    args_clear(); arg_pointer(0, &screen); arg_integer(1, -100); arg_integer(2, 100);
    expect_depth_call(openbor_begin_draw_depth, 3, 1);
    expect_depth_call(openbor_begin_draw_depth, 3, 0);
    assert(depth_begins == 1 && depth_target == &screen);
    arg_decimal(1, NAN);
    expect_depth_call(openbor_begin_draw_depth, 3, -1);
    assert(depth_begins == 1 && depth_target == &screen);
    args_clear(); arg_pointer(0, &other);
    expect_depth_call(openbor_end_draw_depth, 1, 0);
    assert(!depth_ends && depth_target == &screen);
    args_clear(); arg_decimal(0, INFINITY);
    expect_depth_call(openbor_set_draw_depth, 1, -1);
    assert(!depth_sets);
    arg_decimal(0, -10.25);
    expect_depth_call(openbor_set_draw_depth, 1, 1);
    assert(depth_sets == 1 && drawing_depth == -10.25);
    args_clear(); arg_pointer(0, &screen);
    expect_depth_call(openbor_end_draw_depth, 1, 1);
    expect_depth_call(openbor_end_draw_depth, 1, 0);
    assert(depth_ends == 1 && !depth_target);
    screen.pixelformat = PIXEL_8;
    arg_integer(1, -100); arg_integer(2, 100);
    expect_depth_call(openbor_begin_draw_depth, 3, -1);
    screen.pixelformat = PIXEL_32;
    arg_integer(2, -100);
    expect_depth_call(openbor_begin_draw_depth, 3, -1);
    arg_pointer(0, NULL);
    expect_depth_call(openbor_end_draw_depth, 1, -1);
    args_clear(); arg_string(0, "10");
    expect_depth_call(openbor_set_draw_depth, 1, -1);
    assert(depth_begins == 1 && depth_sets == 1 && depth_ends == 1);
    args_clear();
}

int main(int count, char **values)
{
    char depth_a[512], depth_b[512], odd[512];
    assert(count == 2);
    snprintf(depth_a, sizeof(depth_a), "%s/depth-a.png", values[1]);
    snprintf(depth_b, sizeof(depth_b), "%s/depth-b.png", values[1]);
    snprintf(odd, sizeof(odd), "%s/depth-odd.png", values[1]);
    write_depth(depth_a, 6, 4, 0);
    write_depth(depth_b, 6, 4, 500);
    write_depth(odd, 5, 3, 0);
    test_assets_and_cache(depth_a, depth_b, odd);
    test_rgb_assets_and_cache(depth_a, odd);
    test_sprite_layers();
    test_frames(depth_a);
    test_rgb_frames(depth_a);
    test_script_loads(depth_a, odd);
    test_native_png_authoring(values[1], depth_a, odd);
    test_text_ranges();
    test_sprite_encoding_layout();
    test_explicit_depth_composition();
    test_mixed_model_palettes();
    freesprites();
    assert(!sprite_list && !sprite_map && !sprites_loaded && !bitmap_live);
    assert(screen_releases >= 10);
    StrCache_Clear();
    puts("Sprite/depth authoring checks passed: real RGBA/tRNS loading, alpha trim and companions, font exclusion, indexed/RGB frames and layers, script pixel access, mixed palettes, cache reload, ownership and depth composition.");
    return 0;
}
