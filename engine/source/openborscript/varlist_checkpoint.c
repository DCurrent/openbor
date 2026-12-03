/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-02
 * Restore owned variable values without copying external object graphs or
 * cached string handles. Staged reconstruction gives allocation failure a
 * recoverable result instead of partially replacing live script state.
 */
#include "config.h"

#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct s_varlist_checkpoint_value
{
    ScriptVariant value;
    char *text;
    size_t length;
} s_varlist_checkpoint_value;

typedef struct s_varlist_checkpoint_named
{
    char *name;
    s_varlist_checkpoint_value value;
} s_varlist_checkpoint_named;

struct s_varlist_checkpoint
{
    const Varlist *source;
    uint64_t varlist_lifetime;
    uint64_t string_lifetime;
    size_t indexed_count;
    size_t named_count;
    ptrdiff_t current_index;
    int list_index;
    s_varlist_checkpoint_value *indexed;
    s_varlist_checkpoint_named *named;
};

struct s_varlist_checkpoint_restore
{
    Varlist *destination;
    uint64_t varlist_lifetime;
    uint64_t string_lifetime;
    Varlist staged;
};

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

static bool varlist_checkpoint_value_supported(const ScriptVariant *value)
{
    ScriptVariantStringView view;

    if(!value || !ScriptVariant_ValidateEntityReference(value))
    {
        return false;
    }
    switch(value->vt)
    {
    case VT_EMPTY:
    case VT_INTEGER:
    case VT_INTEGER64:
    case VT_UINTEGER64:
    case VT_DECIMAL:
        return true;
    case VT_PTR:
        return ScriptVariant_IsCheckpointSafeReference(value);
    case VT_STR:
        return SUCCEEDED(ScriptVariant_GetStringView(value, NULL, 0, &view));
    default:
        return false;
    }
}

/* Inspect the authoritative linked nodes directly. Name lookups and the
 * usual List iteration helpers move its script-visible cursor. No read in
 * capture or validation is allowed to change the source's next observation. */
static bool varlist_checkpoint_inspect(const Varlist *source,
    size_t *indexed_count, size_t *named_count, ptrdiff_t *current_index)
{
    const List *list;
    const Node *node;
    const Node *previous = NULL;
    size_t index;

    if(!source || source->magic != varlist_magic || !source->checkpoint_lifetime ||
       !source->vars || source->vars[0].vt != VT_INTEGER || source->vars[0].lVal < 0 ||
       !(list = source->list) || list->size < 0 || list->solidlist)
    {
        return false;
    }
#ifdef DEBUG
    if(list->initdone != 1)
    {
        return false;
    }
#endif
    *indexed_count = (size_t)source->vars[0].lVal;
    *named_count = (size_t)list->size;
    *current_index = -1;
    if(*indexed_count > (SIZE_MAX / sizeof(*source->vars)) - 1 ||
       *indexed_count > SIZE_MAX / sizeof(s_varlist_checkpoint_value) ||
       *named_count > SIZE_MAX / sizeof(s_varlist_checkpoint_named))
    {
        return false;
    }
    for(index = 0; index < *indexed_count; ++index)
    {
        if(!varlist_checkpoint_value_supported(source->vars + index + 1))
        {
            return false;
        }
    }
    node = list->first;
    for(index = 0; index < *named_count; ++index)
    {
        if(!node || node->prev != previous || !node->name || !node->name[0] ||
           !varlist_checkpoint_value_supported(node->value))
        {
            return false;
        }
        if(node == list->current)
        {
            *current_index = (ptrdiff_t)index;
        }
        previous = node;
        node = node->next;
    }
    return !node && previous == list->last &&
        (!list->current || *current_index >= 0);
}

static bool varlist_checkpoint_copy_value(s_varlist_checkpoint_value *destination,
    const ScriptVariant *source)
{
    ScriptVariantStringView view;

    memcpy(&destination->value, source, sizeof(*source));
    if(source->vt != VT_STR)
    {
        return true;
    }
    if(FAILED(ScriptVariant_GetStringView(source, NULL, 0, &view)) ||
       view.length == SIZE_MAX)
    {
        return false;
    }
    destination->text = (malloc)(view.length + 1);
    if(!destination->text)
    {
        return false;
    }
    memcpy(destination->text, view.string, view.length);
    destination->text[view.length] = '\0';
    destination->length = view.length;
    /* The snapshot never owns a cache reference. Its type remains VT_STR,
     * while the independent bytes are sufficient after cache teardown. */
    destination->value.strVal = 0;
    return true;
}

