# Script numeric operations and conversions

Script arithmetic uses explicit numeric carriers with fixed widths. Defined
integer operations follow C's promotion and conversion rules for those
carriers. Operations that would require undefined C arithmetic stop execution
with a numeric error before the invalid operation occurs.

This contract concerns runtime values and native conversion boundaries. It
does not introduce C declaration enforcement into the script compiler, make
every native function identical to a C standard-library function, or establish
complete cross-platform replay determinism.

## Runtime carriers

| Variant type | Representation |
| --- | --- |
| `VT_INTEGER` | Signed 32-bit integer. The engine's `LONG` is `int32_t`, regardless of the host's `long` width. |
| `VT_INTEGER64` | Signed 64-bit integer. |
| `VT_UINTEGER64` | Unsigned 64-bit integer. |
| `VT_DECIMAL` | `double`. |

The current value's variant tag determines the arithmetic carrier. Native
conversion and result helpers can deliberately choose a different carrier
where their API specifies it. Compiled script variable declarations do not
add a separate retained destination type to every assignment.

Integer literals select carriers as follows; suffixes are case-insensitive:

| Literal form | Carrier selection |
| --- | --- |
| Unsuffixed integer | Preserve the existing smallest-fitting choice: signed 32-bit, signed 64-bit, then unsigned 64-bit for larger positive values. |
| `L` or `LL`, without `U` | Signed 64-bit, even for small values. Reject a value outside its signed range. |
| Any supported suffix containing `U` | Unsigned 64-bit, including small values and unary-negative values converted modulo `2^64`. |

OpenBOR has no separate unsigned 32-bit carrier. This suffix policy describes
the supported script types and does not imply a complete C declaration or
literal-type system.

Malformed or oversized numeric tokens fail parsing with a diagnostic. Hard
lexical failures terminate tokenization and error recovery; they are not
retried indefinitely or allowed to reuse the previous lookahead token.

## Preprocessor integer expressions

`#if` and `#elif` expressions use fixed signed 64-bit and unsigned 64-bit
carriers, following C's preprocessing `intmax_t`/`uintmax_t` model. This is
separate from the runtime's signed 32-bit carrier for small unsuffixed literals.

Preprocessor literals accept C octal, decimal, and hexadecimal integer forms
with validated suffixes. Unsuffixed decimal literals must fit signed 64-bit;
octal and hexadecimal literals can select unsigned 64-bit when needed.
`U` selects unsigned 64-bit. `L` and `LL` do not enlarge the preprocessing
carrier beyond 64 bits.

Preprocessor arithmetic applies unsigned wrapping, usual signed/unsigned
conversions, checked signed operations and shifts, arithmetic signed right
shift, and short-circuit `&&`/`||`. Numeric faults report a preprocessor numeric
error and enter the engine shutdown path before the invalid operation.

Literal syntax is validated throughout an expression, including an operand
whose evaluation will be skipped by short-circuit logic. Entire conditional
directives excluded by the existing `#if`/`#elif` control flow retain their
established skipping behavior.

## Creator conversion function

`convert(value, type)` selects an explicit result carrier. Pass one of the
exported constants `VT_INTEGER`, `VT_INTEGER64`, `VT_UINTEGER64`, or
`VT_DECIMAL` as the target. Numeric inputs follow the conversion rules below;
string inputs use the complete-input text parsers. Unsupported source or
target types and rejected narrowing report a script error and stop execution.

```c
void wide = convert(2147483647, openborconstant("VT_INTEGER64"));
wide += 1; // Signed 64-bit addition: 2147483648.

void exact = convert("18446744073709551615", openborconstant("VT_UINTEGER64"));
void truncated = convert(3.75, openborconstant("VT_INTEGER")); // 3.
void decimal = convert("1.25e2", openborconstant("VT_DECIMAL")); // 125.0.
```

Choose the wider carrier before an operation that needs it. Converting the
result afterward cannot recover from an earlier signed overflow. Explicit
integer conversion from a numeric decimal truncates toward zero; integer
parsing from text requires an integer spelling, so `"3.75"` is not accepted
as integer text.

## Integer arithmetic

For binary integer arithmetic and comparisons, two signed 32-bit operands use
the signed 32-bit carrier. Mixing signed 32-bit and signed 64-bit values uses
signed 64-bit. Mixing either signed carrier with unsigned 64-bit converts the
signed operand to unsigned 64-bit using C's modulo rule.

| Operation | Result or failure rule |
| --- | --- |
| Signed addition, subtraction, multiplication | Remain in the selected signed carrier. Overflow is a numeric error; the operation does not silently widen. |
| Unsigned addition, subtraction, multiplication | Wrap modulo `2^64`. |
| Signed negation, increment, decrement | Preserve the selected signed carrier. Unrepresentable results are numeric errors. |
| Unsigned negation, increment, decrement | Follow modulo `2^64` arithmetic. |
| Integer division | Truncate toward zero. Zero divisors are numeric errors. |
| Integer remainder | Follow C's corresponding truncated quotient. Zero divisors are numeric errors. |
| Signed minimum divided by or remaindered with `-1` | Numeric error because the quotient is not representable in that signed carrier. |

