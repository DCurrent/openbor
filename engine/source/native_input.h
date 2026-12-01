/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-30
 * Retain admitted native edges until one native consumer opportunity. These
 * helpers have no device, script, clock, or simulation scheduling dependency.
 * The engine supplies those boundaries and keeps refresh-local script/history
 * edges separate from pending native releases.
 */
#ifndef OPENBOR_NATIVE_INPUT_H
#define OPENBOR_NATIVE_INPUT_H

#include <stdint.h>

typedef struct s_native_input_pending
{
    uint64_t press;
    uint64_t release;
    /* An accepted held action may keep charging across native opportunities.
     * Its eligibility is separate from any entity timer shared with scripts
     * or unrelated actions. The engine explicitly starts each eligible hold. */
    uint64_t charge_eligible;
} s_native_input_pending;

/* Pending press is permission to retain an existing playkeys bit, never a
 * saved value to inject again. Script/native consumption therefore remains
 * authoritative across refreshes which have no eligible native consumer.
 * Disabling retention ends the previous opportunity's metadata, but still
 * offers this refresh's fresh presses, including already released taps.
 */
static inline uint64_t native_input_pending_refresh(
    s_native_input_pending *pending, uint64_t playkeys, uint64_t held,
    uint64_t pressed, uint64_t disabled, int retain)
{
    pending->press &= playkeys & ~disabled;
    pending->release &= ~disabled;
    pending->charge_eligible &= ~disabled;
    if(!retain)
    {
        pending->press = 0;
        pending->release = 0;
        pending->charge_eligible = 0;
    }

    playkeys = ((playkeys & (held | pending->press)) | pressed) & ~disabled;
    if(retain) pending->press |= pressed & ~disabled;
    return playkeys;
}

/* Add only admitted refresh releases. Filtering the complete result also
 * retires a previously pending release when its action becomes disabled.
 */
static inline void native_input_pending_add_release(
    s_native_input_pending *pending, uint64_t released, uint64_t disabled)
{
    pending->release = (pending->release | released) & ~disabled;
}

/* Explicit script assignment replaces the native pending release value.
 * Writing zero is meaningful even when the current public releasekeys is
 * already zero: it cancels a release retained from an earlier refresh.
 */
static inline void native_input_pending_set_release(
    s_native_input_pending *pending, uint64_t released)
{
    pending->release = released;
}

/* Cancel metadata only. The caller owns public key masks and filters those
 * at its existing cancellation boundary before admitting fresh edges.
 */
static inline void native_input_pending_cancel(
    s_native_input_pending *pending, uint64_t cancelled)
{
    pending->press &= ~cancelled;
    pending->release &= ~cancelled;
    pending->charge_eligible &= ~cancelled;
}

/* One opportunity ends released pulses even when an animation declines an
 * action. Held playkeys remain subject to the existing native consumption.
 * Accepted charges remain eligible only while held. Context fences cancel
 * the metadata first when even an uninterrupted hold must start over.
 */
static inline uint64_t native_input_pending_finish(
    s_native_input_pending *pending, uint64_t playkeys, uint64_t held)
{
    pending->press = 0;
    pending->release = 0;
    pending->charge_eligible &= held;
    return playkeys & held;
}

#endif
