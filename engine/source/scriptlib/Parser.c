/*
 * OpenBOR - http://www.chronocrash.com
 * -----------------------------------------------------------------------
 * All rights reserved, see LICENSE in OpenBOR root for details.
 *
 * Copyright (c)  OpenBOR Team
 */

#include "Parser.h"
#include <limits.h>

Parser *pcurParser = NULL;

void Parser_Init(Parser *pparser)
{
    memset(pparser, 0, sizeof(Parser));
    Stack_Init(&(pparser->LabelStack));
    ParserSet_Buildup(&(pparser->theParserSet));
    pparser->LabelCount = 0;
    pparser->theFieldToken.theType = END_OF_TOKENS;
    pparser->theNextToken.theType = END_OF_TOKENS;
}

void Parser_Clear(Parser *pparser)
{
    Label label;
    Lexer_Clear(&(pparser->theLexer));
    ParserSet_Clear(&(pparser->theParserSet));
    while(!Stack_IsEmpty(&(pparser->LabelStack)))
    {
        label = (Label)Stack_Top(&(pparser->LabelStack));
        free(label);
        Stack_Pop(&(pparser->LabelStack));
    }
    List_Clear(&(pparser->LabelStack));
}

/******************************************************************************
*  ParseText -- This method begins the recursive-descent process for each global
*  variable and function definition.
*  Parameters: pcontext -- Preprocessor context for the script to be parsed.
*              pIList -- pointer to a TList<CInstruction> which takes the
*                        stream of CInstructions representing the parsed text
*              scriptText -- LPCSTR which contains ths script to be parsed.
*              startingLineNumber -- Line on which this script starts.  The
*                        lexer needs this information to maintain accurate
*                        line counts.
*  Returns:
******************************************************************************/
void Parser_ParseText(Parser *pparser, pp_context *pcontext, List *pIList, LPSTR scriptText,
                      ULONG startingLineNumber, LPCSTR path )
{
    //Create a new CLexer for this script text.
    TEXTPOS thePosition;
    thePosition.row = startingLineNumber;
    thePosition.col = 1;
    pcurParser = pparser;
    if(path)
    {
        strncpy(pparser->currentPath, path, 255);
    }
    else
    {
        pparser->currentPath[0] = 0;
    }
    pparser->errorFound = FALSE;
    Lexer_Init(&(pparser->theLexer), pcontext, path, scriptText, thePosition );

    //Setup the instruction list so we can add instructions.
    pparser->pIList = pIList;

    //Make sure we're pointing at the end of that list
    List_GotoLast(pparser->pIList);

    // Failed first tokens must not reuse the previous parse's lookahead.
    if(FAILED(Lexer_GetNextToken(&(pparser->theLexer), &(pparser->theNextToken))))
    {
        pparser->errorFound = TRUE;
        return;
    }

    if(!pparser->isImport && testpackfile("data/scripts/openbor.h", packfile) >= 0)
    {
        pp_parser_include(&pparser->theLexer.preprocessor, "data/scripts/openbor.h");
    }

    //Parse the script text until you reach the end of the file, or until
    //an error occurs.
    while(!pparser->errorFound && pparser->theNextToken.theType != TOKEN_EOF)
    {
        Parser_External_decl(pparser );
    }
}



/******************************************************************************
*  ParseExpression -- This method begins the recursive-descent process for each
*  global variable and function definition.
*  Parameters: pIList -- pointer to a TList<CInstruction> which takes the
*                        stream of CInstructions representing the parsed text
*              scriptText -- LPCSTR which contains ths script to be parsed.
*              startingLineNumber -- Line on which this script starts.  The
*                        lexer needs this information to maintain accurate
*                        line counts.
*  Returns:
******************************************************************************/
void Parser_ParseExpression(Parser *pparser, List *pIList, LPSTR scriptText,
                            ULONG startingLineNumber, LPCSTR path )
{
    TEXTPOS thePosition;

    //Append a semi-colon to the end of the expression, in order to use the
    //same grammar as regular script text.
    LPSTR expressionText = (CHAR *)malloc(sizeof(CHAR) * strlen(scriptText) + 2);
    strcpy( (CHAR *)expressionText, scriptText );
    strcat( (CHAR *)expressionText, ";" );

    //Create a new CLexer for this script text.
    thePosition.row = startingLineNumber;
    thePosition.col = 1;
    if(path)
    {
        strncpy(pparser->currentPath, path, 255);
    }
    else
    {
        pparser->currentPath[0] = 0;
    }
    pparser->errorFound = FALSE;
    Lexer_Init(&(pparser->theLexer), pparser->theLexer.preprocessor.ctx, path, expressionText, thePosition );

    //Setup the instruction list so we can add instructions.
    pparser->pIList = pIList;

    //Make sure we're pointing at the end of that list
    List_GotoLast(pparser->pIList);

    if(FAILED(Lexer_GetNextToken(&(pparser->theLexer), &(pparser->theNextToken))))
    {
        pparser->errorFound = TRUE;
        free(expressionText);
        return;
    }

    //Parse the expression
    Parser_Expr(pparser);

    //release text buffer
    free(expressionText);
}

/******************************************************************************
*  AddInstruction -- This method creates a new CInstruction and adds it to the
*  instruction list.  It serves to simplify the parser code slightly, and to
*  allow for easier extension of the CInstruction class for debugging.
*  Parameters: pCode -- OpCode of the new instruction
*              pToken -- CToken associated with the new instruction
*              label -- entry point label in the instruction list
******************************************************************************/

void Parser_AddInstructionViaToken(Parser *pparser, OpCode pCode, Token *pToken, Label label )
{
    HRESULT result;
    Instruction *pInstruction = NULL;
    pInstruction = (Instruction *)malloc(sizeof(Instruction));
    result = Instruction_InitViaToken(pInstruction, pCode, pToken);
    List_InsertAfter(pparser->pIList, pInstruction, label);

    if(FAILED(result))
    {
        if(pCode == CONSTSTR)
        {
            pp_error(
                &(pparser->theLexer.preprocessor),
                "String literal exceeds the maximum length of %u characters",
                MAX_SCRIPT_STRING_LENGTH
            );
        }
        else
        {
            pp_error(
                &(pparser->theLexer.preprocessor),
                "Unable to create script instruction"
            );
        }

        pparser->errorFound = TRUE;
    }
}

/******************************************************************************
*  AddInstruction -- This method creates a new CInstruction and adds it to the
*  instruction list.  It serves to simplify the parser code slightly, and to
*  allow for easier extension of the CInstruction class for debugging.
*  Parameters: pCode -- OpCode of the new instruction
*              instrLabel -- Label associated with this instruction
*              listLabel -- entry point label in the instruction list
******************************************************************************/
void Parser_AddInstructionViaLabel(Parser *pparser, OpCode pCode, Label instrLabel, Label listLabel )
{
    Instruction *pInstruction = NULL;
    pInstruction = (Instruction *)malloc(sizeof(Instruction));
    Instruction_InitViaLabel(pInstruction, pCode, instrLabel);
    List_InsertAfter(pparser->pIList, pInstruction, listLabel);
}

/******************************************************************************
*  Check -- This method compares the type of the current token with a specified
*  token type.
*  Parameters: theType -- MY_TOKEN_TYPE specifying the type to compare
*  Returns: true if the current token type matches theType
*           false otherwise.
******************************************************************************/
BOOL Parser_Check(Parser *pparser, MY_TOKEN_TYPE theType )
{
    //compare the token types
    return (pparser->theNextToken.theType == theType);
}

/*****************************************************************************
*  Match -- This method consumes the current token and retrieves the next one.
*  Parameters:
*  Returns:
******************************************************************************/
void Parser_Match( Parser *pparser )
{
    if (FAILED(Lexer_GetNextToken(&(pparser->theLexer), &(pparser->theNextToken))))
    {
        Parser_Error(pparser, error);
    }
}

/******************************************************************************
*   CreateLabel -- This method creates a label, unique within this parser, to
*   Serve as a target for jumps and calls.
*   Parameters: none
*   Returns: A unique Label
******************************************************************************/
Label Parser_CreateLabel( Parser *pparser )
{
    //Allocate a buffer for the new Label.  A long can take 10 characters at
    //most, so allocate that plus two extra for the "" and the null
    //terminator
    Label theLabel = (CHAR *)malloc(12);
    memset(theLabel, 0, 12);

    //Increment the label count.
    pparser->LabelCount++;

    sprintf(theLabel, "L%ld", (long)pparser->LabelCount);

    return theLabel;
}

/******************************************************************************
*  Productions -- These methods recursively parse the token stream into an
*  Abstract Syntax Tree.
******************************************************************************/

void Parser_Start(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), external_decl, pparser->theNextToken.theType))
    {
        Parser_External_decl(pparser);
        Parser_Start(pparser );
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), start, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, start );
    }
}

