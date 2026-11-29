/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

#ifndef	LOADIMAGE_H
#define LOADIMAGE_H

// Blah.

int loadscreen(char *filename, char *packfile, unsigned char *pal, int format, s_screen **screen);
int loadscreen32(char *filename, char *packfile, s_screen **screen);
s_bitmap *loadbitmap(char *filename, char *packfile, int format);
/*
 * Damon V. Caskey
 * 2026-11-29
 * Detect indexed/RGB24 sprite artwork. indexed_format selects PIXEL_8 or
 * PIXEL_x8 for indexed sources; RGB input always returns packed PIXEL_32.
 * Font images, palette sources and opacity masks use loadbitmap instead.
 */
s_bitmap *loadspritebitmap(char *filename, char *packfile, int indexed_format);
int loadimagepalette(char *filename, char *packfile, unsigned char *pal);
#endif


