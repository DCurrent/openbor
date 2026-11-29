/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

// Simple bitmap code. Not fast, but useful nonetheless...
// 25-jan-2003

#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include "globals.h"
#include "types.h"
#include "gpu.h"

#define		TRANS_INDEX		0x00

/*
 * Damon V. Caskey
 * 2026-11-15
 * Allocate indexed artwork or RGB32 image storage. Unsupported pixel formats
 * must not index the byte-size table or create obsolete scene representations.
 */
s_bitmap *allocbitmap(int width, int height, int format)
{
    s_bitmap *b;
    size_t psize, extrab, total;
    /* Indexed images and packed RGB artwork share these allocation bounds. */
    if(format != PIXEL_8 && format != PIXEL_x8 && format != PIXEL_32)
    {
        return NULL;
    }
    if(width <= 0 || height <= 0 || (size_t)width > SIZE_MAX / (size_t)height)
    {
        return NULL;
    }
    /*
     * Damon V. Caskey
     * 2026-11-29
     * Image dimensions come from assets. Widen before multiplication and
     * account for the palette/alignment tail before requesting any storage.
     */
    psize = (size_t)width * (size_t)height;
    if(psize > SIZE_MAX / (size_t)pixelbytes[format]) return NULL;
    psize *= (size_t)pixelbytes[format];
    extrab = (4 - psize % 4) % 4;
    total = sizeof(*b);
    if(format == PIXEL_x8)
    {
        total += extrab + PAL_BYTES;
    }
    if(psize > SIZE_MAX - total) return NULL;
    b = (s_bitmap *)malloc(total + psize);
    if(b)
    {
        b->width = width;
        b->height = height;
        b->pixelformat = format;
        b->source_alpha = SPRITE_ALPHA_OPAQUE;
        b->magic = bitmap_magic;
        b->clipped_x_offset = 0;
        b->clipped_y_offset = 0;
        b->clipped_width = width;
        b->clipped_height = height;
        if(format == PIXEL_x8)
        {
            b->palette = ((unsigned char *)b->data) + psize + extrab;
        }
        else
        {
            b->palette = NULL;
        }
    }
    return b;
}

