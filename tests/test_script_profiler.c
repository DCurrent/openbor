/* Damon V. Caskey - 2026-12-05. Portable creator diagnostic regression. */
#include "ScriptProfiler.h"
#include <assert.h>
#include <errno.h>
#include <fenv.h>
#include <stdio.h>
#include <string.h>

static unsigned checks, messages;
static char last_message[512];
#define CHECK(expression) do { assert(expression); ++checks; } while(0)

static void capture_message(const char *message)
{
    ++messages;
    snprintf(last_message, sizeof(last_message), "%s", message);
    /* A log sink may itself use script APIs and alter its floating controls. */
    ScriptProfiler_LogBits("recursive", UINT64_C(0x3ff0000000000000), 64);
    (void)fesetround(FE_UPWARD);
    (void)feraiseexcept(FE_INVALID);
    errno = ERANGE;
}

#define SCRIPT_PROFILER_WRITE_LINE(message) capture_message(message)
#include "ScriptProfiler.inc"

int main(void)
{
    const char *valid[] = {"NONE", "Float_Carrier", "all", "float_carrier"};
    const char *invalid[] = {"float_carrier", "unknown"};
    const char *null_token[] = {NULL};
    const char *empty_token[] = {""};
    const char *none[] = {"none"};
    const char *outer, *inner;
    const int rounding_modes[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    const uint64_t bits64[] = {UINT64_C(0x3ff4000000000000), UINT64_C(0x8000000000000000),
        UINT64_C(1), UINT64_C(0x7ff0000000000001), UINT64_C(0x7ff0000000000000)};
    const uint64_t bits32[] = {UINT64_C(0x3fa00000), UINT64_C(0x80000000),
        UINT64_C(1), UINT64_C(0x7f800001), UINT64_C(0x7f800000)};
    uint32_t mask = UINT32_C(0xa5a5a5a5);
    size_t bad = 0, mode, index;
    fenv_t initial;

    CHECK(script_profiler_mask == SCRIPT_PROFILER_NONE);
    CHECK(ScriptProfiler_ParseMask(valid, 4, &mask, &bad));
    CHECK(mask == SCRIPT_PROFILER_FLOAT_CARRIER && bad == SIZE_MAX);
    CHECK(!ScriptProfiler_ParseMask(invalid, 2, &mask, &bad));
    CHECK(mask == SCRIPT_PROFILER_FLOAT_CARRIER && bad == 1);
    CHECK(!ScriptProfiler_ParseMask(null_token, 1, &mask, &bad) && bad == 0);
    CHECK(!ScriptProfiler_ParseMask(empty_token, 1, &mask, &bad) && bad == 0);
    CHECK(!ScriptProfiler_ParseMask(valid, 0, &mask, &bad) && bad == SIZE_MAX);
    CHECK(!ScriptProfiler_ParseMask(NULL, 1, &mask, &bad));
    CHECK(!ScriptProfiler_ParseMask(valid, 1, NULL, &bad));
    CHECK(ScriptProfiler_SetMask(mask));
    CHECK(!ScriptProfiler_SetMask(UINT64_C(0x100000000)));
    CHECK(!ScriptProfiler_SetMask(UINT64_MAX));
    CHECK(!ScriptProfiler_SetMask(2));
    CHECK(script_profiler_mask == SCRIPT_PROFILER_FLOAT_CARRIER);
    CHECK(ScriptProfiler_ParseMask(none, 1, &mask, NULL) && mask == 0);
    CHECK(ScriptProfiler_SetMask(mask));
    ScriptProfiler_LogBits("disabled", bits64[0], 64);
    CHECK(messages == 0);
    CHECK(ScriptProfiler_SetMask(SCRIPT_PROFILER_FLOAT_CARRIER));
    outer = ScriptProfiler_SetContext("parent.c");
    inner = ScriptProfiler_SetContext("child.c");
    CHECK(outer == NULL && strcmp(inner, "parent.c") == 0);
    ScriptProfiler_LogBits("*", bits32[0], 32);
    CHECK(messages == 1 && strstr(last_message, "child.c") != NULL);
    CHECK(strstr(last_message, "VT_DECIMAL=1.25 storage=binary32 bits=0x3fa00000") != NULL);
    ScriptProfiler_SetContext(inner);
    ScriptProfiler_LogBits("+", bits64[0], 64);
    CHECK(messages == 2 && strstr(last_message, "parent.c") != NULL);
    CHECK(strstr(last_message, "VT_DECIMAL=1.25 storage=binary64 bits=0x3ff4000000000000") != NULL);
    ScriptProfiler_SetContext(outer);
    ScriptProfiler_LogBits("invalid width", 0, 16);
    CHECK(messages == 2);
    CHECK(fegetenv(&initial) == 0);
    for(mode = 0; mode < sizeof(rounding_modes)/sizeof(rounding_modes[0]); ++mode)
    {
        CHECK(fesetround(rounding_modes[mode]) == 0);
        for(index = 0; index < sizeof(bits32)/sizeof(bits32[0]); ++index)
        {
            unsigned width;
            for(width = 32; width <= 64; width += 32)
            {
                unsigned before = messages;
                CHECK(feclearexcept(FE_ALL_EXCEPT) == 0);
                CHECK(feraiseexcept(FE_DIVBYZERO) == 0);
                errno = EDOM;
                ScriptProfiler_LogBits("read\nvalue", width == 32 ? bits32[index] : bits64[index], width);
                CHECK(messages == before + 1);
                CHECK(errno == EDOM);
                CHECK(fegetround() == rounding_modes[mode]);
                CHECK(fetestexcept(FE_ALL_EXCEPT) == FE_DIVBYZERO);
                CHECK(strstr(last_message, "<no active script>") != NULL);
                CHECK(strstr(last_message, "read?value") != NULL);
                if(index >= 3)
                {
                    CHECK(strstr(last_message, "<nonfinite or unformattable>") != NULL);
                }
                if(index == 1)
                {
                    CHECK(strstr(last_message, "VT_DECIMAL=-0 ") != NULL);
                }
            }
        }
    }
    CHECK(fesetenv(&initial) == 0);
    printf("Script profiler: %u checks passed.\n", checks);
    return 0;
}
