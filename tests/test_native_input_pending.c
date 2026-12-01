/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-11-30
 * Exercise production native-edge retention without SDL or engine globals.
 * Explicit refresh/opportunity boundaries model zero-tick updates, script
 * consumption, cancellation, and legacy recorder masks containing short taps.
 */
#include "native_input.h"

#include <assert.h>
#include <stdio.h>

static const uint64_t TEST_ATTACK = UINT64_C(1) << 0;
static const uint64_t TEST_JUMP = UINT64_C(1) << 1;
static const uint64_t TEST_HIGH = UINT64_C(1) << 63;

typedef enum e_fixture_limits
{
    TEST_SKIPPED_REFRESHES = 4,
    TEST_MASK_BITS = 64
} e_fixture_limits;

static unsigned checks;
#define CHECK(condition) do { ++checks; assert(condition); } while(0)

static void zero_tick_contract(void)
{
    s_native_input_pending pending = {0};
    uint64_t playkeys;
    int refresh;

    /* The key went down and up before collection completed. No held bit is
     * invented while the press waits for a scheduled native thinker. */
    playkeys = native_input_pending_refresh(&pending, 0, 0, TEST_ATTACK, 0, 1);
    native_input_pending_add_release(&pending, TEST_ATTACK, 0);
    CHECK(playkeys == TEST_ATTACK);
    CHECK(pending.press == TEST_ATTACK && pending.release == TEST_ATTACK);
    for(refresh = 0; refresh < TEST_SKIPPED_REFRESHES; ++refresh)
    {
        playkeys = native_input_pending_refresh(&pending, playkeys, 0, 0, 0, 1);
        CHECK(playkeys == TEST_ATTACK);
        CHECK(pending.press == TEST_ATTACK && pending.release == TEST_ATTACK);
    }

    playkeys = native_input_pending_finish(&pending, playkeys, 0);
    CHECK(playkeys == 0 && pending.press == 0 && pending.release == 0);
    playkeys = native_input_pending_refresh(&pending, playkeys, 0, 0, 0, 1);
    CHECK(playkeys == 0);
    CHECK(native_input_pending_finish(&pending, playkeys, 0) == 0);
    CHECK(pending.release == 0);
}

static void script_consumption_contract(void)
{
    s_native_input_pending pending = {0};
    uint64_t playkeys;

    playkeys = native_input_pending_refresh(&pending, 0,
        TEST_ATTACK | TEST_JUMP, TEST_ATTACK | TEST_JUMP, 0, 1);
    CHECK(playkeys == (TEST_ATTACK | TEST_JUMP));

    /* InputAll or a key script consumes Attack while leaving Jump pending.
     * The next refresh may observe Attack still held or already released. */
    playkeys &= ~TEST_ATTACK;
    playkeys = native_input_pending_refresh(&pending, playkeys,
        TEST_ATTACK, 0, 0, 1);
    CHECK(playkeys == TEST_JUMP && pending.press == TEST_JUMP);
    playkeys = native_input_pending_refresh(&pending, playkeys, 0, 0, 0, 1);
    CHECK(playkeys == TEST_JUMP);

    playkeys = 0;
    playkeys = native_input_pending_refresh(&pending, playkeys, 0, 0, 0, 1);
    CHECK(playkeys == 0 && pending.press == 0);

    /* Consumption does not suppress a genuinely new later press. */
    playkeys = native_input_pending_refresh(&pending, playkeys, 0,
        TEST_ATTACK, 0, 1);
    CHECK(playkeys == TEST_ATTACK && pending.press == TEST_ATTACK);
}

