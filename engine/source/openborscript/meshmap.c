/*
 * OpenBOR - http://www.chronocrash.com
 * Copyright (c) OpenBOR Team. All rights reserved. See LICENSE.
 *
 * Meshmap authoring has two front ends: level-sheet commands and scripts.
 * Both use the numerical core's validating operations. In particular, script
 * access never exposes writable allocation pointers or a half-loaded image.
 */
#include "scriptcommon.h"
#include "../gamelib/meshmap.h"
#include "../gamelib/meshmap_image.h"
#include "../gamelib/meshmap_render.h"
#include "../gamelib/meshmap_events_runtime.h"
#include "../gamelib/depthmap.h"
#include "../gamelib/gpu.h"
#include "commands.h"

#include <errno.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stddef.h>

typedef enum meshmap_field_type
{
    MESHMAP_FIELD_INT,
    MESHMAP_FIELD_UINT,
    MESHMAP_FIELD_DOUBLE
} meshmap_field_type;

typedef struct meshmap_property_info
{
    int property;
    const char *name;
    size_t offset;
    meshmap_field_type type;
} meshmap_property_info;

/* The table follows the entity-property design, but the numerical terrain core
 * deliberately uses doubles. The common legacy VT_DECIMAL accessor reads a
 * float, so these fields need the correctly sized accessors below. */
