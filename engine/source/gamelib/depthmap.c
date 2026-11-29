/*
 * OpenBOR - https://www.chronocrash.com
 * Copyright (c) OpenBOR Team. All rights reserved. See LICENSE.
 *
 * Damon V. Caskey - 2026-11-28
 * Decode depth companions through the packfile API without display gamma,
 * palette conversion, transparency interpretation, or sample truncation.
 */
#include "depthmap.h"
#include "packfile.h"
#include "screen.h"
#include <limits.h>
#include <math.h>
#include <png.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* Loading is transactional; allocation failure must leave an existing
 * companion usable instead of invoking the engine's fatal wrappers. */
#undef malloc
#undef calloc
#undef realloc

typedef struct depthmap_reader
{
    png_structp png;
    png_infop info;
    int handle;
    unsigned char *pixels;
    png_bytep *rows;
    s_depthmap *map;
    char *error;
    size_t error_capacity;
} depthmap_reader;

static void depthmap_message(depthmap_reader *reader, const char *message)
{
    if(reader->error && reader->error_capacity)
        snprintf(reader->error, reader->error_capacity, "%s", message);
}

static void depthmap_png_error(png_structp png, png_const_charp message)
{
    depthmap_reader *reader = (depthmap_reader *)png_get_error_ptr(png);
    if(reader) depthmap_message(reader, message);
    png_longjmp(png, 1);
}

static void depthmap_png_warning(png_structp png, png_const_charp message)
{
    (void)png;
    (void)message;
}

static void depthmap_png_read(png_structp png, png_bytep destination, png_size_t bytes)
{
    depthmap_reader *reader = (depthmap_reader *)png_get_io_ptr(png);
    while(bytes)
    {
        int amount = bytes > INT_MAX ? INT_MAX : (int)bytes;
        if(readpackfile(reader->handle, destination, amount) != amount)
            png_error(png, "Truncated depth-map PNG");
        destination += amount;
        bytes -= (png_size_t)amount;
    }
}

int depthmap_adjustments_valid(float adjust0, float adjust65535)
{
    /* The renderer normalizes endpoint differences in double precision. */
    return isfinite(adjust0) && isfinite(adjust65535);
}

s_depthmap *depthmap_retain(s_depthmap *map)
{
    if(!map || !map->references || map->references == SIZE_MAX) return NULL;
    ++map->references;
    return map;
}

void depthmap_release(s_depthmap *map)
{
    if(!map || !map->references || --map->references) return;
    if(map->image) freescreen(&map->image);
    free(map);
}

int depthmap_matches_dimensions(const s_depthmap *map, int width, int height)
{
    return map && map->image && width > 0 && height > 0
        && map->image->magic == screen_magic && map->image->pixelformat == PIXEL_32
        && map->image->width == width && map->image->height == height;
}

/* Keep mutable ownership on the heap across libpng longjmp. No partially
 * decoded object escapes, including a PNG with a damaged final chunk. */
static void depthmap_reader_release(depthmap_reader *reader)
{
    if(!reader) return;
    if(reader->png) png_destroy_read_struct(&reader->png, &reader->info, NULL);
    if(reader->handle >= 0) closepackfile(reader->handle);
    free(reader->pixels);
    free(reader->rows);
    depthmap_release(reader->map);
    free(reader);
}

