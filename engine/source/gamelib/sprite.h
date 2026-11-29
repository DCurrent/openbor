/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

#ifndef SPRITE_H
#define SPRITE_H

#ifndef TRANSPARENT_IDX
#define TRANSPARENT_IDX 0x00
#endif

unsigned fakey_encodesprite(s_bitmap *bitmap);
unsigned encodesprite(int offsx, int offsy, s_bitmap *bitmap, s_sprite *dest);
void freesprite(s_sprite *sprite);

/*
 * Damon V. Caskey
 * 2026-11-20
 * 2026-11-29 - Accept packed RGB artwork alongside indexed RLE sources.
 * Sprite drawing is GPU-only. Explicit image reads return a source palette
 * index or a packed RGB color according to the sprite's pixel format.
 */
void putsprite(int x, int y, s_sprite *frame, s_screen *screen, s_drawmethod *drawmethod);
unsigned sprite_get_pixel(s_sprite *sprite, int x, int y);

#endif
