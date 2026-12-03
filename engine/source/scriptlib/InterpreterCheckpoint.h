/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Native, idle-boundary ownership for retained compiled interpreter values.
 */
#ifndef INTERPRETER_CHECKPOINT_H
#define INTERPRETER_CHECKPOINT_H

#include "Interpreter.h"

typedef struct s_interpreter_checkpoint s_interpreter_checkpoint;
typedef struct s_interpreter_checkpoint_restore s_interpreter_checkpoint_restore;

/* Capture every live compiled storage owner once, including imports and
 * interpreters shared by Script_Copy(). Initialize the owner to NULL. Tagged
 * entity values must retain their original active incarnation/lifetime;
 * tagged Varlist values must retain their original registered owner lifetime.
 * Saved, current and staged references are validated. Referenced entity fields
 * and container contents require separate component enrollment. Other non-NULL
 * pointer values remain unsupported. */
bool Interpreter_Checkpoint_Capture(s_interpreter_checkpoint **owner);
bool Interpreter_Checkpoint_Restore(const s_interpreter_checkpoint *checkpoint);
void Interpreter_Checkpoint_Free(s_interpreter_checkpoint **owner);

/* Damon V. Caskey - 2026-12-02
 * Prepare owns replacement values without publishing them, and retains the
 * immutable checkpoint independently of its public owner. Initialize each
 * plan owner to NULL; failed preparation preserves an existing plan.
 *
 * Validate every component immediately before the first coordinated commit.
 * Keep the engine idle, with no mutation or callbacks between that validation
 * and all commits. Commit then transfers prepared values without allocation
 * or failure. Commit and Discard both consume and clear their plan owner;
 * Discard remains safe after interpreter or string-cache teardown. */
bool Interpreter_Checkpoint_Prepare(const s_interpreter_checkpoint *checkpoint,
    s_interpreter_checkpoint_restore **owner);
bool Interpreter_Checkpoint_Validate(const s_interpreter_checkpoint_restore *plan);
void Interpreter_Checkpoint_Commit(s_interpreter_checkpoint_restore **owner);
void Interpreter_Checkpoint_Discard(s_interpreter_checkpoint_restore **owner);

/* Interpreter lifecycle integration, not module-facing script functions.
 * Only Interpreter.c calls these hooks. Registry records live outside the
 * Interpreter because nested Script_Execute() can save/restore that struct. */
void Interpreter_Checkpoint_Register(Interpreter *interpreter);
void Interpreter_Checkpoint_Unregister(Interpreter *interpreter);
void Interpreter_Checkpoint_InvalidateCode(Interpreter *interpreter);
void Interpreter_Checkpoint_MarkCompiled(Interpreter *interpreter, bool compiled);
void Interpreter_Checkpoint_EnterExecution(void);
void Interpreter_Checkpoint_LeaveExecution(void);

#endif
