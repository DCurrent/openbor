/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <inttypes.h>
#include <float.h>
#include <math.h>
#include "globals.h"
#include "ScriptVariant.h"
#include "ScriptVariantInteger.h"
#include "NumericText.h"
#include "ScriptDecimal.h"
#include "ScriptProfiler.inc"

/* Engine-owned fatal exit, also supplied by standalone interpreter hosts. */
extern void borShutdown(int status, const char *msg, ...);

/* Finite/range guards are part of the script contract, not optimizations. */
#if defined(__FAST_MATH__) || (defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__ > 0)
#error "ScriptVariant requires strict floating-point semantics; disable fast/finite-only math"
#endif
#if CHAR_BIT != 8 || FLT_RADIX != 2 || DBL_MANT_DIG != 53 || DBL_MAX_EXP != 1024 || DBL_MIN_EXP != -1021
#error "ScriptVariant decimals require IEEE binary64 storage"
#endif
typedef char ScriptVariant_Binary64SizeRequired[(sizeof(DOUBLE) == sizeof(uint64_t)) ? 1 : -1];

/*
 * Function: ScriptVariant_DecimalBits
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Read decimal storage without asking the floating-point unit to
 *          interpret subnormals, signed zero or nonfinite payloads.
 * Parameters: value is a valid decimal variant, including packed storage.
 * Returns: Its original binary64 encoding in an unsigned integer.
 */
static uint64_t ScriptVariant_DecimalBits(const ScriptVariant *value)
{
    uint64_t bits;

    /* Copy through integer storage so packed variants need no aligned access. */
    memcpy(&bits, &value->dblVal, sizeof(bits));
    return bits;
}

/*
 * Damon V. Caskey
 * 2026-12-05
 * Route diagnostic events through one storage-aware boundary. The current
 * VT_DECIMAL is still binary64; the separate-carrier migration will change
 * only the tagged storage read and width here, not the creator interface.
 */
void ScriptVariant_ProfileCarrier(const char *operation, const ScriptVariant *value)
{
    if((script_profiler_mask & SCRIPT_PROFILER_FLOAT_CARRIER) &&
       value && value->vt == VT_DECIMAL)
    {
        ScriptProfiler_LogBits(operation, ScriptVariant_DecimalBits(value), 64);
    }
}

#define STRCACHE_INC      64

/*
* Caskey, Damon V.
* 2023-04-17
* 
* Populate a list of metadata for
* each variant type.
*/
const s_script_variant_meta script_variant_meta_list[] = {
    [VT_EMPTY] = {
        .id_string = "VT_EMPTY",
        .print_format = "%s",
    },

    [VT_INTEGER] = {
        .id_string = "VT_INTEGER",
        .print_format = "%" PRId32,
    },

    [VT_DECIMAL] = {
        .id_string = "VT_DECIMAL",
        .print_format = "%f",
    },

    [VT_INTEGER64] = {
        .id_string = "VT_INTEGER64",
        .print_format = "%" PRId64,
    },

    [VT_UINTEGER64] = {
        .id_string = "VT_UINTEGER64",
        .print_format = "%" PRIu64,
    },

    [VT_PTR] = {
        .id_string = "VT_PTR",
        .print_format = "%p",
    },

    [VT_STR] = {
        .id_string = "VT_STR",
        .print_format = "%s",
    },
};

typedef struct
{
    int len;
    int ref;
    CHAR *str;
} Varstr;

// use string cache to cut the memory usage down, because not all variants are string, no need to give each of them an array
Varstr *strcache = NULL;
int   strcache_size = 0;
int   strcache_top = -1;
int  *strcache_index = NULL;

/*
 * Damon V. Caskey
 * 2026-12-02
 *
 * Cache indices can be reused after a clear. Checkpoint owners bind to this
 * lifetime instead of treating a retained index as a persistent identity.
 * Zero remains retired after exhaustion; ordinary string operations continue.
 */
static uint64_t strcache_lifetime = UINT64_C(1);

uint64_t StrCache_GetLifetime(void)
{
    return strcache_lifetime;
}

//clear the string cache
void StrCache_Clear()
{
    int i;

    if(strcache_lifetime == UINT64_MAX)
    {
        strcache_lifetime = 0;
    }
    else if(strcache_lifetime)
    {
        strcache_lifetime++;
    }

    if(strcache)
    {
        for(i = 0; i < strcache_size; i++)
        {
            if(strcache[i].str)
            {
                free(strcache[i].str);
            }
            strcache[i].str = NULL;
        }
        free(strcache);
        strcache = NULL;
    }
    if(strcache_index)
    {
        free(strcache_index);
        strcache_index = NULL;
    }
    strcache_size = 0;
    strcache_top = -1;
}

/* Lazy allocation preserves the lifetime, including numeric-only captures. */
static void StrCache_Allocate(void)
{
    int i;
    strcache = calloc(STRCACHE_INC, sizeof(*strcache));
    strcache_index = malloc(sizeof(*strcache_index) * STRCACHE_INC);
    for(i = 0; i < STRCACHE_INC; i++)
    {
        strcache[i].str = NULL;
        strcache_index[i] = i;
    }
    strcache_size = STRCACHE_INC;
    strcache_top = strcache_size - 1;
}

// explicit reinitialization retires the old string cache
void StrCache_Init()
{
    StrCache_Clear();
    StrCache_Allocate();
}

// unrefs a string
void StrCache_Collect(int index)
{
    assert(index >= 0);
    assert(strcache[index].ref > 0);

    strcache[index].ref--;
    if(!strcache[index].ref)
    {
        //assert(strcache_top+1<strcache_size);
        free(strcache[index].str);
        strcache[index].str = NULL;
        strcache_index[++strcache_top] = index;
    }
}

int StrCache_Pop(int length)
{
    int i;

    assert(length >= 0);

    if(strcache_size == 0)
    {
        StrCache_Allocate();
    }
    if(strcache_top < 0) // realloc
    {
        __reallocto(strcache, strcache_size, strcache_size + STRCACHE_INC);
        __reallocto(strcache_index, strcache_size, strcache_size + STRCACHE_INC);
        for(i = 0; i < STRCACHE_INC; i++)
        {
            strcache_index[i] = strcache_size + i;
        }

        memset(strcache + strcache_size, 0, sizeof(*strcache) * STRCACHE_INC);

        //printf("debug: dumping string cache....\n");
        //for(i=0; i<strcache_size; i++)
        //	printf("\t\"%s\"  %d\n", strcache[i].str, strcache[i].ref);

        strcache_size += STRCACHE_INC;
        strcache_top += STRCACHE_INC;

        //printf("debug: string cache resized to %d \n", strcache_size);
    }
    i = strcache_index[strcache_top--];
    strcache[i].str = malloc(length + 1);
    strcache[i].str[0] = 0;
    strcache[i].str[length] = 0;
    strcache[i].len = length;
    strcache[i].ref = 1;
    return i;
}

int StrCache_CreateNewFrom(const CHAR *str)
{
    int len = strlen(str);
    int strVal = StrCache_Pop(len);
    memcpy(StrCache_Get(strVal), str, len + 1);
    return strVal;
}

CHAR *StrCache_Get(int index)
{
    assert(index >= 0);
    //assert(index<strcache_size);
    return strcache[index].str;
}

int StrCache_Len(int index)
{
    assert(index >= 0);
    //assert(index<strcache_size);
    return strcache[index].len;
}

// increments the refcount of a string
void StrCache_Grab(int index)
{
    assert(index >= 0);
    assert(strcache[index].ref > 0);
    ++strcache[index].ref;
}

/*
 * Damon V. Caskey
 * 2026-12-02
 *
 * Stage text and both cache arrays before publishing a new reference. Raw
 * allocators intentionally bypass the engine's fatal allocation wrappers.
 * Failure preserves every existing entry, reference and free-slot index.
 */
static bool StrCache_TryCreate(const CHAR *text, size_t length, int *index)
{
    Varstr *replacement_cache = NULL;
    int *replacement_index = NULL;
    CHAR *replacement_text;
    int replacement_size = strcache_size;
    int slot;
    int i;
    bool grow = strcache_top < 0;

    if(strcache_size < 0 || strcache_top < -1 ||
       strcache_top >= strcache_size ||
       (strcache_size == 0 && (strcache || strcache_index)) ||
       (strcache_size > 0 && (!strcache || !strcache_index)))
    {
        return false;
    }

    if(grow)
    {
        if(strcache_size > INT_MAX - STRCACHE_INC)
        {
            return false;
        }
        replacement_size += STRCACHE_INC;
        if((size_t)replacement_size > SIZE_MAX / sizeof(*replacement_cache) ||
           (size_t)replacement_size > SIZE_MAX / sizeof(*replacement_index))
        {
            return false;
        }
        slot = replacement_size - 1;
    }
    else
    {
        slot = strcache_index[strcache_top];
        if(slot < 0 || slot >= strcache_size ||
           strcache[slot].ref || strcache[slot].str)
        {
            return false;
        }
    }

    replacement_text = (malloc)(length + 1);
    if(!replacement_text)
    {
        return false;
    }
    if(length)
    {
        memcpy(replacement_text, text, length);
    }
    replacement_text[length] = '\0';

    if(grow)
    {
        replacement_cache = (calloc)(
            (size_t)replacement_size, sizeof(*replacement_cache));
        if(!replacement_cache)
        {
            free(replacement_text);
            return false;
        }
        replacement_index = (calloc)(
            (size_t)replacement_size, sizeof(*replacement_index));
        if(!replacement_index)
        {
            free(replacement_cache);
            free(replacement_text);
            return false;
        }
        if(strcache_size)
        {
            memcpy(replacement_cache, strcache,
                   (size_t)strcache_size * sizeof(*strcache));
        }
        for(i = 0; i < STRCACHE_INC; i++)
        {
            replacement_index[i] = strcache_size + i;
        }

        free(strcache);
        free(strcache_index);
        strcache = replacement_cache;
        strcache_index = replacement_index;
        strcache_size = replacement_size;
        strcache_top = STRCACHE_INC - 1;
    }

    strcache[slot].str = replacement_text;
    strcache[slot].len = (int)length;
    strcache[slot].ref = 1;
    strcache_top--;
    *index = slot;
    return true;
}

bool ScriptVariant_TrySetString(
    ScriptVariant *var,
    const CHAR *text,
    size_t length
)
{
    ScriptVariantStringView old_string;
    int index;

    if(!var || length > MAX_SCRIPT_STRING_LENGTH ||
       (!text && length) || (length && memchr(text, '\0', length)))
    {
        return false;
    }

    switch(var->vt)
    {
    case VT_EMPTY:
    case VT_INTEGER:
    case VT_DECIMAL:
    case VT_INTEGER64:
    case VT_UINTEGER64:
    case VT_PTR:
        break;
    case VT_STR:
        if(!strcache || var->strVal < 0 || var->strVal >= strcache_size ||
           strcache[var->strVal].ref <= 0 ||
           FAILED(ScriptVariant_GetStringView(var, NULL, 0, &old_string)))
        {
            return false;
        }
        break;
    default:
        return false;
    }

    if(!StrCache_TryCreate(text, length, &index))
    {
        return false;
    }

    /* Text already owns its bytes, so releasing an aliased source is safe. */
    ScriptVariant_ChangeType(var, VT_STR);
    var->strVal = index;
    return true;
}


static void ScriptVariant_ClearReference(ScriptVariant *var)
{
    var->reference_kind = SCRIPT_REFERENCE_NONE;
    memset(&var->entity_ref, 0, sizeof(var->entity_ref));
}

void ScriptVariant_Clear(ScriptVariant *var)
{
    ScriptVariant_ChangeType(var, VT_EMPTY);
    var->ptrVal = NULL; // not sure, maybe this is the longest member in the union
}

void ScriptVariant_Init(ScriptVariant *var)
{
    var->ptrVal = NULL; // not sure, maybe this is the longest member in the union
    var->vt = VT_EMPTY;
    ScriptVariant_ClearReference(var);
}

