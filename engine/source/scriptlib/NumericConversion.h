/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c) OpenBOR Team
 */

#ifndef OPENBOR_NUMERIC_CONVERSION_H
#define OPENBOR_NUMERIC_CONVERSION_H

#include <stddef.h>
#include <stdint.h>

/*
 * Damon V. Caskey
 * 2026-12-03
 *
 * Report the result of a conversion before publishing it. These are mutually
 * exclusive outcomes, not bit flags. Scripts use the exported names and must
 * explicitly choose which accepted outcomes suit their own input field.
 */
typedef enum ScriptConversionStatus
{
    CONVERSION_EXACT = 0,
    CONVERSION_ROUNDED,
    CONVERSION_TRUNCATED,
    CONVERSION_WRAPPED,
    CONVERSION_REJECTED_FORMAT,
    CONVERSION_REJECTED_RANGE,
    CONVERSION_REJECTED_NONFINITE,
    CONVERSION_REJECTED_TYPE,
    /* Appended to preserve every existing script-visible status value. */
    CONVERSION_REJECTED_RESOURCE,
    CONVERSION_CLAMPED
} ScriptConversionStatus;

#define SCRIPT_CONVERSION_NO_OFFSET SIZE_MAX

typedef struct ScriptConversionInfo
{
    ScriptConversionStatus status;
    /* Zero-based byte position in the original input; SIZE_MAX for no text
     * position. Diagnostic messages display a one-based position. */
    size_t offset;
    /* Static explanatory text. Reporting must not allocate or own this. */
    const char *reason;
} ScriptConversionInfo;

static inline int ScriptConversion_IsAccepted(ScriptConversionStatus status)
{
    return status == CONVERSION_EXACT || status == CONVERSION_ROUNDED ||
           status == CONVERSION_TRUNCATED || status == CONVERSION_WRAPPED ||
           status == CONVERSION_CLAMPED;
}

#endif
