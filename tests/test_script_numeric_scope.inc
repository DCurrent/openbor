/*
 * OpenBOR - https://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-03
 * Exercise controlled native math through every public interpreter entry.
 */
#include "native_numeric.h"

enum
{
    NUMERIC_SCOPE_POISON_ROUNDING,
    NUMERIC_SCOPE_POISON_FLUSH,
    NUMERIC_SCOPE_ENTRY_IMMEDIATE,
    NUMERIC_SCOPE_ENTRY_FUNCTION,
    NUMERIC_SCOPE_ENTRY_CALL,
    NUMERIC_SCOPE_ENTRY_INSTRUCTION
};

typedef struct s_numeric_scope_test_environment
{
    int rounding;
    int exceptions;
    unsigned control;
} s_numeric_scope_test_environment;

static unsigned numeric_scope_poison_calls;
static unsigned numeric_scope_touch_calls;
static unsigned numeric_scope_nested_calls;
static unsigned numeric_scope_poison_kind;
static Interpreter *numeric_scope_nested_interpreter;

/*
 * Function: numeric_scope_touch
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Record a visible native effect and verify its entry profile.
 * Parameters: Native script arguments and result use the ordinary zero-argument ABI.
 * Returns: S_OK after publishing integer one.
 */
static HRESULT numeric_scope_touch(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    /* Every allowed native call must begin with the controlled hardware settings. */
    (void)arguments;
    CHECK(count == 0 && native_numeric_is_controlled());
    ++numeric_scope_touch_calls;
    ScriptVariant_ChangeType(*result, VT_INTEGER);
    (*result)->lVal = 1;
    return S_OK;
}

/*
 * Function: numeric_scope_poison
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Model a native library that returns success after corrupting FP controls.
 * Parameters: Native script arguments and result use the ordinary zero-argument ABI.
 * Returns: S_OK deliberately; the interpreter must independently reject the drift.
 */
static HRESULT numeric_scope_poison(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    /* Prepare a normal return value before changing only the host's control state. */
    (void)arguments;
    CHECK(count == 0 && native_numeric_is_controlled());
    ++numeric_scope_poison_calls;
    ScriptVariant_ChangeType(*result, VT_INTEGER);
    (*result)->lVal = 1;
#if defined(__SSE2__)
    if(numeric_scope_poison_kind == NUMERIC_SCOPE_POISON_FLUSH)
    {
        _mm_setcsr(_mm_getcsr() | NUMERIC_DECIMAL_MXCSR_DAZ | NUMERIC_DECIMAL_MXCSR_FTZ);
    }
    else
#endif
    {
        CHECK(fesetround(FE_UPWARD) == 0);
    }
    CHECK(!native_numeric_is_controlled());
    return S_OK;
}

/*
 * Function: numeric_scope_nested
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Verify native-to-script reentry restores its immediate native caller.
 * Parameters: Native script arguments and result use the ordinary zero-argument ABI.
 * Returns: The nested interpreter's failure without running another native effect.
 */
static HRESULT numeric_scope_nested(ScriptVariant **arguments, ScriptVariant **result, int count)
{
    HRESULT nested_result;

    /* The nested failure must leave this callback's original controlled profile. */
    (void)arguments;
    CHECK(count == 0 && numeric_scope_nested_interpreter);
    CHECK(native_numeric_is_controlled());
    ++numeric_scope_nested_calls;
    ScriptVariant_Clear(*result);
    Interpreter_Reset(numeric_scope_nested_interpreter);
    nested_result = Interpreter_EvaluateImmediate(numeric_scope_nested_interpreter);
    CHECK(native_numeric_is_controlled());
    return nested_result;
}

/*
 * Function: numeric_scope_compile
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Build production bytecode once for repeated entry-path checks.
 * Parameters: interpreter receives its compiled owner; source is the complete script.
 * Returns: Nothing; malformed fixture code fails immediately.
 */
static void numeric_scope_compile(Interpreter *interpreter, const char *source)
{
    char *mutable_source = malloc(strlen(source) + 1);

    /* Keep parser ownership ordinary so the fixture tests the real instruction shape. */
    CHECK(mutable_source);
    strcpy(mutable_source, source);
    Interpreter_Init(interpreter, "numeric-scope.c", &theFunctionList);
    CHECK(SUCCEEDED(Interpreter_ParseText(interpreter, mutable_source, 1, "numeric-scope.c")));
    CHECK(SUCCEEDED(Interpreter_CompileInstructions(interpreter)));
    ++compiled_programs;
    free(mutable_source);
}

/*
 * Function: numeric_scope_native_path
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Exercise equivalent optimized and legacy native dispatch instructions.
 * Parameters: interpreter owns bytecode; legacy selects CALL instead of CALL_NATIVE.
 * Returns: Nothing; descriptors and their retained result owners stay unchanged.
 */
