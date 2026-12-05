/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

#ifndef SCRIPTVARIANT_H
#define SCRIPTVARIANT_H

#include "depends.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "NumericConversion.h"
#include "RealConversion.h"
#include <string.h>
#include "ScriptProfiler.h"
#include "../gamelib/entity_pool.h"
#include "../openborscript/varlist_reference.h"

typedef enum VariantType {

    VT_EMPTY       = 0,           // Not initialized.
    VT_INTEGER     = (1U << 0),   // LONG / legacy script integer.
    VT_DECIMAL     = (1U << 1),   // double.
    VT_INTEGER64   = (1U << 2),   // Signed 64-bit integer.
    VT_UINTEGER64  = (1U << 3),   // Unsigned 64-bit integer.
    VT_PTR         = (1U << 4),   // void*.
    VT_STR         = (1U << 5)    // char*.
} VARTYPE;

/* Damon V. Caskey - 2026-12-02
 * Keep pointer provenance separate from the script-visible VT_PTR type and
 * from identity fields whose zero values can be valid in other registries. */
enum
{
    SCRIPT_REFERENCE_NONE = 0,
    SCRIPT_REFERENCE_ENTITY = 1,
    SCRIPT_REFERENCE_VARLIST = 2
};

/*
* Script strings are dynamically allocated. This is a policy
* bound, not the capacity of a fixed storage buffer.
*/
#define MAX_SCRIPT_STRING_LENGTH                 65535U
#define SCRIPT_VARIANT_CONVERSION_BUFFER_LENGTH    512U

/*
* Query masks only. These are not concrete
* types and must never be stored in
* ScriptVariant.vt or property type maps.
*/
#define VT_INTANY  (VT_INTEGER | VT_INTEGER64 | VT_UINTEGER64)
#define VT_NUMERIC (VT_DECIMAL | VT_INTANY)

#pragma pack(4)

typedef struct ScriptVariant {
    
    union{
        LONG                lVal;
        int64_t             llVal;
        uint64_t            ullVal;
        VOID               *ptrVal;
        DOUBLE              dblVal;
        int                 strVal;
    };

    VARTYPE vt;

    /* Damon V. Caskey - 2026-12-02
     * Pointer producers preserve their original owner identity independently
     * of reusable allocation addresses. Share stamp storage so adding a new
     * owner kind costs four bytes, not another identity in every variant. */
    uint32_t reference_kind;
    union
    {
        s_entity_reference entity_ref;
        s_varlist_reference varlist_ref;
    };
} ScriptVariant;

typedef struct ScriptVariantStringView {
    const CHAR *string;
    size_t length;
} ScriptVariantStringView;

/*
* Caskey, Damon V.
* 2023-04-17
* 
* Keep meta data about a variant type
* for debugging output.
*/
typedef struct s_script_variant_meta
{
    const char* id_string;
    const char* print_format;
} s_script_variant_meta;

extern const s_script_variant_meta script_variant_meta_list[];

#pragma pack()

//clear the string cache
void StrCache_Clear();
/* Damon V. Caskey, 2026-12-02. Zero permanently disables cache checkpoints. */
uint64_t StrCache_GetLifetime(void);
// int the string cache
//void StrCache_Init();
void StrCache_Collect(int index);
int StrCache_Pop(int length);
int StrCache_CreateNewFrom(const CHAR *str);
CHAR *StrCache_Get(int index);
void ScriptVariant_Clear(ScriptVariant *var);

void ScriptVariant_Init(ScriptVariant *var);
/* Diagnostic only; ignores non-default real carriers and uninitialized values. */
void ScriptVariant_ProfileCarrier(const char *operation, const ScriptVariant *value);
void ScriptVariant_Copy(ScriptVariant *svar, ScriptVariant *rightChild ); // faster in some situations
void ScriptVariant_ChangeType(ScriptVariant *var, VARTYPE cvt);
/* Explicit producers stamp the current registered owner lifetime before
 * replacing an initialized value. NULL creates an ordinary typed null; a
 * rejected non-NULL pointer leaves the destination unchanged. Copies retain
 * the original stamp, including a stale one, and never renew its lifetime.
 * Validation resolves registry metadata before inspecting the saved pointer;
 * ordinary untagged values remain valid for legacy native calls. Checkpoint
 * eligibility is narrower: only typed null or a valid stamped owner pointer.
 */
HRESULT ScriptVariant_SetEntity(ScriptVariant *value, struct entity *entity);
bool ScriptVariant_IsEntityReference(const ScriptVariant *value);
HRESULT ScriptVariant_SetVarlist(ScriptVariant *value, struct s_varlist *varlist);
bool ScriptVariant_IsVarlistReference(const ScriptVariant *value);
/* Tagged values must retain their exact live lifetime. Untagged legacy
 * handles may find a live registered address without gaining a stamp. */
struct s_varlist *ScriptVariant_GetVarlist(const ScriptVariant *value);
bool ScriptVariant_ValidateReference(const ScriptVariant *value);
/* Compatibility entry point also validates every supported reference kind. */
bool ScriptVariant_ValidateEntityReference(const ScriptVariant *value);
bool ScriptVariant_IsCheckpointSafeReference(const ScriptVariant *value);
/*
 * Damon V. Caskey
 * 2026-12-02
 *
 * Replace an initialized variant with owned text without changing it on
 * failure. Length counts text bytes before the appended terminator; those
 * bytes may not contain NUL. NULL text is accepted only for an empty string.
 * Source text may alias the destination's current string. Existing cache
 * references remain valid.
 */
