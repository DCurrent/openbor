# Native numerical execution and storage contract

Authoritative fractional game state uses IEEE binary64 through the fixed
`simulation_real_t` type in `engine/source/simulation_types.h`. Script decimals,
entity motion and terrain queries therefore retain the same representation.
Native C calculations execute inside a defined floating-point profile. Compact
presentation properties retain a separate binary32 conversion contract.

This is one requirement for repeatable simulation. It does not certify complete
cross-platform rollback. Host math-library functions, unchecked legacy numeric
domains, state ownership and external effects still need their own contracts.

## Authoritative binary64 state

`simulation_real_t` is always `double`, with compile-time checks for the
supported binary64 representation. Precision is not a platform or module
option. Script `VT_DECIMAL` remains the one ordinary floating-point carrier;
this migration introduces no script binary32 type or declaration enforcement.

The migration covers entity position, velocity, movement accumulators,
base/support heights, model movement and combat factors, attack/projectile
vectors, native spawn coordinates, platform coordinates, hole/wall geometry,
basemap samples, AI/pathfinding coordinates, and world scrolling state. Their
connected parameters, temporary values, allocation strides and checkpoint
images use the same representation. Enhanced frame-delay calculations now use
binary64 instead of platform-dependent `long double`, retaining their existing
behavior flags, caps and finite integer result domain.

Terrain movement computes one binary64 endpoint for support queries, retained
entity coordinates and event paths. Ordinary binary64 coordinate rounding is
still accounted for when deciding whether a requested move was blocked. The
former extra binary32 rounding step is gone.

Mapped simulation decimal fields carry `PROPERTY_ACCESS_CONFIG_BINARY64` in
their native property metadata. Reads copy all eight representation bytes,
including signed zero, subnormals and nonfinite encodings, without evaluating
them. Writes promote integer inputs to the existing script decimal carrier,
reject nonfinite values, then copy the binary64 representation. Validation
precedes both the write and checkpoint resource notification. Finite values
above `FLT_MAX` no longer fail merely because of the previous storage width.
Storage acceptance does not establish every subsequent physics consumer's
valid numerical domain.

The legacy `changeentityproperty()` position, `x`, `z`, `a`/`y` and velocity
branches stage binary64 representations before publication. Position and
velocity keep their argument order **x, z, y**. Omitted components keep their
prior values; an invalid later component cannot partly update the vector.
`tossentity()` similarly stages height and lateral speeds before modifying
velocity or invoking native toss. Omitted toss numbers retain positive zero.
Invalid types return failure with a diagnostic; nonfinite inputs use the
existing numeric-error path before mutation.

Existing script axis functions whose names end in `_float_property` retain
those public names. Their native principal and lateral axis objects now use
binary64. CPU layer ratio vectors share that axis representation; GPU vertex
buffers, drawmethod presentation fields, music fades and video scaling retain
their existing storage formats.

### Authoring and native fractional RNG

The historical `getValidFloat()` authoring helper now parses numeric text
directly through the deterministic binary64 parser. Complete numeric grammar
is required; a numeric prefix followed by garbage is rejected. Diagnostics
identify the source file, command, argument and parser reason before shutdown.
Missing or empty optional arguments still yield zero. A trailing `%` retains
percentage scaling by binary64 `100.0`. No host `atof()` or intermediate
binary32 value participates.

Native `randf()` retains the gameplay generator, one-draw behavior and
ten-thousand-bucket selection. It now forms a binary64 fraction by dividing the
selected bucket by `10000.0`, then multiplies by the requested endpoint. This
order avoids overflowing a reciprocal for tiny finite endpoints. A zero
endpoint still consumes no draw. Fractional results change from the previous
binary32 calculation, while the underlying integer RNG sequence is unchanged.

### Layout and compatibility

Widened native structures and retained checkpoint images consume more memory.
Waypoints and basemap samples allocate by their actual element type. Basemap
regeneration validates grid dimensions and coordinate bounds, checks allocation
products, and stages correctly sized replacement storage before retiring the
resource generation or publishing it. Empty grids and one-column grids have
defined behavior.

Removing binary32 rounding changes simulation results. Input recordings do not
encode native structure layouts, but identical input alone does not promise
identical outcomes across different engine numerical contracts. Native
checkpoints remain in-process owners for their original build and lifetimes;
they are not a portable serialization format.

## Execution profile

Supported builds use 64-bit x86 or ARM64 with IEEE binary32 `float`, IEEE
binary64 `double`, and `FLT_EVAL_METHOD == 0`. Ordinary `float` and `double`
expressions therefore use their declared evaluation formats rather than an
extended intermediate format.

