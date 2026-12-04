/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Copyright (c) 2004 OpenBOR Team
 */

// Axis Properties
// 2018-05-13
// Caskey, Damon V.

#include "scriptcommon.h"

// Use string property argument to find an
// integer property constant and populate
// varlist->lval.
int mapstrings_axis_plane_lateral_property(ScriptVariant **varlist, int paramCount)
{
    #define ARG_MINIMUM     2   // Minimum number of arguments allowed in varlist.
    #define ARG_PROPERTY    1   // Varlist element carrying which property is requested.

    char *propname = NULL;  // Placeholder for string property name from varlist.
    int prop;               // Placeholder for integer constant located by string.

    static const char *proplist[] =
    {
        "x",
        "z"
    };

    // If the minimum argument count
    // was not passed, then there is
    // nothing to map. Return true - we'll
    // catch the mistake in property access
    // functions.
    if(paramCount < ARG_MINIMUM)
    {
        return 1;
    }

    // See macro - will return 0 on fail.
    MAPSTRINGS(varlist[ARG_PROPERTY], proplist, _AXIS_PLANE_LATERAL_END,
               "Property name '%s' is not supported by axis lateral plane.\n");


    // If we made it this far everything should be OK.
    return 1;

    #undef ARG_MINIMUM
    #undef ARG_PROPERTY
}

// Use string property argument to find an
// integer property constant and populate
// varlist->lval.
int mapstrings_axis_plane_vertical_property(ScriptVariant **varlist, int paramCount)
{
    #define ARG_MINIMUM     2   // Minimum number of arguments allowed in varlist.
    #define ARG_PROPERTY    1   // Varlist element carrying which property is requested.

    char *propname = NULL;  // Placeholder for string property name from varlist.
    int prop;               // Placeholder for integer constant located by string.

    static const char *proplist[] =
    {
        "x",
        "y"
    };

    // If the minimum argument count
    // was not passed, then there is
    // nothing to map. Return true - we'll
    // catch the mistake in property access
    // functions.
    if(paramCount < ARG_MINIMUM)
    {
        return 1;
    }

    // See macro - will return 0 on fail.
    MAPSTRINGS(varlist[ARG_PROPERTY], proplist, _AXIS_PLANE_VERTICAL_END,
               "Property name '%s' is not supported by axis vertical plane.\n");


    // If we made it this far everything should be OK.
    return 1;

    #undef ARG_MINIMUM
    #undef ARG_PROPERTY
}

// Use string property argument to find an
// integer property constant and populate
// varlist->lval.
int mapstrings_axis_principal_property(ScriptVariant **varlist, int paramCount)
{
    #define ARG_MINIMUM     2   // Minimum number of arguments allowed in varlist.
    #define ARG_PROPERTY    1   // Varlist element carrying which property is requested.

    char *propname = NULL;  // Placeholder for string property name from varlist.
    int prop;               // Placeholder for integer constant located by string.

    static const char *proplist[] =
    {
        "x",
        "y",
        "z"
    };

    // If the minimum argument count
    // was not passed, then there is
    // nothing to map. Return true - we'll
    // catch the mistake in property access
    // functions.
    if(paramCount < ARG_MINIMUM)
    {
        return 1;
    }

    // See macro - will return 0 on fail.
    MAPSTRINGS(varlist[ARG_PROPERTY], proplist, _AXIS_PRINCIPAL_END,
               "Property name '%s' is not supported by axis principal.\n");


    // If we made it this far everything should be OK.
    return 1;

    #undef ARG_MINIMUM
    #undef ARG_PROPERTY
}

/*
 * Function: dc_axis_real_property
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Route a floating axis property through the binary64 native contract.
 * Parameters: arguments and result are the script call; principal selects XYZ
 *             instead of XZ; writing selects a setter instead of a getter.
 * Returns: S_OK after exact access, or E_FAIL before any invalid field write.
 */
