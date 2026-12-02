/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Compiled instructions retain their own variants between calls. Snapshot
 * those owners together, and restore values in place so compiled operand
 * references and native-call descriptors continue to reference the same slots.
 */
#include "InterpreterCheckpoint.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct s_interpreter_checkpoint_registration
{
    Interpreter *interpreter;
    struct s_interpreter_checkpoint_registration *next;
    bool compiled;
} s_interpreter_checkpoint_registration;

static s_interpreter_checkpoint_registration *interpreter_checkpoint_registry;
static uint64_t interpreter_checkpoint_epoch = UINT64_C(1);
static size_t interpreter_checkpoint_depth;
static bool interpreter_checkpoint_execution_exhausted;

typedef struct s_interpreter_checkpoint_value
{
    ScriptVariant value;
    char *text;
    size_t length;
} s_interpreter_checkpoint_value;

typedef struct s_interpreter_checkpoint_instruction
{
    Instruction *address;
    Instruction structure;
    List arguments;
    void **argument_references;
    NativeCall native_call;
    s_interpreter_checkpoint_value value;
} s_interpreter_checkpoint_instruction;

typedef struct s_interpreter_checkpoint_state
{
    Interpreter *address;
    List instructions;
    List *functions;
    Instruction **main_entry;
    Instruction **clear_entry;
    Instruction **init_entry;
    int has_immediate_code;

    Instruction **current_instruction;
    Instruction **current_call;
    Instruction **return_entry;
    BOOL call_completed;
    BOOL main_completed;
    BOOL reset;

    s_interpreter_checkpoint_instruction *entries;
} s_interpreter_checkpoint_state;

struct s_interpreter_checkpoint
{
    size_t references;
    uint64_t epoch;
    uint64_t string_lifetime;
    size_t owner_count;
    size_t value_count;
    s_interpreter_checkpoint_state *owners;
};

struct s_interpreter_checkpoint_restore
{
    s_interpreter_checkpoint *checkpoint;
    ScriptVariant *values;
};

/*
 * Damon V. Caskey
 * 2026-12-02
 * Any storage/code lifecycle change retires the entire component snapshot.
 * This includes transient creation followed by destruction. Check the epoch
 * before touching saved pointers, so a freed import or reused owner address
 * can never revive a checkpoint. Zero remains retired after exhaustion.
 */
static void interpreter_checkpoint_advance_epoch(void)
{
    if(interpreter_checkpoint_epoch)
    {
        interpreter_checkpoint_epoch = interpreter_checkpoint_epoch == UINT64_MAX
            ? 0 : interpreter_checkpoint_epoch + 1;
    }
}

static s_interpreter_checkpoint_registration *interpreter_checkpoint_find(
    const Interpreter *interpreter)
{
    s_interpreter_checkpoint_registration *entry;
    for(entry = interpreter_checkpoint_registry; entry; entry = entry->next)
    {
        if(entry->interpreter == interpreter)
        {
            return entry;
        }
    }
    return NULL;
}

void Interpreter_Checkpoint_Register(Interpreter *interpreter)
{
    s_interpreter_checkpoint_registration *entry;

    interpreter_checkpoint_advance_epoch();
    if(!interpreter || !interpreter_checkpoint_epoch)
    {
        return;
    }
    if(interpreter_checkpoint_find(interpreter))
    {
        /* Reinitializing a live owner is outside the interpreter contract.
         * Do not create a duplicate registry owner for invalid native use. */
        interpreter_checkpoint_epoch = 0;
        return;
    }
    entry = (calloc)(1, sizeof(*entry));
    if(!entry)
    {
        /* Registry bookkeeping is optional for ordinary script execution.
         * Missing an owner must disable checkpoints, never silently omit it. */
        interpreter_checkpoint_epoch = 0;
        return;
    }
    entry->interpreter = interpreter;
    entry->next = interpreter_checkpoint_registry;
    interpreter_checkpoint_registry = entry;
}

void Interpreter_Checkpoint_Unregister(Interpreter *interpreter)
{
    s_interpreter_checkpoint_registration **link = &interpreter_checkpoint_registry;

    interpreter_checkpoint_advance_epoch();
    while(*link)
    {
        s_interpreter_checkpoint_registration *entry = *link;
        if(entry->interpreter == interpreter)
        {
            *link = entry->next;
            free(entry);
            return;
        }
        link = &entry->next;
    }
}

void Interpreter_Checkpoint_InvalidateCode(Interpreter *interpreter)
{
    s_interpreter_checkpoint_registration *entry = interpreter_checkpoint_find(interpreter);
    interpreter_checkpoint_advance_epoch();
    if(entry)
    {
        entry->compiled = false;
    }
}

