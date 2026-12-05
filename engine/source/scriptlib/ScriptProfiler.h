/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for details.
 *
 * Damon V. Caskey
 * 2026-12-05
 * Creator-controlled script diagnostics, separate from performance profiling.
 */
#ifndef OPENBOR_SCRIPT_PROFILER_H
#define OPENBOR_SCRIPT_PROFILER_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef enum ScriptProfilerFlags
{
    SCRIPT_PROFILER_NONE = 0,
    SCRIPT_PROFILER_FLOAT_CARRIER = (1U << 0),
    SCRIPT_PROFILER_ALL = SCRIPT_PROFILER_FLOAT_CARRIER
} ScriptProfilerFlags;

/* This mask is script-visible gameplay state. World checkpoints restore it. */
extern uint32_t script_profiler_mask;

/* Reject unsupported bits without modifying the current mask. */
bool ScriptProfiler_SetMask(uint64_t mask);

/* Resolve a whole directive before publishing any change. On failure, leave
 * output unchanged. bad_token, when provided, is the zero-based token index,
 * or SIZE_MAX when no token can be identified. Names are ASCII case-insensitive. */
bool ScriptProfiler_ParseMask(const char *const *tokens, size_t count,
    uint32_t *output, size_t *bad_token);

/* Borrow the active interpreter's name for the duration of its execution.
 * Always restore the returned name, including on failed and nested calls. */
const char *ScriptProfiler_SetContext(const char *script_name);

/* Record an already initialized real carrier. The width is explicit so that
 * a diagnostic cannot misrepresent the pre-migration binary64 carrier as a
 * binary32 value. Logging preserves errno and the floating environment. */
void ScriptProfiler_LogBits(const char *operation, uint64_t bits, unsigned width);

#endif
