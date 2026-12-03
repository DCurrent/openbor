/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey - 2026-12-03
 * Creator-facing presentation selection uses named properties and status.
 * Invalid values reject without terminating scripts or altering a queued mode.
 */
#include "scriptcommon.h"
#include "video_projection.h"
#include <math.h>

static int projection_script_number(const ScriptVariant *argument, double *value)
{
    if(!argument) return 0;
    switch(argument->vt)
    {
    case VT_INTEGER: *value = argument->lVal; break;
    case VT_INTEGER64: *value = (double)argument->llVal; break;
    case VT_UINTEGER64: *value = (double)argument->ullVal; break;
    case VT_DECIMAL: *value = argument->dblVal; break;
    default: return 0;
    }
    return isfinite(*value);
}

HRESULT openbor_set_video_projection(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    double scale;
    if(!pretvar || !*pretvar) return E_FAIL;
    ScriptVariant_ChangeType(*pretvar, VT_INTEGER);
    (*pretvar)->lVal = varlist && paramCount == 1 &&
        projection_script_number(varlist[0], &scale) &&
        video_projection_request(scale);
    return S_OK;
}

HRESULT openbor_get_video_projection_property(ScriptVariant **varlist,
    ScriptVariant **pretvar, int paramCount)
{
    double property;
    if(!pretvar || !*pretvar) return E_FAIL;
    ScriptVariant_Clear(*pretvar);
    if(!varlist || paramCount != 1 ||
       !projection_script_number(varlist[0], &property)) return S_OK;
    if(property == VIDEO_PROJECTION_PROPERTY_SCALE)
    {
        ScriptVariant_ChangeType(*pretvar, VT_DECIMAL);
        (*pretvar)->dblVal = video_projection_scale();
    }
    else if(property == VIDEO_PROJECTION_PROPERTY_STATUS)
    {
        ScriptVariant_ChangeType(*pretvar, VT_INTEGER);
        (*pretvar)->lVal = video_projection_status();
    }
    return S_OK;
}
