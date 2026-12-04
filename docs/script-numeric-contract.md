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
| `VT_DECIMAL` | IEEE 754 binary64 (`double`). |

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
exported constants `VT_INTEGER`, `VT_INTEGER64`, `VT_UINTEGER64`, `VT_DECIMAL`,
or `VT_STR` as the target. Numeric inputs follow the conversion rules below;
string inputs use the complete-input text parsers for numeric targets. The
string target formats a numeric value or copies existing text unchanged.
Unsupported source or target types and rejected narrowing report a script
error and stop execution. Use `check_conversion()` to validate user input
before entering that strict error path.

```c
void wide = convert(2147483647, openborconstant("VT_INTEGER64"));
wide += 1; // Signed 64-bit addition: 2147483648.

void exact = convert("18446744073709551615", openborconstant("VT_UINTEGER64"));
void truncated = convert(3.75, openborconstant("VT_INTEGER")); // 3.
void decimal = convert("1.25e2", openborconstant("VT_DECIMAL")); // 125.0.
void label = convert(decimal, openborconstant("VT_STR")); // "125".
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

Decimal `+`, `-`, `*`, and `/` use the engine's integer-only binary64 core in
`engine/source/scriptlib/ScriptDecimal.c`. The core reads the stored encoding,
computes the result with fixed-width unsigned integers, and constructs the
result encoding directly. Host floating-point rounding modes, intermediate
precision, fused multiply-add contraction, and input/output subnormal flushing
do not select these operators' results. The same path serves compound
assignment and decimal increment/decrement.

Each operator rounds once to the nearest binary64 value, with ties going to
the value whose last retained significand bit is even. Expressions preserve
their script evaluation order and round at each operator. Multiplication
followed by addition remains two operations. The arithmetic uses all bits of
its input values; it does not impose a six-fractional-digit text limit.

| Case | Defined result |
| --- | --- |
| Finite representable result | Round to nearest, ties to even, at the operator boundary. |
| Tiny result | Preserve subnormal values; a result below their rounding threshold becomes signed zero. |
| Exact cancellation of opposite nonzero values | Positive zero. |
| Addition of two negative zeros | Negative zero. Other combinations of zero signs follow the same nearest/even rule. Subtraction reverses the right operand's sign before addition. |
| Multiplication or division producing zero | Preserve the exclusive-or of the operand signs, including underflow to zero. |
| Either signed zero divisor | Numeric error. |
| NaN or infinity operand | Numeric error, checked before the zero-divisor rule. |
| Exact mathematical magnitude greater than `DBL_MAX` | Numeric error before rounding, even if ordinary hardware rounding would return `DBL_MAX`. |

The finite-range rule is the existing engine profile, not IEEE overflow to
infinity. It applies to the exact mathematical operation on the represented
operands. For example, `DBL_MAX +` any positive nonzero decimal is rejected,
while `(DBL_MAX / 2) * 2` remains accepted. Arithmetic underflow may round to
zero; the string parser's separate rule still rejects nonzero text that would
round all the way to zero.

Decimal comparisons, Boolean truth checks, and unary signs also operate on
stored bits. Subnormal values remain nonzero for branches even when the host
would flush their arithmetic inputs. Positive and negative zero compare
equal and are both false. Existing nonfinite comparison semantics are
retained: infinities are ordered, NaNs are unequal to every value, ordered
comparisons involving NaN are false, and a NaN is true in a Boolean context.
Unary numeric operators still reject nonfinite operands. Classification and
comparison do not raise host floating-point exceptions for signaling NaNs.

The core has no allocations, mutable global state, floating-point operations,
or host math-library calls. It leaves the host rounding mode, control state,
and exception flags unchanged. Rejected native core calls leave their output
storage unchanged; script operators retain the existing numeric-error path.

Builds require IEEE binary64 decimal storage. The numeric implementation checks
its radix, precision, and exponent limits and rejects fast-math or
finite-math-only compilation modes that could remove required checks elsewhere.
Native entity physics now runs under the
[native numerical execution profile](native-numeric-contract.md), and mapped
native `float` storage uses bit-defined narrowing/widening. These requirements
do not establish determinism for all native C arithmetic. Math-library functions
such as `sqrt`, `pow`, continuous trigonometry and unchecked legacy numeric
domains still need separate contracts. Their results can enter the deterministic
operators, but the operators cannot repair a difference already in those inputs.

## Native integer conversions

Checked signed integer conversion helpers reject an integer outside the
destination's signed range and return `E_FAIL` without writing the output.
They do not rely on implementation-defined narrowing. Integer-to-unsigned
conversion uses C's modulo rule, including conversion of negative signed
integers.

Decimal-to-integer conversion decodes the binary64 value using integer
arithmetic, truncates toward zero, and validates the result before constructing
the destination. Nonfinite values and results outside the destination's range
produce a numeric error in the existing strict native helpers. This check
prevents undefined behavior even when a caller would otherwise ignore a
conversion status.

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

`ScriptVariant_TryConvert()` provides a nonfatal counterpart for callers that
need to inspect a conversion before deciding what to do. It returns a
`ScriptConversionStatus` and optionally supplies `ScriptConversionInfo` with a
static reason and a zero-based input byte offset. `SCRIPT_CONVERSION_NO_OFFSET`
means no particular byte identifies the failure. Passing a null output checks
the conversion without publishing a value; passing an initialized variant
publishes only an accepted result. Source and destination may alias. Rejection
leaves the destination unchanged, and this API never logs or shuts down.
Validation does not allocate. Publishing a string can subsequently fail with
`CONVERSION_REJECTED_RESOURCE`; validation does not reserve memory or guarantee
a later allocation will succeed.

The shared core accepts only finite decimal values, including identity
conversions. The older `ScriptVariant_DecimalValue()` retains its existing
decimal identity behavior for native callers that perform their own subsequent
finite checks. Its integer conversion still uses the shared deterministic
rounding implementation.

## Creator conversion and validation

`convert(value, type)` performs an explicit numeric or string conversion.
`type` must be one of the integer constants returned by `openborconstant("VT_INTEGER")`,
`openborconstant("VT_INTEGER64")`, `openborconstant("VT_UINTEGER64")`,
`openborconstant("VT_DECIMAL")`, or `openborconstant("VT_STR")`.

`check_conversion(value, type)` checks that same conversion and returns one of
the following named constants. Rejected input is ordinary data for this
function: it does not log, shut down, or convert the source value. This lets
creators validate typed player input before calling the strict conversion.

| Constant | Outcome |
| --- | --- |
| `CONVERSION_EXACT` | Accepted; the numeric value is represented exactly, or a valid string is copied unchanged. |
| `CONVERSION_ROUNDED` | Accepted; conversion to binary64 requires rounding, or compact decimal text is a rounded spelling that still reads back to the original binary64 value. |
| `CONVERSION_TRUNCATED` | Accepted; converting a decimal value to an integer discards a nonzero fractional part toward zero. |
| `CONVERSION_WRAPPED` | Accepted; a negative integer value or negative integer text converts modulo `2^64` to unsigned 64-bit. |
| `CONVERSION_REJECTED_FORMAT` | Rejected; text does not match the complete numeric grammar, or exceeds the supported string length. |
| `CONVERSION_REJECTED_RANGE` | Rejected; the result cannot be represented under the destination's range and underflow rules. |
| `CONVERSION_REJECTED_NONFINITE` | Rejected; the source is NaN or infinity, including recognized text spellings. |
| `CONVERSION_REJECTED_TYPE` | Rejected; the source or destination type is unsupported, or source string storage is invalid. |
| `CONVERSION_REJECTED_RESOURCE` | Rejected; publishing the converted string could not acquire the required string-cache storage. Existing values remain unchanged. |

These outcomes are alternatives, not bit flags. Use their named constants
through `openborconstant()`. `CONVERSION_EXACT` has value zero, so a truth test
such as `if(check_conversion(...))` is not an acceptance test. Explicitly accept
the outcomes appropriate for the input field. For a decimal field, for example:

```c
void store_player_decimal(void input)
{
    int target = openborconstant("VT_DECIMAL");
    int outcome = check_conversion(input, target);

    if(outcome == openborconstant("CONVERSION_EXACT") ||
       outcome == openborconstant("CONVERSION_ROUNDED"))
    {
        setglobalvar("player_decimal", convert(input, target));
        setglobalvar("player_decimal_error", "");
        return;
    }

    setglobalvar("player_decimal_error", "Enter a valid decimal number in range.");
}
```

The result describes the same input and destination that `convert()` will use.
Checking a value does not reserve it; if the source changes, check the new value
before converting. The checker also does not allocate or reserve string
storage. Ordinary malformed data can be handled before conversion; failure to
allocate a result is a separate runtime failure. Wrong argument counts remain
script API errors.

| Example | Outcome and value |
| --- | --- |
| `"1.25"` to decimal | `CONVERSION_EXACT`; `1.25`. |
| `"0.1"` to decimal | `CONVERSION_ROUNDED`; the nearest binary64 value. |
| `"1.123456789"` to decimal | `CONVERSION_ROUNDED`; all digits participate in rounding. There is no six-place cutoff. |
| Numeric `3.75` to integer | `CONVERSION_TRUNCATED`; `3`. |
| Numeric `-3.75` to integer | `CONVERSION_TRUNCATED`; `-3`. |
| Text `"3.75"` to integer | `CONVERSION_REJECTED_FORMAT`; integer text requires integer grammar. |
| Integer `-1` to unsigned 64-bit | `CONVERSION_WRAPPED`; `18446744073709551615`. |
| Decimal `-1.0` to unsigned 64-bit | `CONVERSION_REJECTED_RANGE`; modulo wrapping applies to integer inputs. |
| Decimal `-0.5` to unsigned 64-bit | `CONVERSION_TRUNCATED`; `0` after truncation. |
| Text `"12oops"` to any numeric type | `CONVERSION_REJECTED_FORMAT`; no numeric prefix is accepted. |
| Integer `18446744073709551615ULL` to string | `CONVERSION_EXACT`; `"18446744073709551615"`. |
| Decimal `1.25` to string | `CONVERSION_EXACT`; `"1.25"`. |
| Decimal `0.1` to string | `CONVERSION_ROUNDED`; `"0.1"`, which reads back to the same binary64 bits. |
| Decimal negative zero to string | `CONVERSION_EXACT`; `"-0"`, preserving its sign when read as decimal. |

Use a separate domain check when an API forbids negative original values or
requires an exact integer. For example, rejecting both `CONVERSION_TRUNCATED`
and `CONVERSION_WRAPPED` prevents accepting a fractional or wrapped count.

## Numeric values to strings

Use the same general converter with `VT_STR`:

```c
void label = convert(12345, openborconstant("VT_STR"));
void amount = convert(1.25, openborconstant("VT_STR"));
void saved = convert(value, openborconstant("VT_STR"));
void restored = convert(saved, openborconstant("VT_DECIMAL"));
```

Each integer carrier produces all of its base-ten digits, with a leading `-`
only when negative. Integer conversion never passes through `double`, so
signed 64-bit minimum and unsigned 64-bit maximum retain every digit. The text
has no grouping separators, leading plus, type suffix or redundant leading
zeros.

Finite decimal values produce the shortest significant decimal representation
that reads back to the original binary64 bits through this conversion core.
When multiple candidates have the same minimum digit count, choose the closest
mathematical value; an exact tie selects the even last significant digit.
Signed zero is emitted as `"0"` or `"-0"`. NaN and infinity remain rejected.

The canonical presentation is fixed by the normalized decimal exponent of the
chosen representation:

| Exponent | Presentation |
| --- | --- |
| `-4` through `15` inclusive | Ordinary decimal notation, such as `0.0001`, `1.25` or `1000000000000000`. |
| Outside that range | Scientific notation, such as `1e-5` or `1e+16`. |

Scientific notation uses lowercase `e`, an explicit exponent sign and no
exponent zero-padding. Fractional trailing zeros and an unnecessary decimal
point are omitted. This minimizes the significant digit count; fixed notation
can deliberately use more characters than scientific notation inside the
ordinary range above.

Formatting uses integer operations and ASCII characters. The numeric locale,
current rounding mode and floating exception flags do not influence it and
remain unchanged. The formatting primitive uses a bounded caller buffer and
no allocation. Only publishing an owned script string can allocate.

`CONVERSION_EXACT` and `CONVERSION_ROUNDED` continue to describe mathematical
representation, not whether an ordinary display looks familiar. The binary64
value written in source as `0.1` is slightly different from the exact decimal
number one tenth. Its compact text is `"0.1"`, so formatting reports
`CONVERSION_ROUNDED`; reading that text back still recovers the original
binary64 bits. Exact values such as `1.25` report `CONVERSION_EXACT` in both
directions. Neither accepted status loses the binary64 value during a round
trip through `VT_STR` and back to `VT_DECIMAL`.

The string records the value, without a carrier tag. Restore to the desired
type explicitly; string `"1"` can represent several numeric carriers. Valid
string-to-string conversion preserves the text exactly. Empty variants and
object references are rejected as unsupported sources; the converter does not
manufacture a number or expose an object address.

This canonical text contract applies to explicit `convert(..., VT_STR)`.
Existing implicit display, concatenation and formatted-output facilities keep
their own presentation contracts. Creators who need canonical text can call
the converter before passing its result to those facilities.

## Numeric text parsing

Integer text uses base ten, an optional sign, and surrounding ASCII whitespace.
The complete input must be consumed. Signed targets require a representable
signed result. For unsigned 64-bit, a negative sign applies modulo `2^64` to
the parsed magnitude, following the unsigned conversion rule. Magnitude
overflow and trailing non-whitespace characters are rejected.

Decimal text uses an optional sign, ASCII digits, an optional `.` separator,
and an optional `e` or `E` exponent with its own optional sign. At least one
significand digit is required, and an exponent marker requires exponent digits.
For example, `1`, `1.`, `.5`, `-0.25`, and `1.25e3` are valid. Surrounding ASCII
whitespace is accepted; embedded whitespace, comma separators, non-ASCII
digits, trailing garbage, and an empty token are rejected.

For compatibility, hexadecimal text beginning with `0x` or `0X` is accepted,
with an optional hexadecimal fraction and optional `p` or `P` binary exponent.
The exponent marker, when present, requires decimal exponent digits. Both
`0x1.8p+1` and `0x1.8` are accepted. Integer destinations continue to require
base-ten integer text, so hexadecimal and exponent notation must target
`VT_DECIMAL`.

The parser supports the full script string limit of 65,535 bytes. All
significant input digits affect conversion; fractional text is not truncated
after six places. The result is the nearest binary64 value, with exact halfway
cases rounded to the value whose least-significant significand bit is even.
`CONVERSION_EXACT` means the mathematical input value is exactly representable,
not that its spelling resembles the eventual formatted output. `"0.1"` is
therefore rounded even though it has only one fractional digit.

Parsing uses bounded integer arithmetic and constructs the result's binary64
bits directly. It does not call `strtod()`, use the current numeric locale, or
depend on the floating-point rounding mode. It leaves the locale, rounding
mode, and floating-point exception flags unchanged. Long inputs are scanned
once; conversion retains sufficient significant digits plus a nonzero-tail
indicator to decide rounding exactly, without allocation.

Signed zero is preserved. Representable subnormals are accepted. Nonzero text
that rounds to zero is rejected as out of range, as is a value that rounds to
infinity. For example, `5e-324` produces the smallest positive subnormal with
`CONVERSION_ROUNDED`, while `1e-324` is rejected. Near the upper boundary,
`1.7976931348623158e308` rounds to the largest finite binary64 value and is
accepted; `1.7976931348623159e308` is rejected. This correctly rounded text
conversion rule is separate from the stricter pre-operation finite bounds used
by decimal arithmetic above.

NaN and infinity spellings are rejected. Syntax is checked across the whole
token before numeric range is reported, so a huge number followed by a typo
still identifies the invalid character. Native text helpers return `E_FAIL`
on malformed or unrepresentable text and preserve their destination on
rejection. `convert()`, `string_to_float()`, `string_to_int()`, and numeric
`getfilestreamargument()` conversions use this same parsing core.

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

Authoritative simulation decimal properties use binary64 storage, matching
`VT_DECIMAL`. Their mapped reads preserve all representation bits and their
writes require finite values before checkpoint notification or publication.
They no longer narrow to binary32. Legacy position, velocity and toss updates
stage every supplied component before changing native state. See the
[simulation storage contract](native-numeric-contract.md#authoritative-binary64-state).

Presentation decimal properties backed by native `float` storage require a finite value
within `[-FLT_MAX, FLT_MAX]`. Nonfinite values or out-of-range conversions
raise a numeric error before the native field is written. Integer-only
binary64-to-binary32 conversion defines nearest/even rounding, gradual underflow
and signed zero independently of host controls. Reads widen native encodings
exactly, including subnormals, and preserve nonfinite encodings without evaluating
them. See the [native storage contract](native-numeric-contract.md#deterministic-binary32-storage)
for range rejection, NaN payloads and integer promotion at compact storage boundaries.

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

Strict explicit conversions also identify source and destination types. Text
errors include a bounded escaped input excerpt, the input length, and the
one-based byte position when available. Long excerpts are centered near the
failure rather than always showing the start. The public script boundary adds
the current script name when available. Compiled instructions do not retain
source tokens, so this diagnostic does not invent a source line number.
`check_conversion()` uses the same result classification without entering this
error path.

Run `bash tests/run_script_numeric_contract_tests.sh` for focused arithmetic,
conversion, diagnostics, and compiled-script checks. Run
`bash tests/run_numeric_text_tests.sh` for the standalone optimized numeric-text
conformance suite, including fixed expected binary64 bits and canonical
strings, formatting round trips, halfway and range boundaries, long input
tails, locale changes, rounding modes, and unchanged floating-point controls
and flags. The latter suite runs in the Windows,
Linux, and macOS build jobs. Native property storage and rejected writes are
covered by `bash tests/run_property_storage_script_tests.sh`.

Run `bash tests/run_script_decimal_tests.sh` for the optimized standalone
decimal arithmetic conformance suite, which runs in the Windows, Linux and
macOS build jobs. `python3 tests/generate_script_decimal_vectors.py --check`
independently regenerates its committed answers and checks that they match;
the Linux job runs this additional oracle check.

The standalone decimal arithmetic conformance suite verifies fixed result
encodings against an independent exact-rational oracle, including cancellation,
halfway rounding, normal/subnormal boundaries, signed zero, strict overflow,
and error precedence. Its expected values are generated without host
floating-point arithmetic. It also checks comparisons, rejected-output
preservation, changed host rounding modes, unchanged floating-point controls
and flags, and x86 subnormal flushing where supported. Full VM regressions
exercise the integrated operators and control flow, rather than only the core.

The [native numerical suites](native-numeric-contract.md#verification-and-remaining-work)
add float storage and execution-profile coverage. Transcendental functions,
unchecked legacy native domains, complete world replay and the wider object
lifetime/external-effect restoration contracts remain separate requirements
for cross-platform rollback determinism.
