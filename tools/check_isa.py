"""Finds instructions that a processor of level x86-64-v2 does not have in the objects of a --cpu v2 build.

    python tools/check_isa.py [--objdump PATH] FILE...      objects, archives or linked files

-march=x86-64-v2 only binds what the compiler chooses by itself. Inline assembly, intrinsics and functions with a
target attribute get past it, and the player finds out: 0.3.1 saved AVX registers in the thread switch and died at the
start on every processor without AVX. tools/build_game.py --cpu v2 therefore checks each runtime object before linking.

A function that may hold such instructions, because a check at run time guards every call, belongs in GUARDED.
Standard library only.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

# Function -> the check that keeps older processors out of it.
GUARDED = {
    'take_sha': 'runtime/sha256.c take: __builtin_cpu_supports("sha") && __builtin_cpu_supports("sse4.1")',
}

# Newer than v2 without looking like it. Everything else newer starts with v (AVX and up) or names a wide register.
# tzcnt is missing on purpose: compilers write it at every level where an old processor, which runs it as bsf, gets the
# same result.
NEWER = frozenset('''
    andn bextr blsi blsmsk blsr bzhi lzcnt mulx pdep pext rorx sarx shlx shrx movbe adcx adox
    aesdec aesdeclast aesenc aesenclast aesimc aeskeygenassist pclmulqdq
    pclmullqlqdq pclmulhqlqdq pclmullqhqdq pclmulhqhqdq
    sha1msg1 sha1msg2 sha1nexte sha1rnds4 sha256msg1 sha256msg2 sha256rnds2 rdrand rdseed
'''.split())
OLD_WITH_V = ('verr', 'verw')
WIDE_REGISTER = re.compile(r'%[yz]mm\d|%k[0-7]\b')

# The lines of llvm-objdump and GNU objdump (AT&T syntax). An address is short and indented in an object and starts
# the line in a linked file, so indentation says nothing.
FILE_LINE = re.compile(r'(.*?):\s+file format ')
FUNCTION_LINE = re.compile(r'[0-9a-f]*\s*<(.+)>:$')
CODE_LINE = re.compile(r'\s*[0-9a-f]+:\s*'
                       r'(?:(?:rep|repe|repz|repne|repnz|lock|notrack|data16|[cdefgs]s)\s+)*(\S+)')


def find_objdump():
    """An objdump on PATH, LLVM's first; None without one."""
    return shutil.which('llvm-objdump') or shutil.which('objdump')


def is_newer(mnemonic, line):
    # llvm-objdump writes the size of the operands behind the name: mulxq, andnl, movbew.
    return (mnemonic in NEWER or mnemonic[-1:] in 'bwlq' and mnemonic[:-1] in NEWER or mnemonic.startswith('v') and mnemonic not in OLD_WITH_V
            or WIDE_REGISTER.search(line) is not None)


def scan_one(path, objdump):
    """{(object, function): Counter of mnemonics} for the functions of one file that need a newer processor."""
    done = subprocess.run([objdump, '-d', '--no-show-raw-insn', str(path)], capture_output=True, text=True,
                          errors='replace')
    if done.returncode:
        sys.exit(f'check_isa: {objdump} failed on {path}: {done.stderr.strip()[:300]}')
    found, member, function = {}, str(path), None
    for line in done.stdout.splitlines():
        code = CODE_LINE.match(line)
        if code:
            if function not in GUARDED and is_newer(code[1], line):
                found.setdefault((member, function), Counter())[code[1]] += 1
        elif header := FUNCTION_LINE.match(line):
            function = header[1]
        elif header := FILE_LINE.match(line):
            member = header[1].strip()   # each object of an archive has its own
    return found


def scan(paths, objdump):
    found = {}
    with ThreadPoolExecutor(min(16, os.cpu_count() or 1)) as pool:
        for part in pool.map(lambda path: scan_one(path, objdump), paths):
            found.update(part)
    return found


def report(found):
    lines = [f'  {function} in {member}: ' + ', '.join(f'{m} x{n}' for m, n in count.most_common(6))
             for (member, function), count in sorted(found.items(), key=lambda item: (item[0][0], item[0][1] or ''))]
    return '\n'.join(['instructions above x86-64-v2 in a --cpu v2 build; a processor without AVX or BMI stops on them. '
                      'Write SSE4.2 code for it (#ifndef __AVX__), or check the processor at run time and name that '
                      'check in tools/check_isa.py GUARDED:', *lines])


def check_objects(paths, objdump, record):
    """Checks the objects that changed since the last clean check, whose sizes and times are in the file `record`.
    Returns the text of the failure or None. Without a disassembler it warns and passes: this guards a build, it is
    not needed to make one."""
    if not objdump:
        print('check_isa: no llvm-objdump or objdump; the v2 instruction check is skipped', file=sys.stderr)
        return None
    now = {}
    for path in paths:
        stat = path.stat()
        now[str(path)] = [stat.st_size, stat.st_mtime_ns]
    try:
        clean = json.loads(record.read_text())
    except (OSError, ValueError):
        clean = {}
    changed = [path for path in paths if clean.get(str(path)) != now[str(path)]]
    found = scan(changed, objdump)
    if found:
        record.unlink(missing_ok=True)
        return report(found)
    record.write_text(json.dumps(now))
    print(f'check_isa: {len(changed)} of {len(paths)} runtime objects scanned, none above x86-64-v2')
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('files', nargs='+', type=Path)
    ap.add_argument('--objdump', type=Path, help='the disassembler (default: the one on PATH)')
    a = ap.parse_args()
    objdump = str(a.objdump) if a.objdump and a.objdump.is_file() else find_objdump()
    if not objdump:
        sys.exit('check_isa: no llvm-objdump or objdump found')
    found = scan(a.files, objdump)
    if found:
        sys.exit(report(found))
    print(f'check_isa: {len(a.files)} files, no instructions above x86-64-v2')


if __name__ == '__main__':
    main()
