/*
 * Damon V. Caskey
 * 2026-12-05
 *
 * Keep the diagnostic state in the ScriptVariant translation unit, alongside
 * its consumers. Standalone script hosts already link that unit. This core
 * is also included by the portable regression fixture with an alternate log
 * sink; it has no dependency on engine globals or VM internals.
 */
#include "ScriptProfiler.h"
#include "NumericText.h"
#include <errno.h>
#include <fenv.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#ifndef SCRIPT_PROFILER_WRITE_LINE
#define SCRIPT_PROFILER_WRITE_LINE(line) printf("%s", (line))
#endif

uint32_t script_profiler_mask = SCRIPT_PROFILER_NONE;
static const char *script_profiler_context;
static bool script_profiler_logging;

bool ScriptProfiler_SetMask(uint64_t mask)
{
    if(mask & ~(uint64_t)SCRIPT_PROFILER_ALL)
    {
        return false;
    }
    script_profiler_mask = (uint32_t)mask;
    return true;
}

static bool script_profiler_word_equal(const char *token, const char *name)
{
    if(!token)
    {
        return false;
    }
    while(*token && *name)
    {
        unsigned char character = (unsigned char)*token++;
        if(character >= 'A' && character <= 'Z')
        {
            character += 'a' - 'A';
        }
        if(character != (unsigned char)*name++)
        {
            return false;
        }
    }
    return !*token && !*name;
}

bool ScriptProfiler_ParseMask(const char *const *tokens, size_t count,
    uint32_t *output, size_t *bad_token)
{
    size_t index;
    uint32_t mask = SCRIPT_PROFILER_NONE;

    if(bad_token)
    {
        *bad_token = SIZE_MAX;
    }
    if(!tokens || !count || !output)
    {
        return false;
    }
    for(index = 0; index < count; ++index)
    {
        const char *token = tokens[index];
        if(script_profiler_word_equal(token, "float_carrier"))
        {
            mask |= SCRIPT_PROFILER_FLOAT_CARRIER;
        }
        else if(script_profiler_word_equal(token, "all"))
        {
            mask |= SCRIPT_PROFILER_ALL;
        }
        else if(!script_profiler_word_equal(token, "none"))
        {
            if(bad_token)
            {
                *bad_token = index;
            }
            return false;
        }
    }
    *output = mask;
    return true;
}

const char *ScriptProfiler_SetContext(const char *script_name)
{
    const char *previous = script_profiler_context;
    script_profiler_context = script_name;
    return previous;
}

/* Keep a single log record on one physical line even for an unusual name. */
static void script_profiler_label(char *output, size_t size, const char *input)
{
    size_t index = 0;
    if(input)
    {
        while(index + 1 < size && input[index])
        {
            unsigned char character = (unsigned char)input[index];
            output[index++] = character < 32 || character == 127 ? '?' : (char)character;
        }
    }
    output[index] = '\0';
}

void ScriptProfiler_LogBits(const char *operation, uint64_t bits, unsigned width)
{
    fenv_t original_environment, held_environment;
    int original_errno;
    char value[SCRIPT_NUMERIC_FORMAT_BUFFER_LENGTH];
    char name[129], operation_name[65], message[384];
    ScriptConversionStatus status;

    if(!(script_profiler_mask & SCRIPT_PROFILER_FLOAT_CARRIER) ||
        script_profiler_logging || (width != 32 && width != 64))
    {
        return;
    }

    /* The diagnostic must never evaluate a signaling NaN or perturb its
     * caller's rounding, exception status, or errno, even through the sink. */
    original_errno = errno;
    if(fegetenv(&original_environment) != 0)
    {
        errno = original_errno;
        return;
    }
    if(feholdexcept(&held_environment) != 0)
    {
        (void)fesetenv(&original_environment);
        errno = original_errno;
        return;
    }
    script_profiler_logging = true;
    script_profiler_label(name, sizeof(name), script_profiler_context ?
        script_profiler_context : "<no active script>");
    script_profiler_label(operation_name, sizeof(operation_name), operation);

    if(width == 32)
    {
        uint32_t float_bits = (uint32_t)bits;
        float number;
        bits = float_bits;
        if((float_bits & UINT32_C(0x7f800000)) == UINT32_C(0x7f800000))
        {
            status = CONVERSION_REJECTED_NONFINITE;
        }
        else
        {
            memcpy(&number, &float_bits, sizeof(number));
            status = ScriptNumeric_FormatFloat(number, value, sizeof(value), NULL, NULL);
        }
    }
    else
    {
        double number;
        if((bits & UINT64_C(0x7ff0000000000000)) == UINT64_C(0x7ff0000000000000))
        {
            status = CONVERSION_REJECTED_NONFINITE;
        }
        else
        {
            memcpy(&number, &bits, sizeof(number));
            status = ScriptNumeric_FormatDecimal(number, value, sizeof(value), NULL, NULL);
        }
    }
    if(!ScriptConversion_IsAccepted(status))
    {
        memcpy(value, "<nonfinite or unformattable>", sizeof("<nonfinite or unformattable>"));
    }
    snprintf(message, sizeof(message),
        "[script profiler] category=float_carrier script='%s' operation='%s' "
        "VT_DECIMAL=%s storage=binary%u bits=0x%0*" PRIx64 "\n",
        name, operation_name, value, width, (int)(width / 4), bits);
    SCRIPT_PROFILER_WRITE_LINE(message);
    script_profiler_logging = false;
    (void)fesetenv(&original_environment);
    errno = original_errno;
}

#undef SCRIPT_PROFILER_WRITE_LINE
