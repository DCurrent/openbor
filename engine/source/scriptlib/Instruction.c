/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

#include "Instruction.h"
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>

HRESULT Instruction_InitViaToken(Instruction *pins, OpCode code, Token *pToken )
{
    if(!pins)
    {
        return E_FAIL;
    }

    memset(pins, 0, sizeof(Instruction));
    pins->OpCode = code;
    pins->theToken = malloc(sizeof(Token));

    if(!pins->theToken)
    {
        return E_FAIL;
    }

    memset(pins->theToken, 0, sizeof(Token));
    if(pToken)
    {
        *(pins->theToken) = *pToken;

        /*
        * Materialize string constants while their non-owning
        * source view is guaranteed to remain valid.
        */
        if(code == CONSTSTR)
        {
            return Instruction_ConvertConstant(pins);
        }
    }
    else
    {
        pins->theToken->theType = END_OF_TOKENS;
    }

    return S_OK;
}

void Instruction_InitViaLabel(Instruction *pins, OpCode code, LPCSTR label )
{
    memset(pins, 0, sizeof(Instruction));
    pins->OpCode = code;
    pins->theToken = malloc(sizeof(Token));
    memset(pins->theToken, 0, sizeof(Token));
    pins->theToken->theType = END_OF_TOKENS;
    pins->Label = malloc(sizeof(CHAR) * (MAX_STR_LEN + 1));
    strcpy(pins->Label, label);
}

void Instruction_Init(Instruction *pins)
{
    memset(pins, 0, sizeof(Instruction));
    pins->theToken = malloc(sizeof(Token));
    memset(pins->theToken, 0, sizeof(Token));
    pins->theToken->theType = END_OF_TOKENS;
}

/*
* Damon V. Caskey
* 2026-11-12
*
* Release instruction-owned storage, including an optional native descriptor.
* Operand references and descriptor references borrow storage; only the
* instruction's own result, argument-list container, and source data are freed.
*/
void Instruction_Clear(Instruction *pins)
{
    /*
    * CALL_NATIVE owns its descriptor, but not the argument/result storage
    * referenced by it. Release only the descriptor before ordinary cleanup.
    */
    if(pins->OpCode == CALL_NATIVE)
    {
        free(pins->nativeCall);
        pins->nativeCall = NULL;
    }
    if(pins->theVal)
    {
        ScriptVariant_Clear(pins->theVal);
        free((void *)pins->theVal);
    }
    if(pins->theRefList)
    {
        List_Clear(pins->theRefList);
        free(pins->theRefList);
    }
    if(pins->Label)
    {
        free(pins->Label);
    }
    if(pins->theToken)
    {
        free(pins->theToken);
    }
    memset(pins, 0, sizeof(Instruction));
}

/*
* Damon V. Caskey
* 2026-11-12
*
* Lower a fully compiled native CALL to CALL_NATIVE. Validate immutable call
* structure once, after argument mapping and instruction finalization, then
* publish a descriptor containing direct execution references. Script/import
* targets and incomplete calls retain the ordinary path. Failure to allocate
* this optional optimization also leaves the original CALL intact.
*/
bool Instruction_CompileNativeCall(Instruction *pins)
{
    NativeCall *native_call;
    ScriptVariant **parameters;
    int parameter_count;
    int index;

    /*
    * Native resolution must already have won over local/imported functions.
    * The unused second-operand slot must still be available for ownership.
    */
    if(!pins || pins->OpCode != CALL || !pins->functionRef
        || pins->jumpTargetType || pins->ptheJumpTarget || pins->theRef2
        || !pins->theVal || !pins->theRef || pins->theRef->vt != VT_INTEGER
        || pins->theRef->lVal < 0 || !pins->theRefList)
    {
        return false;
    }

    parameter_count = (int)pins->theRef->lVal;
    parameters = (ScriptVariant **)pins->theRefList->solidlist;
    if(List_GetSize(pins->theRefList) != parameter_count
        || (parameter_count > 0 && !parameters))
    {
        return false;
    }
    for(index = 0; index < parameter_count; ++index)
    {
        if(!parameters[index])
        {
            return false;
        }
    }

    /*
    * Bypass the fatal safealloc wrapper only for this optional descriptor.
    * Ordinary malloc failure preserves an executable generic CALL instead
    * of making the memory-for-speed optimization a new loading requirement.
    */
    native_call = (malloc)(sizeof(*native_call));
    if(!native_call)
    {
        return false;
    }

    native_call->parameters = parameters;
    native_call->result = pins->theVal;
    native_call->function = pins->functionRef;
    native_call->parameter_index = &pins->theRefList->index;
    native_call->parameter_count = parameter_count;
    native_call->profile_native_id = pins->profile_native_id;

    /*
    * Publish the owning opcode last. Instruction_Clear() must never observe
    * CALL_NATIVE with an uninitialized descriptor or borrowed operand value.
    */
    pins->nativeCall = native_call;
    pins->OpCode = CALL_NATIVE;
    return true;
}

