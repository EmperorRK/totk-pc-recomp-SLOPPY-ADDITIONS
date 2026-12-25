"""runtime/nso.c, the reader of the game's executables, on files and packed blocks made here (nso_check.c).

Usage: nso_check.py [--cc CLANG]
Versions of the source with a planted fault each have to fail.
"""
import argparse
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FAULTS = {
    'a long length ends one byte early': ('if (more < 255) return 1;', 'if (more <= 255) return 1;'),
    'a cut length is accepted': ('    return 0;\n}\n\n// The block format', '    return 1;\n}\n\n// The block format'),
    'new bytes beyond the input': (' || fresh > (size_t)(end - in)', ''),
    'new bytes beyond the output': (' || fresh > (size_t)(out_end - out)) return 0;\n        memcpy', ') return 0;\n        memcpy'),
    'a match beyond the output': (' || repeat > (size_t)(out_end - out)', ''),
    'a match before the output': (' || distance > (size_t)(out - to)', ''),
    'a distance of 0': ('distance == 0 || ', ''),
    'the wide copy without room': (' && out_end - out >= 32', ''),
    'the wide copy over itself': ('distance >= 16 && repeat', 'distance >= 8 && repeat'),
    'half of a distance': ('if (end - in < 2) return 0;', ''),
    'too short a result': ('return out == out_end;', 'return 1;'),
    'a match that repeats itself': ('out += n, repeat -= n, distance += n;', 'out += n, repeat -= n, distance += n + 1;'),
    'the size of .bss': ('header.segment[NSO_DATA].other', 'header.segment[NSO_TEXT].other'),
    'the packed size of an unpacked segment': ('s->packed ? header.packed_size[i] : s->size', 'header.packed_size[i]'),
    'the end of the file': ('(uint64_t)header.segment[i].file_at + s->stored_size > length', 'header.segment[i].file_at + s->stored_size > length'),
    'segments over each other': ('if (s->at < end)', 'if (s->at < 0)'),
}


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    a = ap.parse_args()
    text = (ROOT / 'runtime' / 'nso.c').read_text('utf-8')
    parent = Path(tempfile.gettempdir()) / 'totk-tests'   # as in platform_test.py
    parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent, ignore_cleanup_errors=True) as work:
        def run(name, source, *flags):   # a fault may make it run forever
            c, exe = Path(work) / f'{name}.c', Path(work) / f'{name}.exe'
            c.write_text(source, 'utf-8')
            subprocess.run([a.cc, '-O2', '-fno-strict-aliasing', '-std=gnu11', *flags, '-I', str(ROOT / 'runtime'), str(c),
                            str(ROOT / 'tests' / 'nso_check.c'), '-o', str(exe)], check=True)
            try:
                return subprocess.run([str(exe)], capture_output=True, text=True, timeout=20)
            except subprocess.TimeoutExpired as e:
                return subprocess.CompletedProcess(e.cmd, 1, 'nso: no end\n')

        def fault(item):
            n, (name, (old, new)) = item
            if text.count(old) != 1:
                return f'{name}: its line is not in the file once'
            return None if run(f'fault{n}', text.replace(old, new), '-w').returncode else f'{name}: not noticed'

        with ThreadPoolExecutor(4) as pool:
            whole = pool.submit(run, 'nso', text, '-Wall', '-Wextra', '-Werror')
            missed = [m for m in pool.map(fault, enumerate(FAULTS.items())) if m]
            whole = whole.result()
        print(whole.stdout, end='')
        print(f'{len(FAULTS) - len(missed)} of {len(FAULTS)} planted faults noticed')
        print(*missed, sep='\n')
        return int(whole.returncode != 0 or bool(missed))


if __name__ == '__main__':
    sys.exit(main())
