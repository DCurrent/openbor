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
#include <errno.h>
#include <float.h>
#include <locale.h>
#include <math.h>
#include "globals.h"
#include "ScriptVariant.h"
#include "ScriptVariantInteger.h"

/* Engine-owned fatal exit, also supplied by standalone interpreter hosts. */
extern void borShutdown(int status, const char *msg, ...);

/* Finite/range guards are part of the script contract, not optimizations. */
#if defined(__FAST_MATH__) || (defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__ > 0)
#error "ScriptVariant requires strict floating-point semantics; disable fast/finite-only math"
#endif
#if FLT_RADIX != 2 || DBL_MANT_DIG != 53 || DBL_MAX_EXP != 1024
#error "ScriptVariant decimals require IEEE binary64 storage"
#endif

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
 * Float-to-integer conversion follows C truncation toward zero. Check the
 * truncated value, not the input fraction, and use exact exclusive power-of-
 * two upper bounds: casting INT64_MAX to double rounds it up to 2^63.
 */
static DOUBLE ScriptVariant_CheckedTruncation(ScriptVariant *var, DOUBLE minimum,
                                             DOUBLE upper, const char *operation)
{
    DOUBLE value;
    if(!isfinite(var->dblVal)) {
        ScriptVariant_NumericError(operation, "non-finite decimal cannot convert to an integer", var, NULL);
    }
    value = trunc(var->dblVal);
    if(value < minimum || value >= upper) {
        ScriptVariant_NumericError(operation, "decimal is outside the destination integer range", var, NULL);
    }
    return value;
}

HRESULT ScriptVariant_IntegerValue(ScriptVariant *var, LONG *pVal)
{
    if(!var || !pVal) return E_FAIL;
    switch(var->vt) {
    case VT_INTEGER: *pVal = var->lVal; return S_OK;
    case VT_DECIMAL:
        *pVal = (LONG)ScriptVariant_CheckedTruncation(var, -0x1p31, 0x1p31, "integer");
        return S_OK;
    case VT_INTEGER64:
        if(var->llVal < INT32_MIN || var->llVal > INT32_MAX) return E_FAIL;
        *pVal = (LONG)var->llVal;
        return S_OK;
    case VT_UINTEGER64:
        if(var->ullVal > (uint64_t)INT32_MAX) return E_FAIL;
        *pVal = (LONG)var->ullVal;
        return S_OK;
    default: return E_FAIL;
    }
}

/*
 * Damon V. Caskey
 * 2026-12-02
 * Choose nearest, ties-to-even for C's implementation-defined inexact integer
 * conversion. The retained significand and its power-of-two scaling are exact,
 * so the caller's floating-point rounding mode cannot change this conversion.
 */
static DOUBLE ScriptVariant_UnsignedDecimal(uint64_t value)
{
    uint64_t significant = value, discarded, halfway;
    unsigned shift = 0;
    while(significant > UINT64_C(0x1fffffffffffff)) {
        significant >>= 1;
        ++shift;
    }
    if(shift) {
        discarded = value & ((UINT64_C(1) << shift) - 1);
        halfway = UINT64_C(1) << (shift - 1);
        if(discarded > halfway || (discarded == halfway && (significant & 1))) ++significant;
    }
    return ldexp((DOUBLE)significant, (int)shift);
}

HRESULT ScriptVariant_DecimalValue(ScriptVariant *var, DOUBLE *pVal)
{
    if(!var || !pVal) return E_FAIL;
    switch(var->vt) {
    case VT_INTEGER: *pVal = (DOUBLE)var->lVal; return S_OK;
    case VT_INTEGER64:
        *pVal = var->llVal < 0 ? -ScriptVariant_UnsignedDecimal(UINT64_C(0) - (uint64_t)var->llVal)
                              : ScriptVariant_UnsignedDecimal((uint64_t)var->llVal);
        return S_OK;
    case VT_UINTEGER64: *pVal = ScriptVariant_UnsignedDecimal(var->ullVal); return S_OK;
    case VT_DECIMAL: *pVal = var->dblVal; return S_OK;
    default: return E_FAIL;
    }
}

HRESULT ScriptVariant_Integer64Value(ScriptVariant *var, int64_t *pVal)
{
    if(!var || !pVal) return E_FAIL;
    switch(var->vt) {
    case VT_INTEGER: *pVal = (int64_t)var->lVal; return S_OK;
    case VT_INTEGER64: *pVal = var->llVal; return S_OK;
    case VT_UINTEGER64:
        if(var->ullVal > (uint64_t)INT64_MAX) return E_FAIL;
        *pVal = (int64_t)var->ullVal;
        return S_OK;
    case VT_DECIMAL:
        *pVal = (int64_t)ScriptVariant_CheckedTruncation(var, -0x1p63, 0x1p63, "integer64");
        return S_OK;
    default: return E_FAIL;
    }
}