s_depthmap *depthmap_load(const char *filename, const char *packfilename,
                         float adjust0, float adjust65535,
                         char *error, size_t error_capacity)
{
    /* The error path uses this owning pointer after libpng longjmp. Keep the
     * pointer itself observable across that boundary; mutable decoder and
     * resource ownership state remains in the heap object it references. */
    depthmap_reader *volatile reader;
    s_depthmap *result;
    if(error && error_capacity) error[0] = '\0';
    if(!filename || !filename[0] || !depthmap_adjustments_valid(adjust0, adjust65535))
    {
        if(error && error_capacity)
            snprintf(error, error_capacity, "Depth map requires a PNG path and a finite adjustment range");
        return NULL;
    }
    reader = (depthmap_reader *)calloc(1, sizeof(*reader));
    if(!reader)
    {
        if(error && error_capacity) snprintf(error, error_capacity, "Out of memory loading depth map");
        return NULL;
    }
    reader->handle = -1;
    reader->error = error;
    reader->error_capacity = error_capacity;
    reader->handle = openpackfile(filename, packfilename);
    if(reader->handle < 0)
    {
        depthmap_message(reader, "Cannot open depth-map PNG");
        depthmap_reader_release(reader);
        return NULL;
    }
    reader->png = png_create_read_struct(PNG_LIBPNG_VER_STRING, reader,
                                         depthmap_png_error, depthmap_png_warning);
    if(!reader->png)
    {
        depthmap_message(reader, "Cannot allocate depth-map PNG decoder");
        depthmap_reader_release(reader);
        return NULL;
    }
    if(setjmp(png_jmpbuf(reader->png)))
    {
        depthmap_reader_release(reader);
        return NULL;
    }
    reader->info = png_create_info_struct(reader->png);
    if(!reader->info) png_error(reader->png, "Cannot allocate depth-map PNG information");
    png_set_read_fn(reader->png, reader, depthmap_png_read);
    png_set_crc_action(reader->png, PNG_CRC_ERROR_QUIT, PNG_CRC_ERROR_QUIT);
    png_read_info(reader->png, reader->info);
    {
        png_uint_32 width, height;
        int depth, color;
        size_t row_bytes, pixel_count, index;
        uint32_t *target;
        png_get_IHDR(reader->png, reader->info, &width, &height, &depth,
                     &color, NULL, NULL, NULL);
        if(!width || !height || width > INT_MAX || height > INT_MAX)
            png_error(reader->png, "Invalid depth-map PNG dimensions");
        if(depth != 16 || color != PNG_COLOR_TYPE_GRAY)
            png_error(reader->png, "Depth-map PNG must be single-channel grayscale16");
        if((size_t)width > SIZE_MAX / height
           || 2u > SIZE_MAX / width
           || sizeof(*reader->rows) > SIZE_MAX / height)
            png_error(reader->png, "Depth-map PNG dimensions overflow");
        pixel_count = (size_t)width * height;
        if(pixel_count > (SIZE_MAX - sizeof(s_screen)) / sizeof(uint32_t))
            png_error(reader->png, "Depth-map image allocation overflows");
        png_set_interlace_handling(reader->png);
        png_read_update_info(reader->png, reader->info);
        row_bytes = png_get_rowbytes(reader->png, reader->info);
        if(row_bytes != (size_t)width * 2u || row_bytes > SIZE_MAX / height)
            png_error(reader->png, "Invalid depth-map PNG row size");
        reader->pixels = (unsigned char *)malloc(row_bytes * height);
        reader->rows = (png_bytep *)malloc((size_t)height * sizeof(*reader->rows));
        if(!reader->pixels || !reader->rows)
            png_error(reader->png, "Out of memory reading depth-map PNG");
        for(index = 0; index < height; ++index)
            reader->rows[index] = reader->pixels + index * row_bytes;
        png_read_image(reader->png, reader->rows);
        png_read_end(reader->png, reader->info);
        reader->map = (s_depthmap *)calloc(1, sizeof(*reader->map));
        if(!reader->map) png_error(reader->png, "Out of memory creating depth map");
        reader->map->references = 1;
        reader->map->adjust0 = adjust0;
        reader->map->adjust65535 = adjust65535;
        /* Preserve every source column and keep allocation failure local to
         * this transactional decoder instead of the engine's fatal wrapper. */
        reader->map->image = (s_screen *)calloc(1, sizeof(s_screen) + pixel_count * sizeof(uint32_t));
        if(!reader->map->image) png_error(reader->png, "Out of memory creating depth-map image");
        reader->map->image->magic = screen_magic;
        reader->map->image->width = (int)width;
        reader->map->image->height = (int)height;
        reader->map->image->pixelformat = PIXEL_32;
        target = (uint32_t *)reader->map->image->data;
        for(index = 0; index < pixel_count; ++index)
            target[index] = colour32(reader->pixels[index * 2], reader->pixels[index * 2 + 1], 0);
    }
    result = reader->map;
    reader->map = NULL;
    depthmap_reader_release(reader);
    return result;
}
