/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Copyright (c)  OpenBOR Team
 */

 // Drawmethod Properties
 // 2019-03-28
 // Caskey, Damon V.

#include "scriptcommon.h"
#include "drawmethod_color.h"
#include "drawmethod_curve.h"
#include "drawmethod_depth.h"

/* NULL and "inherit" restore the mask's authored pair, including its default. */
int drawmethod_depth_property_set(s_drawmethod *method,
                                 const ScriptVariant *const *values, int count)
{
    double endpoints[2];
    int i;
    if(!method || method == &plainmethod || !values || count < 1 || !values[0])
    {
        return 0;
    }
    script_checkpoint_before_write(method, sizeof(*method));
    if(count == 1 && (values[0]->vt == VT_EMPTY ||
       (values[0]->vt == VT_PTR && !values[0]->ptrVal) ||
       (values[0]->vt == VT_STR &&
        stricmp(StrCache_Get(values[0]->strVal), "inherit") == 0)))
    {
        drawmethod_depth_range_inherit(method);
        return 1;
    }
    if(count != 2) { return 0; }
    for(i = 0; i < 2; ++i)
    {
        if(!values[i]) { return 0; }
        if(values[i]->vt == VT_INTEGER) { endpoints[i] = values[i]->lVal; }
        else if(values[i]->vt == VT_DECIMAL) { endpoints[i] = values[i]->dblVal; }
        else { return 0; }
    }
    return drawmethod_depth_range_set(method, endpoints[0], endpoints[1]);
}

