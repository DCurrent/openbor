/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Explicit script access to native and creator-owned random nodes.
 */
#ifndef OPENBOR_SCRIPT_RANDOM_H
#define OPENBOR_SCRIPT_RANDOM_H

#include "../randlib/rand32.h"
#include "../scriptlib/ScriptVariant.h"

HRESULT openbor_random_node_create(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount);
HRESULT openbor_random_node_destroy(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount);
HRESULT openbor_random_node_next(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount);
HRESULT openbor_random_node_get_state(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount);
HRESULT openbor_random_node_set_state(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount);

#endif