HRESULT ScriptVariant_Unsigned64Value(ScriptVariant *var, uint64_t *pVal)
{
    if(!var || !pVal) return E_FAIL;
    switch(var->vt) {
    /* C defines conversion of a negative integer to unsigned modulo 2^64. */
    case VT_INTEGER: *pVal = (uint64_t)var->lVal; return S_OK;
    case VT_INTEGER64: *pVal = (uint64_t)var->llVal; return S_OK;
    case VT_UINTEGER64: *pVal = var->ullVal; return S_OK;
    case VT_DECIMAL:
        *pVal = (uint64_t)ScriptVariant_CheckedTruncation(var, 0.0, 0x1p64, "unsigned64");
        return S_OK;
    default: return E_FAIL;
    }
}

HRESULT ScriptVariant_NonnegativeUnsigned64Value(ScriptVariant *var, uint64_t *pVal)
{
    if(!var || !pVal) return E_FAIL;
    if(var->vt == VT_DECIMAL && !isfinite(var->dblVal)) {
        ScriptVariant_NumericError("unsigned64", "non-finite decimal cannot convert to an integer", var, NULL);
    }
    if((var->vt == VT_INTEGER && var->lVal < 0) ||
       (var->vt == VT_INTEGER64 && var->llVal < 0) ||
       (var->vt == VT_DECIMAL && var->dblVal < 0.0)) {
        return E_FAIL;
    }
    return ScriptVariant_Unsigned64Value(var, pVal);
}

/* ASCII whitespace is fixed regardless of the host's character locale. */
static int ScriptVariant_TextSpace(char value)
{
    return value == ' ' || value == '\t' || value == '\n' ||
           value == '\r' || value == '\f' || value == '\v';
}

/*
 * Checked base-ten conversion for creator text. Consume the complete input;
 * parse a magnitude before applying its sign, so INT64_MIN never requires
 * negating an unrepresentable signed positive value. Commit only on success.
 */
HRESULT ScriptVariant_ParseIntegerText(ScriptVariant *var, const char *text, VARTYPE target)
{
    const char *cursor;
    uint64_t magnitude = 0, limit;
    int negative = 0, digits = 0;
    int64_t signed_value;
    if(!var || !text || (target != VT_INTEGER && target != VT_INTEGER64 && target != VT_UINTEGER64)) {
        return E_FAIL;
    }
    cursor = text;
    while(ScriptVariant_TextSpace(*cursor)) ++cursor;
    if(*cursor == '+' || *cursor == '-') negative = (*cursor++ == '-');
    while(*cursor >= '0' && *cursor <= '9') {
        unsigned digit = (unsigned)(*cursor++ - '0');
        if(magnitude > (UINT64_MAX - digit) / 10) return E_FAIL;
        magnitude = magnitude * 10 + digit;
        digits = 1;
    }
    while(ScriptVariant_TextSpace(*cursor)) ++cursor;
    if(!digits || *cursor) return E_FAIL;
    if(target == VT_UINTEGER64) {
        ScriptVariant_ChangeType(var, target);
        var->ullVal = negative ? UINT64_C(0) - magnitude : magnitude;
        return S_OK;
    }
    limit = target == VT_INTEGER ? (uint64_t)INT32_MAX : (uint64_t)INT64_MAX;
    if(negative) ++limit;
    if(magnitude > limit) return E_FAIL;
    signed_value = negative ? (magnitude == (UINT64_C(1) << 63) ? INT64_MIN : -(int64_t)magnitude)
                            : (int64_t)magnitude;
    ScriptVariant_ChangeType(var, target);
    if(target == VT_INTEGER) var->lVal = (LONG)signed_value;
    else var->llVal = signed_value;
    return S_OK;
}

/* Validate the ASCII finite-number grammar before calling the host library.
 * strtod() may otherwise accept additional locale-specific input forms. */