void Varlist_Checkpoint_Free(s_varlist_checkpoint **owner)
{
    s_varlist_checkpoint *checkpoint;
    size_t index;

    if(!owner || !(checkpoint = *owner))
    {
        return;
    }
    if(checkpoint->indexed)
    {
        for(index = 0; index < checkpoint->indexed_count; ++index)
        {
            free(checkpoint->indexed[index].text);
        }
    }
    if(checkpoint->named)
    {
        for(index = 0; index < checkpoint->named_count; ++index)
        {
            free(checkpoint->named[index].name);
            free(checkpoint->named[index].value.text);
        }
    }
    free(checkpoint->indexed);
    free(checkpoint->named);
    free(checkpoint);
    *owner = NULL;
}

bool Varlist_Checkpoint_Capture(s_varlist_checkpoint **owner, const Varlist *source)
{
    s_varlist_checkpoint *captured;
    const Node *node;
    size_t indexed_count;
    size_t named_count;
    ptrdiff_t current_index;
    size_t index;
    size_t name_length;
    const uint64_t string_lifetime = StrCache_GetLifetime();

    if(!owner || varlist_checkpoint_lifetime_exhausted || !string_lifetime ||
       !varlist_checkpoint_inspect(source, &indexed_count, &named_count, &current_index))
    {
        return false;
    }
    /* Bypass terminating safealloc macros only for the explicitly checked
     * construction path. Existing variable setters keep their old policy. */
    captured = (calloc)(1, sizeof(*captured));
    if(!captured)
    {
        return false;
    }
    captured->source = source;
    captured->varlist_lifetime = source->checkpoint_lifetime;
    captured->string_lifetime = string_lifetime;
    captured->indexed_count = indexed_count;
    captured->named_count = named_count;
    captured->current_index = current_index;
    captured->list_index = source->list->index;
    if(indexed_count)
    {
        captured->indexed = (calloc)(indexed_count, sizeof(*captured->indexed));
        if(!captured->indexed)
        {
            goto failed;
        }
    }
    if(named_count)
    {
        captured->named = (calloc)(named_count, sizeof(*captured->named));
        if(!captured->named)
        {
            goto failed;
        }
    }
    for(index = 0; index < indexed_count; ++index)
    {
        if(!varlist_checkpoint_copy_value(captured->indexed + index, source->vars + index + 1))
        {
            goto failed;
        }
    }
    node = source->list->first;
    for(index = 0; index < named_count; ++index, node = node->next)
    {
        name_length = strlen(node->name);
        if(name_length == SIZE_MAX ||
           !(captured->named[index].name = (malloc)(name_length + 1)))
        {
            goto failed;
        }
        memcpy(captured->named[index].name, node->name, name_length + 1);
        if(!varlist_checkpoint_copy_value(&captured->named[index].value, node->value))
        {
            goto failed;
        }
    }

    /* The old owner is released only after its replacement is complete. */
    Varlist_Checkpoint_Free(owner);
    *owner = captured;
    return true;

failed:
    Varlist_Checkpoint_Free(&captured);
    return false;
}

static bool varlist_checkpoint_restore_value(ScriptVariant *destination,
    const s_varlist_checkpoint_value *source)
{
    /* Damon V. Caskey - 2026-12-02
     * Saved references retain their creation stamp. Looking up an address
     * here would silently turn a dead entity into its pooled replacement. */
    if(!ScriptVariant_ValidateEntityReference(&source->value) ||
       (source->value.vt == VT_PTR &&
        !ScriptVariant_IsCheckpointSafeReference(&source->value)))
    {
        return false;
    }
    if(source->value.vt == VT_STR)
    {
        return ScriptVariant_TrySetString(destination, source->text, source->length);
    }
    memcpy(destination, &source->value, sizeof(*destination));
    return true;
}

/* Staging can stop at any allocation. Clear only completed values, without
 * invoking Varlist lifecycle hooks or depending on a named cursor position. */
static void varlist_checkpoint_release_storage(Varlist *storage, bool release_values)
{
    Node *node;
    size_t index;

    if(storage->vars)
    {
        for(index = 1; release_values && index <= (size_t)storage->vars[0].lVal; ++index)
        {
            ScriptVariant_Clear(storage->vars + index);
        }
        free(storage->vars);
        storage->vars = NULL;
    }
    if(storage->list)
    {
        for(node = storage->list->first; node; node = node->next)
        {
            if(release_values)
            {
                ScriptVariant_Clear(node->value);
            }
            free(node->value);
        }
        List_Clear(storage->list);
        free(storage->list);
        storage->list = NULL;
    }
}

static bool varlist_checkpoint_validate_destination(const Varlist *destination,
    uint64_t varlist_lifetime, uint64_t string_lifetime)
{
    size_t indexed_count;
    size_t named_count;
    ptrdiff_t current_index;

    return destination && !varlist_checkpoint_lifetime_exhausted &&
        varlist_lifetime && string_lifetime && string_lifetime == StrCache_GetLifetime() &&
        varlist_lifetime == destination->checkpoint_lifetime &&
        varlist_checkpoint_inspect(destination, &indexed_count, &named_count, &current_index);
}