void Interpreter_Checkpoint_MarkCompiled(Interpreter *interpreter, bool compiled)
{
    s_interpreter_checkpoint_registration *entry = interpreter_checkpoint_find(interpreter);
    if(entry)
    {
        entry->compiled = compiled;
    }
}

void Interpreter_Checkpoint_EnterExecution(void)
{
    if(interpreter_checkpoint_depth == SIZE_MAX)
    {
        interpreter_checkpoint_execution_exhausted = true;
    }
    else
    {
        ++interpreter_checkpoint_depth;
    }
}

void Interpreter_Checkpoint_LeaveExecution(void)
{
    if(interpreter_checkpoint_depth)
    {
        --interpreter_checkpoint_depth;
    }
    else
    {
        interpreter_checkpoint_execution_exhausted = true;
    }
}

static bool interpreter_checkpoint_idle(void)
{
    return interpreter_checkpoint_epoch && !interpreter_checkpoint_depth &&
        !interpreter_checkpoint_execution_exhausted;
}

static bool interpreter_checkpoint_value_supported(const ScriptVariant *value)
{
    ScriptVariantStringView view;
    if(!ScriptVariant_ValidateEntityReference(value))
    {
        return false;
    }
    switch(value->vt)
    {
    case VT_EMPTY:
    case VT_INTEGER:
    case VT_INTEGER64:
    case VT_UINTEGER64:
    case VT_DECIMAL:
        return true;
    case VT_PTR:
        return ScriptVariant_IsCheckpointSafeReference(value);
    case VT_STR:
        return SUCCEEDED(ScriptVariant_GetStringView(value, NULL, 0, &view));
    default:
        return false;
    }
}

static bool interpreter_checkpoint_solid_list(const List *list)
{
    return list->size >= 0 && !list->first && !list->last && !list->current &&
        (list->size == 0 || list->solidlist) &&
        (size_t)list->size <= SIZE_MAX / sizeof(*list->solidlist);
}

static bool interpreter_checkpoint_same_list(const List *left, const List *right)
{
    /* The index is a cursor, including values beyond size after missing
     * arguments. Every other field describes the compiled list's storage. */
    List normalized = *left;
    normalized.index = right->index;
    return memcmp(&normalized, right, sizeof(normalized)) == 0;
}

static bool interpreter_checkpoint_instruction_supported(const Instruction *instruction)
{
    const List *arguments;
    const NativeCall *native;

    if(!instruction || instruction->OpCode >= OPCODE_END ||
       (instruction->theVal && !interpreter_checkpoint_value_supported(instruction->theVal)))
    {
        return false;
    }
    arguments = instruction->theRefList;
    if(arguments && !interpreter_checkpoint_solid_list(arguments))
    {
        return false;
    }
    if(instruction->OpCode == CALL || instruction->OpCode == CALL_NATIVE)
    {
        if(!arguments || !instruction->theVal || !instruction->theRef ||
           instruction->theRef->vt != VT_INTEGER ||
           instruction->theRef->lVal != arguments->size)
        {
            return false;
        }
    }
    if(instruction->OpCode == CALL_NATIVE)
    {
        native = instruction->nativeCall;
        if(!native || native->parameters != (ScriptVariant **)arguments->solidlist ||
           native->result != instruction->theVal ||
           native->parameter_index != &arguments->index ||
           native->parameter_count != arguments->size ||
           native->function != instruction->functionRef)
        {
            return false;
        }
    }
    return true;
}

static bool interpreter_checkpoint_owner_supported(const Interpreter *interpreter)
{
    const List *instructions = &interpreter->theInstructionList;
    int index;

    if(!interpreter_checkpoint_solid_list(instructions) ||
       (size_t)instructions->size > SIZE_MAX / sizeof(s_interpreter_checkpoint_instruction) ||
       interpreter->theDataStack.size || interpreter->theLabelStack.size ||
       interpreter->paramList.size)
    {
        return false;
    }
    for(index = 0; index < instructions->size; ++index)
    {
        if(!interpreter_checkpoint_instruction_supported(instructions->solidlist[index]))
        {
            return false;
        }
    }
    return true;
}

