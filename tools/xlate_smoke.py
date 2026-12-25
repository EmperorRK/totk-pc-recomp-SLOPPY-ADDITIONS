"""Does the built shader translator work? Needs no game files.

    python tools/xlate_smoke.py [totk_xlate]

Hands build/xlate/totk_xlate a small Maxwell fragment shader made here (one constant colour), then a line that is no
request, then the shader again. The translator has to answer all three in order, survive the bad one, and write SPIR-V
that spirv-val accepts.
"""
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SUFFIX = '.exe' if os.name == 'nt' else ''

ALWAYS = 7 << 16                          # the predicate "always", bits 16-19 of an instruction
SCHEDULE = 0x001F8000FC0007E0             # leads every group of three instructions
EXIT = 0xE30000000000000F | ALWAYS


def load_float(register, value):
    """MOV32I register, value"""
    bits, = struct.unpack('<I', struct.pack('<f', value))
    return 0x01 << 56 | bits << 20 | 0xF << 12 | ALWAYS | register


def constant_colour(r, g, b, a):
    """A Maxwell fragment program that writes one colour to render target 0."""
    header = [0] * 20
    header[0] = 2 | 3 << 5 | 5 << 10      # header type 2, version 3, fragment stage
    header[18] = 0b1111                   # writes all four channels of render target 0
    code = [SCHEDULE, load_float(0, r), load_float(1, g), load_float(2, b),
            SCHEDULE, load_float(3, a), EXIT, 0]
    return struct.pack('<20I8Q', *header, *code)


def find_validator():
    msys = Path(r'C:\msys64\ucrt64\bin\spirv-val.exe')
    return str(msys) if msys.is_file() else shutil.which('spirv-val')


def check(program, folder):
    """What is wrong with the translator, or None."""
    source = folder / 'colour.bin'
    source.write_bytes(constant_colour(1.0, 0.5, 0.25, 1.0))

    def request(key):
        job = {'key': key, 'stage': 'ps', 'code': str(source), 'debug': False, 'fout': {'0': 'float'}}
        return json.dumps({'job': job, 'out': str(folder)})

    lines = [request('first'), 'this is not json', request('second')]
    done = subprocess.run([str(program), '--serve'], input='\n'.join(lines) + '\n', capture_output=True, text=True,
                          timeout=60)
    answers = done.stdout.splitlines()
    if len(answers) != 3 or answers[0] != 'ok first' or not answers[1].startswith('fail ') or answers[2] != 'ok second':
        return f'unexpected answers {answers}\n{done.stderr}'
    module = (folder / 'first.spv').read_bytes()
    if len(module) < 20 or module[:4] != struct.pack('<I', 0x07230203):
        return 'the answer is not a SPIR-V module'
    if module != (folder / 'second.spv').read_bytes():
        return 'the same shader gave two different answers'
    validator = find_validator()
    if not validator:
        return 'spirv-val was not found, so the SPIR-V is unchecked'
    verdict = subprocess.run([validator, '--target-env', 'vulkan1.3', str(folder / 'first.spv')], capture_output=True,
                             text=True)
    if verdict.returncode:
        return f'spirv-val rejects the module: {verdict.stdout}{verdict.stderr}'
    print(f'xlate_smoke: OK, {len(module)} bytes of valid SPIR-V')
    return None


def main():
    program = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / 'build' / 'xlate' / f'totk_xlate{SUFFIX}'
    if not program.is_file():
        print(f'xlate_smoke: no {program}: run tools/build_xlate.py', file=sys.stderr)
        return 2
    with tempfile.TemporaryDirectory() as folder:
        problem = check(program, Path(folder))
    if problem:
        print(f'xlate_smoke: FAILED: {problem}', file=sys.stderr)
    return 1 if problem else 0


if __name__ == '__main__':
    sys.exit(main())
