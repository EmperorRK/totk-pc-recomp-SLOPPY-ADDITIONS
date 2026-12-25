"""Finds every shader of the game, in its files and its programs, and can put them all through the translator.

    .venv-py314\\Scripts\\python tools\\shader_census.py --version v121 --translate

Reads build/extracted/<version>/ (romfs/ with index.json, as tools/extract.py leaves it, and exefs/) and writes to
build/<version>/shaders/:

    code/<key>.code     what the translator reads: the instructions, for graphics stages with the shader header before
    jobs.json           key -> translator job, where the shader came from, and how
    spv/<key>.spv       with --translate
    failures.txt        with --translate, when some failed: grouped by message

A shader is named by the SHA-256 of its control section and its code, as in the MacNativeGames shader list.
tools/prepare_shaders.py takes inventory() from here. Python 3.14 (compression.zstd) and lz4.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time
from collections import Counter, defaultdict
from compression import zstd
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import lz4.block

ROOT = Path(__file__).resolve().parent.parent
XLATE = ROOT / 'build' / 'xlate' / ('totk_xlate.exe' if os.name == 'nt' else 'totk_xlate')
SPIRV_VAL = Path(shutil.which('spirv-val') or
                 (r'C:\msys64\ucrt64\bin\spirv-val.exe' if os.name == 'nt' else '/usr/bin/spirv-val'))
MAX_WORKERS = 20
MAX_UNPACKED = 512 << 20
MAX_NESTING = 5            # archives inside archives

# The part of the control section NVN reads. The files also hold longer ones, whose rest means nothing to it.
CONTROL_SIZE = 0x880
CONTROL_MAGIC = 0x98761234
CONTROL_CONSTANTS, CONTROL_LENGTH, CONTROL_STAGE, CONTROL_GROUP = 0x700, 0x704, 0x714, 0x748
STAGES = {0: 'vs', 1: 'ps', 5: 'cs'}
HEADER_SIZE = 0x30         # in front of the instructions of a graphics stage, for NVN and not for the translator

# The folders that hold shaders: 1,996 files and 147 MiB of 1.1.0, whose other 99 % take a minute to read for nothing.
SHADER_FOLDERS = ('Effect/', 'Lib/Terrain/', 'Lib/agl/', 'Lib/gsys/', 'Shader/', 'UI/LayoutArchive/')
PROGRAMS = ('main', 'rtld', 'sdk', 'subsdk0')
BNSH_START = b'BNSH\0\0\0\0'


class Reader:
    """Little-endian numbers and pieces of a file, never past its end."""

    def __init__(self, data):
        self.data = data

    def bytes(self, at, size):
        if at < 0 or size < 0 or at + size > len(self.data):
            raise ValueError(f'{size} bytes at {at:#x} lie outside a file of {len(self.data)}')
        return self.data[at:at + size]

    def u16(self, at):
        return int.from_bytes(self.bytes(at, 2), 'little')

    def u32(self, at):
        return int.from_bytes(self.bytes(at, 4), 'little')

    def i32(self, at):
        return int.from_bytes(self.bytes(at, 4), 'little', signed=True)

    def u64(self, at):
        return int.from_bytes(self.bytes(at, 8), 'little')


def shader(control, code):
    """(key, stage, control, code) from a control section and the bytes from the start of its code on."""
    control = Reader(control[:CONTROL_SIZE])
    if control.u32(0) != CONTROL_MAGIC:
        raise ValueError('a control section without its magic')
    stage = STAGES.get(control.u32(CONTROL_STAGE))
    constants, length = control.u32(CONTROL_CONSTANTS), control.u32(CONTROL_LENGTH)
    if not stage or not length or not constants <= length <= len(code):
        raise ValueError('a control section with an impossible stage or length')
    code = code[:length]
    return hashlib.sha256(control.data + code).hexdigest(), stage, control.data, code


# ---- the containers

def unpack_sarc(data):
    """{name: bytes} of a SARC archive."""
    file = Reader(data)
    if file.u16(6) != 0xFEFF or file.u32(8) != len(data) or file.bytes(20, 4) != b'SFAT':
        raise ValueError('a damaged SARC archive')
    start, count = file.u32(12), file.u16(26)
    rows = 32
    names = rows + 16 * count
    if file.bytes(names, 4) != b'SFNT':
        raise ValueError('a SARC archive without names')
    names += 8
    files = {}
    for row in range(rows, rows + 16 * count, 16):
        name_at = names + 4 * (file.u32(row + 4) & 0xFFFFFF)
        first, end = file.u32(row + 8), file.u32(row + 12)
        name = data[name_at:data.index(0, name_at)].decode('utf-8')
        if name in files:
            raise ValueError(f'a SARC archive with two files {name}')
        files[name] = file.bytes(start + first, end - first)
    return files


def bnsh_shaders(data):
    """The shaders of a BNSH file (compiled NVN programs). Offsets count from its own start, wherever it is embedded."""
    file = Reader(Reader(data).bytes(0, Reader(data).u32(28)))
    if file.bytes(0, 4) != b'BNSH' or file.u16(12) != 0xFEFF or file.bytes(96, 4) != b'grsc':
        raise ValueError('not a BNSH file')
    variations, variation_table = file.u32(124), file.u64(128)
    for i in range(variations):
        program = file.u64(variation_table + 64 * i + 16)
        for stage, slot in (('vs', 8), ('ps', 40), ('cs', 48)):
            unit = file.u64(program + slot)
            if not unit:
                continue
            control_at, code_at = file.u64(unit + 8), file.u64(unit + 16)
            code_size, control_size = file.u32(unit + 24), file.u32(unit + 28)
            if control_size < CONTROL_SIZE:
                continue   # the SDK's own utility shaders, in an older format
            found = shader(file.bytes(control_at, control_size), file.bytes(code_at, code_size))
            if found[1] != stage:
                raise ValueError(f'a {found[1]} shader in the place of a {stage}')
            yield found


def package_shaders(data, rejected):
    """The shaders of an agl package (.sharcb). Its tables are not documented, but every shader has a record: u64 code
    offset in the pool, u32 size of the control section, i32 way from the record to that section. The size is one of
    two values, so the records can be found by it. Some other numbers look the same; what they point at has no control
    magic, no draw could ever ask for it, and `rejected` counts them."""
    file = Reader(data)
    start, pool_size, pool = file.u32(20), file.u32(24), file.u32(28)
    if not 32 <= start <= pool:
        raise ValueError('a damaged shader package')
    code = file.bytes(pool, pool_size)
    seen = set()
    for size in re.finditer(rb'[\x80\x8c]\x08\0\0', data[start:pool]):
        record = start + size.start() - 8
        if record < start or record % 4:
            continue
        code_at, control_at = file.u64(record), record + file.i32(record + 12)
        if code_at >= pool_size or not start <= control_at <= pool - CONTROL_SIZE:
            continue
        if file.u32(control_at) != CONTROL_MAGIC:
            rejected['records'] += 1
            continue
        try:
            found = shader(file.bytes(control_at, CONTROL_SIZE), code[code_at:])
        except ValueError:
            continue
        if found[0] not in seen:
            seen.add(found[0])
            yield found


def program_image(data):
    """The code and data of a program (NSO), unpacked and joined."""
    file = Reader(data)
    if file.bytes(0, 4) != b'NSO0':
        raise ValueError('not a program')
    flags, image = file.u32(12), b''
    for i in range(3):
        at, size, stored = file.u32(16 + 16 * i), file.u32(24 + 16 * i), file.u32(96 + 4 * i)
        segment = file.bytes(at, stored)
        image += lz4.block.decompress(segment, uncompressed_size=size) if flags >> i & 1 else segment
    return image


class GameFiles:
    """The RomFS as one image with an index, and the dictionaries its files are packed with."""

    def __init__(self, folder):
        index = json.loads((folder / 'index.json').read_text(encoding='utf-8'))
        if index.get('status') != 'pass':
            raise ValueError(f'{folder}: the extraction was not verified')
        self.places = {row['path']: (row['offset'], row['size']) for row in index['files']}
        self.image = open(folder / 'romfs.bin', 'rb')
        self.dictionaries = {}
        for raw in unpack_sarc(self.unpack(self.read('Pack/ZsDic.pack.zs'))).values():
            dictionary = zstd.ZstdDict(raw)
            self.dictionaries[dictionary.dict_id] = dictionary

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.image.close()

    def read(self, name):
        offset, size = self.places[name]
        self.image.seek(offset)
        data = self.image.read(size)
        if len(data) != size:
            raise ValueError(f'{name}: the RomFS image ends early')
        return data

    def unpack(self, data):
        """Data as it is, or unpacked when it is Zstandard."""
        if data[:4] != b'\x28\xb5\x2f\xfd':
            return data
        info = zstd.get_frame_info(data)
        if info.decompressed_size is None or info.decompressed_size > MAX_UNPACKED:
            raise ValueError('a packed file of unknown or impossible size')
        return zstd.decompress(data, zstd_dict=self.dictionaries[info.dictionary_id] if info.dictionary_id else None)


# ---- the census

def at_startup(name):
    """The game loads the shaders of these files at the start, each for one state. Those of effects and layouts it
    combines with states nobody knows beforehand."""
    return (name in ('Lib/NintendoSDK/TextureShader.bnsh', 'Pack/Bootup.Nin_NX_NVN.pack.zs')
            or name.startswith('Shader/') and name.endswith('.zs'))


class Census:
    def __init__(self):
        self.shaders = {}
        self.rejected = Counter()

    def add(self, found, origin, source, startup):
        for key, stage, control, code in found:
            known = self.shaders.get(key)
            if not known or startup and not known['startup']:
                self.shaders[key] = {'stage': stage, 'control': control, 'code': code, 'source': source,
                                     'origin': origin, 'startup': startup}

    def look(self, files, data, origin, source, startup, depth=0):
        """Everything in one file: a shader package, an archive, or BNSH files inside anything else."""
        kind = data[:4]
        if kind == b'BAHS':
            self.add(package_shaders(data, self.rejected), 'sharcb', source, True)
        elif kind == b'SARC':
            if depth < MAX_NESTING:
                for name, member in unpack_sarc(data).items():
                    self.look(files, files.unpack(member), origin, f'{source}/{name}', startup, depth + 1)
        else:
            at = data.find(BNSH_START)
            while at >= 0:
                size = Reader(data).u32(at + 28)
                self.add(bnsh_shaders(Reader(data).bytes(at, size)), origin, source, startup)
                at = data.find(BNSH_START, at + max(size, len(BNSH_START)))


def inventory(romfs, exefs, everything=True):
    """({key: shader}, records of shader packages that were none). A shader has its stage, control, code, source file,
    origin (bnsh, sharcb or main: in a program) and startup. Without `everything`, only SHADER_FOLDERS are read."""
    census = Census()
    with GameFiles(romfs) as files:
        for name in sorted(files.places):
            if everything or name.startswith(SHADER_FOLDERS):
                census.look(files, files.unpack(files.read(name)), 'bnsh', name, at_startup(name))
        for name in PROGRAMS:
            if (exefs / name).is_file():
                census.look(files, program_image((exefs / name).read_bytes()), 'main', f'module:{name}', True)
    return census.shaders, census.rejected['records']


def write_jobs(shaders, out, everything):
    """Writes the code files and jobs.json. Returns {key: {job, source, origin, startup}}."""
    folder = out / 'code'
    folder.mkdir(parents=True, exist_ok=True)
    jobs = {}
    for key, found in sorted(shaders.items()):
        if not (everything or found['startup']):
            continue
        control, code = Reader(found['control']), found['code']
        compute = found['stage'] == 'cs'
        path, body = folder / f'{key}.code', code if compute else code[HEADER_SIZE:]
        if not path.is_file() or path.read_bytes() != body:
            path.write_bytes(body)
        job = {'key': key, 'stage': found['stage'], 'code': str(path), 'debug': False,
               'c1': code[control.u32(CONTROL_CONSTANTS):].hex()}   # counts from the header
        if compute:
            job['local'] = [control.u32(CONTROL_GROUP + 4 * i) for i in range(3)]
        jobs[key] = {'job': job, **{name: found[name] for name in ('source', 'origin', 'startup')}}
    (out / 'jobs.json').write_text(json.dumps(jobs, indent=0), encoding='utf-8')
    return jobs


# ---- the translation

def translate_some(keys, jobs, folder):
    """Runs jobs through one translator process. Returns {key: (step that failed, message)}."""
    failed = {}
    service = subprocess.Popen([str(XLATE), '--serve'], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.DEVNULL, text=True)
    with service:
        for i, key in enumerate(keys):
            try:
                print(json.dumps({'job': jobs[key]['job'], 'out': str(folder)}), file=service.stdin, flush=True)
                answer = service.stdout.readline().strip()
            except OSError:
                answer = ''
            if not answer:
                failed.update(dict.fromkeys(keys[i:], ('translate', 'translator service exited')))
                break
            if not answer.startswith('ok '):
                failed[key] = 'translate', answer.split(' ', 2)[-1]   # `<word> <key> <message>`
                continue
            check = subprocess.run([str(SPIRV_VAL), '--target-env', 'vulkan1.3', str(folder / f'{key}.spv')],
                                   capture_output=True, text=True)
            if check.returncode:
                failed[key] = 'spirv-val', (check.stderr or check.stdout or 'failed').strip().split('\n')[0]
    return failed


def failure_report(failed):
    """The failures by step and message; messages that differ only in numbers are one group."""
    lines = []
    for step in ('translate', 'spirv-val'):
        groups = defaultdict(list)
        for key, (where, message) in sorted(failed.items()):
            if where == step:
                groups[re.sub(r'0x[0-9a-fA-F]+|\b\d+\b', 'N', message)].append((key, message))
        lines.append(f'== {step}: {sum(map(len, groups.values()))} failures in {len(groups)} groups')
        for members in sorted(groups.values(), key=len, reverse=True):
            lines.append(f'{len(members)}\t{members[0][1][:300]}')
            lines += [f'\texample {key}' for key, _ in members[:2]]
    return '\n'.join(lines) + '\n'


def translate(jobs, out):
    folder = out / 'spv'
    folder.mkdir(exist_ok=True)
    keys = sorted(jobs)
    workers = max(1, min(MAX_WORKERS, len(keys)))
    failed = {}
    with ThreadPoolExecutor(workers) as pool:
        for part in pool.map(lambda i: translate_some(keys[i::workers], jobs, folder), range(workers)):
            failed.update(part)
    report = out / 'failures.txt'
    if failed:
        report.write_text(failure_report(failed), encoding='utf-8')
    else:
        report.unlink(missing_ok=True)
    return failed


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--version', required=True, help='v121: the folder below build/extracted')
    ap.add_argument('--all', action='store_true', help='effects and layouts too, whose states only play knows')
    ap.add_argument('--translate', action='store_true', help='translate every shader and validate the result')
    a = ap.parse_args()
    if a.translate and not (XLATE.is_file() and SPIRV_VAL.is_file()):
        sys.exit(f'missing {XLATE} or {SPIRV_VAL}')
    started = time.monotonic()
    extracted, out = ROOT / 'build' / 'extracted' / a.version, ROOT / 'build' / a.version / 'shaders'
    shaders, rejected = inventory(extracted / 'romfs', extracted / 'exefs')
    jobs = write_jobs(shaders, out, a.all)
    origins = Counter(job['origin'] for job in jobs.values())
    print(f'{len(shaders)} unique shaders in the game, {len(jobs)} selected (bnsh {origins["bnsh"]}, sharcb '
          f'{origins["sharcb"]}, main {origins["main"]}), {rejected} false package records; '
          f'{time.monotonic() - started:.1f} s', flush=True)
    if a.translate:
        steps = Counter(step for step, _ in translate(jobs, out).values())
        print(f'translated {len(jobs) - steps.total()}, failed {steps["translate"]}, spirv-val errors '
              f'{steps["spirv-val"]}; {time.monotonic() - started:.1f} s')
        return 1 if steps else 0
    return 0


if __name__ == '__main__':
    sys.exit(main())