void Instruction_NewData(Instruction *pins)
{
    if(pins->theVal)
    {
        return;
    }
    pins->theVal = (ScriptVariant *)malloc(sizeof(ScriptVariant));
    ScriptVariant_Init( pins->theVal);
}

static int Instruction_IsIntegerSuffixChar(char c)
{
    return c == 'u' || c == 'U' ||
           c == 'l' || c == 'L';
}

static int Instruction_IsUSuffix(char c)
{
    return c == 'u' || c == 'U';
}

static int Instruction_IsLSuffix(char c)
{
    return c == 'l' || c == 'L';
}

/*
* Validate suffixes already captured by the lexer.
*
* Accepted:
*   u, l, ul, lu, ll, ull, llu
*
* Case-insensitive.
*/
static int Instruction_ParseIntegerSuffix(const char *suffix, int *unsigned_suffix, int *long_count) {
    const char *cursor = suffix;

    *unsigned_suffix = 0;
    *long_count = 0;

    if (Instruction_IsUSuffix(*cursor)) {
        *unsigned_suffix = 1;
        cursor++;
    }

    while (*long_count < 2 && Instruction_IsLSuffix(*cursor)) {
        (*long_count)++;
        cursor++;
    }

    if (!*unsigned_suffix && Instruction_IsUSuffix(*cursor)) {
        *unsigned_suffix = 1;
        cursor++;
    }

    return *cursor == '\0';
}

/*
* Caskey, Damon V.
* 2026-06-04 - Original author and date unknown (Plombo?).
*
* Reworked 2026-06-04 to safely handle 
* 64-bit integers and to validate suffixes.
*/
static HRESULT Instruction_ParseIntegerConstant(ScriptVariant *pvar, const char *source, int hex_constant) {
    
    char *work = NULL;
    char *suffix = NULL;
    char *endptr = NULL;
    const char *cursor = source;
    size_t len;
    size_t suffix_index;
    uint64_t magnitude;
    int unsigned_suffix = 0;
    int long_count = 0;
    int negate = 0;
    int logical_not = 0;
    int base = hex_constant ? 16 : 10;

    if (!pvar || !source) {
        return E_FAIL;
    }

    if (*cursor == '!' || *cursor == '-') {
        logical_not = (*cursor == '!');
        negate = (*cursor == '-');
        cursor++;
    }

    len = strlen(cursor);
    if (!len) {
        return E_FAIL;
    }

    work = (char *)malloc(len + 1);
    if (!work) {
        return E_FAIL;
    }

    memcpy(work, cursor, len + 1);

    /*
    * Split numeric body from suffix. The lexer 
    * should only give us a valid prefix, but 
    * this still lets conversion validate what 
    * it received.
    */
    suffix_index = len;

    while (suffix_index > 0 && Instruction_IsIntegerSuffixChar(work[suffix_index - 1])) {
        suffix_index--;
    }

    suffix = work + suffix_index;

    if (!Instruction_ParseIntegerSuffix(suffix, &unsigned_suffix, &long_count)) {
        free(work);
        return E_FAIL;
    }

    work[suffix_index] = '\0';

    if(work[0] == '+' || work[0] == '-') { free(work); return E_FAIL; }
    errno = 0;
    magnitude = strtoull(work, &endptr, base);

    if (errno == ERANGE || endptr == work || *endptr != '\0') {
        free(work);
        return E_FAIL;
    }

    free(work);

    /*
    * Logical not always produces legacy integer 0/1.
    */
    if (logical_not) {
        ScriptVariant_ChangeType(pvar, VT_INTEGER);
        pvar->lVal = (LONG)(!magnitude);
        return S_OK;
    }

    /*
     * Damon V. Caskey
     * 2026-12-02
     * Honor an explicit width before applying unary minus. OpenBOR has one
     * unsigned carrier, uint64_t, so every U suffix selects it; L/LL select
     * int64_t. Unsuffixed literals retain their smallest-fitting carrier.
     */
    if(unsigned_suffix) {
        ScriptVariant_ChangeType(pvar, VT_UINTEGER64);
        pvar->ullVal = negate ? UINT64_C(0) - magnitude : magnitude;
        return S_OK;
    }

    if(negate) {
        if(!long_count && magnitude <= ((uint64_t)INT32_MAX + 1)) {
            ScriptVariant_ChangeType(pvar, VT_INTEGER);
            pvar->lVal = magnitude == ((uint64_t)INT32_MAX + 1) ? INT32_MIN : -(LONG)magnitude;
            return S_OK;
        }
        if(magnitude <= ((uint64_t)INT64_MAX + 1)) {
            ScriptVariant_ChangeType(pvar, VT_INTEGER64);
            pvar->llVal = magnitude == ((uint64_t)INT64_MAX + 1) ? INT64_MIN : -(int64_t)magnitude;
            return S_OK;
        }
        return E_FAIL;
    }

    /*
    * Positive signed path.
    */

    if (!long_count && magnitude <= (uint64_t)INT32_MAX) {
        ScriptVariant_ChangeType(pvar, VT_INTEGER);
        pvar->lVal = (LONG)magnitude;
        return S_OK;
    }

    if (magnitude <= (uint64_t)INT64_MAX) {
        ScriptVariant_ChangeType(pvar, VT_INTEGER64);
        pvar->llVal = (int64_t)magnitude;
        return S_OK;
    }

    /*
    * Positive literals above INT64_MAX still fit
    * the unsigned 64-bit carrier. Let them land
    * in VT_UINTEGER64 so script literals behave
    * like values produced by integer math, such
    * as pow(2, 63).
    */

    if(long_count) return E_FAIL;
    ScriptVariant_ChangeType(pvar, VT_UINTEGER64);
    pvar->ullVal = magnitude;
    return S_OK;
}

