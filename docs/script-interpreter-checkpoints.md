# Native compiled interpreter checkpoints

Compiled script values can survive between invocations. `Interpreter_Reset()`
resets execution position and flags, while instruction-owned values remain in
memory. Restoring [variable containers](script-variable-checkpoints.md) alone
therefore cannot rewind every value that the next script invocation observes.

The native interpreter checkpoint captures those retained values across all
live compiled interpreter owners. This component is C-only. Recording,
playback, input repetition, and simulation ticks do not invoke it automatically.

## Why interpreter storage needs a separate checkpoint

Consider a script that retains a counter in a VM local:

```c
void main()
{
    void counter;
    if(isempty(counter)) counter = 0;
    counter++;
    /* Observe counter here. */
}
```

After its first invocation, the counter is `1`. Capturing only a `Varlist`,
running again, restoring that container, and running again produces `1, 2, 3`:
the counter's storage belongs to the compiled interpreter, outside the
container. Capturing the interpreter after the first invocation lets a native
caller run to `2`, restore, and run to `2` again.

Every lasting state owner used by a script still needs its own checkpoint.
This example isolates interpreter storage; restoring it does not also rewind
global variables, entity state, or random generators.

## Ownership and captured state

The checkpoint operates on the complete live interpreter registry. Each
`Interpreter_Init()` creates one registered owner. `Script_Copy()` shares the
existing interpreter, so copied script contexts do not create duplicate
captures. Imported scripts have their own interpreter owners and are included
once, even when several scripts import the same file or imports are transitive.

Imported functions execute through the caller's interpreter control flow while
using instruction storage owned by the import. Capturing only the caller's
instruction array would miss that state. Including every live owner also avoids
depending on the temporary import list discarded after compilation.

| State | Behavior |
| --- | --- |
| Instruction-owned values | Capture every `Instruction.theVal`, including retained locals, parameters, load results, call results, arithmetic results, and constants. |
| Numeric types | Preserve legacy integer, signed 64-bit integer, unsigned 64-bit integer, and decimal types exactly. |
| Strings | Own independent text bytes rather than string-cache references. Restore constructs cache-backed strings with the captured text. |
| Empty and null values | Preserve `VT_EMPTY` and typed null `VT_PTR` as distinct values. |
| Tagged entity references | Preserve the production-time pool slot, spawn incarnation and lifetime; require each saved and current reference to remain valid. |
| Tagged Varlist references | Preserve the original registered owner lifetime for retained array and variable-collection handles; pointed-to contents need separate container enrollment. |
| Call argument cursors | Preserve each argument list's stored index, including positions beyond the supplied argument count. |
| Execution control | Preserve the owner's runtime instruction/call/return pointers and execution flags at the accepted idle boundary. |

Restore changes values in their existing slots. It does not replace
`Instruction.theVal` addresses, instruction arrays, argument-reference tables,
or native-call descriptors. Compiled operand references and descriptors continue
pointing to the same storage after a successful restore. String-cache indices
and the addresses of the string bytes themselves are not stable.

## Comparisons independent of string-cache placement

The old fallback for comparisons between incompatible types compared the raw
`ScriptVariant` bytes. For a string and a number, those bytes include the
string-cache index. Recreating the same text during restore could therefore
change the result of an expression such as `"same text" < 63`.

Incompatible nonempty values now compare by their variant type tags rather
than their storage representation. Numeric types sort before pointers, which
sort before strings. Mixed-type equality is false and inequality is true;
strings are not implicitly converted to numbers. Comparisons between numeric
values follow the [numeric contract](script-numeric-contract.md), and
comparisons between strings keep their text rules. Empty-value rules are
unchanged. Opaque pointers support identity equality; ordering two references
is a numeric error. Tagged equality compares the reference kind and recorded
identity: entity slot/incarnation/lifetime or Varlist owner lifetime. Other
non-null pointers still prevent checkpoint capture.

This intentionally replaces allocator-dependent mixed-type ordering. Script
logic that needs a numeric interpretation of text must convert the value
explicitly instead of relying on its previous cache position.

## Native interface

Declarations are in `engine/source/scriptlib/InterpreterCheckpoint.h`:

```c
typedef struct s_interpreter_checkpoint s_interpreter_checkpoint;

bool Interpreter_Checkpoint_Capture(s_interpreter_checkpoint **owner);
bool Interpreter_Checkpoint_Restore(
    const s_interpreter_checkpoint *checkpoint);
void Interpreter_Checkpoint_Free(s_interpreter_checkpoint **owner);
```

Initialize the checkpoint owner to `NULL`. Capture builds an independent copy
of every registered owner's supported state before replacing an existing
checkpoint. Failed capture leaves the previous checkpoint and live interpreter
values unchanged.

