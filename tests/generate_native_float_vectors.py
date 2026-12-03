#!/usr/bin/env python3
"""Generate binary32 bridge answers using exact independent rational math.

Author: Damon V. Caskey
Date: 2026-12-03
The oracle searches adjacent encodings and compares exact Fraction distances.
No host floating-point cast or production helper supplies an expected answer.
"""

import argparse
from fractions import Fraction
from pathlib import Path


FLOAT_SIGN = 1 << 31
DOUBLE_SIGN = 1 << 63
FLOAT_FRACTION_BITS = 23
DOUBLE_FRACTION_BITS = 52
FLOAT_FRACTION_MASK = (1 << FLOAT_FRACTION_BITS) - 1
DOUBLE_FRACTION_MASK = (1 << DOUBLE_FRACTION_BITS) - 1
FLOAT_INFINITY = 0x7F800000
DOUBLE_INFINITY = 0x7FF0000000000000
FLOAT_MAXIMUM = 0x7F7FFFFF
DOUBLE_MAXIMUM = 0x7FEFFFFFFFFFFFFF
WORD_MASK = (1 << 64) - 1
OUTPUT_PATH = Path(__file__).with_name("test_native_float_vectors.inc")


def decode(bits, fraction_bits, bias):
    """Decode a positive finite magnitude as an exact rational value."""
    significand = bits & ((1 << fraction_bits) - 1)
    exponent = bits >> fraction_bits
    if exponent:
        significand |= 1 << fraction_bits
        exponent -= bias + fraction_bits
    else:
        exponent = 1 - bias - fraction_bits
    if exponent >= 0:
        return Fraction(significand << exponent)
    return Fraction(significand, 1 << -exponent)


def nearest(value, maximum_bits, fraction_bits, bias):
    """Find the nearest representable magnitude, with even low-bit ties."""
    lower_bits = 0
    upper_bits = maximum_bits
    while lower_bits < upper_bits:
        middle_bits = (lower_bits + upper_bits + 1) // 2
        if decode(middle_bits, fraction_bits, bias) <= value:
            lower_bits = middle_bits
        else:
            upper_bits = middle_bits - 1
    lower_value = decode(lower_bits, fraction_bits, bias)
    if lower_value == value:
        return lower_bits
    upper_bits = lower_bits + 1
    lower_distance = value - lower_value
    upper_distance = decode(upper_bits, fraction_bits, bias) - value
    if lower_distance < upper_distance:
        return lower_bits
    if upper_distance < lower_distance:
        return upper_bits
    return lower_bits if lower_bits % 2 == 0 else upper_bits


def widen(bits):
    """Preserve a binary32 value or special payload exactly in binary64."""
    magnitude = bits & ~FLOAT_SIGN
    sign = DOUBLE_SIGN if bits & FLOAT_SIGN else 0
    if magnitude >= FLOAT_INFINITY:
        return sign | DOUBLE_INFINITY | ((magnitude & FLOAT_FRACTION_MASK) << 29)
    value = decode(magnitude, FLOAT_FRACTION_BITS, 127)
    return sign | nearest(value, DOUBLE_MAXIMUM, DOUBLE_FRACTION_BITS, 1023)


def narrow(bits):
    """Reject invalid magnitudes before one nearest-even binary32 rounding."""
    magnitude = bits & ~DOUBLE_SIGN
    if magnitude >= DOUBLE_INFINITY:
        return "NATIVE_FLOAT_NONFINITE", 0
    value = decode(magnitude, DOUBLE_FRACTION_BITS, 1023)
    if value > decode(FLOAT_MAXIMUM, FLOAT_FRACTION_BITS, 127):
        return "NATIVE_FLOAT_RANGE", 0
    sign = FLOAT_SIGN if bits & DOUBLE_SIGN else 0
    return "NATIVE_FLOAT_OK", sign | nearest(value, FLOAT_MAXIMUM, FLOAT_FRACTION_BITS, 127)


def random_words():
    """Yield stable integer-only random words without library RNG changes."""
    state = 0xDC03F10A75E61B29
    while True:
        state ^= state >> 12
        state ^= (state << 25) & WORD_MASK
        state ^= state >> 27
        state &= WORD_MASK
        yield (state * 0x2545F4914F6CDD1D) & WORD_MASK