void ScriptVariant_ChangeType(ScriptVariant *var, VARTYPE cvt)
{
    // Always collect make it safer for string copy
    // since now reference has been added.
    // String variables should never be changed
    // unless the engine is creating a new one
    if(var->vt == VT_STR)
    {
        StrCache_Collect(var->strVal);
    }
    var->vt = cvt;
    ScriptVariant_ClearReference(var);
    if (cvt == VT_STR)
    {
        var->strVal = -1;
    }
}

/*
 * Damon V. Caskey
 * 2026-12-02
 * Stamp entity identity only at a native production boundary. Resolving an
 * arbitrary saved pointer later could silently adopt a replacement entity in
 * the same allocation. The pool registry compares opaque addresses and never
 * dereferences the supplied candidate while capturing its current identity.
 */
HRESULT ScriptVariant_SetEntity(ScriptVariant *value, struct entity *entity)
{
    s_entity_reference reference = {0};

    if(!value)
    {
        printf("Script entity reference error: missing destination value.\n");
        return E_FAIL;
    }
    if(entity && !entity_reference_capture(entity, &reference))
    {
        printf("Script entity reference error: the supplied entity is not an active registered incarnation.\n");
        return E_FAIL;
    }
    ScriptVariant_ChangeType(value, VT_PTR);
    value->ptrVal = entity;
    value->reference_kind = entity ? SCRIPT_REFERENCE_ENTITY : SCRIPT_REFERENCE_NONE;
    memcpy(&value->entity_ref, &reference, sizeof(reference));
    return S_OK;
}

bool ScriptVariant_IsEntityReference(const ScriptVariant *value)
{
    return value && value->reference_kind == SCRIPT_REFERENCE_ENTITY;
}

HRESULT ScriptVariant_SetVarlist(ScriptVariant *value, struct s_varlist *varlist)
{
    s_varlist_reference reference = {0};

    if(!value)
    {
        printf("Script variable reference error: missing destination value.\n");
        return E_FAIL;
    }
    if(varlist && !Varlist_ReferenceCapture(varlist, &reference))
    {
        printf("Script variable reference error: the supplied owner is not a live registered lifetime.\n");
        return E_FAIL;
    }
    ScriptVariant_ChangeType(value, VT_PTR);
    value->ptrVal = varlist;
    value->reference_kind = varlist ? SCRIPT_REFERENCE_VARLIST : SCRIPT_REFERENCE_NONE;
    memcpy(&value->varlist_ref, &reference, sizeof(reference));
    return S_OK;
}

bool ScriptVariant_IsVarlistReference(const ScriptVariant *value)
{
    return value && value->reference_kind == SCRIPT_REFERENCE_VARLIST;
}

struct s_varlist *ScriptVariant_GetVarlist(const ScriptVariant *value)
{
    static const s_entity_reference empty = {0};
    s_varlist_reference reference;
    struct s_varlist *resolved;

    if(!value || value->vt != VT_PTR) return NULL;
    if(value->reference_kind == SCRIPT_REFERENCE_NONE)
        return ScriptVariant_ValidateReference(value)
            ? Varlist_ReferenceFind(value->ptrVal) : NULL;
    if(value->reference_kind != SCRIPT_REFERENCE_VARLIST ||
       memcmp((const unsigned char *)&value->entity_ref + sizeof(reference),
           (const unsigned char *)&empty + sizeof(reference),
           sizeof(empty) - sizeof(reference)) != 0)
        return NULL;
    memcpy(&reference, &value->varlist_ref, sizeof(reference));
    resolved = Varlist_ReferenceResolve(&reference);
    return resolved && (void *)resolved == value->ptrVal ? resolved : NULL;
}

bool ScriptVariant_ValidateReference(const ScriptVariant *value)
{
    static const s_entity_reference empty = {0};
    s_entity_reference reference;
    struct entity *resolved;

    if(!value) return false;
    if(value->reference_kind == SCRIPT_REFERENCE_NONE)
        return memcmp(&value->entity_ref, &empty, sizeof(empty)) == 0;
    if(value->vt != VT_PTR) return false;
    if(value->reference_kind == SCRIPT_REFERENCE_VARLIST)
        return ScriptVariant_GetVarlist(value) != NULL;
    if(value->reference_kind != SCRIPT_REFERENCE_ENTITY) return false;

    /* ScriptVariant has four-byte packing. Copy identity into naturally
     * aligned storage before passing it to an independent owner registry.
     * Resolve a lifetime before inspecting a possibly dangling address. */
    memcpy(&reference, &value->entity_ref, sizeof(reference));
    resolved = entity_reference_resolve(&reference);
    return resolved && (void *)resolved == value->ptrVal;
}

bool ScriptVariant_ValidateEntityReference(const ScriptVariant *value)
{
    return ScriptVariant_ValidateReference(value);
}

bool ScriptVariant_IsCheckpointSafeReference(const ScriptVariant *value)
{
    if(!value || value->vt != VT_PTR || !ScriptVariant_ValidateReference(value))
        return false;
    return value->reference_kind != SCRIPT_REFERENCE_NONE || value->ptrVal == NULL;
}

/*
- Caskey, Damon V.
- 2026-08-11
-
- Decode one quoted script string literal. Source length is
  explicit so the lexer may provide a non-owning view instead
  of copying the literal through fixed token storage.
*/
size_t ScriptString_DecodeLiteral(
    CHAR *destination,
    size_t destination_size,
    const CHAR *source,
    size_t source_length
)
{
    const CHAR *cursor;
    const CHAR *end;
    size_t output_length = 0;

    assert(source);

    cursor = source;
    end = source + source_length;

    if(source_length >= 2 && cursor[0] == '"' && end[-1] == '"')
    {
        cursor++;
        end--;
    }

#define APPEND_DECODED_CHARACTER(character) \
    do \
    { \
        if(destination && output_length + 1 < destination_size) \
        { \
            destination[output_length] = (character); \
        } \
        output_length++; \
    } while(0)

    while(cursor < end)
    {
        if(*cursor == '\\' && cursor + 1 < end)
        {
            cursor++;

            switch(*cursor)
            {
            case 's':
                APPEND_DECODED_CHARACTER(' ');
                cursor++;
                break;
            case 'r':
                APPEND_DECODED_CHARACTER('\r');
                cursor++;
                break;
            case 'n':
                APPEND_DECODED_CHARACTER('\n');
                cursor++;
                break;
            case 't':
                APPEND_DECODED_CHARACTER('\t');
                cursor++;
                break;
            case '0':
                APPEND_DECODED_CHARACTER('\0');
                cursor++;
                break;
            case '"':
                APPEND_DECODED_CHARACTER('"');
                cursor++;
                break;
            case '\'':
                APPEND_DECODED_CHARACTER('\'');
                cursor++;
                break;
            case '\\':
                APPEND_DECODED_CHARACTER('\\');
                cursor++;
                break;
            default:
                /* Preserve the legacy invalid-escape result. */
                APPEND_DECODED_CHARACTER('\\');
                APPEND_DECODED_CHARACTER(*cursor);
                break;
            }
        }
        else
        {
            APPEND_DECODED_CHARACTER(*cursor);
            cursor++;
        }
    }

    if(destination && destination_size)
    {
        destination[output_length < destination_size
            ? output_length
            : destination_size - 1] = '\0';
    }

#undef APPEND_DECODED_CHARACTER

    return output_length;
}

// find an existing constant before copy
HRESULT ScriptVariant_ParseStringConstant(ScriptVariant *var, const CHAR *str)
{
    //assert(index<strcache_size);
    //assert(size>0);
    int i;
    size_t length;

    if(!var || !str)
    {
        return E_FAIL;
    }

    for(length = 0;
        length <= MAX_SCRIPT_STRING_LENGTH && str[length];
        length++)
    {
    }

    if(length > MAX_SCRIPT_STRING_LENGTH)
    {
        return E_FAIL;
    }

    for(i = 0; i < strcache_size; i++)
    {
        if (strcache[i].ref && strcmp(str, strcache[i].str) == 0)
        {
            /* Retain before clearing so a repeated assignment of the same
             * cached text remains valid and cannot retain an entity stamp. */
            strcache[i].ref++;
            ScriptVariant_ChangeType(var, VT_STR);
            var->strVal = i;
            return S_OK;
        }
    }

    ScriptVariant_ChangeType(var, VT_STR);
    var->strVal = StrCache_CreateNewFrom(str);

    return S_OK;
}

/*
- Caskey, Damon V.
- 2026-08-11
-
- Convert a length-delimited source literal directly into a
  runtime string constant without fixed intermediate storage.
*/
HRESULT ScriptVariant_ParseStringLiteral(
    ScriptVariant *var,
    const CHAR *source,
    size_t source_length
)
{
    CHAR *decoded;
    size_t decoded_length;

    if(!var || !source)
    {
        return E_FAIL;
    }

    decoded_length = ScriptString_DecodeLiteral(
        NULL,
        0,
        source,
        source_length
    );

    if(decoded_length > MAX_SCRIPT_STRING_LENGTH)
    {
        return E_FAIL;
    }

    decoded = malloc(decoded_length + 1);

    if(!decoded)
    {
        return E_FAIL;
    }

    ScriptString_DecodeLiteral(
        decoded,
        decoded_length + 1,
        source,
        source_length
    );
    if(FAILED(ScriptVariant_ParseStringConstant(var, decoded)))
    {
        free(decoded);
        return E_FAIL;
    }

    free(decoded);

    return S_OK;
}

/*
* Caskey, Damon V.
* Orginal author (Utunels?) and date unknown.
* 
* Reworked 2026-06-02 to safely fail on overflow
* so script can support 64-bit integers.
*
* Damon V. Caskey
* 2026-11-29
* LONG is a fixed 32-bit script value, even where the host's long is 64-bit.
* Check that storage range before narrowing a wider integer.
*
* Get a 32-bit integer value from a variant. 
* Will attempt to convert if possible. 
*/
/*
 * Damon V. Caskey
 * 2026-12-02
 *
 * Keep failure reporting allocation-free and independent of the string cache.
 * Arithmetic can fail during shutdown callbacks too; borShutdown's reentry
 * guard must never let a failed operation resume, hence the abort fallback.
 */
static void ScriptVariant_DescribeNumber(const ScriptVariant *var, char *buffer, size_t size)
{
    if(!var) {
        snprintf(buffer, size, "(none)");
        return;
    }
    switch(var->vt) {
    case VT_INTEGER: snprintf(buffer, size, "VT_INTEGER(%" PRId32 ")", var->lVal); break;
    case VT_INTEGER64: snprintf(buffer, size, "VT_INTEGER64(%" PRId64 ")", var->llVal); break;
    case VT_UINTEGER64: snprintf(buffer, size, "VT_UINTEGER64(%" PRIu64 ")", var->ullVal); break;
    case VT_DECIMAL: snprintf(buffer, size, "VT_DECIMAL(%.17g)", var->dblVal); break;
    case VT_EMPTY: snprintf(buffer, size, "VT_EMPTY"); break;
    case VT_PTR: snprintf(buffer, size, "VT_PTR"); break;
    case VT_STR: snprintf(buffer, size, "VT_STR"); break;
    default: snprintf(buffer, size, "invalid type (%u)", (unsigned)var->vt); break;
    }
}

void ScriptVariant_NumericError(const char *operation, const char *reason,
                               const ScriptVariant *left, const ScriptVariant *right)
{
    char left_text[96], right_text[96];
    ScriptVariant_DescribeNumber(left, left_text, sizeof(left_text));
    ScriptVariant_DescribeNumber(right, right_text, sizeof(right_text));
    fprintf(stderr, "Script numeric error in '%s': %s. Left: %s; right: %s.\n",
            operation, reason, left_text, right_text);
    borShutdown(1, "Script numeric error in '%s': %s.\nLeft: %s; right: %s.\n",
                operation, reason, left_text, right_text);
    abort();
}

