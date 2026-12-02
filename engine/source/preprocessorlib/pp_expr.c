/*
 * OpenBOR - https://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

/**
 * This is a parser and evaluator for the infix expressions that are used in
 * the #if and #elif preprocessor directives.
 *
 * About 50% written in March 2012, with the other 50% done in January 2013 and
 * some finishing touches done in February 2013.
 *
 * @author Plombo
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdbool.h>
#include <assert.h>
#include <stdint.h>
#include <limits.h>
#include "pp_parser.h"
#include "pp_expr.h"

#undef printf
#define tokendisplay(tok) ((tok).theType == PP_TOKEN_EOF ? "E" : (tok).theSource)
#define FIXTREE_DEBUG 0
#define LEXTREE_DEBUG 0

/**
 * @return the type of a token - binary operator, unary operator, multipurpose
 *         operator (+ and - can be binary or unary), or operand (leaf).
 */
int tokentype(PP_TOKEN_TYPE id)
{
    switch(id)
    {
        // BITWISE_AND and MUL would be MULTI in full C, but we don't need pointer operations for preprocessing
    case PP_TOKEN_LEFT_OP:
    case PP_TOKEN_RIGHT_OP:
    case PP_TOKEN_LT:
    case PP_TOKEN_GT:
    case PP_TOKEN_LE_OP:
    case PP_TOKEN_GE_OP:
    case PP_TOKEN_EQ_OP:
    case PP_TOKEN_NE_OP:
    case PP_TOKEN_AND_OP:
    case PP_TOKEN_OR_OP:
    case PP_TOKEN_BITWISE_AND:
    case PP_TOKEN_BITWISE_OR:
    case PP_TOKEN_XOR:
    case PP_TOKEN_MUL:
    case PP_TOKEN_DIV:
    case PP_TOKEN_MOD:
        return BINARY;
    case PP_TOKEN_BOOLEAN_NOT:
    case PP_TOKEN_BITWISE_NOT:
    case PP_TOKEN_LPAREN:
    case PP_TOKEN_RPAREN:
    case PP_TOKEN_EOF:
        return UNARY;
    case PP_TOKEN_ADD:
    case PP_TOKEN_SUB:
        return MULTI;
    case PP_TOKEN_DEFINED: // see pp_expr_parse for how defined works as a "leaf"
    case PP_TOKEN_INTCONSTANT:
    case PP_TOKEN_HEXCONSTANT:
    case PP_TOKEN_IDENTIFIER:
    case PP_TOKEN_INCLUDE:
    case PP_TOKEN_IMPORT:
    case PP_TOKEN_DEFINE:
    case PP_TOKEN_UNDEF:
    case PP_TOKEN_PRAGMA:
    case PP_TOKEN_ELIF:
    case PP_TOKEN_IFDEF:
    case PP_TOKEN_IFNDEF:
    case PP_TOKEN_ENDIF:
    case PP_TOKEN_WARNING:
    case PP_TOKEN_ERROR_TEXT:
        return LEAF;
    default:
        return -1;
    }
}

/**
 * @return the precedence from 1 (lowest) to 10 (highest) of a binary operator,
 *         or 0 if the operation is not binary
 */
int precedence(PP_TOKEN_TYPE op)
{
    switch(op)
    {
    case PP_TOKEN_MUL:
    case PP_TOKEN_DIV:
    case PP_TOKEN_MOD:
        return 10;
    case PP_TOKEN_ADD:
    case PP_TOKEN_SUB:
        return 9;
    case PP_TOKEN_LEFT_OP:
    case PP_TOKEN_RIGHT_OP:
        return 8;
    case PP_TOKEN_LT:
    case PP_TOKEN_GT:
    case PP_TOKEN_LE_OP:
    case PP_TOKEN_GE_OP:
        return 7;
    case PP_TOKEN_EQ_OP:
    case PP_TOKEN_NE_OP:
        return 6;
    case PP_TOKEN_BITWISE_AND:
        return 5;
    case PP_TOKEN_XOR:
        return 4;
    case PP_TOKEN_BITWISE_OR:
        return 3;
    case PP_TOKEN_AND_OP:
        return 2;
    case PP_TOKEN_OR_OP:
        return 1;
    default:
        return 0;
    }
}