/*
* Caskey, Damon V.
* 2026-06-04 - Original author and date unknown (Plombo?).
*
* Convert a hexadecimal integer constant 
* to legacy int width. Accepts optional 
* integer suffixes and tolerates leading 
* '-' or '!', but does not apply unary 
* semantics. Values outside 32 bits return 
* 0.
*/
int htoi(const char *src) {

    const char *cursor;
    char *work = NULL;
    char *suffix = NULL;
    char *endptr = NULL;
    size_t len;
    size_t suffix_index;
    uint64_t value;
    int unsigned_suffix = 0;
    int long_count = 0;

    if (!src) {
        return 0;
    }

    cursor = src;

    /*
    * Legacy htoi() expects a hex source. Let it tolerate the same leading
    * unary characters handled by Instruction_ParseIntegerConstant().
    */
    if (*cursor == '-' || *cursor == '!') {
        cursor++;
    }

    if (cursor[0] != '0' || (cursor[1] != 'x' && cursor[1] != 'X')) {
        return 0;
    }

    cursor += 2;

    len = strlen(cursor);

    if (!len) {
        return 0;
    }

    work = (char *)malloc(len + 1);

    if (!work) {
        return 0;
    }

    memcpy(work, cursor, len + 1);

    suffix_index = len;

    while (suffix_index > 0 && Instruction_IsIntegerSuffixChar(work[suffix_index - 1])) {
        suffix_index--;
    }

    suffix = work + suffix_index;

    if (!Instruction_ParseIntegerSuffix(suffix, &unsigned_suffix, &long_count)) {
        free(work);
        return 0;
    }

    work[suffix_index] = '\0';

    if (!work[0]) {
        free(work);
        return 0;
    }

    errno = 0;
    value = strtoull(work, &endptr, 16);

    if (errno == ERANGE || endptr == work || *endptr != '\0') {
        free(work);
        return 0;
    }

    free(work);

    /*
    * htoi() is legacy int-width. Reject values that 
    * do not fit 32 bits. Values from 0x80000000 through 
    * 0xFFFFFFFF preserve the old bitmask-style
    * behavior on normal two's-complement targets.
    */

    if (value > UINT32_MAX) {
        return 0;
    }

    return (int)(uint32_t)value;
}

/*
* Caskey, Damon V.
* 2026-06-04
*
* Check if the source string for an integer 
* constant looks like hex.
*/
static int Instruction_IsHexIntegerSource(const char *source) {
    
    if (!source) {
        return 0;
    }

    if (*source == '-' || *source == '!') {
        source++;
    }

    return source[0] == '0' && (source[1] == 'x' || source[1] == 'X');
}