static void numeric_scope_native_path(Interpreter *interpreter, int legacy)
{
    int instruction_index;

    /* Both production dispatch paths must reject the same native profile violation. */
    for(instruction_index = 0; instruction_index < interpreter->theInstructionList.size; ++instruction_index)
    {
        Instruction *instruction = interpreter->theInstructionList.solidlist[instruction_index];
        if((instruction->OpCode == CALL_NATIVE || instruction->OpCode == CALL) &&
           instruction->functionRef && instruction->nativeCall)
        {
            instruction->OpCode = legacy ? CALL : CALL_NATIVE;
        }
    }
}

/*
 * Function: numeric_scope_native_instruction
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Locate an actual compiled native call for public direct-entry tests.
 * Parameters: interpreter owns bytecode; function identifies the requested native.
 * Returns: The retained instruction-table slot for that call.
 */
static Instruction **numeric_scope_native_instruction(Interpreter *interpreter, SCRIPTFUNCTION function)
{
    int instruction_index;

    /* Direct Call and EvalInstruction must use valid production descriptors. */
    for(instruction_index = 0; instruction_index < interpreter->theInstructionList.size; ++instruction_index)
    {
        Instruction **slot = (Instruction **)&interpreter->theInstructionList.solidlist[instruction_index];
        if((*slot)->functionRef == function)
        {
            return slot;
        }
    }
    CHECK(0);
    return NULL;
}

/*
 * Function: numeric_scope_run_entry
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Invoke each public execution entry without relying on Script_Execute().
 * Parameters: interpreter owns bytecode; entry selects the public call boundary.
 * Returns: The checked interpreter result for the selected entry.
 */
static HRESULT numeric_scope_run_entry(Interpreter *interpreter, unsigned entry)
{
    /* Reset retained execution metadata while preserving the compiled program. */
    Interpreter_Reset(interpreter);
    if(entry == NUMERIC_SCOPE_ENTRY_IMMEDIATE)
    {
        return Interpreter_EvaluateImmediate(interpreter);
    }
    if(entry == NUMERIC_SCOPE_ENTRY_FUNCTION)
    {
        interpreter->pCurrentInstruction = interpreter->pMainEntry;
        return Interpreter_EvaluateCall(interpreter);
    }
    interpreter->pCurrentInstruction = numeric_scope_native_instruction(interpreter, numeric_scope_poison);
    if(entry == NUMERIC_SCOPE_ENTRY_CALL)
    {
        return Interpreter_Call(interpreter);
    }
    CHECK(entry == NUMERIC_SCOPE_ENTRY_INSTRUCTION);
    return Interpreter_EvalInstruction(interpreter);
}

/*
 * Function: numeric_scope_caller_environment
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Record observable caller controls and sticky flags without changing them.
 * Parameters: None; reads the current thread.
 * Returns: Values that every public execution boundary must restore exactly.
 */
static s_numeric_scope_test_environment numeric_scope_caller_environment(void)
{
    s_numeric_scope_test_environment environment;

    /* Include raw x86 status/control bits beyond the standard fenv flag subset. */
    environment.rounding = fegetround();
    environment.exceptions = fetestexcept(FE_ALL_EXCEPT);
    environment.control = 0;
#if defined(__SSE2__)
    environment.control = _mm_getcsr();
#endif
    return environment;
}

/*
 * Function: numeric_scope_caller_unchanged
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Check that successful and failed execution preserve caller ownership.
 * Parameters: expected contains the caller's state immediately before execution.
 * Returns: Nothing; a changed mode, flag or control bit fails the fixture.
 */
static void numeric_scope_caller_unchanged(s_numeric_scope_test_environment expected)
{
    const s_numeric_scope_test_environment actual = numeric_scope_caller_environment();

    /* Compare named fields rather than padding bytes in a platform fenv_t. */
    CHECK(actual.rounding == expected.rounding);
    CHECK(actual.exceptions == expected.exceptions);
    CHECK(actual.control == expected.control);
}

/*
 * Function: numeric_execution_scope_contract
 * Author: Damon V. Caskey
 * Date: 2026-12-03
 * Purpose: Prove native profile violations cannot continue scripts or leak host state.
 * Parameters: None; uses production compiler and interpreter entry points.
 * Returns: Nothing; all failure paths and the successful path must satisfy ownership.
 */
