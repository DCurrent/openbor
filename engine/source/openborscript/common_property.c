#include "scriptcommon.h"
#include "NativeFloat.h"
#include "ScriptDecimal.h"
#include <float.h>
#include <inttypes.h>
#include <limits.h>

#if CHAR_BIT != 8 || FLT_RADIX != 2 || FLT_MANT_DIG != 24 || FLT_MAX_EXP != 128 || FLT_MIN_EXP != -125
#error "Compact presentation decimal properties require IEEE binary32 float storage"
#endif
typedef char NativeProperty_Binary32SizeRequired[(sizeof(float) == sizeof(uint32_t)) ? 1 : -1];

extern int max_attack_types;

/* Damon V. Caskey - 2026-12-02
 * Compare integer address intervals rather than ordering or subtracting
 * unrelated C pointers. The supported 64-bit targets provide uintptr_t;
 * subtraction happens only after the lower bound check and never wraps.
 * No candidate resource is dereferenced to determine its ownership.
 */
static int checkpoint_field_within(const void *field, size_t size,
    const void *owner, size_t owner_size)
{
    uintptr_t first, base;
    if(!field || !owner || !size || size > owner_size) return 0;
    first = (uintptr_t)field;
    base = (uintptr_t)owner;
    return first >= base && first - base <= owner_size - size;
}

void script_checkpoint_before_write(const void *field, size_t size)
{
    size_t slot;
    size_t attack_slots = max_attack_types >= 0 ? (size_t)max_attack_types + 1 : 0;
    for(slot = 0; slot < entity_pool_capacity(); ++slot)
    {
        entity *owner = entity_pool_get((uint64_t)slot);
        if(!owner || !owner->exists) continue;
        if(checkpoint_field_within(field, size, owner, sizeof(*owner))
           || checkpoint_field_within(field, size, owner->drawmethod,
                sizeof(*owner->drawmethod))
           || checkpoint_field_within(field, size, owner->item_properties,
                sizeof(*owner->item_properties))
           || checkpoint_field_within(field, size, owner->recursive_effect_collection,
                MAX_RECURSIVE_EFFECTS * sizeof(*owner->recursive_effect_collection)))
            return;
        if(attack_slots && attack_slots <= SIZE_MAX / sizeof(*owner->defense)
           && checkpoint_field_within(field, size, owner->defense,
                attack_slots * sizeof(*owner->defense))) return;
        if(attack_slots && attack_slots <= SIZE_MAX / sizeof(*owner->offense)
           && checkpoint_field_within(field, size, owner->offense,
                attack_slots * sizeof(*owner->offense))) return;
    }
    entity_checkpoint_resources_changed();
}

void script_checkpoint_before_pointer_write(const void *field)
{
    size_t slot, effect;
    for(slot = 0; slot < entity_pool_capacity(); ++slot)
    {
        entity *owner = entity_pool_get((uint64_t)slot);
        if(!owner || !owner->exists) continue;
        /* Native callbacks and entity relationships are captured as typed
         * selections. Resource and allocation pointers deliberately are not.
         */
#define CHECKPOINT_RELATION(member) if(field == &owner->member) return
        CHECKPOINT_RELATION(collided_entity);
        CHECKPOINT_RELATION(custom_target);
        CHECKPOINT_RELATION(grabbing);
        CHECKPOINT_RELATION(hithead);
        CHECKPOINT_RELATION(landed_on_platform);
        CHECKPOINT_RELATION(lasthit);
        CHECKPOINT_RELATION(link);
        CHECKPOINT_RELATION(opponent);
        CHECKPOINT_RELATION(owner);
        CHECKPOINT_RELATION(parent);
        CHECKPOINT_RELATION(subentity);
        CHECKPOINT_RELATION(weapent);
        CHECKPOINT_RELATION(binding.target);
        CHECKPOINT_RELATION(takeaction);
        CHECKPOINT_RELATION(think);
        CHECKPOINT_RELATION(takedamage);
        CHECKPOINT_RELATION(trymove);
#undef CHECKPOINT_RELATION
        if(owner->recursive_effect_collection)
            for(effect = 0; effect < MAX_RECURSIVE_EFFECTS; ++effect)
                if(field == &owner->recursive_effect_collection[effect].owner) return;
    }
    entity_checkpoint_resources_changed();
}

