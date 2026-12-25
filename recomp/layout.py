"""Where each module lies in the guest's address space.

A guest address is the same number on the host, and the lifter prints addresses into the C it writes. So the bases are
chosen once, before the lift, and by this file alone: recomp/gen.py calls layout() and write() puts the answer into
generated/<version>/layout.json, for Python, and layout.h, for the runtime.

The modules follow each other in Horizon's load order: main, subsdk0 to subsdk9, sdk. rtld is left out, as the host does
its work of linking them. The code modules of mods (exlaunch plugins, for example an exefs/subsdk9) come after sdk as
plugin0, plugin1, ... in the mods' load order, a design of itaskaev2 (#845): the game's own modules then lie at the same
bases whatever mods are installed. Each base is the next multiple of 2 MiB. The end must stay within 39 bits, the widest
address an IPC buffer descriptor holds.
"""
import hashlib
import json
from pathlib import Path

from nso import Nso

FIRST_BASE = 0x70_0000_0000
ALIGN = 2 << 20
ADDRESS_LIMIT = 1 << 39
ORDER = ['main', *(f'subsdk{n}' for n in range(10)), 'sdk']


def align_up(v, a=ALIGN):
    """The first multiple of a, a power of two, from v on."""
    return (v + a - 1) & -a


def plugin_name(i):
    return f'plugin{i}'


def layout(exefs, plugins=()):
    """[(name, base, size)] in load order. exefs: the folder of the game's modules; plugins: the NSO files of mods'
    code modules, in the mods' load order."""
    files = {name: Path(exefs) / name for name in ORDER}
    files = {name: path for name, path in files.items() if path.exists()}
    files.update((plugin_name(i), Path(path)) for i, path in enumerate(plugins))
    placed, free = [], FIRST_BASE
    for name, path in files.items():
        placed.append((name, free, Nso(str(path)).size))
        free = align_up(free + placed[-1][2])
        if free > ADDRESS_LIMIT:
            raise ValueError(f'{name} ({path}) ends at {free:#x}, above the limit of {ADDRESS_LIMIT:#x}')
    return placed


def plugin_files(plugins):
    """{plugin<N>: (absolute path, SHA-256)} of the plugins' NSO files. A plugin is read from its mod's folder, where the
    player may change it, so the build and the runtime compare the file with the one that was lifted."""
    out = {}
    for i, plugin in enumerate(map(Path, plugins)):
        out[plugin_name(i)] = plugin.resolve().as_posix(), hashlib.sha256(plugin.read_bytes()).hexdigest()
    return out


def write(mods, outdir, files=None):
    """Write layout.json and layout.h for the modules of layout(). files: plugin_files(); it adds "file" and "sha256" to
    the JSON entries of the plugins."""
    outdir = Path(outdir)
    outdir.mkdir(parents=True, exist_ok=True)

    entries = [{'name': name, 'base': hex(base), 'size': hex(size)} for name, base, size in mods]
    for entry in entries:
        entry.update(zip(('file', 'sha256'), (files or {}).get(entry['name'], ())))
    (outdir / 'layout.json').write_text(json.dumps(entries, indent=1) + '\n')

    defines = ''.join(f'#define MOD_{name.upper()}_BASE {base:#x}ull\n#define MOD_{name.upper()}_SIZE {size:#x}ull\n'
                      for name, base, size in mods)
    each = ' '.join(f'X({name}, {name.upper()})' for name, _, _ in mods)
    (outdir / 'layout.h').write_text(
        '// Module layout chosen by recomp/layout.py. Generated; do not edit.\n#pragma once\n\n'
        f'{defines}\n#define MOD_COUNT {len(mods)}\n#define MOD_LIST(X) {each}\n')


def read(outdir):
    """layout()'s list back from the layout.json in outdir."""
    entries = json.loads((Path(outdir) / 'layout.json').read_text())
    return [(e['name'], int(e['base'], 16), int(e['size'], 16)) for e in entries]