For example, adding `1` to a signed 32-bit maximum is an error. Performing
the same addition with a signed 64-bit operand first selects signed 64-bit,
where the result is representable. Adding `1` to unsigned 64-bit maximum
produces unsigned `0`.

Signed-to-unsigned conversion is part of mixed arithmetic, not a test for
nonnegativity. Signed `-1` converts to unsigned 64-bit maximum. Native APIs
whose domains require a nonnegative identity, count, or offset must check that
domain separately.

Mixed integer comparisons follow the same conversions. For example,
`-1 == 18446744073709551615ULL` produces true because both operands compare as
unsigned 64-bit maximum. Signed and unsigned integer comparisons stay in
integer space rather than losing precision through `double`.

Opaque object references support equality and inequality, while relational
ordering of two references is a numeric error. Strings, empty values, and
comparisons between other mixed variant tags retain existing OpenBOR extension
behavior; this change does not recast those extensions as C language rules.

## Unary expressions and compiled values

Unary `+`, `-`, `!`, and `~` calculate into instruction-owned result slots.
They leave their operand slots unchanged, including compiled literals retained
between invocations. Running the same compiled expression twice therefore does
not toggle a constant that a previous invocation accidentally modified.
Increment and decrement retain their separate mutation and assignment path.

Logical `!` uses the runtime truth operation for constants and variables alike
and returns an integer Boolean. This includes fractional decimals, full-width
integers, and strings. The parser does not truncate literal text through
`atoi()` or construct a string beginning with `!`. Unary `+` also reaches the
runtime numeric type check instead of being discarded during parsing.

Direct negative literal folding remains available for signed minimum values.
The parser checks space for the added sign before writing into the token;
repeated spaced unary minus uses the runtime operator instead of constructing
malformed numeric text such as `--1`.

## Logical sequencing

`&&` and `||` evaluate left to right and skip the right operand when the left
value determines the result. Each reached operand executes once. Both
operators return `VT_INTEGER` with value `0` or `1`, including when their
operands have other supported truth-value types.

Thus `0 && (1 / 0)` returns `0`, and `1 || (1 / 0)` returns `1` without
executing the division. The opposite cases reach the division and report its
numeric error. Calls and assignments in a skipped operand are also skipped.

Compiled branches assign their temporary Boolean result before each decision.
Repeated execution of the same compiled owner cannot reuse an old result from
a previously reached or skipped branch. Bitwise `&` and `|` remain eager
integer operations.

## Bitwise operations and shifts

Bitwise operators require integer operands. Decimal input is a type error,
including decimals whose mathematical value happens to be integral.

Shift width comes from the promoted left operand. Negative shift counts and
counts greater than or equal to that width are numeric errors. Wider right
operands do not widen a signed 32-bit left operand before its shift.

Unsigned left shift follows modulo arithmetic. Signed left shift requires a
nonnegative left operand and a result representable in its signed carrier;
violating either condition is a numeric error.

Signed right shift of a negative value uses arithmetic right shift with sign
extension explicitly. C implementations can differ on this operation, so the
engine defines this choice rather than inheriting a compiler-dependent result.
Unsigned right shift fills with zeroes.

## Decimal arithmetic

Mixed decimal and integer arithmetic converts the integer operand to the
decimal carrier. Conversion from a 64-bit integer to `double` uses an explicit
round-to-nearest, ties-to-even result. This defines the conversion independently
of the current floating-point rounding mode, but cannot preserve every integer
above the precision available in `double`.

The arithmetic profile requires finite operands and a finite result. It checks
zero divisors and overflow before the corresponding operation, then validates
the result. NaN and infinity produce a numeric error in these arithmetic paths.
Their rejection is an engine profile rule; it does not mean every use of NaN
or infinity constitutes undefined C behavior.

The finite profile rejects mathematical results outside the finite `double`
range before performing the operation. This is stricter than allowing a
slightly larger mathematical result to round back down to `DBL_MAX`.

These checks do not make every decimal calculation or native transcendental
math function bit-identical across platforms. Floating-point environment and
math-library behavior remain relevant to broader replay determinism.

Builds require IEEE binary64 decimal storage. The numeric implementation checks
its radix, precision, and exponent limits and rejects fast-math or
finite-math-only compilation modes that could remove required finite/range
guards. These build requirements protect the error checks; they are not a
claim that every floating-point operation is independent of the host's
floating-point environment.

## Native integer conversions

Checked signed integer conversion helpers reject an integer outside the
destination's signed range and return `E_FAIL` without writing the output.
They do not rely on implementation-defined narrowing. Integer-to-unsigned
conversion uses C's modulo rule, including conversion of negative signed
integers.

Decimal-to-integer conversion truncates toward zero and validates the result
before casting. Nonfinite values and results outside the destination's range
produce a numeric error. This check prevents a native cast from executing
undefined behavior even when a caller would otherwise ignore a conversion
status.

