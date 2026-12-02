/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Keep explicit node identities and states exact through script variables.
 * Legacy rand()/srand() retain their separate signed result/seed contract.
 */
#include "random.h"

#include <stdio.h>

static int random_script_arguments(ScriptVariant **arguments,
    ScriptVariant **result, int count, int expected)
{
    int index;

    if(!result || !*result || count != expected || !arguments)
    {
        return 0;
    }
    for(index = 0; index < count; ++index)
    {
        if(!arguments[index])
        {
            return 0;
        }
    }
    return 1;
}

/*
 * Damon V. Caskey - 2026-12-02
 * Node identities and seed/state arguments must be nonnegative exact integers.
 * Keep that API domain separate from C's signed-to-unsigned modulo conversion:
 * accepting a negative signed value here could select an unintended identity.
 * Decimal conversion can also truncate or lose precision, so reject it first.
 */
static int random_script_unsigned_argument(ScriptVariant *argument,
    uint64_t *value)
{
    if(!argument || (argument->vt != VT_INTEGER &&
       argument->vt != VT_INTEGER64 && argument->vt != VT_UINTEGER64))
    {
        return 0;
    }
    return SUCCEEDED(ScriptVariant_NonnegativeUnsigned64Value(argument, value));
}

static HRESULT random_script_failure(ScriptVariant **result,
    const char *function)
{
    printf("\nScript error: %s. Invalid random node or argument.\n", function);
    if(result)
    {
        *result = NULL;
    }
    return E_FAIL;
}

static HRESULT random_script_unsigned(ScriptVariant *result, uint64_t value)
{
    ScriptVariant_ChangeType(result, VT_UINTEGER64);
    result->ullVal = value;
    return S_OK;
}

static HRESULT random_script_boolean(ScriptVariant *result, int value)
{
    ScriptVariant_ChangeType(result, VT_INTEGER);
    result->lVal = value ? 1 : 0;
    return S_OK;
}

HRESULT openbor_random_node_create(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    uint64_t state;

    if(!random_script_arguments(varlist, pretvar, paramCount, 1) ||
       !random_script_unsigned_argument(varlist[0], &state))
    {
        return random_script_failure(pretvar, "random_node_create(seed)");
    }
    return random_script_unsigned(*pretvar, random_node_create(state));
}

HRESULT openbor_random_node_destroy(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    uint64_t identity;

    if(!random_script_arguments(varlist, pretvar, paramCount, 1) ||
       !random_script_unsigned_argument(varlist[0], &identity))
    {
        return random_script_failure(pretvar, "random_node_destroy(id)");
    }
    return random_script_boolean(*pretvar, random_node_destroy(identity));
}

HRESULT openbor_random_node_next(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    uint64_t identity;
    uint32_t value;

    if(!random_script_arguments(varlist, pretvar, paramCount, 1) ||
       !random_script_unsigned_argument(varlist[0], &identity) ||
       !random_node_next(identity, &value))
    {
        return random_script_failure(pretvar, "random_node_next(id)");
    }
    return random_script_unsigned(*pretvar, value);
}

HRESULT openbor_random_node_get_state(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    uint64_t identity, state;

    if(!random_script_arguments(varlist, pretvar, paramCount, 1) ||
       !random_script_unsigned_argument(varlist[0], &identity) ||
       !random_node_get_state(identity, &state))
    {
        return random_script_failure(pretvar, "random_node_get_state(id)");
    }
    return random_script_unsigned(*pretvar, state);
}

HRESULT openbor_random_node_set_state(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    uint64_t identity, state;

    if(!random_script_arguments(varlist, pretvar, paramCount, 2) ||
       !random_script_unsigned_argument(varlist[0], &identity) ||
       !random_script_unsigned_argument(varlist[1], &state))
    {
        return random_script_failure(pretvar,
            "random_node_set_state(id, state)");
    }
    return random_script_boolean(*pretvar,
        random_node_set_state(identity, state));
}