/*
 * Damon V. Caskey
 * 2026-12-02
 * Plans keep replacement storage private until every coordinated component
 * can commit. Discard needs neither the original checkpoint nor its live
 * destination. After cache teardown, its string handles have already been
 * retired and must not collect unrelated entries in the replacement cache.
 */
void Varlist_Checkpoint_Discard(s_varlist_checkpoint_restore **owner)
{
    s_varlist_checkpoint_restore *plan;

    if(!owner || !(plan = *owner))
    {
        return;
    }
    *owner = NULL;
    varlist_checkpoint_release_storage(&plan->staged,
        plan->string_lifetime == StrCache_GetLifetime());
    free(plan);
}

bool Varlist_Checkpoint_Prepare(const s_varlist_checkpoint *checkpoint,
    Varlist *destination, s_varlist_checkpoint_restore **owner)
{
    s_varlist_checkpoint_restore *plan;
    Varlist *staged;
    ScriptVariant *value;
    Node *current = NULL;
    size_t index;

    if(!owner || !checkpoint || checkpoint->source != destination ||
       !varlist_checkpoint_validate_destination(destination,
           checkpoint->varlist_lifetime, checkpoint->string_lifetime))
    {
        return false;
    }
    plan = (calloc)(1, sizeof(*plan));
    if(!plan)
    {
        return false;
    }
    plan->destination = destination;
    plan->varlist_lifetime = checkpoint->varlist_lifetime;
    plan->string_lifetime = checkpoint->string_lifetime;
    staged = &plan->staged;
    staged->magic = varlist_magic;
    staged->checkpoint_lifetime = checkpoint->varlist_lifetime;
    staged->list = (calloc)(1, sizeof(*staged->list));
    if(!staged->list)
    {
        goto failed;
    }
    List_Init(staged->list);
    staged->vars = (calloc)(checkpoint->indexed_count + 1, sizeof(*staged->vars));
    if(!staged->vars)
    {
        goto failed;
    }
    staged->vars[0].vt = VT_INTEGER;
    staged->vars[0].lVal = (LONG)checkpoint->indexed_count;
    for(index = 0; index < checkpoint->indexed_count; ++index)
    {
        if(!varlist_checkpoint_restore_value(staged->vars + index + 1,
            checkpoint->indexed + index))
        {
            goto failed;
        }
    }
    for(index = 0; index < checkpoint->named_count; ++index)
    {
        value = (calloc)(1, sizeof(*value));
        if(!value)
        {
            goto failed;
        }
        if(!varlist_checkpoint_restore_value(value, &checkpoint->named[index].value) ||
           !List_TryInsertAfter(staged->list, value, checkpoint->named[index].name))
        {
            ScriptVariant_Clear(value);
            free(value);
            goto failed;
        }
        if((ptrdiff_t)index == checkpoint->current_index)
        {
            current = staged->list->current;
        }
    }
    staged->list->current = current;
    staged->list->index = checkpoint->list_index;

    Varlist_Checkpoint_Discard(owner);
    *owner = plan;
    return true;

failed:
    Varlist_Checkpoint_Discard(&plan);
    return false;
}

bool Varlist_Checkpoint_Validate(const s_varlist_checkpoint_restore *plan)
{
    size_t indexed_count, named_count;
    ptrdiff_t current_index;

    /* Damon V. Caskey - 2026-12-02
     * Preparation can outlive a referenced entity even when the destination
     * now holds only scalars. Check both sets before any component commits. */
    return plan && varlist_checkpoint_validate_destination(plan->destination,
        plan->varlist_lifetime, plan->string_lifetime) &&
        varlist_checkpoint_inspect(&plan->staged,
            &indexed_count, &named_count, &current_index);
}

void Varlist_Checkpoint_Commit(s_varlist_checkpoint_restore **owner)
{
    s_varlist_checkpoint_restore *plan;
    Varlist previous;

    if(!owner || !(plan = *owner))
    {
        return;
    }

    /* Every component has passed final validation, and the caller preserves
     * that idle boundary until all commits finish. Publish complete storage
     * without allocating, validating again, or exposing a partial restore. */
    previous = *plan->destination;
    plan->destination->list = plan->staged.list;
    plan->destination->vars = plan->staged.vars;
    plan->staged.list = NULL;
    plan->staged.vars = NULL;
    varlist_checkpoint_release_storage(&previous, true);
    Varlist_Checkpoint_Discard(owner);
}

bool Varlist_Checkpoint_Restore(const s_varlist_checkpoint *checkpoint, Varlist *destination)
{
    s_varlist_checkpoint_restore *plan = NULL;

    if(!Varlist_Checkpoint_Prepare(checkpoint, destination, &plan))
    {
        return false;
    }
    if(!Varlist_Checkpoint_Validate(plan))
    {
        Varlist_Checkpoint_Discard(&plan);
        return false;
    }
    Varlist_Checkpoint_Commit(&plan);
    return true;
}