/**
 * Initializes the fields of a tree.
 * @param self the tree
 * @param info the node
 * @param left the left subtree
 * @param right the right subtree
 */
void pp_expr_init(pp_expr *self, nodedata *info, pp_expr *left, pp_expr *right)
{
    self->info = info;
    self->left = left;
    self->right = right;
}

/**
 * Recursively frees a pp_expr node and its children.
 */
void pp_expr_destroy(pp_expr *node)
{
    if(node->info)
    {
        free(node->info);
    }
    if(node->left)
    {
        pp_expr_destroy(node->left);
    }
    if(node->right)
    {
        pp_expr_destroy(node->right);
    }
    free(node);
}

/**
 * Rearranges a parsed tree so that the operations will be done in order of
 * precedence.
 */
void pp_expr_fix_precedence(pp_expr *self)
{
#if FIXTREE_DEBUG
    static int iteration = 0;
    ++iteration;

    printf("Iteration %i\n", iteration);
    tree_display2(self);
    printf("\n");
#endif

    if(self->info->type == LEAF)
    {
        assert(!self->left && !self->right);
    }
    else if(self->info->type == UNARY)
    {
        assert(self->left && !self->right);
        pp_expr_fix_precedence(self->left);
    }
    else
    {
        assert(self->info->type == BINARY);
        assert(self->left && self->right);
        pp_expr_fix_precedence(self->right);
        if(self->right->info->type == BINARY &&
                precedence(self->info->theToken.theType) >= precedence(self->right->info->theToken.theType))
        {
            pp_expr *ll = self->left->left;
            pp_expr *r = self->right;
#if FIXTREE_DEBUG
            printf("Swap %s with %s (iteration %i)\n", tokendisplay(self->info->theToken), tokendisplay(self->right->info->theToken), iteration);
#endif
            self->left->left = malloc(sizeof(pp_expr));
            pp_expr_init(self->left->left, self->left->info, ll ? ll : NULL, self->left->right);
            pp_expr_init(self->left, self->info, self->left->left, self->right->left);
            pp_expr_init(self, self->right->info, self->left, self->right->right);
            free(r);
        }
        pp_expr_fix_precedence(self->left);
    }

#if FIXTREE_DEBUG
    printf("return from %i\n", iteration);
    --iteration;
#endif
}

/**
 * Constructs an abstract syntax tree from the rest of the remaining line of
 * the parser.  The returned pointer should be freed with pp_expr_destroy()
 * when it's no longer needed.
 *
 * @param parser the parser to get the token stream from
 * @param paren true if parsing a parenthetical expression, false otherwise
 * @return the tree constructed from the input, or NULL on error
 */
