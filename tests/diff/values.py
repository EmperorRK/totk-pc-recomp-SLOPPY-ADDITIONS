"""Operands for the differential tests: numbers near every edge of the integer and floating-point formats.

A worker makes a pool of them once and then draws whole register files by index, which costs next to nothing per case.
"""
import itertools

import numpy as np

V_POOL = X_POOL = 1 << 15
# FPCR: DN, FZ and AHP in every combination with the four rounding modes
FPCRS = np.array([dn << 25 | fz << 24 | mode << 22 | ahp << 26
                  for dn, fz, mode, ahp in itertools.product((0, 1), (0, 1), range(4), (0, 1))], dtype=np.uint64)
FORMATS = {16: (5, 10), 32: (8, 23), 64: (11, 52)}   # bits of the exponent and the fraction


def float_edges(size):
    """Zero, subnormals, infinities, NaNs, the ends of the integer types, halves, and what sits on or beside a rounding
    step of a narrower format; all with both signs."""
    exponent, fraction = FORMATS[size]
    bias, top = (1 << exponent - 1) - 1, (1 << exponent) - 1
    exponents = {0, 1, 2, top - 1, top, bias - fraction - 1, bias - fraction, bias - 2, bias - 1, bias, bias + 1,
                 bias + fraction, bias + fraction + 1}
    exponents |= {bias + n for n in (7, 8, 15, 16, 31, 32, 63, 64)}
    ones = (1 << fraction) - 1
    fractions = {0, 1, 2, ones, ones - 1, 1 << fraction - 1, (1 << fraction - 1) - 1, (1 << fraction - 1) + 1}
    for narrower, (e, f) in FORMATS.items():
        if narrower < size:
            small = (1 << e - 1) - 1
            exponents |= {bias + d for d in (-small - f - 1, -small - f, -small, 1 - small, small, small + 1)}
            step = 1 << fraction - f   # one unit of the narrower fraction
            fractions |= {step // 2, step // 2 - 1, step // 2 + 1, step, step + step // 2, ones - step // 2,
                          ones - step // 2 + 1, ones - step + 1}
    return np.array(sorted(s << size - 1 | e << fraction | f for s in (0, 1) for e in exponents if 0 <= e <= top
                           for f in fractions), dtype=np.uint64)


def integer_edges(size):
    ones, top = (1 << size) - 1, 1 << size - 1
    near = {0, 1, 2, 3, top - 1, top, top + 1, ones, ones - 1, size - 1, size, size + 1, 1 << size // 2,
            (1 << size // 2) - 1, 0x7F, 0x80, 0xFF, 0x5555555555555555 & ones}
    return np.array(sorted({v & ones for n in near for v in (n, -n)}), dtype=np.uint64)


def integers(rng, count, size):
    """Numbers of size bits: edges, any length of ones and zeros, plain random ones."""
    any_bits = rng.integers(0, 1 << 64, count, dtype=np.uint64)
    length = rng.integers(1, size + 1, count, dtype=np.uint64)
    short = any_bits >> (np.uint64(64) - length)
    choices = [rng.choice(integer_edges(size), count), short, ~short, any_bits]
    return np.choose(rng.integers(0, 4, count), choices) & np.uint64((1 << size) - 1)


def floats(rng, count, size):
    """Numbers of a floating-point format: edges, ones of like size, small numbers with few digits, any bits."""
    exponent, fraction = FORMATS[size]
    bias = (1 << exponent - 1) - 1
    bits = rng.integers(0, 1 << 64, count, dtype=np.uint64)
    sign = bits >> np.uint64(63) << np.uint64(size - 1)
    fractions = bits & np.uint64((1 << fraction) - 1)
    near_one = rng.integers(bias - 4, bias + 5, count).astype(np.uint64) << np.uint64(fraction)
    round_numbers = fractions & np.uint64(~((1 << fraction - 4) - 1) & (1 << fraction) - 1)
    edges = float_edges(size)
    top = (1 << exponent) - 1
    special = edges[np.isin(edges >> np.uint64(fraction) & np.uint64(top), (0, top))]   # 0, subnormal, infinite, NaN
    plain_special = special[np.isin(special & np.uint64((1 << fraction) - 1), (0, 1))]
    choices = [rng.choice(edges, count), rng.choice(edges, count), rng.choice(special, count), rng.choice(plain_special, count), sign | near_one | fractions,
               sign | near_one | round_numbers, bits & np.uint64((1 << size) - 1)]
    return np.choose(rng.integers(0, len(choices), count), choices)


def join(lanes, size):
    """Rows of lanes, the first one lowest, as rows of 64-bit words."""
    return lanes.astype(f'<u{size // 8}').reshape(len(lanes), -1).view('<u8')


class Pool:
    def __init__(self, rng):
        self.rng = rng
        kinds = [(floats, 32), (floats, 32), (floats, 64), (floats, 64), (floats, 16), *((integers, s) for s in (8, 16, 32, 64))]
        n = V_POOL // len(kinds) + 1
        v = np.concatenate([join(make(rng, n * 128 // size, size).reshape(n, -1), size) for make, size in kinds])
        v[rng.random(len(v)) < 0.15, 1] = 0   # as a 64-bit result leaves it
        self.v = v
        # every other v so that ints and floats are equally likely, whatever the format
        self.x = np.concatenate([integers(rng, X_POOL // 2, 64), integers(rng, X_POOL // 4, 32),
                                 floats(rng, X_POOL // 8, 32), floats(rng, X_POOL // 8, 64)])

    def fill(self, states, x, sp, nzcv, fpcr, v):
        """Random registers into rows of states; the other arguments are the places of the fields (engine.py)."""
        rng, n = self.rng, len(states)
        states[:, x] = self.x[rng.integers(0, len(self.x), (n, 31))]
        states[:, sp] = 0
        states[:, nzcv] = rng.integers(0, 16, n, dtype=np.uint64) << np.uint64(28)
        states[:, fpcr] = np.where(rng.random(n) < 0.3, 0, rng.choice(FPCRS, n))
        states[:, v] = self.v[rng.integers(0, len(self.v), (n, 32))].reshape(n, 64)

    def relate(self, v, d, n, a, m):
        """Makes one source of an instruction depend on another: the same number, the opposite one, the next one, or one whose
        product with it is at the smallest normal number. Random operands hardly ever meet in sums that cancel, compares
        that are nearly equal, or products that become normal only by rounding."""
        rng = self.rng
        source, other = (n, m) if rng.random() < 0.6 else rng.choice((d, n, a, m), 2)
        size = int(rng.choice((16, 32, 64)))
        lanes = v[2 * source:2 * source + 2].copy().view(f'<u{size // 8}')
        one = lanes.dtype.type(1)
        kind = rng.integers(0, 6)
        if kind == 1:
            lanes ^= one << lanes.dtype.type(size - 1)
        elif kind == 2:
            lanes += one
        elif kind == 3:
            lanes -= one
        elif kind > 3 and size > 16:
            numbers = lanes.view(f'<f{size // 8}')
            with np.errstate(all='ignore'):
                numbers[:] = np.finfo(numbers.dtype).tiny / numbers
            lanes += lanes.dtype.type(rng.integers(0, 2))
        v[2 * other:2 * other + 2] = lanes.view('<u8')
