"""Switch modules (NSO) made in memory, for tests that must not need the game's.

    m = Made(text, rodata=b'...', functions=[0x8])
    path.write_bytes(m.file)

The code is at 0 and its first word has to jump over the second, which is MOD0's offset. The given rodata and data stand at
the start of their pages; the tables a module needs come behind them, and m has their offsets.
"""
import struct

PAGE = 0x1000
RELATIVE, GLOB_DAT, JUMP_SLOT = 1027, 1025, 1026
DT_HASH, DT_STRTAB, DT_SYMTAB = 4, 5, 6
DT_PLTRELSZ, DT_RELA, DT_RELASZ, DT_JMPREL, DT_RELRSZ, DT_RELR = 2, 7, 8, 23, 0x23, 0x24
BUILD_ID = bytes.fromhex('0123456789abcdef')
RET = 0xD65F03C0


def words(*ws):
    return struct.pack(f'<{len(ws)}I', *ws)


def branch(at, to, link=False):
    """B or BL."""
    return (0x94000000 if link else 0x14000000) | (to - at >> 2) & 0x3FFFFFF


def pages(size):
    return -(-size // PAGE) * PAGE


class Made:
    """file: the NSO. ro, data: where the segments start; mod0, dynamic, rela, slots, relr: where the tables are; pointers: a word
    of data for each of functions, which a RELATIVE relocation sets to it, so that the function is a known start."""

    def __init__(self, text, rodata=b'', data=b'', functions=(), relocs=(), jump_slots=(), relr=(), bss=PAGE, build_id=BUILD_ID, symbols=()):
        """relocs: (offset, type, addend) of further relocations; jump_slots: words bound lazily, or
        (word, number of its symbol, from 1); relr: packed ones; symbols: (name, address, or None for an import)."""
        text = bytearray(text)
        self.ro = pages(len(text))
        self.mod0 = self.ro + (len(rodata) + 15 & ~15)
        self.rela = self.mod0 + 0x20
        self.slots = self.rela + 24 * (len(functions) + len(relocs))
        self.relr = self.slots + 24 * len(jump_slots)
        names = [name.encode() + b'\0' for name, _ in symbols]
        self.symbols = self.relr + 8 * len(relr)
        self.hash = self.symbols + (24 * (len(symbols) + 1) if symbols else 0)
        self.names = self.hash + (8 if symbols else 0)
        self.data = self.ro + pages(self.names + 1 + sum(map(len, names)) - self.ro)
        self.dynamic = self.data + (len(data) + 15 & ~15)
        tables = [(DT_RELA, self.rela), (DT_RELASZ, self.slots - self.rela)]
        if jump_slots:
            tables += [(DT_JMPREL, self.slots), (DT_PLTRELSZ, 24 * len(jump_slots))]
        if relr:
            tables += [(DT_RELR, self.relr), (DT_RELRSZ, 8 * len(relr))]
        if symbols:
            tables += [(DT_SYMTAB, self.symbols), (DT_STRTAB, self.names), (DT_HASH, self.hash)]
        tables.append((0, 0))
        self.pointers = [self.dynamic + 16 * len(tables) + 8 * i for i in range(len(functions))]
        entries = [(at, RELATIVE, to) for at, to in zip(self.pointers, functions)] + list(relocs) + \
            [(at, JUMP_SLOT | symbol << 32, 0) for at, symbol in (slot if isinstance(slot, tuple) else (slot, 0) for slot in jump_slots)]
        end = self.dynamic + 16 * len(tables) + 8 * len(functions)
        struct.pack_into('<I', text, 4, self.mod0)
        ro = bytearray(self.data - self.ro)
        ro[:len(rodata)] = rodata
        # the bounds of .bss and the unwind table: none
        ends = (0, 0, self.ro - self.mod0, self.ro - self.mod0, 0)
        struct.pack_into('<4s6i', ro, self.mod0 - self.ro, b'MOD0', self.dynamic - self.mod0, *ends)
        for i, entry in enumerate(entries):
            struct.pack_into('<QQq', ro, self.rela - self.ro + 24 * i, *entry)
        struct.pack_into(f'<{len(relr)}Q', ro, self.relr - self.ro, *relr)
        if symbols:
            struct.pack_into('<II', ro, self.hash - self.ro, 0, len(symbols) + 1)        # only the number of symbols counts
            at = 1
            for i, (name, (_, address)) in enumerate(zip(names, symbols), 1):
                struct.pack_into('<IBBHQQ', ro, self.symbols - self.ro + 24 * i, at, 0x12, 0, address is not None, address or 0, 0)
                ro[self.names - self.ro + at:self.names - self.ro + at + len(name)] = name
                at += len(name)
        rw = bytearray(end - self.data)
        rw[:len(data)] = data
        for i, (tag, value) in enumerate(tables):
            struct.pack_into('<QQ', rw, self.dynamic - self.data + 16 * i, tag, value)
        self.file = self._pack(bytes(text), bytes(ro), bytes(rw), bss, build_id)

    def _pack(self, text, ro, rw, bss, build_id):
        """The header, and the segments uncompressed."""
        head, at = bytearray(0x100), 0x100
        head[:4] = b'NSO0'
        for i, (offset, content) in enumerate(((0, text), (self.ro, ro), (self.data, rw))):
            struct.pack_into('<4I', head, 0x10 + 0x10 * i, at, offset, len(content), bss if i == 2 else 0)
            struct.pack_into('<I', head, 0x60 + 4 * i, len(content))
            at += len(content)
        head[0x40:0x60] = build_id.ljust(0x20, b'\0')
        return bytes(head) + text + ro + rw