void freebitmap(s_bitmap *bitmap)
{
    if(bitmap != NULL)
    {
        free(bitmap);
        bitmap = NULL;
    }
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Extract indexed source artwork into a CPU bitmap for font asset encoding.
 * This explicit image read does not draw or composite a scene.
 */
void getbitmap(int x, int y, int width, int height, s_bitmap *bitmap, s_screen *screen)
{

    int d;
    //int i;
    int j;

    // Clip width and height
    if(x < 0)
    {
        width += x;
        x = 0;
    }
    if(y < 0)
    {
        height += y;
        y = 0;
    }
    if(x + width > screen->width)
    {
        width = screen->width - x;
    }
    if(y + height > screen->height)
    {
        height = screen->height - y;
    }
    if(width <= 0 || height <= 0)
    {
        bitmap->width = 0;
        bitmap->height = 0;
        return;
    }

    bitmap->width = bitmap->clipped_width = width;
    bitmap->height = bitmap->clipped_height = height;
    bitmap->clipped_x_offset = 0;
    bitmap->clipped_y_offset = 0;

    /* Bitmap extraction is an explicit CPU read of the rendered screen. */
    gpu_sync_cpu(screen);
    d = 0;
    for(j = 0; j < height; j++)
    {
        int s = x + (y + j) * screen->width;
        memcpy(((char *)bitmap->data) + d, ((char *)screen->data) + s, width);
        d += width;
        /*
        for(i=0; i<width; i++){
        	bitmap->data[d] = screen->data[s];
        	++d;
        	++s;
        }
        */
    }
}



// Flip horizontally
void flipbitmap(s_bitmap *bitmap)
{
    int x, xo, y;
    int xsize, ysize;
    if(!bitmap || !pixel_format_supported(bitmap->pixelformat)) return;
    xsize = bitmap->width;
    ysize = bitmap->height;

    /*
     * Damon V. Caskey
     * 2026-11-29
     * Packed RGB artwork reverses whole pixel words, including native PNG
     * opacity. Indexed artwork keeps its byte representation and palette.
     */
    if(bitmap->pixelformat == PIXEL_32)
    {
        uint32_t *pixels = (uint32_t *)bitmap->data;
        for(y = 0; y < ysize; ++y)
        {
            size_t row = (size_t)y * (size_t)xsize;
            for(x = 0, xo = xsize - 1; x < xsize / 2; ++x, --xo)
            {
                uint32_t temporary = pixels[row + x];
                pixels[row + x] = pixels[row + xo];
                pixels[row + xo] = temporary;
            }
        }
        return;
    }

    for(y = 0; y < ysize; y++)
    {
        for(x = 0, xo = xsize - 1; x < xsize / 2; x++, xo--)
        {
            size_t row = (size_t)y * (size_t)xsize;
            unsigned char t = bitmap->data[row + x];
            bitmap->data[row + x] = bitmap->data[row + xo];
            bitmap->data[row + xo] = t;
        }
    }
}





// Clipbitmap: cuts off transparent edges to optimize a bitmap.
void clipbitmap(s_bitmap *bitmap, int *clip_left, int *clip_right, int *clip_top, int *clip_bottom)
{

    int x, y;
    int clip, clear;
    int xsize, ysize, fullwidth;
    int top_clipmove = 0;
    int left_clipmove = 0;
    int bottom_clipmove = 0;
    int right_clipmove = 0;

    if(!bitmap || !pixel_format_supported(bitmap->pixelformat)) return;
    xsize = fullwidth = bitmap->width;
    ysize = bitmap->height;

    /*
     * Damon V. Caskey
     * 2026-11-29
     * Native PNG opacity alone decides truecolor trim: every nonzero alpha
     * sample remains, regardless of RGB, including soft edges and black.
     * Opaque RGB retains its full rectangle. Keep the original canvas and
     * record only the cropped view so origins, masks and depth stay aligned.
     * Drawmethod chroma is applied later and never removes asset pixels here.
     */
    if(bitmap->pixelformat == PIXEL_32)
    {
        bitmap->clipped_x_offset = bitmap->clipped_y_offset = 0;
        bitmap->clipped_width = bitmap->width;
        bitmap->clipped_height = bitmap->height;
        if(clip_left) *clip_left = 0;
        if(clip_right) *clip_right = 0;
        if(clip_top) *clip_top = 0;
        if(clip_bottom) *clip_bottom = 0;
        if(bitmap->source_alpha != SPRITE_ALPHA_OPAQUE)
        {
            const uint32_t *pixels = (const uint32_t *)((const unsigned char *)bitmap +
                                                       offsetof(s_bitmap, data));
            int left = xsize, top = ysize, right = -1, bottom = -1;
            for(y = 0; y < ysize; ++y)
            {
                size_t row = (size_t)y * (size_t)xsize;
                for(x = 0; x < xsize; ++x)
                {
                    if(pixels[row + x] >> 24)
                    {
                        if(x < left) left = x;
                        if(x > right) right = x;
                        if(y < top) top = y;
                        if(y > bottom) bottom = y;
                    }
                }
            }
            if(right < 0)
            {
                bitmap->clipped_width = bitmap->clipped_height = 0;
                return;
            }
            bitmap->clipped_x_offset = left;
            bitmap->clipped_y_offset = top;
            bitmap->clipped_width = right - left + 1;
            bitmap->clipped_height = bottom - top + 1;
            if(clip_left) *clip_left = left;
            if(clip_right) *clip_right = xsize - right - 1;
            if(clip_top) *clip_top = top;
            if(clip_bottom) *clip_bottom = ysize - bottom - 1;
        }
        return;
    }



    // Determine size of empty top
    clip = 0;
    for(y = 0; y < ysize; y++)
    {
        clear = 1;
        for(x = 0; x < xsize && clear; x++)
        {
            if(bitmap->data[(size_t)y * (size_t)xsize + x] != TRANS_INDEX)
            {
                clear = 0;
            }
        }
        if(clear)
        {
            ++clip;
        }
        else
        {
            break;
        }
    }

    if(clip)
    {
        // "Cut off" empty top
        ysize -= clip;
        if(ysize < 1)
        {
            // If nothing is left of the bitmap, return...
            if(clip_left)
            {
                *clip_left = 0;
            }
            if(clip_right)
            {
                *clip_right = 0;
            }
            if(clip_top)
            {
                *clip_top = 0;
            }
            if(clip_bottom)
            {
                *clip_bottom = 0;
            }
            bitmap->clipped_width = 0;
            bitmap->clipped_height = 0;
            return;
        }
        bitmap->clipped_y_offset = clip;
        top_clipmove = clip;
    }



    // Determine size of empty bottom
    clip = 0;
    for(y = bitmap->height - 1; y >= top_clipmove; y--)
    {
        clear = 1;
        for(x = 0; x < xsize && clear; x++)
        {
            if(bitmap->data[(size_t)y * (size_t)xsize + x] != TRANS_INDEX)
            {
                clear = 0;
            }
        }
        if(clear)
        {
            ++clip;
        }
        else
        {
            break;
        }
    }

    // "Cut off" empty bottom
    ysize -= clip;
    bitmap->clipped_height = ysize;
    bottom_clipmove = clip;


    // Determine size of empty left side
    clip = 2000000000;
    for(y = top_clipmove; y < ysize + top_clipmove; y++)
    {
        clear = 0;
        for(x = 0; x < xsize; x++)
        {
            if(bitmap->data[(size_t)y * (size_t)xsize + x] != TRANS_INDEX)
            {
                break;
            }
            ++clear;
        }
        if(clear < clip)
        {
            clip = clear;
        }
    }

    // "Cut off" empty pixels on the left side
    if(clip)
    {
        xsize -= clip;
        bitmap->clipped_width = xsize;
        bitmap->clipped_x_offset = clip;
        left_clipmove = clip;
    }

    // Determine size of empty right side
    clip = 2000000000;
    for(y = top_clipmove; y < ysize + top_clipmove; y++)
    {
        clear = 0;
        for(x = fullwidth - 1; x >= left_clipmove; x--)
        {
            if(bitmap->data[(size_t)y * (size_t)fullwidth + x] != TRANS_INDEX)
            {
                break;
            }
            ++clear;
        }
        if(clear < clip)
        {
            clip = clear;
        }
    }

    // "Cut off" empty pixels on the right side
    if(clip)
    {
        xsize -= clip;
        bitmap->clipped_width = xsize;
        right_clipmove = clip;
    }

    if(clip_left)
    {
        *clip_left = left_clipmove;
    }
    if(clip_right)
    {
        *clip_right = right_clipmove;
    }
    if(clip_top)
    {
        *clip_top = top_clipmove;
    }
    if(clip_bottom)
    {
        *clip_bottom = bottom_clipmove;
    }
}