static void opportunity_contract(void)
{
    s_native_input_pending pending = {0};
    uint64_t playkeys;

    playkeys = native_input_pending_refresh(&pending, 0, TEST_JUMP,
        TEST_ATTACK | TEST_JUMP, 0, 1);
    native_input_pending_add_release(&pending, TEST_ATTACK, 0);
    CHECK(playkeys == (TEST_ATTACK | TEST_JUMP));

    /* Even if an animation refuses both actions, the released Attack pulse
     * ends after one opportunity. The held Jump retains legacy behavior. */
    playkeys = native_input_pending_finish(&pending, playkeys, TEST_JUMP);
    CHECK(playkeys == TEST_JUMP);
    CHECK(pending.press == 0 && pending.release == 0);
    playkeys = native_input_pending_finish(&pending, playkeys, TEST_JUMP);
    CHECK(playkeys == TEST_JUMP && pending.release == 0);

    /* Releasing Jump after its first opportunity cannot turn it into a new
     * buffered press, even if native code never consumed its held playkeys. */
    playkeys = native_input_pending_refresh(&pending, playkeys, 0, 0, 0, 1);
    native_input_pending_add_release(&pending, TEST_JUMP, 0);
    CHECK(playkeys == 0 && pending.press == 0);
    CHECK(pending.release == TEST_JUMP);
    CHECK(native_input_pending_finish(&pending, playkeys, 0) == 0);
    CHECK(pending.release == 0);
}

static void release_assignment_contract(void)
{
    s_native_input_pending pending = {0};
    uint64_t public_releasekeys = TEST_ATTACK;

    native_input_pending_add_release(&pending, public_releasekeys, 0);
    public_releasekeys = 0;
    native_input_pending_add_release(&pending, public_releasekeys, 0);
    CHECK(pending.release == TEST_ATTACK);

    /* An explicit script write of the already-visible zero still cancels
     * the older native release, unlike merely observing another refresh. */
    native_input_pending_set_release(&pending, public_releasekeys);
    CHECK(pending.release == 0);
    native_input_pending_add_release(&pending, TEST_ATTACK, 0);
    native_input_pending_add_release(&pending, TEST_JUMP, 0);
    CHECK(pending.release == (TEST_ATTACK | TEST_JUMP));
    native_input_pending_set_release(&pending, TEST_HIGH);
    CHECK(pending.release == TEST_HIGH);
    native_input_pending_add_release(&pending, TEST_JUMP, TEST_HIGH);
    CHECK(pending.release == TEST_JUMP);
}

static void disabled_and_cancellation_contract(void)
{
    s_native_input_pending pending = {0};
    uint64_t playkeys;

    playkeys = native_input_pending_refresh(&pending, 0, 0,
        TEST_ATTACK | TEST_JUMP, 0, 1);
    native_input_pending_add_release(&pending, TEST_ATTACK | TEST_JUMP, 0);
    playkeys = native_input_pending_refresh(&pending, playkeys, TEST_JUMP,
        TEST_ATTACK | TEST_HIGH, TEST_ATTACK, 1);
    CHECK(playkeys == (TEST_JUMP | TEST_HIGH));
    CHECK(pending.press == (TEST_JUMP | TEST_HIGH));
    CHECK(pending.release == TEST_JUMP);

    native_input_pending_cancel(&pending, TEST_JUMP);
    CHECK(pending.press == TEST_HIGH && pending.release == 0);
    CHECK(playkeys == (TEST_JUMP | TEST_HIGH));
    playkeys &= ~TEST_JUMP;

    /* reset_game/lifecycle fences retire old metadata and released playkeys.
     * Fresh unaffected-source edges enter separately after that fence. */
    playkeys = native_input_pending_finish(&pending, playkeys, 0);
    CHECK(playkeys == 0 && pending.press == 0 && pending.release == 0);
    playkeys = native_input_pending_refresh(&pending, playkeys, 0, TEST_ATTACK, 0, 1);
    CHECK(playkeys == TEST_ATTACK && pending.press == TEST_ATTACK);
}

static void retention_context_contract(void)
{
    s_native_input_pending pending = {0};
    uint64_t playkeys;

    playkeys = native_input_pending_refresh(&pending, 0, 0, TEST_ATTACK, 0, 1);
    native_input_pending_add_release(&pending, TEST_ATTACK, 0);
    playkeys = native_input_pending_refresh(&pending, playkeys, 0, TEST_JUMP, 0, 0);
    CHECK(playkeys == TEST_JUMP);
    CHECK(pending.press == 0 && pending.release == 0);

    /* The fresh menu/context pulse was offered once, but cannot become a
     * deferred gameplay action when retention is enabled again. */
    playkeys = native_input_pending_refresh(&pending, playkeys, 0, 0, 0, 1);
    CHECK(playkeys == 0 && pending.press == 0);
    playkeys = native_input_pending_refresh(&pending, TEST_ATTACK, TEST_ATTACK,
        TEST_JUMP, 0, 0);
    CHECK(playkeys == (TEST_ATTACK | TEST_JUMP));
    CHECK(pending.press == 0 && pending.release == 0);
}

