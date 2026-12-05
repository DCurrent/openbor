# Script diagnostic profiler

The creator diagnostic profiler identifies uses of the ordinary script real
carrier. It is independent of the engine performance profiler. Enable it for
compatibility investigations, not normal play or performance measurements:
each instrumented use may write a separate log line.

## Authoring

In `data/script.txt`:

```text
profiler float_carrier
```

Tokens are ASCII case-insensitive. A directive replaces the entire mask;
multiple names are combined with bitwise OR. `none` contributes no bits, and
`all` selects all supported bits. Missing or unknown names reject the entire
directive with its file and physical line. The engine resets the mask before
loading script settings, including when a module has no script.txt.

| Token | Script constant | Value |
| --- | --- | --- |
| none | SCRIPT_PROFILER_NONE | 0 |
| float_carrier | SCRIPT_PROFILER_FLOAT_CARRIER | 1 << 0 |
| all | SCRIPT_PROFILER_ALL | All supported bits |

## Script access

```c
int flags = openborvariant("profiler");

changeopenborvariant("profiler",
    flags | openborconstant("SCRIPT_PROFILER_FLOAT_CARRIER"));

changeopenborvariant("profiler", openborconstant("SCRIPT_PROFILER_NONE"));
```

The getter returns a VT_INTEGER mask. The setter accepts signed or unsigned
integer carriers whose value is nonnegative and contains only supported bits.
It rejects strings, real carriers, negative values, and unknown bits before
changing state. Existing numeric system property indices are unchanged.

## Log semantics

```text
[script profiler] category=float_carrier script='calculator.c' operation='+' VT_DECIMAL=1.25 storage=binary64 bits=0x3ff4000000000000
```

The current branch still stores VT_DECIMAL as binary64. The category
float_carrier tracks uses of this default carrier ahead of the planned split.
When VT_DECIMAL becomes binary32, the same instrumented boundary can report
the original 32-bit encoding without changing authoring or script access.
The logger supports both encodings and never presents the legacy double
as a float. A log event alone does not imply loss of precision.

The instrumented paths include value copies, real publication, arithmetic,
comparisons, truth tests, unary signs, numeric native adapters, string views,
and arguments/results at both VM native dispatch paths. Exact values are also
logged. Internal copies can produce repeated records. The active interpreter
name is reported when available; native or compile-time events without an
active interpreter report <no active script>. Compiled operations do not
invent a source line. The log identifies actual uses at these boundaries,
not every C-level read of a union member. New direct native consumers should
retain these boundaries or explicitly use ScriptVariant_ProfileCarrier().

Formatting uses the integer-based canonical numeric text implementation.
Nonfinite payloads are reported without evaluating them. Recursive logging
is suppressed, and the diagnostic preserves errno and the caller's floating
environment. The profiler is synchronous and can substantially increase
runtime and log volume.

World checkpoints include the mask because scripts may read or modify it.
Restoration restores the flags as ordinary gameplay values, but does not
erase the log or replay diagnostics that occurred before the checkpoint.
Re-executing a tick can therefore produce duplicate log lines.

The portable regression fixture exercises accepted and rejected masks,
case-insensitive names, both storage widths, nested contexts, disabled
logging, recursion, signed zero, nonfinite bits and all four standard
rounding modes. The native world and coordinated checkpoint fixtures exercise
mask restoration.
