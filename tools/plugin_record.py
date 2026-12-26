"""What a plugin of a mod did in its service run (totk.exe --plugin-init, runtime/plugin_record.c), as tools/exefs_plugins.py
reads it: record.json, and the memory of each plugin after its init and before it.

All addresses are the guest's own, as numbers. `name` gives them the form people read, "plugin0+0x1f0".
"""
import json
import struct
from functools import cached_property
from pathlib import Path

from modcode import NOP, reference
from nso import Nso

LDR_X17_8, LDR_X17_12 = 0x58000051, 0x58000071   # ldr x17, #8; ldr x17, #12
ADR_X30_16, BR_X17 = 0x1000009E, 0xD61F0220      # adr x30, #16; br x17
BRK = 0xD4200000


def number(value):
    """The record has addresses as text in hex and small numbers as they are."""
    return int(value, 16) if isinstance(value, str) else value


class Module:
    """A module of the game or a plugin. image is a plugin's memory after its init, before the same before it."""

    def __init__(self, entry, image=None, before=None):
        self.name, self.plugin, self.ran = entry['name'], bool(entry['plugin']), entry.get('ran', True)
        self.base, self.size, self.text_end, self.data = (number(entry[k]) for k in ('base', 'size', 'text_end', 'data_off'))
        self.end = self.base + self.size
        self.text = range(self.base, self.base + self.text_end)   # its code
        self.file, self.image_name = entry.get('file'), entry.get('image')
        self.image, self.before = image, before

    def has(self, at):
        """Whether at is an address in its code; None is not."""
        return at is not None and at in self.text

    @cached_property
    def words(self):
        """The words of its code."""
        return struct.unpack_from(f'<{self.text_end // 4}I', self.image)

    def word(self, at):
        """The word at an address in its code; None anywhere else."""
        index, rest = divmod(at - self.base, 4)
        return self.words[index] if not rest and 0 <= index < len(self.words) else None

    def pointer(self, at):
        """The 8 bytes at an address anywhere in it; None outside."""
        offset = at - self.base
        return struct.unpack_from('<Q', self.image, offset)[0] if 0 <= offset <= len(self.image) - 8 else None

    @cached_property
    def nso(self):
        return Nso(self.file) if self.file and Path(self.file).is_file() else None

    @cached_property
    def jumps(self):
        """{address: [places in its code that jump there]}: by a `b`, or by ldr x17, #8; br x17; .quad address. exlaunch
        may put a nop before that, and then the jump begins with the nop as well."""
        found = {}
        for i, word in enumerate(self.words):
            at = self.base + 4 * i
            if word >> 26 == 5:
                found.setdefault(reference(word, at).address, []).append(at)
            elif word == LDR_X17_8 and at % 8 == 0 and self.words[i + 1:i + 2] == (BR_X17,) and i + 4 <= len(self.words):
                target = self.words[i + 2] | self.words[i + 3] << 32
                found.setdefault(target, []).extend([at - 4, at] if i and self.words[i - 1] == NOP else [at])
        return found

    @cached_property
    def stored(self):
        """The numbers the init left in its data, in order: of every 8 bytes it changed there."""
        start = -(-self.text_end // 8) * 8
        now = struct.unpack_from(f'<{max(0, len(self.image) - start) // 8}Q', self.image, start)
        if self.before is None:
            return sorted(set(now))
        return sorted({n for n, (o,) in zip(now, struct.iter_unpack('<Q', self.before[start:start + 8 * len(now)])) if n != o})

    def section(self, offset):
        if offset < self.data:
            return '.text' if offset < self.text_end else '.rodata'
        if not self.nso:
            return '.data/.bss'
        return '.data' if offset < sum(self.nso.data[:2]) else '.bss'


def loaded_slot(first, second, at, page_register, into):
    """The address that `adrp x<page register>, page; ldr x<into>, [x<page register>, #n]` at `at` loads from, or None."""
    page = reference(first, at)
    if page and page.kind == 'adrp' and first & 31 == page_register and \
            second & 0xFFC003FF == 0xF9400000 | page_register << 5 | into:
        return page.address + (second >> 10 & 0xFFF) * 8
    return None


class Record:
    """images and before: {module: bytes}. A plugin that was only loaded, as another one's init was asked for, counts as a
    module like the game's: `plugins` has those that ran."""

    def __init__(self, data, images, before=()):
        before = dict(before)
        self.modules = [Module(m, images.get(m['name']), before.get(m['name'])) for m in data['modules']]
        self.by_name = {m.name: m for m in self.modules}
        self.main = self.by_name.get('main')
        self.loaded = [m for m in self.modules if m.plugin]
        self.plugins = [m for m in self.loaded if m.ran]
        self.readable = [m for m in self.plugins if m.image is not None]
        self.writes = [{**w, **{k: number(w[k]) for k in ('offset', 'old', 'new')}} for w in data['writes']]
        self.refused, self.game_version = data.get('refused'), data.get('game_version')
        self.svcs = {number(k): n for k, n in data.get('svcs', {}).items()}
        self.get_info = {int(k): n for k, n in data.get('get_info', {}).items()}
        self.imports = data.get('imports', {})
        self.aliases = [tuple(number(a[k]) for k in ('dst', 'src', 'size')) for a in data.get('aliases', ())]
        self.areas = [(label, number(data[key]['base']), number(data[key]['size']))
                      for key, label in (('rtld', 'the rtld'), ('pool', 'the alias pool')) if data.get(key)]

    @classmethod
    def load(cls, folder):
        folder = Path(folder)
        data = json.loads((folder / 'record.json').read_text(encoding='utf-8'))
        images = {m['name']: (folder / m['image']).read_bytes() for m in data['modules'] if m.get('image')}
        before = {m['name']: (folder / m['pre_image']).read_bytes() for m in data['modules']
                  if m.get('pre_image') and (folder / m['pre_image']).is_file()}
        return cls(data, images, before)

    def code_at(self, at):
        """The plugin that ran and has this address in its code, or None."""
        return next((m for m in self.readable if m.has(at)), None)

    def name(self, at):
        """An address by its module; only the number when it is in none."""
        module = next((m for m in self.modules if m.base <= at < m.end), None)
        return f'{module.name}+{at - module.base:#x}' if module else f'{at:#x}'

    def meaning(self, value):
        """What a number is when it looks like an address, or None."""
        if any(m.base <= value < m.end for m in self.modules):
            return self.name(value)
        for label, base, size in self.areas:
            if base <= value < base + size:
                return f'{label} (+{value - base:#x})'
        return next((f'an alias of {src:#x}' for dst, src, size in self.aliases if dst <= value < dst + size), None)


def differences(a, b):
    """[(whether it is in code, a line for people)]: where two runs of the same init came out different."""
    out = []
    first, second = ({(w['module'], w['offset']): w['new'] for w in r.writes} for r in (a, b))
    for place in sorted(first.keys() | second.keys()):
        x, y = first.get(place), second.get(place)
        if x != y:
            x, y = (None if v is None else hex(v) for v in (x, y))
            out.append((True, f'write {place[0]}+{place[1]:#x}: run 1 {x}, run 2 {y}'))
    for module in a.plugins:
        other = b.by_name.get(module.name)
        one, two = module.image, other.image if other else None
        if one is None or two is None or len(one) != len(two):
            out.append((False, f'{module.name}: image missing or of another size'))
            continue
        pages = (at for at in range(0, len(one), 4096) if one[at:at + 4096] != two[at:at + 4096])
        for offset in (at for page in pages for at in range(page, min(page + 4096, len(one)), 8)):
            x, y = (int.from_bytes(image[offset:offset + 8], 'little') for image in (one, two))
            if x != y:
                section, what = module.section(offset), a.meaning(x) or b.meaning(y)
                out.append((section in ('.text', '.rodata'), f'{module.name}+{offset:#x} ({section}): {x:#x} / {y:#x}'
                            + (f', {what}' if what else '')))
    return out

