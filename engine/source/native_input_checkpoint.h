/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Own engine-native input together with the backend's applied checkpoint.
 * This C-only component is a foundation for coordinated world restoration.
 */
#ifndef OPENBOR_NATIVE_INPUT_CHECKPOINT_H
#define OPENBOR_NATIVE_INPUT_CHECKPOINT_H

typedef struct s_native_input_checkpoint s_native_input_checkpoint;

/* Initialize the owner pointer to NULL. Capture replaces an existing owner
 * only on success; restore leaves all live input intact on failure. Both
 * operations require an idle controlled live-input context, engine-owned
 * registrations, and no active update, script, legacy recorder, recording
 * observer or playback. No input is polled and no callbacks are invoked.
 *
 * The owner includes native masks, pending opportunities, command history,
 * hold bookkeeping, command expiration and the applied backend checkpoint.
 * Restore requires the original input/context lifetime and matching world
 * clock, level, player entities, facing and shared charge timer (stalltime).
 * It never rewinds those world values or changes source/timeline ownership.
 * Entity/script/RNG state and repeated-execution effects remain the caller's
 * responsibility. These guards do not certify a matching complete world.
 */
int native_input_checkpoint_capture(s_native_input_checkpoint **checkpoint);
int native_input_checkpoint_restore(const s_native_input_checkpoint *checkpoint);

/* Safe without a live engine context; accepts NULL and clears the owner. */
void native_input_checkpoint_free(s_native_input_checkpoint **checkpoint);

#endif