static int ScriptVariant_DecimalTextSyntax(const char *text)
{
    const char *cursor = text;
    int hexadecimal = 0, digits = 0;
    if(*cursor == '+' || *cursor == '-') ++cursor;
    if(cursor[0] == '0' && (cursor[1] == 'x' || cursor[1] == 'X')) {
        hexadecimal = 1;
        cursor += 2;
    }
    for(;;) {
        if((*cursor >= '0' && *cursor <= '9') ||
           (hexadecimal && ((*cursor >= 'a' && *cursor <= 'f') || (*cursor >= 'A' && *cursor <= 'F')))) {
            digits = 1;
            ++cursor;
        } else break;
    }
    if(*cursor == '.') {
        ++cursor;
        for(;;) {
            if((*cursor >= '0' && *cursor <= '9') ||
               (hexadecimal && ((*cursor >= 'a' && *cursor <= 'f') || (*cursor >= 'A' && *cursor <= 'F')))) {
                digits = 1;
                ++cursor;
            } else break;
        }
    }
    if(!digits) return 0;
    if(hexadecimal ? (*cursor == 'p' || *cursor == 'P') : (*cursor == 'e' || *cursor == 'E')) {
        ++cursor;
        if(*cursor == '+' || *cursor == '-') ++cursor;
        if(*cursor < '0' || *cursor > '9') return 0;
        do { ++cursor; } while(*cursor >= '0' && *cursor <= '9');
    }
    while(ScriptVariant_TextSpace(*cursor)) ++cursor;
    return *cursor == '\0';
}

HRESULT ScriptVariant_ParseDecimalText(ScriptVariant *var, const char *text)
{
    const char *start;
    char *end;
    DOUBLE value;
    if(!var || !text) return E_FAIL;
    start = text;
    while(ScriptVariant_TextSpace(*start)) ++start;
    if(!ScriptVariant_DecimalTextSyntax(start)) return E_FAIL;
    /* OpenBOR starts in the C locale. Refuse an incompatible host locale
     * instead of silently interpreting the same script text differently. */
    if(strcmp(localeconv()->decimal_point, ".") != 0) return E_FAIL;
    errno = 0;
    value = strtod(start, &end);
    if(end == start || errno == ERANGE || !isfinite(value)) return E_FAIL;
    while(ScriptVariant_TextSpace(*end)) ++end;
    if(*end) return E_FAIL;
    ScriptVariant_ChangeType(var, VT_DECIMAL);
    var->dblVal = value;
    return S_OK;
}

