/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Declare real stdio before fixture redirection. Fortified libc inlines must
 * retain their own names so they cannot bypass the external fixture hooks.
 */
#ifndef INPUT_RECORDING_SESSION_IO_HOOKS_H
#define INPUT_RECORDING_SESSION_IO_HOOKS_H

#include <stdio.h>

#ifdef INPUT_SESSION_FIXTURE_SESSION_IO
FILE *fixture_fopen(const char *path, const char *mode);
int fixture_fclose(FILE *stream);
#undef fopen
#undef fclose
#define fopen fixture_fopen
#define fclose fixture_fclose
#endif

#ifdef INPUT_SESSION_FIXTURE_CODEC_IO
size_t fixture_fwrite(const void *source, size_t size, size_t count, FILE *stream);
int fixture_fflush(FILE *stream);
#undef fwrite
#undef fflush
#define fwrite fixture_fwrite
#define fflush fixture_fflush
#endif

#endif