pp_expr *pp_expr_parse(pp_parser *parser, bool paren)
{
    pp_expr *root = malloc(sizeof(pp_expr));
    pp_expr *current = root;
    pp_expr *previous = NULL;
    pp_expr *leftleaf = NULL;
    nodedata *currentdata = NULL;
    pp_token *token;

    memset(root, 0, sizeof(pp_expr));

    do
    {
        int type;
        token = pp_parser_emit_token(parser);
        type = tokentype(token->theType);

        // determine whether a MULTI operator is being used as unary or binary
        if(type == MULTI)
        {
            if(!leftleaf)
            {
                type = UNARY;
            }
            else
            {
                pp_expr *bottomnode = leftleaf;

                while(bottomnode && bottomnode->left)
                {
                    bottomnode = bottomnode->left;
                }
                type = (bottomnode->info->type == LEAF) ? BINARY : UNARY;
            }
        }

        currentdata = malloc(sizeof(nodedata));
        memcpy(&currentdata->theToken, token, sizeof(pp_token));
        currentdata->type = type;

        if(token->theType == PP_TOKEN_EOF || token->theType == PP_TOKEN_RPAREN)
        {
            if (token->theType == PP_TOKEN_RPAREN && (!paren || !leftleaf))
            {
                if(paren)
                {
                    pp_error(parser, "no expression between '(' and ')'");
                }
                else
                {
                    pp_error(parser, "')' without matching '('");
                }
                goto error;
            }
            else if (token->theType == PP_TOKEN_EOF && (paren || !leftleaf))
            {
                if(paren)
                {
                    pp_error(parser, "expected ')' before end of conditional expression");
                }
                else
                {
                    pp_error(parser, "#if with no expression");
                }
                goto error;
            }

            pp_expr_init(current, currentdata, leftleaf, NULL);
            if(previous)
            {
                previous->right = current;
            }
            currentdata = NULL;
            break;
        }
        else if(token->theType == PP_TOKEN_WHITESPACE ||
                token->theType == PP_TOKEN_NEWLINE) // skip over whitespace
        {
            free(currentdata);
            currentdata = NULL;
        }
        else if(type == LEAF || type == UNARY)
        {
            pp_expr *treedata;
            pp_expr *bottomnode = leftleaf;
            pp_expr *subtree = NULL;

            // find the bottom of the left tree (there can be any number of unary operators stacked there)
            if(leftleaf)
                while(bottomnode->left)
                {
                    bottomnode = bottomnode->left;
                }

            if(leftleaf && bottomnode->info->type != UNARY)
            {
                pp_error(parser, "expected an operator, got '%s'", token->theSource);
                goto error;
            }

            if(token->theType == PP_TOKEN_LPAREN)
            {
                subtree = pp_expr_parse(parser, true);
                if(subtree == NULL)
                {
                    goto error;
                }
            }
            else if(token->theType == PP_TOKEN_DEFINED)
            {
                int lparen = 0;
                pp_parser_lex_token(parser, true);
                if(parser->token.theType == PP_TOKEN_LPAREN)
                {
                    lparen = 1;
                    pp_parser_lex_token(parser, true);
                }
                if(parser->token.theType != PP_TOKEN_IDENTIFIER)
                {
                    pp_error(parser, "bad 'defined' syntax");
                    goto error;
                }
                currentdata->theToken.theType = PP_TOKEN_INTCONSTANT;
                strcpy(currentdata->theToken.theSource,
                       pp_parser_is_defined(parser, parser->token.theSource) ? "1" : "0");
                if(lparen)
                {
                    pp_parser_lex_token(parser, true);
                    if(parser->token.theType != PP_TOKEN_RPAREN)
                    {
                        pp_error(parser, "bad 'defined' syntax");
                        goto error;
                    }
                }
            }

            treedata = malloc(sizeof(pp_expr));
            pp_expr_init(treedata, currentdata, subtree, NULL);
            currentdata = NULL;

            // insert at the bottom of the left tree
            if(leftleaf)
            {
                bottomnode->left = treedata;
            }
            else
            {
                leftleaf = treedata;
            }
        }
        else if(type == BINARY)
        {
            if(!leftleaf)
            {
                pp_error(parser, "expected an operand, got '%s'", token->theSource);
                goto error;
            }

            pp_expr_init(current, currentdata, leftleaf, NULL);
            leftleaf = NULL;
            currentdata = NULL;

            if(previous)
            {
                previous->right = current;
            }

            previous = current;
            current = malloc(sizeof(pp_expr));

#if LEXTREE_DEBUG
            printf("%s %s\n", previous->left->info->theToken.theSource, token->theSource);
#endif
        }
        else
        {
            pp_error(parser, "'%s' is not a valid token in an #if/#elif condition\n",
                     token->theSource);
            goto error;
        }
    }
    while(1);

    return root;

error:
    if(root->info)
    {
        pp_expr_destroy(root);
    }
    if(leftleaf)
    {
        pp_expr_destroy(leftleaf);
    }
    if(current != root)
    {
        free(current);
    }
    if(currentdata)
    {
        free(currentdata);
    }
    return NULL;
}

/*
 * Damon V. Caskey
 * 2026-12-02
 *
 * C preprocessing evaluates signed and unsigned integer types as intmax_t and
 * uintmax_t. Fix both representations at 64 bits for every supported engine
 * target. Keep this evaluator independent of ScriptVariant so PP_TEST hosts
 * do not acquire the VM or its allocation/lifecycle dependencies.
 *
 * Unsigned bits also store negative signed values through C's defined modulo
 * conversion. Decode them arithmetically rather than relying on an out-of-
 * range unsigned-to-signed cast. Usual conversions apply to binary arithmetic
 * and comparisons, while shifts retain the left operand's type.
 */
typedef struct
{
    uint64_t bits;
    bool is_unsigned;
} pp_expr_value;

#if !PP_TEST
extern void borShutdown(int status, const char *message, ...);
#endif