static HRESULT dc_axis_real_property(ScriptVariant **arguments,
    ScriptVariant **result, int argument_count, bool principal, bool writing)
{
    enum
    {
        AXIS_ARGUMENT_OBJECT,
        AXIS_ARGUMENT_PROPERTY,
        AXIS_ARGUMENT_VALUE,
        AXIS_ARGUMENT_COUNT_SET,
        AXIS_ARGUMENT_COUNT_GET = AXIS_ARGUMENT_VALUE
    };
    const int minimum_arguments = writing ? AXIS_ARGUMENT_COUNT_SET : AXIS_ARGUMENT_COUNT_GET;
    simulation_real_t *field;
    const char *field_name;
    s_property_access_map property_map;
    int property;

    /* Validate call storage before mapping a creator's string property name.
     * The historical function name says float; its axis now stores binary64. */
    if(argument_count < minimum_arguments || !arguments || !result || !*result ||
       !arguments[AXIS_ARGUMENT_OBJECT] || !arguments[AXIS_ARGUMENT_PROPERTY] || (writing && !arguments[AXIS_ARGUMENT_VALUE]) ||
       arguments[AXIS_ARGUMENT_OBJECT]->vt != VT_PTR || !arguments[AXIS_ARGUMENT_OBJECT]->ptrVal ||
       !ScriptVariant_ValidateReference(arguments[AXIS_ARGUMENT_OBJECT]))
    {
        return E_FAIL;
    }
    if(!(principal ? mapstrings_axis_principal_property(arguments, argument_count)
                   : mapstrings_axis_plane_lateral_property(arguments, argument_count)) ||
       arguments[AXIS_ARGUMENT_PROPERTY]->vt != VT_INTEGER)
    {
        return E_FAIL;
    }
    property = arguments[AXIS_ARGUMENT_PROPERTY]->lVal;

    /* Select a member using the actual native structure. Keeping XYZ and XZ
     * selection separate prevents their different property enums from mixing. */
    if(principal)
    {
        s_axis_principal_real *axis = arguments[AXIS_ARGUMENT_OBJECT]->ptrVal;
        switch(property)
        {
        case _AXIS_PRINCIPAL_X:
            field = &axis->x;
            field_name = "axis.x";
            break;
        case _AXIS_PRINCIPAL_Y:
            field = &axis->y;
            field_name = "axis.y";
            break;
        case _AXIS_PRINCIPAL_Z:
            field = &axis->z;
            field_name = "axis.z";
            break;
        default:
            return E_FAIL;
        }
    }
    else
    {
        s_axis_plane_lateral_real *axis = arguments[AXIS_ARGUMENT_OBJECT]->ptrVal;
        switch(property)
        {
        case _AXIS_PLANE_LATERAL_X:
            field = &axis->x;
            field_name = "axis.x";
            break;
        case _AXIS_PLANE_LATERAL_Z:
            field = &axis->z;
            field_name = "axis.z";
            break;
        default:
            return E_FAIL;
        }
    }

    /* The common path validates finite setters before notifying checkpoints,
     * then copies exactly eight bytes. Getters preserve the existing bits. */
    property_map = (s_property_access_map){
        .config_flags = PROPERTY_ACCESS_CONFIG_MACRO_DEFAULT | PROPERTY_ACCESS_CONFIG_BINARY64,
        .id_string = field_name,
        .field = field,
        .type = VT_DECIMAL
    };
    if(writing)
    {
        return property_access_set_member(arguments[AXIS_ARGUMENT_OBJECT]->ptrVal, &property_map, arguments[AXIS_ARGUMENT_VALUE]);
    }
    return property_access_get_member(&property_map, *result);
}

/*
 * Function: openbor_get_axis_plane_lateral_float_property
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Read a native binary64 axis using the historical script API name.
 * Parameters: varlist supplies the axis, property and optional setter value.
 * Returns: The checked property access result without narrowing simulation data.
 */
HRESULT openbor_get_axis_plane_lateral_float_property(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)
{
    /* Share field selection and validation with the other real-valued axes. */
    return dc_axis_real_property(varlist, pretvar, paramCount, false, false);
}