/*
 * Damon V. Caskey
 * 2026-11-29
 * Script integers are 32-bit, while channels and Boolean flags use their own
 * native storage types. Honor those types for reads, writes, and dumps so
 * property access cannot consume or overwrite neighboring fields. Unsigned
 * byte assignment preserves channel wrapping. Native bool assignment retains
 * the named entity setters' conversion and produces a valid Boolean value
 * for the build's bool definition.
 */
static inline LONG property_access_get_property_integer(const s_property_access_map* property_map)
{
    if (property_map->config_flags & PROPERTY_ACCESS_CONFIG_UNSIGNED_BYTE)
    {
        return *(const unsigned char*)property_map->field;
    }
    if (property_map->config_flags & PROPERTY_ACCESS_CONFIG_BOOLEAN)
    {
        return *(const bool*)property_map->field;
    }
    return *(const LONG*)property_map->field;
}

static inline void property_access_set_property_integer(const s_property_access_map* property_map, const LONG value)
{
    if (property_map->config_flags & PROPERTY_ACCESS_CONFIG_UNSIGNED_BYTE)
    {
        *(unsigned char*)property_map->field = (unsigned char)value;
    }
    else if (property_map->config_flags & PROPERTY_ACCESS_CONFIG_BOOLEAN)
    {
        *(bool*)property_map->field = (bool)value;
    }
    else
    {
        *(LONG*)property_map->field = value;
    }
}

/*
 * Function: property_access_get_property_float_bits
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Widen native float storage without host denormal or NaN handling.
 * Parameters: field points to the mapped binary32 property storage.
 * Returns: Its binary64 encoding, preserving sign and all NaN payload bits.
 */
static inline uint64_t property_access_get_property_float_bits(const void *field)
{
    uint32_t native_bits;

    /* Copy the representation before widening, including for packed owners. */
    memcpy(&native_bits, field, sizeof(native_bits));
    return NativeFloat_Widen(native_bits);
}

/*
 * Function: property_access_set_property_float_bits
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Publish a previously validated binary32 property representation.
 * Parameters: field points to property storage; native_bits is the new value.
 * Returns: Nothing; the caller has already validated and announced the write.
 */
static inline void property_access_set_property_float_bits(const void *field,
    uint32_t native_bits)
{
    /* The four-byte write preserves adjacent fields and performs no rounding. */
    memcpy((void *)field, &native_bits, sizeof(native_bits));
}

/*
 * Function: property_access_get_property_decimal_bits
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Read the native representation selected by the property map.
 * Parameters: property_map identifies the field and its binary32/binary64 width.
 * Returns: Binary64 bits without evaluating signaling NaNs or subnormal values.
 */
static inline uint64_t property_access_get_property_decimal_bits(
    const s_property_access_map *property_map)
{
    uint64_t decimal_bits;

    /* Simulation already stores the script format. Copy all eight bytes even
     * for packed fields; only compact presentation values require widening. */
    if(property_map->config_flags & PROPERTY_ACCESS_CONFIG_BINARY64)
    {
        memcpy(&decimal_bits, property_map->field, sizeof(decimal_bits));
        return decimal_bits;
    }
    return property_access_get_property_float_bits(property_map->field);
}