static void pp_expr_numeric_error(pp_parser *parser, const pp_expr *node,
                                  const char *reason)
{
    const pp_token *token = node && node->info ? &node->info->theToken : NULL;
    const char *operation = token ? token->theSource : "expression";
    const char *filename = parser && parser->filename ? parser->filename : "conditional expression";
    int row = token ? token->theTextPosition.row : 0;
    int column = token ? token->theTextPosition.col : 0;

    fprintf(stderr, "Script preprocessor numeric error in '%.128s' (%s:%d:%d): %s.\n",
            operation, filename, row, column, reason);
#if !PP_TEST
    borShutdown(1, "Script preprocessor numeric error in '%.128s' (%s:%d:%d): %s.\n",
                operation, filename, row, column, reason);
#endif
    /* Engine shutdown callbacks may reenter the fatal path and return. */
    abort();
}

static pp_expr_value pp_expr_signed_value(int64_t value)
{
    pp_expr_value result;
    result.bits = (uint64_t)value;
    result.is_unsigned = false;
    return result;
}

static int64_t pp_expr_signed_bits(uint64_t bits)
{
    return bits <= (uint64_t)INT64_MAX ? (int64_t)bits
         : -INT64_C(1) - (int64_t)(UINT64_MAX - bits);
}

static int pp_expr_digit(char character)
{
    if(character >= '0' && character <= '9') return character - '0';
    if(character >= 'a' && character <= 'f') return character - 'a' + 10;
    if(character >= 'A' && character <= 'F') return character - 'A' + 10;
    return -1;
}

static pp_expr_value pp_expr_integer_literal(pp_parser *parser, const pp_expr *node)
{
    const pp_token *token = &node->info->theToken;
    const char *cursor = token->theSource;
    pp_expr_value result = {0, false};
    unsigned base = *cursor == '0' ? 8 : 10;
    unsigned digits = 0, long_suffix = 0;
    int digit;
    bool unsigned_suffix = false;

    if(token->theType == PP_TOKEN_HEXCONSTANT)
    {
        if(cursor[0] != '0' || (cursor[1] != 'x' && cursor[1] != 'X'))
            pp_expr_numeric_error(parser, node, "invalid hexadecimal integer literal");
        cursor += 2;
        base = 16;
    }
    while((digit = pp_expr_digit(*cursor)) >= 0)
    {
        if((unsigned)digit >= base)
            pp_expr_numeric_error(parser, node, "digit is invalid for the integer literal base");
        if(result.bits > (UINT64_MAX - (unsigned)digit) / base)
            pp_expr_numeric_error(parser, node, "integer literal exceeds the unsigned 64-bit range");
        result.bits = result.bits * base + (unsigned)digit;
        ++cursor;
        ++digits;
    }
    if(*cursor == 'u' || *cursor == 'U') { unsigned_suffix = true; ++cursor; }
    while(long_suffix < 2 && (*cursor == 'l' || *cursor == 'L')) { ++long_suffix; ++cursor; }
    if(!unsigned_suffix && (*cursor == 'u' || *cursor == 'U')) { unsigned_suffix = true; ++cursor; }
    if(!digits || *cursor)
        pp_expr_numeric_error(parser, node, "invalid integer literal or suffix");

    /* Decimal constants without U have only signed candidates in C. Octal
     * and hexadecimal constants may select uintmax_t when intmax_t is full.
     * L and LL do not change the preprocessor's fixed 64-bit representation. */
    if(!unsigned_suffix && base == 10 && result.bits > (uint64_t)INT64_MAX)
        pp_expr_numeric_error(parser, node, "decimal integer literal exceeds the signed 64-bit range; use U for unsigned");
    result.is_unsigned = unsigned_suffix || result.bits > (uint64_t)INT64_MAX;
    return result;
}

/* Validate literal syntax and representation even inside an unevaluated
 * logical operand. Only the subsequent evaluation pass performs arithmetic. */
static void pp_expr_validate_literals(pp_parser *parser, const pp_expr *node)
{
    if(!node || !node->info)
        pp_expr_numeric_error(parser, node, "invalid conditional expression tree");
    if(node->info->type == LEAF &&
       (node->info->theToken.theType == PP_TOKEN_INTCONSTANT ||
        node->info->theToken.theType == PP_TOKEN_HEXCONSTANT))
        (void)pp_expr_integer_literal(parser, node);
    if(node->left) pp_expr_validate_literals(parser, node->left);
    if(node->right) pp_expr_validate_literals(parser, node->right);
}