```c
s_interpreter_checkpoint *checkpoint = NULL;

/* Engine-thread boundary: all script execution and callbacks have returned. */
if(Interpreter_Checkpoint_Capture(&checkpoint))
{
    /* Run work whose retained VM values belong to these compiled owners. */

    if(!Interpreter_Checkpoint_Restore(checkpoint))
    {
        /* Report incompatibility or allocation failure; VM values are unchanged. */
    }
}

Interpreter_Checkpoint_Free(&checkpoint);
```

Restore validates the captured owners and current values, then stages all
replacement values across the complete population. Only after every allocation
and validation succeeds does it commit the replacements in place. Failure
leaves live values, call cursors, and execution-control fields unchanged; no
earlier owner is partially restored when a later owner fails.

Staging strings may allocate or grow the string cache. Such growth preserves
existing live string values and references, but cache capacity and free-slot
ordering are not checkpoint state. Restoration can fail on allocation, so the
caller must check its result.

Free clears the checkpoint pointer and accepts a null owner or an already empty
owner slot. Its independent text ownership makes it safe after source
interpreters or the string cache have been destroyed. Successful restoration
does not consume the checkpoint; it remains reusable while compatible.

## Lifetime and execution boundaries

The registry's monotonic epoch changes whenever an interpreter is initialized,
cleared, parsed, or compiled. Restore requires the captured epoch to match
before it examines captured owner or slot pointers. Creating and then
destroying a temporary interpreter still invalidates an older checkpoint.
Reusing an owner address, recompiling identical text, or restoring the previous
number of owners cannot revive that checkpoint.

The whole population must be compiled successfully. Capturing an empty registry
is valid, while a live owner that has not completed compilation causes capture
to fail. Optional registry-allocation failure or epoch exhaustion disables
checkpoint operations without disabling ordinary script execution.

`StrCache_Clear()` invalidates existing interpreter checkpoints, including
numeric-only captures. Ordinary assignments, lazy string allocation, and string
cache growth preserve compatibility. Checkpoint text can still be freed after
the cache lifetime changes.

Capture and restore reject active interpreter evaluation globally. This covers
nested execution, imported calls, direct call evaluation, and the public
single-instruction entry point. `bReset` alone cannot establish that execution
has stopped: native code can change it while an evaluator remains active.

The caller must still provide an engine-thread idle boundary with no concurrent
script or compiler access, no outstanding callbacks, and no borrowed mutable
string views. The execution guard is not a synchronization primitive. Captured
execution-control fields do not make this a suspended-call or mid-instruction
resume API.

## Object-reference boundary

[Tagged entity references](entity-checkpoint-references.md) and
[tagged Varlist references](varlist-checkpoint-references.md) are supported in
every retained slot, including native results, parameters, locals and load
temporaries. Capture and restore require valid production-time identity.
Prepare and final validation check saved references as well as current values,
so clearing a current slot cannot revive a dead saved reference.

Other non-null `VT_PTR` values remain unsupported. Scripts can remain
checkpoint-ineligible after leaving a raw array address, script, screen, file
or borrowed callback pointer in a temporary, even if named variables are
scalar. Unknown kinds and malformed metadata are also rejected. Both native
dispatch paths reject stale tagged entity/Varlist arguments before calling
the target. Entity fields and array contents themselves are not restored by
the interpreter component; their corresponding owners must participate in
the coordinated checkpoint.

Numeric handles preserve their bits without gaining ownership of the resources
they identify. Restoring an RNG node ID, for example, does not recreate that
node or rewind its generator. Invalid variant types and invalid string
representations are also rejected.

## Relationship to recording and world restoration

[Variable containers](script-variable-checkpoints.md),
[RNG state](random-nodes.md), and
[input checkpoints](player-input.md) remain separate components. Script copies
share compiled values while retaining separate local variable containers, so
both ownership layers matter when replaying those scripts.

Calling several component restores in succession does not make the combined
operation atomic. One component can reject after another has already restored
its state. The [simulation checkpoint coordinator](simulation-checkpoints.md)
now prepares and validates input, [native entity state](native-entity-checkpoints.md),
[fixed-level gameplay values](native-world-checkpoints.md), automatically or explicitly enrolled
variable containers, every compiled interpreter and RNG
before committing any of them. Its
contract retains these reference, lifetime and idle-boundary restrictions.
General rollback still needs other object-reference policies, complete level
and world state, object creation/destruction, and policies for repeated external effects.

Controlled `OBORTICK` recordings remain input recordings. This component adds
no recording format, creator-facing checkpoint command, network protocol, or
full world replay API.

## Regression coverage

Run `bash tests/run_interpreter_checkpoint_tests.sh` for the focused native
suite. It exercises the real parser and interpreter, retained-value
continuation, shared script contexts and imports, exact value ownership,
transactional allocation failures, and lifecycle and execution rejection.

The existing `bash tests/run_varlist_checkpoint_tests.sh` remains relevant. Its
retained-counter case deliberately demonstrates the boundary of a container
checkpoint without an interpreter checkpoint.
