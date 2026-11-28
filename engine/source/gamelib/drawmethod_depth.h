/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-28
 * Keep authored depth ranges finite and replace both endpoints together.
 */
#ifndef OPENBOR_DRAWMETHOD_DEPTH_H
#define OPENBOR_DRAWMETHOD_DEPTH_H

#include <float.h>
#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "types.h"

static inline int drawmethod_depth_range_set(s_drawmethod *method,
                                             double adjust0, double adjust65535)
{
    if(!method || !(adjust0 >= -FLT_MAX && adjust0 <= FLT_MAX) ||
       !(adjust65535 >= -FLT_MAX && adjust65535 <= FLT_MAX))
    {
        return 0;
    }
    method->depth.adjust0 = (float)adjust0;
    method->depth.adjust65535 = (float)adjust65535;
    method->depth.override = 1;
    return 1;
}

static inline void drawmethod_depth_range_inherit(s_drawmethod *method)
{
    method->depth.override = 0;
    method->depth.adjust0 = 0.0f;
    method->depth.adjust65535 = 0.0f;
}

/* Model text uses the same atomic pair contract as script properties. */
static inline int drawmethod_depth_range_parse(s_drawmethod *method,
                                               const char *const *values, size_t count)
{
    char *end0, *end65535;
    double adjust0, adjust65535;
    size_t i;
    if(!method || !values || !count || !values[0]) { return 0; }
    if(count == 1 && strlen(values[0]) == 7)
    {
        for(i = 0; i < 7 && tolower((unsigned char)values[0][i]) == "inherit"[i]; ++i) {}
        if(i == 7)
        {
            drawmethod_depth_range_inherit(method);
            return 1;
        }
    }
    if(count != 2 || !values[1]) { return 0; }
    errno = 0;
    adjust0 = strtod(values[0], &end0);
    adjust65535 = strtod(values[1], &end65535);
    return errno != ERANGE && end0 != values[0] && !*end0 &&
           end65535 != values[1] && !*end65535 &&
           drawmethod_depth_range_set(method, adjust0, adjust65535);
}

#endif
