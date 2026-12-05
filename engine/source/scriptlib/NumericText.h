/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c) OpenBOR Team
 */

#ifndef OPENBOR_NUMERIC_TEXT_H
#define OPENBOR_NUMERIC_TEXT_H

#include "NumericConversion.h"

/* Matches the existing script string policy. This bounds parsing work, not
 * the number of fractional digits which may affect the rounded result. */
#define SCRIPT_NUMERIC_TEXT_MAX_LENGTH 65535U

/* Includes the terminator. Sufficient for a signed uint64 magnitude or the
 * canonical binary64 spelling, including its sign and decimal exponent. */
#define SCRIPT_NUMERIC_FORMAT_BUFFER_LENGTH 32U

/*
 * Damon V. Caskey
 * 2026-12-03
 *
 * Parse one complete finite decimal or hexadecimal number directly into
 * binary64, using round-to-nearest, ties-to-even. Parsing and rounding use
 * integer operations only and never inspect or change locale or FP controls.
 * Finite nonzero subnormals are accepted. A nonzero number which rounds to
 * zero, or a number which rounds to infinity, is rejected. No failure writes
 * output. info may be NULL; its reason always points to static text.
 */
ScriptConversionStatus ScriptNumeric_ParseDecimal(const char *text, size_t length,
                                                  double *output,
                                                  ScriptConversionInfo *info);

/*
 * Damon V. Caskey
 * 2026-12-03
 *
 * Deterministic numeric text for convert(value, VT_STR). Integers use ordinary
 * base-ten digits without a suffix. Binary64 uses the fewest significant
 * decimal digits that round back to the original bits; among equally short
 * candidates choose the closest decimal, with exact ties choosing an even
 * decimal coefficient. Use fixed notation for normalized decimal exponents
 * [-4, 15], scientific otherwise, with lowercase e and an explicit exponent
 * sign. Do not add fractional zeroes or a redundant decimal point. Preserve
 * binary64 negative zero as "-0"; integer zero is always "0".
 *
 * EXACT means the emitted decimal equals the mathematical input. ROUNDED
 * means its decimal value differs even though parsing preserves binary64
 * bits. Neither operation allocates, changes FP controls, nor uses locale.
 *
 * length counts bytes excluding the terminator and may be NULL. output may
 * be NULL for preflight, in which case capacity is ignored. Every failure
 * preserves both the supplied output buffer and length. info may be NULL.
 */
ScriptConversionStatus ScriptNumeric_FormatInteger(uint64_t magnitude, int negative,
                                                   char *output, size_t capacity,
                                                   size_t *length,
                                                   ScriptConversionInfo *info);
ScriptConversionStatus ScriptNumeric_FormatDecimal(double value, char *output,
                                                   size_t capacity, size_t *length,
                                                   ScriptConversionInfo *info);

/*
 * Damon V. Caskey
 * 2026-12-05
 * The binary32 counterpart uses the same complete-token grammar, exact
 * rational rounding, output atomicity and notation policy. Text which
 * rounds to the maximum finite float is accepted, just as for binary64;
 * text which rounds to infinity or nonzero text rounding to zero rejects.
 * Formatting produces the shortest decimal which round-trips to the input
 * binary32 bits (up to nine significant digits), not its widened double.
 */
ScriptConversionStatus ScriptNumeric_ParseFloat(const char *text, size_t length,
                                                float *output,
                                                ScriptConversionInfo *info);
ScriptConversionStatus ScriptNumeric_FormatFloat(float value, char *output,
                                                 size_t capacity, size_t *length,
                                                 ScriptConversionInfo *info);

#endif
