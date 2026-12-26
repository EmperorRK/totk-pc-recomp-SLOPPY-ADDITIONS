"""The small tools around a build, on made-up builds:

  check_isa       finds the functions that need a newer processor than x86-64-v2. A C file with functions for old and for
                  new processors is compiled here, so what has to be found is known from its target attributes.
  compile_budget  (tools/build_game.py) keeps the compile jobs within the memory that is there.
  pgo             merges the counts of an instrumented build with the right llvm-profdata, and its record tells later
                  which code the profile fits.

    python tests/build_tools_test.py --cc clang
"""
import argparse
import contextlib
import io
import json
import os
import random
import shutil
import subprocess
import sys
from collections import Counter
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'tests' / 'diff'), str(ROOT / 'tools')]
from common import compiler, compiler_env, scratch  # noqa: E402
import build_game  # noqa: E402
import check_isa  # noqa: E402
import pgo  # noqa: E402

WIN = os.name == 'nt'
wrong = []


def need(ok, what):
    if not ok:
        wrong.append(what)
        print(f'wrong: {what}'[:600])


@contextlib.contextmanager
def quiet():
    said = io.StringIO()
    with contextlib.redirect_stdout(said), contextlib.redirect_stderr(said):
        yield said


def refusal(work):
    """The text a tool stops with, or None."""
    try:
        with quiet():
            work()
    except SystemExit as stop:
        return str(stop.code)
    return None


# ---- check_isa

HEAD = '#include <immintrin.h>\n#include <nmmintrin.h>\ntypedef unsigned long long U;\n'
OLD = {     # what every processor of level v2 runs
    'old_sum': ('', 'float f(float *a) { float s = 0; for (int i = 0; i < 64; i++) s += a[i] * a[63 - i]; return s; }'),
    'old_popcnt': ('popcnt', 'U f(U a) { return _mm_popcnt_u64(a); }'),
    'old_crc': ('sse4.2', 'U f(U a) { return _mm_crc32_u64(a, 7); }'),
    'old_shuffle': ('ssse3', '__m128i f(__m128i a) { return _mm_shuffle_epi8(a, a); }'),
    'old_string': ('', 'void f(char *a, U n) { __asm__ volatile("rep stosb" : "+D"(a), "+c"(n) : "a"(0) : "memory"); }'),
    'old_lock': ('', 'void f(int *a) { __asm__ volatile("lock xaddl %%eax, (%0)" : : "r"(a) : "eax", "memory"); }'),
    'old_verr': ('', 'void f(short a) { __asm__ volatile("verr %0" : : "r"(a) : "cc"); }'),
    'old_tzcnt': ('', 'void f(int a) { __asm__ volatile("tzcntl %0, %%eax" : : "r"(a) : "eax", "cc"); }'),
}
NEW = {     # the function has at least one of these mnemonics that it must not have
    'new_sum': ('avx2,fma', 'float f(float *a) { float s = 0; for (int i = 0; i < 64; i++) s += a[i] * a[63 - i]; return s; }', 'v'),
    'new_bmi2': ('bmi2', 'U f(U a, U b) { return _pdep_u64(a, b) + _pext_u64(b, a); }', 'pdep pext'),
    'new_mulx': ('bmi2', 'U f(U a, U b) { U h; return _mulx_u64(a, b, &h) ^ h; }', 'mulx'),
    'new_shift': ('bmi2', 'U f(U a, U b) { return a << (b & 63); }', 'shlx'),
    'new_andn': ('bmi', 'U f(U a, U b) { return ~a & b; }', 'andn'),
    'new_blsr': ('bmi', 'U f(U a) { return a & (a - 1); }', 'blsr'),
    'new_lzcnt': ('lzcnt', 'U f(U a) { return _lzcnt_u64(a); }', 'lzcnt'),
    'new_movbe': ('movbe', 'U f(U *a) { return __builtin_bswap64(*a); }', 'movbe'),
    'new_adx': ('adx', 'void f(void) { __asm__ volatile("adcx %%rax, %%rcx" : : : "rcx", "cc"); }', 'adcx'),
    'new_aes': ('aes', '__m128i f(__m128i a) { return _mm_aesenc_si128(a, a); }', 'aesenc'),
    'new_pclmul': ('pclmul', '__m128i f(__m128i a) { return _mm_clmulepi64_si128(a, a, 0); }', 'pclmulqdq pclmullqlqdq'),
    'new_sha': ('sha,sse4.1', '__m128i f(__m128i a) { return _mm_sha256msg1_epu32(a, a); }', 'sha256msg1'),
    'new_random': ('rdrnd', 'int f(unsigned *a) { return _rdrand32_step(a); }', 'rdrand'),
    'new_prefixed': ('', 'void f(int *a) { __asm__ volatile("lock; .byte 0x90; vzeroupper" : : : "memory"); }', 'vzeroupper'),
    'new_wide': ('avx512f', '__m512 f(__m512 *a) { return _mm512_add_ps(a[0], a[1]); }', 'v'),
    'take_sha': ('sha,sse4.1', '__m128i f(__m128i a) { return _mm_sha256msg2_epu32(a, a); }', 'sha256msg2'),
}