/******************************************************************************
*  Declaration evaluation -- These methods translate declarations into
*  appropriate instructions.
******************************************************************************/
void Parser_External_decl(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), decl_spec, pparser->theNextToken.theType ))
    {
        Parser_Decl_spec(pparser );
        Parser_External_decl2(pparser, FALSE); // go for the declaration
    }

    else
    {
        Parser_Error(pparser, external_decl );
    }
}

// this function is used by Parser_External_decl, because there can be multiple identifiers share only one type token
// variable only means the function only accept variables, not function declaration, e.g.
// int a, b=1, c;
void Parser_External_decl2(Parser *pparser, BOOL variableonly )
{
    Token token = pparser->theNextToken;
    //ignore the type of this declaration
    if(!Parser_Check(pparser, TOKEN_IDENTIFIER ))
    {
        printf("Identifier expected before '%s'.\n", token.theSource);
        Parser_Error(pparser, external_decl );
    }
    Parser_Match(pparser);

    //type a =
    if (ParserSet_First(&(pparser->theParserSet), initializer, pparser->theNextToken.theType ))
    {
        //switch to immediate mode and allocate a variable.
        Parser_AddInstructionViaToken(pparser, IMMEDIATE, (Token *)NULL, NULL );
        Parser_AddInstructionViaToken(pparser, DATA, &token, NULL );

        //Get the initializer; type a = expression
        Parser_Initializer(pparser );
        //type a = expresson;
        if(Parser_Check(pparser, TOKEN_SEMICOLON ))
        {
            Parser_Match(pparser);

            //Save the initializer
            Parser_AddInstructionViaToken(pparser, SAVE, &token, NULL );

            //Switch back to deferred mode
            Parser_AddInstructionViaToken(pparser, DEFERRED, (Token *)NULL, NULL );
        }
        //there's a comma instead of semicolon, so there should be another identifier
        else if(Parser_Check(pparser, TOKEN_COMMA ))
        {
            Parser_Match(pparser);
            //Save the initializer
            Parser_AddInstructionViaToken(pparser, SAVE, &token, NULL );
            Parser_External_decl2(pparser, TRUE);
        }
        else
        {
            Parser_Match(pparser);
            printf("Semicolon or comma expected before '%s'\n", pparser->theNextToken.theSource);
            Parser_Error(pparser, external_decl );
        }
    }
    // semicolon, end expression.
    else if ( Parser_Check(pparser, TOKEN_SEMICOLON ))
    {
        Parser_Match(pparser);
        //switch to immediate mode and allocate a variable.
        Parser_AddInstructionViaToken(pparser, IMMEDIATE, (Token *)NULL, NULL );
        Parser_AddInstructionViaToken(pparser, DATA, &token, NULL );

        //Switch back to deferred mode
        Parser_AddInstructionViaToken(pparser, DEFERRED, (Token *)NULL, NULL );
    }
    // still comma? there should be another identifier so allocate the variable and go for the next
    else if ( Parser_Check(pparser, TOKEN_COMMA ))
    {
        Parser_Match(pparser);
        Parser_AddInstructionViaToken(pparser, DATA, &token, NULL );
        Parser_External_decl2(pparser, TRUE);
    }
    // not a comma, semicolon, or initializer, so must be a function declaration
    else if (variableonly == FALSE && ParserSet_First(&(pparser->theParserSet), funcDecl, pparser->theNextToken.theType ))
    {
        Parser_AddInstructionViaToken(pparser, FUNCDECL, &token, (Label)token.theSource );
        Parser_AddInstructionViaToken(pparser, PUSH, (Token *)NULL, NULL );
        Parser_FuncDecl(pparser );
        Parser_Comp_stmt_Label(pparser, pparser->theRetLabel );
        Parser_AddInstructionViaToken(pparser, POP, (Token *)NULL, NULL );
        Parser_AddInstructionViaToken(pparser, RET, (Token *)NULL, NULL );
    }
    else
    {
        Parser_Error(pparser, external_decl );
    }
}

void Parser_Decl_spec(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_CONST ))
    {
        Parser_Match(pparser);
    }

    if (Parser_Check(pparser, TOKEN_SIGNED ))
    {
        Parser_Match(pparser);
    }
    else if (Parser_Check(pparser, TOKEN_UNSIGNED ))
    {
        Parser_Match(pparser);
    }
// It's OK though not all delow are valid types for C language
    if (Parser_Check(pparser, TOKEN_VOID ))
    {
        Parser_Match(pparser);
    }
    else if (Parser_Check(pparser, TOKEN_CHAR ))
    {
        Parser_Match(pparser);
    }
    else if (Parser_Check(pparser, TOKEN_SHORT ))
    {
        Parser_Match(pparser);
    }
    else if (Parser_Check(pparser, TOKEN_INT ))
    {
        Parser_Match(pparser);
    }
    else if (Parser_Check(pparser, TOKEN_LONG ))
    {
        Parser_Match(pparser);
    }
    else if (Parser_Check(pparser, TOKEN_FLOAT ))
    {
        Parser_Match(pparser);
    }
    else if (Parser_Check(pparser, TOKEN_DOUBLE ))
    {
        Parser_Match(pparser);
    }
    else
    {
        Parser_Error(pparser, decl_spec );
    }
}

// internal decleraton for variables.
void Parser_Decl(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), decl_spec, pparser->theNextToken.theType ))
    {
        //ignore the type of this declaration
        Parser_Decl_spec(pparser );
        Parser_Decl2(pparser);
    }
    else
    {
        Parser_Error(pparser, decl );
    }
}

// this function is used by Parser_Decl for multiple declaration separated by commas
void Parser_Decl2(Parser *pparser )
{
    Token token = pparser->theNextToken;
    if(Parser_Check(pparser, TOKEN_IDENTIFIER ) == FALSE)
    {
        printf("Identifier expected before '%s'.\n", token.theSource);
        Parser_Error(pparser, decl );
    }
    Parser_Match(pparser);

    // =
    if (ParserSet_First(&(pparser->theParserSet), initializer, pparser->theNextToken.theType ))
    {
        Parser_AddInstructionViaToken(pparser, DATA, &token, NULL );

        //Get the initializer;
        Parser_Initializer(pparser );
        if(Parser_Check(pparser, TOKEN_SEMICOLON ))
        {
            Parser_Match(pparser);
            //Save the initializer
            Parser_AddInstructionViaToken(pparser, SAVE, &token, NULL );
        }
        else if(Parser_Check(pparser, TOKEN_COMMA ))
        {
            Parser_Match(pparser);
            Parser_AddInstructionViaToken(pparser, SAVE, &token, NULL );
            Parser_Decl2(pparser);
        }
        else
        {
            Parser_Match(pparser);
            printf("Semicolon or comma expected before '%s'\n", pparser->theNextToken.theSource);
            Parser_Error(pparser, decl );
        }
    }
    // ,
    else if ( Parser_Check(pparser, TOKEN_COMMA ))
    {
        Parser_Match(pparser);
        Parser_AddInstructionViaToken(pparser, DATA, &token, NULL );
        Parser_Decl2(pparser);
    }
    // ;
    else if ( Parser_Check(pparser, TOKEN_SEMICOLON ))
    {
        Parser_Match(pparser);
        Parser_AddInstructionViaToken(pparser, DATA, &token, NULL );
    }
    else
    {
        Parser_Error(pparser, decl );
    }
}

void Parser_FuncDecl(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_LPAREN ))
    {
        Parser_Match(pparser);
        Parser_FuncDecl1(pparser);
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), funcDecl, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, funcDecl );
    }
}

void Parser_FuncDecl1(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), param_list, pparser->theNextToken.theType ))
    {
        Parser_Param_list(pparser );
        Parser_Check(pparser, TOKEN_RPAREN );
        Parser_Match(pparser);
    }
    else if (Parser_Check(pparser, TOKEN_RPAREN ))
    {
        Parser_AddInstructionViaLabel(pparser, CHECKARG, "0", NULL );
        Parser_Match(pparser);
    }
    else
    {
        Parser_Error(pparser, funcDecl1 );
    }
}

void Parser_Initializer(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_ASSIGN ))
    {
        Parser_Match(pparser);
        Parser_Assignment_expr(pparser );
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), initializer, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, initializer );
    }
}

void Parser_Parm_decl(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), decl_spec, pparser->theNextToken.theType ))
    {
        Parser_Decl_spec( pparser);

        if ( Parser_Check(pparser, TOKEN_IDENTIFIER ))
        {
            Parser_AddInstructionViaToken(pparser, PARAM, &(pparser->theNextToken), NULL );
            Parser_Match(pparser);
        }
        else
        {
            Parser_AddInstructionViaToken(pparser, PARAM, (Token *)NULL, NULL );
        }
    }
    else
    {
        Parser_Error(pparser, parm_decl );
    }
}