def corpus():
    """Collect exact endpoints, both sides of ties, special values, and noise."""
    narrow_inputs = set()
    wide_inputs = set()
    edges = (
        0, 1, 2, 3, 4, 5, 0x003FFFFF, 0x00400000, 0x007FFFFD,
        0x007FFFFE, 0x007FFFFF, 0x00800000, 0x00800001, 0x00800002,
        0x3EFFFFFF, 0x3F000000, 0x3F000001, 0x3F7FFFFF, 0x3F800000,
        0x3F800001, 0x3F800002, 0x40000000, 0x40400000, 0x4B800000,
        0x5E800000, 0x5F000000, 0x7F000000, 0x7F7FFFFD,
        0x7F7FFFFE, FLOAT_MAXIMUM,
    )

    def add_neighborhood(double_bits):
        for offset in (-1, 0, 1):
            magnitude = double_bits + offset
            if 0 <= magnitude <= DOUBLE_MAXIMUM:
                narrow_inputs.add(magnitude)
                narrow_inputs.add(magnitude | DOUBLE_SIGN)

    def add_float(bits):
        for sign in (0, FLOAT_SIGN):
            wide_inputs.add(bits | sign)
        if bits >= FLOAT_INFINITY:
            return
        add_neighborhood(widen(bits))
        if bits < FLOAT_MAXIMUM:
            midpoint = (decode(bits, FLOAT_FRACTION_BITS, 127)
                        + decode(bits + 1, FLOAT_FRACTION_BITS, 127)) / 2
            midpoint_bits = nearest(midpoint, DOUBLE_MAXIMUM, DOUBLE_FRACTION_BITS, 1023)
            add_neighborhood(midpoint_bits)

    for bits in edges:
        add_float(bits)
    for bits in (FLOAT_INFINITY, 0x7F800001, 0x7FA00001, 0x7FC00000, 0x7FFFFFFF):
        add_float(bits)
    for bits in (0, 1, DOUBLE_MAXIMUM, DOUBLE_INFINITY, 0x7FF0000000000001,
                 0x7FF4000000000001, 0x7FF8000000000000, 0x7FFFFFFFFFFFFFFF):
        narrow_inputs.add(bits)
        narrow_inputs.add(bits | DOUBLE_SIGN)

    words = random_words()
    for index in range(512):
        word = next(words)
        narrow_inputs.add(word)
        wide_inputs.add(word & 0xFFFFFFFF)
        if index % 4 == 0:
            add_float((word & 0x7FFFFFFF) % (FLOAT_MAXIMUM + 1))
    return sorted(narrow_inputs), sorted(wide_inputs)


def generate():
    """Render both directions with independently computed fixed answers."""
    narrow_inputs, wide_inputs = corpus()
    lines = [
        "/* Generated by tests/generate_native_float_vectors.py. Do not edit.",
        " * Author: Damon V. Caskey. Date: 2026-12-03.",
        " * Exact rational decoding and neighboring-encoding distance comparison.",
        " */",
        "static const s_native_narrow_vector native_narrow_vectors[] = {",
    ]
    for bits in narrow_inputs:
        status, result = narrow(bits)
        wide_result = widen(result) if status == "NATIVE_FLOAT_OK" else 0
        lines.append(f"    {{UINT64_C(0x{bits:016x}), {status}, UINT32_C(0x{result:08x}), UINT64_C(0x{wide_result:016x})}},")
    lines.extend(("};", "", "static const s_native_wide_vector native_wide_vectors[] = {"))
    for bits in wide_inputs:
        lines.append(f"    {{UINT32_C(0x{bits:08x}), UINT64_C(0x{widen(bits):016x})}},")
    lines.extend(("};", ""))
    return "\n".join(lines), len(narrow_inputs), len(wide_inputs)


def main():
    """Write vectors, or prove the checked-in corpus is reproducible."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="check without modifying the vector file")
    arguments = parser.parse_args()
    content, narrow_count, wide_count = generate()
    if arguments.check:
        if not OUTPUT_PATH.exists() or OUTPUT_PATH.read_text(encoding="utf-8") != content:
            parser.exit(1, f"{OUTPUT_PATH.name} is stale; run {Path(__file__).name}.\n")
        action = "Verified"
    else:
        OUTPUT_PATH.write_text(content, encoding="utf-8", newline="\n")
        action = "Wrote"
    print(f"{action} native float vectors: {narrow_count} narrow, {wide_count} widen.")


if __name__ == "__main__":
    main()
