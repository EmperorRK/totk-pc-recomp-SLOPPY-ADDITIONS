"""NSO files: the executables of a Switch ExeFS (main, rtld, sdk, subsdk0-9) and of mods.

An NSO is a 0x100-byte header and three segments, .text, .rodata and .data, each stored plain or as an LZ4 block. Loaded,
the segments lie at their own offsets of one image, with .bss behind .data. The word at offset 4 of the image points to
MOD0, which points to the ELF dynamic section, .bss and .eh_frame_hdr. All numbers are little-endian.

Nso reads the header, the image, MOD0 and the dynamic section when it opens a file. The symbols and the relocations, half
a million in the game's main, are read when someone first asks for them: the emit workers of recomp/gen.py never do.
"""
import struct
import sys
from collections import Counter
from functools import cached_property

import lz4.block

# ELF dynamic section tags (System V gABI, "Dynamic Section") and the GNU hash table's
SHN_UNDEF = 0   # the section number of a symbol another module defines
DT_NULL = 0
DT_NEEDED = 1
DT_PLTRELSZ = 2
DT_HASH = 4
DT_STRTAB = 5
DT_SYMTAB = 6
DT_RELA = 7
DT_RELASZ = 8
DT_STRSZ = 10
DT_INIT = 12
DT_JMPREL = 23
DT_INIT_ARRAY = 25
DT_INIT_ARRAYSZ = 27
DT_RELRSZ = 0x23
DT_RELR = 0x24
DT_GNU_HASH = 0x6FFFFEF5
DT_RELACOUNT = 0x6FFFFFF9

# Relocation types (ELF for the Arm 64-bit Architecture, "Dynamic relocations")
R_AARCH64_ABS64 = 0x101
R_AARCH64_GLOB_DAT = 0x401
R_AARCH64_JUMP_SLOT = 0x402
R_AARCH64_RELATIVE = 0x403

PAGE = 0x1000
SEGMENTS = ('.text', '.rodata', '.data')
# Header fields: a segment's record is {file offset, image offset, size in memory, alignment or .bss size}
HEADER_SIZE = 0x100
H_FLAGS, H_SEGMENTS, H_BSS_SIZE, H_BUILD_ID, H_STORED_SIZES = 0x0C, 0x10, 0x3C, 0x40, 0x60

ELF_SYM = struct.Struct('<IBBHQQ')   # st_name, st_info, st_other, st_shndx, st_value, st_size
ELF_RELA = struct.Struct('<QQq')     # r_offset, r_info (symbol << 32 | type), r_addend
DYN_ENTRY = struct.Struct('<QQ')     # d_tag, d_val
U32 = struct.Struct('<I')
U64 = struct.Struct('<Q')


class NsoError(ValueError):
    """The file is no NSO this reader understands."""