// Caskey, Damon  V.
// 2018-05-14
//
// Return an axis property. Requires
// the handle from axis property
// and property name to access.
HRESULT openbor_get_axis_plane_lateral_int_property(ScriptVariant **varlist , ScriptVariant **pretvar, int paramCount)
{
    #define SELF_NAME       "openbor_get_axis_plane_lateral_int_property(void handle, char property)"
    #define ARG_MINIMUM     2   // Minimum required arguments.
    #define ARG_OBJECT      0   // Handle (pointer to property structure).
    #define ARG_PROPERTY    1   // Property to access.

    s_axis_plane_lateral_int        *handle     = NULL; // Property handle.
    e_axis_plane_lateral_properties property    = 0;    // Property argument.

    // Clear pass by reference argument used to send
    // property data back to calling script.     .
    ScriptVariant_Clear(*pretvar);

    // Map string property name to a
    // matching integer constant.
    mapstrings_axis_plane_lateral_property(varlist, paramCount);

    // Verify arguments. There should at least
    // be a pointer for the property handle and an integer
    // to determine which property constant is accessed.
    if(paramCount < ARG_MINIMUM
       || varlist[ARG_OBJECT]->vt != VT_PTR
       || varlist[ARG_PROPERTY]->vt != VT_INTEGER)
    {
        *pretvar = NULL;
        goto error_local;
    }
    else
    {
        // Populate local vars for readability.
        handle      = (s_axis_plane_lateral_int *)varlist[ARG_OBJECT]->ptrVal;
        property    = (LONG)varlist[ARG_PROPERTY]->lVal;
    }

    // All values are float (DOUBLE) type.
    ScriptVariant_ChangeType(*pretvar, VT_INTEGER);

    switch(property)
    {
        case _AXIS_PLANE_LATERAL_X:

            (*pretvar)->lVal = (LONG)handle->x;

            break;

        case _AXIS_PLANE_LATERAL_Z:

            (*pretvar)->lVal = (LONG)handle->z;

            break;

        default:

            printf("Unsupported property.\n");
            goto error_local;

            break;
    }

    return S_OK;

    error_local:

    printf("You must provide a valid handle and property name: " SELF_NAME "\n");
    *pretvar = NULL;

    return E_FAIL;

    #undef SELF_NAME
    #undef ARG_MINIMUM
    #undef ARG_OBJECT
    #undef ARG_INDEX
}

/*
 * Function: openbor_get_axis_principal_float_property
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Read a native binary64 axis using the historical script API name.
 * Parameters: varlist supplies the axis, property and optional setter value.
 * Returns: The checked property access result without narrowing simulation data.
 */
HRESULT openbor_get_axis_principal_float_property(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)
{
    /* Share field selection and validation with the other real-valued axes. */
    return dc_axis_real_property(varlist, pretvar, paramCount, true, false);
}

// Caskey, Damon  V.
// 2018-05-14
//
// Return an axis property. Requires
// the handle from axis property
// and property name to access.
HRESULT openbor_get_axis_principal_int_property(ScriptVariant **varlist , ScriptVariant **pretvar, int paramCount)
{
    #define SELF_NAME       "openbor_get_axis_principal_int_property(void handle, char property)"
    #define ARG_MINIMUM     2   // Minimum required arguments.
    #define ARG_OBJECT      0   // Handle (pointer to property structure).
    #define ARG_PROPERTY    1   // Property to access.

    s_axis_principal_int        *handle     = NULL; // Property handle.
    e_axis_principal_properties property    = 0;    // Property argument.

    // Clear pass by reference argument used to send
    // property data back to calling script.     .
    ScriptVariant_Clear(*pretvar);

    // Map string property name to a
    // matching integer constant.
    mapstrings_axis_principal_property(varlist, paramCount);

    // Verify arguments. There should at least
    // be a pointer for the property handle and an integer
    // to determine which property constant is accessed.
    if(paramCount < ARG_MINIMUM
       || varlist[ARG_OBJECT]->vt != VT_PTR
       || varlist[ARG_PROPERTY]->vt != VT_INTEGER)
    {
        *pretvar = NULL;
        goto error_local;
    }
    else
    {
        // Populate local vars for readability.
        handle      = (s_axis_principal_int *)varlist[ARG_OBJECT]->ptrVal;
        property    = (LONG)varlist[ARG_PROPERTY]->lVal;
    }

    // All values are float (DOUBLE) type.
    ScriptVariant_ChangeType(*pretvar, VT_INTEGER);

    switch(property)
    {
        case _AXIS_PRINCIPAL_X:

            (*pretvar)->lVal = (LONG)handle->x;

            break;

        case _AXIS_PRINCIPAL_Y:

            (*pretvar)->lVal = (LONG)handle->y;

            break;

        case _AXIS_PRINCIPAL_Z:

            (*pretvar)->lVal = (LONG)handle->z;

            break;

        default:

            printf("Unsupported property.\n");
            goto error_local;

            break;
    }

    return S_OK;

    error_local:

    printf("You must provide a valid handle and property name: " SELF_NAME "\n");
    *pretvar = NULL;

    return E_FAIL;

    #undef SELF_NAME
    #undef ARG_MINIMUM
    #undef ARG_OBJECT
    #undef ARG_INDEX
}