static pp_expr_value pp_expr_eval_value(pp_parser *parser, pp_expr *self)
{
    pp_expr_value left, right, result;
    PP_TOKEN_TYPE operation = self->info->theToken.theType;
    int64_t signed_left, signed_right;
    int comparison;

    switch(self->info->type)
    {
    case LEAF:
        if(operation == PP_TOKEN_INTCONSTANT || operation == PP_TOKEN_HEXCONSTANT)
            return pp_expr_integer_literal(parser, self);
        /* Every other accepted leaf is an undefined identifier, including
         * directive keywords used as identifiers, and therefore equals zero. */
        return pp_expr_signed_value(0);
    case UNARY:
        left = pp_expr_eval_value(parser, self->left);
        switch(operation)
        {
        case PP_TOKEN_EOF:
        case PP_TOKEN_LPAREN:
        case PP_TOKEN_RPAREN:
        case PP_TOKEN_ADD:
            return left;
        case PP_TOKEN_SUB:
            if(!left.is_unsigned && left.bits == (UINT64_C(1) << 63))
                pp_expr_numeric_error(parser, self, "signed unary negation overflows");
            left.bits = UINT64_C(0) - left.bits;
            return left;
        case PP_TOKEN_BOOLEAN_NOT:
            return pp_expr_signed_value(left.bits == 0);
        case PP_TOKEN_BITWISE_NOT:
            left.bits = ~left.bits;
            return left;
        default:
            pp_expr_numeric_error(parser, self, "invalid unary operator");
        }
        break;
    case BINARY:
        left = pp_expr_eval_value(parser, self->left);
        /* C's logical operators suppress every arithmetic operation in the
         * unused subtree. Evaluating both children first would lose that rule. */
        if(operation == PP_TOKEN_AND_OP && !left.bits) return pp_expr_signed_value(0);
        if(operation == PP_TOKEN_OR_OP && left.bits) return pp_expr_signed_value(1);
        right = pp_expr_eval_value(parser, self->right);
        if(operation == PP_TOKEN_AND_OP || operation == PP_TOKEN_OR_OP)
            return pp_expr_signed_value(right.bits != 0);

        if(operation == PP_TOKEN_LEFT_OP || operation == PP_TOKEN_RIGHT_OP)
        {
            if(!right.is_unsigned && pp_expr_signed_bits(right.bits) < 0)
                pp_expr_numeric_error(parser, self, "negative shift count");
            if(right.bits >= 64)
                pp_expr_numeric_error(parser, self, "shift count must be less than 64");
            if(operation == PP_TOKEN_LEFT_OP)
            {
                if(!left.is_unsigned && left.bits > ((uint64_t)INT64_MAX >> right.bits))
                    pp_expr_numeric_error(parser, self, "signed left shift is negative or overflows");
                left.bits <<= right.bits;
            }
            else if(!left.is_unsigned && pp_expr_signed_bits(left.bits) < 0)
            {
                /* Negative signed right shift is implementation-defined in
                 * C. Choose arithmetic shift explicitly, without a host cast. */
                left.bits = ~(~left.bits >> right.bits);
            }
            else left.bits >>= right.bits;
            return left;
        }

        result.is_unsigned = left.is_unsigned || right.is_unsigned;
        result.bits = 0;
        signed_left = pp_expr_signed_bits(left.bits);
        signed_right = pp_expr_signed_bits(right.bits);
        comparison = result.is_unsigned ? (left.bits > right.bits) - (left.bits < right.bits)
                                        : (signed_left > signed_right) - (signed_left < signed_right);
        switch(operation)
        {
        case PP_TOKEN_EQ_OP: return pp_expr_signed_value(comparison == 0);
        case PP_TOKEN_NE_OP: return pp_expr_signed_value(comparison != 0);
        case PP_TOKEN_LT: return pp_expr_signed_value(comparison < 0);
        case PP_TOKEN_GT: return pp_expr_signed_value(comparison > 0);
        case PP_TOKEN_LE_OP: return pp_expr_signed_value(comparison <= 0);
        case PP_TOKEN_GE_OP: return pp_expr_signed_value(comparison >= 0);
        case PP_TOKEN_BITWISE_AND: result.bits = left.bits & right.bits; return result;
        case PP_TOKEN_XOR: result.bits = left.bits ^ right.bits; return result;
        case PP_TOKEN_BITWISE_OR: result.bits = left.bits | right.bits; return result;
        case PP_TOKEN_DIV:
        case PP_TOKEN_MOD:
            if(!right.bits) pp_expr_numeric_error(parser, self, "division or remainder by zero");
            if(!result.is_unsigned && signed_left == INT64_MIN && signed_right == -1)
                pp_expr_numeric_error(parser, self, "signed division quotient overflows");
            if(result.is_unsigned)
                result.bits = operation == PP_TOKEN_DIV ? left.bits / right.bits : left.bits % right.bits;
            else
                result = pp_expr_signed_value(operation == PP_TOKEN_DIV ? signed_left / signed_right
                                                                       : signed_left % signed_right);
            return result;
        case PP_TOKEN_ADD:
            if(result.is_unsigned) { result.bits = left.bits + right.bits; return result; }
            if((signed_right > 0 && signed_left > INT64_MAX - signed_right) ||
               (signed_right < 0 && signed_left < INT64_MIN - signed_right))
                pp_expr_numeric_error(parser, self, "signed addition overflows");
            return pp_expr_signed_value(signed_left + signed_right);
        case PP_TOKEN_SUB:
            if(result.is_unsigned) { result.bits = left.bits - right.bits; return result; }
            if((signed_right < 0 && signed_left > INT64_MAX + signed_right) ||
               (signed_right > 0 && signed_left < INT64_MIN + signed_right))
                pp_expr_numeric_error(parser, self, "signed subtraction overflows");
            return pp_expr_signed_value(signed_left - signed_right);
        case PP_TOKEN_MUL:
            if(result.is_unsigned) { result.bits = left.bits * right.bits; return result; }
            if((signed_left > 0 &&
                ((signed_right > 0 && signed_left > INT64_MAX / signed_right) ||
                 (signed_right < 0 && signed_right < INT64_MIN / signed_left))) ||
               (signed_left < 0 &&
                ((signed_right > 0 && signed_left < INT64_MIN / signed_right) ||
                 (signed_right < 0 && signed_left < INT64_MAX / signed_right))))
                pp_expr_numeric_error(parser, self, "signed multiplication overflows");
            return pp_expr_signed_value(signed_left * signed_right);
        default:
            pp_expr_numeric_error(parser, self, "invalid binary operator");
        }
        break;
    case MULTI:
    default:
        pp_expr_numeric_error(parser, self, "invalid conditional expression node");
    }
    pp_expr_numeric_error(parser, self, "conditional expression produced no value");
    return pp_expr_signed_value(0);
}