static bool interpreter_checkpoint_copy_value(s_interpreter_checkpoint_value *destination,
    const ScriptVariant *source)
{
    ScriptVariantStringView view;
    memcpy(&destination->value, source, sizeof(*source));
    if(source->vt != VT_STR)
    {
        return true;
    }
    if(FAILED(ScriptVariant_GetStringView(source, NULL, 0, &view)) || view.length == SIZE_MAX)
    {
        return false;
    }
    destination->text = (malloc)(view.length + 1);
    if(!destination->text)
    {
        return false;
    }
    memcpy(destination->text, view.string, view.length);
    destination->text[view.length] = '\0';
    destination->length = view.length;
    destination->value.strVal = 0; /* Independent bytes, never a cache reference. */
    return true;
}

void Interpreter_Checkpoint_Free(s_interpreter_checkpoint **owner)
{
    s_interpreter_checkpoint *checkpoint;
    size_t owner_index;
    int index;

    if(!owner || !(checkpoint = *owner))
    {
        return;
    }
    *owner = NULL;
    if(--checkpoint->references)
    {
        return;
    }
    if(checkpoint->owners)
    {
        for(owner_index = 0; owner_index < checkpoint->owner_count; ++owner_index)
        {
            s_interpreter_checkpoint_state *state = checkpoint->owners + owner_index;
            if(state->entries)
            {
                for(index = 0; index < state->instructions.size; ++index)
                {
                    free(state->entries[index].value.text);
                    free(state->entries[index].argument_references);
                }
            }
            free(state->entries);
        }
    }
    free(checkpoint->owners);
    free(checkpoint);
}

bool Interpreter_Checkpoint_Capture(s_interpreter_checkpoint **owner)
{
    s_interpreter_checkpoint *captured;
    const s_interpreter_checkpoint_registration *registration;
    size_t count = 0, owner_index = 0;
    const uint64_t string_lifetime = StrCache_GetLifetime();
    int index;

    if(!owner || !interpreter_checkpoint_idle() || !string_lifetime)
    {
        return false;
    }
    for(registration = interpreter_checkpoint_registry; registration; registration = registration->next)
    {
        if(!registration->compiled || !interpreter_checkpoint_owner_supported(registration->interpreter) ||
           count == SIZE_MAX / sizeof(s_interpreter_checkpoint_state))
        {
            return false;
        }
        ++count;
    }
    captured = (calloc)(1, sizeof(*captured));
    if(!captured)
    {
        return false;
    }
    captured->references = 1;
    captured->epoch = interpreter_checkpoint_epoch;
    captured->string_lifetime = string_lifetime;
    captured->owner_count = count;
    if(count)
    {
        captured->owners = (calloc)(count, sizeof(*captured->owners));
        if(!captured->owners)
        {
            goto failed;
        }
    }
    for(registration = interpreter_checkpoint_registry; registration; registration = registration->next, ++owner_index)
    {
        const Interpreter *interpreter = registration->interpreter;
        s_interpreter_checkpoint_state *state = captured->owners + owner_index;
        state->address = registration->interpreter;
        state->instructions = interpreter->theInstructionList;
        state->functions = interpreter->ptheFunctionList;
        state->main_entry = interpreter->pMainEntry;
        state->clear_entry = interpreter->pClearEntry;
        state->init_entry = interpreter->pInitEntry;
        state->has_immediate_code = interpreter->bHasImmediateCode;
        state->current_instruction = interpreter->pCurrentInstruction;
        state->current_call = interpreter->pCurrentCall;
        state->return_entry = interpreter->pReturnEntry;
        state->call_completed = interpreter->bCallCompleted;
        state->main_completed = interpreter->bMainCompleted;
        state->reset = interpreter->bReset;
        if(state->instructions.size)
        {
            state->entries = (calloc)((size_t)state->instructions.size, sizeof(*state->entries));
            if(!state->entries)
            {
                goto failed;
            }
        }
        for(index = 0; index < state->instructions.size; ++index)
        {
            s_interpreter_checkpoint_instruction *entry = state->entries + index;
            const Instruction *instruction = state->instructions.solidlist[index];
            entry->address = state->instructions.solidlist[index];
            entry->structure = *instruction;
            if(instruction->theVal)
            {
                if(captured->value_count == SIZE_MAX / sizeof(ScriptVariant) ||
                   !interpreter_checkpoint_copy_value(&entry->value, instruction->theVal))
                {
                    goto failed;
                }
                ++captured->value_count;
            }
            if(instruction->theRefList)
            {
                const List *arguments = instruction->theRefList;
                entry->arguments = *arguments;
                if(arguments->size)
                {
                    const size_t bytes = (size_t)arguments->size * sizeof(*arguments->solidlist);
                    entry->argument_references = (malloc)(bytes);
                    if(!entry->argument_references)
                    {
                        goto failed;
                    }
                    memcpy(entry->argument_references, arguments->solidlist, bytes);
                }
            }
            if(instruction->OpCode == CALL_NATIVE)
            {
                entry->native_call = *instruction->nativeCall;
            }
        }
    }
    Interpreter_Checkpoint_Free(owner);
    *owner = captured;
    return true;

failed:
    Interpreter_Checkpoint_Free(&captured);
    return false;
}