static void recorder_seed_contract(void)
{
    s_native_input_pending pending = {0};
    const uint64_t recorded_playkeys = TEST_ATTACK | TEST_HIGH;
    const uint64_t recorded_held = 0;
    uint64_t playkeys;

    /* Each legacy record already carries authoritative playkeys. Seed those
     * values as presses even when the record has no final held key, such as
     * a later refresh still waiting for its first native opportunity. */
    playkeys = native_input_pending_refresh(&pending, recorded_playkeys,
        recorded_held, recorded_playkeys, 0, 1);
    CHECK(playkeys == recorded_playkeys && pending.press == recorded_playkeys);
    playkeys &= ~TEST_ATTACK;
    playkeys = native_input_pending_refresh(&pending, playkeys, 0, 0, 0, 1);
    CHECK(playkeys == TEST_HIGH && pending.press == TEST_HIGH);
    CHECK(native_input_pending_finish(&pending, playkeys, 0) == 0);
}

static void charge_metadata_contract(void)
{
    s_native_input_pending pending = {0};
    pending.charge_eligible = TEST_ATTACK | TEST_HIGH;
    CHECK(native_input_pending_refresh(&pending, TEST_ATTACK | TEST_HIGH,
        TEST_ATTACK | TEST_HIGH, 0, TEST_HIGH, 1) == TEST_ATTACK);
    CHECK(pending.charge_eligible == TEST_ATTACK);
    CHECK(native_input_pending_finish(&pending, TEST_ATTACK, TEST_ATTACK) == TEST_ATTACK);
    CHECK(pending.charge_eligible == TEST_ATTACK);
    CHECK(native_input_pending_finish(&pending, TEST_ATTACK, 0) == 0);
    CHECK(pending.charge_eligible == 0);
    pending.charge_eligible = TEST_ATTACK | TEST_HIGH;
    native_input_pending_cancel(&pending, TEST_ATTACK);
    CHECK(pending.charge_eligible == TEST_HIGH);
    CHECK(native_input_pending_refresh(&pending, TEST_HIGH, TEST_HIGH, 0, 0, 0) == TEST_HIGH);
    CHECK(pending.charge_eligible == 0);
}

static void full_mask_contract(void)
{
    unsigned bit;
    for(bit = 0; bit < TEST_MASK_BITS; ++bit)
    {
        const uint64_t flag = UINT64_C(1) << bit;
        s_native_input_pending pending = {0};
        uint64_t playkeys;
        playkeys = native_input_pending_refresh(&pending, 0, 0, flag, 0, 1);
        CHECK(playkeys == flag && pending.press == flag);
        native_input_pending_add_release(&pending, flag, 0);
        CHECK(pending.release == flag);
        playkeys = native_input_pending_refresh(&pending, 0, 0, 0, 0, 1);
        CHECK(playkeys == 0 && pending.press == 0);
        native_input_pending_set_release(&pending, 0);
        CHECK(pending.release == 0);
        playkeys = native_input_pending_refresh(&pending, 0, flag, flag, flag, 1);
        native_input_pending_add_release(&pending, flag, flag);
        CHECK(playkeys == 0 && pending.press == 0 && pending.release == 0);
    }
}

int main(void)
{
    zero_tick_contract();
    script_consumption_contract();
    opportunity_contract();
    release_assignment_contract();
    disabled_and_cancellation_contract();
    retention_context_contract();
    recorder_seed_contract();
    charge_metadata_contract();
    full_mask_contract();
    printf("native input pending: %u checks passed\n", checks);
    return 0;
}