static void numeric_execution_scope_contract(void)
{
    static const struct
    {
        const char *source;
        unsigned entry;
        unsigned nested_calls;
    } cases[] =
    {
        {"void main() { numeric_scope_poison(); numeric_scope_touch(); }", NUMERIC_SCOPE_ENTRY_IMMEDIATE, 0},
        {"void initial = numeric_scope_poison(); void main() { numeric_scope_touch(); }", NUMERIC_SCOPE_ENTRY_IMMEDIATE, 0},
        {"void helper() { numeric_scope_poison(); numeric_scope_touch(); } "
         "void main() { helper(); numeric_scope_touch(); }", NUMERIC_SCOPE_ENTRY_IMMEDIATE, 0},
        {"void main() { numeric_scope_nested(); numeric_scope_touch(); }", NUMERIC_SCOPE_ENTRY_IMMEDIATE, 1},
        {"void main() { numeric_scope_poison(); numeric_scope_touch(); }", NUMERIC_SCOPE_ENTRY_FUNCTION, 0},
        {"void main() { numeric_scope_poison(); numeric_scope_touch(); }", NUMERIC_SCOPE_ENTRY_CALL, 0},
        {"void main() { numeric_scope_poison(); numeric_scope_touch(); }", NUMERIC_SCOPE_ENTRY_INSTRUCTION, 0}
    };
    static const int rounding_modes[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
    Interpreter compiled[sizeof(cases) / sizeof(cases[0])];
    Interpreter nested_interpreter;
    Interpreter successful_interpreter;
    fenv_t saved_environment;
    size_t case_index, mode_index;
    unsigned legacy, flush, poison_count = 1, flush_count = 1;
#if defined(__SSE2__)
    const unsigned saved_control = _mm_getcsr();
    poison_count = 2;
    flush_count = 2;
#endif

    /* Compile before perturbing controls; reuse those exact owners for every run. */
    CHECK(observed == 0 && feholdexcept(&saved_environment) == 0);
    List_InsertAfter(&theFunctionList, (void *)numeric_scope_touch, "numeric_scope_touch");
    List_InsertAfter(&theFunctionList, (void *)numeric_scope_poison, "numeric_scope_poison");
    List_InsertAfter(&theFunctionList, (void *)numeric_scope_nested, "numeric_scope_nested");
    for(case_index = 0; case_index < sizeof(cases) / sizeof(cases[0]); ++case_index)
    {
        numeric_scope_compile(&compiled[case_index], cases[case_index].source);
    }
    numeric_scope_compile(&nested_interpreter, "void main() { numeric_scope_poison(); numeric_scope_touch(); }");
    numeric_scope_compile(&successful_interpreter, "void main() { numeric_scope_touch(); }");
    numeric_scope_nested_interpreter = &nested_interpreter;

    /* Incoming host settings must neither affect engine execution nor be overwritten. */
    for(mode_index = 0; mode_index < sizeof(rounding_modes) / sizeof(rounding_modes[0]); ++mode_index)
    {
        for(flush = 0; flush < flush_count; ++flush)
        {
            s_numeric_scope_test_environment caller;
            CHECK(fesetround(rounding_modes[mode_index]) == 0);
            CHECK(feclearexcept(FE_ALL_EXCEPT) == 0);
            CHECK(feraiseexcept(FE_INVALID | FE_INEXACT) == 0);
#if defined(__SSE2__)
            unsigned control = _mm_getcsr() & ~(NUMERIC_DECIMAL_MXCSR_DAZ | NUMERIC_DECIMAL_MXCSR_FTZ);
            if(flush)
            {
                control |= NUMERIC_DECIMAL_MXCSR_DAZ | NUMERIC_DECIMAL_MXCSR_FTZ;
            }
            _mm_setcsr(control);
#endif
            caller = numeric_scope_caller_environment();
            for(legacy = 0; legacy < 2; ++legacy)
            {
                numeric_scope_native_path(&nested_interpreter, legacy);
                numeric_scope_native_path(&successful_interpreter, legacy);
                numeric_scope_touch_calls = 0;
                Interpreter_Reset(&successful_interpreter);
                CHECK(Interpreter_EvaluateImmediate(&successful_interpreter) == S_OK);
                CHECK(numeric_scope_touch_calls == 1);
                ++script_runs;
                numeric_scope_caller_unchanged(caller);

                for(numeric_scope_poison_kind = 0; numeric_scope_poison_kind < poison_count; ++numeric_scope_poison_kind)
                {
                    for(case_index = 0; case_index < sizeof(cases) / sizeof(cases[0]); ++case_index)
                    {
                        numeric_scope_native_path(&compiled[case_index], legacy);
                        numeric_scope_poison_calls = numeric_scope_touch_calls = numeric_scope_nested_calls = 0;
                        diagnostics[0] = '\0';
                        CHECK(numeric_scope_run_entry(&compiled[case_index], cases[case_index].entry) == E_FAIL);
                        CHECK(numeric_scope_poison_calls == 1);
                        CHECK(numeric_scope_touch_calls == 0);
                        CHECK(numeric_scope_nested_calls == cases[case_index].nested_calls);
                        numeric_scope_caller_unchanged(caller);
                    }
                }
            }
        }
    }

    /* No scope retains an interpreter or thread-global nesting record after return. */
    numeric_scope_nested_interpreter = NULL;
    for(case_index = 0; case_index < sizeof(cases) / sizeof(cases[0]); ++case_index)
    {
        /* Restore descriptor ownership before normal bytecode destruction. */
        numeric_scope_native_path(&compiled[case_index], 0);
        Interpreter_Clear(&compiled[case_index]);
    }
    numeric_scope_native_path(&nested_interpreter, 0);
    numeric_scope_native_path(&successful_interpreter, 0);
    Interpreter_Clear(&nested_interpreter);
    Interpreter_Clear(&successful_interpreter);
    diagnostics[0] = '\0';
    CHECK(fesetenv(&saved_environment) == 0);
#if defined(__SSE2__)
    _mm_setcsr(saved_control);
#endif
}