The native dispatcher treats a failed script function as a script exception.
Native code that uses conversion helpers directly must honor their return
values and its own argument-domain rules before changing live state.

| Native helper | Conversion contract |
| --- | --- |
| `ScriptVariant_IntegerValue()` | Target signed 32-bit. Reject integer narrowing outside `INT32_MIN..INT32_MAX`. |
| `ScriptVariant_Integer64Value()` | Target signed 64-bit. Reject unsigned values above `INT64_MAX`. |
| `ScriptVariant_Unsigned64Value()` | Target unsigned 64-bit. Convert signed integers modulo `2^64`; validate decimal conversion after truncation. |
| `ScriptVariant_NonnegativeUnsigned64Value()` | Apply the unsigned conversion only after rejecting negative original values, including negative fractional decimals. Use for nonnegative API domains. |
| `ScriptVariant_DecimalValue()` | Target `double`, using the explicit rounding rule for integer inputs. |

## Numeric text parsing

Integer text uses base ten, an optional sign, and surrounding ASCII whitespace.
The complete input must be consumed. Signed targets require a representable
signed result. For unsigned 64-bit, a negative sign applies modulo `2^64` to
the parsed magnitude, following the unsigned conversion rule. Magnitude
overflow and trailing non-whitespace characters are rejected.

Decimal text follows the C `strtod()` grammar, including decimal exponents and
hexadecimal floating-point notation. Parsing requires complete input apart
from trailing ASCII whitespace, a finite result, and no reported range error.
Underflow reported through `ERANGE` is rejected as well as overflow.

Decimal text requires a host numeric locale whose decimal separator is `.`.
The parser rejects an incompatible locale without changing the process-wide
locale. It does not silently interpret the same text with a different decimal
separator. Native text helpers return `E_FAIL` on malformed or unrepresentable
text and preserve their destination on rejection.

## Native math functions

Math entry points validate argument counts and argument/result pointers before
reading their operands.

`floor()`, `ceil()`, and `trunc()` preserve the exact type and bits of an
integer argument. They do not send 64-bit integer inputs through `double`,
which could lose low bits or round unsigned maximum up to `2^64`.

For decimal arguments, these functions select signed 32-bit, signed 64-bit,
or unsigned 64-bit result storage according to representability. Their
integer-output bounds use `INT32_MIN` and `INT32_MAX` for the legacy carrier,
so host `long` width cannot change the result or permit an invalid cast.
Nonfinite or unrepresentable integer results are numeric errors.

Native `pow()` and `abs()` retain their documented mathematical behavior.
`pow()` keeps exact integer results where its checked integer calculation
fits, and otherwise uses its decimal path. Negative bases and negative
exponents are routed according to their original values; unsigned conversion
is not used to infer their signs. `abs()` can return an unsigned carrier for
the positive magnitude of signed 64-bit minimum. These helpers construct
representable results explicitly and do not perform an overflowing signed
operation internally.

`ssin()` and `scos()` preserve their established degree-to-radian multiplication
and division order. Finite degree angles that would overflow the intermediate
multiplication are rejected before it executes. Native math-library domain
errors retain each function's specified behavior; they are not all classified
as undefined arithmetic.

## Native property writes

Generic property setters validate conversion before writing the native field.
Rejected numeric narrowing or an incompatible value type returns `E_FAIL`
with a diagnostic and leaves the field unchanged. Pointer fields require
`VT_PTR`; string fields require a valid `VT_STR`. The setter does not read an
unrelated union member to reinterpret an integer as a pointer or string handle.

Decimal properties backed by native `float` storage require a finite value
within `[-FLT_MAX, FLT_MAX]`. Nonfinite values or out-of-range conversions
raise a numeric error before the native field is written.

Unsigned byte channels retain their existing wrapping behavior after integer
conversion. Boolean fields retain their existing native Boolean assignment
behavior. These storage-specific contracts are separate from the arithmetic
carrier used to compute the input.

String writes also honor the capacity that the property map can establish.
Fixed buffers require room for the terminating NUL and reject longer input.
Pointer-backed string maps carry no allocation capacity or ownership metadata;
some point into shared model-cache storage. Their generic setter therefore
accepts only same-size or shorter text relative to the current string, rejects
a null destination, and does not replace or reallocate that pointer. Growing
such strings requires an owner-aware API with an explicit capacity contract.

## Diagnostics and validation

Numeric errors identify the operation, the reason, and the available operand
values, then enter the engine's fatal shutdown path. Faulting operators do not
substitute zero, an empty variant, a wrapped signed result, or a guessed
decimal value.

Run `bash tests/run_script_numeric_contract_tests.sh` for focused arithmetic,
conversion, and compiled-script checks. Native property storage and rejected
writes are covered by `bash tests/run_property_storage_script_tests.sh`.
These tests address the specified numeric boundaries; broader script, object,
world, and external-effect restoration remain separate replay requirements.