int drawmethod_depth_property_get(const s_drawmethod *method,
                                 const ScriptVariant *const *values, int count,
                                 ScriptVariant *result)
{
    int component = DM_DEPTH_SAMPLE_MIN;
    if(!method || !result || count < 0 || count > 1) { return 0; }
    if(count)
    {
        if(!values || !values[0] || values[0]->vt != VT_INTEGER ||
           values[0]->lVal < DM_DEPTH_SAMPLE_MIN || values[0]->lVal > DM_DEPTH_INHERIT)
        {
            return 0;
        }
        component = (int)values[0]->lVal;
    }
    if(component == DM_DEPTH_INHERIT)
    {
        ScriptVariant_ChangeType(result, VT_INTEGER);
        result->lVal = !method->depth.override;
    }
    else if(!method->depth.override)
    {
        ScriptVariant_Clear(result);
    }
    else
    {
        ScriptVariant_ChangeType(result, VT_DECIMAL);
        result->dblVal = component == DM_DEPTH_SAMPLE_MIN
                      ? method->depth.adjust0 : method->depth.adjust65535;
    }
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Validate curve scalars in script precision before narrowing. Enum fields
 * require integers; geometric values accept integers or decimals only.
 */
static int drawmethod_curve_component(s_drawmethod_curve *curve, int property,
                                      const ScriptVariant *value)
{
    DOUBLE number, lower, upper;
    float *field;

    if(!value)
    {
        return 0;
    }
    if(property == DM_CURVE_PROFILE || property == DM_CURVE_WRAP)
    {
        if(value->vt != VT_INTEGER || value->lVal < 0 || value->lVal > 1)
        {
            return 0;
        }
        if(property == DM_CURVE_PROFILE) { curve->profile = (int)value->lVal; }
        else { curve->wrap = (int)value->lVal; }
        return 1;
    }
    if(value->vt == VT_INTEGER) { number = value->lVal; }
    else if(value->vt == VT_DECIMAL) { number = value->dblVal; }
    else { return 0; }

    switch(property)
    {
    case DM_CURVE_ANGLE: field = &curve->angle; lower = -180.0; upper = 180.0; break;
    case DM_CURVE_AXIS: field = &curve->axis; lower = -360.0; upper = 360.0; break;
    case DM_CURVE_PLANE: field = &curve->plane; lower = -360.0; upper = 360.0; break;
    case DM_CURVE_FOCUS: field = &curve->focus; lower = -4.0; upper = 5.0; break;
    /* Use the stored lower bound so a getter's minimum value can round-trip. */
    case DM_CURVE_EXTENT: field = &curve->extent; lower = (DOUBLE)0.01f; upper = 16.0; break;
    case DM_CURVE_PERSPECTIVE: field = &curve->perspective; lower = 0.0; upper = 64.0; break;
    case DM_CURVE_TILT: field = &curve->tilt; lower = -89.0; upper = 89.0; break;
    case DM_CURVE_SCROLL_X: field = &curve->scrollx; lower = -10000000.0; upper = 10000000.0; break;
    case DM_CURVE_SCROLL_Y: field = &curve->scrolly; lower = -10000000.0; upper = 10000000.0; break;
    default: return 0;
    }
    if(!(number >= lower && number <= upper))
    {
        return 0;
    }
    *field = (float)number;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Share one atomic curve setter across named, object, and common APIs.
 * Disabling retains the entire profile; successful field changes enable it.
 */
int drawmethod_curve_property_set(s_drawmethod *method, int property,
                                 const ScriptVariant *const *values, int count)
{
    s_drawmethod_curve next;
    int i;
    if(!method || method == &plainmethod || !values)
    {
        return 0;
    }
    script_checkpoint_before_write(method, sizeof(*method));
    if(property == DM_CURVE_ENABLED)
    {
        if(count != 1 || !values[0] || values[0]->vt != VT_INTEGER ||
           values[0]->lVal < 0 || values[0]->lVal > 1 ||
           (values[0]->lVal && !drawmethod_curve_valid(&method->curve)))
        {
            return 0;
        }
        method->config = values[0]->lVal ? method->config | DRAWMETHOD_CONFIG_CURVE
                                       : method->config & ~DRAWMETHOD_CONFIG_CURVE;
        return 1;
    }
    next = method->curve;
    if(property == DM_CURVE)
    {
        if(count != DRAWMETHOD_CURVE_ARGUMENTS) { return 0; }
        for(i = 0; i < DRAWMETHOD_CURVE_ARGUMENTS; ++i)
        {
            if(!drawmethod_curve_component(&next, DM_CURVE_ANGLE + i, values[i]))
            {
                return 0;
            }
        }
    }
    else if(count != 1 || !drawmethod_curve_component(&next, property, values[0]))
    {
        return 0;
    }
    if(!drawmethod_curve_valid(&next)) { return 0; }
    method->curve = next;
    method->config |= DRAWMETHOD_CONFIG_CURVE;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-20
 * Return scalars without exposing mutable curve storage. The aggregate curve
 * query reads its enable flag, matching the existing named affine convention.
 */
int drawmethod_curve_property_get(const s_drawmethod *method, int property,
                                 ScriptVariant *result)
{
    DOUBLE number;
    LONG integer;
    if(!method || !result) { return 0; }
    switch(property)
    {
    case DM_CURVE:
    case DM_CURVE_ENABLED:
        integer = !!(method->config & DRAWMETHOD_CONFIG_CURVE);
        break;
    case DM_CURVE_PROFILE: integer = method->curve.profile; break;
    case DM_CURVE_WRAP: integer = method->curve.wrap; break;
    default:
        switch(property)
        {
        case DM_CURVE_ANGLE: number = method->curve.angle; break;
        case DM_CURVE_AXIS: number = method->curve.axis; break;
        case DM_CURVE_PLANE: number = method->curve.plane; break;
        case DM_CURVE_FOCUS: number = method->curve.focus; break;
        case DM_CURVE_EXTENT: number = method->curve.extent; break;
        case DM_CURVE_PERSPECTIVE: number = method->curve.perspective; break;
        case DM_CURVE_TILT: number = method->curve.tilt; break;
        case DM_CURVE_SCROLL_X: number = method->curve.scrollx; break;
        case DM_CURVE_SCROLL_Y: number = method->curve.scrolly; break;
        default: return 0;
        }
        ScriptVariant_ChangeType(result, VT_DECIMAL);
        result->dblVal = number;
        return 1;
    }
    ScriptVariant_ChangeType(result, VT_INTEGER);
    result->lVal = integer;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Share strict sampler validation between constant and named script APIs.
 * Validate the complete call before mutation so failures preserve its method.
 */
int drawmethod_resample_property_set(s_drawmethod *method,
                                    const ScriptVariant *const *values, int count)
{
    if(!method || method == &plainmethod || count != 1 ||
       values[0]->vt != VT_INTEGER || values[0]->lVal < DC_RESAMPLE_NEAREST ||
       values[0]->lVal >= DC_RESAMPLE_END)
    {
        return 0;
    }
    script_checkpoint_before_write(method, sizeof(*method));
    method->resample = (e_drawmethod_resample)values[0]->lVal;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-14
 * Validate one packed RGB argument without accepting truncation or sentinels.
 */
static int drawmethod_script_color(const ScriptVariant *value, unsigned *color)
{
    if(value->vt != VT_INTEGER || value->lVal < 0 || value->lVal > 0xFFFFFF)
    {
        return 0;
    }
    *color = (unsigned)value->lVal;
    return 1;
}

/*
 * Damon V. Caskey
 * 2026-11-14
 * Share atomic color-property updates between named and constant-based APIs.
 */
int drawmethod_color_property_set(s_drawmethod *method, int property,
                                 const ScriptVariant *const *values, int count)
{
    unsigned first, second, slot;
    if(!method || method == &plainmethod || count < 1)
    {
        return 0;
    }

    script_checkpoint_before_write(method, sizeof(*method));
    /* NULL disables one slot without overloading numeric RGB black. */
    if(property >= DM_CHROMA_KEY_A && property <= DM_CHROMA_KEY_E)
    {
        slot = (unsigned)(property - DM_CHROMA_KEY_A);
        if(count != 1)
        {
            return 0;
        }
        if(values[0]->vt == VT_EMPTY)
        {
            return drawmethod_set_chroma_enabled(method,
                method->colors.chroma_enabled & ~(1u << slot));
        }
        return drawmethod_script_color(values[0], &first) &&
               drawmethod_set_chroma(method, slot, first);
    }
    if(property >= DM_SUBSTITUTE_A && property <= DM_SUBSTITUTE_E)
    {
        slot = (unsigned)(property - DM_SUBSTITUTE_A);
        if(count == 1 && values[0]->vt == VT_EMPTY)
        {
            return drawmethod_set_substitute_enabled(method,
                method->colors.substitute_enabled & ~(1u << slot));
        }
        return count == 2 && drawmethod_script_color(values[0], &first) &&
               drawmethod_script_color(values[1], &second) &&
               drawmethod_set_substitute(method, slot, first, second);
    }

    /* A mask can restore stored settings, but only as a valid complete list. */
    if(count != 1 || !drawmethod_script_color(values[0], &first))
    {
        return 0;
    }
    if(property == DM_CHROMA_KEY_ENABLED)
    {
        return drawmethod_set_chroma_enabled(method, first);
    }
    if(property == DM_SUBSTITUTE_ENABLED)
    {
        return drawmethod_set_substitute_enabled(method, first);
    }
    return 0;
}

/*
 * Damon V. Caskey
 * 2026-11-14
 * Read color rules without exposing writable pointers to validated pairs.
 */
int drawmethod_color_property_get(const s_drawmethod *method, int property,
                                 int component, LONG *value)
{
    unsigned slot;
    if(!method || !value)
    {
        return 0;
    }
    if(property >= DM_CHROMA_KEY_A && property <= DM_CHROMA_KEY_E)
    {
        slot = (unsigned)(property - DM_CHROMA_KEY_A);
        if(component == DM_COLOR_MATCH)
        {
            *value = method->colors.chroma[slot];
        }
        else if(component == DM_COLOR_ENABLED)
        {
            *value = !!(method->colors.chroma_enabled & (1u << slot));
        }
        else
        {
            return 0;
        }
        return 1;
    }
    if(property >= DM_SUBSTITUTE_A && property <= DM_SUBSTITUTE_E)
    {
        slot = (unsigned)(property - DM_SUBSTITUTE_A);
        if(component == DM_COLOR_MATCH)
        {
            *value = method->colors.substitute[slot].match;
        }
        else if(component == DM_COLOR_SUBSTITUTE)
        {
            *value = method->colors.substitute[slot].replacement;
        }
        else if(component == DM_COLOR_ENABLED)
        {
            *value = !!(method->colors.substitute_enabled & (1u << slot));
        }
        else
        {
            return 0;
        }
        return 1;
    }
    if(component != DM_COLOR_MATCH)
    {
        return 0;
    }
    if(property == DM_CHROMA_KEY_ENABLED)
    {
        *value = method->colors.chroma_enabled;
        return 1;
    }
    if(property == DM_SUBSTITUTE_ENABLED)
    {
        *value = method->colors.substitute_enabled;
        return 1;
    }
    return 0;
}

/*
 * Damon V. Caskey
 * 2026-11-15
 * Describe drawmethod properties for reads and dumps. Sampler writes pass
 * through their validated setter rather than the generic numeric conversion.
 * 2026-11-29: expose byte-sized channels as script integers without touching neighbors.
 */
const s_property_access_map drawmethod_get_property_map(const void* acting_object_param, const unsigned int property_index_param)
{
	s_property_access_map property_map;
	const s_drawmethod* acting_object = acting_object_param;
	const e_drawmethod_properties property_index = property_index_param;

	switch (property_index)
	{
	case DRAWMETHOD_PROPERTY_ALPHA:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->alpha;
		property_map.id_string = "DRAWMETHOD_PROPERTY_ALPHA";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_CENTER_X:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->centerx;
		property_map.id_string = "DRAWMETHOD_PROPERTY_CENTER_X";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_CENTER_Y:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->centery;
		property_map.id_string = "DRAWMETHOD_PROPERTY_CENTER_Y";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_CHANNEL_BLUE:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_UNSIGNED_BYTE;
		property_map.field = &acting_object->channelb;
		property_map.id_string = "DRAWMETHOD_PROPERTY_CHANNEL_BLUE";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_CHANNEL_GREEN:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_UNSIGNED_BYTE;
		property_map.field = &acting_object->channelg;
		property_map.id_string = "DRAWMETHOD_PROPERTY_CHANNEL_GREEN";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_CHANNEL_RED:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_UNSIGNED_BYTE;
		property_map.field = &acting_object->channelr;
		property_map.id_string = "DRAWMETHOD_PROPERTY_CHANNEL_RED";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_CLIP_POSITION_X:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->clipx;
		property_map.id_string = "DRAWMETHOD_PROPERTY_CLIP_POSITION_X";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_CLIP_POSITION_Y:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->clipy;
		property_map.id_string = "DRAWMETHOD_PROPERTY_CLIP_POSITION_Y";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_CLIP_SIZE_X:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->clipw;
		property_map.id_string = "DRAWMETHOD_PROPERTY_CLIP_SIZE_X";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_CLIP_SIZE_Y:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->cliph;
		property_map.id_string = "DRAWMETHOD_PROPERTY_CLIP_SIZE_Y";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_COLORSET_INDEX:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->remap;
		property_map.id_string = "DRAWMETHOD_PROPERTY_COLORSET_INDEX";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_COLORSET_TABLE:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->table;
		property_map.id_string = "DRAWMETHOD_PROPERTY_COLORSET_TABLE";
		property_map.type = VT_PTR;
		break;

	case DRAWMETHOD_PROPERTY_CONFIG:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->config;
		property_map.id_string = "DRAWMETHOD_PROPERTY_CONFIG";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_FILL_COLOR:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->fillcolor;
		property_map.id_string = "DRAWMETHOD_PROPERTY_FILL_COLOR";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_REPEAT_X:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->xrepeat;
		property_map.id_string = "DRAWMETHOD_PROPERTY_REPEAT_X";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_REPEAT_Y:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->yrepeat;
		property_map.id_string = "DRAWMETHOD_PROPERTY_REPEAT_Y";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_ROTATE:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->rotate;
		property_map.id_string = "DRAWMETHOD_PROPERTY_ROTATE";
		property_map.type = VT_DECIMAL;
		break;

	case DRAWMETHOD_PROPERTY_SCALE_X:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->scalex;
		property_map.id_string = "DRAWMETHOD_PROPERTY_SCALE_X";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_SCALE_Y:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->scaley;
		property_map.id_string = "DRAWMETHOD_PROPERTY_SCALE_Y";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_SPAN_X:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->xspan;
		property_map.id_string = "DRAWMETHOD_PROPERTY_SPAN_X";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_SPAN_Y:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->yspan;
		property_map.id_string = "DRAWMETHOD_PROPERTY_SPAN_Y";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_TINT_COLOR:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->tintcolor;
		property_map.id_string = "DRAWMETHOD_PROPERTY_TINT_COLOR";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_TINT_MODE:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->tintmode;
		property_map.id_string = "DRAWMETHOD_PROPERTY_TINT_MODE";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_WATER_MODE:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->water.watermode;
		property_map.id_string = "DRAWMETHOD_PROPERTY_WATER_MODE";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_WATER_PERSPECTIVE:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->water.perspective;
		property_map.id_string = "DRAWMETHOD_PROPERTY_WATER_PERSPECTIVE";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_WATER_SIZE_BEGIN:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->water.beginsize;
		property_map.id_string = "DRAWMETHOD_PROPERTY_WATER_SIZE_BEGIN";
		property_map.type = VT_DECIMAL;
		break;

	case DRAWMETHOD_PROPERTY_WATER_SIZE_END:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->water.endsize;
		property_map.id_string = "DRAWMETHOD_PROPERTY_WATER_SIZE_END";
		property_map.type = VT_DECIMAL;
		break;

	case DRAWMETHOD_PROPERTY_WATER_WAVE_AMPLITUDE:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->water.amplitude;
		property_map.id_string = "DRAWMETHOD_PROPERTY_WATER_WAVE_AMPLITUDE";
		property_map.type = VT_INTEGER;
		break;

	case DRAWMETHOD_PROPERTY_WATER_WAVE_LENGTH:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->water.wavelength;
		property_map.id_string = "DRAWMETHOD_PROPERTY_WATER_WAVE_AMPLITUDE";
		property_map.type = VT_DECIMAL;
		break;

	case DRAWMETHOD_PROPERTY_WATER_WAVE_SPEED:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->water.wavespeed;
		property_map.id_string = "DRAWMETHOD_PROPERTY_WATER_WAVE_SPEED";
		property_map.type = VT_DECIMAL;
		break;

	case DRAWMETHOD_PROPERTY_WATER_WAVE_TIME:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
		property_map.field = &acting_object->water.wavetime;
		property_map.id_string = "DRAWMETHOD_PROPERTY_WATER_WAVE_TIME";
		property_map.type = VT_INTEGER;
		break;

    case DRAWMETHOD_PROPERTY_CHROMA_KEY_A:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->colors.chroma[0];
        property_map.id_string = "DRAWMETHOD_PROPERTY_CHROMA_KEY_A";
        property_map.type = VT_INTEGER;
        break;

    case DRAWMETHOD_PROPERTY_CHROMA_KEY_B:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->colors.chroma[1];
        property_map.id_string = "DRAWMETHOD_PROPERTY_CHROMA_KEY_B";
        property_map.type = VT_INTEGER;
        break;

    case DRAWMETHOD_PROPERTY_CHROMA_KEY_C:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->colors.chroma[2];
        property_map.id_string = "DRAWMETHOD_PROPERTY_CHROMA_KEY_C";
        property_map.type = VT_INTEGER;
        break;

    case DRAWMETHOD_PROPERTY_CHROMA_KEY_D:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->colors.chroma[3];
        property_map.id_string = "DRAWMETHOD_PROPERTY_CHROMA_KEY_D";
        property_map.type = VT_INTEGER;
        break;

    case DRAWMETHOD_PROPERTY_CHROMA_KEY_E:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->colors.chroma[4];
        property_map.id_string = "DRAWMETHOD_PROPERTY_CHROMA_KEY_E";
        property_map.type = VT_INTEGER;
        break;

    case DRAWMETHOD_PROPERTY_CHROMA_KEY_ENABLED:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->colors.chroma_enabled;
        property_map.id_string = "DRAWMETHOD_PROPERTY_CHROMA_KEY_ENABLED";
        property_map.type = VT_INTEGER;
        break;

    case DRAWMETHOD_PROPERTY_SUBSTITUTE_A:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->colors.substitute[0].match;
        property_map.id_string = "DRAWMETHOD_PROPERTY_SUBSTITUTE_A";
        property_map.type = VT_INTEGER;
        break;

    case DRAWMETHOD_PROPERTY_SUBSTITUTE_B:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->colors.substitute[1].match;
        property_map.id_string = "DRAWMETHOD_PROPERTY_SUBSTITUTE_B";
        property_map.type = VT_INTEGER;
        break;

    case DRAWMETHOD_PROPERTY_SUBSTITUTE_C:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->colors.substitute[2].match;
        property_map.id_string = "DRAWMETHOD_PROPERTY_SUBSTITUTE_C";
        property_map.type = VT_INTEGER;
        break;

    case DRAWMETHOD_PROPERTY_SUBSTITUTE_D:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->colors.substitute[3].match;
        property_map.id_string = "DRAWMETHOD_PROPERTY_SUBSTITUTE_D";
        property_map.type = VT_INTEGER;
        break;

    case DRAWMETHOD_PROPERTY_SUBSTITUTE_E:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->colors.substitute[4].match;
        property_map.id_string = "DRAWMETHOD_PROPERTY_SUBSTITUTE_E";
        property_map.type = VT_INTEGER;
        break;

    case DRAWMETHOD_PROPERTY_CURVE_ANGLE:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->curve.angle;
        property_map.id_string = "DRAWMETHOD_PROPERTY_CURVE_ANGLE";
        property_map.type = VT_DECIMAL;
        break;

    case DRAWMETHOD_PROPERTY_CURVE_AXIS:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->curve.axis;
        property_map.id_string = "DRAWMETHOD_PROPERTY_CURVE_AXIS";
        property_map.type = VT_DECIMAL;
        break;

    case DRAWMETHOD_PROPERTY_CURVE_PLANE:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->curve.plane;
        property_map.id_string = "DRAWMETHOD_PROPERTY_CURVE_PLANE";
        property_map.type = VT_DECIMAL;
        break;

    case DRAWMETHOD_PROPERTY_CURVE_FOCUS:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->curve.focus;
        property_map.id_string = "DRAWMETHOD_PROPERTY_CURVE_FOCUS";
        property_map.type = VT_DECIMAL;
        break;

    case DRAWMETHOD_PROPERTY_CURVE_EXTENT:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->curve.extent;
        property_map.id_string = "DRAWMETHOD_PROPERTY_CURVE_EXTENT";
        property_map.type = VT_DECIMAL;
        break;

    case DRAWMETHOD_PROPERTY_CURVE_PERSPECTIVE:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->curve.perspective;
        property_map.id_string = "DRAWMETHOD_PROPERTY_CURVE_PERSPECTIVE";
        property_map.type = VT_DECIMAL;
        break;

    case DRAWMETHOD_PROPERTY_CURVE_TILT:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->curve.tilt;
        property_map.id_string = "DRAWMETHOD_PROPERTY_CURVE_TILT";
        property_map.type = VT_DECIMAL;
        break;

    case DRAWMETHOD_PROPERTY_CURVE_PROFILE:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->curve.profile;
        property_map.id_string = "DRAWMETHOD_PROPERTY_CURVE_PROFILE";
        property_map.type = VT_INTEGER;
        break;

    case DRAWMETHOD_PROPERTY_CURVE_SCROLL_X:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->curve.scrollx;
        property_map.id_string = "DRAWMETHOD_PROPERTY_CURVE_SCROLL_X";
        property_map.type = VT_DECIMAL;
        break;

    case DRAWMETHOD_PROPERTY_CURVE_SCROLL_Y:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->curve.scrolly;
        property_map.id_string = "DRAWMETHOD_PROPERTY_CURVE_SCROLL_Y";
        property_map.type = VT_DECIMAL;
        break;

    case DRAWMETHOD_PROPERTY_CURVE_WRAP:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->curve.wrap;
        property_map.id_string = "DRAWMETHOD_PROPERTY_CURVE_WRAP";
        property_map.type = VT_INTEGER;
        break;

    case DRAWMETHOD_PROPERTY_RESAMPLE:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->resample;
        property_map.id_string = "DRAWMETHOD_PROPERTY_RESAMPLE";
        property_map.type = VT_INTEGER;
        break;

    case DRAWMETHOD_PROPERTY_SUBSTITUTE_ENABLED:
        property_map.config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT;
        property_map.field = &acting_object->colors.substitute_enabled;
        property_map.id_string = "DRAWMETHOD_PROPERTY_SUBSTITUTE_ENABLED";
        property_map.type = VT_INTEGER;
        break;

	case DRAWMETHOD_PROPERTY_END:
	default:
		property_map.config_flags = PROPERTY_ACCESS_CONFIG_NONE;
		property_map.field = NULL;
		property_map.id_string = "Drawmethod";
		property_map.type = VT_EMPTY;
		break;

	}
	return property_map;
}

// Caskey, Damon  V.
// 2019-04-15
//
// Allocate a new drawmethod and return the pointer.
HRESULT openbor_allocate_drawmethod(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)
{
	extern s_drawmethod *allocate_drawmethod();
	s_drawmethod *drawmethod;

	ScriptVariant_ChangeType(*pretvar, VT_PTR);
	
	if ((drawmethod = allocate_drawmethod()))
	{
		(*pretvar)->ptrVal = (s_drawmethod *)drawmethod;
	}

	return S_OK;
}

// Caskey, Damon  V.
// 2019-04-15
//
// Copy properties of source drawmethod to target drawmethod.
HRESULT openbor_copy_drawmethod(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)
{
	const char* SELF_NAME = "copy_drawmethod(void target, void source)";
	const int ARG_MINIMUM = 2;   // Minimum required arguments.
	const int ARG_TARGET = 0;
	const int ARG_SOURCE = 1;

	// Verify arguments. 
	if (paramCount < ARG_MINIMUM
		|| varlist[ARG_SOURCE]->vt != VT_PTR
		|| varlist[ARG_TARGET]->vt != VT_PTR)
	{
		printf("\n\n Script error: %s. You must provide a valid target and source object.\n\n", SELF_NAME);
		*pretvar = NULL;
		return E_FAIL;
	}
	
	// Populate local vars with arguments.
	const s_drawmethod* const source = (const s_drawmethod *)varlist[ARG_SOURCE]->ptrVal;
	s_drawmethod* target = (s_drawmethod *)varlist[ARG_TARGET]->ptrVal;

	/*
	* Default drawmethod (plainmethod) is a const and 
	* therefore cannot be mutated. We'll send a warning 
	* to the log and exit function. Note it's perfectly 
	* fine to use the default drawmethod as a source, 
	* and that's probably what will be done most of the 
	* time anyway.
	*/
	if (target == &plainmethod)
	{
		printf("\n Warning: The default drawmethod and its properties are read only: %s\n\n", SELF_NAME);

		return S_OK;
	}

	// Copy values into target drawmethod.
    if(target->table != source->table || target->depth_source != source->depth_source)
    {
        entity_checkpoint_resources_changed();
    }
    else
    {
        script_checkpoint_before_write(target, sizeof(*target));
    }
    memcpy(target, source, sizeof(*target));

	return S_OK;
}

/*
* Caskey, Damon  V.
* 2023-03-03
*
* Return a property. Requires
* a object pointer and property
* constant to access.
* Damon V. Caskey, 2026-11-15: the sampler is a scalar without color components.
*/
HRESULT openbor_get_drawmethod_property(const ScriptVariant* const* varlist, ScriptVariant** const pretvar, const int paramCount)
{
	const char* SELF_NAME = "openbor_get_drawmethod_property(void drawmethod, int property)";
	const int ARG_OBJECT = 0;
	const int ARG_PROPERTY = 1;

	/*
	* Clear pass by reference argument used to send
	* property data back to calling script.
	*/
	ScriptVariant_Clear(*pretvar);

	/*
	* Should at least be a pointer to the
	* acting object and a property id.
	*/
	if (paramCount < 2 || varlist[ARG_OBJECT]->vt != VT_PTR
        || !varlist[ARG_OBJECT]->ptrVal
		|| varlist[ARG_PROPERTY]->vt != VT_INTEGER) {
		printf("\n\n Script error: %s. You must provide a valid object pointer and property id.\n\n", SELF_NAME);
		return E_FAIL;
	}

	/*
	* Now let's make sure the object type is
	* correct (ex. drawmethod vs. model) so we
	* can shut down gracefully if there's
	* a mismatch.
	*/

	const s_drawmethod* const acting_object = (const s_drawmethod* const)varlist[ARG_OBJECT]->ptrVal;

	if (acting_object->object_type != OBJECT_TYPE_DRAWMETHOD) {
		printf("\n\nScript error: %s. Object pointer is not correct type.\n\n", SELF_NAME);
		*pretvar = NULL;
		return E_FAIL;
	}

	const int property_id_param = (const int)varlist[ARG_PROPERTY]->lVal;

    if(property_id_param == DM_RESAMPLE && paramCount != 2)
    {
        printf("\nScript error: the drawmethod resampler has no component argument.\n");
        *pretvar = NULL;
        return E_FAIL;
    }

    if(property_id_param == DM_DEPTH_RANGE)
    {
        if(!drawmethod_depth_property_get(acting_object, varlist + 2,
                                          paramCount - 2, *pretvar))
        {
            printf("\nScript error: invalid drawmethod depthrange component.\n");
            *pretvar = NULL;
            return E_FAIL;
        }
        return S_OK;
    }

    if(property_id_param >= DM_CURVE && property_id_param <= DM_CURVE_WRAP)
    {
        if(paramCount != 2 || !drawmethod_curve_property_get(acting_object,
                                                            property_id_param, *pretvar))
        {
            printf("\nScript error: curve properties have no component argument.\n");
            *pretvar = NULL;
            return E_FAIL;
        }
        return S_OK;
    }

    /* Color pairs expose match, substitute, or enabled without mutable handles. */
    if(property_id_param >= DM_CHROMA_KEY_A && property_id_param <= DM_SUBSTITUTE_ENABLED)
    {
        LONG value;
        int component = DM_COLOR_MATCH;
        if(paramCount > 3 || (paramCount == 3 &&
           (varlist[2]->vt != VT_INTEGER || varlist[2]->lVal < DM_COLOR_MATCH ||
            varlist[2]->lVal > DM_COLOR_ENABLED)))
        {
            printf("\nScript error: invalid drawmethod color component.\n");
            *pretvar = NULL;
            return E_FAIL;
        }
        if(paramCount == 3) { component = (int)varlist[2]->lVal; }
        if(!drawmethod_color_property_get(acting_object, property_id_param, component, &value))
        {
            printf("\nScript error: unsupported drawmethod color component.\n");
            *pretvar = NULL;
            return E_FAIL;
        }
        ScriptVariant_ChangeType(*pretvar, VT_INTEGER);
        (*pretvar)->lVal = value;
        return S_OK;
    }

	const e_drawmethod_properties property_id = (e_drawmethod_properties)(property_id_param);
	const s_property_access_map property_map = drawmethod_get_property_map(acting_object, property_id);

	/*
	* If property id is in range, we send
	* the property map and return parameter
	* for population, then ext.
	*/

	if (property_id_param >= 0 && property_id_param < DRAWMETHOD_PROPERTY_END) {
		property_access_get_member(&property_map, *pretvar);
		return S_OK;
	}

	/*
	* Is this a dump request? If not, then
	* the property id is invalid.
	*/

	if (property_id_param == PROPERTY_ACCESS_DUMP) {
		property_access_dump_members(drawmethod_get_property_map, DRAWMETHOD_PROPERTY_END, acting_object);
	}
	else {
		printf("\n\nScript error: %s. Unknown property id (%d). \n\n", SELF_NAME, property_id_param);
		return E_FAIL;
	}

	return S_OK;
}


/*
* Caskey, Damon  V.
* 2018-04-03
*
* Mutate a property. Requires
* the object pointer, a property
* id, and new value.
* Damon V. Caskey, 2026-11-15: validate sampler IDs before any field changes.
*/
HRESULT openbor_set_drawmethod_property(ScriptVariant** varlist, ScriptVariant** const pretvar, const int paramCount)
{
	const char* SELF_NAME = "openbor_set_drawmethod_property(void drawmethod, int property, <mixed> value)";
	const int ARG_OBJECT = 0;
	const int ARG_PROPERTY = 1;
	const int ARG_VALUE = 2;
	const int ARG_MINIMUM = 3;

	/*
	* Should at least be a pointer to the
	* acting object, a property id, and
	* a new value.
	*/

	if (paramCount < ARG_MINIMUM || varlist[ARG_OBJECT]->vt != VT_PTR
        || !varlist[ARG_OBJECT]->ptrVal
		|| varlist[ARG_PROPERTY]->vt != VT_INTEGER) {
		printf("\n\n Script error: %s. You must provide a valid object pointer, property id, and new value.\n\n", SELF_NAME);
		*pretvar = NULL;
		return E_FAIL;
	}

	/*
	* Now let's make sure the object type is
	* correct (ex. drawmethod vs. model) so we
	* can shut down gracefully if there's
	* a mismatch.
	*/

	const s_drawmethod* const acting_object = (const s_drawmethod* const)varlist[ARG_OBJECT]->ptrVal;

	if (acting_object->object_type != OBJECT_TYPE_DRAWMETHOD) {
		printf("\n\nScript error: %s. Object pointer is not correct type.\n\n", SELF_NAME);
		*pretvar = NULL;
		return E_FAIL;
	}

    if(acting_object == &plainmethod)
    {
        printf("\nScript error: the default drawmethod is read only.\n");
        *pretvar = NULL;
        return E_FAIL;
    }

	const int property_id_param = (const int)varlist[ARG_PROPERTY]->lVal;
	const e_drawmethod_properties property_id = (e_drawmethod_properties)(property_id_param);

	if (property_id_param < 0 || property_id_param >= DRAWMETHOD_PROPERTY_END) {
		printf("\n\nScript error: %s. Unknown property id (%d). \n\n", SELF_NAME, property_id_param);
		return E_FAIL;
	}

    if(property_id_param == DM_DEPTH_RANGE)
    {
        *pretvar = NULL;
        if(!drawmethod_depth_property_set((s_drawmethod *)acting_object,
                                         (const ScriptVariant *const *)(varlist + ARG_VALUE),
                                         paramCount - ARG_VALUE))
        {
            printf("\nScript error: depthrange requires two finite numbers, NULL(), or inherit.\n");
            return E_FAIL;
        }
        return S_OK;
    }

	/*
	* Get map of property. This is a struct
	* that contains the property variable
	* type, reference to the acting object's
	* appropriate data member, text name,
	* read only, etc.
	*/

    if(property_id_param >= DM_CURVE && property_id_param <= DM_CURVE_WRAP)
    {
        *pretvar = NULL;
        if(!drawmethod_curve_property_set((s_drawmethod *)acting_object,
                                         property_id_param,
                                         (const ScriptVariant *const *)(varlist + ARG_VALUE),
                                         paramCount - ARG_VALUE))
        {
            printf("\nScript error: invalid drawmethod curve values or argument count.\n");
            return E_FAIL;
        }
        return S_OK;
    }

    if(property_id_param == DM_RESAMPLE)
    {
        *pretvar = NULL;
        if(!drawmethod_resample_property_set((s_drawmethod *)acting_object,
                                            (const ScriptVariant *const *)(varlist + ARG_VALUE),
                                            paramCount - ARG_VALUE))
        {
            printf("\nScript error: drawmethod resample requires one defined DC_RESAMPLE integer.\n");
            return E_FAIL;
        }
        return S_OK;
    }

    if(property_id_param >= DM_CHROMA_KEY_A && property_id_param <= DM_SUBSTITUTE_ENABLED)
    {
        *pretvar = NULL;
        if(!drawmethod_color_property_set((s_drawmethod *)acting_object, property_id_param,
                                         (const ScriptVariant *const *)(varlist + ARG_VALUE),
                                         paramCount - ARG_VALUE))
        {
            printf("\nScript error: invalid drawmethod color rule. Use packed RGB integers, "
                   "a complete Substitute pair, and a conflict-free enabled list.\n");
            return E_FAIL;
        }
        return S_OK;
    }

	const s_property_access_map property_map = drawmethod_get_property_map(acting_object, property_id);

	/*
	* Populate the property value on
	* acting object and return OK/FAIL.
	*/

	return property_access_set_member(acting_object, &property_map, varlist[ARG_VALUE]);

	return S_OK;
}

/*
* Caskey, Damon C.
* 2024-01-23
* 
* Allocate a new blank palette and return pointer.
*/
HRESULT openbor_allocate_palette(ScriptVariant **varlist, ScriptVariant **pretvar, const int paramCount)
{
	unsigned char* acting_object = NULL; 

	ScriptVariant_ChangeType(*pretvar, VT_PTR);
	
	if ((acting_object = malloc(PAL_BYTES)))
	{
		memset(acting_object, 0, MAX_PAL_SIZE);

		(*pretvar)->ptrVal = (unsigned char *)acting_object;
	}

	return S_OK;
}

/*
* Caskey, Damon V.
* 2024-01-23
* 
* Copy color entries from source to target.
*/
HRESULT openbor_copy_palette(ScriptVariant **varlist, ScriptVariant **pretvar, const int paramCount) {

    const char *SELF_NAME = "openbor_copy_palette(void target, void source)";
    const int ARG_TARGET = 0;
    const int ARG_SOURCE = 1;
    const int ARG_MINIMUM = 2;

    if (paramCount < ARG_MINIMUM
        || varlist[ARG_TARGET]->vt != VT_PTR
        || varlist[ARG_SOURCE]->vt != VT_PTR
        || !varlist[ARG_TARGET]->ptrVal
        || !varlist[ARG_SOURCE]->ptrVal) {
        printf("\n\nScript error: %s. You must provide valid target and source pointers.\n\n",
               SELF_NAME);
        *pretvar = NULL;
        return E_FAIL;
    }

    entity_checkpoint_resources_changed();
    memmove(varlist[ARG_TARGET]->ptrVal, varlist[ARG_SOURCE]->ptrVal, PAL_BYTES);
    return S_OK;
}

HRESULT openbor_load_palette(ScriptVariant** varlist, ScriptVariant** pretvar, const int paramCount)
{
	const char* SELF_NAME = "openbor_load_palette(void target, char path)";
	const int ARG_MINIMUM = 2;   // Minimum required arguments.
	const int ARG_SOURCE = 1;
	const int ARG_TARGET = 0;

	// Verify arguments. 
	if (paramCount < ARG_MINIMUM
		|| varlist[ARG_SOURCE]->vt != VT_STR
		|| varlist[ARG_TARGET]->vt != VT_PTR) {

		printf("\n\n Script error: %s. You must provide a valid target object and source path.\n\n", SELF_NAME);
		*pretvar = NULL;
		return E_FAIL;
	}

	// Populate local vars with arguments.
	char* source = (char*)StrCache_Get(varlist[ARG_SOURCE]->strVal);
	unsigned char* target = (unsigned char*)varlist[ARG_TARGET]->ptrVal;

	if (!target) {
		printf("\n\nScript error: %s. Missing or invalid target pointer.\n\n", SELF_NAME);
		*pretvar = NULL;
		return E_FAIL;
	}

	/*
	* Clear pass by reference argument used to send
	* property data back to calling script.
	*/
	ScriptVariant_Clear(*pretvar);
	ScriptVariant_ChangeType(*pretvar, VT_INTEGER);

	/* Read file and populate palette with values. */
	(*pretvar)->lVal = load_palette(target, source);

	return S_OK;
}

/*
* Caskey, Damon V.
* 2024-01-22
*
* Get palette entry component value.
*/
HRESULT openbor_get_palette_property(const ScriptVariant* const* varlist, ScriptVariant** const pretvar, const int paramCount)
{
	const char* SELF_NAME = "openbor_set_palette_property(void drawmethod, int color_index, int color_component)";
	const int ARG_OBJECT = 0;
	const int ARG_COLOR_INDEX = 1;
	const int ARG_COLOR_COMPONENT = 2;
	const int ARG_MINIMUM = 3;

	/*
	* Verify parameters.
	*/
	if (varlist[ARG_OBJECT]->vt != VT_PTR
		|| varlist[ARG_COLOR_INDEX]->vt != VT_INTEGER
		|| varlist[ARG_COLOR_COMPONENT]->vt != VT_INTEGER
		|| paramCount < ARG_MINIMUM) {
		printf("\n\n Script error: %s. You must provide a valid object pointer, color index, and color component.\n\n", SELF_NAME);
		*pretvar = NULL;
		return E_FAIL;
	}

	/*
	* Verify we don't have a NULL pointer.
	* Our target object is an array, not
	* a structure, so there's no really
	* good way to verify type.
	*/

	unsigned char* acting_object = (unsigned char*)varlist[ARG_OBJECT]->ptrVal;

	if (!acting_object) {
		printf("\n\nScript error: %s. Object pointer is not correct type.\n\n", SELF_NAME);
		*pretvar = NULL;
		return E_FAIL;
	}

	/*
	* Clear pass by reference argument used to send
	* property data back to calling script.
	*/
	ScriptVariant_Clear(*pretvar);

	const unsigned char color_index_param = (unsigned char)varlist[ARG_COLOR_INDEX]->lVal;
	const e_color_components color_component_param = (e_color_components)varlist[ARG_COLOR_COMPONENT]->lVal;

	const unsigned int component_id = COLOR_COMPONENT_END * color_index_param + color_component_param;

	/*
	* If property id is in range, we send
	* the property map and return parameter
	* for population, then ext.
	*/

	if (component_id >= 0 && component_id < MAX_PAL_SIZE) {		

		ScriptVariant_ChangeType(*pretvar, VT_INTEGER);
			
		(*pretvar)->lVal = acting_object[component_id];

		return S_OK;
	}

	/*
	* Is this a dump request? If not, then
	* the property id is invalid.
	*/

	//if (color_index_param == PROPERTY_ACCESS_DUMP) {
		
	//}
	//else {
	//	printf("\n\nScript error: %s. Unknown color index (%d) or component (%d). \n\n", SELF_NAME, color_index_param, color_component_param);
	//	return E_FAIL;
	//}

	return S_OK;
}

/*
* Caskey, Damon V.
* 2024-01-22
*
* Get palette entry component value.
*/
HRESULT openbor_set_palette_property(ScriptVariant **varlist, ScriptVariant **const pretvar, const int paramCount)
{
    const char *SELF_NAME =
        "openbor_set_palette_property(void palette, int color_index, int color_component, int value)";
    const int ARG_OBJECT = 0;
    const int ARG_COLOR_INDEX = 1;
    const int ARG_COLOR_COMPONENT = 2;
    const int ARG_VALUE = 3;
    const int ARG_MINIMUM = 4;
    unsigned char *palette;
    size_t component_id;

    if (paramCount < ARG_MINIMUM
        || varlist[ARG_OBJECT]->vt != VT_PTR
        || varlist[ARG_COLOR_INDEX]->vt != VT_INTEGER
        || varlist[ARG_COLOR_COMPONENT]->vt != VT_INTEGER
        || varlist[ARG_VALUE]->vt != VT_INTEGER
        || !varlist[ARG_OBJECT]->ptrVal
        || varlist[ARG_COLOR_INDEX]->lVal < 0
        || varlist[ARG_COLOR_INDEX]->lVal >= 256
        || varlist[ARG_COLOR_COMPONENT]->lVal < 0
        || varlist[ARG_COLOR_COMPONENT]->lVal >= COLOR_COMPONENT_END) {

        printf("\n\nScript error: %s. Invalid palette pointer, index, component, or value.\n\n",
               SELF_NAME);
        *pretvar = NULL;
        return E_FAIL;
    }

    palette = (unsigned char *)varlist[ARG_OBJECT]->ptrVal;
    component_id = COLOR_COMPONENT_END * (size_t)varlist[ARG_COLOR_INDEX]->lVal
                 + (size_t)varlist[ARG_COLOR_COMPONENT]->lVal;

    entity_checkpoint_resources_changed();
    palette[component_id] = (unsigned char)varlist[ARG_VALUE]->lVal;
    return S_OK;
}