/*
* Caskey, Damon V.
* 2023-04-17
*
* Accepts property map, the number of
* items in property list, and an acting 
* object or NULL. Dumps all available 
* property meta info to log. If acting 
* object supplied, dump includes property 
* values.
*/
void property_access_dump_members(property_access_map get_property_map, const int member_count, const void* acting_object) {

    int i;
    size_t id_string_length;
    size_t id_string_length_max = 10;
    char fixed_string[MAX_NAME_LEN] = { 0 };
    char access_type_text[20] = { 0 }; // Increased size for safety

    s_property_access_map property_map;

    // Find the longest property ID string for column width
    for (i = 0; i < member_count; i++){

		// Get the property map for the current index
        property_map = get_property_map(acting_object, i);

        if (property_map.config_flags)
        {
            id_string_length = strlen(property_map.id_string);

			// Update the maximum length if the current ID string is longer

            if (id_string_length > id_string_length_max) {
                id_string_length_max = id_string_length;
            }
        }
    }

    // Print table title and object pointer if supplied
    printf("\n\n Property List:");
    
    if (acting_object)
    {
        printf(" %p", acting_object);
    }

    // Print header row
    printf("\n\t | %-5s | %-*s | %-10s | %-12s | %s ",
        "Index", (int)id_string_length_max, "ID", "Type", "Access", "Value");

    // Print each property row
    for (i = 0; i < member_count; i++)
    {
        property_map = get_property_map(acting_object, i);

        access_type_text[0] = '\0';

        if (property_map.config_flags)
        {
            // Use snprintf for safe string concatenation
            if (property_map.config_flags & PROPERTY_ACCESS_CONFIG_READ)
            {
                snprintf(access_type_text, sizeof(access_type_text), "Read");
            }

            if (property_map.config_flags & PROPERTY_ACCESS_CONFIG_WRITE) {

				// Check if access_type_text is not empty before concatenating
                if (access_type_text[0] != '\0')
                {
                    strncat(access_type_text, ", Write", sizeof(access_type_text) - strlen(access_type_text) - 1);
                }
                else
                {
                    snprintf(access_type_text, sizeof(access_type_text), "Write");
                }
            }

            printf("\n\t | %-5d | %-*s | %10s | %-12s",
                i, (int)id_string_length_max, property_map.id_string,
                script_variant_meta_list[property_map.type].id_string, access_type_text);

            if (acting_object) {
				
                // Get the property type
                switch (property_map.type) {

                case VT_EMPTY:
                    printf(" | %s", "NULL (Undefined)");
                    break;

                case VT_INTEGER:
                    printf(" | %d", property_access_get_property_integer(&property_map));
                    break;

                case VT_INTEGER64:
                    printf(" | %" PRId64, *(const int64_t*)property_map.field);
                    break;

                case VT_UINTEGER64:
                    printf(" | %" PRIu64, *(const uint64_t*)property_map.field);
                    break;

                case VT_PTR:
                    if (property_map.config_flags & PROPERTY_ACCESS_CONFIG_STATIC_POINTER)
                        printf(" | %p", property_map.field);
                    else
                        printf(" | %p", *(void**)property_map.field);
                    break;

                case VT_DECIMAL:
                {
                    uint64_t decimal_bits = property_access_get_property_decimal_bits(&property_map);
                    DOUBLE displayed_value;

                    /* Format diagnostics only after reading the complete representation. */
                    memcpy(&displayed_value, &decimal_bits, sizeof(decimal_bits));
                    printf(" | %f", displayed_value);
                    break;
                }

                case VT_STR:
                    if (property_map.config_flags & PROPERTY_ACCESS_CONFIG_STATIC_LENGTH) {
                        memcpy(fixed_string, *(char(*)[MAX_NAME_LEN])property_map.field, MAX_NAME_LEN);
                        printf(" | %s", fixed_string);
                    }
                    else {
                        printf(" | %s", *(char**)property_map.field);
                    }
                    break;
                }
            }
            else {
				
                // If no acting object, just print NA
                printf(" | %s", "NA");
            }
        }
    }

    printf("\n\n");
}

