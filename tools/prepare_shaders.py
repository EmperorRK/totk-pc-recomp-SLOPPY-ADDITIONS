"""Translates the game's shaders for a build and has the graphics driver compile them, before anybody plays.

    .venv-py314\\Scripts\\python tools\\prepare_shaders.py build\\v121 [--version v121] [--list <tsv>] [--no-run]
                                                     [--romfs DIR --exefs DIR]

One shader needs several translations: it depends on the kinds of textures, vertex inputs and outputs it meets. This
tool asks for each shader as it is used by default (2D textures, floats everywhere) and for the variants that the
shader list of MacNativeGames knows from play. It writes them next to the game, in the formats runtime/gfx_met.h
uses for variants met in play:

    seed-programs.bin   the shaders
    seed-answers.bin    the variants, the ones of the title screen and menus first

Then `totk.exe --prepare-shaders` translates them all into the shader cache and builds each once, which leaves the
result in the driver's own cache too. The seed files are of no use afterwards.

Some drivers crash on a certain shader, every time they see it. By then the translations are done, and the game keeps
a journal of what the driver was building, so it is started again with --warm-shaders and leaves those out.

The list is --list, else the copy in a Setup package (data/shader_list.tsv), else the checkout in refs/ with its
history (tools/shader_list.py). It never goes into this repository, nor does anything this tool writes. Python 3.14.
"""
import argparse
import hashlib
import json
import os
import struct
import subprocess
import sys
import time
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import shader_list  # noqa: E402
from shader_census import inventory  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
PACKAGED_LISTS = (ROOT / 'tools' / 'data' / 'shader_list.tsv', ROOT / 'data' / 'shader_list.tsv')

# runtime/gfx.h GFX_STAGE_*
STAGES = {'vs': 0, 'ps': 4, 'cs': 5}
# The numbers runtime/gfx_translator.c and gfx_reflect.c give to what the list spells out: the place in its own tables, 0 for unknown.
TEXTURE_KINDS = {name: i for i, name in enumerate(
    '1d 1darray buffer 2d 2darray 2dms 2dmsarray 3d cube cubearray'.split(), 1)}
CHANNELS = {'8': ('Unorm', 'Snorm', 'Uint', 'Sint'), '16': ('Float', 'Unorm', 'Snorm', 'Uint', 'Sint'),
            '32': ('Float', 'Uint', 'Sint')}
IMAGE_FORMATS = {name: i for i, name in enumerate(
    [layout.replace('#', bits) + kind for layout in ('R#', 'R#G#', 'R#G#B#A#') for bits, kinds in CHANNELS.items()
     for kind in kinds] + ['R10G10B10A2Unorm', 'R10G10B10A2Uint', 'R11G11B10Float'], 1)}
NUMBER_TYPES = {'float': 0, 'sint': 1, 'uint': 2}

# Answers for slots a shader does not use are ignored, so one default fits every shader.
DEFAULT_ANSWERS = {'tex': dict.fromkeys(range(32), '2d')}
FIRST, WARM, REST = range(3)       # order of preparation: title and menus, seen in play, never seen
ANSWERS_SIZE, RECORD_SIZE = 147, 216
JOURNAL, JOURNAL_SLOT = 'shader-prepare-journal.bin', 64   # runtime/vk_crashlist.c
RETRIES = 3


# ---- the list

def read_list(path):
    packaged = [Path(path)] if path else [p for p in PACKAGED_LISTS if p.is_file()]
    if packaged:
        return packaged[0].read_text(encoding='utf-8')
    return shader_list.history(ROOT / 'refs' / 'MacNativeGames')


def pipeline_variants(key):
    """The vertex and fragment variant in the key of a pipeline row: `<vertex>:<fragment>:<state>`, or, in lists from
    before October 2026, all of it in hex with a zero byte after each name."""
    if ':' in key:
        return key.split(':')[:2]
    return [name.decode('ascii', 'replace') for name in bytes.fromhex(key).split(b'\0')[:2]]


def parse_list(text):
    """([(shader key, answers)] of the V rows, {shader key: FIRST or WARM} of the shaders in the other rows).

    V: key, answers as JSON. S, C, R, B: a stage, compute program or pipeline somebody's game has used, its variant or
    variants, flags in the last column with `t` for the title screen and menus. A variant name starts with the key."""
    variants, order = [], {}
    for line in text.splitlines():
        kind, *columns = line.split('\t')
        if kind == 'V' and len(columns) == 2:
            variants.append((columns[0], json.loads(columns[1])))
            continue
        if kind == 'S' and len(columns) == 3 or kind == 'C' and len(columns) == 2:
            names = columns[:1]
        elif kind in ('R', 'B') and len(columns) >= 2:
            names = pipeline_variants(columns[0])
        else:
            continue
        when = FIRST if 't' in columns[-1] else WARM
        for name in names:
            if len(name) >= 64:
                order[name[:64]] = min(order.get(name[:64], REST), when)
    return variants, order


# ---- the records of runtime/gfx_met.h

