/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Execution policy is independent of live/recorded source ownership. Repeat
 * historical input without polling devices or modifying forward source data.
 */
#ifndef OPENBOR_INPUT_EXECUTION_H
#define OPENBOR_INPUT_EXECUTION_H

struct s_playercontrols;

typedef enum e_input_execution_mode
{
    INPUT_EXECUTION_FORWARD,
    INPUT_EXECUTION_REPEAT
} e_input_execution_mode;

typedef int (*input_execution_callback)(void *context);

/* Execute synchronously in an idle controlled live context with no recorder
 * or playback attachment. The complete registered player/control layout is
 * borrowed until callback returns. Nested scopes and active dispatch fail.
 *
 * Logical input setters and supplied tick admission remain available. Host
 * effects, polling and forward-source changes do not occur in this scope.
 * Unsupported source/lifecycle operations latch failure. The return value is
 * true only when callback returns true and no operation violated the scope.
 * Every normal callback return leaves repeat mode, including failed work.
 *
 * Failure after callbacks began does not undo logical or script mutations.
 * The caller restores/discards that work. Entry/exit never restore the world,
 * synchronize SDL modes, reset input or change the forward timeline. The
 * caller supplies world state and policies for non-input execution effects.
 */
int control_input_run_repeat(struct s_playercontrols **controls, int count,
    input_execution_callback callback, void *context);

/* These queries never poll or change source ownership. Failure is local to
 * the currently executing repeat callback; ordinary execution reports zero.
 * Engine adapters may mark an unsupported operation without failing the
 * live source or leaving the repeated scope active after its callback ends.
 */
e_input_execution_mode control_input_execution_mode(void);
int control_input_execution_failed(void);
void control_input_execution_fail(void);

#endif