/*
* Caskey, Damon V.
* 2023-04-17
* 
* Accept a completed property map pointer
* and return variable parameter.
* 
* Populates return var from the property 
* map field's value and property type.
*/
HRESULT property_access_get_member(const s_property_access_map* property_map, ScriptVariant* pretvar) {

    //printf("\n property_access_get_member() \n");

    char fixed_string[MAX_NAME_LEN] = { 0 };

    if (property_map == NULL || property_map->field == NULL) {
        printf("\n\n Error: Null pointer passed to a property access get function. \n");
        return E_FAIL;
    }

    //printf("\n property_map->type: %d", property_map->type);

    /* Damon V. Caskey - 2026-12-02
     * Capture entity identity at the producer boundary, never by inspecting
     * an untyped script pointer later during checkpoint capture. */
    if(property_map->type == VT_PTR &&
       (property_map->config_flags & PROPERTY_ACCESS_CONFIG_ENTITY_REFERENCE))
    {
        return ScriptVariant_SetEntity(pretvar, *(entity **)property_map->field);
    }
    /* Damon V. Caskey - 2026-12-02
     * Establish container identity only at the typed property producer. */
    if(property_map->type == VT_PTR &&
       (property_map->config_flags & PROPERTY_ACCESS_CONFIG_VARLIST_REFERENCE))
    {
        return ScriptVariant_SetVarlist(pretvar, *(Varlist **)property_map->field);
    }

    ScriptVariant_ChangeType(pretvar, property_map->type);


    switch (property_map->type)
    {
    case VT_INTEGER:

        //printf("\n\t VT_INTEGER");
        pretvar->lVal = property_access_get_property_integer(property_map);
        break;

    case VT_INTEGER64:

        //printf("\n\t VT_INTEGER64");
        pretvar->llVal = *(int64_t*)property_map->field;
        break;

    case VT_UINTEGER64:

        //printf("\n\t VT_UINTEGER64");
        pretvar->ullVal = *(uint64_t*)property_map->field;
        break;

    case VT_PTR:

        //printf("\n\t VT_PTR");

        if (property_map->config_flags & PROPERTY_ACCESS_CONFIG_STATIC_POINTER)
        {
            pretvar->ptrVal = (void*)property_map->field;
        }
        else
        {
            pretvar->ptrVal = *(void**)property_map->field;
        }
        break;
    case VT_DECIMAL:
    {
        uint64_t decimal_bits = property_access_get_property_decimal_bits(property_map);

        /* Keep even signaling NaN and subnormal reads out of floating code. */
        memcpy(&pretvar->dblVal, &decimal_bits, sizeof(decimal_bits));
        break;
    }
    case VT_STR:        

        //printf("\n\t VT_STR");

        if (property_map->config_flags & PROPERTY_ACCESS_CONFIG_STATIC_LENGTH) {            
            memcpy(fixed_string, *(char(*)[MAX_NAME_LEN])property_map->field, MAX_NAME_LEN);
            pretvar->strVal = StrCache_Pop(MAX_NAME_LEN);
            memcpy(StrCache_Get(pretvar->strVal), fixed_string, MAX_NAME_LEN);
        }
        else {
            pretvar->strVal = StrCache_CreateNewFrom(*(char**)property_map->field);
        }

        break;
    case VT_EMPTY:

        //printf("\n\t VT_EMPTY");
        break;
    }

    //printf("\n property_access_get_member OK.");

    return S_OK;
}

/*
* Caskey, Damon V.
* 2023-04-19
* 
* Accepts an object, a completed property
* map pointer, and a value argument. 
*
* Populates the property map's field value
* map from value argument and its property 
* type.
*/
/*
 * Damon V. Caskey
 * 2026-12-02
 * Validate the complete conversion before writing a property. Returning
 * success after a refused conversion hides a script error and leaves replay
 * dependent on an earlier value. Native dispatch propagates E_FAIL as a
 * script exception. Read the union only after establishing its actual type.
 */