def isa(cc, folder):
    def run(*command):
        done = subprocess.run([str(c) for c in command], capture_output=True, text=True, env=compiler_env(), cwd=folder)
        assert done.returncode == 0, done.stderr[:2000]
    functions = {name: body[:2] for name, body in (*OLD.items(), *NEW.items())}
    r = random.Random(4)
    order = list(functions)
    r.shuffle(order)
    objects = {'one.o': order[::2], 'two.o': order[1::2]}
    for name, inside in objects.items():
        source = HEAD
        for f in inside:
            target, body = functions[f]
            target = f'target("{target}")' if target else ''
            source += body.replace(' f(', f' {f}(', 1).join((f'__attribute__((noinline, used{", " + target if target else ""})) ', '\n'))
        (folder / name).with_suffix('.c').write_text(source + 'int main(void) { return 0; }\n' * (name == 'one.o'))
        run(cc, '-O3', '-ffast-math', '-march=x86-64-v2', '-c', (folder / name).with_suffix('.c'), '-o', folder / name)
    beside = Path(cc).parent
    objdump = next((str(p) for p in (beside / 'llvm-objdump.exe', beside / 'llvm-objdump') if p.is_file()), None) or check_isa.find_objdump()
    ar = next((str(p) for p in (beside / 'llvm-ar.exe', beside / 'llvm-ar') if p.is_file()), None) or shutil.which('llvm-ar') or shutil.which('ar')
    if not objdump or not ar:
        return 'no objdump: check_isa left out'
    run(ar, 'rcs', 'both.a', 'one.o', 'two.o')
    run(cc, 'one.o', 'two.o', '-o', 'linked.exe')

    must = {name for name in NEW if name != 'take_sha'}       # that one asks the processor first (GUARDED)
    for files in (['one.o', 'two.o'], ['both.a'], ['linked.exe']):
        found = check_isa.scan([folder / f for f in files], objdump)
        ours = {f: counts for (_, f), counts in found.items() if f in functions}
        need(set(ours) == must, f'{files}: found but fine {set(ours) - must}, not found {must - set(ours)}')
        for f, counts in ours.items():
            named = NEW[f][2]
            need(any(m.startswith(tuple(named.split())) for m in counts), f'{files}: {f} has {dict(counts)}')
        if files != ['linked.exe']:
            members = {f: Path(member.replace('(', '/').rstrip(')')).name for (member, f) in found}
            need(all(f in objects[members[f]] for f in must & set(members)), f'{files}: a function in the wrong object: {members}')

    # The check of a build: what it stops with, and what it does not look at again
    paths, record = [folder / 'good one.o', folder / 'good two.o'], folder / 'isa.json'
    good = 'int {0}(int a) {{ return a + 1; }}\n'
    for path in paths:
        (folder / 'good.c').write_text(good.format(path.stem.replace(' ', '_')))
        run(cc, '-O2', '-march=x86-64-v2', '-c', 'good.c', '-o', path)
    looked, real = Counter(), check_isa.scan_one

    def scan_one(path, *more):
        looked[path.name] += 1
        return real(path, *more)

    def check(expect, files=paths):
        looked.clear()
        with mock.patch.object(check_isa, 'scan_one', scan_one), quiet():
            answer = check_isa.check_objects(files, objdump, record)
        need(looked == Counter(expect), f'looked at {dict(looked)}, not at {expect}')
        return answer
    need(check(['good one.o', 'good two.o']) is None and check([]) is None, 'good objects are refused')
    os.utime(paths[1], ns=(5, 5))
    need(check(['good two.o']) is None, 'a changed object is refused')
    shutil.copy(folder / 'two.o', paths[1])
    answer = check(['good two.o'])
    need(answer and all(f in answer for f in must & set(objects['two.o'])) and 'x86-64-v2' in answer, f'the build is not stopped: {answer}')
    need(check(['good one.o', 'good two.o']), 'an object that failed passes the second time')
    with quiet() as said:
        need(check_isa.check_objects(paths, None, record) is None and 'skipped' in said.getvalue(), 'no disassembler: no warning, or no build')
    for files, stops in ((['one.o'], True), (['good one.o'], False)):
        with mock.patch.object(sys, 'argv', ['check_isa', '--objdump', objdump, *(str(folder / f) for f in files)]):
            need((refusal(check_isa.main) is not None) == stops, f'check_isa {files}')
    return f'{len(functions)} functions'