/*
 * Damon V. Caskey
 * 2026-12-02
 * Validate every owner and compiled reference before allocating replacement
 * values. The lifecycle gate precedes all saved pointer reads. Runtime values
 * and argument cursors may differ; instruction storage and borrow targets may
 * not. These checks do not turn arbitrary freed native pointers into safe data.
 */
static bool interpreter_checkpoint_validate(const s_interpreter_checkpoint *checkpoint)
{
    const s_interpreter_checkpoint_registration *registration;
    size_t owner_index = 0;
    int index;

    if(!checkpoint || !interpreter_checkpoint_idle() ||
       checkpoint->epoch != interpreter_checkpoint_epoch ||
       !checkpoint->string_lifetime || checkpoint->string_lifetime != StrCache_GetLifetime())
    {
        return false;
    }
    for(registration = interpreter_checkpoint_registry; registration; registration = registration->next, ++owner_index)
    {
        const s_interpreter_checkpoint_state *state;
        const Interpreter *interpreter = registration->interpreter;
        if(owner_index >= checkpoint->owner_count || !registration->compiled)
        {
            return false;
        }
        state = checkpoint->owners + owner_index;
        if(state->address != interpreter ||
           !interpreter_checkpoint_same_list(&interpreter->theInstructionList, &state->instructions) ||
           interpreter->ptheFunctionList != state->functions ||
           interpreter->pMainEntry != state->main_entry ||
           interpreter->pClearEntry != state->clear_entry ||
           interpreter->pInitEntry != state->init_entry ||
           interpreter->bHasImmediateCode != state->has_immediate_code ||
           interpreter->theDataStack.size || interpreter->theLabelStack.size || interpreter->paramList.size)
        {
            return false;
        }
        for(index = 0; index < state->instructions.size; ++index)
        {
            const s_interpreter_checkpoint_instruction *entry = state->entries + index;
            const Instruction *instruction = interpreter->theInstructionList.solidlist[index];
            if(instruction != entry->address ||
               memcmp(instruction, &entry->structure, sizeof(*instruction)) != 0)
            {
                return false;
            }
            /* Damon V. Caskey - 2026-12-02
             * Current slots and saved slots may refer to different entities.
             * Validate the saved creation stamp before preparing or committing
             * replacements, including when a current slot has become scalar. */
            if(instruction->theVal &&
               (!interpreter_checkpoint_value_supported(instruction->theVal) ||
                !ScriptVariant_ValidateEntityReference(&entry->value.value) ||
                (entry->value.value.vt == VT_PTR &&
                 !ScriptVariant_IsCheckpointSafeReference(&entry->value.value))))
            {
                return false;
            }
            if(instruction->theRefList)
            {
                const List *arguments = instruction->theRefList;
                if(!interpreter_checkpoint_same_list(arguments, &entry->arguments) ||
                   (arguments->size && memcmp(arguments->solidlist, entry->argument_references,
                       (size_t)arguments->size * sizeof(*arguments->solidlist)) != 0))
                {
                    return false;
                }
            }
            if(instruction->OpCode == CALL_NATIVE &&
               memcmp(instruction->nativeCall, &entry->native_call, sizeof(entry->native_call)) != 0)
            {
                return false;
            }
        }
    }
    return owner_index == checkpoint->owner_count;
}

/*
 * Damon V. Caskey
 * 2026-12-02
 * Preparation owns cache references while other components are still allowed
 * to fail. The saved layout stays alive through a small ownership count, so
 * releasing or replacing the public checkpoint cannot invalidate its plan.
 * Cache teardown has already destroyed its old entries: discarding that plan
 * must not collect the same integer handles from a later cache lifetime.
 */
void Interpreter_Checkpoint_Discard(s_interpreter_checkpoint_restore **owner)
{
    s_interpreter_checkpoint_restore *plan;
    size_t value_index;

    if(!owner || !(plan = *owner))
    {
        return;
    }
    *owner = NULL;
    if(plan->values && plan->checkpoint->string_lifetime == StrCache_GetLifetime())
    {
        for(value_index = 0; value_index < plan->checkpoint->value_count; ++value_index)
        {
            ScriptVariant_Clear(plan->values + value_index);
        }
    }
    free(plan->values);
    Interpreter_Checkpoint_Free(&plan->checkpoint);
    free(plan);
}

