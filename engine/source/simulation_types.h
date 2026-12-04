/*
 * OpenBOR - http://www.chronocrash.com
 * Copyright (c) OpenBOR Team. All rights reserved. See LICENSE.
 */
#ifndef OPENBOR_SIMULATION_TYPES_H
#define OPENBOR_SIMULATION_TYPES_H

#include <float.h>
#include <limits.h>
#include <stdint.h>

/*
 * Damon V. Caskey
 * 2026-12-03
 * Authoritative fractional game state has one representation on every target.
 * Scripts, movement, terrain queries and checkpoints retain the same binary64
 * value. This is deliberately not a selectable build precision: changing it
 * would change the simulation's rounding and therefore its replay behavior.
 * Rendering buffers and audio may retain their separate compact formats.
 */
typedef double simulation_real_t;

#if CHAR_BIT != 8 || FLT_RADIX != 2 || DBL_MANT_DIG != 53 || DBL_MAX_EXP != 1024 || DBL_MIN_EXP != -1021
#error "Authoritative simulation requires IEEE binary64 double precision"
#endif
typedef char SimulationReal_Binary64SizeRequired[
    (sizeof(simulation_real_t) == sizeof(uint64_t)) ? 1 : -1];

/* Terrain needs a finite value below every ordinary support height. */
#define SIMULATION_REAL_MAX DBL_MAX

#endif