/*
 * Damon V. Caskey
 * 2026-12-03
 *
 * A rejected user entry is data, so conversion discovery must not call the
 * fatal script boundary. Keep the primitive independent of floating rounding
 * modes and do not publish anything until its complete conversion succeeds.
 */
static ScriptConversionStatus ScriptVariant_ConversionResult(ScriptConversionInfo *info,
        ScriptConversionStatus status, size_t offset, const char *reason)
{
    if(info) {
        info->status = status;
        info->offset = offset;
        info->reason = reason;
    }
    return status;
}

static int ScriptVariant_IsNumericCarrier(VARTYPE type)
{
    return type == VT_INTEGER || type == VT_INTEGER64 ||
           type == VT_UINTEGER64 || type == VT_DECIMAL;
}

static int ScriptVariant_HasBinary64Representation(void)
{
    const DOUBLE one = 1.0;
    uint64_t bits;
    memcpy(&bits, &one, sizeof(bits));
    return bits == UINT64_C(0x3ff0000000000000);
}

static const char *ScriptVariant_ConversionTypeName(VARTYPE type)
{
    switch(type) {
    case VT_INTEGER: return "VT_INTEGER (signed 32-bit integer)";
    case VT_INTEGER64: return "VT_INTEGER64 (signed 64-bit integer)";
    case VT_UINTEGER64: return "VT_UINTEGER64 (unsigned 64-bit integer)";
    case VT_DECIMAL: return "VT_DECIMAL (binary64 decimal)";
    case VT_STR: return "VT_STR (string)";
    case VT_PTR: return "VT_PTR (reference)";
    case VT_EMPTY: return "VT_EMPTY (uninitialized)";
    default: return "unsupported type";
    }
}

/* Decide rounding with integers and publish an IEEE representation directly.
 * No intermediate float, host cast rounding, or floating environment access
 * is needed, including when UINT64_MAX rounds up to exactly 2^64. */
static DOUBLE ScriptVariant_UnsignedDecimal(uint64_t value, int negative,
                                           ScriptConversionStatus *status)
{
    uint64_t significant, bits, discarded = 0;
    unsigned exponent = 0;
    DOUBLE result;
    if(value) {
        significant = value;
        /* Find the highest bit in six integer steps. Small numeric native
         * arguments must not acquire a bit-at-a-time conversion loop. */
        if(significant >> 32) { significant >>= 32; exponent += 32; }
        if(significant >> 16) { significant >>= 16; exponent += 16; }
        if(significant >> 8) { significant >>= 8; exponent += 8; }
        if(significant >> 4) { significant >>= 4; exponent += 4; }
        if(significant >> 2) { significant >>= 2; exponent += 2; }
        if(significant >> 1) ++exponent;
        if(exponent <= 52) {
            significant = value << (52 - exponent);
        } else {
            unsigned shift = exponent - 52;
            uint64_t halfway = UINT64_C(1) << (shift - 1);
            discarded = value & ((UINT64_C(1) << shift) - 1);
            significant = value >> shift;
            if(discarded > halfway || (discarded == halfway && (significant & 1))) {
                ++significant;
                if(significant == (UINT64_C(1) << 53)) {
                    significant >>= 1;
                    ++exponent;
                }
            }
        }
        bits = ((uint64_t)(exponent + 1023) << 52) |
               (significant & UINT64_C(0x000fffffffffffff));
    } else {
        bits = 0;
    }
    if(negative) bits |= UINT64_C(0x8000000000000000);
    memcpy(&result, &bits, sizeof(result));
    if(status) *status = discarded ? CONVERSION_ROUNDED : CONVERSION_EXACT;
    return result;
}

static int64_t ScriptVariant_SignedMagnitude(uint64_t magnitude, int negative)
{
    if(!negative) return (int64_t)magnitude;
    if(magnitude == (UINT64_C(1) << 63)) return INT64_MIN;
    return -(int64_t)magnitude;
}

/* This private destination is always a temporary, so even late range errors
 * leave the caller's initialized output and its string ownership untouched. */
static ScriptConversionStatus ScriptVariant_ConvertNumber(const ScriptVariant *input,
        VARTYPE target, ScriptVariant *result, ScriptConversionInfo *info)
{
    uint64_t magnitude = 0;
    int negative = 0, fractional = 0, decimal_source = 0;
    ScriptConversionStatus status = CONVERSION_EXACT;
    if(!input || !ScriptVariant_IsNumericCarrier(input->vt) || !ScriptVariant_IsNumericCarrier(target)) {
        return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_TYPE,
            SCRIPT_CONVERSION_NO_OFFSET, "source and destination must be supported numeric types");
    }
    /* float.h describes values, not byte order. Match the text parser's
     * representation check before inspecting or constructing floating bits. */
    if((input->vt == VT_DECIMAL || target == VT_DECIMAL) && !ScriptVariant_HasBinary64Representation()) {
        return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_TYPE,
            SCRIPT_CONVERSION_NO_OFFSET, "numeric conversion requires the supported binary64 representation");
    }
    result->vt = target;
    if(input->vt == VT_DECIMAL) {
        uint64_t bits, significand;
        unsigned stored_exponent;
        int exponent;
        memcpy(&bits, &input->dblVal, sizeof(bits));
        stored_exponent = (unsigned)((bits >> 52) & UINT64_C(0x7ff));
        if(stored_exponent == 0x7ff) {
            return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_NONFINITE,
                SCRIPT_CONVERSION_NO_OFFSET, "NaN and infinity are not permitted in numeric conversions");
        }
        if(target == VT_DECIMAL) {
            memcpy(&result->dblVal, &bits, sizeof(bits));
            return ScriptVariant_ConversionResult(info, CONVERSION_EXACT,
                SCRIPT_CONVERSION_NO_OFFSET, "numeric value is represented exactly");
        }
        decimal_source = 1;
        negative = (int)(bits >> 63);
        exponent = (int)stored_exponent - 1023;
        if(exponent < 0) {
            /* Includes subnormals and signed zero. A negative fraction whose
             * truncated magnitude is zero may convert to unsigned zero. */
            fractional = (bits & UINT64_C(0x7fffffffffffffff)) != 0;
        } else if(exponent >= 64) {
            return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_RANGE,
                SCRIPT_CONVERSION_NO_OFFSET, "truncated decimal is outside the destination integer range");
        } else {
            significand = (bits & UINT64_C(0x000fffffffffffff)) | (UINT64_C(1) << 52);
            if(exponent < 52) {
                unsigned shift = (unsigned)(52 - exponent);
                fractional = (significand & ((UINT64_C(1) << shift) - 1)) != 0;
                magnitude = significand >> shift;
            } else {
                magnitude = significand << (unsigned)(exponent - 52);
            }
        }
        status = fractional ? CONVERSION_TRUNCATED : CONVERSION_EXACT;
    } else if(input->vt == VT_UINTEGER64) {
        magnitude = input->ullVal;
    } else {
        int64_t signed_value = input->vt == VT_INTEGER ? (int64_t)input->lVal : input->llVal;
        negative = signed_value < 0;
        magnitude = negative ? UINT64_C(0) - (uint64_t)signed_value : (uint64_t)signed_value;
    }

    if(target == VT_DECIMAL) {
        result->dblVal = ScriptVariant_UnsignedDecimal(magnitude, negative, &status);
    } else if(target == VT_UINTEGER64) {
        if(decimal_source && negative && magnitude) {
            return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_RANGE,
                SCRIPT_CONVERSION_NO_OFFSET, "negative truncated decimal is outside the unsigned integer range");
        }
        result->ullVal = negative ? UINT64_C(0) - magnitude : magnitude;
        if(!decimal_source && negative && magnitude) status = CONVERSION_WRAPPED;
    } else {
        uint64_t limit = target == VT_INTEGER ? (uint64_t)INT32_MAX : (uint64_t)INT64_MAX;
        int64_t signed_value;
        if(negative) ++limit;
        if(magnitude > limit) {
            return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_RANGE,
                SCRIPT_CONVERSION_NO_OFFSET, "numeric value is outside the destination signed integer range");
        }
        signed_value = ScriptVariant_SignedMagnitude(magnitude, negative);
        if(target == VT_INTEGER) result->lVal = (LONG)signed_value;
        else result->llVal = signed_value;
    }
    return ScriptVariant_ConversionResult(info, status, SCRIPT_CONVERSION_NO_OFFSET,
        status == CONVERSION_ROUNDED ? "numeric value is rounded to nearest with ties to even" :
        status == CONVERSION_TRUNCATED ? "fractional part is truncated toward zero" :
        status == CONVERSION_WRAPPED ? "negative integer is converted modulo 2^64" :
        "numeric value is represented exactly");
}

/* Existing native adapters remain strict for decimal range faults. Some
 * legacy callers depend on their fatal guard rather than checking HRESULT.
 * The new probe calls the nonfatal primitive directly, never these adapters. */
static HRESULT ScriptVariant_NativeIntegerValue(ScriptVariant *input, VARTYPE target,
        ScriptVariant *result, const char *operation)
{
    ScriptConversionInfo info;
    ScriptConversionStatus status;
    ScriptVariant_ProfileCarrier(operation, input);
    status = ScriptVariant_ConvertNumber(input, target, result, &info);
    if(ScriptConversion_IsAccepted(status)) return S_OK;
    if(input && input->vt == VT_DECIMAL &&
       (status == CONVERSION_REJECTED_NONFINITE || status == CONVERSION_REJECTED_RANGE)) {
        ScriptVariant_NumericError(operation, info.reason, input, NULL);
    }
    return E_FAIL;
}

HRESULT ScriptVariant_IntegerValue(ScriptVariant *var, LONG *pVal)
{
    ScriptVariant converted = {0};
    if(!var || !pVal || FAILED(ScriptVariant_NativeIntegerValue(var, VT_INTEGER, &converted, "integer"))) {
        return E_FAIL;
    }
    *pVal = converted.lVal;
    return S_OK;
}

HRESULT ScriptVariant_DecimalValue(ScriptVariant *var, DOUBLE *pVal)
{
    ScriptVariant converted = {0};
    if(!var || !pVal) return E_FAIL;
    ScriptVariant_ProfileCarrier("native real input", var);
    /* Legacy native consumers apply their own finite checks. Explicit
     * convert()/check_conversion() use the stricter shared core instead. */
    if(var->vt == VT_DECIMAL) {
        uint64_t bits = ScriptVariant_DecimalBits(var);
        memcpy(pVal, &bits, sizeof(bits));
        return S_OK;
    }
    if(!ScriptConversion_IsAccepted(ScriptVariant_ConvertNumber(var, VT_DECIMAL, &converted, NULL))) {
        return E_FAIL;
    }
    memcpy(pVal, &converted.dblVal, sizeof(*pVal));
    return S_OK;
}

/*
 * Function: ScriptVariant_NumericDecimalBits
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Prepare decimal operands without host arithmetic. Existing decimals
 *          keep every bit; integers use the shared nearest/even conversion.
 * Parameters: value is a numeric variant; bits receives its decimal encoding.
 * Returns: S_OK on publication or E_FAIL with the destination unchanged.
 */
static HRESULT ScriptVariant_NumericDecimalBits(const ScriptVariant *value,
    uint64_t *bits)
{
    ScriptVariant converted = {0};

    /* Validate the storage before inspecting either numeric carrier. */
    if(!value || !bits)
    {
        return E_FAIL;
    }

    /* Nonfinite decimals remain available to comparisons and truth tests. */
    if(value->vt == VT_DECIMAL)
    {
        *bits = ScriptVariant_DecimalBits(value);
        return S_OK;
    }

    /* Integer promotion is independent of the host rounding mode too. */
    if(!ScriptConversion_IsAccepted(ScriptVariant_ConvertNumber(
        value, VT_DECIMAL, &converted, NULL)))
    {
        return E_FAIL;
    }
    *bits = ScriptVariant_DecimalBits(&converted);
    return S_OK;
}

