"""Exception tables: the pointers DWARF encodes and the landing pads of a module (LSB Core, "Exception Frames"; the
Itanium C++ ABI's "Exception Handling Tables" for the language-specific data area, LSDA).

Offsets are image offsets.
"""
OMIT = 0xFF
ABSOLUTE, PC_RELATIVE, DATA_RELATIVE = 0x00, 0x10, 0x30   # what a value counts from: bits 4 to 6 of an encoding
SDATA4 = 0x0B
FIXED = {0x00: (8, False), 0x02: (2, False), 0x03: (4, False), 0x04: (8, False),   # format: (bytes, signed)
         0x0A: (2, True), SDATA4: (4, True), 0x0C: (8, True)}
ULEB, SLEB = 0x01, 0x09


class Reader:
    """Reads a byte string from pos on. data: what DATA_RELATIVE pointers count from."""

    def __init__(self, img, pos, data=0):
        self.img, self.pos, self.data = img, pos, data

    def uint(self, n, signed=False):
        self.pos += n
        return int.from_bytes(self.img[self.pos - n:self.pos], 'little', signed=signed)

    def leb(self, signed=False):
        """A LEB128 number: seven bits a byte, low ones first, the top bit set on all bytes but the last."""
        value = width = 0
        more = True
        while more:
            byte = self.img[self.pos]
            self.pos += 1
            value |= (byte & 0x7F) << width
            width += 7
            more = byte & 0x80
        return value - (1 << width) if signed and byte & 0x40 else value

    def pointer(self, enc):
        """The pointer here in encoding enc; None for a null one."""
        at, form, relative = self.pos, enc & 0x0F, enc & 0x70
        if form in (ULEB, SLEB):
            value = self.leb(form == SLEB)
        elif form in FIXED:
            value = self.uint(*FIXED[form])
        else:
            raise ValueError(f'unsupported pointer encoding {enc:#x} at image offset {at:#x}')
        if not value and relative:
            return None
        return value + (at if relative == PC_RELATIVE else self.data if relative == DATA_RELATIVE else 0)

    def number(self, enc):
        """A plain number in the format of enc."""
        return self.pointer(enc & 0x0F)


def _common(img, body):
    """(pointer encoding, LSDA encoding or OMIT) of the functions under the common information entry at body, the
    offset behind its id."""
    version, end = img[body], img.index(0, body + 1)
    augmentation = img[body + 1:end].decode('latin-1')
    r = Reader(img, end + 1)
    r.leb()   # code and data alignment, return address register
    r.leb(signed=True)
    r.uint(1) if version == 1 else r.leb()
    pointers, lsda = ABSOLUTE, OMIT
    if augmentation.startswith('z'):
        r.leb()
        for letter in augmentation[1:]:
            if letter == 'P':   # personality routine
                r.number(r.uint(1))
            elif letter == 'L':
                lsda = r.uint(1)
            elif letter == 'R':
                pointers = r.uint(1)
    return pointers, lsda


def functions_with_lsda(img, hdr):
    """[(function, its LSDA)] from the .eh_frame that the .eh_frame_hdr at hdr points to."""
    out, commons = [], {}
    pos = Reader(img, hdr + 4, hdr).pointer(img[hdr + 1])
    while pos is not None and pos + 8 <= len(img):
        r = Reader(img, pos)
        length = r.uint(4)
        if length in (0, 0xFFFFFFFF):
            break
        body = r.pos
        back = r.uint(4)   # 0: a common entry; else the distance back to the one of this function
        if not back:
            commons[pos] = _common(img, r.pos)
        elif commons.get(body - back, (0, OMIT))[1] != OMIT:
            pointers, encoding = commons[body - back]
            function = r.pointer(pointers)
            r.number(pointers)   # size
            r.leb()              # augmentation length
            lsda = r.pointer(encoding)
            if lsda:
                out.append((function, lsda))
        pos = body + length
    return out


def call_sites(img, function, lsda):
    """[(start, end, landing pad)] of the calls in function that have a landing pad."""
    r = Reader(img, lsda)
    encoding = r.uint(1)
    pads = function if encoding == OMIT else r.pointer(encoding)
    if r.uint(1) != OMIT:
        r.leb()   # offset of the type table
    encoding = r.uint(1)
    size = r.leb()
    end, out = r.pos + size, []
    while r.pos < end:
        start, length, pad = (r.number(encoding) for _ in range(3))
        r.leb()   # action
        if pad:
            out.append((function + start, function + start + length, pads + pad))
    return out


def landing_pads(img, hdr, end):
    """{landing pad: [(start, end) of the calls that can unwind to it]} for a module with its .eh_frame_hdr in
    [hdr, end)."""
    out = {}
    if 0 < hdr < min(len(img), end):   # exlaunch's MOD0 gives an empty range
        for function, lsda in functions_with_lsda(img, hdr):
            for start, stop, pad in call_sites(img, function, lsda):
                out.setdefault(pad, []).append((start, stop))
    return out