| Setting | Required behavior |
| --- | --- |
| Rounding | Nearest representable value; exact halfway cases choose an even low significand bit. |
| Subnormal input | Preserve the value. Disable denormals-are-zero and equivalent input flushing. |
| Subnormal result | Gradual underflow; a sufficiently small result may round to signed zero. |
| Hardware exception traps | Masked while engine work runs. Arithmetic may set sticky status flags. |
| Implicit fused multiply-add | Disabled. Written multiplication followed by addition remains two rounded operations. |
| Algebraic reassociation and fast math | Disabled. Retain signed zero and nonfinite-value checks. |
| Caller environment | Save on entry and restore on every ordinary return, including rejected execution. |

The profile does not convert every native arithmetic fault into a script numeric
error. Native division by zero, overflow and invalid operations retain their
existing masked IEEE behavior unless their owning API explicitly validates the
operation. Their status flags alone do not reject a scope. Exact NaN payload
propagation through arbitrary native arithmetic is outside this contract.

The x86 implementation controls MXCSR and the x87 environment. SSE2 evaluates
ordinary binary32/binary64 expressions; the x87 precision setting is pinned to
its normal 64-bit extended precision so inherited caller settings cannot affect
incidental x87 work. This does not establish a portable `long double` contract.
The ARM64 implementation controls FPCR/FPSR, including ordinary and alternate
subnormal-flush controls, default-NaN mode and hardware trap enables.

## Scope ownership and entry points

`engine/source/native_numeric.h` provides stack-owned scopes:

```c
s_native_numeric_scope numeric_scope = {0};

if(!native_numeric_scope_begin(&numeric_scope))
{
    return E_FAIL;
}

/* Run native work while the controlled environment is installed. */

if(!native_numeric_scope_end(&numeric_scope))
{
    return E_FAIL;
}
```

Each owner begins inactive. Beginning an active owner, ending an inactive
owner, or passing a null owner rejects. Nested scopes save and restore their
immediate caller's environment. Scopes contain no allocation, registry,
thread-local depth counter or process-global nesting state.

The engine owns scopes at these execution boundaries:

- `openborMain()`, including startup, model/level loading and world setup.
- `update()`, including the mixed frame's input, simulation and presentation.
- The forward tick adapter, covering input admission and native world work.
- `native_input_repeat_tick()`, which bypasses the mixed update loop.
- `Interpreter_EvaluateImmediate()`, `Interpreter_EvaluateCall()`,
  `Interpreter_Call()` and `Interpreter_EvalInstruction()`.

Per-opcode execution does not save and restore the hardware environment.
Native callbacks instead receive lightweight control checks before and after
dispatch. Both the optimized native-call path and the legacy dispatch path
require the profile. Changed rounding, flushing, precision or trap controls
produce `E_FAIL` with a diagnostic before the VM executes another instruction.
Immediate-initializer failure also prevents `main()` from running.

Scope ending validates controls and always attempts caller restoration. It
restores the saved environment rather than merging exceptions raised during
engine work into the caller's flags. Changed controls cannot certify work
already performed by the offending callback. Ordinary engine execution follows
its existing fatal/error path; these scopes are not a transaction that undoes
callback side effects.

Execution controls belong to the current thread. New simulation workers and
external native entry points must establish their own scopes. Native extensions
must preserve the profile throughout their work. Temporarily changing it,
computing state and changing it back violates the contract even though an exit
check cannot detect that history. Nonlocal jumps must not abandon an active
scope when execution is expected to continue; process shutdown needs no
environment recovery.

## Deterministic binary32 storage

`engine/source/scriptlib/NativeFloat.c` converts raw IEEE encodings with fixed
unsigned integer operations. Neither host rounding modes, flush controls,
hardware NaN evaluation nor the C implementation's narrowing cast selects the
result. The core leaves the caller's floating controls and flags unchanged.

| Boundary | Defined result |
| --- | --- |
| Finite binary64 to binary32 | Nearest, ties to even; one rounding at the binary32 scale. |
| Tiny finite value | Preserve representable subnormals; underflow to zero retains the sign. |
| Exact magnitude greater than `FLT_MAX` | Reject before rounding, even when ordinary hardware would round back to `FLT_MAX`. |
| NaN or infinity written to a native float field | Reject before modifying the field. |
| Finite binary32 to binary64 | Exact widening, including signed zeros and all subnormals. |
| Infinity read from a native float field | Preserve its sign and infinity encoding. |
| NaN read from a native float field | Preserve sign and all fraction/payload bits, including quiet/signaling status, without evaluating the NaN. |