// Caskey, Damon  V.
// 2018-05-14
//
// Return an axis property. Requires
// the handle from axis property
// and property name to access.
HRESULT openbor_get_axis_plane_vertical_int_property(ScriptVariant **varlist , ScriptVariant **pretvar, int paramCount)
{
    #define SELF_NAME       "openbor_get_axis_plane_vertical_int_property(void handle, char property)"
    #define ARG_MINIMUM     2   // Minimum required arguments.
    #define ARG_OBJECT      0   // Handle (pointer to property structure).
    #define ARG_PROPERTY    1   // Property to access.

    s_axis_plane_vertical_int        *handle     = NULL; // Property handle.
    e_axis_plane_vertical_properties property    = 0;    // Property argument.

    // Clear pass by reference argument used to send
    // property data back to calling script.     .
    ScriptVariant_Clear(*pretvar);

    // Map string property name to a
    // matching integer constant.
    mapstrings_axis_plane_vertical_property(varlist, paramCount);

    // Verify arguments. There should at least
    // be a pointer for the property handle and an integer
    // to determine which property constant is accessed.
    if(paramCount < ARG_MINIMUM
       || varlist[ARG_OBJECT]->vt != VT_PTR
       || varlist[ARG_PROPERTY]->vt != VT_INTEGER)
    {
        *pretvar = NULL;
        goto error_local;
    }
    else
    {
        // Populate local vars for readability.
        handle      = (s_axis_plane_vertical_int *)varlist[ARG_OBJECT]->ptrVal;
        property    = (LONG)varlist[ARG_PROPERTY]->lVal;
    }

    // All values are float (DOUBLE) type.
    ScriptVariant_ChangeType(*pretvar, VT_INTEGER);

    switch(property)
    {
        case _AXIS_PLANE_VERTICAL_X:

            (*pretvar)->lVal = (LONG)handle->x;

            break;

        case _AXIS_PLANE_VERTICAL_Y:

            (*pretvar)->lVal = (LONG)handle->y;

            break;

        default:

            printf("Unsupported property.\n");
            goto error_local;

            break;
    }

    return S_OK;

    error_local:

    printf("You must provide a valid handle and property name: " SELF_NAME "\n");
    *pretvar = NULL;

    return E_FAIL;

    #undef SELF_NAME
    #undef ARG_MINIMUM
    #undef ARG_OBJECT
    #undef ARG_INDEX
}

/*
 * Function: openbor_set_axis_plane_lateral_float_property
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Write a native binary64 axis using the historical script API name.
 * Parameters: varlist supplies the axis, property and optional setter value.
 * Returns: The checked property access result without narrowing simulation data.
 */
HRESULT openbor_set_axis_plane_lateral_float_property(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)
{
    /* Share field selection and validation with the other real-valued axes. */
    return dc_axis_real_property(varlist, pretvar, paramCount, false, true);
}