//'compile' constant to improve speed
HRESULT Instruction_ConvertConstant(Instruction *pins) {
    
    ScriptVariant *pvar;
    CHAR *sc;
    HRESULT result = S_OK;

    if(!pins)
    {
        return E_FAIL;
    }

    if(pins->theVal)
    {
        return S_OK;    //already have the constant as a variant
    }

    if( pins->OpCode == CONSTDBL)
    {
        pvar = (ScriptVariant *)malloc(sizeof(ScriptVariant));

        if(!pvar)
        {
            return E_FAIL;
        }

        ScriptVariant_Init(pvar);
        ScriptVariant_ChangeType(pvar, VT_DECIMAL);
        //Note: There shouldn't be any double constants added via a label,
        //      unless you added something I don't know...
        sc = pins->theToken->theSource;
        if(sc[0] == '!' || sc[0] == '-')
        {
            sc++;
        }
        /* Floating suffixes belong to literal syntax, not creator text.
         * OpenBOR stores f/F/l/L literals in its one binary64 carrier. */
        char decimal_text[MAX_TOKEN_LENGTH];
        size_t decimal_length = strlen(sc);
        if(decimal_length >= sizeof(decimal_text)) {
            ScriptVariant_NumericError("decimal literal", "literal exceeds token capacity", NULL, NULL);
        }
        memcpy(decimal_text, sc, decimal_length + 1);
        if(decimal_length && (decimal_text[decimal_length - 1] == 'f' || decimal_text[decimal_length - 1] == 'F' ||
                              decimal_text[decimal_length - 1] == 'l' || decimal_text[decimal_length - 1] == 'L')) {
            decimal_text[--decimal_length] = '\0';
        }
        if(FAILED(ScriptVariant_ParseDecimalText(pvar, decimal_text)))
        {
            char reason[192];
            snprintf(reason, sizeof(reason), "invalid or out-of-range decimal literal '%.128s'", sc);
            ScriptVariant_NumericError("decimal literal", reason, NULL, NULL);
        }
        if(pins->theToken->theSource[0] == '!')
        {
            ScriptVariant_Boolean_Not(pvar);
        }
        else if(pins->theToken->theSource[0] == '-')
        {
            pvar->dblVal = -pvar->dblVal;
        }

    } else if(pins->OpCode == CONSTINT || pins->OpCode == CHECKARG) {

        pvar = (ScriptVariant *)malloc(sizeof(ScriptVariant));

        if (!pvar) {
            return E_FAIL;
        }

        ScriptVariant_Init(pvar);

        if (pins->theToken->theType != END_OF_TOKENS)  {
            sc = pins->theToken->theSource;

            if (Instruction_ParseIntegerConstant(
                    pvar,
                    sc,
                    pins->theToken->theType == TOKEN_HEXCONSTANT) != S_OK) {

                char reason[192];
                snprintf(reason, sizeof(reason), "invalid or out-of-range integer literal '%.128s'", sc);
                ScriptVariant_NumericError("integer literal", reason, NULL, NULL);
            }
        
        } else {

            /*
            * This now handles decimal, hex, and optional 
            * leading '-' or '!' uniformly.
            */

            if (Instruction_ParseIntegerConstant(
                    pvar,
                    pins->Label,
                    Instruction_IsHexIntegerSource(pins->Label)) != S_OK) {

                char reason[192];
                snprintf(reason, sizeof(reason), "invalid or out-of-range integer literal '%.128s'", pins->Label);
                ScriptVariant_NumericError("integer literal", reason, NULL, NULL);
            }
        }
    
    } else if(pins->OpCode == CONSTSTR) {
        pvar = (ScriptVariant *)malloc(sizeof(ScriptVariant));

        if(!pvar)
        {
            return E_FAIL;
        }

        ScriptVariant_Init(pvar);

        if(pins->theToken->theStringLiteralSource)
        {
            result = ScriptVariant_ParseStringLiteral(
                pvar,
                pins->theToken->theStringLiteralSource,
                pins->theToken->theStringLiteralLength
            );
        }
        else
        {
            result = ScriptVariant_ParseStringConstant(pvar, pins->theToken->theSource);
        }
    
    } else {
        return E_FAIL;
    }

    pins->theVal = pvar;

    return result;
}


