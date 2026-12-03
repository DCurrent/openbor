/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-30
 * Share scene placement between presentation and pointer conversion. Authored
 * dimensions stay independent of filtered GPU targets and HiDPI window units.
 */
#ifndef OPENBOR_VIDEO_POINTER_H
#define OPENBOR_VIDEO_POINTER_H

#include <math.h>
#include <limits.h>

/* Damon V. Caskey - 2026-12-03
 * Persisted multipliers are floats. Round once at the presentation boundary
 * so 5/6 of a 1080-line scene remains 900 lines on desktop and Android, with
 * the same rectangle used for absolute pointer conversion. */
static inline int video_scaled_dimension(int dimension, double scale)
{
    double rounded;
    if(dimension <= 0 || !isfinite(scale) || scale <= 0.0) return 0;
    rounded = floor(dimension * scale + 0.5);
    if(!isfinite(rounded) || rounded > INT_MAX) return 0;
    return rounded < 1.0 ? 1 : (int)rounded;
}

typedef struct s_video_scene_rectangle
{
    double x, y, width, height;
} s_video_scene_rectangle;

static inline int video_scene_rectangle(int game_width, int game_height,
    int drawable_width, int drawable_height, int stretch, int android,
    double hardware_scale, s_video_scene_rectangle *rectangle)
{
    float scale;
    if(!rectangle || game_width <= 0 || game_height <= 0 ||
       drawable_width <= 0 || drawable_height <= 0) return 0;

    if(android && hardware_scale > 0.0)
    {
        rectangle->width = video_scaled_dimension(game_width, hardware_scale);
        rectangle->height = video_scaled_dimension(game_height, hardware_scale);
        rectangle->x = floor((drawable_width - rectangle->width) * 0.5);
        rectangle->y = floor((drawable_height - rectangle->height) * 0.5);
    }
    else if(stretch)
    {
        rectangle->x = rectangle->y = 0.0;
        rectangle->width = drawable_width;
        rectangle->height = drawable_height;
    }
    else if(android)
    {
        rectangle->width = (int)(drawable_height * ((float)game_width / game_height));
        rectangle->height = drawable_height;
        rectangle->x = (int)(drawable_width / 2.0f -
            drawable_height * ((float)game_width / game_height) / 2.0f);
        rectangle->y = 0.0;
    }
    else
    {
        scale = fminf((float)drawable_width / game_width,
                      (float)drawable_height / game_height);
        rectangle->width = (int)(game_width * scale);
        rectangle->height = (int)(game_height * scale);
        rectangle->x = (drawable_width - (int)rectangle->width) / 2;
        /* Desktop GL centers from the bottom. Return the matching top-left
         * offset used by SDL, including an odd leftover letterbox pixel. */
        rectangle->y = drawable_height - (int)rectangle->height -
            (drawable_height - (int)rectangle->height) / 2;
    }
    return rectangle->width > 0.0 && rectangle->height > 0.0;
}

static inline int video_pointer_coordinates(const s_video_scene_rectangle *rectangle,
    int game_width, int game_height, int window_width, int window_height,
    int drawable_width, int drawable_height, double window_x, double window_y,
    double window_dx, double window_dy, double *x, double *y,
    double *dx, double *dy)
{
    double pixel_x, pixel_y;
    if(!rectangle || rectangle->width <= 0.0 || rectangle->height <= 0.0 ||
       game_width <= 0 || game_height <= 0 || window_width <= 0 ||
       window_height <= 0 || drawable_width <= 0 || drawable_height <= 0)
        return 0;
    pixel_x = window_x * drawable_width / window_width;
    pixel_y = window_y * drawable_height / window_height;
    *x = (pixel_x - rectangle->x) * game_width / rectangle->width;
    *y = (pixel_y - rectangle->y) * game_height / rectangle->height;
    *dx = window_dx * drawable_width / window_width * game_width / rectangle->width;
    *dy = window_dy * drawable_height / window_height * game_height / rectangle->height;
    return window_x >= 0.0 && window_y >= 0.0 && window_x < window_width &&
        window_y < window_height && *x >= 0.0 && *y >= 0.0 &&
        *x < game_width && *y < game_height;
}

#endif