// Caskey, Damon  V.
// 2018-05-14
//
// Mutate an axis property. Requires
// the handle from axis property, property
// name to modify, and the new value.
HRESULT openbor_set_axis_plane_lateral_int_property(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)
{
    #define SELF_NAME           "openbor_set_axis_plane_lateral_float_property(void handle, char property, value)"
    #define ARG_MINIMUM         3   // Minimum required arguments.
    #define ARG_OBJECT          0   // Handle (pointer to property structure).
    #define ARG_PROPERTY        1   // Property to access.
    #define ARG_VALUE           2   // New value to apply.

    int                             result      = S_OK; // Success or error?
    s_axis_plane_lateral_int        *handle     = NULL; // Property handle.
    e_axis_plane_lateral_properties property    = 0;    // Property to access.

    // Value carriers to apply on properties after
    // taken from argument.
    LONG temp_int;

    // Map string property name to a
    // matching integer constant.
    mapstrings_axis_plane_lateral_property(varlist, paramCount);

    // Verify incoming arguments. There should at least
    // be a pointer for the property handle and an integer
    // to determine which property is accessed.
    if(paramCount < ARG_MINIMUM
       || varlist[ARG_OBJECT]->vt != VT_PTR
       || varlist[ARG_PROPERTY]->vt != VT_INTEGER)
    {
        *pretvar = NULL;
        goto error_local;
    }

    // Populate local handle and property vars.
    handle      = (s_axis_plane_lateral_int *)varlist[ARG_OBJECT]->ptrVal;
    property    = (LONG)varlist[ARG_PROPERTY]->lVal;

    // All values are same type for this property set,
    // so we can copy to temp var right here.
    if(!SUCCEEDED(ScriptVariant_IntegerValue(varlist[ARG_VALUE], &temp_int)))
    {
        goto error_local;
    }

    // Which property to modify?
    switch(property)
    {

        case _AXIS_PLANE_LATERAL_X:

            script_checkpoint_before_write(&handle->x, sizeof(handle->x));
            handle->x = temp_int;

            break;

        case _AXIS_PLANE_LATERAL_Z:

            script_checkpoint_before_write(&handle->z, sizeof(handle->z));
            handle->z = temp_int;

            break;

        default:

            printf("Unsupported property.\n");
            goto error_local;

            break;
    }

    return result;

    // Error trapping.
    error_local:

    printf("You must provide a valid binding handle, property, and new value: " SELF_NAME "\n");

    result = E_FAIL;
    return result;

    #undef SELF_NAME
    #undef ARG_MINIMUM
    #undef ARG_OBJECT
    #undef ARG_PROPERTY
    #undef ARG_VALUE
}

/*
 * Function: openbor_set_axis_principal_float_property
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Write a native binary64 axis using the historical script API name.
 * Parameters: varlist supplies the axis, property and optional setter value.
 * Returns: The checked property access result without narrowing simulation data.
 */
HRESULT openbor_set_axis_principal_float_property(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)
{
    /* Share field selection and validation with the other real-valued axes. */
    return dc_axis_real_property(varlist, pretvar, paramCount, true, true);
}