void Parser_Param_list(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), parm_decl, pparser->theNextToken.theType ))
    {
        Parser_Parm_decl(pparser );
        pparser->paramCount = 1; // start count params
        Parser_Param_list2(pparser );
    }
    else
    {
        Parser_Error(pparser, param_list );
    }
}

void Parser_Param_list2(Parser *pparser)
{
    int i;
    CHAR buffer[sizeof(int) * CHAR_BIT + 2U];
    Instruction *pinstruction;

    while(Parser_Check(pparser, TOKEN_COMMA)) {
        Parser_Match(pparser);
        Parser_Parm_decl(pparser);

        /*
         * Protect the count representation itself.
         * This is not a creator-facing parameter limit.
         */
        if(pparser->paramCount == INT_MAX) {
            Parser_Error(pparser, param_list2);
            return;
        }

        pparser->paramCount++;
    }

    if(!ParserSet_Follow(
        &(pparser->theParserSet),
        param_list2,
        pparser->theNextToken.theType)) {
        Parser_Error(pparser, param_list2);
        return;
    }

    /*
     * Walk back to the first PARAM instruction.
     */
    for(i = 1; i < pparser->paramCount; i++) {
        List_GotoPrevious(pparser->pIList);
    }

    snprintf(buffer, sizeof(buffer), "%d", pparser->paramCount);

    pinstruction = malloc(sizeof(*pinstruction));

    if(!pinstruction) {
        Parser_Error(pparser, param_list2);
        return;
    }

    Instruction_InitViaLabel(
        pinstruction,
        CHECKARG,
        buffer);

    List_InsertBefore(
        pparser->pIList,
        pinstruction,
        NULL);

    /*
     * Restore the insertion position.
     */
    for(i = 0; i < pparser->paramCount; i++) {
        List_GotoNext(pparser->pIList);
    }
}

/******************************************************************************
*  Statement evaluation -- These methods translate statements into
*  appropriate instructions.
******************************************************************************/
void Parser_Stmt_list(Parser *pparser )
{
    // Use iteration instead of recursion here to guard against stack overflows.
    while (1)
    {
        if (ParserSet_First(&(pparser->theParserSet), stmt, pparser->theNextToken.theType))
        {
            Parser_Stmt(pparser);
        }
        else if (ParserSet_First(&(pparser->theParserSet), decl, pparser->theNextToken.theType))
        {
            Parser_Decl(pparser);
        }
        else
        {
            break;
        }
    }

    if (ParserSet_Follow(&(pparser->theParserSet), stmt_list, pparser->theNextToken.theType)) {}
    else
    {
        Parser_Error(pparser, stmt_list);
    }
}

void Parser_Stmt( Parser *pparser)
{
    if (ParserSet_First(&(pparser->theParserSet), expr_stmt, pparser->theNextToken.theType ))
    {
        Parser_Expr_stmt(pparser );
    }
    else if (ParserSet_First(&(pparser->theParserSet), comp_stmt, pparser->theNextToken.theType ))
    {
        Parser_Comp_stmt(pparser );
    }
    else if (ParserSet_First(&(pparser->theParserSet), select_stmt, pparser->theNextToken.theType ))
    {
        Parser_Select_stmt(pparser );
    }
    else if (ParserSet_First(&(pparser->theParserSet), iter_stmt, pparser->theNextToken.theType ))
    {
        Parser_Iter_stmt(pparser );
    }
    else if (ParserSet_First(&(pparser->theParserSet), jump_stmt, pparser->theNextToken.theType ))
    {
        Parser_Jump_stmt(pparser );
    }
    else
    {
        Parser_Error(pparser, stmt );
    }
}

void Parser_Expr_stmt(Parser *pparser )
{
    Instruction *pInstruction;
    if (ParserSet_First(&(pparser->theParserSet), expr, pparser->theNextToken.theType ))
    {
        Parser_Expr(pparser );
        if((pInstruction = (Instruction *)List_Retrieve(pparser->pIList))->OpCode == LOAD)
        {
            Instruction_Clear(pInstruction);
            free(pInstruction);
            List_Remove(pparser->pIList);
        }
        else
        {
            Parser_AddInstructionViaToken(pparser, CLEAN, (Token *)NULL, NULL );
        }
        Parser_Check(pparser, TOKEN_SEMICOLON );
        Parser_Match(pparser);
    }
    else
    {
        Parser_Error(pparser, expr_stmt );
    }
}

void Parser_Comp_stmt_Label(Parser *pparser, Label theLabel )
{
    Label label;
    if (Parser_Check(pparser, TOKEN_LCURLY ))
    {
        Parser_Match(pparser);
        Parser_AddInstructionViaToken(pparser, PUSH, (Token *)NULL, NULL );
        label = Parser_CreateLabel(pparser);
        strcpy((CHAR *)theLabel, label);
        Parser_Stmt_list(pparser);
        Parser_AddInstructionViaToken(pparser, NOOP, (Token *)NULL, label );
        free(label);//dont forget to free the label
        Parser_AddInstructionViaToken(pparser, POP, (Token *)NULL, NULL );
        Parser_Check(pparser, TOKEN_RCURLY );
        Parser_Match(pparser);
    }
    else
    {
        Parser_Error(pparser, comp_stmt );
    }
}

void Parser_Comp_stmt(Parser *pparser )
{
    Label jumpLabel;
    if (Parser_Check(pparser, TOKEN_LCURLY ))
    {
        Parser_Match(pparser);
        Parser_AddInstructionViaToken(pparser, PUSH, (Token *)NULL, NULL );
        jumpLabel = Parser_CreateLabel(pparser);
        Parser_Stmt_list(pparser);
        Parser_AddInstructionViaToken(pparser, NOOP, (Token *)NULL, jumpLabel );
        free(jumpLabel);
        Parser_AddInstructionViaToken(pparser, POP, (Token *)NULL, NULL );
        Parser_Check(pparser, TOKEN_RCURLY );
        Parser_Match(pparser);
    }
    else
    {
        Parser_Error(pparser, comp_stmt );
    }
}

void Parser_Select_stmt(Parser *pparser )
{
    Label falseLabel, endLabel, defaultLabel;

    if (Parser_Check(pparser, TOKEN_IF ))
    {
        //Create some labels for jump targets
        falseLabel = Parser_CreateLabel(pparser);
        endLabel = Parser_CreateLabel(pparser);
        Parser_Match(pparser);
        Parser_Check(pparser, TOKEN_LPAREN );
        Parser_Match(pparser);
        Parser_Expr(pparser );
        Parser_Check(pparser, TOKEN_RPAREN );
        Parser_AddInstructionViaLabel(pparser, Branch_FALSE, falseLabel, NULL );
        Parser_Match(pparser);
        Parser_Stmt(pparser );
        Parser_AddInstructionViaLabel(pparser, JUMP, endLabel, NULL );
        Parser_AddInstructionViaToken(pparser, NOOP, (Token *)NULL, falseLabel );
        Parser_Opt_else(pparser );
        Parser_AddInstructionViaToken(pparser, NOOP, (Token *)NULL, endLabel );
        //dont forget to free the labels
        free(falseLabel);
        free(endLabel);
    }
    else if (Parser_Check(pparser, TOKEN_SWITCH ))
    {
        List *pMainList, bodyInsts, cases;
        int size, i; //for FOREACH

        Parser_Match(pparser );
        Parser_Check(pparser, TOKEN_LPAREN );
        Parser_Match(pparser );
        Parser_Expr(pparser );
        Parser_Check(pparser, TOKEN_RPAREN );
        Parser_Match(pparser );
        Parser_Check(pparser, TOKEN_LCURLY );
        Parser_Match(pparser );

        endLabel = Parser_CreateLabel(pparser );
        Stack_Push(&(pparser->LabelStack), NULL );
        Stack_Push(&(pparser->LabelStack), endLabel );
        defaultLabel = endLabel;

        //The jump instructions need to be right after the expression is evaluated,
        //but we don't know the jump targets until after parsing the switch body. So
        //we use a temporary instruction list when parsing the switch body.
        pMainList = pparser->pIList;
        List_Init(&bodyInsts);
        pparser->pIList = &bodyInsts;

        //Parse body of switch, and consume the closing brace
        List_Init(&cases);
        Parser_Switch_body(pparser, &cases );
        Parser_Check(pparser, TOKEN_RCURLY );
        Parser_Match(pparser );

        //Restore the main instruction list
        pparser->pIList = pMainList;

        //Add a conditional branch for each case label in the switch body
        FOREACH(cases,
                Token *pToken = List_Retrieve(&cases);
                if(pToken)
    {
        int opcode = pToken->theType == TOKEN_STRING_LITERAL ? CONSTSTR : CONSTINT;
        Parser_AddInstructionViaToken(pparser, opcode, pToken, NULL );
            Parser_AddInstructionViaLabel(pparser, Branch_EQUAL, List_GetName(&cases), NULL );
            if(pToken->theType == TOKEN_STRING_LITERAL)
            {
                free((void *)pToken->theStringLiteralSource);
            }
            free(pToken);
        }
        else
        {
            if(defaultLabel != endLabel)
            {
                printf("Multiple default labels in one switch.");
                Parser_Error(pparser, select_stmt );
            }
            defaultLabel = List_GetName(&cases);
        }
               );

        //Add a jump to the "default" label if there is one, or to the end of
        //the switch statement if there isn't.  We use PJUMP to pop the value
        //of the switch expression from the stack before jumping.
        Parser_AddInstructionViaLabel(pparser, PJUMP, defaultLabel, NULL );
        List_Clear(&cases);

        //Now add the instructions from the switch body.
        Parser_AddInstructionViaToken(pparser, PUSH, (Token *)NULL, NULL );
        FOREACH(bodyInsts,
                void *pInstruction = List_Retrieve(&bodyInsts);
                List_InsertAfter(pparser->pIList, pInstruction, List_GetName(&bodyInsts));
               );
        List_Clear(&bodyInsts);

        //End the switch body's scope and add the end label.
        Parser_AddInstructionViaToken(pparser, POP, (Token *)NULL, endLabel );
        Stack_Pop(&(pparser->LabelStack));
        Stack_Pop(&(pparser->LabelStack));
        free(endLabel);
    }
    else
    {
        Parser_Error(pparser, select_stmt );
    }
}

