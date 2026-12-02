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

/* Capture every live compiled storage owner once, including imports and
 * interpreters shared by Script_Copy(). Initialize the owner to NULL. */
bool Interpreter_Checkpoint_Capture(s_interpreter_checkpoint **owner);
bool Interpreter_Checkpoint_Restore(const s_interpreter_checkpoint *checkpoint);
void Interpreter_Checkpoint_Free(s_interpreter_checkpoint **owner);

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
