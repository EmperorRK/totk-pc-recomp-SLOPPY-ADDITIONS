"""What a build writes beside the compiled code: modules.c, the version of the exe, the names of our functions for the crash report
(totk.sym), and the changed game files that lie beside the exe.

Standard library only.
"""
import json
import re
import shutil
import struct
from pathlib import Path

from build_kit import ROOT
from build_objects import write_if_changed
from check_content import GENERATED_MARKER

# of each build's name, as in tools/data/expected-v<version>.json
VERSIONS = {'v0': '1.0.0', 'v110': '1.1.0', 'v112': '1.1.2', 'v121': '1.2.1', 'v143': '1.4.3'}


def c_string(text):
    return '"' + str(text).replace('\\', '\\\\').replace('"', '\\"') + '"'


# ---- which release it is
def port_version():
    """The whole version, for logs and the update check: VERSION at the root, which a release writes."""
    path = ROOT / 'VERSION'
    return path.read_text(encoding='utf-8').strip() if path.is_file() else 'unknown'


def display_version(release):
    """What players see: '1.5.0' of the release '1.5.0-custom+3b9a51df', '1.5.0 (its-branch)' of a test build
    '1.5.0-its-branch+3b9a51df' (tools/make_custom_setup.py custom_version)."""
    m = re.match(r'v?(\d+(?:\.\d+)*)(?:-([^+]*))?', release)
    if not m:
        return release
    number, branch = m.groups()
    return number if branch in (None, '', 'custom') else f'{number} ({branch})'


def version_header(version):
    """totk_version.h, for what Windows shows of an exe (runtime/versioninfo.inc). A virus scanner thinks worse of one that says
    nothing, and every player's is a new one."""
    m = re.match(r'\d+(?:\.\d+){0,3}', version)
    numbers = ([int(n) & 0xFFFF for n in m.group().split('.')] if m else []) + [0] * 4
    text = re.sub(r'[^ -~]|["\\]', '_', display_version(version))
    return ('/* Written by tools/build_parts.py version_header; included by runtime/versioninfo.inc. */\n'
            f'#define TOTK_VERSION_NUMBERS {",".join(map(str, numbers[:4]))}\n'
            f'#define TOTK_VERSION_TEXT "{text}"\n')


# ---- modules.c
def read_layout(gen):
    """The modules, each {'name', 'base', 'size'}, a mod's also with 'file' and 'sha256' (recomp/layout.py)."""
    return [{**m, 'base': int(m['base'], 16), 'size': int(m['size'], 16)} for m in json.loads((gen / 'layout.json').read_text(encoding='utf-8'))]


def modules_c(gen, layout, linked, hashes, folders, version):
    """What this build knows of the game: where its modules lie, the functions of the linked ones (dispatch.h), the hashes the game's
    own files must have, and the folders it looks in when nobody says otherwise (host.h). folders: {'exefs', 'romfs', 'profile'}."""
    rows, checks, tables, takes = [], [], [], []
    for m in layout:
        name, upper = m['name'], m['name'].upper()
        file = f', {c_string(m["file"])}, {c_string(m["sha256"])}' if 'file' in m else ''
        rows.append(f'    {{"{name}", MOD_{upper}_BASE, MOD_{upper}_SIZE{file}}},')
        checks.append(f'_Static_assert(MOD_{upper}_BASE == {m["base"]:#x}ull && MOD_{upper}_SIZE == {m["size"]:#x}ull, "layout.h and layout.json disagree on {name}");')
        if name not in linked:
            continue
        # recomp/gen.py --plt-direct: the calls it bound, for the check at the start (dispatch.c rt_plt_check)
        manifest = gen / name / 'manifest.json'
        bound = manifest.is_file() and json.loads(manifest.read_text(encoding='utf-8')).get('plt_bound', 0) > 0
        tables.append(f'extern const uint64_t {name}_fn_addrs[], {name}_fn_count;\nextern const LiftedFn {name}_fn_ptrs[];')
        if bound:
            tables.append(f'extern const uint64_t {name}_plt_bound[], {name}_plt_bound_count;')
        fields = [f'"{name}"', f'MOD_{upper}_BASE', f'MOD_{upper}_SIZE', *(f'{name}_{t}' for t in ('fn_addrs', 'fn_ptrs', 'fn_count', *(['plt_bound', 'plt_bound_count'] if bound else [])))]
        takes.append(f'    if (n < max) out[n++] = (RtModule){{{", ".join(fields)}}};')
    release = port_version()
    return '\n'.join([
        f'// Written by tools/build_parts.py; do not edit. {GENERATED_MARKER}',
        '#include "dispatch.h"', '#include "host.h"', '#include "layout.h"', '', *checks, '',
        'const RtLayoutEntry rt_layout[] = {', *rows, '};', f'const int rt_layout_count = {len(layout)};', '',
        *tables, 'const char *const rt_lifted_abi_linked = &RT_ABI_NAME(RT_LIFTED_ABI);   // dispatch.h', '',
        'int rt_linked_modules(RtModule *out, int max) {', '    int n = 0;', *takes, '    return n;', '}', '',
        'const RtFileHash rt_exefs_sha256[] = {', *(f'    {{{c_string(f)}, {c_string(h)}}},' for f, h in sorted(hashes.items())), '};',
        f'const int rt_exefs_sha256_count = {len(hashes)};', '',
        *(f'const char rt_default_{name}[] = {c_string(folders[name].as_posix())};' for name in ('exefs', 'romfs', 'profile')),
        f'const int rt_game_version = {int(VERSIONS.get(version, "0").replace(".", ""))};',
        f'const char rt_port_version[] = {c_string(release)};', f'const char rt_port_label[] = {c_string(display_version(release))};', ''])