# ---- compile_budget

def budget():
    r, gib, job = random.Random(1), build_game.GiB, build_game.JOB_MEM
    for _ in range(3000):
        total = int(2 ** r.uniform(0, 9) * gib)
        free = r.choice([None, 0, -1, int(r.random() * total), int(r.random() * total), 2 * total])
        got = build_game.compile_budget(total, free)
        limits = [50 * gib, 0.8 * total] + ([0.8 * max(free, 0)] if free is not None else [])
        need(0 <= min(limits) - got < 1, f'{total / gib:.1f} GiB, free {free}: {got}, the smallest limit is {min(limits)}')
        if len(wrong) > 5:
            break
    need(600 << 20 < job <= gib, 'the largest file takes 568 MiB to compile')


# ---- pgo

def profiles(folder):
    root, build, path = folder / 'check out', folder / 'instrumented', folder / 'on path'
    name = f'llvm-profdata{pgo.EXE}'

    def put(where, text=''):
        where.parent.mkdir(parents=True, exist_ok=True)
        where.write_text(text)
        where.chmod(0o755)
        return where
    path.mkdir()
    root.mkdir()
    env = {'GIT_CONFIG_GLOBAL': os.devnull, 'GIT_AUTHOR_NAME': 'x', 'GIT_AUTHOR_EMAIL': 'x@x', 'GIT_COMMITTER_NAME': 'x', 'GIT_COMMITTER_EMAIL': 'x@x'}
    git = lambda *a: subprocess.run(['git', '-C', str(root), *a], check=True, capture_output=True, text=True, env={**os.environ, **env}).stdout.strip()

    # Which llvm-profdata: each place that is searched later is filled first
    with mock.patch.object(pgo, 'ROOT', root), mock.patch.dict(os.environ, PATH=str(path)):
        need('--toolchain' in (refusal(lambda: pgo.llvm_profdata(None)) or ''), 'no program anywhere: no word of --toolchain')
        there = put(path / name)
        need(pgo.llvm_profdata(None) == there, 'not the one on the PATH')
        put(root / 'toolchain/llvm-mingw-20250101/llvm-mingw-x/bin' / name)
        newest = put(root / 'toolchain/llvm-mingw-20261231/llvm-mingw-x/bin' / name)
        put(root / 'toolchain/llvm-mingw-20260704/llvm-mingw-x/bin' / name)
        need(pgo.llvm_profdata(None) == newest, 'not the newest toolchain of the checkout')
        named = folder / 'named'
        need(str(named) in (refusal(lambda: pgo.llvm_profdata(named)) or ''), 'the named toolchain has none, and another is taken')
        there = put(named / 'bin' / name)
        need(pgo.llvm_profdata(named) == there, 'not the one of the named toolchain')

    # A whole merge. git is real; ninja and llvm-profdata are played by this function
    put(root / 'recomp/gen.py', 'x')
    for header in 'guest.h', 'simd/v.h', 'only_runtime.h', 'unused.h':
        put(root / 'runtime' / header, header)
    put(folder / 'outside.h')
    git('init', '-q')
    git('add', 'recomp')
    git('commit', '-qm', 'x')
    deps = ('out/obj/main/1.o: #deps 3, deps mtime 7 (VALID)\n    runtime/guest.h\n    generated/x.h\n    ../outside.h\n\n'
            'out\\obj\\sdk\\2.o: #deps 1, deps mtime 7 (VALID)\n    runtime\\simd\\v.h\n\n'.replace('\\', os.sep)
            + 'out/obj/runtime/a.o: #deps 2, deps mtime 7 (VALID)\n    runtime/only_runtime.h\n    runtime/guest.h\n\n')
    merged, real = [], pgo.output

    def output(command, **options):
        program = Path(command[0]).name
        if program == 'git':
            return real(command, **options)
        if '-t' in command:
            return deps if (options.get('cwd'), command[command.index('-f') + 1]) == (root, build / 'build.ninja') else ''
        merged.append([str(c) for c in command])
        need(program == name, f'{command[0]} merges')
        if broken:
            Path(command[command.index('-o') + 1]).write_text('half')
            sys.exit('broken')
        Path(command[command.index('-o') + 1]).write_text('the profile')
        return ''
    broken, out = False, folder / 'new folder/pgo-v1.profdata'
    with mock.patch.object(pgo, 'ROOT', root), mock.patch.object(pgo, 'output', output), \
            mock.patch.object(sys, 'argv', ['pgo', 'merge', str(build), '--version', 'v1', '--out', str(out), '--toolchain', str(named)]):
        need('run the instrumented game' in (refusal(pgo.main) or ''), 'merges without counts')
        counts = [put(build / 'pgo' / f'{i}.profraw', 'x') for i in range(3)]
        put(build / 'pgo/notes.txt')
        stop = refusal(pgo.main)
        need(stop is None and out.read_text() == 'the profile', f'the merge stops with {stop}')
        need(len(merged) == 1 and merged[0][0] == str(named / 'bin' / name) and '--failure-mode=all' in merged[0]
             and sorted(merged[0][-3:]) == sorted(map(str, counts)), f'merges with {merged}')
        record = json.loads(out.with_suffix('.json').read_text())
        need((record['version'], record['raw_files'], record['recomp_tree']) == ('v1', 3, git('rev-parse', 'HEAD:recomp'))
             and set(record['gen_headers']) == {'guest.h', 'simd/v.h'}, f'the record: {record}')

        # Later: which headers are not as they were
        need(pgo.stale_headers(record, root) == [], 'headers that did not change are stale')
        put(root / 'runtime/guest.h', 'changed')
        put(root / 'runtime/unused.h', 'changed')
        need(pgo.stale_headers(record, root) == ['guest.h'], 'a changed header is not stale, or another one is')
        (root / 'runtime/simd/v.h').unlink()
        need(set(pgo.stale_headers(record, root)) == {'guest.h', 'simd/v.h'}, 'a header that is gone is not stale')
        need(pgo.stale_headers({'version': 'v1'}, root) is None, 'a record without headers')

        # A merge that fails leaves the profile of before, and nothing half done
        put(root / 'runtime/simd/v.h', 'v')
        broken = True
        need(refusal(pgo.main) == 'broken' and out.read_text() == 'the profile' and len(list(out.parent.iterdir())) == 2, 'a failed merge leaves its traces')
        broken = False
        put(root / 'recomp/gen.py', 'changed')
        need('uncommitted' in (refusal(pgo.main) or ''), 'a changed generator gets a record')
        git('commit', '-qam', 'y')
        deps = 'out/obj/runtime/a.o: #deps 1\n    runtime/guest.h\n'
        need('checkout' in (refusal(pgo.main) or ''), 'a build of another checkout gets a record')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cc', default=compiler())
    a = ap.parse_args()
    with scratch('build-tools') as folder:
        folder = Path(folder).resolve()
        (folder / 'isa').mkdir()
        (folder / 'pgo').mkdir()
        about = isa(shutil.which(a.cc) or a.cc, folder / 'isa')
        budget()
        profiles(folder / 'pgo')
    print(f'build_tools_test: check_isa on {about}; {len(wrong)} wrong')
    return 1 if wrong else 0


if __name__ == '__main__':
    sys.exit(main())