// Caskey, Damon  V.
// 2018-05-14
//
// Mutate an axis property. Requires
// the handle from axis property, property
// name to modify, and the new value.
HRESULT openbor_set_axis_principal_int_property(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)
{
    #define SELF_NAME           "openbor_set_axis_principal_int_property(void handle, char property, value)"
    #define ARG_MINIMUM         3   // Minimum required arguments.
    #define ARG_OBJECT          0   // Handle (pointer to property structure).
    #define ARG_PROPERTY        1   // Property to access.
    #define ARG_VALUE           2   // New value to apply.

    int                         result      = S_OK; // Success or error?
    s_axis_principal_int        *handle     = NULL; // Property handle.
    e_axis_principal_properties property    = 0;    // Property to access.

    // Value carriers to apply on properties after
    // taken from argument.
    LONG temp_int;

    // Map string property name to a
    // matching integer constant.
    mapstrings_axis_plane_lateral_property(varlist, paramCount);

    // Verify incoming arguments. There should at least
    // be a pointer for the property handle and an integer
    // to determine which property is accessed.
    if(paramCount < ARG_MINIMUM
       || varlist[ARG_OBJECT]->vt != VT_PTR
       || varlist[ARG_PROPERTY]->vt != VT_INTEGER)
    {
        *pretvar = NULL;
        goto error_local;
    }

    // Populate local handle and property vars.
    handle      = (s_axis_principal_int *)varlist[ARG_OBJECT]->ptrVal;
    property    = (LONG)varlist[ARG_PROPERTY]->lVal;

    // All values are same type for this property set,
    // so we can copy to temp var right here.
    if(!SUCCEEDED(ScriptVariant_IntegerValue(varlist[ARG_VALUE], &temp_int)))
    {
        goto error_local;
    }

    // Which property to modify?
    switch(property)
    {

        case _AXIS_PRINCIPAL_X:

            script_checkpoint_before_write(&handle->x, sizeof(handle->x));
            handle->x = temp_int;

            break;

        case _AXIS_PRINCIPAL_Y:

            script_checkpoint_before_write(&handle->y, sizeof(handle->y));
            handle->y = temp_int;

            break;

        case _AXIS_PRINCIPAL_Z:

            script_checkpoint_before_write(&handle->z, sizeof(handle->z));
            handle->z = temp_int;

            break;

        default:

            printf("Unsupported property.\n");
            goto error_local;

            break;
    }

    return result;

    // Error trapping.
    error_local:

    printf("You must provide a valid binding handle, property, and new value: " SELF_NAME "\n");

    result = E_FAIL;
    return result;

    #undef SELF_NAME
    #undef ARG_MINIMUM
    #undef ARG_OBJECT
    #undef ARG_PROPERTY
    #undef ARG_VALUE
}

// Caskey, Damon  V.
// 2018-05-14
//
// Mutate an axis property. Requires
// the handle from axis property, property
// name to modify, and the new value.
HRESULT openbor_set_axis_plane_vertical_int_property(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)
{
    #define SELF_NAME           "openbor_set_axis_plane_vertical_int_property(void handle, char property, value)"
    #define ARG_MINIMUM         3   // Minimum required arguments.
    #define ARG_OBJECT          0   // Handle (pointer to property structure).
    #define ARG_PROPERTY        1   // Property to access.
    #define ARG_VALUE           2   // New value to apply.

    int                             result      = S_OK; // Success or error?
    s_axis_plane_vertical_int       *handle     = NULL; // Property handle.
    e_axis_plane_vertical_properties property    = 0;    // Property to access.

    // Value carriers to apply on properties after
    // taken from argument.
    LONG temp_int;

    // Map string property name to a
    // matching integer constant.
    mapstrings_axis_plane_vertical_property(varlist, paramCount);

    // Verify incoming arguments. There should at least
    // be a pointer for the property handle and an integer
    // to determine which property is accessed.
    if(paramCount < ARG_MINIMUM
       || varlist[ARG_OBJECT]->vt != VT_PTR
       || varlist[ARG_PROPERTY]->vt != VT_INTEGER)
    {
        *pretvar = NULL;
        goto error_local;
    }

    // Populate local handle and property vars.
    handle      = (s_axis_plane_vertical_int *)varlist[ARG_OBJECT]->ptrVal;
    property    = (LONG)varlist[ARG_PROPERTY]->lVal;

    // All values are same type for this property set,
    // so we can copy to temp var right here.
    if(!SUCCEEDED(ScriptVariant_IntegerValue(varlist[ARG_VALUE], &temp_int)))
    {
        goto error_local;
    }

    // Which property to modify?
    switch(property)
    {

        case _AXIS_PLANE_VERTICAL_X:

            script_checkpoint_before_write(&handle->x, sizeof(handle->x));
            handle->x = temp_int;

            break;

        case _AXIS_PLANE_VERTICAL_Y:

            script_checkpoint_before_write(&handle->y, sizeof(handle->y));
            handle->y = temp_int;

            break;

        default:

            printf("Unsupported property.\n");
            goto error_local;

            break;
    }

    return result;

    // Error trapping.
    error_local:

    printf("You must provide a valid binding handle, property, and new value: " SELF_NAME "\n");

    result = E_FAIL;
    return result;

    #undef SELF_NAME
    #undef ARG_MINIMUM
    #undef ARG_OBJECT
    #undef ARG_PROPERTY
    #undef ARG_VALUE
}