void Parser_Opt_else(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_ELSE ))
    {
        Parser_Match(pparser);
        Parser_Stmt(pparser );
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), opt_else, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, opt_else );
    }
}

void Parser_Switch_body(Parser *pparser, List *pCases )
{
    //Using a loop here instead of recursion goes against the idea of a
    //recursive descent parser, but it keeps us from having 200 stack frames.
    while(1)
    {
        if (ParserSet_First(&(pparser->theParserSet), case_label, pparser->theNextToken.theType ))
        {
            Parser_Case_label(pparser, pCases );
        }
        else if (ParserSet_First(&(pparser->theParserSet), stmt_list, pparser->theNextToken.theType))
        {
            Parser_Stmt_list(pparser);
        }
        else if (ParserSet_Follow(&(pparser->theParserSet), switch_body, pparser->theNextToken.theType ))
        {
            break;
        }
        else
        {
            Parser_Error(pparser, switch_body );
            break;
        }
    }
}

void Parser_Case_label(Parser *pparser, List *pCases )
{
    Label label;
    Token *token;
    if (Parser_Check(pparser, TOKEN_CASE ))
    {
        label = Parser_CreateLabel(pparser );
        Parser_Match(pparser);
        if(!Parser_Check(pparser, TOKEN_INTCONSTANT ) &&
                !Parser_Check(pparser, TOKEN_STRING_LITERAL ))
        {
            Parser_Error(pparser, case_label );
        }
        token = malloc(sizeof(Token));
        memcpy(token, &pparser->theNextToken, sizeof(Token));

        if(token->theType == TOKEN_STRING_LITERAL && token->theStringLiteralSource)
        {
            CHAR *literal_source = malloc(token->theStringLiteralLength + 1);

            memcpy(
                literal_source,
                token->theStringLiteralSource,
                token->theStringLiteralLength
            );
            literal_source[token->theStringLiteralLength] = '\0';
            token->theStringLiteralSource = literal_source;
        }

        List_InsertAfter(pCases, token, label);
        Parser_Match(pparser);
        Parser_Check(pparser, TOKEN_COLON );
        Parser_Match(pparser);
        Parser_AddInstructionViaToken(pparser, NOOP, (Token *)NULL, label );
        free(label);
    }
    else if (Parser_Check(pparser, TOKEN_DEFAULT ))
    {
        label = Parser_CreateLabel(pparser );
        Parser_Match(pparser);
        Parser_Check(pparser, TOKEN_COLON );
        Parser_Match(pparser);
        List_InsertAfter(pCases, NULL, label);
        Parser_AddInstructionViaToken(pparser, NOOP, (Token *)NULL, label );
        free(label);
    }
    else
    {
        Parser_Error(pparser, case_label );
    }
}

void Parser_Iter_stmt(Parser *pparser )
{
    Label endLabel, startLabel, continueLabel;
    List *pDefInst = NULL;
    Instruction *pInstruction;
    int i, size;
    //Create some labels for jump targets
    endLabel = Parser_CreateLabel(pparser);
    startLabel = Parser_CreateLabel(pparser);
    continueLabel = Parser_CreateLabel(pparser);


    if (Parser_Check(pparser, TOKEN_WHILE ))
    {
        Parser_Match(pparser);
        Parser_AddInstructionViaToken(pparser, NOOP, (Token *)NULL, continueLabel );
        Parser_Check(pparser, TOKEN_LPAREN );
        Parser_Match(pparser);
        Parser_Expr(pparser );
        Parser_Check(pparser, TOKEN_RPAREN );
        Parser_AddInstructionViaLabel(pparser, Branch_FALSE, endLabel, NULL );
        Stack_Push(&(pparser->LabelStack), continueLabel ); //*****
        Stack_Push(&(pparser->LabelStack), endLabel ); //*****
        Parser_Match(pparser);
        Parser_Stmt(pparser );
        Stack_Pop(&(pparser->LabelStack)); //*****
        Stack_Pop(&(pparser->LabelStack)); //*****
        Parser_AddInstructionViaLabel(pparser, JUMP, continueLabel, NULL );
        Parser_AddInstructionViaToken(pparser, NOOP, (Token *)NULL, endLabel );
    }
    else if (Parser_Check(pparser, TOKEN_DO ))
    {
        Parser_Match(pparser);
        Parser_AddInstructionViaToken(pparser, NOOP, (Token *)NULL, startLabel );
        Stack_Push(&(pparser->LabelStack), continueLabel ); //*****
        Stack_Push(&(pparser->LabelStack), endLabel ); //*****
        Parser_Stmt(pparser );
        Parser_AddInstructionViaToken(pparser, NOOP, (Token *)NULL, continueLabel );
        Parser_Check(pparser, TOKEN_WHILE );
        Parser_Match(pparser);
        Parser_Check(pparser, TOKEN_LPAREN );
        Parser_Match(pparser);
        Parser_Expr(pparser );
        Parser_Check(pparser, TOKEN_RPAREN );
        Parser_AddInstructionViaLabel(pparser, Branch_TRUE, startLabel, NULL );
        Parser_AddInstructionViaToken(pparser, NOOP, (Token *)NULL, endLabel );
        Stack_Pop(&(pparser->LabelStack)); //*****
        Stack_Pop(&(pparser->LabelStack)); //*****
        Parser_Match(pparser);
        Parser_Check(pparser, TOKEN_SEMICOLON );
        Parser_Match(pparser);
    }
    else if (Parser_Check(pparser, TOKEN_FOR ))
    {
        Parser_Match(pparser);
        Parser_Check(pparser, TOKEN_LPAREN );
        Parser_Match(pparser);

        //Add any initializer code
        Parser_Opt_expr_stmt(pparser );

        //Set the flag for the conditional to jump back to.
        Parser_AddInstructionViaToken(pparser, NOOP, (Token *)NULL, startLabel );
        Stack_Push(&(pparser->LabelStack), continueLabel); //*****
        Stack_Push(&(pparser->LabelStack), endLabel ); //*****

        //Build the conditional statement
        if (ParserSet_First(&(pparser->theParserSet), expr, pparser->theNextToken.theType ))
        {
            Parser_Expr(pparser);
            Parser_AddInstructionViaLabel(pparser, Branch_FALSE, endLabel, NULL );
            Parser_Check(pparser, TOKEN_SEMICOLON );
            Parser_Match(pparser);
        }
        else if (ParserSet_Follow(&(pparser->theParserSet), opt_expr_stmt, pparser->theNextToken.theType )) {}
        else
        {
            Parser_Error(pparser, opt_expr_stmt );
        }

        //We need to defer adding the instructions related to the last parameter
        //of the for loop, so catch them.
        pDefInst = Parser_Defer_expr_stmt(pparser );
        Parser_Check(pparser, TOKEN_RPAREN );
        Parser_Match(pparser);
        Parser_Stmt(pparser );

        // for continue statement
        Parser_AddInstructionViaToken(pparser, NOOP, (Token *)NULL, continueLabel );
        //Add in the deferred instructions, if there were any.
        if (pDefInst)
        {
            pInstruction = NULL;

            PFOREACH( pDefInst,
                      pInstruction = (Instruction *)List_Retrieve(pDefInst);
                      /*
                      //We have to assume here that the expression didn't need labels.
                      AddInstruction( pInstruction->m_OpCode, pInstruction->m_pToken, NULL );
                      */
                      List_InsertAfter(pparser->pIList, pInstruction, NULL);
                    );

            List_Clear(pDefInst);
            free(pDefInst);
        }

        //Add the jump statement
        Parser_AddInstructionViaLabel(pparser, JUMP, startLabel, NULL );

        //Add the end label.
        Parser_AddInstructionViaToken(pparser, NOOP, (Token *)NULL, endLabel );
        Stack_Pop(&(pparser->LabelStack));//**********
        Stack_Pop(&(pparser->LabelStack));//**********
    }
    else
    {
        Parser_Error(pparser, iter_stmt );
    }
    free(startLabel);
    free(endLabel);
    free(continueLabel);
}

