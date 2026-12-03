/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey - 2026-12-02
 * Allocation-free live owner inventory and monotonic reference identities.
 * Keep native lifetime validation independent of checkpoint reconstruction.
 */
#include "config.h"
#include "varlist_reference.h"

#include <stdint.h>

static uint64_t varlist_checkpoint_next_lifetime = UINT64_C(1);
static bool varlist_checkpoint_lifetime_exhausted;
static Varlist *varlist_checkpoint_registry;
static size_t varlist_checkpoint_registry_count;
static uint64_t varlist_checkpoint_registry_epoch = UINT64_C(1);

/*
 * Damon V. Caskey
 * 2026-12-02
 * Only initialized live owners join this intrusive inventory. Find an owner
 * by comparing addresses from the trusted chain before examining its link:
 * Varlist_Init also accepts freshly malloc'd, uninitialized outer storage.
 * Saved checkpoint addresses never become registry traversal starting points.
 */
static Varlist **varlist_checkpoint_registry_find(const Varlist *owner)
{
    Varlist **link = &varlist_checkpoint_registry;
    while(*link && *link != owner) link = &(*link)->checkpoint_next;
    return link;
}

static void varlist_checkpoint_registry_advance(void)
{
    if(varlist_checkpoint_registry_epoch)
        varlist_checkpoint_registry_epoch = varlist_checkpoint_registry_epoch == UINT64_MAX
            ? 0 : varlist_checkpoint_registry_epoch + UINT64_C(1);
}

uint64_t Varlist_Checkpoint_RegistryEpoch(void)
{
    return varlist_checkpoint_lifetime_exhausted ? 0 : varlist_checkpoint_registry_epoch;
}

size_t Varlist_Checkpoint_RegistryCount(void)
{
    return varlist_checkpoint_registry_count;
}

bool Varlist_Checkpoint_RegistryCopy(Varlist **owners, size_t count, uint64_t epoch)
{
    Varlist *owner;
    size_t index = 0;
    if(!epoch || epoch != Varlist_Checkpoint_RegistryEpoch() ||
       count != varlist_checkpoint_registry_count || (count && !owners))
        return false;
    for(owner = varlist_checkpoint_registry; owner; owner = owner->checkpoint_next)
    {
        if(index == count) return false;
        owners[index++] = owner;
    }
    return index == count;
}

void Varlist_Checkpoint_Register(Varlist *owner)
{
    if(!owner || *varlist_checkpoint_registry_find(owner)) return;
    if(varlist_checkpoint_registry_count == SIZE_MAX)
    {
        /* Do not publish an incomplete inventory as a complete checkpoint.
         * Ordinary owner use and teardown remain available after exhaustion. */
        varlist_checkpoint_registry_epoch = 0;
        return;
    }
    varlist_checkpoint_registry_advance();
    owner->checkpoint_next = varlist_checkpoint_registry;
    varlist_checkpoint_registry = owner;
    ++varlist_checkpoint_registry_count;
}

void Varlist_Checkpoint_Unregister(Varlist *owner)
{
    Varlist **link;
    if(!owner || !*(link = varlist_checkpoint_registry_find(owner))) return;
    varlist_checkpoint_registry_advance();
    *link = owner->checkpoint_next;
    owner->checkpoint_next = NULL;
    --varlist_checkpoint_registry_count;
}

/*
 * Damon V. Caskey
 * 2026-12-02
 * Cleanup changes contents within one owner lifetime. Clear followed by Init
 * starts another, even if an allocator returns the same address. Do not wrap
 * identity after exhaustion: ordinary variables still work, but checkpoint
 * work must fail closed rather than accept an old owner's state.
 */
void Varlist_Checkpoint_BeginLifetime(Varlist *varlist)
{
    if(!varlist)
    {
        return;
    }
    if(*varlist_checkpoint_registry_find(varlist))
        varlist_checkpoint_registry_advance();
    if(!varlist_checkpoint_next_lifetime)
    {
        varlist_checkpoint_lifetime_exhausted = true;
        varlist->checkpoint_lifetime = 0;
        return;
    }
    varlist->checkpoint_lifetime = varlist_checkpoint_next_lifetime;
    varlist_checkpoint_next_lifetime = varlist_checkpoint_next_lifetime == UINT64_MAX
        ? 0 : varlist_checkpoint_next_lifetime + 1;
}

bool Varlist_Checkpoint_LifetimesAvailable(void)
{
    return !varlist_checkpoint_lifetime_exhausted;
}

/*
 * Damon V. Caskey - 2026-12-02
 * Retained addresses never become traversal roots. Only the live registry
 * supplies dereferenceable owners, so a retired heap address cannot acquire
 * its replacement's identity through validation or checkpoint restoration.
 */
struct s_varlist *Varlist_ReferenceFind(const void *candidate)
{
    Varlist *owner;
    if(!candidate) return NULL;
    for(owner = varlist_checkpoint_registry; owner; owner = owner->checkpoint_next)
        if((const void *)owner == candidate) return owner;
    return NULL;
}

bool Varlist_ReferenceCapture(const void *candidate, s_varlist_reference *reference)
{
    const Varlist *owner;
    if(!reference || !(owner = Varlist_ReferenceFind(candidate)) ||
       !owner->checkpoint_lifetime)
        return false;
    reference->lifetime = owner->checkpoint_lifetime;
    return true;
}

struct s_varlist *Varlist_ReferenceResolve(const s_varlist_reference *reference)
{
    Varlist *owner;
    if(!reference || !reference->lifetime) return NULL;
    for(owner = varlist_checkpoint_registry; owner; owner = owner->checkpoint_next)
        if(owner->checkpoint_lifetime == reference->lifetime) return owner;
    return NULL;
}