HRESULT ScriptVariant_Integer64Value(ScriptVariant *var, int64_t *pVal)
{
    ScriptVariant converted = {0};
    if(!var || !pVal || FAILED(ScriptVariant_NativeIntegerValue(var, VT_INTEGER64, &converted, "integer64"))) {
        return E_FAIL;
    }
    *pVal = converted.llVal;
    return S_OK;
}

HRESULT ScriptVariant_Unsigned64Value(ScriptVariant *var, uint64_t *pVal)
{
    ScriptVariant converted = {0};
    if(!var || !pVal || FAILED(ScriptVariant_NativeIntegerValue(var, VT_UINTEGER64, &converted, "unsigned64"))) {
        return E_FAIL;
    }
    *pVal = converted.ullVal;
    return S_OK;
}

HRESULT ScriptVariant_NonnegativeUnsigned64Value(ScriptVariant *var, uint64_t *pVal)
{
    if(!var || !pVal) return E_FAIL;
    if(var->vt == VT_DECIMAL) {
        uint64_t bits;
        if(!ScriptVariant_HasBinary64Representation()) return E_FAIL;
        memcpy(&bits, &var->dblVal, sizeof(bits));
        if((bits & UINT64_C(0x7ff0000000000000)) == UINT64_C(0x7ff0000000000000)) {
            ScriptVariant_NumericError("unsigned64", "non-finite decimal cannot convert to an integer", var, NULL);
        }
        if((bits >> 63) && (bits & UINT64_C(0x7fffffffffffffff))) return E_FAIL;
    }
    if((var->vt == VT_INTEGER && var->lVal < 0) ||
       (var->vt == VT_INTEGER64 && var->llVal < 0)) return E_FAIL;
    return ScriptVariant_Unsigned64Value(var, pVal);
}

/* ASCII whitespace and case are fixed regardless of host character locale. */
static int ScriptVariant_TextSpace(char value)
{
    return value == ' ' || value == '\t' || value == '\n' ||
           value == '\r' || value == '\f' || value == '\v';
}

static int ScriptVariant_TextWord(const char *text, size_t length, const char *word)
{
    size_t index;
    if(strlen(word) != length) return 0;
    for(index = 0; index < length; ++index) {
        unsigned char byte = (unsigned char)text[index];
        if(byte >= 'A' && byte <= 'Z') byte = (unsigned char)(byte + ('a' - 'A'));
        if(byte != (unsigned char)word[index]) return 0;
    }
    return 1;
}

static size_t ScriptVariant_NumericTextLength(const char *text)
{
    size_t length = 0;
    while(length <= MAX_SCRIPT_STRING_LENGTH && text[length]) ++length;
    return length;
}

/* Whole-token validation has precedence over range rejection. Once a value
 * has exceeded the bound we keep scanning without accumulating more digits,
 * so a trailing typo is still diagnosed at its original input position. */
static ScriptConversionStatus ScriptVariant_TryIntegerText(const char *text, size_t length,
        VARTYPE target, ScriptVariant *result, ScriptConversionInfo *info)
{
    size_t cursor = 0, digits_start, digits_end, first_overflow = SCRIPT_CONVERSION_NO_OFFSET, end;
    uint64_t magnitude = 0, limit;
    int negative = 0;
    int64_t signed_value;
    if(!text || (target != VT_INTEGER && target != VT_INTEGER64 && target != VT_UINTEGER64)) {
        return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_TYPE,
            SCRIPT_CONVERSION_NO_OFFSET, "integer parsing requires text and an integer destination type");
    }
    if(length > MAX_SCRIPT_STRING_LENGTH) {
        return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_FORMAT,
            MAX_SCRIPT_STRING_LENGTH, "numeric text exceeds the supported script string length");
    }
    while(cursor < length && ScriptVariant_TextSpace(text[cursor])) ++cursor;
    if(cursor < length && (text[cursor] == '+' || text[cursor] == '-')) negative = text[cursor++] == '-';
    digits_start = cursor;
    end = length;
    while(end > cursor && ScriptVariant_TextSpace(text[end - 1])) --end;
    if(ScriptVariant_TextWord(text + cursor, end - cursor, "nan") ||
       ScriptVariant_TextWord(text + cursor, end - cursor, "inf") ||
       ScriptVariant_TextWord(text + cursor, end - cursor, "infinity")) {
        return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_NONFINITE, cursor,
            "NaN and infinity are not permitted in numeric conversions");
    }
    limit = target == VT_UINTEGER64 ? UINT64_MAX :
        (target == VT_INTEGER ? (uint64_t)INT32_MAX : (uint64_t)INT64_MAX) + (unsigned)negative;
    while(cursor < length && text[cursor] >= '0' && text[cursor] <= '9') {
        unsigned digit = (unsigned)(text[cursor] - '0');
        if(first_overflow == SCRIPT_CONVERSION_NO_OFFSET) {
            if(magnitude > (limit - digit) / 10) first_overflow = cursor;
            else magnitude = magnitude * 10 + digit;
        }
        ++cursor;
    }
    digits_end = cursor;
    while(cursor < length && ScriptVariant_TextSpace(text[cursor])) ++cursor;
    if(digits_end == digits_start) {
        return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_FORMAT, digits_start,
            "expected at least one base-ten integer digit");
    }
    if(cursor != length) {
        return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_FORMAT, cursor,
            "integer text requires only base-ten digits, an optional sign and surrounding whitespace");
    }
    if(first_overflow != SCRIPT_CONVERSION_NO_OFFSET) {
        return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_RANGE, first_overflow,
            "integer text exceeds the destination range");
    }
    result->vt = target;
    if(target == VT_UINTEGER64) {
        result->ullVal = negative ? UINT64_C(0) - magnitude : magnitude;
        return ScriptVariant_ConversionResult(info, negative && magnitude ? CONVERSION_WRAPPED : CONVERSION_EXACT,
            SCRIPT_CONVERSION_NO_OFFSET, negative && magnitude ? "negative integer is converted modulo 2^64" :
            "numeric value is represented exactly");
    }
    signed_value = ScriptVariant_SignedMagnitude(magnitude, negative);
    if(target == VT_INTEGER) result->lVal = (LONG)signed_value;
    else result->llVal = signed_value;
    return ScriptVariant_ConversionResult(info, CONVERSION_EXACT,
        SCRIPT_CONVERSION_NO_OFFSET, "numeric value is represented exactly");
}

static void ScriptVariant_PublishConversion(ScriptVariant *output, const ScriptVariant *result)
{
    if(!output) return;
    /* Releasing an aliased source string is safe after the entire token has
     * been consumed. Also clear unused union bytes and reference metadata so
     * numerically equal explicit conversions have a canonical stored value. */
    ScriptVariant_ChangeType(output, result->vt);
    *output = *result;
    ScriptVariant_ProfileCarrier("real publication", output);
}

/* Damon V. Caskey, 2026-12-03.
 * Explicit string conversion has a separate publication boundary because
 * text needs an owned cache entry. Formatting and preflight use only stack
 * storage, and TrySetString retains every old reference on allocation failure.
 * Implicit display/concatenation formatting remains in GetStringView. */
static ScriptConversionStatus ScriptVariant_ConvertString(const ScriptVariant *input,
        ScriptVariant *output, ScriptConversionInfo *info)
{
    char buffer[SCRIPT_NUMERIC_FORMAT_BUFFER_LENGTH];
    const char *text = buffer;
    size_t length = 0;
    ScriptConversionStatus status;
    if(!input) {
        return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_TYPE,
            SCRIPT_CONVERSION_NO_OFFSET, "string conversion requires a numeric or string source");
    }
    switch(input->vt) {
    case VT_STR: {
        ScriptVariantStringView view;
        if(FAILED(ScriptVariant_GetStringView(input, NULL, 0, &view))) {
            return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_TYPE,
                SCRIPT_CONVERSION_NO_OFFSET, "source string storage is invalid");
        }
        text = view.string;
        length = view.length;
        status = ScriptVariant_ConversionResult(info, CONVERSION_EXACT,
            SCRIPT_CONVERSION_NO_OFFSET, "string bytes are preserved exactly");
        /* Identity needs neither a new cache entry nor a reference increment.
         * Validate the source first so a stale index cannot pass preflight. */
        if(output == input) return status;
        break;
    }
    case VT_INTEGER:
    case VT_INTEGER64: {
        int64_t value = input->vt == VT_INTEGER ? (int64_t)input->lVal : input->llVal;
        int negative = value < 0;
        uint64_t magnitude = negative ? UINT64_C(0) - (uint64_t)value : (uint64_t)value;
        status = ScriptNumeric_FormatInteger(magnitude, negative,
            buffer, sizeof(buffer), &length, info);
        break;
    }
    case VT_UINTEGER64:
        status = ScriptNumeric_FormatInteger(input->ullVal, 0,
            buffer, sizeof(buffer), &length, info);
        break;
    case VT_DECIMAL: {
        ScriptVariant validated = {0};
        /* Inspect bits before passing a decimal by value. This also rejects
         * signaling NaNs without executing a floating-point operation. */
        status = ScriptVariant_ConvertNumber(input, VT_DECIMAL, &validated, info);
        if(ScriptConversion_IsAccepted(status)) {
            status = ScriptNumeric_FormatDecimal(validated.dblVal,
                buffer, sizeof(buffer), &length, info);
        }
        break;
    }
    default:
        return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_TYPE,
            SCRIPT_CONVERSION_NO_OFFSET, "string conversion requires a numeric or string source");
    }
    if(!ScriptConversion_IsAccepted(status)) return status;
    if(output && !ScriptVariant_TrySetString(output, text, length)) {
        return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_RESOURCE,
            SCRIPT_CONVERSION_NO_OFFSET,
            "string publication failed because memory or string cache storage is unavailable");
    }
    return status;
}

ScriptConversionStatus ScriptVariant_TryConvert(const ScriptVariant *input, VARTYPE target,
        ScriptVariant *output, ScriptConversionInfo *info)
{
    ScriptVariant converted = {0};
    ScriptConversionStatus status;
    if(output) ScriptVariant_ProfileCarrier("convert source", input);
    if(target == VT_STR) return ScriptVariant_ConvertString(input, output, info);
    if(!ScriptVariant_IsNumericCarrier(target)) {
        return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_TYPE,
            SCRIPT_CONVERSION_NO_OFFSET, "destination must be VT_STR or a numeric VT_* type constant");
    }
    if(input && input->vt == VT_STR) {
        ScriptVariantStringView view;
        if(FAILED(ScriptVariant_GetStringView(input, NULL, 0, &view))) {
            return ScriptVariant_ConversionResult(info, CONVERSION_REJECTED_TYPE,
                SCRIPT_CONVERSION_NO_OFFSET, "source string storage is invalid");
        }
        if(target == VT_DECIMAL) {
            status = ScriptNumeric_ParseDecimal(view.string, view.length, &converted.dblVal, info);
            converted.vt = VT_DECIMAL;
        } else {
            status = ScriptVariant_TryIntegerText(view.string, view.length, target, &converted, info);
        }
    } else {
        status = ScriptVariant_ConvertNumber(input, target, &converted, info);
    }
    if(ScriptConversion_IsAccepted(status)) ScriptVariant_PublishConversion(output, &converted);
    return status;
}

HRESULT ScriptVariant_ParseIntegerText(ScriptVariant *var, const char *text, VARTYPE target)
{
    ScriptVariant converted = {0};
    if(!var || !text || !ScriptConversion_IsAccepted(ScriptVariant_TryIntegerText(
        text, ScriptVariant_NumericTextLength(text), target, &converted, NULL))) return E_FAIL;
    ScriptVariant_PublishConversion(var, &converted);
    return S_OK;
}

HRESULT ScriptVariant_ParseDecimalText(ScriptVariant *var, const char *text)
{
    ScriptVariant converted = {0};
    if(!var || !text || !ScriptConversion_IsAccepted(ScriptNumeric_ParseDecimal(
        text, ScriptVariant_NumericTextLength(text), &converted.dblVal, NULL))) return E_FAIL;
    converted.vt = VT_DECIMAL;
    ScriptVariant_PublishConversion(var, &converted);
    return S_OK;
}