void Parser_Opt_expr_stmt(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), expr_stmt, pparser->theNextToken.theType ))
    {
        Parser_Expr_stmt(pparser );
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), opt_expr_stmt, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, opt_expr_stmt );
    }
}

List *Parser_Defer_expr_stmt(Parser *pparser )
{
    List *pMainList, *pTemp; //save main list
    //if (ParserSet_First(&(pparser->theParserSet), expr_stmt, pparser->theNextToken.theType )){
    if (ParserSet_First(&(pparser->theParserSet), expr, pparser->theNextToken.theType ))
    {
        //We have to swap out instruction lists
        pMainList = pparser->pIList;
        //create a new Instruction List
        pparser->pIList = (List *)malloc(sizeof(List));
        List_Init(pparser->pIList);

        //Expr_stmt( );
        Parser_Expr(pparser);

        //Swap the instruction lists back and return the deferred list
        pTemp = pparser->pIList;
        pparser->pIList = pMainList;

        return pTemp;
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), defer_expr_stmt, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, defer_expr_stmt );
    }

    return NULL;
}

void Parser_Jump_stmt(Parser *pparser )
{
    Label breakTarget = NULL;
    if (Parser_Check(pparser, TOKEN_BREAK ))
    {
        Parser_Match(pparser);
        Parser_Check(pparser, TOKEN_SEMICOLON );
        Parser_Match(pparser);

        breakTarget = Stack_Top(&(pparser->LabelStack));
        Parser_AddInstructionViaLabel(pparser, JUMP, breakTarget, NULL );
    }
    else if (Parser_Check(pparser, TOKEN_CONTINUE))
    {
        Parser_Match(pparser);
        Parser_Check(pparser, TOKEN_SEMICOLON );
        Parser_Match(pparser);

        //Violate the rules of a stack (treat it as a list) so we can ignore switches
        while(1)
        {
            List_GotoNext(&(pparser->LabelStack));
            breakTarget = List_Retrieve(&(pparser->LabelStack));
            List_GotoNext(&(pparser->LabelStack));
            if(breakTarget)
            {
                break;
            }
            if(List_GetIndex(&(pparser->LabelStack)) == List_GetSize(&(pparser->LabelStack)) - 1)
            {
                Parser_Error(pparser, jump_stmt );
                break;
            }
        }
        Parser_AddInstructionViaLabel(pparser, JUMP, breakTarget, NULL );
        //Restore the list to its original state as a stack
        List_Reset(&(pparser->LabelStack));
    }
    else if (Parser_Check(pparser, TOKEN_RETURN ))
    {
        Parser_Match(pparser);
        Parser_Opt_expr(pparser );
        Parser_Check(pparser, TOKEN_SEMICOLON );
        Parser_Match(pparser);

        Parser_AddInstructionViaLabel(pparser, JUMPR, pparser->theRetLabel, NULL );
    }
    else
    {
        Parser_Error(pparser, jump_stmt );
    }
}

/******************************************************************************
*  Expression Evaluation -- These methods translate expressions into
*  appropriate instructions.
******************************************************************************/
void Parser_Opt_expr(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), expr, pparser->theNextToken.theType ))
    {
        Parser_Expr(pparser );
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), opt_expr, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, opt_expr );
    }
}

void Parser_Expr(Parser *pparser)
{
    if (ParserSet_First(&(pparser->theParserSet), assignment_expr, pparser->theNextToken.theType ))
    {
        Parser_Assignment_expr(pparser );
    }
    else
    {
        Parser_Error(pparser, expr );
    }
}

OpCode Parser_Assignment_op(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_ASSIGN ))
    {
        Parser_Match(pparser);
        return NOOP;
    }
    else if (Parser_Check(pparser, TOKEN_MUL_ASSIGN ))
    {
        Parser_Match(pparser);
        return MUL;
    }
    else if (Parser_Check(pparser, TOKEN_DIV_ASSIGN ))
    {
        Parser_Match(pparser);
        return DIV;
    }
    else if (Parser_Check(pparser, TOKEN_ADD_ASSIGN ))
    {
        Parser_Match(pparser);
        return ADD;
    }
    else if (Parser_Check(pparser, TOKEN_SUB_ASSIGN ))
    {
        Parser_Match(pparser);
        return SUB;
    }
    else if (Parser_Check(pparser, TOKEN_MOD_ASSIGN ))
    {
        Parser_Match(pparser);
        return MOD;
    }
    else if (Parser_Check(pparser, TOKEN_LEFT_ASSIGN ))
    {
        Parser_Match(pparser);
        return SHL;
    }
    else if (Parser_Check(pparser, TOKEN_RIGHT_ASSIGN ))
    {
        Parser_Match(pparser);
        return SHR;
    }
    else if (Parser_Check(pparser, TOKEN_AND_ASSIGN ))
    {
        Parser_Match(pparser);
        return BIT_AND;
    }
    else if (Parser_Check(pparser, TOKEN_XOR_ASSIGN ))
    {
        Parser_Match(pparser);
        return XOR;
    }
    else if (Parser_Check(pparser, TOKEN_OR_ASSIGN ))
    {
        Parser_Match(pparser);
        return BIT_OR;
    }
    else
    {
        Parser_Error(pparser, assignment_op );
    }

    return ERR;
}

void Parser_Assignment_expr(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), cond_expr, pparser->theNextToken.theType )) //= /= += Operator, or a comma and the like (the reputation of a variable)
    {
        Parser_Cond_expr(pparser );
        Parser_Assignment_expr2(pparser );
    }
    else
    {
        Parser_Error(pparser, assignment_expr );
    }
}

void Parser_Assignment_expr2(Parser *pparser )
{
    Instruction *pInstruction;
    Token token;
    OpCode code;
    if (ParserSet_First(&(pparser->theParserSet), assignment_op, pparser->theNextToken.theType ))
    {
        pInstruction = (Instruction *)List_Retrieve(pparser->pIList);
        token = pparser->theFieldToken;
        pparser->theFieldToken.theType = END_OF_TOKENS;

        code = Parser_Assignment_op(pparser );
        if (code == NOOP)
        {
            List_Remove(pparser->pIList);
        }
        Parser_Cond_expr(pparser );
        if (code != NOOP)
        {
            Parser_AddInstructionViaToken(pparser, code, (Token *)NULL, NULL );
        }
        else Parser_Assignment_expr2(pparser );

        if (token.theType != END_OF_TOKENS)
        {
            Parser_AddInstructionViaToken(pparser, LOAD, &token, NULL );
            Parser_AddInstructionViaToken(pparser, FIELD, (Token *)NULL, NULL );
        }

        Parser_AddInstructionViaToken(pparser, SAVE, pInstruction->theToken, NULL );
        Parser_AddInstructionViaToken(pparser, LOAD, pInstruction->theToken, NULL );
        if (code == NOOP)
        {
            Instruction_Clear(pInstruction);
            free(pInstruction);
        }
        Parser_Assignment_expr2(pparser );
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), assignment_expr2, pparser->theNextToken.theType ))
    {
        pparser->theFieldToken.theType = END_OF_TOKENS;
    }
    else
    {
        Parser_Error(pparser, assignment_expr2 );
    }
}

void Parser_Const_expr(Parser *pparser)
{
    if (ParserSet_First(&(pparser->theParserSet), cond_expr, pparser->theNextToken.theType ))
    {
        Parser_Cond_expr(pparser );
    }
    else
    {
        Parser_Error(pparser, const_expr );
    }
}

void Parser_Cond_expr(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), log_or_expr, pparser->theNextToken.theType ))
    {
        Parser_Log_or_expr(pparser );
        Parser_Cond_expr2(pparser );
    }
    else
    {
        Parser_Error(pparser, cond_expr );
    }
}