/*
* Damon V. Caskey
* 2026-11-12
*
* Describe an instruction for diagnostic pseudo-code output. Keep compiled
* native calls distinguishable from generic calls without dereferencing their
* execution descriptor or requiring compile-time tokens to remain available.
*/
void Instruction_ToString(Instruction *pins, LPSTR strRep)
{
    strRep[0] = 0;

    switch( pins->OpCode )
    {
    case CONSTSTR:
        strcpy( strRep, "CONSTSTR " );
        break;
    case CONSTDBL:
        strcpy( strRep, "CONSTDBL " );
        break;
    case CONSTINT:
        strcpy( strRep, "CONSTINT " );
        break;
    case LOAD:
        strcpy( strRep, "LOAD " );
        break;
    case SAVE:
        strcpy( strRep, "SAVE " );
        break;
    case INC:
        strcpy( strRep, "INC " );
        break;
    case DEC:
        strcpy( strRep, "DEC " );
        break;
    case FIELD:
        strcpy( strRep, "FIELD " );
        break;
    case CALL:
        strcpy( strRep, "CALL " );
        break;
    case CALL_NATIVE:
        strcpy( strRep, "CALL_NATIVE " );
        break;
    case POS:
        strcpy( strRep, "POS " );
        break;
    case NEG:
        strcpy( strRep, "NEG " );
        break;
    case NOT:
        strcpy( strRep, "NOT " );
        break;
    case MUL:
        strcpy( strRep, "MUL " );
        break;
    case MOD:
        strcpy( strRep, "MOD " );
        break;
    case DIV:
        strcpy( strRep, "DIV " );
        break;
    case ERR:
        strcpy( strRep, "ERR " );
        break;
    case ADD:
        strcpy( strRep, "ADD " );
        break;
    case SUB:
        strcpy( strRep, "SUB " );
        break;
    case SHL:
        strcpy( strRep, "SHL " );
        break;
    case SHR:
        strcpy( strRep, "SHR " );
        break;
    case JUMP:
        strcpy( strRep, "JUMP " );
        break;
    case PJUMP:
        strcpy( strRep, "PJUMP " );
        break;
    case GE:
        strcpy( strRep, "GE " );
        break;
    case LE:
        strcpy( strRep, "LE " );
        break;
    case LT:
        strcpy( strRep, "LT " );
        break;
    case GT:
        strcpy( strRep, "GT " );
        break;
    case EQ:
        strcpy( strRep, "EQ " );
        break;
    case NE:
        strcpy( strRep, "NE " );
        break;
    case OR:
        strcpy( strRep, "OR " );
        break;
    case AND:
        strcpy( strRep, "AND " );
        break;
    case BIT_OR:
        strcpy( strRep, "BIT_OR " );
        break;
    case XOR:
        strcpy( strRep, "XOR " );
        break;
    case BIT_AND:
        strcpy( strRep, "BIT_AND " );
        break;
    case NOOP:
        strcpy( strRep, "NOOP " );
        break;
    case PUSH:
        strcpy( strRep, "PUSH " );
        break;
    case POP:
        strcpy( strRep, "POP " );
        break;
    case Branch_FALSE:
        strcpy( strRep, "Branch_FALSE " );
        break;
    case Branch_TRUE:
        strcpy( strRep, "Branch_TRUE " );
        break;
    case Branch_EQUAL:
        strcpy( strRep, "Branch_EQUAL " );
        break;
    case DATA:
        strcpy( strRep, "DATA " );
        break;
    case PARAM:
        strcpy( strRep, "PARAM " );
        break;
    case IMMEDIATE:
        strcpy( strRep, "IMMEDIATE " );
        break;
    case DEFERRED:
        strcpy( strRep, "DEFERRED " );
        break;
    case RET:
        strcpy( strRep, "RET " );
        break;
    case CHECKARG:
        strcpy( strRep, "CHECKARG " );
        break;
    case CLEAN:
        strcpy( strRep, "CLEAN " );
        break;
    case JUMPR:
        strcpy( strRep, "JUMPR " );
        break;
    case FUNCDECL:
        strcpy( strRep, "FUNCDECL " );
        break;
    default:
        strcpy( strRep, "[unknown] " );
        break;
    }

    //If the label isn't NULL, then copy that into the buffer as well
    if (pins->Label && pins->Label[0])
    {
        strcat( strRep, pins->Label);
    }
    if (pins->theToken && pins->theToken->theType != END_OF_TOKENS)
    {
        if(pins->OpCode == CONSTSTR)
        {
            strcat( strRep, "\"");
        }
        strcat( strRep, pins->theToken->theSource );
        if(pins->OpCode == CONSTSTR)
        {
            strcat( strRep, "\"");
        }
    }

}
