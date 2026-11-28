/*
 * OpenBOR - https://www.chronocrash.com
 * Copyright (c) OpenBOR Team. All rights reserved. See LICENSE.
 *
 * Damon V. Caskey - 2026-11-28
 * Immutable artwork depth companions. Every grayscale16 sample is data,
 * including zero; artwork coverage determines whether a pixel is drawn.
 */
#ifndef OPENBOR_DEPTHMAP_H
#define OPENBOR_DEPTHMAP_H

#include <stddef.h>
#include "types.h"

#define DEPTHMAP_ADJUST0_DEFAULT (-32768.0f)
#define DEPTHMAP_ADJUST65535_DEFAULT (32767.0f)

/* The original canvas remains intact. RGB32 storage lets the existing screen
 * cache upload the numerical image without a second texture owner: R is the
 * sample's high byte, G its low byte, and B is zero. Consumers decode the two
 * bytes before interpolating values. The fields remain immutable after load,
 * apart from the engine-owned reference count. */
struct s_depthmap
{
    size_t references;
    s_screen *image;
    float adjust0, adjust65535;
};

int depthmap_adjustments_valid(float adjust0, float adjust65535);
s_depthmap *depthmap_load(const char *filename, const char *packfilename,
                         float adjust0, float adjust65535,
                         char *error, size_t error_capacity);
s_depthmap *depthmap_retain(s_depthmap *map);
void depthmap_release(s_depthmap *map);
int depthmap_matches_dimensions(const s_depthmap *map, int width, int height);

#endif
