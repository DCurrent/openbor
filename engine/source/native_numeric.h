/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-03
 * Stack-owned execution scopes for native floating-point calculations.
 */
#ifndef NATIVE_NUMERIC_H
#define NATIVE_NUMERIC_H

#include <fenv.h>
#include <stdint.h>

enum
{
    NATIVE_NUMERIC_X87_ENVIRONMENT_BYTES = 28
};

typedef struct s_native_numeric_scope
{
    fenv_t saved_environment;
    uint64_t saved_control;
    uint64_t saved_status;
    unsigned char saved_x87_environment[NATIVE_NUMERIC_X87_ENVIRONMENT_BYTES];
    uint16_t saved_x87_control;
    int active;
} s_native_numeric_scope;

/*
 * Initialize each stack owner to {0}. Begin saves the calling thread's full
 * environment, then installs nearest/even rounding, gradual underflow, masked
 * exceptions and clear status flags. Failure leaves the owner inactive and
 * restores the caller's state. Beginning an already active owner is rejected.
 *
 * End checks that execution controls still match the profile, restores the
 * caller's exact environment even after control drift, then retires the owner.
 * It returns false for drift, restoration failure, or an inactive/null owner.
 * Raised status flags inside a valid scope are allowed and are discarded on
 * exit. Nested scopes must end in reverse order on their originating thread.
 * Ordinary float/double operations use their declared precision. The separate
 * x87 control word is pinned to its normal extended precision for library
 * internals; cross-platform long-double arithmetic is outside this contract.
 *
 * No global or thread-local scope state is retained. Do not copy an active
 * owner, abandon an ordinary returning path, or use a saved owner across threads.
 */
int native_numeric_scope_begin(s_native_numeric_scope *scope);
int native_numeric_scope_end(s_native_numeric_scope *scope);

/* Inspect controls without modifying them. Sticky exception flags are ignored. */
int native_numeric_is_controlled(void);

#endif
