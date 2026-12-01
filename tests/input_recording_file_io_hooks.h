/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * The codec alone includes this header before its own headers. Load libc
 * declarations before redirection so fortified stdio inlines retain their
 * real names; command-line renaming lets glibc's inline fread bypass the
 * external fixture hook.
 */
#ifndef INPUT_RECORDING_FILE_IO_HOOKS_H
#define INPUT_RECORDING_FILE_IO_HOOKS_H

#include <stdio.h>

size_t fixture_fread(void *destination, size_t size, size_t count, FILE *stream);
size_t fixture_fwrite(const void *source, size_t size, size_t count, FILE *stream);
int fixture_fgetpos(FILE *stream, fpos_t *position);
int fixture_fsetpos(FILE *stream, const fpos_t *position);
int fixture_fgetc(FILE *stream);
int fixture_fflush(FILE *stream);
int fixture_ferror(FILE *stream);
int fixture_feof(FILE *stream);

/* Some libc implementations expose these functions as macros. */
#undef fread
#undef fwrite
#undef fgetpos
#undef fsetpos
#undef fgetc
#undef fflush
#undef ferror
#undef feof
#define fread fixture_fread
#define fwrite fixture_fwrite
#define fgetpos fixture_fgetpos
#define fsetpos fixture_fsetpos
#define fgetc fixture_fgetc
#define fflush fixture_fflush
#define ferror fixture_ferror
#define feof fixture_feof

#endif