void Parser_Cond_expr2(Parser *pparser )
{
    Label falseLabel, endLabel, varName;
    Token var;
    TEXTPOS pos = {0, 0};
    if (Parser_Check(pparser, TOKEN_CONDITIONAL ))
    {
        falseLabel = Parser_CreateLabel(pparser);
        endLabel = Parser_CreateLabel(pparser);
        varName = Parser_CreateLabel(pparser);
        Token_Init(&var, TOKEN_IDENTIFIER, varName, pos, 0);
        Parser_AddInstructionViaToken(pparser, DATA, &var, NULL );

        Parser_Match(pparser);
        Parser_AddInstructionViaLabel(pparser, Branch_FALSE, falseLabel, NULL );
        Parser_Expr(pparser );
        Parser_AddInstructionViaToken(pparser, SAVE, &var, NULL );
        Parser_AddInstructionViaLabel(pparser, JUMP, endLabel, NULL );
        if (Parser_Check(pparser, TOKEN_COLON ))
        {
            Parser_Match(pparser);
            Parser_AddInstructionViaToken(pparser, NOOP, NULL, falseLabel );
            Parser_Cond_expr(pparser );
            Parser_AddInstructionViaToken(pparser, SAVE, &var, NULL );
            Parser_AddInstructionViaToken(pparser, NOOP, NULL, endLabel );
            Parser_AddInstructionViaToken(pparser, LOAD, &var, NULL );
        }
        else
        {
            Parser_Error(pparser, cond_expr2 );
        }
        free(falseLabel);
        free(endLabel);
        free(varName);
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), cond_expr2, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, cond_expr2 );
    }
}

/*
 * Damon V. Caskey
 * 2026-12-02
 * Logical operands have a sequencing boundary: a decisive left value skips
 * the entire right expression, including its calls and numeric faults. Use
 * the existing conditional-expression temporary/label machinery instead of
 * emitting an eager binary opcode. Initialize the temporary on every path
 * before testing the left value, so retained instruction storage cannot leak
 * the previous invocation's Boolean into a skipped right-hand branch.
 */
static void Parser_Logical_short_circuit(Parser *pparser, int logical_or)
{
    Label endLabel = Parser_CreateLabel(pparser);
    Label varName = Parser_CreateLabel(pparser);
    Token variable, initial;
    TEXTPOS pos = {0, 0};

    Token_Init(&variable, TOKEN_IDENTIFIER, varName, pos, 0);
    Token_Init(&initial, TOKEN_INTCONSTANT, logical_or ? "1" : "0", pos, 0);
    Parser_AddInstructionViaToken(pparser, DATA, &variable, NULL);
    Parser_AddInstructionViaToken(pparser, CONSTINT, &initial, NULL);
    Parser_AddInstructionViaToken(pparser, SAVE, &variable, NULL);
    Parser_Match(pparser);
    Parser_AddInstructionViaLabel(pparser,
        logical_or ? Branch_TRUE : Branch_FALSE, endLabel, NULL);

    if(logical_or)
        Parser_Log_and_expr(pparser);
    else
        Parser_Bit_or_expr(pparser);

    if(!pparser->errorFound)
    {
        /* Two typed truth operations normalize any supported RHS value to
         * VT_INTEGER 0/1 without mutating its original instruction slot. */
        Parser_AddInstructionViaToken(pparser, NOT, NULL, NULL);
        Parser_AddInstructionViaToken(pparser, NOT, NULL, NULL);
        Parser_AddInstructionViaToken(pparser, SAVE, &variable, NULL);
        Parser_AddInstructionViaToken(pparser, NOOP, NULL, endLabel);
        Parser_AddInstructionViaToken(pparser, LOAD, &variable, NULL);
    }

    free(endLabel);
    free(varName);
}

void Parser_Log_or_expr(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), log_and_expr, pparser->theNextToken.theType ))
    {
        Parser_Log_and_expr(pparser );
        Parser_Log_or_expr2(pparser );
    }
    else
    {
        Parser_Error(pparser, log_or_expr );
    }
}

void Parser_Log_or_expr2(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_OR_OP ))
    {
        Parser_Logical_short_circuit(pparser, 1);
        if(pparser->errorFound) return;
        Parser_Log_or_expr2(pparser );
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), log_or_expr2, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, log_or_expr2 );
    }
}

void Parser_Log_and_expr(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), bit_or_expr, pparser->theNextToken.theType ))
    {
        Parser_Bit_or_expr(pparser );
        Parser_Log_and_expr2(pparser );
    }
    else
    {
        Parser_Error(pparser, log_and_expr );
    }
}

void Parser_Log_and_expr2(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_AND_OP ))
    {
        Parser_Logical_short_circuit(pparser, 0);
        if(pparser->errorFound) return;
        Parser_Log_and_expr2( pparser);
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), log_and_expr2, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, log_and_expr2 );
    }
}

void Parser_Bit_or_expr(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), xor_expr, pparser->theNextToken.theType ))
    {
        Parser_Xor_expr(pparser );
        Parser_Bit_or_expr2(pparser );
    }
    else
    {
        Parser_Error(pparser, bit_or_expr );
    }
}

void Parser_Bit_or_expr2(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_BITWISE_OR ))
    {
        Parser_Match(pparser);
        Parser_Xor_expr(pparser );
        Parser_AddInstructionViaToken(pparser, BIT_OR, (Token *)NULL, NULL );
        Parser_Bit_or_expr2( pparser);
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), bit_or_expr2, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, bit_or_expr2 );
    }
}

void Parser_Xor_expr(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), bit_and_expr, pparser->theNextToken.theType ))
    {
        Parser_Bit_and_expr(pparser );
        Parser_Xor_expr2(pparser );
    }
    else
    {
        Parser_Error(pparser, xor_expr );
    }
}

void Parser_Xor_expr2(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_XOR ))
    {
        Parser_Match(pparser);
        Parser_Bit_and_expr(pparser );
        Parser_AddInstructionViaToken(pparser, XOR, (Token *)NULL, NULL );
        Parser_Xor_expr2( pparser);
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), xor_expr2, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, xor_expr2 );
    }
}

void Parser_Bit_and_expr(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), equal_expr, pparser->theNextToken.theType ))
    {
        Parser_Equal_expr(pparser );
        Parser_Bit_and_expr2(pparser );
    }
    else
    {
        Parser_Error(pparser, bit_and_expr );
    }
}

void Parser_Bit_and_expr2(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_BITWISE_AND ))
    {
        Parser_Match(pparser);
        Parser_Equal_expr(pparser );
        Parser_AddInstructionViaToken(pparser, BIT_AND, (Token *)NULL, NULL );
        Parser_Bit_and_expr2( pparser);
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), bit_and_expr2, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, bit_and_expr2 );
    }
}

OpCode Parser_Eq_op(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_EQ_OP ))
    {
        Parser_Match(pparser);
        return EQ;
    }
    else if (Parser_Check(pparser, TOKEN_NE_OP ))
    {
        Parser_Match(pparser);
        return NE;
    }
    else
    {
        Parser_Error(pparser, eq_op );
    }

    return ERR;
}

void Parser_Equal_expr(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), rel_expr, pparser->theNextToken.theType ))
    {
        Parser_Rel_expr(pparser );
        Parser_Equal_expr2(pparser );
    }
    else
    {
        Parser_Error(pparser, equal_expr );
    }
}

void Parser_Equal_expr2(Parser *pparser )
{
    OpCode code;
    if (ParserSet_First(&(pparser->theParserSet), eq_op, pparser->theNextToken.theType ))
    {
        code = Parser_Eq_op(pparser );
        Parser_Rel_expr(pparser );
        Parser_AddInstructionViaToken(pparser, code, (Token *)NULL, NULL );
        Parser_Equal_expr2(pparser );
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), equal_expr2, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, equal_expr2 );
    }
}

OpCode Parser_Rel_op(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_GE_OP ))
    {
        Parser_Match(pparser);
        return GE;
    }
    else if (Parser_Check(pparser, TOKEN_LE_OP ))
    {
        Parser_Match(pparser);
        return LE;
    }
    else if (Parser_Check(pparser, TOKEN_LT ))
    {
        Parser_Match(pparser);
        return LT;
    }
    else if (Parser_Check(pparser, TOKEN_GT ))
    {
        Parser_Match(pparser);
        return GT;
    }
    else
    {
        Parser_Error(pparser, rel_op );
    }

    return ERR;
}

void Parser_Rel_expr(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), shift_expr, pparser->theNextToken.theType ))
    {
        Parser_Shift_expr(pparser );
        Parser_Rel_expr2(pparser );
    }
    else
    {
        Parser_Error(pparser, rel_expr );
    }
}

void Parser_Rel_expr2(Parser *pparser )
{
    OpCode code;
    if (ParserSet_First(&(pparser->theParserSet), rel_op, pparser->theNextToken.theType ))
    {
        code = Parser_Rel_op(pparser );
        Parser_Shift_expr(pparser );
        Parser_AddInstructionViaToken(pparser, code, (Token *)NULL, NULL );
        Parser_Rel_expr2(pparser );
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), rel_expr2, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, rel_expr2 );
    }
}

