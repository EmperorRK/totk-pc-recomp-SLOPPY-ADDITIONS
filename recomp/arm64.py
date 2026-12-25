"""A64 instruction words: bit fields, the immediates with an encoding of their own, and finding the row of an encoding table
that a word matches (Arm Architecture Reference Manual, "A64 Instruction Set Encoding").
"""


class Unsupported(Exception):
    """An instruction word without a translation: unallocated, or from an extension the Switch's CPU does not have."""


def bits(w, low, count):
    """The count bits of w from bit low on."""
    return w >> low & (1 << count) - 1


def ones(count):
    return (1 << count) - 1


def sext(v, count):
    """The count-bit number v, or an array of them, as signed."""
    sign = 1 << count - 1
    return (v ^ sign) - sign


def rotated(v, by, width):
    """The width-bit number v rotated right."""
    return (v >> by | v << width - by) & ones(width)


def bitmask_immediate(n, imms, immr, width):
    """The immediate of a logical instruction: an element of 2, 4, ... 64 bits repeated over the width. The highest zero in
    n:NOT(imms) gives the element size, the bits of imms below it one less than the ones in it, immr their rotation."""
    size = 1 << (n << 6 | imms ^ 63).bit_length() >> 1
    count = (imms & size - 1) + 1
    if not 2 <= size <= width or count == size:
        raise Unsupported('reserved bitmask immediate')
    return rotated(ones(count), immr & size - 1, size) * (ones(width) // ones(size))


# The direct branches but BL, as (mask, value)
B = 0xFC000000, 0x14000000
B_COND = 0xFF000010, 0x54000000
CBZ = 0x7E000000, 0x34000000        # and CBNZ
TBZ = 0x7E000000, 0x36000000        # and TBNZ
DISPLACEMENT = (B, 0, 26), (B_COND, 5, 19), (CBZ, 5, 19), (TBZ, 5, 14)   # the lowest bit and width of the distance


def branch_target(w, pc):
    """Where the direct branch w at pc goes; None for any other word, BL too."""
    for (mask, value), at, width in DISPLACEMENT:
        if w & mask == value:
            return pc + 4 * sext(bits(w, at, width), width)
    return None


def pc_relative(w, pc):
    """The address ADR or ADRP makes at pc; ADRP counts pages."""
    distance = sext(bits(w, 5, 19) << 2 | bits(w, 29, 2), 21)
    return (pc & ~0xFFF) + (distance << 12) if w >> 31 else pc + distance


class Encodings:
    """An encoding table: rows of (mask, value, ...) for the words w with w & mask == value. The first match counts."""

    def __init__(self, rows):
        # By the top byte, which tells most rows apart
        self._rows = [[row for row in rows if not (row[1] ^ top << 24) & row[0] >> 24 << 24] for top in range(256)]

    def find(self, w):
        for row in self._rows[w >> 24]:
            if w & row[0] == row[1]:
                return row
        return None

    def translate(self, w, *args):
        """What the row (mask, value, name, function) of w gives for it: function(w, *args)."""
        row = self.find(w)
        if row is None:
            raise Unsupported(f'unallocated {w:08x}')
        try:
            return row[3](w, *args)
        except Unsupported:
            raise Unsupported(f'{row[2]} {w:08x}') from None