BOOL ScriptVariant_IsTrue(ScriptVariant *svar) {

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
            return svar->dblVal != 0.0;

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
            svar->dblVal = rightChild->dblVal;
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
        ScriptVariant_Unsigned64Value(left, &a);
        ScriptVariant_Unsigned64Value(right, &b);
        value = operation == '|' ? a | b : operation == '&' ? a & b : a ^ b;
        ScriptVariant_SetUnsignedIntegerResult(out, value, 1);
    } else {
        int64_t a, b, value;
        ScriptVariant_Integer64Value(left, &a);
        ScriptVariant_Integer64Value(right, &b);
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

/* Equality retains OpenBOR's explicit string, empty, and opaque-reference rules. */
ScriptVariant *ScriptVariant_Eq(ScriptVariant *svar, ScriptVariant *rightChild) {

    DOUBLE dbl1;
    DOUBLE dbl2;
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
    if (ScriptVariant_DecimalValue(svar, &dbl1) == S_OK &&
        ScriptVariant_DecimalValue(rightChild, &dbl2) == S_OK) {
        retvar.lVal = (dbl1 == dbl2);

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

    DOUBLE dbl1;
    DOUBLE dbl2;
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
    if (ScriptVariant_DecimalValue(svar, &dbl1) == S_OK &&
        ScriptVariant_DecimalValue(rightChild, &dbl2) == S_OK) {
        retvar.lVal = (dbl1 != dbl2);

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

    DOUBLE dbl1;
    DOUBLE dbl2;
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
    if (ScriptVariant_DecimalValue(svar, &dbl1) == S_OK &&
        ScriptVariant_DecimalValue(rightChild, &dbl2) == S_OK) {

        retvar.lVal = (dbl1 < dbl2);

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

    DOUBLE dbl1;
    DOUBLE dbl2;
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
    if (ScriptVariant_DecimalValue(svar, &dbl1) == S_OK &&
        ScriptVariant_DecimalValue(rightChild, &dbl2) == S_OK) {

        retvar.lVal = (dbl1 > dbl2);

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

    DOUBLE dbl1;
    DOUBLE dbl2;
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
    if (ScriptVariant_DecimalValue(svar, &dbl1) == S_OK &&
        ScriptVariant_DecimalValue(rightChild, &dbl2) == S_OK) {
        retvar.lVal = (dbl1 >= dbl2);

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

    DOUBLE dbl1;
    DOUBLE dbl2;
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
    if (ScriptVariant_DecimalValue(svar, &dbl1) == S_OK &&
        ScriptVariant_DecimalValue(rightChild, &dbl2) == S_OK) {
        retvar.lVal = (dbl1 <= dbl2);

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
    ScriptVariant_Unsigned64Value(right, &count);
    if(count >= width) {
        ScriptVariant_NumericError(operation, "shift count is not less than the left operand width", left, right);
    }
    if(left->vt == VT_UINTEGER64) {
        uint64_t value = shift_left ? left->ullVal << count : left->ullVal >> count;
        ScriptVariant_SetUnsignedIntegerResult(out, value, 1);
    } else {
        int64_t value, result;
        int64_t maximum = width == 32 ? INT32_MAX : INT64_MAX;
        ScriptVariant_Integer64Value(left, &value);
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
 * Guard finite binary64 arithmetic before performing it. Exponent reduction
 * keeps multiplication/division probes in [0.25, 1], far from overflow. fma()
 * supplies the exact rounding residual when a probe lands on the range limit.
 * This also avoids falsely rejecting representable boundary products such as
 * (DBL_MAX / 2) * 2, which a conservatively rounded quotient check would reject.
 */
static int ScriptVariant_DecimalOverflow(DOUBLE left, DOUBLE right, char operation)
{
    DOUBLE a, b, probe, limit;
    int exponent_a, exponent_b, exponent;
    if(operation == '+' || operation == '-') {
        if(operation == '-') right = -right;
        if((left > 0.0 && right > 0.0) || (left < 0.0 && right < 0.0)) {
            a = fabs(left);
            b = fabs(right);
            if(a < b) { DOUBLE swap = a; a = b; b = swap; }
            /* For a > DBL_MAX/2 the subtraction is exact (Sterbenz's lemma). */
            return a > DBL_MAX / 2 && b > DBL_MAX - a;
        }
        return 0;
    }
    if(left == 0.0 || (operation == '*' && right == 0.0)) return 0;
    a = frexp(fabs(left), &exponent_a);
    b = frexp(fabs(right), &exponent_b);
    if(operation == '*') {
        exponent = exponent_a + exponent_b;
        if(exponent <= DBL_MAX_EXP) return 0;
        if(exponent > DBL_MAX_EXP + 1) return 1;
        limit = 0x1.fffffffffffffp-2;
        probe = a * b;
        return probe > limit || (probe == limit && fma(a, b, -probe) > 0.0);
    }
    exponent = exponent_a - exponent_b;
    if(exponent < DBL_MAX_EXP) return 0;
    if(exponent > DBL_MAX_EXP) return 1;
    limit = 0x1.fffffffffffffp-1;
    probe = b * limit;
    return a > probe || (a == probe && fma(b, limit, -probe) < 0.0);
}

static DOUBLE ScriptVariant_DecimalArithmetic(ScriptVariant *left, ScriptVariant *right,
                                             char operation, const char *name)
{
    DOUBLE a, b, result = 0.0;
    ScriptVariant_DecimalValue(left, &a);
    ScriptVariant_DecimalValue(right, &b);
    if(!isfinite(a) || !isfinite(b)) {
        ScriptVariant_NumericError(name, "finite decimal operands required", left, right);
    }
    if(operation == '/' && b == 0.0) {
        ScriptVariant_NumericError(name, "division by zero", left, right);
    }
    if(ScriptVariant_DecimalOverflow(a, b, operation)) {
        ScriptVariant_NumericError(name, "decimal result exceeds the finite binary64 range", left, right);
    }
    switch(operation) {
    case '+': result = a + b; break;
    case '-': result = a - b; break;
    case '*': result = a * b; break;
    case '/': result = a / b; break;
    }
    if(!isfinite(result)) {
        ScriptVariant_NumericError(name, "non-finite decimal result", left, right);
    }
    return result;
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
        DOUBLE result = ScriptVariant_DecimalArithmetic(left, right, operation, name);
        ScriptVariant_ChangeType(out, VT_DECIMAL);
        out->dblVal = result;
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
    if(!ScriptVariant_IsNumericType(var)) {
        ScriptVariant_NumericError("unary +", "numeric operand required", var, NULL);
    }
    if(var->vt == VT_DECIMAL && !isfinite(var->dblVal)) {
        ScriptVariant_NumericError("unary +", "finite decimal operand required", var, NULL);
    }
    ScriptVariant_ClearReference(var);
}

void ScriptVariant_Neg(ScriptVariant *var)
{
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
        if(!isfinite(var->dblVal)) ScriptVariant_NumericError("unary -", "finite decimal operand required", var, NULL);
        var->dblVal = -var->dblVal;
        break;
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