bool Interpreter_Checkpoint_Prepare(const s_interpreter_checkpoint *checkpoint,
    s_interpreter_checkpoint_restore **owner)
{
    s_interpreter_checkpoint_restore *plan;
    size_t owner_index, value_index = 0;
    int index;

    if(!owner || !interpreter_checkpoint_validate(checkpoint) ||
       checkpoint->references == SIZE_MAX)
    {
        return false;
    }
    plan = (calloc)(1, sizeof(*plan));
    if(!plan)
    {
        return false;
    }
    /* Only this ownership field is mutable; capture created the opaque object
     * in writable storage. Restore never changes its saved state or layout. */
    plan->checkpoint = (s_interpreter_checkpoint *)checkpoint;
    ++plan->checkpoint->references;
    if(checkpoint->value_count)
    {
        plan->values = (calloc)(checkpoint->value_count, sizeof(*plan->values));
        if(!plan->values)
        {
            goto failed;
        }
    }
    for(owner_index = 0; owner_index < checkpoint->owner_count; ++owner_index)
    {
        const s_interpreter_checkpoint_state *state = checkpoint->owners + owner_index;
        for(index = 0; index < state->instructions.size; ++index)
        {
            const s_interpreter_checkpoint_instruction *entry = state->entries + index;
            if(entry->structure.theVal)
            {
                ScriptVariant *destination = plan->values + value_index++;
                if(entry->value.value.vt == VT_STR)
                {
                    if(!ScriptVariant_TrySetString(destination, entry->value.text, entry->value.length))
                    {
                        goto failed;
                    }
                }
                else
                {
                    memcpy(destination, &entry->value.value, sizeof(*destination));
                }
            }
        }
    }

    Interpreter_Checkpoint_Discard(owner);
    *owner = plan;
    return true;

failed:
    Interpreter_Checkpoint_Discard(&plan);
    return false;
}

bool Interpreter_Checkpoint_Validate(const s_interpreter_checkpoint_restore *plan)
{
    return plan && interpreter_checkpoint_validate(plan->checkpoint);
}

void Interpreter_Checkpoint_Commit(s_interpreter_checkpoint_restore **owner)
{
    s_interpreter_checkpoint_restore *plan;
    const s_interpreter_checkpoint *checkpoint;
    size_t owner_index, value_index = 0;
    int index;

    if(!owner || !(plan = *owner))
    {
        return;
    }
    checkpoint = plan->checkpoint;

    /* The coordinator has validated every prepared component and kept the
     * engine idle since that final check. Do not add another fallible gate
     * after some other component may already have committed. Transfer owned
     * references into EXISTING slots, preserving all compiled borrow targets. */
    for(owner_index = 0; owner_index < checkpoint->owner_count; ++owner_index)
    {
        const s_interpreter_checkpoint_state *state = checkpoint->owners + owner_index;
        Interpreter *interpreter = state->address;
        for(index = 0; index < state->instructions.size; ++index)
        {
            const s_interpreter_checkpoint_instruction *entry = state->entries + index;
            if(entry->structure.theVal)
            {
                ScriptVariant *destination = entry->structure.theVal;
                ScriptVariant_Clear(destination);
                memcpy(destination, plan->values + value_index, sizeof(*destination));
                plan->values[value_index++].vt = VT_EMPTY;
            }
            if(entry->structure.theRefList)
            {
                entry->structure.theRefList->index = entry->arguments.index;
            }
        }
        interpreter->theInstructionList.index = state->instructions.index;
        interpreter->pCurrentInstruction = state->current_instruction;
        interpreter->pCurrentCall = state->current_call;
        interpreter->pReturnEntry = state->return_entry;
        interpreter->bCallCompleted = state->call_completed;
        interpreter->bMainCompleted = state->main_completed;
        interpreter->bReset = state->reset;
    }
    Interpreter_Checkpoint_Discard(owner);
}

bool Interpreter_Checkpoint_Restore(const s_interpreter_checkpoint *checkpoint)
{
    s_interpreter_checkpoint_restore *plan = NULL;

    if(!Interpreter_Checkpoint_Prepare(checkpoint, &plan))
    {
        return false;
    }
    if(!Interpreter_Checkpoint_Validate(plan))
    {
        Interpreter_Checkpoint_Discard(&plan);
        return false;
    }
    Interpreter_Checkpoint_Commit(&plan);
    return true;
}