#define MAP_FIELD(property, member, kind) \
    { property, #property, offsetof(s_meshmap_config, member), kind }
static const meshmap_property_info meshmap_config_properties[] = {
    MAP_FIELD(MESHMAP_PROPERTY_AXIS, axis, MESHMAP_FIELD_INT),
    MAP_FIELD(MESHMAP_PROPERTY_SIDE, side, MESHMAP_FIELD_INT),
    MAP_FIELD(MESHMAP_PROPERTY_ORIGIN_X, origin.x, MESHMAP_FIELD_DOUBLE),
    MAP_FIELD(MESHMAP_PROPERTY_ORIGIN_Y, origin.y, MESHMAP_FIELD_DOUBLE),
    MAP_FIELD(MESHMAP_PROPERTY_ORIGIN_Z, origin.z, MESHMAP_FIELD_DOUBLE),
    MAP_FIELD(MESHMAP_PROPERTY_MINIMUM, min_height, MESHMAP_FIELD_DOUBLE),
    MAP_FIELD(MESHMAP_PROPERTY_MAXIMUM, max_height, MESHMAP_FIELD_DOUBLE),
    MAP_FIELD(MESHMAP_PROPERTY_SPACING_U, spacing_u, MESHMAP_FIELD_DOUBLE),
    MAP_FIELD(MESHMAP_PROPERTY_SPACING_V, spacing_v, MESHMAP_FIELD_DOUBLE),
    MAP_FIELD(MESHMAP_PROPERTY_SLOPE_LIMIT, slope_limit, MESHMAP_FIELD_DOUBLE),
    MAP_FIELD(MESHMAP_PROPERTY_FLAGS, flags, MESHMAP_FIELD_UINT),
    MAP_FIELD(MESHMAP_PROPERTY_SUPPORT_GROUP, support_group, MESHMAP_FIELD_UINT),
    MAP_FIELD(MESHMAP_PROPERTY_LAYER, layer, MESHMAP_FIELD_INT)
};
#undef MAP_FIELD

/* Map and bank gates have the same field layout and contiguous property order.
 * Sharing this table also keeps their validation and numeric precision equal. */
#define GATE_FIELD(member, kind) { 0, #member, offsetof(s_meshmap_gate, member), kind }
static const meshmap_property_info meshmap_gate_properties[] = {
    GATE_FIELD(enabled, MESHMAP_FIELD_INT),
    GATE_FIELD(mode, MESHMAP_FIELD_INT),
    GATE_FIELD(bounds.min.x, MESHMAP_FIELD_DOUBLE),
    GATE_FIELD(bounds.min.y, MESHMAP_FIELD_DOUBLE),
    GATE_FIELD(bounds.min.z, MESHMAP_FIELD_DOUBLE),
    GATE_FIELD(bounds.max.x, MESHMAP_FIELD_DOUBLE),
    GATE_FIELD(bounds.max.y, MESHMAP_FIELD_DOUBLE),
    GATE_FIELD(bounds.max.z, MESHMAP_FIELD_DOUBLE)
};
#undef GATE_FIELD

static HRESULT meshmap_script_error(const char *function, const char *message)
{
    printf("\nScript error: %s: %s\n", function, message);
    return E_FAIL;
}

static void meshmap_return_int(ScriptVariant *result, int value)
{
    ScriptVariant_ChangeType(result, VT_INTEGER);
    result->lVal = value;
}

static void meshmap_return_uint64(ScriptVariant *result, uint64_t value)
{
    ScriptVariant_ChangeType(result, VT_UINTEGER64);
    result->ullVal = value;
}

static void meshmap_return_double(ScriptVariant *result, double value)
{
    ScriptVariant_ChangeType(result, VT_DECIMAL);
    result->dblVal = value;
}

static void meshmap_return_string(ScriptVariant *result, const char *value)
{
    ScriptVariant_ChangeType(result, VT_STR);
    result->strVal = StrCache_CreateNewFrom(value ? value : "");
}

static int meshmap_script_uint(ScriptVariant *argument, uint64_t maximum, uint64_t *value)
{
    /*
     * Damon V. Caskey - 2026-12-02
     * IDs, indices and masks require nonnegative integer arguments. C unsigned
     * conversion wraps negative signed inputs, so keep this API domain check
     * explicit. Decimal conversion could truncate an index or lose bit 63.
     */
    return argument && (argument->vt & VT_INTANY)
        && SUCCEEDED(ScriptVariant_NonnegativeUnsigned64Value(argument, value))
        && *value <= maximum;
}

/* Public bank selectors are independent bits. Translate a single selector to
 * the numerical core's traversal depth only after validating the complete value. */
static int meshmap_script_bank(ScriptVariant *argument, unsigned *depth)
{
    uint64_t type;
    return meshmap_script_uint(argument, UINT32_MAX, &type)
        && meshmap_bank_depth_from_type((e_meshmap_bank_type)type, depth);
}

static int meshmap_script_int(ScriptVariant *argument, int *value)
{
    int64_t number;
    if(!argument || !(argument->vt & VT_INTANY)
       || FAILED(ScriptVariant_Integer64Value(argument, &number))
       || number < INT_MIN || number > INT_MAX)
    {
        return 0;
    }
    *value = (int)number;
    return 1;
}

static int meshmap_script_number(ScriptVariant *argument, double *value)
{
    return argument && SUCCEEDED(ScriptVariant_DecimalValue(argument, value))
        && isfinite(*value);
}

static int meshmap_script_bool(ScriptVariant *argument, int *value)
{
    return meshmap_script_int(argument, value) && (*value == 0 || *value == 1);
}

static int meshmap_script_handler_path(ScriptVariant *argument, const char **path)
{
    if(argument->vt == VT_STR) { *path = StrCache_Get(argument->strVal); return 1; }
    if(argument->vt == VT_EMPTY || (argument->vt == VT_PTR && !argument->ptrVal))
    { *path = NULL; return 1; }
    return 0;
}

static int meshmap_depth_adjustments(double adjust0, double adjust65535)
{
    return isfinite(adjust0) && isfinite(adjust65535)
        && fabs(adjust0) <= FLT_MAX && fabs(adjust65535) <= FLT_MAX
        && depthmap_adjustments_valid((float)adjust0, (float)adjust65535);
}

static s_meshmap_store *meshmap_script_store(ScriptVariant *argument)
{
    /* Collection pointers are borrowed from the currently loaded level. Compare
     * identity before dereferencing: a handle retained after level unload must
     * fail cleanly instead of being treated as a new collection structure. */
    if(!argument || argument->vt != VT_PTR || !level
       || !level->meshmaps || argument->ptrVal != level->meshmaps)
    {
        return NULL;
    }
    return level->meshmaps;
}

static const meshmap_property_info *meshmap_config_property(int property)
{
    size_t i;
    for(i = 0; i < sizeof(meshmap_config_properties) / sizeof(meshmap_config_properties[0]); ++i)
    {
        if(meshmap_config_properties[i].property == property)
        {
            return &meshmap_config_properties[i];
        }
    }
    return NULL;
}

static void meshmap_field_get(const void *object, const meshmap_property_info *info,
                              ScriptVariant *result)
{
    const unsigned char *field = (const unsigned char *)object + info->offset;
    int signed_value;
    uint32_t unsigned_value;
    double decimal_value;
    switch(info->type)
    {
    case MESHMAP_FIELD_INT:
        memcpy(&signed_value, field, sizeof(signed_value));
        meshmap_return_int(result, signed_value);
        break;
    case MESHMAP_FIELD_UINT:
        memcpy(&unsigned_value, field, sizeof(unsigned_value));
        meshmap_return_uint64(result, unsigned_value);
        break;
    case MESHMAP_FIELD_DOUBLE:
        memcpy(&decimal_value, field, sizeof(decimal_value));
        meshmap_return_double(result, decimal_value);
        break;
    }
}

static int meshmap_field_set(void *object, const meshmap_property_info *info,
                             ScriptVariant *value)
{
    unsigned char *field = (unsigned char *)object + info->offset;
    int signed_value;
    uint64_t wide_value;
    uint32_t unsigned_value;
    double decimal_value;
    switch(info->type)
    {
    case MESHMAP_FIELD_INT:
        if(!meshmap_script_int(value, &signed_value)) return 0;
        memcpy(field, &signed_value, sizeof(signed_value));
        return 1;
    case MESHMAP_FIELD_UINT:
        if(!meshmap_script_uint(value, UINT32_MAX, &wide_value)) return 0;
        unsigned_value = (uint32_t)wide_value;
        memcpy(field, &unsigned_value, sizeof(unsigned_value));
        return 1;
    case MESHMAP_FIELD_DOUBLE:
        if(!meshmap_script_number(value, &decimal_value)) return 0;
        memcpy(field, &decimal_value, sizeof(decimal_value));
        return 1;
    }
    return 0;
}

static uint32_t meshmap_property_flag(int property)
{
    switch(property)
    {
    case MESHMAP_PROPERTY_COLLIDE: return MESHMAP_COLLIDE;
    case MESHMAP_PROPERTY_DRAW: return MESHMAP_DRAW;
    case MESHMAP_PROPERTY_WALKABLE: return MESHMAP_WALKABLE;
    case MESHMAP_PROPERTY_ONE_WAY: return MESHMAP_ONE_WAY;
    case MESHMAP_PROPERTY_DROP_THROUGH: return MESHMAP_DROP_THROUGH;
    default: return 0;
    }
}

/*
 * Read a map by its level-local ID. SAMPLE adds column and row arguments;
 * dimensions and samples remain native integers rather than image colors.
 * SURFACE_* instead adds a world XYZ probe. Native interpolation owns these
 * results so cameras, rider attitude and scenery need no second height field.
 */
HRESULT openbor_get_meshmap_property(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)
{
    const char *function = "get_meshmap_property(collection, id, property [, column, row | world_x, world_y, world_z])";
    s_meshmap_store *store;
    const s_meshmap *map;
    const meshmap_property_info *info;
    uint64_t id, column, row;
    uint32_t flag;
    int property;
    ScriptVariant_Clear(*pretvar);
    if(paramCount < 3 || !(store = meshmap_script_store(varlist[0]))
       || !meshmap_script_uint(varlist[1], MESHMAP_ID_MAX, &id)
       || !meshmap_script_int(varlist[2], &property))
    {
        return meshmap_script_error(function, "expected a current level collection, valid map ID and property constant");
    }
    map = meshmap_get_const(store, (uint32_t)id);
    if(property == MESHMAP_PROPERTY_EXISTS)
    {
        meshmap_return_int(*pretvar, map != NULL);
        return S_OK;
    }
    if(!map) return meshmap_script_error(function, "map does not exist");
    if(property >= MESHMAP_PROPERTY_SURFACE_PRESENT && property <= MESHMAP_PROPERTY_SURFACE_TRIANGLE)
    {
        s_meshmap_vec3 point;
        s_meshmap_sample sample;
        int present;
        if(paramCount != 6 || !meshmap_script_number(varlist[3], &point.x)
           || !meshmap_script_number(varlist[4], &point.y)
           || !meshmap_script_number(varlist[5], &point.z))
            return meshmap_script_error(function, "surface properties require finite world X, Y and Z");
        /* This is a numerical resource probe, independent of entity admission
         * gates and active masks. Missing cells return PRESENT=0 and NULL for
         * other fields, keeping an actual zero-height surface distinguishable.
         * The mapped coordinate is replaced by the sampled surface position. */
        present = meshmap_sample_world(map, point, &sample);
        if(property == MESHMAP_PROPERTY_SURFACE_PRESENT)
            meshmap_return_int(*pretvar, present);
        else if(present)
        {
            switch(property)
            {
            case MESHMAP_PROPERTY_SURFACE_X: meshmap_return_double(*pretvar, sample.position.x); break;
            case MESHMAP_PROPERTY_SURFACE_Y: meshmap_return_double(*pretvar, sample.position.y); break;
            case MESHMAP_PROPERTY_SURFACE_Z: meshmap_return_double(*pretvar, sample.position.z); break;
            case MESHMAP_PROPERTY_SURFACE_NORMAL_X: meshmap_return_double(*pretvar, sample.normal.x); break;
            case MESHMAP_PROPERTY_SURFACE_NORMAL_Y: meshmap_return_double(*pretvar, sample.normal.y); break;
            case MESHMAP_PROPERTY_SURFACE_NORMAL_Z: meshmap_return_double(*pretvar, sample.normal.z); break;
            case MESHMAP_PROPERTY_SURFACE_COLUMN: meshmap_return_uint64(*pretvar, sample.column); break;
            case MESHMAP_PROPERTY_SURFACE_ROW: meshmap_return_uint64(*pretvar, sample.row); break;
            case MESHMAP_PROPERTY_SURFACE_TRIANGLE: meshmap_return_uint64(*pretvar, sample.triangle); break;
            default: break;
            }
        }
        return S_OK;
    }
    info = meshmap_config_property(property);
    if(info)
    {
        meshmap_field_get(&map->config, info, *pretvar);
        return S_OK;
    }
    if(property >= MESHMAP_PROPERTY_GATE_ENABLED && property <= MESHMAP_PROPERTY_MAX_Z)
    {
        meshmap_field_get(&map->gate, &meshmap_gate_properties[property - MESHMAP_PROPERTY_GATE_ENABLED], *pretvar);
        return S_OK;
    }
    flag = meshmap_property_flag(property);
    if(flag)
    {
        meshmap_return_int(*pretvar, (map->config.flags & flag) != 0);
        return S_OK;
    }
    switch(property)
    {
    case MESHMAP_PROPERTY_SCRIPT_ENTER:
    case MESHMAP_PROPERTY_SCRIPT_EXIT:
    case MESHMAP_PROPERTY_SCRIPT_BLOCK:
        meshmap_return_string(*pretvar, meshmap_events_script_get(store, MESHMAP_EVENT_SCOPE_MESH,
            map->id, 1u << (property - MESHMAP_PROPERTY_SCRIPT_ENTER)));
        break;
    case MESHMAP_PROPERTY_OCCUPANT_COUNT:
        meshmap_return_uint64(*pretvar, map->event_watch ? map->event_watch->occupant_count : 0);
        break;
    case MESHMAP_PROPERTY_OCCUPANT:
        if(paramCount != 4 || !meshmap_script_uint(varlist[3], UINT64_MAX - 1, &column))
            return meshmap_script_error(function, "OCCUPANT requires an entity pool ID");
        meshmap_return_int(*pretvar, meshmap_event_watch_contains(map->event_watch, column));
        break;
    case MESHMAP_PROPERTY_ID: meshmap_return_int(*pretvar, (int)map->id); break;
    case MESHMAP_PROPERTY_AREA: meshmap_return_int(*pretvar, meshmap_id_slot(map->id, 0)); break;
    case MESHMAP_PROPERTY_SECTOR: meshmap_return_int(*pretvar, meshmap_id_slot(map->id, 1)); break;
    case MESHMAP_PROPERTY_ROOM: meshmap_return_int(*pretvar, meshmap_id_slot(map->id, 2)); break;
    case MESHMAP_PROPERTY_INDEX: meshmap_return_int(*pretvar, meshmap_id_slot(map->id, 3)); break;
    case MESHMAP_PROPERTY_ENABLED: meshmap_return_int(*pretvar, meshmap_is_active(store, map->id)); break;
    case MESHMAP_PROPERTY_WIDTH: meshmap_return_uint64(*pretvar, map->width); break;
    case MESHMAP_PROPERTY_HEIGHT: meshmap_return_uint64(*pretvar, map->height); break;
    case MESHMAP_PROPERTY_PRESENT_CELLS: meshmap_return_uint64(*pretvar, map->present_cells); break;
    case MESHMAP_PROPERTY_REVISION: meshmap_return_uint64(*pretvar, map->revision); break;
    case MESHMAP_PROPERTY_GENERATION: meshmap_return_uint64(*pretvar, map->generation); break;
    case MESHMAP_PROPERTY_GEOMETRY: meshmap_return_string(*pretvar, map->geometry_path); break;
    case MESHMAP_PROPERTY_ARTWORK: meshmap_return_string(*pretvar, map->artwork_path); break;
    case MESHMAP_PROPERTY_DEPTH: meshmap_return_string(*pretvar, map->depth_path); break;
    case MESHMAP_PROPERTY_DEPTH_ADJUST0:
        meshmap_return_double(*pretvar, map->depth ? ((s_depthmap *)map->depth)->adjust0 : DEPTHMAP_ADJUST0_DEFAULT);
        break;
    case MESHMAP_PROPERTY_DEPTH_ADJUST65535:
        meshmap_return_double(*pretvar, map->depth ? ((s_depthmap *)map->depth)->adjust65535 : DEPTHMAP_ADJUST65535_DEFAULT);
        break;
    case MESHMAP_PROPERTY_SAMPLE:
        if(paramCount != 5 || !map->samples
           || !meshmap_script_uint(varlist[3], UINT32_MAX, &column)
           || !meshmap_script_uint(varlist[4], UINT32_MAX, &row)
           || column >= map->width || row >= map->height)
            return meshmap_script_error(function, "sample column or row is outside the geometry image");
        meshmap_return_int(*pretvar, map->samples[row * map->width + column]);
        break;
    case PROPERTY_ACCESS_DUMP:
        printf("\nMeshmap %u: axis=%d, size=%u x %u, present cells=%zu, revision=%llu\n",
               map->id, map->config.axis, map->width, map->height, map->present_cells,
               (unsigned long long)map->revision);
        for(size_t i = 0; i < sizeof(meshmap_config_properties) / sizeof(meshmap_config_properties[0]); ++i)
        {
            printf("  %d: %s (read/write)\n", meshmap_config_properties[i].property,
                   meshmap_config_properties[i].name);
        }
        break;
    default: return meshmap_script_error(function, "unknown meshmap property");
    }
    return S_OK;
}

/*
 * Validate edits in a temporary descriptor and publish them through the core.
 * This is why setting a spacing to zero or replacing an invalid PNG leaves the
 * previous terrain usable by both the collision and rendering paths.
 */
HRESULT openbor_set_meshmap_property(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)
{
    const char *function = "set_meshmap_property(collection, id, property, value [, column, row | adjust0, adjust65535])";
    s_meshmap_store *store;
    s_meshmap *map;
    s_meshmap_config config;
    s_meshmap_gate gate;
    const meshmap_property_info *info;
    uint64_t id, column, row, sample;
    uint32_t flag;
    int property, enabled, ok = 0;
    char error[512] = {0};
    ScriptVariant_Clear(*pretvar);
    if(paramCount < 4 || !(store = meshmap_script_store(varlist[0]))
       || !meshmap_script_uint(varlist[1], MESHMAP_ID_MAX, &id)
       || !meshmap_script_int(varlist[2], &property))
        return meshmap_script_error(function, "expected a current level collection, valid map ID, property and value");
    map = meshmap_get(store, (uint32_t)id);
    if(property == MESHMAP_PROPERTY_EXISTS)
    {
        if(!meshmap_script_bool(varlist[3], &enabled))
            return meshmap_script_error(function, "EXISTS expects integer 0 or 1");
        ok = enabled ? (map != NULL || meshmap_create(store, (uint32_t)id) != NULL)
                     : (map == NULL || meshmap_remove(store, (uint32_t)id));
    }
    else
    {
        if(!map) return meshmap_script_error(function, "create the map before assigning its properties");
        config = map->config;
        info = meshmap_config_property(property);
        flag = meshmap_property_flag(property);
        if(info)
        {
            ok = meshmap_field_set(&config, info, varlist[3]) && meshmap_configure(map, &config);
        }
        else if(property >= MESHMAP_PROPERTY_GATE_ENABLED && property <= MESHMAP_PROPERTY_MAX_Z)
        {
            gate = map->gate;
            ok = meshmap_field_set(&gate, &meshmap_gate_properties[property - MESHMAP_PROPERTY_GATE_ENABLED], varlist[3])
                && meshmap_set_gate(map, &gate);
        }
        else if(flag)
        {
            if(meshmap_script_bool(varlist[3], &enabled))
            {
                config.flags = enabled ? config.flags | flag : config.flags & ~flag;
                ok = meshmap_configure(map, &config);
            }
        }
        else switch(property)
        {
        case MESHMAP_PROPERTY_SCRIPT_ENTER:
        case MESHMAP_PROPERTY_SCRIPT_EXIT:
        case MESHMAP_PROPERTY_SCRIPT_BLOCK:
        {
            const char *path;
            if(paramCount != 4 || !meshmap_script_handler_path(varlist[3], &path))
                return meshmap_script_error(function, "script properties require a path or NULL()");
            ok = meshmap_events_script_set(store, MESHMAP_EVENT_SCOPE_MESH, map->id,
                1u << (property - MESHMAP_PROPERTY_SCRIPT_ENTER), path, error, sizeof(error));
            break;
        }
        case MESHMAP_PROPERTY_ENABLED:
            ok = meshmap_script_bool(varlist[3], &enabled) && meshmap_set_active(store, map->id, enabled);
            break;
        case MESHMAP_PROPERTY_SAMPLE:
            ok = paramCount == 6
                && meshmap_script_uint(varlist[3], UINT16_MAX, &sample)
                && meshmap_script_uint(varlist[4], UINT32_MAX, &column)
                && meshmap_script_uint(varlist[5], UINT32_MAX, &row)
                && meshmap_set_sample(map, (uint32_t)column, (uint32_t)row, (uint16_t)sample);
            break;
        case MESHMAP_PROPERTY_GEOMETRY:
            if(varlist[3]->vt == VT_STR)
                ok = meshmap_image_replace_geometry(map, StrCache_Get(varlist[3]->strVal), packfile, error, sizeof(error));
            break;
        case MESHMAP_PROPERTY_ARTWORK:
            if(varlist[3]->vt == VT_STR)
                ok = meshmap_image_replace_artwork(map, StrCache_Get(varlist[3]->strVal), packfile, error, sizeof(error));
            break;
        case MESHMAP_PROPERTY_DEPTH:
        {
            double adjust0 = DEPTHMAP_ADJUST0_DEFAULT;
            double adjust65535 = DEPTHMAP_ADJUST65535_DEFAULT;
            if(varlist[3]->vt != VT_STR || (paramCount != 4 && paramCount != 6)
               || (paramCount == 6 && (!meshmap_script_number(varlist[4], &adjust0)
                   || !meshmap_script_number(varlist[5], &adjust65535)))
               || !meshmap_depth_adjustments(adjust0, adjust65535))
                return meshmap_script_error(function, "DEPTH expects a PNG path and optional finite adjust0, adjust65535 endpoints");
            ok = meshmap_image_replace_depth(map, StrCache_Get(varlist[3]->strVal), packfile,
                    (float)adjust0, (float)adjust65535, error, sizeof(error));
            break;
        }
        default: return meshmap_script_error(function, "property is read-only or unknown");
        }
    }
    if(!ok) return meshmap_script_error(function, error[0] ? error : "invalid value or allocation failure; previous map retained");
    meshmap_return_int(*pretvar, 1);
    return S_OK;
}

/* The named hierarchy also includes individual mesh leaves. Common owner
 * properties reuse the mesh API so resource lifetime and validation follow
 * the same path as direct mesh access. Child-slot properties apply to banks. */
static int meshmap_leaf_property(int property)
{
    if(property >= MESHMAP_BANK_PROPERTY_GATE_ENABLED && property <= MESHMAP_BANK_PROPERTY_MAX_Z)
        return MESHMAP_PROPERTY_GATE_ENABLED + property - MESHMAP_BANK_PROPERTY_GATE_ENABLED;
    switch(property)
    {
    case MESHMAP_BANK_PROPERTY_EXISTS: return MESHMAP_PROPERTY_EXISTS;
    case MESHMAP_BANK_PROPERTY_SCRIPT_ENTER: return MESHMAP_PROPERTY_SCRIPT_ENTER;
    case MESHMAP_BANK_PROPERTY_SCRIPT_EXIT: return MESHMAP_PROPERTY_SCRIPT_EXIT;
    case MESHMAP_BANK_PROPERTY_OCCUPANT_COUNT: return MESHMAP_PROPERTY_OCCUPANT_COUNT;
    case MESHMAP_BANK_PROPERTY_OCCUPANT: return MESHMAP_PROPERTY_OCCUPANT;
    case MESHMAP_BANK_PROPERTY_GENERATION: return MESHMAP_PROPERTY_GENERATION;
    case PROPERTY_ACCESS_DUMP: return PROPERTY_ACCESS_DUMP;
    default: return -1;
    }
}

static HRESULT meshmap_script_leaf_access(const char *function, s_meshmap_store *store,
                                          uint32_t id, int property, int write,
                                          ScriptVariant **varlist, ScriptVariant **pretvar,
                                          int paramCount)
{
    ScriptVariant mapped_property;
    ScriptVariant *arguments[5] = {varlist[0], varlist[2], &mapped_property};
    HRESULT result;
    int mapped, i;
    if(property == MESHMAP_BANK_PROPERTY_DEPTH)
    {
        if(write) return meshmap_script_error(function, "DEPTH is read-only");
        if(!meshmap_get(store, id)) return meshmap_script_error(function, "mesh does not exist");
        meshmap_return_int(*pretvar, MESHMAP_BANK_MESH);
        return S_OK;
    }
    mapped = meshmap_leaf_property(property);
    if(mapped < 0)
        return meshmap_script_error(function, "property does not apply to an individual mesh");
    ScriptVariant_Init(&mapped_property);
    ScriptVariant_ChangeType(&mapped_property, VT_INTEGER);
    mapped_property.lVal = mapped;
    for(i = 4; i < paramCount; ++i) arguments[i - 1] = varlist[i];
    result = write ? openbor_set_meshmap_property(arguments, pretvar, paramCount - 1)
                   : openbor_get_meshmap_property(arguments, pretvar, paramCount - 1);
    ScriptVariant_Clear(&mapped_property);
    return result;
}

static unsigned meshmap_mask_count(uint64_t mask)
{
    unsigned count = 0;
    while(mask) { mask &= mask - 1; ++count; }
    return count;
}

/* Diagnostics list ordinary slot indices, as in native text authoring. Keeping this
 * conversion at the output boundary leaves the sparse traversal unchanged
 * while avoiding a hexadecimal mask that creators would have to decode. */
static void meshmap_dump_slots(const char *label, uint64_t mask)
{
    unsigned slot;
    printf("  %s:", label);
    if(!mask) printf(" none");
    for(slot = 0; slot < MESHMAP_BANK_SLOTS; ++slot)
    {
        if(mask & (UINT64_C(1) << slot)) printf(" %u", slot);
    }
    printf("\n");
}

HRESULT openbor_get_meshmap_bank_property(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)
{
    const char *function = "get_meshmap_bank_property(collection, bank_type, prefix, property [, index])";
    s_meshmap_store *store;
    s_meshmap_bank *bank;
    unsigned depth;
    uint64_t prefix, slot = 0;
    int property, indexed;
    ScriptVariant_Clear(*pretvar);
    if(paramCount < 4 || !(store = meshmap_script_store(varlist[0]))
       || !meshmap_script_bank(varlist[1], &depth)
       || !meshmap_script_uint(varlist[2], MESHMAP_ID_MAX, &prefix)
       || !meshmap_script_int(varlist[3], &property))
        return meshmap_script_error(function, "expected collection, one MESHMAP_BANK_LEVEL/AREA/SECTOR/ROOM/MESH selector, packed prefix and property");
    indexed = property == MESHMAP_BANK_PROPERTY_CHILD_PRESENT
        || property == MESHMAP_BANK_PROPERTY_CHILD_ACTIVE
        || property == MESHMAP_BANK_PROPERTY_OCCUPANT;
    if(indexed)
    {
        if(paramCount != 5 || !meshmap_script_uint(varlist[4],
            property == MESHMAP_BANK_PROPERTY_OCCUPANT ? UINT64_MAX - 1 : MESHMAP_BANK_SLOTS - 1, &slot))
            return meshmap_script_error(function, "indexed property requires a valid child slot or entity pool ID");
    }
    else if(paramCount != 4)
        return meshmap_script_error(function, "only indexed properties accept an extra argument");
    if(depth == MESHMAP_EVENT_SCOPE_MESH)
        return meshmap_script_leaf_access(function, store, (uint32_t)prefix, property, 0,
                                          varlist, pretvar, paramCount);
    bank = meshmap_bank_get(store, (unsigned)depth, (uint32_t)prefix, 0);
    if(property == MESHMAP_BANK_PROPERTY_EXISTS)
    {
        meshmap_return_int(*pretvar, bank != NULL);
        return S_OK;
    }
    if(!bank) return meshmap_script_error(function, "bank does not exist");
    if(property >= MESHMAP_BANK_PROPERTY_GATE_ENABLED && property <= MESHMAP_BANK_PROPERTY_MAX_Z)
    {
        meshmap_field_get(&bank->gate, &meshmap_gate_properties[property - MESHMAP_BANK_PROPERTY_GATE_ENABLED], *pretvar);
        return S_OK;
    }
    switch(property)
    {
    case MESHMAP_BANK_PROPERTY_SCRIPT_ENTER:
    case MESHMAP_BANK_PROPERTY_SCRIPT_EXIT:
        meshmap_return_string(*pretvar, meshmap_events_script_get(store, (unsigned)depth, (uint32_t)prefix,
            1u << (property - MESHMAP_BANK_PROPERTY_SCRIPT_ENTER)));
        break;
    case MESHMAP_BANK_PROPERTY_OCCUPANT_COUNT:
        meshmap_return_uint64(*pretvar, bank->event_watch ? bank->event_watch->occupant_count : 0);
        break;
    case MESHMAP_BANK_PROPERTY_OCCUPANT:
        meshmap_return_int(*pretvar, meshmap_event_watch_contains(bank->event_watch, slot));
        break;
    case MESHMAP_BANK_PROPERTY_GENERATION:
        meshmap_return_uint64(*pretvar, bank->generation);
        break;
    case MESHMAP_BANK_PROPERTY_DEPTH:
        meshmap_return_int(*pretvar, meshmap_bank_type_from_depth(bank->depth));
        break;
    case MESHMAP_BANK_PROPERTY_PRESENT_MASK: meshmap_return_uint64(*pretvar, bank->present_mask); break;
    case MESHMAP_BANK_PROPERTY_ACTIVE_MASK: meshmap_return_uint64(*pretvar, bank->active_mask); break;
    case MESHMAP_BANK_PROPERTY_CHILD_COUNT: meshmap_return_int(*pretvar, meshmap_mask_count(bank->present_mask)); break;
    case MESHMAP_BANK_PROPERTY_CHILD_PRESENT:
        meshmap_return_int(*pretvar, (bank->present_mask & (UINT64_C(1) << slot)) != 0);
        break;
    case MESHMAP_BANK_PROPERTY_CHILD_ACTIVE:
        /* This reads the bank's local selection. Inactive ancestors still
         * suppresses traversal; use a map's ENABLED for the complete path. */
        meshmap_return_int(*pretvar, (bank->active_mask & (UINT64_C(1) << slot)) != 0);
        break;
    case PROPERTY_ACCESS_DUMP:
        printf("\nMeshmap %s bank:\n", meshmap_bank_type_name(meshmap_bank_type_from_depth(bank->depth)));
        meshmap_dump_slots("present", bank->present_mask);
        meshmap_dump_slots("active", bank->active_mask);
        break;
    default: return meshmap_script_error(function, "unknown bank property");
    }
    return S_OK;
}

HRESULT openbor_set_meshmap_bank_property(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)
{
    const char *function = "set_meshmap_bank_property(collection, bank_type, prefix, property, value [, slot])";
    s_meshmap_store *store;
    s_meshmap_bank *bank;
    s_meshmap_gate gate;
    unsigned depth;
    uint64_t prefix, mask, slot = 0;
    int property, enabled, ok = 0;
    ScriptVariant_Clear(*pretvar);
    if(paramCount < 5 || !(store = meshmap_script_store(varlist[0]))
       || !meshmap_script_bank(varlist[1], &depth)
       || !meshmap_script_uint(varlist[2], MESHMAP_ID_MAX, &prefix)
       || !meshmap_script_int(varlist[3], &property))
        return meshmap_script_error(function, "expected collection, one MESHMAP_BANK_LEVEL/AREA/SECTOR/ROOM/MESH selector, packed prefix, property and value");
    /* Validate argument shape before any allocation or mutation. Following the
     * SAMPLE setter, the value precedes its extra index. Ordinary properties
     * remain exact-arity calls, so accidental trailing indices cannot hide. */
    if(property == MESHMAP_BANK_PROPERTY_CHILD_ACTIVE)
    {
        if(paramCount != 6 || !meshmap_script_uint(varlist[5], MESHMAP_BANK_SLOTS - 1, &slot)
           || !meshmap_script_bool(varlist[4], &enabled))
            return meshmap_script_error(function, "CHILD_ACTIVE requires value 0 or 1 followed by an integer slot from 0 through 63");
    }
    else if(paramCount != 5)
        return meshmap_script_error(function, "only CHILD_ACTIVE accepts a slot argument");
    if(depth == MESHMAP_EVENT_SCOPE_MESH)
        return meshmap_script_leaf_access(function, store, (uint32_t)prefix, property, 1,
                                          varlist, pretvar, paramCount);
    bank = meshmap_bank_get(store, (unsigned)depth, (uint32_t)prefix, 0);
    if(property == MESHMAP_BANK_PROPERTY_EXISTS)
    {
        if(!meshmap_script_bool(varlist[4], &enabled))
            return meshmap_script_error(function, "EXISTS expects integer 0 or 1");
        ok = enabled ? (bank != NULL || meshmap_bank_get(store, (unsigned)depth, (uint32_t)prefix, 1) != NULL)
                     : (!bank || meshmap_bank_remove(store, (unsigned)depth, (uint32_t)prefix));
    }
    else
    {
        if(!bank) return meshmap_script_error(function, "create the bank before assigning its properties");
        if(property == MESHMAP_BANK_PROPERTY_SCRIPT_ENTER || property == MESHMAP_BANK_PROPERTY_SCRIPT_EXIT)
        {
            const char *path;
            char error[512] = {0};
            if(!meshmap_script_handler_path(varlist[4], &path))
                return meshmap_script_error(function, "script properties require a path or NULL()");
            ok = meshmap_events_script_set(store, (unsigned)depth, (uint32_t)prefix,
                1u << (property - MESHMAP_BANK_PROPERTY_SCRIPT_ENTER), path, error, sizeof(error));
            if(!ok && error[0]) return meshmap_script_error(function, error);
        }
        else if(property == MESHMAP_BANK_PROPERTY_ACTIVE_MASK)
            ok = meshmap_script_uint(varlist[4], UINT64_MAX, &mask) && meshmap_bank_set_mask(bank, mask);
        else if(property == MESHMAP_BANK_PROPERTY_CHILD_ACTIVE)
            ok = meshmap_bank_set_slot(bank, (unsigned)slot, enabled);
        else if(property >= MESHMAP_BANK_PROPERTY_GATE_ENABLED && property <= MESHMAP_BANK_PROPERTY_MAX_Z)
        {
            gate = bank->gate;
            ok = meshmap_field_set(&gate, &meshmap_gate_properties[property - MESHMAP_BANK_PROPERTY_GATE_ENABLED], varlist[4])
                && meshmap_bank_set_gate(bank, &gate);
        }
        else return meshmap_script_error(function, "property is read-only or unknown");
    }
    if(!ok) return meshmap_script_error(function, "invalid bank value or allocation failure; previous bank retained");
    meshmap_return_int(*pretvar, 1);
    return S_OK;
}

/*
 * A view is a three-row projection: screen-X numerator, screen-Y numerator,
 * and perspective denominator W. Native clipping and triangle submission keep
 * projected terrain out of the per-vertex script loop. Passing an ordinary
 * screen handle also lets the caller draw into an existing split-screen view.
 */
static HRESULT meshmap_script_draw(ScriptVariant **arguments, ScriptVariant **result,
                                    int count, int projected)
{
    const char *function = projected ? "draw_meshmap_projected" : "draw_meshmap";
    s_meshmap_store *store;
    s_meshmap_view view;
    const s_meshmap *map;
    s_screen *target;
    const s_drawmethod *method;
    uint64_t id;
    double offset_x = 0.0, offset_y = 0.0;
    int i;
    ScriptVariant_Clear(*result);
    if(count < 4 || !(store = meshmap_script_store(arguments[0]))
       || !meshmap_script_uint(arguments[1], MESHMAP_ID_MAX, &id)
       || arguments[2]->vt != VT_PTR || !arguments[2]->ptrVal)
        return meshmap_script_error(function, "expected collection, map ID, destination screen and drawmethod (or NULL)");
    target = arguments[2]->ptrVal;
    if(target->magic != screen_magic)
        return meshmap_script_error(function, "destination pointer is not a screen");
    if(arguments[3]->vt != VT_PTR && arguments[3]->vt != VT_EMPTY
       && !(arguments[3]->vt == VT_INTEGER && arguments[3]->lVal == 0))
        return meshmap_script_error(function, "drawmethod must be a drawmethod handle or NULL");
    method = arguments[3]->vt == VT_PTR ? arguments[3]->ptrVal : NULL;
    if(method && method->object_type != OBJECT_TYPE_DRAWMETHOD)
        return meshmap_script_error(function, "drawmethod pointer has the wrong object type");
    meshmap_view_orthographic(&view, 0.0, 0.0);
    if(projected)
    {
        if(count != 16 && count != 17)
            return meshmap_script_error(function, "expected 12 projection coefficients and optional positive near-W");
        for(i = 0; i < 12; ++i)
        {
            if(!meshmap_script_number(arguments[4 + i], &view.projection[i]))
                return meshmap_script_error(function, "projection coefficients must be finite numbers");
        }
        if(count == 17 && (!meshmap_script_number(arguments[16], &view.near_w) || view.near_w <= 0.0))
            return meshmap_script_error(function, "near-W must be a finite positive number");
    }
    else
    {
        if(count != 4 && count != 6)
            return meshmap_script_error(function, "optional screen offsets require both X and Y");
        if(count == 6 && (!meshmap_script_number(arguments[4], &offset_x)
                         || !meshmap_script_number(arguments[5], &offset_y)))
            return meshmap_script_error(function, "screen offsets must be finite numbers");
        meshmap_view_orthographic(&view, offset_x, offset_y);
    }
    if(!(map = meshmap_get_const(store, (uint32_t)id)))
        return meshmap_script_error(function, "map does not exist");
    /* Direct composition uses the map's current layer. Queued drawing keeps
     * its separately captured layer and does not pass through this wrapper. */
    if(gpu_depth_active(target)) gpu_depth_set_layer(map->config.layer);
    meshmap_return_int(*result, meshmap_draw(store, (uint32_t)id, target, &view, method));
    return S_OK;
}

HRESULT openbor_draw_meshmap(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)
{
    return meshmap_script_draw(varlist, pretvar, paramCount, 0);
}

HRESULT openbor_draw_meshmap_projected(ScriptVariant **varlist, ScriptVariant **pretvar, int paramCount)
{
    return meshmap_script_draw(varlist, pretvar, paramCount, 1);
}

static int meshmap_text_error(char *error, size_t capacity, const char *message)
{
    if(error && capacity) snprintf(error, capacity, "%s", message);
    return 0;
}

static int meshmap_text_uint(const char *text, uint64_t maximum, uint64_t *value)
{
    char *end;
    const char *digits;
    unsigned long long parsed;
    if(!text || !text[0] || text[0] == '-') return 0;
    digits = text[0] == '+' ? text + 1 : text;
    errno = 0;
    parsed = strtoull(text, &end, digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X') ? 16 : 10);
    if(errno || end == text || *end || parsed > maximum) return 0;
    *value = (uint64_t)parsed;
    return 1;
}

static int meshmap_text_int(const char *text, int *value)
{
    char *end;
    const char *digits;
    long parsed;
    if(!text || !text[0]) return 0;
    digits = text[0] == '+' || text[0] == '-' ? text + 1 : text;
    errno = 0;
    parsed = strtol(text, &end, digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X') ? 16 : 10);
    if(errno || end == text || *end || parsed < INT_MIN || parsed > INT_MAX) return 0;
    *value = (int)parsed;
    return 1;
}

static int meshmap_text_number(const char *text, double *value)
{
    char *end;
    if(!text || !text[0]) return 0;
    errno = 0;
    *value = strtod(text, &end);
    return !errno && end != text && !*end && isfinite(*value);
}

static int meshmap_text_axis(const char *text, e_meshmap_axis *axis)
{
    uint64_t number;
    if(!text) return 0;
    if(!strcmp(text, "x") || !strcmp(text, "X")) *axis = MESHMAP_AXIS_X;
    else if(!strcmp(text, "y") || !strcmp(text, "Y")) *axis = MESHMAP_AXIS_Y;
    else if(!strcmp(text, "z") || !strcmp(text, "Z")) *axis = MESHMAP_AXIS_Z;
    else if(meshmap_text_uint(text, 2, &number)) *axis = (e_meshmap_axis)number;
    else return 0;
    return 1;
}

/* Names select an owner in the level -> area -> sector -> room -> mesh path.
 * Numeric text and combinations are rejected because each command selects
 * one owner. Mesh leaves use the same range and handler validation as banks. */
static int meshmap_text_bank(const char *text, unsigned *depth)
{
    static const e_meshmap_bank_type types[] = {
        MESHMAP_BANK_LEVEL, MESHMAP_BANK_AREA, MESHMAP_BANK_SECTOR,
        MESHMAP_BANK_ROOM, MESHMAP_BANK_MESH
    };
    size_t i;
    if(!text) return 0;
    for(i = 0; i < sizeof(types) / sizeof(*types); ++i)
        if(!stricmp(text, meshmap_bank_type_name(types[i])))
            return meshmap_bank_depth_from_type(types[i], depth);
    return 0;
}

/*
 * Level authors select behavior by name, as they do for move_config and the
 * other native flag commands. Build a replacement in local storage, then hand
 * it to the validating configuration setter only after every name is known.
 * There is intentionally no integer fallback: a mistyped or old numeric flag
 * declaration must not silently enable a different combination of behavior.
 * "none" contributes no options; "default" and "all" are named combinations.
 */
static int meshmap_text_config(size_t count, const char *const *arguments, uint32_t *flags)
{
    static const struct
    {
        const char *name;
        uint32_t value;
    } options[] = {
        {"none", MESHMAP_FLAGS_NONE},
        {"default", MESHMAP_FLAGS_DEFAULT},
        {"all", MESHMAP_FLAGS_ALL},
        {"collide", MESHMAP_COLLIDE},
        {"draw", MESHMAP_DRAW},
        {"walkable", MESHMAP_WALKABLE},
        {"one_way", MESHMAP_ONE_WAY},
        {"drop_through", MESHMAP_DROP_THROUGH}
    };
    uint32_t replacement = MESHMAP_FLAGS_NONE;
    size_t i, j;

    for(i = 0; i < count; ++i)
    {
        if(!arguments[i]) return 0;
        for(j = 0; j < sizeof(options) / sizeof(*options); ++j)
        {
            if(!stricmp(arguments[i], options[j].name))
            {
                replacement |= options[j].value;
                break;
            }
        }
        if(j == sizeof(options) / sizeof(*options)) return 0;
    }
    *flags = replacement;
    return count != 0;
}

/*
 * Child slots remain ordinary numeric indices. The "slots" keyword separates
 * their list from a packed integer, so an old raw selection cannot silently
 * become a child index. The alternative "none" and "all" forms stand alone;
 * "all" refers only to children already present in this bank.
 *
 * Collect the complete selection before updating the bank. Repeated indices
 * are harmless. An invalid or absent slot rejects the whole command, preserving
 * the previous active selection even if earlier indices were valid.
 */
static int meshmap_text_slots(size_t count, const char *const *arguments,
                              const s_meshmap_bank *bank, uint64_t *selection)
{
    uint64_t replacement = 0, slot;
    size_t i;
    if(!count || !arguments[0]) return 0;
    if(count == 1 && !stricmp(arguments[0], "none"))
    {
        *selection = 0;
        return 1;
    }
    if(count == 1 && !stricmp(arguments[0], "all"))
    {
        *selection = bank->present_mask;
        return 1;
    }
    if(count < 2 || stricmp(arguments[0], "slots")) return 0;
    for(i = 1; i < count; ++i)
    {
        if(!meshmap_text_uint(arguments[i], MESHMAP_BANK_SLOTS - 1u, &slot)
           || !(bank->present_mask & (UINT64_C(1) << slot))) return 0;
        replacement |= UINT64_C(1) << slot;
    }
    *selection = replacement;
    return 1;
}

static int meshmap_text_address(const char *const *arguments, unsigned slots, uint32_t *id)
{
    uint64_t address[4] = {0, 0, 0, 0};
    unsigned i;
    for(i = 0; i < slots; ++i)
        if(!meshmap_text_uint(arguments[i], 63, &address[i])) return 0;
    return meshmap_pack_id((unsigned)address[0], (unsigned)address[1],
                           (unsigned)address[2], (unsigned)address[3], id);
}

static int meshmap_text_gate(const char *const *arguments, int has_mode, s_meshmap_gate *gate)
{
    uint64_t mode = MESHMAP_GATE_POSITION;
    memset(gate, 0, sizeof(*gate));
    gate->enabled = 1;
    if(!meshmap_text_number(arguments[0], &gate->bounds.min.x)
       || !meshmap_text_number(arguments[1], &gate->bounds.min.y)
       || !meshmap_text_number(arguments[2], &gate->bounds.min.z)
       || !meshmap_text_number(arguments[3], &gate->bounds.max.x)
       || !meshmap_text_number(arguments[4], &gate->bounds.max.y)
       || !meshmap_text_number(arguments[5], &gate->bounds.max.z)
       || (has_mode && !meshmap_text_uint(arguments[6], MESHMAP_GATE_BODY, &mode)))
        return 0;
    gate->mode = (e_meshmap_gate_mode)mode;
    return meshmap_gate_valid(gate);
}

/* Allocate authoring storage only after the caller validates its declaration.
 * Selecting an address or rejecting malformed data must not populate banks. */
static s_meshmap_store *meshmap_text_require_store(char *error, size_t error_capacity)
{
    if(!level->meshmaps && !(level->meshmaps = meshmap_store_create()))
        meshmap_text_error(error, error_capacity, "out of memory creating the meshmap collection");
    return level->meshmaps;
}

/* Like the collision property upserts, the first valid setting installs the
 * defaults, while later settings reuse the selected object without resetting
 * its resources, gates, activation or previously authored properties. */
static s_meshmap *meshmap_text_upsert_selected(uint32_t id, char *error, size_t error_capacity)
{
    s_meshmap_store *store = meshmap_text_require_store(error, error_capacity);
    s_meshmap *map;
    if(!store) return NULL;
    map = meshmap_create(store, id);
    if(!map) meshmap_text_error(error, error_capacity, "out of memory creating the selected meshmap");
    return map;
}

static int meshmap_text_configure_selected(uint32_t id, const s_meshmap_config *config,
                                           char *error, size_t error_capacity)
{
    s_meshmap *map;
    /* Validate a new object's values before allocating it. The core setter
     * then also checks an existing object's image dimensions before committing. */
    if(!meshmap_config_valid(config))
        return meshmap_text_error(error, error_capacity, "invalid meshmap configuration");
    map = meshmap_text_upsert_selected(id, error, error_capacity);
    if(!map) return 0;
    if(!meshmap_configure(map, config))
        return meshmap_text_error(error, error_capacity, "meshmap settings are invalid for the selected geometry");
    return 1;
}

/*
 * meshmap_index follows collision.index: validate and remember a target, but
 * allocate nothing until a property needs storage. The loader owns this context
 * and initializes it to address zero for each level. Every other command keeps
 * that selection unchanged, so creators can configure an object in any order,
 * switch to another address, then return to update only selected properties.
 *
 * Bank commands derive their ancestor prefix from the same selection. Their
 * ranges remain authored values; loading geometry does not infer or reset them.
 * Geometry and texture are staged independently, preserving the selected
 * object's other properties if either resource fails validation.
 */
int meshmap_level_command(s_meshmap_authoring_context *context, int command,
                          size_t count, const char *const *arguments,
                          char *error, size_t error_capacity)
{
    s_meshmap_store *store;
    s_meshmap *map;
    s_meshmap_bank *bank;
    s_meshmap_config config;
    s_meshmap_gate gate;
    uint32_t id;
    unsigned depth = 0;
    uint64_t value, mask;
    size_t first_bound = 1;
    int enabled;
    if(error && error_capacity) error[0] = '\0';
    if(!context || !level || !arguments || !count)
        return meshmap_text_error(error, error_capacity, "meshmap command requires a loaded level and authoring context");

    if(command == CMD_LEVEL_MESHMAP_INDEX)
    {
        if(count != 5 || !meshmap_text_address(arguments + 1, 4, &id))
            return meshmap_text_error(error, error_capacity, "meshmap_index expects area sector room index, each from 0 through 63");
        context->id = id;
        return 1;
    }
    id = context->id;
    if(id > MESHMAP_ID_MAX)
        return meshmap_text_error(error, error_capacity, "meshmap authoring context has an invalid selected address");

    store = level->meshmaps;
    map = meshmap_get(store, id);
    if(map) config = map->config;
    else meshmap_config_default(&config);

    switch(command)
    {
    case CMD_LEVEL_MESHMAP_SCRIPT_ENTER:
    case CMD_LEVEL_MESHMAP_SCRIPT_EXIT:
    case CMD_LEVEL_MESHMAP_SCRIPT_BLOCK:
    {
        unsigned kind = command == CMD_LEVEL_MESHMAP_SCRIPT_ENTER ? MESHMAP_EVENT_ENTER :
            command == CMD_LEVEL_MESHMAP_SCRIPT_EXIT ? MESHMAP_EVENT_EXIT : MESHMAP_EVENT_BLOCK;
        if(count != 2)
            return meshmap_text_error(error, error_capacity, "meshmap script command expects a path or none");
        map = meshmap_text_upsert_selected(id, error, error_capacity);
        return map && meshmap_events_script_set(level->meshmaps, MESHMAP_EVENT_SCOPE_MESH, id,
            kind, stricmp(arguments[1], "none") ? arguments[1] : NULL, error, error_capacity);
    }
    case CMD_LEVEL_MESHMAP_BANK_SCRIPT_ENTER:
    case CMD_LEVEL_MESHMAP_BANK_SCRIPT_EXIT:
        if(count != 3 || !meshmap_text_bank(arguments[1], &depth))
            return meshmap_text_error(error, error_capacity, "meshmap bank script expects level, area, sector, room or mesh, followed by a path or none");
        store = meshmap_text_require_store(error, error_capacity);
        if(!store) return 0;
        if(depth == MESHMAP_EVENT_SCOPE_MESH)
        {
            if(!meshmap_text_upsert_selected(id, error, error_capacity)) return 0;
        }
        else if(!meshmap_bank_get(store, depth, id, 1)) return 0;
        return meshmap_events_script_set(store, depth, id,
            command == CMD_LEVEL_MESHMAP_BANK_SCRIPT_ENTER ? MESHMAP_EVENT_ENTER : MESHMAP_EVENT_EXIT,
            stricmp(arguments[2], "none") ? arguments[2] : NULL, error, error_capacity);
    case CMD_LEVEL_MESHMAP_GEOMETRY:
        if(count != 5)
            return meshmap_text_error(error, error_capacity,
                "meshmap_geometry expects axis minimum maximum geometry_png for the selected index");
        if(!meshmap_text_axis(arguments[1], &config.axis)
           || !meshmap_text_number(arguments[2], &config.min_height)
           || !meshmap_text_number(arguments[3], &config.max_height)
           || !meshmap_config_valid(&config))
            return meshmap_text_error(error, error_capacity, "meshmap_geometry has an invalid axis or displacement range");
        store = meshmap_text_require_store(error, error_capacity);
        if(!store) return 0;
        return meshmap_image_apply_geometry(store, id, &config, arguments[4],
                                            packfile, error, error_capacity);

    case CMD_LEVEL_MESHMAP_POSITION:
        if(count != 4 || !meshmap_text_number(arguments[1], &config.origin.x)
           || !meshmap_text_number(arguments[2], &config.origin.y)
           || !meshmap_text_number(arguments[3], &config.origin.z)
           || !meshmap_config_valid(&config))
            return meshmap_text_error(error, error_capacity, "meshmap_position expects finite X Y Z coordinates");
        return meshmap_text_configure_selected(id, &config, error, error_capacity);

    case CMD_LEVEL_MESHMAP_TEXTURE:
        if(count != 2 || !arguments[1] || !arguments[1][0])
            return meshmap_text_error(error, error_capacity,
                "meshmap_texture expects texture_png or none for the selected index");
        store = meshmap_text_require_store(error, error_capacity);
        if(!store) return 0;
        return meshmap_image_apply_texture(store, id,
            !stricmp(arguments[1], "none") ? "" : arguments[1],
            packfile, error, error_capacity);

    case CMD_LEVEL_MESHMAP_DEPTH:
    {
        double adjust0 = DEPTHMAP_ADJUST0_DEFAULT;
        double adjust65535 = DEPTHMAP_ADJUST65535_DEFAULT;
        const char *filename;
        if(count == 2 && arguments[1] && !stricmp(arguments[1], "none"))
            filename = "";
        else if(count == 4 && arguments[3] && arguments[3][0]
                && meshmap_text_number(arguments[1], &adjust0)
                && meshmap_text_number(arguments[2], &adjust65535)
                && meshmap_depth_adjustments(adjust0, adjust65535))
            filename = arguments[3];
        else
            return meshmap_text_error(error, error_capacity,
                "meshmap_depth expects finite adjust0 adjust65535 depth_png, or none, for the selected index");
        store = meshmap_text_require_store(error, error_capacity);
        if(!store) return 0;
        return meshmap_image_apply_depth(store, id, filename, packfile,
                    (float)adjust0, (float)adjust65535, error, error_capacity);
    }

    case CMD_LEVEL_MESHMAP_SPACING:
        if(count != 3 || !meshmap_text_number(arguments[1], &config.spacing_u)
           || !meshmap_text_number(arguments[2], &config.spacing_v)
           || !meshmap_config_valid(&config))
            return meshmap_text_error(error, error_capacity, "meshmap_spacing expects positive finite U and V spacing");
        return meshmap_text_configure_selected(id, &config, error, error_capacity);

    case CMD_LEVEL_MESHMAP_CONFIG:
        if(count < 2 || !meshmap_text_config(count - 1, arguments + 1, &config.flags))
            return meshmap_text_error(error, error_capacity,
                "meshmap_config expects collide draw walkable one_way drop_through none default or all");
        return meshmap_text_configure_selected(id, &config, error, error_capacity);

    case CMD_LEVEL_MESHMAP_SIDE:
        if(count != 2 || !meshmap_text_uint(arguments[1], MESHMAP_SIDE_POSITIVE, &value))
            return meshmap_text_error(error, error_capacity, "meshmap_side expects 0 (negative) or 1 (positive)");
        config.side = (e_meshmap_side)value;
        return meshmap_text_configure_selected(id, &config, error, error_capacity);

    case CMD_LEVEL_MESHMAP_SUPPORT_GROUP:
        if(count != 2 || !meshmap_text_uint(arguments[1], UINT32_MAX, &value))
            return meshmap_text_error(error, error_capacity, "meshmap_support_group expects an unsigned 32-bit group ID");
        config.support_group = (uint32_t)value;
        return meshmap_text_configure_selected(id, &config, error, error_capacity);

    case CMD_LEVEL_MESHMAP_SLOPE_LIMIT:
        if(count != 2 || !meshmap_text_number(arguments[1], &config.slope_limit)
           || !meshmap_config_valid(&config))
            return meshmap_text_error(error, error_capacity, "meshmap_slope_limit expects a finite angle from 0 through 90 degrees");
        return meshmap_text_configure_selected(id, &config, error, error_capacity);

    case CMD_LEVEL_MESHMAP_LAYER:
        if(count != 2 || !meshmap_text_int(arguments[1], &config.layer))
            return meshmap_text_error(error, error_capacity, "meshmap_layer expects a signed integer");
        return meshmap_text_configure_selected(id, &config, error, error_capacity);

    case CMD_LEVEL_MESHMAP_ACTIVE:
        if(count != 2 || !meshmap_text_int(arguments[1], &enabled)
           || (enabled != 0 && enabled != 1))
            return meshmap_text_error(error, error_capacity, "meshmap_active expects integer 0 or 1");
        map = meshmap_text_upsert_selected(id, error, error_capacity);
        if(!map) return 0;
        if(!meshmap_set_active(map->owner, id, enabled))
            return meshmap_text_error(error, error_capacity, "could not update the selected meshmap activation");
        return 1;

    case CMD_LEVEL_MESHMAP_BOUNDS:
        if((count != 7 && count != 8) || !meshmap_text_gate(arguments + 1, count == 8, &gate))
            return meshmap_text_error(error, error_capacity, "meshmap_bounds expects min_x min_y min_z max_x max_y max_z [gate_mode]");
        map = meshmap_text_upsert_selected(id, error, error_capacity);
        if(!map) return 0;
        if(!meshmap_set_gate(map, &gate))
            return meshmap_text_error(error, error_capacity, "could not configure the selected meshmap bounds");
        return 1;

    case CMD_LEVEL_MESHMAP_AREA: depth = 1; break;
    case CMD_LEVEL_MESHMAP_SECTOR: depth = 2; break;
    case CMD_LEVEL_MESHMAP_ROOM: depth = 3; break;
    case CMD_LEVEL_MESHMAP_BANK:
        if((count != 8 && count != 9) || !meshmap_text_bank(arguments[1], &depth))
            return meshmap_text_error(error, error_capacity, "meshmap_bank expects level, area, sector, room or mesh, followed by min_x min_y min_z max_x max_y max_z [gate_mode]");
        first_bound = 2;
        break;

    case CMD_LEVEL_MESHMAP_MASK:
        if(count < 3 || !meshmap_text_bank(arguments[1], &depth)
           || depth == MESHMAP_EVENT_SCOPE_MESH
           || !(bank = meshmap_bank_get(store, (unsigned)depth, id, 0))
           || !meshmap_text_slots(count - 2, arguments + 2, bank, &mask)
           || !meshmap_bank_set_mask(bank, mask))
            return meshmap_text_error(error, error_capacity,
                "meshmap_mask expects level, area, sector or room for an existing bank, followed by none, all, or slots and existing child indices from 0 through 63; individual meshes have no child slots");
        return 1;
    default:
        return meshmap_text_error(error, error_capacity, "unknown meshmap command");
    }

    if((count != first_bound + 6 && count != first_bound + 7)
       || !meshmap_text_gate(arguments + first_bound, count == first_bound + 7, &gate))
        return meshmap_text_error(error, error_capacity, "meshmap bank bounds expect min_x min_y min_z max_x max_y max_z [gate_mode]");
    if(depth == MESHMAP_EVENT_SCOPE_MESH)
    {
        map = meshmap_text_upsert_selected(id, error, error_capacity);
        if(!map || !meshmap_set_gate(map, &gate))
            return meshmap_text_error(error, error_capacity, "could not configure the selected mesh bounds");
        return 1;
    }
    store = meshmap_text_require_store(error, error_capacity);
    if(!store) return 0;
    bank = meshmap_bank_get(store, (unsigned)depth, id, 1);
    if(!bank || !meshmap_bank_set_gate(bank, &gate))
        return meshmap_text_error(error, error_capacity, "could not configure the selected meshmap bank");
    return 1;
}