`NativeFloat_Narrow()` returns a named status and leaves its output unchanged
on rejection. Null output is an invalid argument before value classification.
`NativeFloat_Widen()` accepts every binary32 encoding. Callers use `memcpy` at
floating storage boundaries so unaligned fields and signaling NaNs do not
require a floating-point load/conversion.

Mapped `VT_DECIMAL` properties without the binary64 storage flag use this core
for their retained binary32 presentation reads and writes.
Integer inputs retain their existing two-stage promotion: the script integer
first becomes a nearest/even binary64 value, then that value narrows to
binary32. Direct integer-to-binary32 rounding would change some existing large
integer results, so this contract does not substitute it.

Conversion validation precedes both the native field write and any checkpoint
resource notification. Rejection cannot partly write a field, overwrite its
neighbors or advance a resource generation for an attempted write.

## Compiler and platform requirements

CMake and Android builds apply these options after ordinary compilation flags:

```text
-fno-fast-math -ffp-contract=off -frounding-math -ftrapping-math
```

CMake rejects a compiler that does not support the requested profile. Link
configuration also disables fast-math startup behavior. Source checks require
the supported IEEE formats and reject incompatible fast-math evaluation.

ARM64 Clang gained strict floating-point support in LLVM 16. The Android build
therefore pins NDK **26.3.11579264** (r26d, Clang 17), replacing the previous
Clang 9 toolchain. Gradle, the standalone Android build script and CI use the
same NDK version. Prebuilt third-party libraries remain outside the compiler
policy applied to engine sources. Bundled static PNG, Ogg, Vorbis and VPX
implementations link as private symbols inside `libopenbor.so`; SDL and the
native entry interface remain shared-library interfaces.

Relevant compiler and architecture definitions:

- [GCC optimization options](https://gcc.gnu.org/onlinedocs/gcc/Optimize-Options.html)
- [Clang floating-point controls](https://clang.llvm.org/docs/UsersManual.html#controlling-floating-point-behavior)
- [LLVM 16 ARM64 strict floating-point support](https://developer.arm.com/community/arm-community-blogs/b/tools-software-ides-blog/posts/whats-new-in-llvm-16)
- [ARM64 FPCR register](https://support.arm.com/documentation/ddi0601/2023-12/AArch64-Registers/FPCR--Floating-point-Control-Register)
- [Android NDK r26 changes](https://github.com/android/ndk/wiki/Changelog-r26)

## Verification and remaining work

Run the portable profile and encoding suites:

```sh
bash tests/run_native_numeric_tests.sh
bash tests/run_native_float_tests.sh
python3 tests/generate_native_float_vectors.py --check
```

Run `bash tests/run_simulation_real_tests.sh` for native binary64 authoring,
basemap generation/resizing and enhanced frame-delay regression coverage.
Property, entity/world checkpoint, movement/gravity and meshmap event fixtures
also exercise fractions below binary32 resolution, including movement around
world coordinates of `16777216`. Property tests preserve exact low bits under
hostile floating-point environments and check unchanged state on rejection.

The encoding oracle uses exact integer/rational calculations independent of
the production conversion algorithm. It covers halfway neighbors, normal and
subnormal boundaries, signed zero, finite-range rejection, NaN payload mapping
and unchanged rejected outputs. Conversion and mapped-property tests repeat
under hostile host rounding/flush modes and inspect controls and sticky flags.

The execution suite checks native binary32/binary64 operations, separate
multiplication/addition rounding, scope nesting, caller state restoration and
rejected control drift. VM and input-tick regressions verify actual production
entry points and callback failure propagation. Run
`bash tests/run_legacy_native_float_tests.sh` for the staged position, velocity
and toss conversion cases, including unchanged-state checks at fatal rejection.
The portable profile and raw
conversion suites run on Windows, Linux and macOS CI; Android compiles the
actual ARM64 implementation.

Remaining requirements include portable semantics for `sqrt`, `pow` and
continuous trigonometry; auditing legacy native narrowing and signed integer
arithmetic; validating deterministic asset-derived inputs; and comparing
complete repeated world ticks across targets. Native overflow/nonfinite-domain
policy, dynamic entity/container lifetime restoration and external-effect
suppression also remain separate from this execution profile.

See the [script numeric contract](script-numeric-contract.md) for the
integer-only script operator/conversion rules, and
[coordinated checkpoints](simulation-checkpoints.md) for current restoration
ownership and fixed-world restrictions.