def pack_answers(answers, stage, control):
    """GfxShaderAnswers as pack_answers writes it: one byte per texture slot, image slot, image format, vertex input
    and output, then the size of the compute group."""
    textures, images, formats, inputs = (bytearray(32) for _ in range(4))
    outputs = bytearray(8)
    for slot, kind in answers.get('tex', {}).items():
        # A depth texture is bound like any other, and `*`, any kind, is translated as the 2D it stands for.
        kind = kind.removesuffix('_depth')
        textures[int(slot)] = TEXTURE_KINDS['2d' if kind == '*' else kind]
    for slot, image in answers.get('img', {}).items():
        images[int(slot)] = TEXTURE_KINDS[image['type']]
        formats[int(slot)] = IMAGE_FORMATS.get(image.get('fmt'), 0)
    for table, name in ((inputs, 'attr'), (outputs, 'fout')):
        for location, kind in answers.get(name, {}).items():
            table[int(location)] = NUMBER_TYPES[kind]
    group = struct.unpack_from('<3I', control, 0x748) if stage == STAGES['cs'] else (0, 0, 0)
    if stage == STAGES['cs']:
        group = [size or 1 for size in group]
    packed = b''.join((textures, images, formats, inputs, outputs)) + struct.pack('<3H5x', *group)
    assert len(packed) == ANSWERS_SIZE
    return packed


def pack_program(shader):
    """(code hash, program record) of a shader from the census."""
    stage, control, code = STAGES[shader['stage']], shader['control'], shader['code']
    constants = code[struct.unpack_from('<I', control, 0x700)[0]:]
    code_hash = hashlib.sha256(struct.pack('<I', stage) + control + struct.pack('<Q', len(code)) + code
                               + struct.pack('<I', len(constants)) + constants).digest()
    return code_hash, struct.pack('<III', stage, len(code), len(constants)) + code_hash + control + code + constants


def seeds(shaders, variants, order):
    """(program records, [(when, variant record)] in the order of preparation, variants of unknown shaders)."""
    programs, records, unknown = {}, {}, 0
    for key, answers in variants + [(key, DEFAULT_ANSWERS) for key in sorted(shaders)]:
        shader = shaders.get(key)
        if not shader:
            unknown += 1
            continue
        if key not in programs:
            programs[key] = pack_program(shader)
        stage, when = STAGES[shader['stage']], order.get(key, REST)
        # The 32 zeros are the input id, which the game works out. A default variant may be in the list as well.
        record = (struct.pack('<I', stage) + programs[key][0] + bytes(32)
                  + pack_answers(answers, stage, shader['control']) + bytes([when]))
        assert len(record) == RECORD_SIZE
        records.setdefault(record, when)
    return ([record for _, record in programs.values()], sorted(((w, r) for r, w in records.items()), key=lambda r: r[0]),
            unknown)


def write_records(path, magic, record_size, records):
    with open(path, 'wb') as f:
        f.write(magic + struct.pack('<II', 1, record_size))
        f.writelines(records)


# ---- the game

def driver_crashed(build):
    """Whether the journal of the last run names a variant the driver was still building."""
    try:
        journal = (build / JOURNAL).read_bytes()
    except OSError:
        return False
    return any(any(journal[slot:slot + 32]) for slot in range(0, len(journal), JOURNAL_SLOT))


def run_game(build):
    game = build / ('totk.exe' if os.name == 'nt' else 'totk')
    code = subprocess.run([str(game), '--prepare-shaders'], cwd=build).returncode
    for _ in range(RETRIES):
        if not code or not driver_crashed(build):
            break
        print(f'prepare_shaders: the graphics driver crashed while building shaders (rc={code}); building them again '
              'without the variants it was building (--warm-shaders)', flush=True)
        code = subprocess.run([str(game), '--warm-shaders'], cwd=build).returncode
    return code


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('build', type=Path, help='the folder with the built game')
    ap.add_argument('--version', default='v121', help='the folder below build/extracted (default v121)')
    ap.add_argument('--romfs', type=Path, help='default: build/extracted/<version>/romfs')
    ap.add_argument('--exefs', type=Path, help='default: build/extracted/<version>/exefs')
    ap.add_argument('--list', help='a shader_list.tsv to use')
    ap.add_argument('--no-run', action='store_true', help='only write the seed files')
    a = ap.parse_args()
    extracted = ROOT / 'build' / 'extracted' / a.version
    game_files = a.romfs or extracted / 'romfs', a.exefs or extracted / 'exefs'
    build = a.build.resolve()

    started = time.monotonic()
    variants, order = parse_list(read_list(a.list))
    shaders, _ = inventory(*game_files, everything=False)
    # Rows without a shader are normal, the list covers all versions of the game. Hardly any shader at all is not: then
    # this version keeps them in other folders.
    if len(shaders) < max(64, len(variants) // 20):
        print(f'only {len(shaders)} shaders for {len(variants)} variants of the list: searching the whole RomFS',
              flush=True)
        shaders, _ = inventory(*game_files)
    found = time.monotonic()
    programs, records, unknown = seeds(shaders, variants, order)
    write_records(build / 'seed-programs.bin', b'TOTKSPRG', 0, programs)
    write_records(build / 'seed-answers.bin', b'TOTKSANS', RECORD_SIZE, [record for _, record in records])
    count = Counter(when for when, _ in records)
    # Setup waits for the words "listed variants" (installer/steps.py).
    print(f'{len(variants)} listed variants, {unknown} of them of other game versions, and {len(shaders)} default ones: '
          f'{len(records)} to prepare (title and menus {count[FIRST]}, seen in play {count[WARM]}, others '
          f'{count[REST]}); search {found - started:.1f} s, seeds {time.monotonic() - found:.1f} s', flush=True)
    if a.no_run:
        return 0
    code = run_game(build)
    print(f'shader preparation: rc={code}, {time.monotonic() - started:.1f} s')
    return code


if __name__ == '__main__':
    sys.exit(main())