/* A bounded byte excerpt avoids log flooding and makes control characters or
 * a non-ASCII typo visible. Center long excerpts near the actual error. */
static void ScriptVariant_ConversionExcerpt(const char *text, size_t length, size_t offset,
        char *buffer, size_t size, size_t *first_byte)
{
    static const char hex[] = "0123456789abcdef";
    size_t start = 0, end, cursor, used = 0;
    if(offset != SCRIPT_CONVERSION_NO_OFFSET && offset > 32) {
        start = offset < length ? offset - 32 : (length > 32 ? length - 32 : 0);
    }
    end = length - start > 80 ? start + 80 : length;
    *first_byte = start;
    if(!size) return;
    buffer[0] = '\0';
    if(start && size > 4) { memcpy(buffer, "...", 3); used = 3; }
    if(used + 1 < size) buffer[used++] = '"';
    for(cursor = start; cursor < end && used + 5 < size; ++cursor) {
        unsigned char byte = (unsigned char)text[cursor];
        if(byte == '\\' || byte == '"') {
            buffer[used++] = '\\'; buffer[used++] = (char)byte;
        } else if(byte == '\n' || byte == '\r' || byte == '\t') {
            buffer[used++] = '\\'; buffer[used++] = byte == '\n' ? 'n' : (byte == '\r' ? 'r' : 't');
        } else if(byte < 0x20 || byte >= 0x7f) {
            buffer[used++] = '\\'; buffer[used++] = 'x';
            buffer[used++] = hex[byte >> 4]; buffer[used++] = hex[byte & 15];
        } else {
            buffer[used++] = (char)byte;
        }
    }
    if(used + 1 < size) buffer[used++] = '"';
    if(cursor < length && used + 3 < size) { memcpy(buffer + used, "...", 3); used += 3; }
    buffer[used] = '\0';
}

void ScriptVariant_ConversionError(const char *operation, const ScriptVariant *input,
        VARTYPE target, const ScriptConversionInfo *info)
{
    char rendered[384], position[160], message[1536];
    const char *reason = info && info->reason ? info->reason : "value cannot convert to the requested type";
    size_t offset = info ? info->offset : SCRIPT_CONVERSION_NO_OFFSET;
    ScriptVariantStringView view;
    position[0] = '\0';
    if(input && input->vt == VT_STR && SUCCEEDED(ScriptVariant_GetStringView(input, NULL, 0, &view))) {
        size_t first_byte;
        ScriptVariant_ConversionExcerpt(view.string, view.length, offset, rendered, sizeof(rendered), &first_byte);
        if(offset != SCRIPT_CONVERSION_NO_OFFSET) {
            snprintf(position, sizeof(position), "Input length: %zu bytes; error at byte %zu (one-based). Excerpt begins at byte %zu.\n",
                view.length, offset + 1, first_byte + 1);
        } else {
            snprintf(position, sizeof(position), "Input length: %zu bytes. Excerpt begins at byte %zu.\n",
                view.length, first_byte + 1);
        }
    } else {
        ScriptVariant_DescribeNumber(input, rendered, sizeof(rendered));
    }
    snprintf(message, sizeof(message),
        "Script numeric error in '%.320s': conversion rejected.\n"
        "Source: %s; destination: %s.\nInput: %s\nReason: %.200s.\n%s"
        "Destination unchanged.\n",
        operation ? operation : "convert", input ? ScriptVariant_ConversionTypeName(input->vt) : "missing value",
        ScriptVariant_ConversionTypeName(target), rendered, reason, position);
    fputs(message, stderr);
    borShutdown(1, "%s", message);
    abort();
}

BOOL ScriptVariant_IsTrue(ScriptVariant *svar) {
    ScriptVariant_ProfileCarrier("truth", svar);

    switch(svar->vt) {

        case VT_STR:
            return StrCache_Get(svar->strVal)[0] != 0;

        case VT_INTEGER:
            return svar->lVal != 0;

        case VT_INTEGER64:
            return svar->llVal != 0;

        case VT_UINTEGER64:
            return svar->ullVal != 0;

        case VT_DECIMAL:
            /* Both zero signs are false; even the smallest subnormal is true. */
            return (ScriptVariant_DecimalBits(svar) & ~SCRIPT_DECIMAL_SIGN_MASK) != 0;

        case VT_PTR:
            /* Stamped references remain logically non-null even after their
             * owner retires. Using one as a native argument is guarded
             * separately; a truth test need not read a retired address. */
            return svar->reference_kind != SCRIPT_REFERENCE_NONE || svar->ptrVal != 0;

        default:
            return 0;
    }
}

/*
- Caskey, Damon V.
- 2026-08-11
-
- Return a non-owning view of a script variant's string
  representation. String variants reference their cache-owned
  text directly. Other types use caller-provided conversion
  storage with explicit capacity.
*/
HRESULT ScriptVariant_GetStringView(
    const ScriptVariant *svar,
    CHAR *conversion_buffer,
    size_t conversion_buffer_size,
    ScriptVariantStringView *view
)
{
    const CHAR *terminator;
    int result;

    if(!svar || !view)
    {
        return E_FAIL;
    }

    view->string = NULL;
    view->length = 0;

    if(svar->vt == VT_STR)
    {
        /* Damon V. Caskey, 2026-12-02. Staged restore must reject retired
         * references before its final commit can release any live values. */
        if(!strcache || svar->strVal < 0 || svar->strVal >= strcache_size ||
           strcache[svar->strVal].ref <= 0 ||
           !strcache[svar->strVal].str ||
           strcache[svar->strVal].len < 0 ||
           (size_t)strcache[svar->strVal].len > MAX_SCRIPT_STRING_LENGTH)
        {
            return E_FAIL;
        }

        view->string = strcache[svar->strVal].str;
        terminator = memchr(
            view->string,
            '\0',
            (size_t)strcache[svar->strVal].len + 1
        );

        if(!terminator)
        {
            view->string = NULL;
            view->length = 0;
            return E_FAIL;
        }

        view->length = (size_t)(terminator - view->string);

        return S_OK;
    }

    if(!conversion_buffer || !conversion_buffer_size)
    {
        return E_FAIL;
    }

    conversion_buffer[0] = '\0';

    switch(svar->vt)
    {
    case VT_EMPTY:
        result = snprintf(conversion_buffer, conversion_buffer_size, "<VT_EMPTY> Unitialized");
        break;
    case VT_INTEGER:
        result = snprintf(conversion_buffer, conversion_buffer_size, "%ld", (long)svar->lVal);
        break;
    case VT_INTEGER64:
        result = snprintf(conversion_buffer, conversion_buffer_size, "%" PRId64, (int64_t)svar->llVal);
        break;
    case VT_UINTEGER64:
        result = snprintf(conversion_buffer, conversion_buffer_size, "%" PRIu64, (uint64_t)svar->ullVal);
        break;
    case VT_DECIMAL:
        ScriptVariant_ProfileCarrier("string view", svar);
        result = snprintf(conversion_buffer, conversion_buffer_size, "%lf", svar->dblVal);
        break;
    case VT_PTR:
        if(ScriptVariant_IsEntityReference(svar))
        {
            /* Stable reference text must not expose allocator placement to
             * script decisions or dereference a stale entity for diagnostics. */
            result = snprintf(conversion_buffer, conversion_buffer_size,
                "#entity:%" PRIu64 ":%" PRIu64 ":%" PRIu64,
                svar->entity_ref.pool_id, svar->entity_ref.unique_id,
                svar->entity_ref.lifetime);
        }
        else if(ScriptVariant_IsVarlistReference(svar))
        {
            result = snprintf(conversion_buffer, conversion_buffer_size,
                "#varlist:%" PRIu64, svar->varlist_ref.lifetime);
        }
        else if(svar->reference_kind != SCRIPT_REFERENCE_NONE)
        {
            result = snprintf(conversion_buffer, conversion_buffer_size,
                "#invalid-reference:%" PRIu32, svar->reference_kind);
        }
        else
        {
            result = snprintf(conversion_buffer, conversion_buffer_size, "#%" PRIuPTR, (uintptr_t)svar->ptrVal);
        }
        break;
    default:
        result = snprintf(conversion_buffer, conversion_buffer_size, "<Unprintable VARIANT type.>");
        break;
    }

    if(result < 0 || (size_t)result >= conversion_buffer_size ||
       (size_t)result > MAX_SCRIPT_STRING_LENGTH)
    {
        conversion_buffer[0] = '\0';
        return E_FAIL;
    }

    view->string = conversion_buffer;
    view->length = (size_t)result;

    return S_OK;
}

/*
- Caskey, Damon V.
- 2026-08-11
-
- Copy a script variant's string representation into caller
  storage with explicit capacity and optional output length.
*/
HRESULT ScriptVariant_ToString(
    const ScriptVariant *svar,
    LPSTR buffer,
    size_t buffer_size,
    size_t *output_length
)
{
    ScriptVariantStringView view;

    if(output_length)
    {
        *output_length = 0;
    }

    if(!buffer || !buffer_size)
    {
        return E_FAIL;
    }

    buffer[0] = '\0';

    if(FAILED(ScriptVariant_GetStringView(
        svar,
        buffer,
        buffer_size,
        &view
    )))
    {
        return E_FAIL;
    }

    if(view.length >= buffer_size)
    {
        buffer[0] = '\0';
        return E_FAIL;
    }

    if(view.string != buffer)
    {
        memmove(buffer, view.string, view.length + 1);
    }

    if(output_length)
    {
        *output_length = view.length;
    }

    return S_OK;
}

/*
* Caskey, Damon V.
* Orginal author (Utunels?) and date unknown.
*
* Reworked 2026-06-02 to handle 64-bit integers.
*
* Copy a variant. Handles reference counting for
* string types.
*/
void ScriptVariant_Copy(ScriptVariant *svar, ScriptVariant *rightChild )
{
    /* Self-assignment must not release its only string reference or discard
     * owner provenance before it can be copied. Never refresh or erase a
     * copied stamp, including malformed metadata: clearing it could bypass
     * native argument guards. Explicit type changes remove provenance. */
    ScriptVariant_ProfileCarrier("copy", rightChild);
    if(svar == rightChild) return;
    if(svar->vt == VT_STR)
    {
        StrCache_Collect(svar->strVal);
    }
    svar->reference_kind = rightChild->reference_kind;
    memcpy(&svar->entity_ref, &rightChild->entity_ref, sizeof(svar->entity_ref));

    switch( rightChild->vt ) {
        case VT_INTEGER:
            svar->lVal = rightChild->lVal;
            break;

        case VT_INTEGER64:
            svar->llVal = rightChild->llVal;
            break;

        case VT_UINTEGER64:
            svar->ullVal = rightChild->ullVal;
            break;

        case VT_DECIMAL:
            memcpy(&svar->dblVal, &rightChild->dblVal, sizeof(svar->dblVal));
            break;

        case VT_PTR:
            /* Copy representation without evaluating a possibly retired
             * pointer. Its original stamp keeps later use guarded. */
            memcpy(&svar->ptrVal, &rightChild->ptrVal, sizeof(svar->ptrVal));
            break;

        case VT_STR:
            svar->strVal = rightChild->strVal;
            StrCache_Grab(svar->strVal);
            break;

        default:
            svar->ptrVal = NULL;
            break;
    }

    svar->vt = rightChild->vt;
}

/* Reference equality includes the owner kind and original lifetime. Copies
 * of a retired reference still denote it; a new owner at its address differs.
 * Ordinary opaque pointers retain their existing comparison behavior. */