bool ScriptVariant_TrySetString(ScriptVariant *var, const CHAR *text, size_t length);
size_t ScriptString_DecodeLiteral(CHAR *destination, size_t destination_size, const CHAR *source, size_t source_length);
HRESULT ScriptVariant_ParseStringConstant(ScriptVariant *var, const CHAR *str);
HRESULT ScriptVariant_ParseStringLiteral(ScriptVariant *var, const CHAR *source, size_t source_length);
HRESULT ScriptVariant_IntegerValue(ScriptVariant *var, LONG *pVal);
HRESULT ScriptVariant_DecimalValue(ScriptVariant *var, DOUBLE *pVal);
HRESULT ScriptVariant_Integer64Value(ScriptVariant *var, int64_t *pVal);
HRESULT ScriptVariant_Unsigned64Value(ScriptVariant *var, uint64_t *pVal);
/*
 * Damon V. Caskey
 * 2026-12-03
 *
 * Probe and conversion share this nonfatal numeric/string core. The optional
 * initialized output is replaced only on an accepted outcome and may alias
 * input. Passing NULL output performs the same value conversion without any
 * allocation or publication. This preflight cannot reserve the memory/cache
 * resources needed to publish a string later; publication may still return
 * CONVERSION_REJECTED_RESOURCE, leaving the destination unchanged. Valid
 * string-to-string identity with output == input does not allocate or mutate.
 * Info contains a static reason and an original-input byte offset on failure.
 */
ScriptConversionStatus ScriptVariant_TryConvert(const ScriptVariant *input, VARTYPE target,
                                              ScriptVariant *output, ScriptConversionInfo *info);
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noreturn))
#endif
void ScriptVariant_ConversionError(const char *operation, const ScriptVariant *input,
                                   VARTYPE target, const ScriptConversionInfo *info);
/*
 * Damon V. Caskey
 * 2026-12-02
 *
 * Numeric faults stop the engine before an undefined operation can execute.
 * The nonnegative adapter is for API domains such as handles and offsets;
 * ordinary signed-to-unsigned conversion follows C's modulo rule.
 */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noreturn))
#endif
void ScriptVariant_NumericError(const char *operation, const char *reason,
                               const ScriptVariant *left, const ScriptVariant *right);
HRESULT ScriptVariant_NonnegativeUnsigned64Value(ScriptVariant *var, uint64_t *pVal);
HRESULT ScriptVariant_ParseIntegerText(ScriptVariant *var, const char *text, VARTYPE target);
HRESULT ScriptVariant_ParseDecimalText(ScriptVariant *var, const char *text);
BOOL ScriptVariant_IsTrue(ScriptVariant *svar);
HRESULT ScriptVariant_GetStringView(const ScriptVariant *svar, CHAR *conversion_buffer, size_t conversion_buffer_size, ScriptVariantStringView *view);
HRESULT ScriptVariant_ToString(const ScriptVariant *svar, LPSTR buffer, size_t buffer_size, size_t *output_length);

// light version, for compiled call, faster than above, but not safe in some situations
// This function are used by compiled scripts
ScriptVariant *ScriptVariant_Assign(ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_MulAssign(ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_DivAssign(ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_AddAssign(ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_SubAssign(ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_ModAssign(ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Or( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_And( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Bit_Or( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Xor( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Bit_And( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Eq( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Ne( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Lt( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Gt( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Ge( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Le( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Add( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Sub( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Shl( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Shr( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Mul( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Div( ScriptVariant *svar, ScriptVariant *rightChild );
ScriptVariant *ScriptVariant_Mod( ScriptVariant *svar, ScriptVariant *rightChild );

void ScriptVariant_Inc_Op(ScriptVariant *svar );
ScriptVariant *ScriptVariant_Inc_Op2(ScriptVariant *svar );
void ScriptVariant_Dec_Op(ScriptVariant *svar );
ScriptVariant *ScriptVariant_Dec_Op2(ScriptVariant *svar );
void ScriptVariant_Pos( ScriptVariant *svar);
void ScriptVariant_Neg( ScriptVariant *svar);
void ScriptVariant_Boolean_Not(ScriptVariant *svar );
void ScriptVariant_Bitwise_Not(ScriptVariant *svar );

/*
 * Damon V. Caskey
 * 2026-12-05
 * Validate a native binary32 argument without changing its destination.
 * Integers round directly to binary32, never through binary64. The current
 * default VT_DECIMAL is still stored as binary64 during the migration; the
 * tag split will change this legacy branch to a checked binary32 identity.
 * This boundary never clamps. Explicit conversion is the only clamp policy.
 * A NULL output is a side-effect-free probe.
 */
static inline ScriptConversionStatus ScriptVariant_NativeFloatBits(
    const ScriptVariant *value, uint32_t *output)
{
    if(!value)
    {
        return CONVERSION_REJECTED_TYPE;
    }
    switch(value->vt)
    {
    case VT_DECIMAL:
    {
        uint64_t bits;
        memcpy(&bits, &value->dblVal, sizeof(bits));
        if(output)
        {
            ScriptVariant_ProfileCarrier("native float input", value);
        }
        return ScriptReal_DoubleToFloatBits(bits, 0, output);
    }
    case VT_INTEGER:
    case VT_INTEGER64:
    {
        int64_t signed_value = value->vt == VT_INTEGER ? value->lVal : value->llVal;
        int negative = signed_value < 0;
        uint64_t magnitude = negative ? UINT64_C(0) - (uint64_t)signed_value :
            (uint64_t)signed_value;
        return ScriptReal_IntegerToFloat(magnitude, negative, output);
    }
    case VT_UINTEGER64:
        return ScriptReal_IntegerToFloat(value->ullVal, 0, output);
    default:
        return CONVERSION_REJECTED_TYPE;
    }
}

#endif