HRESULT property_access_set_member(const void* const acting_object, const s_property_access_map* property_map, ScriptVariant* acting_value) {

    LONG    temp_int;
    DOUBLE decimal_value;
    char temp_buffer[MAX_NAME_LEN] = {0};
    int64_t temp_int64;
    uint64_t temp_uint64;
    ScriptVariantStringView text;
    char *destination;

    (void)acting_object;
    
    if (property_map == NULL || property_map->field == NULL || acting_value == NULL) {
        printf("\n\n Error: Null pointer passed to a property access set function. \n");
        return E_FAIL;
    }

    /*
    * If not read only, then populate the
    * property based on its variable type.
    */
    if (property_map->config_flags & PROPERTY_ACCESS_CONFIG_WRITE) {

        switch (property_map->type) {

        case VT_INTEGER:

            if (FAILED(ScriptVariant_IntegerValue(acting_value, &temp_int)))
                goto invalid_value;
            script_checkpoint_before_write(property_map->field,
                property_map->config_flags & PROPERTY_ACCESS_CONFIG_UNSIGNED_BYTE
                    ? sizeof(unsigned char)
                    : property_map->config_flags & PROPERTY_ACCESS_CONFIG_BOOLEAN
                        ? sizeof(bool) : sizeof(LONG));
            property_access_set_property_integer(property_map, temp_int);
            return S_OK;

        case VT_INTEGER64:

            if (FAILED(ScriptVariant_Integer64Value(acting_value, &temp_int64)))
                goto invalid_value;
            script_checkpoint_before_write(property_map->field, sizeof(int64_t));
            *(int64_t*)property_map->field = temp_int64;
            return S_OK;

        case VT_UINTEGER64:

            if (FAILED(ScriptVariant_Unsigned64Value(acting_value, &temp_uint64)))
                goto invalid_value;
            script_checkpoint_before_write(property_map->field, sizeof(uint64_t));
            *(uint64_t*)property_map->field = temp_uint64;
            return S_OK;

        case VT_PTR:

            if (acting_value->vt != VT_PTR)
                goto invalid_value;
            script_checkpoint_before_pointer_write(property_map->field);
            *(void**)property_map->field = acting_value->ptrVal;
            return S_OK;

        case VT_DECIMAL:
        {
            uint64_t decimal_bits;
            uint32_t native_bits;

            /* Promote integers to the single script decimal carrier. The map
             * then selects a direct simulation write or presentation narrowing. */
            if(FAILED(ScriptVariant_DecimalValue(acting_value, &decimal_value)))
            {
                goto invalid_value;
            }
            memcpy(&decimal_bits, &decimal_value, sizeof(decimal_bits));
            if(property_map->config_flags & PROPERTY_ACCESS_CONFIG_BINARY64)
            {
                /* Simulation values keep their original precision. Inspect
                 * their encoding before either notifying checkpoints or
                 * touching the live field, including on nonfinite rejection. */
                if(!ScriptDecimal_IsFinite(decimal_bits))
                {
                    ScriptVariant_NumericError("property simulation conversion",
                        "simulation decimal field requires a finite binary64 value",
                        acting_value, NULL);
                    return E_FAIL;
                }
                script_checkpoint_before_write(property_map->field, sizeof(decimal_bits));
                memcpy((void *)property_map->field, &decimal_bits, sizeof(decimal_bits));
                return S_OK;
            }
            if(NativeFloat_Narrow(decimal_bits, &native_bits) != NATIVE_FLOAT_OK)
            {
                ScriptVariant_NumericError("property float conversion",
                    "decimal cannot be represented by the finite native float field",
                    acting_value, NULL);
                return E_FAIL;
            }
            /* Rejection cannot retire a resource generation or modify bytes. */
            script_checkpoint_before_write(property_map->field, sizeof(float));
            property_access_set_property_float_bits(property_map->field, native_bits);
            return S_OK;
        }

        case VT_STR:

            if (acting_value->vt != VT_STR ||
                FAILED(ScriptVariant_GetStringView(acting_value, NULL, 0, &text)))
                goto invalid_value;

            if (property_map->config_flags & PROPERTY_ACCESS_CONFIG_STATIC_LENGTH) {

                if (text.length >= sizeof(temp_buffer))
                    goto invalid_value;
                script_checkpoint_before_write(property_map->field, MAX_NAME_LEN);
                memcpy(temp_buffer, text.string, text.length);
                memcpy((void*)property_map->field, temp_buffer, MAX_NAME_LEN);
            }
            else{
                /* Pointer-backed maps carry no capacity or ownership. Some
                 * strings alias model-cache storage, so replacing/freeing the
                 * pointer here is unsafe. The current text length establishes
                 * a minimum writable capacity for same-size or shorter text. */
                destination = *(char**)property_map->field;
                if (!destination || text.length > strlen(destination))
                    goto invalid_value;
                entity_checkpoint_resources_changed();
                memmove(destination, text.string, text.length + 1);
            }

            return S_OK;

        case VT_EMPTY:
            
            return S_OK;

        default:
            goto invalid_value;
        }
    }
    else {

        printf("\n\n Warning: %s is a read only pointer. Use the appropriate sub property function to modify values. \n", property_map->id_string);
    }

    return S_OK;

invalid_value:
    printf("\nScript error: property %s cannot accept variant type %u or its value.\n",
        property_map->id_string ? property_map->id_string : "(unnamed)",
        (unsigned)acting_value->vt);
    return E_FAIL;
}
