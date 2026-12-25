"""A guest module as the generator works on it: the NSO at its base address, .text as instruction words, the function
starts the file names, and its instructions in C.

Addresses here are guest addresses (base + image offset) unless a name or a comment says offset.
"""
import struct
from functools import lru_cache

import numpy as np

from arm64 import DISPLACEMENT, Unsupported, bits, sext
from ctext import number
from ehframe import DATA_RELATIVE, SDATA4, Reader
from lifter import Insn, lift
from nso import DT_INIT, DT_INIT_ARRAY, DT_INIT_ARRAYSZ, Nso, R_AARCH64_RELATIVE

RET = 0xD65F03C0
STT_FUNC = 2   # ELF symbol type of a function
LIFT_CACHE = 1 << 16   # instructions a module keeps in C: the passes come back to near ones only


def _words(image, start, end):
    """The instruction words at the image offsets [start, end), a view of image."""
    return np.frombuffer(image, dtype='<u4', count=(end - start) // 4, offset=start)


def _cached_lift(words, lo):
    """The function Module.lift is. It holds no reference to the module, so a module is freed when its last user goes."""
    @lru_cache(LIFT_CACHE)
    def lifted(a):
        try:
            return lift(int(words[(a - lo) >> 2]), a)
        except Unsupported as e:
            return Insn('trap', f'rt_udf(c, {number(a)}); /* {e} */')
    return lifted


class Module:
    """name; nso: the file (recomp/nso.py); base; image: its bytes; plugin: it is a mod's code module; lo, hi: the lifted
    range; words: that range as a numpy array; lift(a): the instruction at a as an Insn, one the lifter does not
    know as an rt_udf trap."""

    def __init__(self, name, path, base, plugin=False, image=None, rets=(), seeds=(), code_end=None):
        """A plugin whose init has run (recomp/patches.py `plugin`) comes with its image from after that: .text is taken
        from there, since the file has zeros where the init writes hook stubs and trampolines. rets: offsets of words to
        lift as `ret`, the b of an inline hook's stub to its trampoline; seeds: offsets of further function starts.
        code_end: the offset to lift up to, in the padding between .text and .rodata, where the new code of a patch file
        goes (recomp/patches.py `code`)."""
        self.name, self.base, self.plugin = name, base, plugin
        self.nso = Nso(str(path))
        start, size = self.nso.text
        end = start + size
        content = self.nso.image
        if image is not None:
            if len(image) < end:
                raise ValueError(f'{name}: the image after the init is shorter than its .text')
            content = bytearray(content)
            content[start:end] = image[start:end]
            for off in rets:
                struct.pack_into('<I', content, off, RET)
        self.image = bytes(content)
        if code_end is not None:
            if code_end % 4 or not end <= code_end <= self.nso.rodata[0]:
                raise ValueError(f'{name}: code end {code_end:#x} lies outside the padding after .text')
            end = code_end
        self.lo, self.hi = base + start, base + end
        self.extra_seeds = [base + off for off in seeds]
        self.entries = []   # further function starts, of the patch table's `entry` lines (recomp/discover.py)
        self._reads = None
        self._load_text()

    def _load_text(self):
        self.words = _words(self.image, self.lo - self.base, self.hi - self.base)
        self.lift = _cached_lift(self.words, self.lo)

    # ---- memory

    def in_text(self, a):
        """a is the address of an instruction."""
        return self.lo <= a < self.hi and not a & 3

    def in_image(self, a, n=1):
        """The n bytes at a lie in the module."""
        return 0 <= a - self.base <= len(self.image) - n

    def word(self, a):
        """The instruction word at a."""
        return int(self.words[(a - self.lo) >> 2])

    def read(self, a, n, signed=False):
        """The n-byte little-endian integer at a, as the file has it: without the relocations."""
        off = a - self.base
        if self._reads is not None:
            self._reads.append((off, off + n))
        return int.from_bytes(self.image[off:off + n], 'little', signed=signed)

    def record_reads(self, reads):
        """From now on read() appends the offsets [start, end) of what it returns to the list reads, also through an
        overlay. The jump tables (recomp/jumptables.py) take these bytes as constants, and gen.py lists them in
        folded.txt."""
        self._reads = reads

    def overlay(self, words):
        """The module with other words in .text, {address: word}: what a plugin's init wrote there as new code
        (recomp/patches.py `code`). The rest is shared with this one."""
        content = bytearray(self.image)
        for a, word in words.items():
            if not self.in_text(a):
                raise ValueError(f'{self.name}: overlay word {a:#x} outside .text')
            struct.pack_into('<I', content, a - self.base, word)
        other = object.__new__(type(self))
        other.__dict__.update(self.__dict__, image=bytes(content))
        other._load_text()
        return other

    # ---- function starts

    def direct_branches(self):
        """(sources, targets): the address of each direct branch in the lifted range, not of BL, and where it goes."""
        words = self.words.astype(np.int64)
        sources, targets = [], []
        for (mask, value), at, width in DISPLACEMENT:
            i = np.flatnonzero(words & mask == value)
            sources.append(self.lo + 4 * i)
            targets.append(sources[-1] + 4 * sext(bits(words[i], at, width), width))
        return np.concatenate(sources), np.concatenate(targets)

    def eh_frame_functions(self):
        """The functions with unwind information, from the search table in .eh_frame_hdr (LSB Core, "Exception Frames"):
        a version byte, the encodings of three things, and those: the address of .eh_frame, the number of table entries,
        and the table, a pair of function and unwind record each."""
        section, end = self.nso.eh_start, min(self.nso.eh_end, len(self.image))
        if not 0 < section < end:   # exlaunch's MOD0 gives an empty range
            return []
        frame_enc, count_enc, table_enc = self.image[section + 1:section + 4]
        r = Reader(self.image, section + 4, section)
        r.pointer(frame_enc)
        count = r.number(count_enc)
        if table_enc == DATA_RELATIVE | SDATA4:   # what linkers write
            starts = np.frombuffer(self.image, dtype='<i4', count=2 * count, offset=r.pos)[::2].astype(np.int64)
            return (starts + self.base + section).tolist()
        return [self.base + r.pointer(table_enc) for _ in range(2 * count)][::2]

    def init_functions(self):
        """DT_INIT and the functions of DT_INIT_ARRAY. rtld calls DT_INIT, and the code there calls the others through
        the array, so no branch names them. An array entry gets its address from a RELATIVE relocation; without one it
        holds the address itself."""
        n, dyn = self.nso, self.nso.dyn
        offsets = [dyn[DT_INIT]] if dyn.get(DT_INIT) else []
        array = dyn.get(DT_INIT_ARRAY)
        if array:
            relocated = {off: addend for off, kind, _, addend in n.relocs if kind == R_AARCH64_RELATIVE}
            offsets += [relocated[off] if off in relocated else n.u64(off)
                        for off in range(array, array + dyn.get(DT_INIT_ARRAYSZ, 0), 8)]
        return [self.base + off for off in offsets]

    def seeds(self):
        """The function starts the file names, in ascending order: functions with unwind information, exported functions
        and every address in .text that a RELATIVE relocation puts into data (vtables, callbacks), with extra_seeds. For
        a plugin also its init functions, as exlaunch's DT_INIT starts inside what discovery would take for one
        function."""
        starts = {*self.eh_frame_functions(), *self.extra_seeds}
        starts.update(self.base + value for _, info, _, value, _ in self.nso.exports() if info & 0xF == STT_FUNC)
        starts.update([self.base + addend for _, kind, _, addend in self.nso.relocs if kind == R_AARCH64_RELATIVE])
        if self.plugin:
            starts.update(self.init_functions())
        return sorted(filter(self.in_text, starts))