static bool ScriptVariant_PointerEqual(const ScriptVariant *left,
    const ScriptVariant *right)
{
    if(left->reference_kind != right->reference_kind) return false;
    switch(left->reference_kind)
    {
    case SCRIPT_REFERENCE_ENTITY:
        return left->entity_ref.pool_id == right->entity_ref.pool_id &&
            left->entity_ref.unique_id == right->entity_ref.unique_id &&
            left->entity_ref.lifetime == right->entity_ref.lifetime;
    case SCRIPT_REFERENCE_VARLIST:
        return left->varlist_ref.lifetime == right->varlist_ref.lifetime;
    case SCRIPT_REFERENCE_NONE:
        return left->ptrVal == right->ptrVal;
    default:
        return false;
    }
}

/*
* Caskey, Damon V.
* 2026-06-04
*
* The following functions determine the
* appropriate type for a math operation
* based on the types of the operands, and
* set the result of a math operation, safely
* handling overflow and type promotion to
* 64-bit integers when necessary.
*/

static int ScriptVariant_IsDecimalMath(ScriptVariant *left, ScriptVariant *right)
{
    return left->vt == VT_DECIMAL || right->vt == VT_DECIMAL;
}

static int ScriptVariant_IsUnsignedMath(ScriptVariant *left, ScriptVariant *right)
{
    return left->vt == VT_UINTEGER64 || right->vt == VT_UINTEGER64;
}

static int ScriptVariant_Is64BitMath(ScriptVariant *left, ScriptVariant *right)
{
    return left->vt == VT_INTEGER64 ||
           right->vt == VT_INTEGER64 ||
           left->vt == VT_UINTEGER64 ||
           right->vt == VT_UINTEGER64;
}

/* The runtime tag is the numeric operand type; declarations remain dynamic. */
static int ScriptVariant_IsIntegerType(const ScriptVariant *var)
{
    return var && (var->vt == VT_INTEGER || var->vt == VT_INTEGER64 || var->vt == VT_UINTEGER64);
}

static int ScriptVariant_IsNumericType(const ScriptVariant *var)
{
    return var && (ScriptVariant_IsIntegerType(var) || var->vt == VT_DECIMAL);
}

static void ScriptVariant_RequireInteger(const char *operation, ScriptVariant *left, ScriptVariant *right)
{
    if(!ScriptVariant_IsIntegerType(left) || (right && !ScriptVariant_IsIntegerType(right))) {
        ScriptVariant_NumericError(operation, "integer operands required", left, right);
    }
}

// light version, for compiled call, faster than above, but not safe in some situations
ScriptVariant *ScriptVariant_Assign(ScriptVariant *svar, ScriptVariant *rightChild )
{
    ScriptVariant_Copy(svar, rightChild);
    return rightChild;
}


ScriptVariant *ScriptVariant_MulAssign(ScriptVariant *svar, ScriptVariant *rightChild )
{
    ScriptVariant_Copy(svar, ScriptVariant_Mul(svar, rightChild));
    return svar;
}


ScriptVariant *ScriptVariant_DivAssign(ScriptVariant *svar, ScriptVariant *rightChild )
{
    ScriptVariant_Copy(svar, ScriptVariant_Div(svar, rightChild));
    return svar;
}


ScriptVariant *ScriptVariant_AddAssign(ScriptVariant *svar, ScriptVariant *rightChild )
{
    ScriptVariant_Copy(svar, ScriptVariant_Add(svar, rightChild));
    return svar;
}


ScriptVariant *ScriptVariant_SubAssign(ScriptVariant *svar, ScriptVariant *rightChild )
{
    ScriptVariant_Copy(svar, ScriptVariant_Sub(svar, rightChild));
    return svar;
}


ScriptVariant *ScriptVariant_ModAssign(ScriptVariant *svar, ScriptVariant *rightChild )
{
    ScriptVariant_Copy(svar, ScriptVariant_Mod(svar, rightChild));
    return svar;
}

//Logical Operations

/*
* Logical OR.
*
* i || x
*/
ScriptVariant *ScriptVariant_Or( ScriptVariant *svar, ScriptVariant *rightChild )
{
    static ScriptVariant retvar = {{.lVal = 0}, VT_INTEGER};
    const BOOL result = (ScriptVariant_IsTrue(svar) || ScriptVariant_IsTrue(rightChild));
    ScriptVariant_ChangeType(&retvar, VT_INTEGER);
    retvar.lVal = result;
    return &retvar;
}


/*
* Logical AND.
*
* i && x
*/
ScriptVariant *ScriptVariant_And( ScriptVariant *svar, ScriptVariant *rightChild )
{
    static ScriptVariant retvar = {{.lVal = 0}, VT_INTEGER};
    const BOOL result = (ScriptVariant_IsTrue(svar) && ScriptVariant_IsTrue(rightChild));
    ScriptVariant_ChangeType(&retvar, VT_INTEGER);
    retvar.lVal = result;
    return &retvar;
}

/*
 * Damon V. Caskey
 * 2026-12-02
 * Bitwise operations use C's usual integer conversions. Decimal operands must
 * be converted explicitly instead of silently truncating in an integer-only
 * operator. Exact-width signed integer types have two's-complement storage.
 */
static void ScriptVariant_Bitwise(ScriptVariant *out, ScriptVariant *left,
                                  ScriptVariant *right, char operation)
{
    const char *name = operation == '|' ? "|" : operation == '&' ? "&" : "^";
    ScriptVariant_RequireInteger(name, left, right);
    if(ScriptVariant_IsUnsignedMath(left, right)) {
        uint64_t a, b, value;
        if(FAILED(ScriptVariant_Unsigned64Value(left, &a)) ||
           FAILED(ScriptVariant_Unsigned64Value(right, &b))) {
            ScriptVariant_NumericError(name, "integer operand cannot convert to the unsigned operation type", left, right);
        }
        value = operation == '|' ? a | b : operation == '&' ? a & b : a ^ b;
        ScriptVariant_SetUnsignedIntegerResult(out, value, 1);
    } else {
        int64_t a, b, value;
        if(FAILED(ScriptVariant_Integer64Value(left, &a)) ||
           FAILED(ScriptVariant_Integer64Value(right, &b))) {
            ScriptVariant_NumericError(name, "integer operand cannot convert to the signed operation type", left, right);
        }
        value = operation == '|' ? a | b : operation == '&' ? a & b : a ^ b;
        ScriptVariant_SetSignedIntegerResult(out, value, ScriptVariant_Is64BitMath(left, right));
    }
}

ScriptVariant *ScriptVariant_Bit_Or(ScriptVariant *left, ScriptVariant *right)
{
    static ScriptVariant result = {{.ptrVal = NULL}, VT_EMPTY};
    ScriptVariant_Bitwise(&result, left, right, '|');
    return &result;
}

ScriptVariant *ScriptVariant_Xor(ScriptVariant *left, ScriptVariant *right)
{
    static ScriptVariant result = {{.ptrVal = NULL}, VT_EMPTY};
    ScriptVariant_Bitwise(&result, left, right, '^');
    return &result;
}

ScriptVariant *ScriptVariant_Bit_And(ScriptVariant *left, ScriptVariant *right)
{
    static ScriptVariant result = {{.ptrVal = NULL}, VT_EMPTY};
    ScriptVariant_Bitwise(&result, left, right, '&');
    return &result;
}

void ScriptVariant_Bitwise_Not(ScriptVariant *var)
{
    ScriptVariant_RequireInteger("~", var, NULL);
    ScriptVariant_ClearReference(var);
    switch(var->vt) {
    case VT_INTEGER: var->lVal = ~var->lVal; break;
    case VT_INTEGER64: var->llVal = ~var->llVal; break;
    case VT_UINTEGER64: var->ullVal = ~var->ullVal; break;
    default: break;
    }
}

/*
* Caskey, Damon V.
* 2026-06-05
*
* Compare two integer script variants without
* converting through DOUBLE.
*
* Sets result to:
*   -1 if left is less than right
*    0 if left equals right
*    1 if left is greater than right
*
* Damon V. Caskey, 2026-12-02: Apply C's usual integer conversions.
* An unsigned 64-bit operand converts the other integer modulo 2^64.
*/
static HRESULT ScriptVariant_CompareIntegerValues(ScriptVariant *left, ScriptVariant *right, int *result)
{
    if(!ScriptVariant_IsIntegerType(left) || !ScriptVariant_IsIntegerType(right) || !result) return E_FAIL;
    if(ScriptVariant_IsUnsignedMath(left, right)) {
        uint64_t a, b;
        ScriptVariant_Unsigned64Value(left, &a);
        ScriptVariant_Unsigned64Value(right, &b);
        *result = (a > b) - (a < b);
    } else {
        int64_t a, b;
        ScriptVariant_Integer64Value(left, &a);
        ScriptVariant_Integer64Value(right, &b);
        *result = (a > b) - (a < b);
    }
    return S_OK;
}

/*
 * Function: ScriptVariant_CompareDecimalValues
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Compare numeric operands without host denormal flushing or NaN
 *          exceptions; preserve the explicit unordered result for NaNs.
 * Parameters: left and right are operands; result receives their ordering.
 * Returns: S_OK on publication or E_FAIL with the destination unchanged.
 */
static HRESULT ScriptVariant_CompareDecimalValues(const ScriptVariant *left,
    const ScriptVariant *right, ScriptDecimalOrder *result)
{
    uint64_t left_bits;
    uint64_t right_bits;

    ScriptVariant_ProfileCarrier("compare", left);
    ScriptVariant_ProfileCarrier("compare", right);

    /* Convert both operands before changing the caller's comparison result. */
    if(!result ||
       FAILED(ScriptVariant_NumericDecimalBits(left, &left_bits)) ||
       FAILED(ScriptVariant_NumericDecimalBits(right, &right_bits)))
    {
        return E_FAIL;
    }
    *result = ScriptDecimal_Compare(left_bits, right_bits);
    return S_OK;
}

/* Equality retains OpenBOR's explicit string, empty, and opaque-reference rules. */
ScriptVariant *ScriptVariant_Eq(ScriptVariant *svar, ScriptVariant *rightChild) {

    ScriptDecimalOrder decimal_order;
    int compare_result;
    static ScriptVariant retvar = {{.lVal = 0}, VT_INTEGER};

    ScriptVariant_ChangeType(&retvar, VT_INTEGER);

    /*
    * Integer equality should remain in integer space
    * so large 64-bit values compare exactly.
    */
    if (ScriptVariant_IsIntegerType(svar) &&
        ScriptVariant_IsIntegerType(rightChild)) {

        if (ScriptVariant_CompareIntegerValues(svar, rightChild, &compare_result) == S_OK) {
            retvar.lVal = (compare_result == 0);

        } else {
            retvar.lVal = 0;
        }

        return &retvar;
    }

    /*
    * Decimal comparison keeps legacy behavior when
    * either side is actually decimal.
    */
    if (ScriptVariant_CompareDecimalValues(svar, rightChild, &decimal_order) == S_OK) {
        retvar.lVal = (decimal_order == SCRIPT_DECIMAL_EQUAL);

    } else if (svar->vt == VT_STR && rightChild->vt == VT_STR) {
        retvar.lVal = !(strcmp(StrCache_Get(svar->strVal), StrCache_Get(rightChild->strVal)));

    } else if (svar->vt == VT_PTR && rightChild->vt == VT_PTR) {
        retvar.lVal = ScriptVariant_PointerEqual(svar, rightChild);

    } else if (svar->vt == VT_EMPTY && rightChild->vt == VT_EMPTY) {
        retvar.lVal = 1;

    } else {
        retvar.lVal = 0;
    }

    return &retvar;
}