OpCode Parser_Shift_op(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_LEFT_OP ))
    {
        Parser_Match(pparser);
        return SHL;
    }
    else if (Parser_Check(pparser, TOKEN_RIGHT_OP ))
    {
        Parser_Match(pparser);
        return SHR;
    }
    else
    {
        Parser_Error(pparser, shift_op );
    }

    return ERR;
}

void Parser_Shift_expr(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), add_expr, pparser->theNextToken.theType ))
    {
        Parser_Add_expr(pparser );
        Parser_Shift_expr2(pparser );
    }
    else
    {
        Parser_Error(pparser, shift_expr );
    }
}

void Parser_Shift_expr2(Parser *pparser )
{
    OpCode code;
    if (ParserSet_First(&(pparser->theParserSet), shift_op, pparser->theNextToken.theType ))
    {
        code = Parser_Shift_op(pparser );
        Parser_Add_expr(pparser );
        Parser_AddInstructionViaToken(pparser, code, (Token *)NULL, NULL );
        Parser_Shift_expr2(pparser );
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), shift_expr2, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, shift_expr2 );
    }
}

OpCode Parser_Add_op(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_ADD ))
    {
        Parser_Match(pparser);
        return ADD;
    }
    else if (Parser_Check(pparser, TOKEN_SUB ))
    {
        Parser_Match(pparser);
        return SUB;
    }
    else
    {
        Parser_Error(pparser, add_op );
    }

    return ERR;
}

void Parser_Add_expr(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), mult_expr, pparser->theNextToken.theType ))
    {
        Parser_Mult_expr(pparser );
        Parser_Add_expr2(pparser );
    }
    else
    {
        Parser_Error(pparser, add_expr );
    }
}

void Parser_Add_expr2(Parser *pparser )
{
    OpCode code;
    if (ParserSet_First(&(pparser->theParserSet), add_op, pparser->theNextToken.theType ))
    {
        code = Parser_Add_op(pparser );
        Parser_Mult_expr(pparser );
        Parser_AddInstructionViaToken(pparser, code, (Token *)NULL, NULL );
        Parser_Add_expr2(pparser );
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), add_expr2, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, add_expr2 );
    }
}

OpCode Parser_Mult_op(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_MUL ))
    {
        Parser_Match(pparser);
        return MUL;
    }
    else if (Parser_Check(pparser, TOKEN_DIV ))
    {
        Parser_Match(pparser);
        return DIV;
    }
    else if (Parser_Check(pparser, TOKEN_MOD ))
    {
        Parser_Match(pparser);
        return MOD;
    }



    else
    {
        Parser_Error(pparser, mult_op );
    }

    return ERR;
}

void Parser_Mult_expr(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), unary_expr, pparser->theNextToken.theType ))
    {
        Parser_Unary_expr(pparser);
        Parser_Mult_expr2(pparser );
    }
    else
    {
        Parser_Error(pparser, mult_expr );
    }
}

void Parser_Mult_expr2(Parser *pparser )
{
    OpCode code;
    if (ParserSet_First(&(pparser->theParserSet), mult_op, pparser->theNextToken.theType ))
    {
        code = Parser_Mult_op(pparser );
        Parser_Unary_expr(pparser );
        Parser_AddInstructionViaToken(pparser, code, (Token *)NULL, NULL );
        Parser_Mult_expr2(pparser );
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), mult_expr2, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, mult_expr2 );
    }
}

void Parser_Unary_expr(Parser *pparser )
{
    Instruction *pInstruction = NULL;

    if (ParserSet_First(&(pparser->theParserSet), postfix_expr, pparser->theNextToken.theType ))
    {
        Parser_Postfix_expr(pparser );
    }
    else if (Parser_Check(pparser, TOKEN_INC_OP ))
    {
        Parser_Match(pparser);
        Parser_Unary_expr(pparser );
        pInstruction = (Instruction *)List_Retrieve(pparser->pIList);
        Parser_AddInstructionViaToken(pparser, INC, (Token *)NULL, NULL );
        Parser_AddInstructionViaToken(pparser, SAVE, pInstruction->theToken, NULL );
        Parser_AddInstructionViaToken(pparser, LOAD, pInstruction->theToken, NULL );
    }
    else if (Parser_Check(pparser, TOKEN_DEC_OP ))
    {
        Parser_Match(pparser);
        Parser_Unary_expr( pparser);
        pInstruction = (Instruction *)List_Retrieve(pparser->pIList);
        Parser_AddInstructionViaToken(pparser, DEC, (Token *)NULL, NULL );
        Parser_AddInstructionViaToken(pparser, SAVE, pInstruction->theToken, NULL );
        Parser_AddInstructionViaToken(pparser, LOAD, pInstruction->theToken, NULL );
    }
    else if (Parser_Check(pparser, TOKEN_ADD ))
    {
        Parser_Match(pparser);
        Parser_Unary_expr( pparser);
        if(pparser->errorFound) return;
        /* Damon V. Caskey, 2026-12-02. Unary plus preserves the numeric
         * carrier, but must still pass through the runtime type check. */
        Parser_AddInstructionViaToken(pparser, POS, (Token *)NULL, NULL );
    }
    else if (Parser_Check(pparser, TOKEN_SUB ))
    {
        Parser_Match(pparser);
        Parser_Unary_expr(pparser );
        if(pparser->errorFound) return;
        pInstruction = (Instruction *)List_Retrieve(pparser->pIList);
        if(!pInstruction)
        {
            Parser_Error(pparser, unary_expr );
            return;
        }
        if((pInstruction->OpCode == CONSTINT || pInstruction->OpCode == CONSTDBL) &&
           pInstruction->theToken && pInstruction->theToken->theSource[0] != '-' &&
           pInstruction->theToken->theSource[0] != '+')
        {
            /*
             * Damon V. Caskey
             * 2026-12-02
             * Keep direct negative literal folding so a signed minimum can
             * be parsed without first requiring its positive magnitude to
             * fit the signed carrier. Bound the extra byte before moving
             * the text. Repeated unary minus must execute NEG instead of
             * constructing malformed literal text such as "--1".
             */
            CHAR *source = pInstruction->theToken->theSource;
            const size_t capacity = sizeof(pInstruction->theToken->theSource);
            const CHAR *terminator = memchr(source, '\0', capacity);
            size_t length;

            if(!terminator || (length = (size_t)(terminator - source)) >= capacity - 1)
            {
                pp_error(&(pparser->theLexer.preprocessor),
                    "Negated numeric literal exceeds the token capacity");
                pparser->errorFound = TRUE;
                return;
            }
            memmove(source + 1, source, length + 1);
            source[0] = '-';
        }
        else if(pInstruction->OpCode == CONSTSTR)
        {
            //string constant should not be valid , drop it anyway
            Parser_Error(pparser, unary_expr );
        }
        else
        {
            Parser_AddInstructionViaToken(pparser, NEG, (Token *)NULL, NULL );
        }
    }
    else if (Parser_Check(pparser, TOKEN_BOOLEAN_NOT ))
    {
        Parser_Match(pparser);
        Parser_Unary_expr(pparser );
        if(pparser->errorFound) return;
        /*
         * Damon V. Caskey
         * 2026-12-02
         * All operands use the same typed truth operation. atoi() cannot
         * evaluate decimal or full-width integer literals, and logical NOT
         * of a string must yield an integer Boolean rather than new text.
         */
        Parser_AddInstructionViaToken(pparser, NOT, (Token *)NULL, NULL );
    }
    else if (Parser_Check(pparser, TOKEN_BITWISE_NOT ))
    {
        Parser_Match(pparser);
        Parser_Unary_expr(pparser );

        /*
        * Caskey, Damon V.
        * 2026-06-08
        *
        * Do not constant-fold bitwise NOT here.
        * The legacy atoi()/int fold truncates
        * 64-bit integer constants before they can
        * reach the ScriptVariant operator path.
        *
        * Emit BIT_NOT so runtime handling preserves
        * VT_INTEGER, VT_INTEGER64, and VT_UINTEGER64
        * carrier semantics.
        */
        Parser_AddInstructionViaToken(pparser, BIT_NOT, (Token *)NULL, NULL );
    }
    else
    {
        Parser_Error(pparser, unary_expr );
    }
}

void Parser_Postfix_expr(Parser *pparser )
{
    if (ParserSet_First(&(pparser->theParserSet), primary_expr, pparser->theNextToken.theType ))
    {
        Parser_Primary_expr(pparser );
        Parser_Postfix_expr2(pparser );
    }
    else
    {
        Parser_Error(pparser, postfix_expr );
    }
}