# ---- the game's changed files
def copy_romfs_patches(version, out):
    """The game loads romfs-patches and its kin (button pictures, other shapes of the screen: tools/make_romfs_patches.py) from
    beside itself, and that tool writes them to build/<version>. Without them the quick menus' background is black at 60 fps."""
    home = ROOT / 'build' / version
    if out.resolve() == home.resolve():
        return
    for src in sorted(home.glob('romfs-patches*')):
        index, there = src / 'manifest.tsv', out / src.name / 'manifest.tsv'
        if '.part-' in src.name or not index.is_file():     # that one is being written
            continue
        if there.is_file() and there.read_bytes() == index.read_bytes():
            continue
        shutil.rmtree(out / src.name, ignore_errors=True)
        shutil.copytree(src, out / src.name)
        print(f'romfs patches: copied {src.name} from {src}')


# ---- totk.sym
NAME_MOST = 160
LIFTED = re.compile(r'(?:^|[/\\])obj[/\\](?!runtime[/\\])[^/\\]+[/\\]')


def crash_names(map_file):
    """Our functions from lld's map: ({'main', 'hostfn_name': place}, [(start, end, name)]). The 300,000 lifted ones are left out,
    since the crash report knows them from modules.c.

    A line has numbers (Windows: address, size, alignment; Linux: address, load address, size, alignment) and a name, which is
    indented by 0 columns for a section of the program, 8 for a part of it from one object, 16 for a symbol in that. The places
    count from the program's start. So do Windows' addresses; those of Linux do from 0, and the program starts with the page
    its first section is on, which has the file's header."""
    places, found = {}, []
    with open(map_file, encoding='utf-8', errors='replace') as f:
        numbers = 4 if ' VMA' in f.readline() else 3
        line_of = re.compile(r'\s*([0-9a-f]+)' + r'\s+([0-9a-f]+)' * (numbers - 2) + r'\s+\d+ ( *)(\S.*)')
        in_text, end, symbols, parts, base = False, 0, None, [], 0 if numbers == 3 else None
        for line in f:
            m = line_of.match(line)
            if not m:
                continue
            start, size, indent, name = int(m[1], 16), int(m[numbers - 1], 16), len(m[numbers]), m[numbers + 1]
            if base is None:
                base = start & ~0xfff
            start -= base
            if indent < 8:
                in_text, symbols = name == '.text', None
            elif indent < 16:
                symbols = {} if in_text and not LIFTED.search(name) else None
                if symbols is not None:
                    end = start + size
                    parts.append((end, symbols))
            elif symbols is not None and start < end and not name.startswith(('.', '__imp_')):
                symbols.setdefault(start, (size, name))
    for end, symbols in parts:
        starts = sorted(symbols)
        for at, behind in zip(starts, [*starts[1:], end]):
            size, name = symbols[at]
            if name in ('main', 'hostfn_name'):
                places.setdefault(name, at)
            stop = min(behind, at + size) if size else behind       # Windows' map has no sizes of functions
            found.append((at, stop, name if len(name) <= NAME_MOST else f'{name[:NAME_MOST - 3]}...'))
    return places, sorted(found)


def write_crash_names(map_file, to):
    """totk.sym for runtime/crash.c. The first line has two places, by which the game sees that the file is its own. Returns how
    many names it has."""
    places, names = crash_names(map_file)
    new = to.with_name(f'{to.name}.tmp')
    new.write_text(f'# totk.sym 1 {places.get("main", 0):x} {places.get("hostfn_name", 0):x}\n' + ''.join(f'{a:x} {b:x} {n}\n' for a, b, n in names),
                   encoding='utf-8', newline='\n')
    new.replace(to)
    return len(names)


# ---- how large it became
def sections(exe):
    """({section: size in memory}, what the program takes in memory) of an exe or ELF file."""
    data = exe.open('rb')
    with data:
        head = data.read(4096)
        if head[:2] == b'MZ':
            pe, = struct.unpack_from('<I', head, 0x3C)
            count, options = struct.unpack_from('<H12xH', head, pe + 6)
            rows = [struct.unpack_from('<8sI', head, pe + 24 + options + 40 * i) for i in range(count)]
            return {name.rstrip(b'\0').decode(errors='replace'): size for name, size in rows}, struct.unpack_from('<I', head, pe + 24 + 56)[0]
        table, = struct.unpack_from('<Q', head, 0x28)
        each, count, names_at = struct.unpack_from('<3H', head, 0x3A)
        data.seek(table)
        rows = [struct.unpack('<2I6Q', data.read(each)[:56]) for _ in range(count)]       # name, kind, flags, address, offset, size
        data.seek(rows[names_at][4])
        names = data.read(rows[names_at][5])
    in_memory = [r for r in rows if r[2] & 2 and r[5]]
    sizes = {}
    for r in in_memory:
        name = names[r[0]:names.index(b'\0', r[0])].decode(errors='replace')
        sizes[name] = sizes.get(name, 0) + r[5]
    return sizes, max(r[3] + r[5] for r in in_memory) - min(r[3] for r in in_memory)
