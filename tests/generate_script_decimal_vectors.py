#!/usr/bin/env python3
"""Generate independent rational answers for the script binary64 contract.

Author: Damon V. Caskey
Date: 2026-12-03

Python integers and Fraction carry every operand and operation exactly. The
rounding oracle searches the ordered positive binary64 encodings, compares the
two neighboring rational distances, and breaks exact ties by the low bit. No
host floating-point arithmetic, decimal parser, or production helper supplies
an expected answer.
"""

import argparse
from fractions import Fraction
from pathlib import Path


SIGN_BIT = 1 << 63
FRACTION_BITS = 52
FRACTION_MASK = (1 << FRACTION_BITS) - 1
EXPONENT_MASK = 0x7FF
EXPONENT_BIAS = 1023
MAX_FINITE_BITS = 0x7FEFFFFFFFFFFFFF
INFINITY_BITS = 0x7FF0000000000000
WORD_MASK = (1 << 64) - 1
RANDOM_SEED = 0xDC03B1A64F17E2A9
RANDOM_PAIRS = 512
OPERATIONS = "+-*/"
OUTPUT_PATH = Path(__file__).with_name("test_script_decimal_vectors.inc")


def is_finite(bits):
    """Identify encodings which denote finite binary64 numbers."""
    return ((bits >> FRACTION_BITS) & EXPONENT_MASK) != EXPONENT_MASK


def is_nan(bits):
    """Identify either quiet or signaling NaN without evaluating it."""
    return not is_finite(bits) and (bits & FRACTION_MASK) != 0


def rational(bits):
    """Decode one finite encoding into an exact signed rational number."""
    assert is_finite(bits)
    exponent_field = (bits >> FRACTION_BITS) & EXPONENT_MASK
    significand = bits & FRACTION_MASK
    if exponent_field:
        significand += 1 << FRACTION_BITS
        exponent = exponent_field - EXPONENT_BIAS - FRACTION_BITS
    else:
        exponent = 1 - EXPONENT_BIAS - FRACTION_BITS
    if bits & SIGN_BIT:
        significand = -significand
    if exponent >= 0:
        return Fraction(significand << exponent)
    return Fraction(significand, 1 << -exponent)


MAX_FINITE_VALUE = rational(MAX_FINITE_BITS)


def nearest_bits(magnitude):
    """Locate the nearest positive encoding, resolving a tie toward even."""
    assert 0 <= magnitude <= MAX_FINITE_VALUE
    low_bits = 0
    high_bits = MAX_FINITE_BITS
    while low_bits < high_bits:
        middle_bits = (low_bits + high_bits + 1) // 2
        if rational(middle_bits) <= magnitude:
            low_bits = middle_bits
        else:
            high_bits = middle_bits - 1
    lower_value = rational(low_bits)
    if lower_value == magnitude:
        return low_bits
    upper_bits = low_bits + 1
    lower_distance = magnitude - lower_value
    upper_distance = rational(upper_bits) - magnitude
    if lower_distance < upper_distance:
        return low_bits
    if upper_distance < lower_distance:
        return upper_bits
    return low_bits if low_bits % 2 == 0 else upper_bits


def calculate(left_bits, right_bits, operation):
    """Apply the published operation and rejection order with exact math."""
    if not is_finite(left_bits) or not is_finite(right_bits):
        return "SCRIPT_DECIMAL_NONFINITE", 0
    left_value = rational(left_bits)
    right_value = rational(right_bits)
    if operation == "/" and right_value == 0:
        return "SCRIPT_DECIMAL_DIVIDE_BY_ZERO", 0

    if operation == "+":
        result = left_value + right_value
        negative_zero = bool(left_bits & right_bits & SIGN_BIT)
    elif operation == "-":
        result = left_value - right_value
        negative_zero = bool(left_bits & (right_bits ^ SIGN_BIT) & SIGN_BIT)
    elif operation == "*":
        result = left_value * right_value
        negative_zero = bool((left_bits ^ right_bits) & SIGN_BIT)
    elif operation == "/":
        result = left_value / right_value
        negative_zero = bool((left_bits ^ right_bits) & SIGN_BIT)
    else:
        raise ValueError(operation)

    if abs(result) > MAX_FINITE_VALUE:
        return "SCRIPT_DECIMAL_OVERFLOW", 0
    negative = result < 0 or (result == 0 and negative_zero)
    bits = nearest_bits(abs(result))
    return "SCRIPT_DECIMAL_OK", bits | (SIGN_BIT if negative else 0)