/*
* Caskey, Damon V.
* Original author (Utunnels?) and date unknown.
*
* Reworked 2026-06-05 to compare 64-bit
* integer carriers without converting through
* DOUBLE.
*
* Not equal.
*
* i != x
*/
ScriptVariant *ScriptVariant_Ne(ScriptVariant *svar, ScriptVariant *rightChild) {

    ScriptDecimalOrder decimal_order;
    int compare_result;
    static ScriptVariant retvar = {{.lVal = 0}, VT_INTEGER};

    ScriptVariant_ChangeType(&retvar, VT_INTEGER);

    /*
    * Integer inequality should remain in integer
    * space so large 64-bit values compare exactly.
    */
    if (ScriptVariant_IsIntegerType(svar) &&
        ScriptVariant_IsIntegerType(rightChild)) {

        if (ScriptVariant_CompareIntegerValues(svar, rightChild, &compare_result) == S_OK) {
            retvar.lVal = (compare_result != 0);

        } else {
            retvar.lVal = 1;
        }

        return &retvar;
    }

    /*
    * Decimal comparison keeps legacy behavior when
    * either side is actually decimal.
    */
    if (ScriptVariant_CompareDecimalValues(svar, rightChild, &decimal_order) == S_OK) {
        retvar.lVal = (decimal_order != SCRIPT_DECIMAL_EQUAL);

    } else if (svar->vt == VT_STR && rightChild->vt == VT_STR) {
        retvar.lVal = (strcmp(StrCache_Get(svar->strVal), StrCache_Get(rightChild->strVal)) != 0);

    } else if (svar->vt == VT_PTR && rightChild->vt == VT_PTR) {
        retvar.lVal = !ScriptVariant_PointerEqual(svar, rightChild);

    } else if (svar->vt == VT_EMPTY && rightChild->vt == VT_EMPTY) {
        retvar.lVal = 0;

    } else {
        retvar.lVal = 1;
    }

    return &retvar;
}

/*
* Caskey, Damon V.
* Original author (Utunnels?) and date unknown.
*
* Reworked 2026-06-05 to compare 64-bit
* integer carriers without converting through
* DOUBLE.
*
* Less than.
*
* i < x
*/
ScriptVariant *ScriptVariant_Lt(ScriptVariant *svar, ScriptVariant *rightChild) {

    ScriptDecimalOrder decimal_order;
    int compare_result;
    static ScriptVariant retvar = {{.lVal = 0}, VT_INTEGER};

    ScriptVariant_ChangeType(&retvar, VT_INTEGER);

    /*
    * Integer comparison should remain in integer
    * space so large 64-bit values compare exactly.
    */
    if (ScriptVariant_IsIntegerType(svar) &&
        ScriptVariant_IsIntegerType(rightChild)) {

        if (ScriptVariant_CompareIntegerValues(svar, rightChild, &compare_result) == S_OK) {
            retvar.lVal = (compare_result < 0);

        } else {
            retvar.lVal = 0;
        }

        return &retvar;
    }

    /*
    * Decimal comparison keeps legacy behavior when
    * either side is actually decimal.
    */
    if (ScriptVariant_CompareDecimalValues(svar, rightChild, &decimal_order) == S_OK) {

        retvar.lVal = (decimal_order == SCRIPT_DECIMAL_LESS);

    } else if (svar->vt == VT_STR && rightChild->vt == VT_STR) {
        retvar.lVal = (strcmp(StrCache_Get(svar->strVal), StrCache_Get(rightChild->strVal)) < 0);

    } else if (svar->vt == VT_PTR && rightChild->vt == VT_PTR) {
        ScriptVariant_NumericError("<", "opaque references do not support ordering", svar, rightChild);

    } else if (svar->vt == VT_EMPTY || rightChild->vt == VT_EMPTY) {
        retvar.lVal = 0;

    } else {
        retvar.lVal = (svar->vt < rightChild->vt);
    }

    return &retvar;
}


/*
* Caskey, Damon V.
* Original author (Utunnels?) and date unknown.
*
* Reworked 2026-06-05 to compare 64-bit
* integer carriers without converting through
* DOUBLE.
*
* Greater than.
*
* i > x
*/
ScriptVariant *ScriptVariant_Gt(ScriptVariant *svar, ScriptVariant *rightChild) {

    ScriptDecimalOrder decimal_order;
    int compare_result;
    static ScriptVariant retvar = {{.lVal = 0}, VT_INTEGER};

    ScriptVariant_ChangeType(&retvar, VT_INTEGER);

    /*
    * Integer comparison should remain in integer
    * space so large 64-bit values compare exactly.
    */
    if (ScriptVariant_IsIntegerType(svar) &&
        ScriptVariant_IsIntegerType(rightChild)) {

        if (ScriptVariant_CompareIntegerValues(svar, rightChild, &compare_result) == S_OK) {

            retvar.lVal = (compare_result > 0);

        } else {
            retvar.lVal = 0;
        }

        return &retvar;
    }

    /*
    * Decimal comparison keeps legacy behavior when
    * either side is actually decimal.
    */
    if (ScriptVariant_CompareDecimalValues(svar, rightChild, &decimal_order) == S_OK) {

        retvar.lVal = (decimal_order == SCRIPT_DECIMAL_GREATER);

    } else if (svar->vt == VT_STR && rightChild->vt == VT_STR) {
        retvar.lVal = (strcmp(StrCache_Get(svar->strVal), StrCache_Get(rightChild->strVal)) > 0);

    } else if (svar->vt == VT_PTR && rightChild->vt == VT_PTR) {
        ScriptVariant_NumericError(">", "opaque references do not support ordering", svar, rightChild);

    } else if (svar->vt == VT_EMPTY || rightChild->vt == VT_EMPTY) {
        retvar.lVal = 0;

    } else {
        retvar.lVal = (svar->vt > rightChild->vt);
    }

    return &retvar;
}


/*
* Caskey, Damon V.
* Original author (Utunnels?) and date unknown.
*
* Reworked 2026-06-05 to compare 64-bit
* integer carriers without converting through
* DOUBLE.
*
* Greater than or equal to.
*
* i >= x
*/
ScriptVariant *ScriptVariant_Ge(ScriptVariant *svar, ScriptVariant *rightChild) {

    ScriptDecimalOrder decimal_order;
    int compare_result;
    static ScriptVariant retvar = {{.lVal = 0}, VT_INTEGER};

    ScriptVariant_ChangeType(&retvar, VT_INTEGER);

    /*
    * Integer comparison should remain in integer space
    * so large 64-bit values compare exactly.
    */
    if (ScriptVariant_IsIntegerType(svar) &&
        ScriptVariant_IsIntegerType(rightChild)) {

        if (ScriptVariant_CompareIntegerValues(svar, rightChild, &compare_result) == S_OK) {
            retvar.lVal = (compare_result >= 0);

        } else {
            retvar.lVal = 0;
        }

        return &retvar;
    }

    /*
    * Decimal comparison keeps legacy behavior when
    * either side is actually decimal.
    */
    if (ScriptVariant_CompareDecimalValues(svar, rightChild, &decimal_order) == S_OK) {
        retvar.lVal = (decimal_order == SCRIPT_DECIMAL_GREATER ||
            decimal_order == SCRIPT_DECIMAL_EQUAL);

    } else if (svar->vt == VT_STR && rightChild->vt == VT_STR) {
        retvar.lVal = (strcmp(StrCache_Get(svar->strVal), StrCache_Get(rightChild->strVal)) >= 0);

    } else if (svar->vt == VT_PTR && rightChild->vt == VT_PTR) {
        ScriptVariant_NumericError(">=", "opaque references do not support ordering", svar, rightChild);

    } else if (svar->vt == VT_EMPTY || rightChild->vt == VT_EMPTY) {
        retvar.lVal = 0;

    } else {
        retvar.lVal = (svar->vt >= rightChild->vt);
    }

    return &retvar;
}


/*
* Caskey, Damon V.
* Original author (Utunnels?) and date unknown.
*
* Reworked 2026-06-05 to compare 64-bit
* integer carriers without converting through
* DOUBLE.
*
* Less than or equal to.
*
* i <= x
*/
ScriptVariant *ScriptVariant_Le(ScriptVariant *svar, ScriptVariant *rightChild) {

    ScriptDecimalOrder decimal_order;
    int compare_result;
    static ScriptVariant retvar = {{.lVal = 0}, VT_INTEGER};

    ScriptVariant_ChangeType(&retvar, VT_INTEGER);

    /*
    * Integer comparison should remain in integer
    * space so large 64-bit values compare exactly.
    */
    if (ScriptVariant_IsIntegerType(svar) &&
        ScriptVariant_IsIntegerType(rightChild)) {

        if (ScriptVariant_CompareIntegerValues(svar, rightChild, &compare_result) == S_OK) {
            retvar.lVal = (compare_result <= 0);

        } else {
            retvar.lVal = 0;
        }

        return &retvar;
    }

    /*
    * Decimal comparison keeps legacy behavior when
    * either side is actually decimal.
    */
    if (ScriptVariant_CompareDecimalValues(svar, rightChild, &decimal_order) == S_OK) {
        retvar.lVal = (decimal_order == SCRIPT_DECIMAL_LESS ||
            decimal_order == SCRIPT_DECIMAL_EQUAL);

    } else if (svar->vt == VT_STR && rightChild->vt == VT_STR) {
        retvar.lVal = (strcmp(StrCache_Get(svar->strVal), StrCache_Get(rightChild->strVal)) <= 0);

    } else if (svar->vt == VT_PTR && rightChild->vt == VT_PTR) {
        ScriptVariant_NumericError("<=", "opaque references do not support ordering", svar, rightChild);

    } else if (svar->vt == VT_EMPTY || rightChild->vt == VT_EMPTY) {
        retvar.lVal = 0;

    } else {
        retvar.lVal = (svar->vt <= rightChild->vt);
    }

    return &retvar;
}


/*
 * Damon V. Caskey
 * 2026-12-02
 *
 * Shift counts and result widths come from the operands' stored types. Signed
 * left shift must be nonnegative and representable. Negative signed right
 * shift is explicitly arithmetic, implemented without a host signed shift.
 */
static void ScriptVariant_Shift(ScriptVariant *out, ScriptVariant *left,
                                ScriptVariant *right, int shift_left)
{
    const char *operation = shift_left ? "<<" : ">>";
    uint64_t count;
    unsigned width;
    ScriptVariant_RequireInteger(operation, left, right);
    width = left->vt == VT_INTEGER ? 32 : 64;
    if((right->vt == VT_INTEGER && right->lVal < 0) ||
       (right->vt == VT_INTEGER64 && right->llVal < 0)) {
        ScriptVariant_NumericError(operation, "negative shift count", left, right);
    }
    if(FAILED(ScriptVariant_Unsigned64Value(right, &count))) {
        ScriptVariant_NumericError(operation, "shift count cannot convert to an unsigned integer", left, right);
    }
    if(count >= width) {
        ScriptVariant_NumericError(operation, "shift count is not less than the left operand width", left, right);
    }
    if(left->vt == VT_UINTEGER64) {
        uint64_t value = shift_left ? left->ullVal << count : left->ullVal >> count;
        ScriptVariant_SetUnsignedIntegerResult(out, value, 1);
    } else {
        int64_t value, result;
        int64_t maximum = width == 32 ? INT32_MAX : INT64_MAX;
        if(FAILED(ScriptVariant_Integer64Value(left, &value))) {
            ScriptVariant_NumericError(operation, "shift operand cannot convert to the signed operation type", left, right);
        }
        if(shift_left) {
            if(value < 0 || (uint64_t)value > ((uint64_t)maximum >> count)) {
                ScriptVariant_NumericError(operation, "signed left shift is negative or exceeds its type", left, right);
            }
            result = (int64_t)((uint64_t)value << count);
        } else if(value < 0) {
            /* -(value + 1) is representable even when value is INT64_MIN. */
            result = -1 - (int64_t)((uint64_t)(-(value + 1)) >> count);
        } else {
            result = value >> count;
        }
        ScriptVariant_SetSignedIntegerResult(out, result, width == 64);
    }
}

ScriptVariant *ScriptVariant_Shl(ScriptVariant *left, ScriptVariant *right)
{
    static ScriptVariant result = {{.ptrVal = NULL}, VT_EMPTY};
    ScriptVariant_Shift(&result, left, right, 1);
    return &result;
}

ScriptVariant *ScriptVariant_Shr(ScriptVariant *left, ScriptVariant *right)
{
    static ScriptVariant result = {{.ptrVal = NULL}, VT_EMPTY};
    ScriptVariant_Shift(&result, left, right, 0);
    return &result;
}

