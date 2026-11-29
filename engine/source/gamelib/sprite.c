/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

#include "globals.h"
#include "types.h"
#include "sprite.h"
#include "gpu.h"
#include "depthmap.h"
#include <stddef.h>
#include <limits.h>

/* Retire native resources before freeing their identities. Model-cache and
 * script owners both use this path; a borrowed legacy opacity mask is retained. */
void freesprite(s_sprite *sprite)
{
    if(!sprite) return;
    gpu_release_sprite(sprite);
    if(sprite->mask_owned) freesprite(sprite->mask);
    depthmap_release(sprite->depth);
    free(sprite);
}

enum
{
    SPRITE_RLE_END_OF_LINE = 0xFF
};

/*
 * Damon V. Caskey
 * 2026-11-20
 * 2026-11-29 - Include packed RGB sprite artwork without changing mask data.
 * Submit indexed or RGB artwork, masks and repetitions exclusively to the GPU.
 * Source indices remain asset data; the scene destination is always RGB32.
 * Rejection leaves the CPU shadow and its ownership unchanged.
 */
void putsprite(int x, int y, s_sprite *sprite, s_screen *screen, s_drawmethod *drawmethod)
{
    if(!screen || !sprite || screen->pixelformat != PIXEL_32 ||
       !pixel_format_supported(sprite->pixelformat) ||
       (sprite->mask && !pixel_format_indexed(sprite->mask->pixelformat)))
    {
        return;
    }

    if(!gpu_draw_sprite(screen, sprite, x, y, drawmethod))
    {
        gpu_report_rejected_image_operation(screen, GPU_OPERATION_SPRITE, drawmethod);
    }
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * 2026-11-29 - Return packed RGB colors and unsigned palette indices.
 * Read an authored pixel without drawing or changing GPU resource ownership.
 * Indexed sources decode one RLE row; RGB sources return the authored color,
 * independent of the native PNG opacity stored in their high pixel byte.
 * Invalid coordinates retain the established zero result.
 */
unsigned sprite_get_pixel(s_sprite *sprite, int x, int y)
{
    int *linetab;
    int lx = 0, count;
    unsigned char *data;

    if(!sprite || !pixel_format_supported(sprite->pixelformat) ||
       x < 0 || x >= sprite->width || y < 0 || y >= sprite->height)
    {
        return TRANSPARENT_IDX;
    }

    if(sprite->pixelformat == PIXEL_32)
    {
        return ((const uint32_t *)sprite->data)[(size_t)y * (size_t)sprite->width + x] & 0x00FFFFFFu;
    }

    linetab = ((int *)sprite->data) + y;
    data = ((unsigned char *)linetab) + (*linetab);

    while(1)
    {
        count = *data++;
        if(count == SPRITE_RLE_END_OF_LINE || lx + count > x)
        {
            return TRANSPARENT_IDX;
        }
        lx += count;
        count = *data++;
        if(!count)
        {
            continue;
        }
        if(lx + count > x)
        {
            return data[x - lx];
        }
        lx += count;
        data += count;
    }
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Validate the cropped view before either sizing or encoding. Subtraction
 * keeps malicious offsets and dimensions from overflowing an integer sum.
 * Empty views are valid; their source canvas and crop origin still describe
 * the authored alignment used by depth maps and opacity companions.
 */
static int sprite_bitmap_bounds_valid(const s_bitmap *bitmap)
{
    if(!bitmap || !pixel_format_supported(bitmap->pixelformat) ||
       bitmap->width < 0 || bitmap->height < 0 ||
       bitmap->clipped_x_offset < 0 || bitmap->clipped_y_offset < 0 ||
       bitmap->clipped_width < 0 || bitmap->clipped_height < 0 ||
       bitmap->clipped_x_offset > bitmap->width ||
       bitmap->clipped_y_offset > bitmap->height ||
       bitmap->clipped_width > bitmap->width - bitmap->clipped_x_offset ||
       bitmap->clipped_height > bitmap->height - bitmap->clipped_y_offset)
    {
        return 0;
    }
    return !bitmap->height ||
           (size_t)bitmap->width <= SIZE_MAX / (size_t)bitmap->height /
                                    (size_t)pixelbytes[bitmap->pixelformat];
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * RGB sprites retain exact packed colors and native PNG opacity in a dense
 * pixel plane. The GPU uploads it directly; palette lookup and indexed RLE
 * remain separate source formats. Size queries and writes share the same
 * checked calculation, including the unsigned size of the public interface.
 */
static unsigned encode_rgb_sprite(int centerx, int centery,
                                  const s_bitmap *bitmap, s_sprite *dest)
{
    size_t count, size, row;
    int width = bitmap->clipped_width, height = bitmap->clipped_height;
    if(!width || !height) width = height = 0;
    if(height && (size_t)width > (UINT_MAX - sizeof(s_sprite)) /
                                  sizeof(uint32_t) / (size_t)height)
    {
        return 0;
    }
    count = (size_t)width * (size_t)height;
    size = sizeof(s_sprite) + count * sizeof(uint32_t);
    if(!dest) return (unsigned)size;

    gpu_release_sprite(dest);
    dest->magic = sprite_magic;
    dest->centerx = width ? centerx : 0;
    dest->centery = height ? centery : 0;
    dest->width = width;
    dest->height = height;
    dest->canvas_width = bitmap->width;
    dest->canvas_height = bitmap->height;
    dest->offsetx = bitmap->clipped_x_offset;
    dest->offsety = bitmap->clipped_y_offset;
    dest->srcwidth = bitmap->clipped_width;
    dest->srcheight = bitmap->clipped_height;
    dest->pixelformat = PIXEL_32;
    dest->source_alpha = bitmap->source_alpha;
    dest->palette = NULL;
    dest->mask = NULL;
    dest->mask_owned = 0;
    dest->depth = NULL;
    for(row = 0; row < (size_t)height; ++row)
    {
        size_t source = ((size_t)bitmap->clipped_y_offset + row) *
                         (size_t)bitmap->width + (size_t)bitmap->clipped_x_offset;
        memcpy((uint32_t *)dest->data + row * (size_t)width,
               (const uint32_t *)bitmap->data + source,
               (size_t)width * sizeof(uint32_t));
    }
    return (unsigned)size;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * 2026-11-29 - Dispatch RGB artwork to packed storage and validate size/crops.
 * Encode indexed artwork and alpha masks into byte RLE sprites. Invalid
 * pixel formats must not become mislabeled sprite data. NULL for dest
 * requests the encoded storage size without writing a sprite.
 */
unsigned encodesprite(
    int centerx, int centery,
    s_bitmap *bitmap, s_sprite *dest
)
{
    int x, x0, y, w, h, xoffset, origwidth;
    unsigned char *data = (unsigned char *)dest;
    int *linetab = NULL;
    unsigned char *src;
    size_t data_size;
    int pb = PAL_BYTES, extrab;

    if(!sprite_bitmap_bounds_valid(bitmap))
    {
        return 0;
    }
    if(bitmap->pixelformat == PIXEL_32)
    {
        return encode_rgb_sprite(centerx, centery, bitmap, dest);
    }
    if(dest)
    {
        /* Encoding can replace a previously uploaded sprite at this address. */
        gpu_release_sprite(dest);
        dest->magic = sprite_magic;
        dest->source_alpha = SPRITE_ALPHA_OPAQUE;
        dest->depth = NULL;
        dest->mask_owned = 0;
        dest->canvas_width = bitmap->width;
        dest->canvas_height = bitmap->height;
        dest->offsetx = bitmap->clipped_x_offset;
        dest->offsety = bitmap->clipped_y_offset;
        dest->srcwidth = bitmap->clipped_width;
        dest->srcheight = bitmap->clipped_height;
    }

    if(bitmap->clipped_width <= 0 || bitmap->clipped_height <= 0)
    {
        // Image is empty (or bad), create an empty sprite
        if(dest)
        {
            //dest->is_flip_of = NULL;
            dest->centerx = 0;
            dest->centery = 0;
            dest->width = 0;
            dest->height = 0;
            dest->pixelformat = bitmap->pixelformat;
            dest->mask = NULL;
            dest->palette = NULL;
        }
        return sizeof(s_sprite);
    }

    w = bitmap->clipped_width;
    h = bitmap->clipped_height;
    xoffset = bitmap->clipped_x_offset;
    origwidth = bitmap->width;

    if(dest)
    {
        //dest->is_flip_of = NULL;
        dest->centerx = centerx;
        dest->centery = centery;
        dest->width = w;
        dest->height = h;
        dest->pixelformat = bitmap->pixelformat;
        dest->mask = NULL;
    }
    /* Size queries have no destination object. Count bytes independently of
     * pointers so the sizing and writing passes retain identical layout. */
    if((size_t)h > (UINT_MAX - offsetof(s_sprite, data)) / sizeof(*linetab)) return 0;
    data_size = offsetof(s_sprite, data) + (size_t)h * sizeof(*linetab);
    if(dest) { linetab = dest->data; }

    for(y = 0; y < h; y++)
    {
        size_t row_offset = data_size - offsetof(s_sprite, data) - (size_t)y * sizeof(*linetab);
        if(row_offset > INT_MAX) return 0;
        src = (unsigned char *)bitmap + offsetof(s_bitmap, data) +
              ((size_t)bitmap->clipped_y_offset + (size_t)y) * (size_t)origwidth + (size_t)xoffset;
        if(dest)
        {
            linetab[y] = (int)row_offset;
        }
        x = 0;
        for(;;)
        {
            // search for the first visible pixel
            x0 = x;
            for(; (x < w) && ((x - x0) < 0xFE); x++)
            {
                if(src[x])
                {
                    break;
                }
            }
            // handle EOL
            if(x >= w)
            {
                if(data_size == UINT_MAX) return 0;
                if(dest)
                {
                    data[data_size] = 0xFF;
                }
                ++data_size;
                break;
            }
            // encode clearcount
            if(data_size == UINT_MAX) return 0;
            if(dest)
            {
                data[data_size] = x - x0;
            }
            ++data_size;
            // if we're still not visible, encode a null visible count and continue
            if(!src[x])
            {
                if(data_size == UINT_MAX) return 0;
                if(dest)
                {
                    data[data_size] = 0;
                }
                ++data_size;
                continue;
            }
            // search for the first invisible pixel
            x0 = x;
            for(; (x < w) && ((x - x0) < 0xFF); x++)
            {
                if(!src[x])
                {
                    break;
                }
            }
            // encode viscount and visible pixels
            if(data_size > UINT_MAX - 1u - (unsigned)(x - x0)) return 0;
            if(dest)
            {
                data[data_size] = x - x0;
                memcpy(data + data_size + 1, src + x0, x - x0);
            }
            data_size += 1 + (x - x0);
        }
    }

    if(!bitmap->palette)
    {
        pb = extrab = 0;
    }
    else
    {
        extrab = (4 - data_size % 4) % 4;
    }

    if(data_size > UINT_MAX - (size_t)extrab - (size_t)pb - ANYNUMBER) return 0;

    //point palette to the last byte of the pixel data
    if(dest)
    {
        if(bitmap->palette) // if the bitmap contains palette, copy it
        {
            dest->palette = data + data_size + extrab;
            memcpy(dest->palette, bitmap->palette, pb);
        }
        else
        {
            dest->palette = NULL;
        }
    }
    return data_size + extrab + pb + ANYNUMBER;
}

/////////////////////////////////////////////////////////////////////////////

unsigned fakey_encodesprite(s_bitmap *bitmap)
{
    return encodesprite(0, 0, bitmap, NULL);
}

/////////////////////////////////////////////////////////////////////////////