/* The legacy calculator examples require an int-valued API. Directives use
 * the full-width evaluator below. Reject out-of-range narrowing explicitly;
 * C would otherwise leave the signed conversion implementation-defined. */
int pp_expr_eval(pp_expr *self)
{
    pp_expr_value result;
    int64_t signed_result;
    pp_expr_validate_literals(NULL, self);
    result = pp_expr_eval_value(NULL, self);
    signed_result = pp_expr_signed_bits(result.bits);
    if((result.is_unsigned && result.bits > (uint64_t)INT_MAX) ||
       (!result.is_unsigned && (signed_result < INT_MIN || signed_result > INT_MAX)))
        pp_expr_numeric_error(NULL, self, "legacy int evaluator result is outside the destination range");
    return result.is_unsigned ? (int)result.bits : (int)signed_result;
}

/**
 * Parses an #if/#elif boolean expression from the parser and evaluates it.
 * @param lexer a lexer where the next token is the start of the expression
 * @return 1 if result is nonzero, 0 if result is zero, -1 on error
 */
int pp_expr_eval_expression(pp_parser *parser)
{
    int result;
    pp_expr *expression = pp_expr_parse(parser, false);
    if(expression == NULL)
    {
        return -1;
    }
    pp_expr_fix_precedence(expression);
    pp_expr_validate_literals(parser, expression);
    result = pp_expr_eval_value(parser, expression).bits != 0;
    pp_expr_destroy(expression);
    return result;
}