/*
 * Function: ScriptVariant_DecimalArithmetic
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Calculate finite binary64 operators with nearest/even rounding and
 *          gradual underflow while preserving the host floating environment.
 * Parameters: left and right are operands; operation selects the calculation;
 *             name identifies its script diagnostic on failure.
 * Returns: Result bits on success; faults stop before any result publication.
 */
static uint64_t ScriptVariant_DecimalArithmetic(ScriptVariant *left,
    ScriptVariant *right, char operation, const char *name)
{
    uint64_t left_bits;
    uint64_t right_bits;
    uint64_t result_bits = 0;
    ScriptDecimalStatus status;

    ScriptVariant_ProfileCarrier(name, left);
    ScriptVariant_ProfileCarrier(name, right);

    /* Promote integer operands with the same contract used by convert(). */
    if(FAILED(ScriptVariant_NumericDecimalBits(left, &left_bits)) ||
       FAILED(ScriptVariant_NumericDecimalBits(right, &right_bits)))
    {
        ScriptVariant_NumericError(name, "numeric operands required", left, right);
    }

    /* Translate core failures before publishing any live variant value. */
    status = ScriptDecimal_Calculate(left_bits, right_bits, operation, &result_bits);
    switch(status)
    {
    case SCRIPT_DECIMAL_OK:
    {
        return result_bits;
    }
    case SCRIPT_DECIMAL_NONFINITE:
    {
        ScriptVariant_NumericError(name, "finite decimal operands required", left, right);
        break;
    }
    case SCRIPT_DECIMAL_DIVIDE_BY_ZERO:
    {
        ScriptVariant_NumericError(name, "division by zero", left, right);
        break;
    }
    case SCRIPT_DECIMAL_OVERFLOW:
    {
        ScriptVariant_NumericError(name, "decimal result exceeds the finite binary64 range", left, right);
        break;
    }
    default:
    {
        ScriptVariant_NumericError(name, "invalid decimal operation", left, right);
        break;
    }
    }
    return result_bits;
}

/*
 * Apply C's usual arithmetic conversions to the runtime carriers. Overflow
 * never changes a signed result's type. Checked 64-bit helpers may still be
 * used as probes by native math APIs; an operator turns their failure into a
 * fatal diagnostic. Unsigned arithmetic is deliberately modulo 2^64.
 */
static void ScriptVariant_Arithmetic(ScriptVariant *out, ScriptVariant *left,
                                     ScriptVariant *right, char operation, const char *name)
{
    if(!ScriptVariant_IsNumericType(left) || !ScriptVariant_IsNumericType(right)) {
        ScriptVariant_NumericError(name, "numeric operands required", left, right);
    }
    if(operation == '%') ScriptVariant_RequireInteger(name, left, right);
    if(ScriptVariant_IsDecimalMath(left, right)) {
        uint64_t result_bits = ScriptVariant_DecimalArithmetic(left, right, operation, name);
        ScriptVariant_ChangeType(out, VT_DECIMAL);
        memcpy(&out->dblVal, &result_bits, sizeof(result_bits));
        ScriptVariant_ProfileCarrier("arithmetic result", out);
    } else if(ScriptVariant_IsUnsignedMath(left, right)) {
        uint64_t a, b, result = 0;
        ScriptVariant_Unsigned64Value(left, &a);
        ScriptVariant_Unsigned64Value(right, &b);
        if((operation == '/' || operation == '%') && b == 0) {
            ScriptVariant_NumericError(name, "division or remainder by zero", left, right);
        }
        switch(operation) {
        case '+': result = a + b; break;
        case '-': result = a - b; break;
        case '*': result = a * b; break;
        case '/': result = a / b; break;
        case '%': result = a % b; break;
        }
        ScriptVariant_SetUnsignedIntegerResult(out, result, 1);
    } else {
        int64_t a, b, result = 0;
        int wide = ScriptVariant_Is64BitMath(left, right);
        int64_t minimum = wide ? INT64_MIN : INT32_MIN;
        int64_t maximum = wide ? INT64_MAX : INT32_MAX;
        int valid = 0;
        ScriptVariant_Integer64Value(left, &a);
        ScriptVariant_Integer64Value(right, &b);
        if(operation == '/' || operation == '%') {
            if(b == 0) ScriptVariant_NumericError(name, "division or remainder by zero", left, right);
            /* Remainder is also undefined when the quotient cannot fit. */
            if(a == minimum && b == -1) {
                ScriptVariant_NumericError(name, "signed division quotient overflows its type", left, right);
            }
        }
        switch(operation) {
        case '+': valid = ScriptVariant_AddSigned64(a, b, &result); break;
        case '-': valid = ScriptVariant_SubSigned64(a, b, &result); break;
        case '*': valid = ScriptVariant_MulSigned64(a, b, &result); break;
        case '/': valid = ScriptVariant_DivSigned64(a, b, &result); break;
        case '%': valid = ScriptVariant_ModSigned64(a, b, &result); break;
        }
        if(!valid || result < minimum || result > maximum) {
            ScriptVariant_NumericError(name, "signed integer overflow", left, right);
        }
        ScriptVariant_SetSignedIntegerResult(out, result, wide);
    }
}

ScriptVariant *ScriptVariant_Add(ScriptVariant *svar, ScriptVariant *rightChild)
{
    static ScriptVariant retvar = {{.ptrVal = NULL}, VT_EMPTY};
    /*
    * String concatenation behavior.
    *
    * If either operand is a string, convert both operands
    * to strings and concatenate them into a new cache entry.
    */
    if (svar->vt == VT_STR || rightChild->vt == VT_STR) {

        CHAR *destination_string;
        CHAR conversion_a[SCRIPT_VARIANT_CONVERSION_BUFFER_LENGTH];
        CHAR conversion_b[SCRIPT_VARIANT_CONVERSION_BUFFER_LENGTH];
        ScriptVariantStringView view_a;
        ScriptVariantStringView view_b;

        if(FAILED(ScriptVariant_GetStringView(
                svar,
                conversion_a,
                sizeof(conversion_a),
                &view_a)) ||
           FAILED(ScriptVariant_GetStringView(
                rightChild,
                conversion_b,
                sizeof(conversion_b),
                &view_b)) ||
           view_a.length > MAX_SCRIPT_STRING_LENGTH - view_b.length)
        {
            ScriptVariant_Clear(&retvar);
            return &retvar;
        }

        ScriptVariant_ChangeType(&retvar, VT_STR);

        /*
        * String variants store a string-cache index, not
        * inline text. Reserve a cache entry large enough for
        * both operands and get its writable character buffer.
        */
        retvar.strVal = StrCache_Pop((int)(view_a.length + view_b.length));
        destination_string = StrCache_Get(retvar.strVal);

        /*
        * Fill the cache-owned buffer: left operand first,
        * then right operand at the end of the left text.
        */
        memcpy(destination_string, view_a.string, view_a.length);
        memcpy(destination_string + view_a.length, view_b.string, view_b.length);

        /*
        * Finalize the cache-owned buffer as a C string.
        * The cache releases it later through reference
        * counting.
        */
        destination_string[view_a.length + view_b.length] = '\0';

        return &retvar;
    }


    ScriptVariant_Arithmetic(&retvar, svar, rightChild, '+', "+");
    return &retvar;
}

ScriptVariant *ScriptVariant_Sub(ScriptVariant *left, ScriptVariant *right)
{
    static ScriptVariant result = {{.ptrVal = NULL}, VT_EMPTY};
    ScriptVariant_Arithmetic(&result, left, right, '-', "-");
    return &result;
}

ScriptVariant *ScriptVariant_Mul(ScriptVariant *left, ScriptVariant *right)
{
    static ScriptVariant result = {{.ptrVal = NULL}, VT_EMPTY};
    ScriptVariant_Arithmetic(&result, left, right, '*', "*");
    return &result;
}

ScriptVariant *ScriptVariant_Div(ScriptVariant *left, ScriptVariant *right)
{
    static ScriptVariant result = {{.ptrVal = NULL}, VT_EMPTY};
    ScriptVariant_Arithmetic(&result, left, right, '/', "/");
    return &result;
}

ScriptVariant *ScriptVariant_Mod(ScriptVariant *left, ScriptVariant *right)
{
    static ScriptVariant result = {{.ptrVal = NULL}, VT_EMPTY};
    ScriptVariant_Arithmetic(&result, left, right, '%', "%");
    return &result;
}

void ScriptVariant_Inc_Op(ScriptVariant *var)
{
    ScriptVariant one = {{.lVal = 1}, VT_INTEGER};
    ScriptVariant_Arithmetic(var, var, &one, '+', "++");
}

ScriptVariant *ScriptVariant_Inc_Op2(ScriptVariant *var)
{
    static ScriptVariant previous = {{.ptrVal = NULL}, VT_EMPTY};
    ScriptVariant_Copy(&previous, var);
    ScriptVariant_Inc_Op(var);
    return &previous;
}

void ScriptVariant_Dec_Op(ScriptVariant *var)
{
    ScriptVariant one = {{.lVal = 1}, VT_INTEGER};
    ScriptVariant_Arithmetic(var, var, &one, '-', "--");
}

ScriptVariant *ScriptVariant_Dec_Op2(ScriptVariant *var)
{
    static ScriptVariant previous = {{.ptrVal = NULL}, VT_EMPTY};
    ScriptVariant_Copy(&previous, var);
    ScriptVariant_Dec_Op(var);
    return &previous;
}

void ScriptVariant_Pos(ScriptVariant *var)
{
    ScriptVariant_ProfileCarrier("unary +", var);
    if(!ScriptVariant_IsNumericType(var)) {
        ScriptVariant_NumericError("unary +", "numeric operand required", var, NULL);
    }
    /* Damon V. Caskey - 2026-12-03
     * Inspect stored bits so finite subnormals retain their value. */
    if(var->vt == VT_DECIMAL && !ScriptDecimal_IsFinite(ScriptVariant_DecimalBits(var))) {
        ScriptVariant_NumericError("unary +", "finite decimal operand required", var, NULL);
    }
    ScriptVariant_ClearReference(var);
}

void ScriptVariant_Neg(ScriptVariant *var)
{
    ScriptVariant_ProfileCarrier("unary -", var);
    if(!ScriptVariant_IsNumericType(var)) {
        ScriptVariant_NumericError("unary -", "numeric operand required", var, NULL);
    }
    ScriptVariant_ClearReference(var);
    switch(var->vt) {
    case VT_INTEGER:
        if(var->lVal == INT32_MIN) ScriptVariant_NumericError("unary -", "signed integer overflow", var, NULL);
        var->lVal = -var->lVal;
        break;
    case VT_INTEGER64:
        if(var->llVal == INT64_MIN) ScriptVariant_NumericError("unary -", "signed integer overflow", var, NULL);
        var->llVal = -var->llVal;
        break;
    case VT_UINTEGER64:
        var->ullVal = UINT64_C(0) - var->ullVal;
        break;
    case VT_DECIMAL:
    {
        uint64_t bits = ScriptVariant_DecimalBits(var);

        /* Negation only changes the sign, including for either zero sign. */
        if(!ScriptDecimal_IsFinite(bits))
        {
            ScriptVariant_NumericError("unary -", "finite decimal operand required", var, NULL);
        }
        bits ^= SCRIPT_DECIMAL_SIGN_MASK;
        memcpy(&var->dblVal, &bits, sizeof(bits));
        break;
    }
    default: break;
    }
}

// !i
void ScriptVariant_Boolean_Not(ScriptVariant *svar )
{
    /*
    static ScriptVariant retvar = {{.lVal=0}, VT_INTEGER};
    retvar.lVal = !ScriptVariant_IsTrue(svar);
    ScriptVariant_Copy(svar, &retvar);
    return svar;*/
    BOOL b = !ScriptVariant_IsTrue(svar);
    ScriptVariant_ChangeType(svar, VT_INTEGER);
    svar->lVal = b;

}
