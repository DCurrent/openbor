/*
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Exercise production position/velocity switch cases, handle validation, and
 * the complete tossentity function. Only unrelated string mapping and native
 * toss physics are observers; conversion and publication code is extracted.
 */
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "scriptcommon.h"
#include "NativeFloat.h"

enum
{
    LEGACY_ARGUMENT_COUNT = 5,
    LEGACY_FIRST_COMPONENT = 2,
    LEGACY_VECTOR_COMPONENTS = 3,
    LEGACY_FATAL_EXIT = 95,
    LEGACY_MUTATED_FAILURE_EXIT = 96,
    LEGACY_UNEXPECTED_RETURN_EXIT = 97,
    LEGACY_DIAGNOSTIC_SIZE = 4096
};

static unsigned checks, accepted, rejected, fatal_cases;
static unsigned toss_calls;
static uint32_t tossed_height;
static entity actor, expected_actor;
static ScriptVariant result, previous_result;
static int fatal_pending;
static unsigned previous_toss_calls;

#define CHECK(condition) do { \
    ++checks; \
    if(!(condition)) \
    { \
        fprintf(stderr, "Legacy native float failure at %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        abort(); \
    } \
} while(0)
#define NATIVE_FLOAT_TEST_CHECK(condition, label) do { (void)(label); CHECK(condition); } while(0)
#include "native_float_test_environment.h"

/*
 * Function: borShutdown
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Observe production fatal diagnostics before any rejected write.
 * Parameters: status and format are supplied by the production numeric guard.
 * Returns: Never; a child exit communicates whether all prior state survived.
 */
void borShutdown(int status, const char *format, ...)
{
    va_list arguments;
    (void)status;
    va_start(arguments, format);
    vfprintf(stderr, format, arguments);
    va_end(arguments);
    if(!fatal_pending || memcmp(&actor, &expected_actor, sizeof(actor)) != 0 ||
       memcmp(&result, &previous_result, sizeof(result)) != 0 || toss_calls != previous_toss_calls)
    {
        _exit(LEGACY_MUTATED_FAILURE_EXIT);
    }
    _exit(LEGACY_FATAL_EXIT);
}

/*
 * Function: __wrap_checkAlloc
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Retain production allocation checks without linking game startup.
 * Parameters: pointer is the newly allocated block; other arguments identify it.
 * Returns: The original non-null allocation.
 */
void *__wrap_checkAlloc(void *pointer, size_t size, const char *function,
    const char *file, int line)
{
    (void)size; (void)function; (void)file; (void)line;
    CHECK(pointer != NULL);
    return pointer;
}

/*
 * Function: mapstrings_entityproperty
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Observe the already numeric property selector used by this fixture.
 * Parameters: arguments contains the production property enum; count is unused.
 * Returns: One; no string lookup or selector substitution is needed.
 */
int mapstrings_entityproperty(ScriptVariant **arguments, int count)
{
    (void)count;
    CHECK(arguments[1]->vt == VT_INTEGER);
    return 1;
}

/*
 * Function: toss
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Observe the native effect boundary without executing native physics.
 * Parameters: object is the target; lift is the exact converted float argument.
 * Returns: Nothing; only the call count and argument representation are recorded.
 */
void toss(entity *object, float lift)
{
    /* The returned success variant must still be unpublished when effect
     * dispatch begins. Actual physics has its separate numeric-scope tests. */
    CHECK(object == &actor);
    CHECK(memcmp(&result, &previous_result, sizeof(result)) == 0);
    memcpy(&tossed_height, &lift, sizeof(tossed_height));
    ++toss_calls;
}

#include "legacy_native_float.inc"

typedef struct s_legacy_float_vector
{
    uint64_t decimal;
    uint32_t native;
} s_legacy_float_vector;

static const s_legacy_float_vector vectors[] = {
    {UINT64_C(0x0000000000000000), UINT32_C(0x00000000)},
    {UINT64_C(0x8000000000000000), UINT32_C(0x80000000)},
    {UINT64_C(0x3ff0000010000000), UINT32_C(0x3f800000)},
    {UINT64_C(0x3ff0000010000001), UINT32_C(0x3f800001)},
    {UINT64_C(0x3ff0000030000000), UINT32_C(0x3f800002)},
    {UINT64_C(0x36a0000000000000), UINT32_C(0x00000001)},
    {UINT64_C(0xb6a0000000000000), UINT32_C(0x80000001)},
    {UINT64_C(0x3690000000000000), UINT32_C(0x00000000)},
    {UINT64_C(0xb690000000000000), UINT32_C(0x80000000)},
    {UINT64_C(0x3690000000000001), UINT32_C(0x00000001)},
    {UINT64_C(0x3810000000000000), UINT32_C(0x00800000)},
    {UINT64_C(0x47efffffe0000000), UINT32_C(0x7f7fffff)},
    {UINT64_C(0xc7efffffe0000000), UINT32_C(0xff7fffff)}
};

/*
 * Function: dc_legacy_initialize
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Start each case with unmistakable entity and return-value contents.
 * Parameters: arguments and pointers receive a complete valid call skeleton.
 * Returns: Nothing; saved images support whole-object publication checks.
 */
static void dc_legacy_initialize(ScriptVariant arguments[LEGACY_ARGUMENT_COUNT],
    ScriptVariant *pointers[LEGACY_ARGUMENT_COUNT])
{
    static const uint32_t seed[] = {
        UINT32_C(0x41000000), UINT32_C(0x41800000), UINT32_C(0x42000000)
    };
    size_t index;

    /* Avoid floating operations even while preparing a hostile-environment test. */
    memset(&actor, 0, sizeof(actor));
    actor.meta_tag = 123;
    memcpy(&actor.position.x, &seed[0], sizeof(seed[0]));
    memcpy(&actor.position.z, &seed[1], sizeof(seed[1]));
    memcpy(&actor.position.y, &seed[2], sizeof(seed[2]));
    memcpy(&actor.velocity, &actor.position, sizeof(actor.velocity));
    memcpy(&expected_actor, &actor, sizeof(actor));
    memset(arguments, 0, sizeof(*arguments) * LEGACY_ARGUMENT_COUNT);
    for(index = 0; index < LEGACY_ARGUMENT_COUNT; ++index)
    {
        pointers[index] = &arguments[index];
    }
    arguments[0].vt = VT_PTR;
    arguments[0].ptrVal = &actor;
    arguments[1].vt = VT_INTEGER;
    result.vt = VT_INTEGER64;
    result.llVal = INT64_C(0x123456789abcdef);
    memcpy(&previous_result, &result, sizeof(result));
    previous_toss_calls = toss_calls;
}

/*
 * Function: dc_legacy_set_decimal
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Install exact decimal argument bits without a host conversion.
 * Parameters: value is the destination variant; bits is the intended encoding.
 * Returns: Nothing; only the type and decimal representation change.
 */
static void dc_legacy_set_decimal(ScriptVariant *value, uint64_t bits)
{
    value->vt = VT_DECIMAL;
    memcpy(&value->dblVal, &bits, sizeof(bits));
}

/*
 * Function: dc_legacy_property_cases
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Verify native position/velocity publication and omitted components.
 * Parameters: None.
 * Returns: Nothing; each accepted call is compared with an exact full entity image.
 */
static void dc_legacy_property_cases(void)
{
    static const int properties[] = {_ep_position, _ep_velocity, _ep_x, _ep_z, _ep_y, _ep_a};
    size_t property_index, vector_index;
    s_native_float_test_environment environment = dc_native_float_test_environment();

    for(property_index = 0; property_index < sizeof(properties) / sizeof(properties[0]); ++property_index)
    {
        for(vector_index = 0; vector_index < sizeof(vectors) / sizeof(vectors[0]); ++vector_index)
        {
            int components;
            int vector_property = property_index < 2;
            for(components = 1; components <= (vector_property ? LEGACY_VECTOR_COMPONENTS : 1); ++components)
            {
                ScriptVariant arguments[LEGACY_ARGUMENT_COUNT], *pointers[LEGACY_ARGUMENT_COUNT], *output = &result;
                float *destinations[LEGACY_VECTOR_COMPONENTS];
                int component;
                dc_legacy_initialize(arguments, pointers);
                arguments[1].lVal = properties[property_index];
                destinations[0] = properties[property_index] == _ep_velocity ? &expected_actor.velocity.x : &expected_actor.position.x;
                destinations[1] = properties[property_index] == _ep_velocity ? &expected_actor.velocity.z : &expected_actor.position.z;
                destinations[2] = properties[property_index] == _ep_velocity ? &expected_actor.velocity.y : &expected_actor.position.y;
                if(properties[property_index] == _ep_z)
                {
                    destinations[0] = &expected_actor.position.z;
                }
                if(properties[property_index] == _ep_y || properties[property_index] == _ep_a)
                {
                    destinations[0] = &expected_actor.position.y;
                }
                for(component = 0; component < components; ++component)
                {
                    const s_legacy_float_vector *vector = &vectors[(vector_index + (size_t)component) % (sizeof(vectors) / sizeof(vectors[0]))];
                    dc_legacy_set_decimal(&arguments[LEGACY_FIRST_COMPONENT + component], vector->decimal);
                    memcpy(destinations[component], &vector->native, sizeof(vector->native));
                }
                CHECK(openbor_changeentityproperty(pointers, &output, LEGACY_FIRST_COMPONENT + components) == S_OK);
                CHECK(output == NULL);
                CHECK(memcmp(&actor, &expected_actor, sizeof(actor)) == 0);
                CHECK(memcmp(&result, &previous_result, sizeof(result)) == 0);
                dc_native_float_test_environment_unchanged(environment);
                ++accepted;
            }
        }
    }
}

/*
 * Function: dc_legacy_toss_cases
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Verify default zeros, argument order, and toss result publication.
 * Parameters: None.
 * Returns: Nothing; the native observer receives only validated encodings.
 */
static void dc_legacy_toss_cases(void)
{
    size_t vector_index;
    s_native_float_test_environment environment = dc_native_float_test_environment();
    for(vector_index = 0; vector_index < sizeof(vectors) / sizeof(vectors[0]); ++vector_index)
    {
        int components;
        for(components = 0; components <= LEGACY_VECTOR_COMPONENTS; ++components)
        {
            ScriptVariant arguments[LEGACY_ARGUMENT_COUNT], *pointers[LEGACY_ARGUMENT_COUNT], *output = &result;
            uint32_t expected[LEGACY_VECTOR_COMPONENTS] = {0};
            int component;
            dc_legacy_initialize(arguments, pointers);
            for(component = 0; component < components; ++component)
            {
                const s_legacy_float_vector *vector = &vectors[(vector_index + (size_t)component) % (sizeof(vectors) / sizeof(vectors[0]))];
                dc_legacy_set_decimal(&arguments[component + 1], vector->decimal);
                expected[component] = vector->native;
            }
            memcpy(&expected_actor.velocity.x, &expected[1], sizeof(expected[1]));
            memcpy(&expected_actor.velocity.z, &expected[2], sizeof(expected[2]));
            CHECK(openbor_tossentity(pointers, &output, components + 1) == S_OK);
            CHECK(output == &result && result.vt == VT_INTEGER && result.lVal == 1);
            CHECK(memcmp(&actor, &expected_actor, sizeof(actor)) == 0);
            CHECK(toss_calls == previous_toss_calls + 1 && tossed_height == expected[0]);
            dc_native_float_test_environment_unchanged(environment);
            ++accepted;
        }
    }
}

/*
 * Function: dc_legacy_integer_route
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Preserve the legacy two-stage rounding of a large integer input.
 * Parameters: None.
 * Returns: Nothing; position and toss both retain integer-to-decimal promotion.
 */
static void dc_legacy_integer_route(void)
{
    ScriptVariant arguments[LEGACY_ARGUMENT_COUNT], *pointers[LEGACY_ARGUMENT_COUNT], *output = &result;
    uint32_t expected_bits = UINT32_C(0x5f000000), zero_bits = 0;
    s_native_float_test_environment environment = dc_native_float_test_environment();

    /* This is one integer unit above a float halfway point. The established
     * decimal promotion first removes that unit, making the float tie even. */
    dc_legacy_initialize(arguments, pointers);
    arguments[1].lVal = _ep_x;
    arguments[2].vt = VT_UINTEGER64;
    arguments[2].ullVal = UINT64_C(0x8000008000000001);
    memcpy(&expected_actor.position.x, &expected_bits, sizeof(expected_bits));
    CHECK(openbor_changeentityproperty(pointers, &output, 3) == S_OK);
    CHECK(output == NULL && memcmp(&actor, &expected_actor, sizeof(actor)) == 0);
    CHECK(memcmp(&result, &previous_result, sizeof(result)) == 0);
    ++accepted;

    dc_legacy_initialize(arguments, pointers);
    output = &result;
    arguments[1].lVal = 0;
    arguments[2].vt = VT_UINTEGER64;
    arguments[2].ullVal = UINT64_C(0x8000008000000001);
    memcpy(&expected_actor.velocity.x, &expected_bits, sizeof(expected_bits));
    memcpy(&expected_actor.velocity.z, &zero_bits, sizeof(zero_bits));
    CHECK(openbor_tossentity(pointers, &output, 3) == S_OK);
    CHECK(output == &result && result.vt == VT_INTEGER && result.lVal == 1);
    CHECK(memcmp(&actor, &expected_actor, sizeof(actor)) == 0);
    CHECK(toss_calls == previous_toss_calls + 1 && tossed_height == 0);
    dc_native_float_test_environment_unchanged(environment);
    ++accepted;
}

/*
 * Function: dc_legacy_rejections
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Reject invalid later components without partial native or result writes.
 * Parameters: None.
 * Returns: Nothing; failure images include every entity byte and effect count.
 */
static void dc_legacy_rejections(void)
{
    int operation, component;
    s_native_float_test_environment environment = dc_native_float_test_environment();
    for(operation = 0; operation < 3; ++operation)
    {
        for(component = 0; component < LEGACY_VECTOR_COMPONENTS; ++component)
        {
            ScriptVariant arguments[LEGACY_ARGUMENT_COUNT], *pointers[LEGACY_ARGUMENT_COUNT], *output = &result;
            int first = operation == 2 ? 1 : LEGACY_FIRST_COMPONENT;
            int index;
            dc_legacy_initialize(arguments, pointers);
            arguments[1].lVal = operation == 0 ? _ep_position : _ep_velocity;
            for(index = 0; index < LEGACY_VECTOR_COMPONENTS; ++index)
            {
                dc_legacy_set_decimal(&arguments[first + index], vectors[index + 2].decimal);
            }
            arguments[first + component].vt = VT_PTR;
            arguments[first + component].ptrVal = &actor;
            CHECK((operation == 2 ? openbor_tossentity(pointers, &output, 4)
                : openbor_changeentityproperty(pointers, &output, 5)) == E_FAIL);
            CHECK(output == NULL);
            CHECK(memcmp(&actor, &expected_actor, sizeof(actor)) == 0);
            CHECK(memcmp(&result, &previous_result, sizeof(result)) == 0);
            CHECK(toss_calls == previous_toss_calls);
            dc_native_float_test_environment_unchanged(environment);
            ++rejected;
        }
    }
}

/*
 * Function: dc_legacy_fatal_cases
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Prove out-of-range and nonfinite late components fail before publication.
 * Parameters: None; child processes inherit the current floating environment.
 * Returns: Nothing; diagnostics must identify the failing operation/component.
 */
static void dc_legacy_fatal_cases(void)
{
    static const uint64_t invalid[] = {UINT64_C(0x47efffffe0000001), UINT64_C(0x7ff0000000000001)};
    int operation;
    size_t invalid_index;
    for(operation = 0; operation < 3; ++operation)
    {
        for(invalid_index = 0; invalid_index < sizeof(invalid) / sizeof(invalid[0]); ++invalid_index)
        {
            int channels[2], status;
            pid_t child;
            char diagnostic[LEGACY_DIAGNOSTIC_SIZE];
            size_t used = 0;
            ssize_t count;
            CHECK(pipe(channels) == 0 && fflush(NULL) == 0);
            child = fork();
            CHECK(child >= 0);
            if(child == 0)
            {
                ScriptVariant arguments[LEGACY_ARGUMENT_COUNT], *pointers[LEGACY_ARGUMENT_COUNT], *output = &result;
                int first = operation == 2 ? 1 : LEGACY_FIRST_COMPONENT;
                int component;
                dc_legacy_initialize(arguments, pointers);
                arguments[1].lVal = operation == 0 ? _ep_position : _ep_velocity;
                for(component = 0; component < LEGACY_VECTOR_COMPONENTS; ++component)
                {
                    dc_legacy_set_decimal(&arguments[first + component], vectors[component + 2].decimal);
                }
                dc_legacy_set_decimal(&arguments[first + 2], invalid[invalid_index]);
                fatal_pending = 1;
                close(channels[0]);
                CHECK(dup2(channels[1], STDERR_FILENO) >= 0);
                close(channels[1]);
                if(operation == 2)
                {
                    openbor_tossentity(pointers, &output, 4);
                }
                else
                {
                    openbor_changeentityproperty(pointers, &output, 5);
                }
                _exit(LEGACY_UNEXPECTED_RETURN_EXIT);
            }
            close(channels[1]);
            while((count = read(channels[0], diagnostic + used, sizeof(diagnostic) - used - 1)) > 0)
            {
                used += (size_t)count;
                CHECK(used < sizeof(diagnostic) - 1);
            }
            diagnostic[used] = '\0';
            CHECK(count == 0 && close(channels[0]) == 0);
            CHECK(waitpid(child, &status, 0) == child);
            CHECK(WIFEXITED(status) && WEXITSTATUS(status) == LEGACY_FATAL_EXIT);
            CHECK(strstr(diagnostic, operation == 2 ? "tossentity speedz" : operation == 0
                ? "changeentityproperty position.y" : "changeentityproperty velocity.y"));
            ++fatal_cases;
        }
    }
}

/*
 * Function: dc_legacy_handle_cases
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Validate entity tags without granting another reference kind access.
 * Parameters: None.
 * Returns: Nothing; nonpointer, malformed, and retired handles leave state intact.
 */
static void dc_legacy_handle_cases(void)
{
    ScriptVariant arguments[LEGACY_ARGUMENT_COUNT], *pointers[LEGACY_ARGUMENT_COUNT], *output = &result;
    ScriptVariant retained = {0};
    int index;
    dc_legacy_initialize(arguments, pointers);
    CHECK(entity_pool_reserve(1));
    CHECK(entity_pool_set(0, &actor));
    CHECK(entity_pool_begin_lifetime(0, &actor, 17));
    CHECK(ScriptVariant_SetEntity(&retained, &actor) == S_OK);
    memcpy(&arguments[0], &retained, sizeof(retained));
    {
        uint32_t zero_bits = 0;
        memcpy(&expected_actor.velocity.x, &zero_bits, sizeof(zero_bits));
        memcpy(&expected_actor.velocity.z, &zero_bits, sizeof(zero_bits));
    }
    CHECK(openbor_tossentity(pointers, &output, 1) == S_OK);
    CHECK(output == &result && result.vt == VT_INTEGER && result.lVal == 1);
    CHECK(memcmp(&actor, &expected_actor, sizeof(actor)) == 0);
    CHECK(toss_calls == previous_toss_calls + 1 && tossed_height == 0);
    ++accepted;
    entity_pool_end_lifetime(0, &actor);
    for(index = 0; index < 4; ++index)
    {
        dc_legacy_initialize(arguments, pointers);
        output = &result;
        if(index == 0)
        {
            arguments[0].vt = VT_INTEGER64;
        }
        else if(index == 1)
        {
            arguments[0].reference_kind = SCRIPT_REFERENCE_VARLIST;
        }
        else if(index == 2)
        {
            memcpy(&arguments[0], &retained, sizeof(retained));
        }
        else
        {
            arguments[0].ptrVal = NULL;
        }
        CHECK(openbor_tossentity(pointers, &output, 1) == E_FAIL);
        CHECK(output == NULL && toss_calls == previous_toss_calls);
        CHECK(memcmp(&actor, &expected_actor, sizeof(actor)) == 0);
        CHECK(memcmp(&result, &previous_result, sizeof(result)) == 0);
        ++rejected;
    }
    entity_pool_reset();
}

/*
 * Function: dc_legacy_environment
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Run the complete legacy conversion workflow under one host setting.
 * Parameters: None.
 * Returns: Nothing; repeated settings must produce the same native state bits.
 */
static void dc_legacy_environment(void)
{
    dc_legacy_property_cases();
    dc_legacy_toss_cases();
    dc_legacy_integer_route();
    dc_legacy_rejections();
    dc_legacy_fatal_cases();
    dc_legacy_handle_cases();
}

/*
 * Function: main
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Run production legacy native-float regression coverage.
 * Parameters: None.
 * Returns: Zero after all representation, atomicity, and handle checks pass.
 */
int main(void)
{
    unsigned environments = dc_native_float_test_visit_environments(dc_legacy_environment);
    CHECK(fatal_cases == environments * 6);
    StrCache_Clear();
    printf("Legacy native float checks passed: %u accepted, %u rejected, %u fatal guards, %u checks, %u environments.\n",
        accepted, rejected, fatal_cases, checks, environments);
    return 0;
}
