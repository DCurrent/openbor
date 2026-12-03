/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey - 2026-12-02
 * Reference identity for an already registered variable owner. This header
 * deliberately needs neither ScriptVariant nor the full script configuration.
 */
#ifndef OPENBOR_VARLIST_REFERENCE_H
#define OPENBOR_VARLIST_REFERENCE_H

#include <stdbool.h>
#include <stdint.h>

struct s_varlist;

typedef struct s_varlist_reference
{
    uint64_t lifetime;
} s_varlist_reference;

/* Candidate addresses are compared with the trusted registry before they
 * are inspected. Capture never renews an identity; zero is never a lifetime.
 * Resolve returns only the current live owner of this exact lifetime. Find
 * supports legacy native handles without making them checkpoint-safe. */
bool Varlist_ReferenceCapture(const void *candidate, s_varlist_reference *reference);
struct s_varlist *Varlist_ReferenceResolve(const s_varlist_reference *reference);
struct s_varlist *Varlist_ReferenceFind(const void *candidate);

#endif