class Nso:
    """A loaded NSO. Every offset is an offset into the image.

    image                 bytearray, whole pages: the segments and a zeroed .bss
    text, rodata, data    (offset, size) of each segment
    bss_size, size        bytes of .bss, bytes of the image
    build_id              hex, without its trailing zero bytes
    dynamic, bss_start, bss_end, eh_start, eh_end, module_obj     MOD0's pointers (eh: .eh_frame_hdr)
    dyn                   {tag: value} of the dynamic section, the first entry of a tag
    needed                the DT_NEEDED library names
    syms                  [(name, st_info, st_shndx, value, size)] of .dynsym
    relocs                [(offset, type, symbol index, addend)]: DT_RELA, then DT_JMPREL, then DT_RELR
    """

    def __init__(self, path):
        with open(path, 'rb') as f:
            raw = f.read()
        if len(raw) < HEADER_SIZE or raw[:4] != b'NSO0':
            raise NsoError(f'{path}: not an NSO file')
        self.path = path
        self.build_id = raw[H_BUILD_ID:H_BUILD_ID + 0x20].rstrip(b'\0').hex()
        self.bss_size, = U32.unpack_from(raw, H_BSS_SIZE)
        parts = [self._segment(raw, i) for i in range(len(SEGMENTS))]
        self.text, self.rodata, self.data = [(at, len(content)) for at, content in parts]
        self.size = -(-(sum(self.data) + self.bss_size) // PAGE) * PAGE
        self.image = bytearray(self.size)
        for name, (at, content) in zip(SEGMENTS, parts):
            if at + len(content) > self.size:
                raise NsoError(f'{path}: {name} ends at {at + len(content):#x}, past the image ({self.size:#x})')
            self.image[at:at + len(content)] = content
        self._read_mod0()
        self._read_dynamic()

    def _segment(self, raw, i):
        """(image offset, content) of segment i."""
        start, at, size = struct.unpack_from('<3I', raw, H_SEGMENTS + 0x10 * i)
        stored, = U32.unpack_from(raw, H_STORED_SIZES + 4 * i)
        flags, = U32.unpack_from(raw, H_FLAGS)
        content = raw[start:start + stored]
        if len(content) != stored:
            raise NsoError(f'{self.path}: the file ends inside {SEGMENTS[i]}')
        if flags >> i & 1:   # bits 0-2: the segment is an LZ4 block
            try:
                content = lz4.block.decompress(content, uncompressed_size=size)
            except lz4.block.LZ4BlockError as e:
                raise NsoError(f'{self.path}: {SEGMENTS[i]} does not decompress: {e}') from None
        return at, content

    def _read_mod0(self):
        at = self.u32(4)
        if self.image[at:at + 4] != b'MOD0':
            raise NsoError(f'{self.path}: no MOD0 at {at:#x}')
        # the pointers are signed and relative to MOD0 itself
        (self.dynamic, self.bss_start, self.bss_end, self.eh_start, self.eh_end,
         self.module_obj) = (at + rel for rel in struct.unpack_from('<6i', self.image, at + 4))

    def _read_dynamic(self):
        self.dyn, names = {}, []
        at = self.dynamic
        while True:
            if not 0 <= at <= self.size - DYN_ENTRY.size:
                raise NsoError(f'{self.path}: the dynamic section at {self.dynamic:#x} has no end')
            tag, value = DYN_ENTRY.unpack_from(self.image, at)
            if tag == DT_NULL:
                break
            if tag == DT_NEEDED:
                names.append(value)
            self.dyn.setdefault(tag, value)
            at += DYN_ENTRY.size
        self.strtab = self.dyn.get(DT_STRTAB, 0)
        self.needed = [self.cstr(self.strtab + n) for n in names]

    # ---- reading the image

    def u32(self, off):
        return U32.unpack_from(self.image, off)[0]

    def u64(self, off):
        return U64.unpack_from(self.image, off)[0]

    def cstr(self, off):
        """The zero-terminated string at off."""
        return self.image[off:self.image.index(0, off)].decode('utf-8', 'replace')

    # ---- symbols

    def symbol_count(self):
        """Entries of .dynsym. The section has no size of its own: DT_HASH has one chain word per symbol; without it
        (sdk and subsdk0 of 1.4.3), the symbols end with the DT_GNU_HASH chain that reaches furthest."""
        if DT_HASH in self.dyn:
            return self.u32(self.dyn[DT_HASH] + 4)
        table = self.dyn.get(DT_GNU_HASH)
        if table is None:
            return 0
        nbuckets, first, bloom_words = struct.unpack_from('<3I', self.image, table)
        buckets = table + 16 + 8 * bloom_words
        sym = max(struct.unpack_from(f'<{nbuckets}I', self.image, buckets), default=0)
        if sym < first:   # every bucket is empty: only the symbols the table leaves out
            return first
        chain = buckets + 4 * nbuckets   # one word per symbol from `first` on; bit 0 marks the last of a chain
        while not self.u32(chain + 4 * (sym - first)) & 1:
            sym += 1
        return sym + 1

    @cached_property
    def syms(self):
        table, count = self.dyn.get(DT_SYMTAB), self.symbol_count()
        if table is None or not count:
            return []
        entries = memoryview(self.image)[table:table + ELF_SYM.size * count]
        return [(self.cstr(self.strtab + name), info, shndx, value, size)
                for name, info, _, shndx, value, size in ELF_SYM.iter_unpack(entries)]

    def _named(self, defined):
        """The symbols with a name that this module defines, or those it wants from others (st_shndx is SHN_UNDEF)."""
        return [sym for sym in self.syms if sym[0] and (sym[2] != SHN_UNDEF) == defined]

    def imports(self):
        return self._named(defined=False)

    def exports(self):
        return self._named(defined=True)

    # ---- relocations

    @cached_property
    def relocs(self):
        """(offset, type, symbol, addend) of each: those for data, those of the PLT, then the packed ones."""
        return [*self._rela(DT_RELA, DT_RELASZ), *self._rela(DT_JMPREL, DT_PLTRELSZ),
                *((at, R_AARCH64_RELATIVE, 0, self.u64(at)) for at in self._relr_offsets())]

    def _rela(self, address_tag, size_tag):
        """The Elf64_Rela records of one table. r_info has the symbol in its upper half and the type in its lower."""
        at = self.dyn.get(address_tag)
        if at is None:
            return
        whole = self.dyn[size_tag] - self.dyn[size_tag] % ELF_RELA.size
        for place, info, addend in ELF_RELA.iter_unpack(memoryview(self.image)[at:at + whole]):
            symbol, kind = divmod(info, 1 << 32)
            yield place, kind, symbol, addend

    def _relr_offsets(self):
        """The words DT_RELR relocates (1.4.3), all RELATIVE with the addend in the word itself. An even entry is the
        offset of one word. An odd entry covers the 63 words after those of the entry before it: its bit k + 1 is word k."""
        if DT_RELR not in self.dyn:
            return
        start, count = self.dyn[DT_RELR], self.dyn[DT_RELRSZ] // 8
        following = 0
        for entry in struct.unpack_from(f'<{count}Q', self.image, start):
            if not entry & 1:
                yield entry
                following = entry + 8
                continue
            at, todo = following, entry >> 1
            while todo:
                if todo & 1:
                    yield at
                at += 8
                todo >>= 1
            following += 63 * 8


def main(paths):
    for path in paths:
        n = Nso(path)
        print(f'{path}: build {n.build_id[:16]}, image {n.size:#x}')
        print('  ' + ', '.join(f'{name} {at:#x}+{size:#x}' for name, (at, size) in
                               zip(SEGMENTS, (n.text, n.rodata, n.data))) + f', .bss {n.bss_size:#x}')
        print(f'  needs {", ".join(n.needed) or "nothing"}')
        print(f'  {len(n.syms)} symbols ({len(n.imports())} imported, {len(n.exports())} exported)')
        kinds = Counter(kind for _, kind, _, _ in n.relocs)
        print('  relocations: ' + (', '.join(f'{kinds[kind]} of type {kind}' for kind in sorted(kinds)) or 'none'))


if __name__ == '__main__':
    main(sys.argv[1:])