def compare(left_bits, right_bits):
    """Compare exact values, with explicit NaN and infinity handling."""
    if is_nan(left_bits) or is_nan(right_bits):
        return "SCRIPT_DECIMAL_UNORDERED"
    if not is_finite(left_bits):
        if left_bits == right_bits:
            return "SCRIPT_DECIMAL_EQUAL"
        return "SCRIPT_DECIMAL_LESS" if left_bits & SIGN_BIT else "SCRIPT_DECIMAL_GREATER"
    if not is_finite(right_bits):
        return "SCRIPT_DECIMAL_GREATER" if right_bits & SIGN_BIT else "SCRIPT_DECIMAL_LESS"
    left_value = rational(left_bits)
    right_value = rational(right_bits)
    if left_value < right_value:
        return "SCRIPT_DECIMAL_LESS"
    if left_value > right_value:
        return "SCRIPT_DECIMAL_GREATER"
    return "SCRIPT_DECIMAL_EQUAL"


def random_words():
    """Yield a fixed integer-only stream independent of Python random APIs."""
    state = RANDOM_SEED
    while True:
        state ^= state >> 12
        state ^= (state << 25) & WORD_MASK
        state ^= state >> 27
        state &= WORD_MASK
        yield (state * 0x2545F4914F6CDD1D) & WORD_MASK


def input_pairs():
    """Cover boundaries, special encodings, then deterministic broad inputs."""
    magnitudes = (
        0x0000000000000000, 0x0000000000000001, 0x0000000000000002,
        0x0000000000000003, 0x000FFFFFFFFFFFFE, 0x000FFFFFFFFFFFFF,
        0x0010000000000000, 0x0010000000000001, 0x0010000000000002,
        0x3C90000000000000, 0x3CA0000000000000, 0x3FDFFFFFFFFFFFFF,
        0x3FE0000000000000, 0x3FE0000000000001, 0x3FEFFFFFFFFFFFFF,
        0x3FF0000000000000, 0x3FF0000000000001, 0x3FF0000000000002,
        0x4000000000000000, 0x4008000000000000, 0x4010000000000000,
        0x4330000000000000, 0x4340000000000000, 0x7FD0000000000000,
        0x7FEFFFFFFFFFFFFE, 0x7FEFFFFFFFFFFFFF,
    )
    seen = set()

    def unique(left_bits, right_bits, label):
        pair = (left_bits, right_bits)
        if pair not in seen:
            seen.add(pair)
            return [(left_bits, right_bits, label)]
        return []

    for index, left_bits in enumerate(magnitudes):
        for offset in (0, 1, 2, 7, 13):
            right_bits = magnitudes[(index + offset) % len(magnitudes)]
            for left_sign, right_sign in ((0, 0), (SIGN_BIT, 0), (0, SIGN_BIT), (SIGN_BIT, SIGN_BIT)):
                yield from unique(left_bits | left_sign, right_bits | right_sign, "boundary")

    # Tiny addends to max finite must reject before a rounding operation could
    # hide their excess. Midpoint cases exercise even and odd significands.
    targeted = (
        (MAX_FINITE_BITS, 1),
        (MAX_FINITE_BITS, 0x3FF0000000000000),
        (MAX_FINITE_BITS, 0x3FEFFFFFFFFFFFFF),
        (0x3FF0000000000000, 0x3CA0000000000000),
        (0x3FF0000000000001, 0x3CA0000000000000),
        (0x3FF0000000000002, 0x3CA0000000000000),
        (0x000FFFFFFFFFFFFF, 0x3FE0000000000000),
        (0x0010000000000001, 0x3FE0000000000000),
        (0x0010000000000000, 0x000FFFFFFFFFFFFF),
        (0x0010000000000000, 0x3FF0000000000001),
        (0x3FF0000000000001, 0x3FEFFFFFFFFFFFFE),
        (0x3FF0000000000000, 0x4008000000000000),
        (0x0000000000000001, 0x4000000000000000),
        (0x0000000000000003, 0x4000000000000000),
        (0x0000000000000005, 0x4000000000000000),
        (0x0000000000000007, 0x4000000000000000),
    )
    for left_bits, right_bits in targeted:
        for left_sign, right_sign in ((0, 0), (SIGN_BIT, 0), (0, SIGN_BIT), (SIGN_BIT, SIGN_BIT)):
            yield from unique(left_bits | left_sign, right_bits | right_sign, "targeted")
            yield from unique(right_bits | right_sign, left_bits | left_sign, "targeted-reversed")

    specials = (
        0, SIGN_BIT, 0x3FF0000000000000, 0xBFF0000000000000,
        INFINITY_BITS, INFINITY_BITS | SIGN_BIT,
        0x7FF0000000000001, 0xFFF0000000000001,
        0x7FF8000000000000, 0xFFF8000000000000,
        0x7FFFFFFFFFFFFFFF, 0xFFFFFFFFFFFFFFFF,
    )
    for left_bits in specials:
        for right_bits in specials:
            yield from unique(left_bits, right_bits, "nonfinite-and-zero")

    words = random_words()
    for index in range(RANDOM_PAIRS):
        left_bits = next(words)
        right_bits = next(words)
        # Force close exponents in one third of the pairs to stress aligned
        # significands, rounding carries, and cancellation as well as wide gaps.
        if index % 3 == 0 and is_finite(left_bits):
            right_bits = (right_bits & (SIGN_BIT | FRACTION_MASK)) | (left_bits & INFINITY_BITS)
        yield from unique(left_bits, right_bits, "random")


