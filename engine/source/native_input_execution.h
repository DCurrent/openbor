/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Repeat one supplied input admission under an isolated input-effect policy.
 * World restoration and simulation advancement belong to the caller.
 */
#ifndef OPENBOR_NATIVE_INPUT_EXECUTION_H
#define OPENBOR_NATIVE_INPUT_EXECUTION_H

#include "input_timeline.h"

/* Run device hooks, native input/InputAll and key scripts in their ordinary
 * order, with the historical view's identities. Entry requires the engine's
 * idle checkpoint boundary and a matching world_time. The caller must have
 * restored the matching world and native/applied input before repeating.
 *
 * Only the input backend's effects are isolated. Forward source packets,
 * physical collection and host input modes remain untouched. This does not
 * advance the world, run entity thinking, render, or reconcile host modes.
 * Arbitrary script world/audio/file effects are not made repeatable here.
 *
 * Return true only after all input phases finish successfully. Every normal
 * return leaves the execution mode restored. Failure can follow partial
 * logical or script changes; the caller must restore or discard that work.
 */
int native_input_repeat_tick(const s_input_tick_view *view);

#endif