void Parser_Postfix_expr2(Parser *pparser )
{
    Instruction *pInstruction, *plast;
    Label label;
    if (Parser_Check(pparser, TOKEN_LPAREN ))
    {
        //Remove the top instruction so we can get the arguments in first.
        pInstruction = (Instruction *)List_Retrieve(pparser->pIList);
        plast = (Instruction *)List_GetLast(pparser->pIList);
        List_Remove(pparser->pIList);
        if(plast != pInstruction)
        {
            List_GotoPrevious(pparser->pIList);    //walk back, because the list's current node will move if it is the last one
        }

        Parser_Match(pparser);
        Parser_Arg_expr_list( pparser);
        Parser_Check(pparser, TOKEN_RPAREN );
        Parser_Match(pparser);

        //Change the type of the instruction we removed from LOAD to CALL, create
        //a label for it, and add it back to the instruction list.
        label = Parser_CreateLabel(pparser);
        pInstruction->OpCode = CALL;
        List_InsertAfter(pparser->pIList, pInstruction, label );
        //dont forget to free the label
        free(label);

        Parser_Postfix_expr2(pparser );
    }
    else if (Parser_Check(pparser, TOKEN_FIELD ))
    {
        //cache the token of the field source for assignment expressions.
        pInstruction = (Instruction *)List_Retrieve(pparser->pIList);
        pparser->theFieldToken = *(pInstruction->theToken);

        Parser_AddInstructionViaToken(pparser, FIELD, &(pparser->theNextToken), NULL );
        Parser_Match(pparser);
        Parser_Check(pparser, TOKEN_IDENTIFIER );
        Parser_AddInstructionViaToken(pparser, LOAD, &(pparser->theNextToken), NULL );
        Parser_Match(pparser);
        Parser_Postfix_expr2(pparser );
    }
    else if (Parser_Check(pparser, TOKEN_INC_OP ))
    {
        pInstruction = (Instruction *)List_Retrieve(pparser->pIList);
        Parser_AddInstructionViaToken(pparser, LOAD, pInstruction->theToken, NULL );
        Parser_AddInstructionViaToken(pparser, INC, &(pparser->theNextToken), NULL );
        Parser_Match(pparser);
        Parser_AddInstructionViaToken(pparser, SAVE, pInstruction->theToken, NULL );
        Parser_Postfix_expr2(pparser );
    }
    else if (Parser_Check(pparser, TOKEN_DEC_OP ))
    {
        pInstruction = (Instruction *)List_Retrieve(pparser->pIList);
        Parser_AddInstructionViaToken(pparser, LOAD, pInstruction->theToken, NULL );
        Parser_AddInstructionViaToken(pparser, DEC, &(pparser->theNextToken), NULL );
        Parser_Match(pparser);
        Parser_AddInstructionViaToken(pparser, SAVE, pInstruction->theToken, NULL );
        Parser_Postfix_expr2(pparser );
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), postfix_expr2, pparser->theNextToken.theType )) {}
    else
    {
        Parser_Error(pparser, postfix_expr2 );
    }
}

void Parser_Arg_expr_list(Parser *pparser )
{
    int argRange, i;
    if (ParserSet_First(&(pparser->theParserSet), assignment_expr, pparser->theNextToken.theType ))
    {
        argRange = List_GetSize(pparser->pIList);
        Parser_Assignment_expr(pparser );
        argRange = List_GetSize(pparser->pIList) - argRange;
        for (i = 1; i < argRange; i++)
        {
            List_GotoPrevious(pparser->pIList);
        }
        Parser_Arg_expr_list2(pparser, 1, argRange);
    }
    else if (ParserSet_Follow(&(pparser->theParserSet), arg_expr_list, pparser->theNextToken.theType ))
    {
        //No arguments, so push a zero argument count onto the stack
        Parser_AddInstructionViaLabel(pparser, CONSTINT, "0", NULL );
    }
    else
    {
        Parser_Error(pparser, arg_expr_list );
    }
}

void Parser_Arg_expr_list2(Parser *pparser, int argCount, int range){
    int argRange;
    int i;
    CHAR buffer[sizeof(int) * CHAR_BIT + 2U];

    for(;;) {

        /*
         * Arguments are inserted in reverse instruction
         * order so they leave the data stack in normal
         * source order.
         */
        List_GotoPrevious(pparser->pIList);

        if(Parser_Check(pparser, TOKEN_COMMA)) {
            Parser_Match(pparser);

            argRange = List_GetSize(pparser->pIList);

            Parser_Assignment_expr(pparser);

            argRange =
                List_GetSize(pparser->pIList) -
                argRange;

            /*
             * Guard the existing integer representation
             * without establishing an arbitrary limit.
             */
            if(argCount == INT_MAX 
                || argRange < 0 
                || argRange > INT_MAX - range) {
                Parser_Error(pparser, arg_expr_list2);
                return;
            }

            argCount++;

            for(i = 1; i < argRange; i++) {
                List_GotoPrevious(pparser->pIList);
            }

            range += argRange;
            continue;
        }

        const bool isFollow = ParserSet_Follow(&(pparser->theParserSet), arg_expr_list2, pparser->theNextToken.theType);

        if(isFollow) {
            /*
             * Walk forward to the position where the
             * argument-count instruction belongs.
             */
            for(i = 0; i < range; i++) {
                List_GotoNext(pparser->pIList);
            }

            snprintf(buffer, sizeof(buffer), "%d", argCount);

            Parser_AddInstructionViaLabel(pparser, CONSTINT, buffer, NULL);

            return;
        }

        Parser_Error(pparser, arg_expr_list2);
        return;
    }
}

void Parser_Primary_expr(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_IDENTIFIER ))
    {
        Parser_AddInstructionViaToken(pparser, LOAD, &(pparser->theNextToken), NULL );
        Parser_Match(pparser);
    }
    else if (ParserSet_First(&(pparser->theParserSet), constant, pparser->theNextToken.theType ))
    {
        Parser_Constant(pparser);
    }
    else if (Parser_Check(pparser, TOKEN_LPAREN ))
    {
        Parser_Match(pparser);
        Parser_Expr(pparser );
        Parser_Check(pparser, TOKEN_RPAREN );
        Parser_Match(pparser);
    }
    else
    {
        Parser_Error(pparser, primary_expr );
    }
}

void Parser_Constant(Parser *pparser )
{
    if (Parser_Check(pparser, TOKEN_INTCONSTANT ) || Parser_Check(pparser, TOKEN_HEXCONSTANT ))
    {
        Parser_AddInstructionViaToken(pparser, CONSTINT, &(pparser->theNextToken), NULL );
        Parser_Match(pparser);
    }
    else if (Parser_Check(pparser, TOKEN_FLOATCONSTANT ))
    {
        Parser_AddInstructionViaToken(pparser, CONSTDBL, &(pparser->theNextToken), NULL );
        Parser_Match(pparser);
    }
    else if (Parser_Check(pparser, TOKEN_STRING_LITERAL ))
    {
        Parser_AddInstructionViaToken(pparser, CONSTSTR, &(pparser->theNextToken), NULL );
        Parser_Match(pparser);
    }
    else
    {
        Parser_Error(pparser, constant );
    }
}

const char  *_production_error_message(Parser *pparser, PRODUCTION offender)
{
    switch(offender)
    {
    case constant:
        return "Invalid constant format";
    case start:
        return "Invalid start of declaration";
    case case_label:
        return "Case label must be an integer or string constant";
    case postfix_expr2:
        return "Invalid function call or expression";
    case funcDecl1:
        return "Parameters or ')' expected after function declaration";
    case external_decl:
        return "Invalid external declaration";
    case decl_spec:
        return "Invalid identifier";
    case decl:
        return "Invalid declaration(expected comma, semicolon or initializer?)";
    default:
        return "Unknown error";
    }
}


void Parser_Error2(Parser *pparser, PRODUCTION offender, const char *offenderStr )
{
    pparser->errorFound = TRUE;
    if(offender == error || pparser->theLexer.errorFound)
        return;

    //Report the offending token to the error handler, along with the production
    //it offended in.
    pp_error(&(pparser->theLexer.preprocessor), "%s '%s' (in production '%s')",
             _production_error_message(pparser, offender), pparser->theNextToken.theSource, offenderStr);

    if(pparser->theNextToken.theType == TOKEN_EOF)
        return;

    //The script is obviously not valid, but it's good to try and find all the
    //errors at one time.  Therefore go into Panic Mode error recovery -- keep
    //grabbing tokens until we find one we can use
    do
    {
        /* Hard failures are terminal. Retrying the same oversized numeric
         * token used to spin forever and repeat its diagnostic indefinitely. */
        if(FAILED(Lexer_GetNextToken(&(pparser->theLexer), &(pparser->theNextToken))))
            return;
        if (pparser->theNextToken.theType == TOKEN_EOF)
        {
            break;
        }
    }
    while (!ParserSet_Follow(&(pparser->theParserSet), offender, pparser->theNextToken.theType));
}