def generate():
    """Render committed C data and a compact, reproducible coverage summary."""
    lines = [
        "/* Generated by tests/generate_script_decimal_vectors.py. Do not edit.",
        " * Author: Damon V. Caskey. Date: 2026-12-03.",
        " * Exact Fraction arithmetic plus binary search of adjacent encodings.",
        " * Columns: operands; + - * / statuses; + - * / bits; ordering; finite flags.",
        " */",
        "static const s_decimal_vector decimal_vectors[] = {",
    ]
    previous_label = None
    pair_count = 0
    for left_bits, right_bits, label in input_pairs():
        if label != previous_label:
            lines.append(f"    /* {label} */")
            previous_label = label
        answers = [calculate(left_bits, right_bits, operation) for operation in OPERATIONS]
        statuses = ", ".join(answer[0] for answer in answers)
        bits = ", ".join(f"UINT64_C(0x{answer[1]:016x})" for answer in answers)
        lines.extend((
            f"    {{UINT64_C(0x{left_bits:016x}), UINT64_C(0x{right_bits:016x}),",
            f"     {{{statuses}}},",
            f"     {{{bits}}},",
            f"     {compare(left_bits, right_bits)}, {int(is_finite(left_bits))}, {int(is_finite(right_bits))}}},",
        ))
        pair_count += 1
    lines.extend(("};", ""))
    return "\n".join(lines), pair_count


def main():
    """Write the corpus, or fail when committed answers are not reproducible."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="verify the committed vector file without modifying it")
    arguments = parser.parse_args()
    content, pair_count = generate()
    if arguments.check:
        if not OUTPUT_PATH.exists() or OUTPUT_PATH.read_text(encoding="utf-8") != content:
            parser.exit(1, f"{OUTPUT_PATH.name} is stale; run {Path(__file__).name}.\n")
        print(f"Script decimal vectors verified: {pair_count} pairs, {pair_count * len(OPERATIONS)} arithmetic answers.")
    else:
        OUTPUT_PATH.write_text(content, encoding="utf-8", newline="\n")
        print(f"Wrote {OUTPUT_PATH.name}: {pair_count} pairs, {pair_count * len(OPERATIONS)} arithmetic answers.")


if __name__ == "__main__":
    main()
