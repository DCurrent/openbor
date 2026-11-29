/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

#ifndef	SPRITEQ_H
#define	SPRITEQ_H

#include <stddef.h>


#define			SFX_NONE		0
#define			SFX_REMAP		1
#define			SFX_BLEND		2
#define			SFX_SPECIAL		3

// Max layer values, used at debug performance menu
#define			LAYER_Z_LIMIT_MAX		1410065407
#define			LAYER_Z_LIMIT_BOX_MAX		0x540BE3FF



extern int  pixelformat;
/*
 * Damon V. Caskey
 * 2026-11-29
 * Initialize the 256-entry baseline before submitting draws. Further blocks
 * are allocated on demand and retained until shutdown. Initialization and
 * shutdown are idempotent; clearing commands never releases queue storage.
 */
void spriteq_init(void);
void spriteq_shutdown(void);

// Sprite queueing and sorting
void spriteq_add_sprite(int x, int y, int z, int id, s_drawmethod *pdrawmethod, int sortid);
void spriteq_add_frame(int x, int y, int z, s_sprite *frame, s_drawmethod *pdrawmethod, int sortid);
void spriteq_add_dot(int sx, int sy, int z, int colour, s_drawmethod *pdrawmethod);
void spriteq_add_line(int sx, int sy, int ex, int ey, int z, int colour, s_drawmethod *pdrawmethod);
void spriteq_add_box(int x, int y, int width, int height, int z, int colour, s_drawmethod *pdrawmethod);
void spriteq_add_screen(int x, int y, int z, s_screen *ps, s_drawmethod *pdrawmethod, int sortid);
/* Native geometry keeps a stable owner and numeric ID in the queue. Resolving
 * the ID during playback permits script replacement/removal after queueing. */
typedef void (*spriteq_mesh_draw_fn)(s_screen *target, void *owner, unsigned id,
                                    int offset_x, int offset_y, const s_drawmethod *method);
typedef const s_depthmap *(*spriteq_mesh_depth_fn)(const void *owner, unsigned id);
void spriteq_add_mesh(void *owner, unsigned id, int x, int y, int z,
                     const s_drawmethod *method, spriteq_mesh_draw_fn draw);
void spriteq_add_mesh_depth(void *owner, unsigned id, int x, int y, int z,
                           const s_drawmethod *method, spriteq_mesh_draw_fn draw,
                           spriteq_mesh_depth_fn depth);
void spriteq_draw(s_screen *screen, int newonly, int minz, int maxz, int dx, int dy);

// Live command count and retained capacity, respectively; max is not a ceiling.
size_t spriteq_get_sprite_count(void);
size_t spriteq_get_sprite_max(void);

void spriteq_lock(void);
void spriteq_unlock(void);
int  spriteq_islocked(void);

void spriteq_clear(void);


#endif
