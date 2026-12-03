#!/usr/bin/env python3
"""Generate numeric formatter answers with exact rational arithmetic.

Damon V. Caskey
2026-12-03

This development helper does not call a host floating formatter or parser.
It independently intersects decimal coefficient ranges with the complete
binary64 rounding interval, then minimizes digit count, distance, and parity.
The generated C fixture lets every build run the same answers without Python.
"""

from fractions import Fraction
from functools import lru_cache
from pathlib import Path

SIGN = 1 << 63
MAXIMUM = 0x7FEFFFFFFFFFFFFF


@lru_cache(None)
def power(base, exponent):
    return Fraction(base**exponent) if exponent >= 0 else Fraction(1, base**-exponent)


def value(bits):
    exponent = (bits >> 52) & 2047
    coefficient = bits & ((1 << 52) - 1)
    if exponent:
        coefficient += 1 << 52
    return coefficient * power(2, exponent - 1075 if exponent else -1074)


def closest_integer(number):
    integer, remainder = divmod(number.numerator, number.denominator)
    twice = remainder * 2
    return integer + (twice > number.denominator or
                      (twice == number.denominator and integer & 1))


def binary_bits(number):
    negative = number < 0
    number = abs(number)
    if not number:
        return SIGN if negative else 0
    exponent = number.numerator.bit_length() - number.denominator.bit_length()
    if number < power(2, exponent):
        exponent -= 1
    spacing = max(exponent - 52, -1074)
    coefficient = closest_integer(number / power(2, spacing))
    if coefficient >= 1 << 53:
        coefficient >>= 1
        exponent += 1
    if spacing == -1074 and coefficient <= 1 << 52:
        bits = coefficient
    else:
        bits = ((exponent + 1023) << 52) | (coefficient - (1 << 52))
    assert bits <= MAXIMUM
    return bits | (SIGN if negative else 0)


def canonical(bits):
    negative = bool(bits & SIGN)
    magnitude = bits & (SIGN - 1)
    if not magnitude:
        return '-0' if negative else '0', 'CONVERSION_EXACT'
    original = value(magnitude)
    predecessor = value(magnitude - 1)
    successor = value(magnitude + 1) if magnitude < MAXIMUM else power(2, 1024)
    lower, upper = (predecessor + original) / 2, (original + successor) / 2
    inclusive = not magnitude & 1
    decade = len(str(original.numerator)) - len(str(original.denominator))
    if original < power(10, decade):
        decade -= 1
    assert power(10, decade) <= original < power(10, decade + 1)

    for digits in range(1, 18):
        candidates = []
        for exponent in range(decade - digits, decade - digits + 3):
            unit = power(10, exponent)
            left, right = lower / unit, upper / unit
            first = -(-left.numerator // left.denominator)
            last = right.numerator // right.denominator
            if not inclusive:
                first += first == left
                last -= last == right
            first = max(first, 10**(digits - 1))
            last = min(last, 10**digits - 1)
            if first > last:
                continue
            coefficient = min(last, max(first, closest_integer(original / unit)))
            number = coefficient * unit
            assert lower < number < upper or inclusive and lower <= number <= upper
            candidates.append((abs(number - original), coefficient & 1,
                               coefficient, exponent, number))
        if not candidates:
            continue
        _, _, coefficient, exponent, number = min(candidates)
        while coefficient % 10 == 0:
            coefficient //= 10
            exponent += 1
        text = str(coefficient)
        normalized = exponent + len(text) - 1
        if -4 <= normalized <= 15:
            point = len(text) + exponent
            if point <= 0:
                text = '0.' + '0' * -point + text
            elif point < len(text):
                text = text[:point] + '.' + text[point:]
            else:
                text += '0' * (point - len(text))
        else:
            text = text[0] + ('.' + text[1:] if len(text) > 1 else '')
            text += 'e' + ('+' if normalized > 0 else '-') + str(abs(normalized))
        return ('-' if negative else '') + text, (
            'CONVERSION_EXACT' if number == original else 'CONVERSION_ROUNDED')
    raise AssertionError(f'No 17-digit representation for {bits:016x}')


def main():
    ordered = dict.fromkeys((0, SIGN, 1, 2, 3, 4, 5, 6, 7, 8,
                            0x000FFFFFFFFFFFFE, 0x000FFFFFFFFFFFFF,
                            0x0010000000000000, 0x0010000000000001,
                            MAXIMUM - 1, MAXIMUM))

    def add_neighbors(center):
        magnitude = center & (SIGN - 1)
        for offset in (-1, 0, 1):
            if 0 <= magnitude + offset <= MAXIMUM:
                ordered[magnitude + offset] = None
                ordered[(magnitude + offset) | SIGN] = None

    for exponent in (-1074, -1022, -1000, -100, -53, -52, -40, -30,
                     -26, -25, -24, -23, -22, -10, -1, 0, 1, 10,
                     24, 25, 52, 53, 63, 64, 100, 1000, 1023):
        add_neighbors(binary_bits(power(2, exponent)))
    for exponent in (-308, -100, -6, -5, -4, -3, 0, 1, 14, 15, 16,
                     17, 20, 22, 23, 24, 100, 308):
        add_neighbors(binary_bits(power(10, exponent)))
    for decimal in ('0.1', '0.2', '0.3', '1.25', '1.23456789',
                    '1.234567890123456789', '999999999999999.9',
                    '1000000000000000.1', '9007199254740991',
                    '9007199254740993', '9223372036854775807',
                    '18446744073709551615'):
        add_neighbors(binary_bits(Fraction(decimal)))
    state = 0xD03C202612030001
    for _ in range(192):
        state = (state * 6364136223846793005 + 1442695040888963407) & ((1 << 64) - 1)
        bits = state
        if bits & 0x7FF0000000000000 == 0x7FF0000000000000:
            bits ^= 0x0010000000000000
        ordered[bits] = None
    lines = [
        '/* Damon V. Caskey - 2026-12-03',
        ' * Generated by generate_numeric_format_vectors.py using exact Fraction intervals.',
        ' * No host floating parser, formatter or cast supplied these expected answers. */',
        'static const struct { uint64_t bits; const char *text; ScriptConversionStatus status; }',
        'numeric_format_vectors[] = {'
    ]
    for bits in ordered:
        text, status = canonical(bits)
        lines.append(f'    {{UINT64_C(0x{bits:016x}), "{text}", {status}}},')
    lines.append('};')
    Path(__file__).with_name('test_numeric_format_vectors.inc').write_text('\n'.join(lines) + '\n')
    print(f'Generated {len(ordered)} canonical binary64 formatting answers.')


if __name__ == '__main__':
    main()
