"""Our own C functions in place of lifted ones (`replace` lines, docs/native-functions.md), end to end on a made-up game:
tests/replace/game.c compiled for ARM64 and lifted by recomp/gen.py, tests/replace/ours.c as the native repository's
functions, and the runtime's patches.c, replace.c and replace_check.c in tests/replace/harness.c.

Covers integer, float, vector, aggregate and stack arguments and every kind of result, memory writes, direct, indirect and
tail calls, calls back into the game, the switch, patches of a mod at the function and below it, the check (right and
wrong replacements, locks, input another thread changes), and the errors of a wrong table. No game files.

    python tests/replace_test.py [--cc CLANG]     (needs a clang with the AArch64 target, and lld)
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HERE = ROOT / 'tests' / 'replace'
for d in ('tests', 'tests/diff', 'tools', 'recomp'):
    sys.path.insert(0, str(ROOT / d))
import build_game  # noqa: E402
import native_build  # noqa: E402
import platform_layer  # noqa: E402
import replace  # noqa: E402
from common import compiler  # noqa: E402

BASE, RO, DATA = 0x7000000000, 0x4000, 0x5000
BUILD_ID = bytes(range(1, 21)) + bytes(12)
CC = None
build_game.set_lifted_abi(build_game.LIFTED_ABI)

SIGNATURES = {   # the game's function: (ours, signature)
    't_ints': ('n_ints', 'i64(i32,u64,u8,i16,b8)'), 't_floats': ('n_floats', 'f32(f32,f64,f32)'),
    't_stack': ('n_stack', 'u64(u64,u64,u64,u64,u64,u64,u64,u64,u8,u64,f32,f32,f32,f32,f32,f32,f32,f32,f32,i32)'),
    't_spill': ('n_spill', 'u64(u64,u64,u64,u64,u64,u64,u64,u64x2,u64,f32,f32,f32,f32,f32,f32,f32x3,f32,u8,v128,u16)'),
    't_cross': ('n_cross', 'f32x3(f32x3,f32x3)'), 't_hfa4': ('n_hfa4', 'f32x4(f32x4,f32)'),
    't_doubles': ('n_doubles', 'f64x2(f64x2,f64)'), 't_vector': ('n_vector', 'v128(v128,v128)'),
    't_pair': ('n_pair', 'u64x2(u64x2,u64)'), 't_sret': ('n_sret', 'sret(u64,u32)'), 't_i8': ('n_i8', 'i8(i32)'),
    't_bool': ('n_bool', 'b8(u64,u64)'), 't_write': ('n_write', 'void(ptr,u32,u32)'), 't_inner': ('n_inner', 'u64(u64)'),
    't_apply': ('n_apply', 'u64(cpu,ptr,u32,u64)'), 't_atomic': ('n_atomic', 'u32(ptr)'),
    't_sometimes': ('n_sometimes', 'u32(ptr,u32)'), 't_wrong': ('n_wrong', 'u32(cpu,ptr,u32)'),
    't_copies': ('n_copies', 'u64(cpu,ptr,ptr,u64,u64)'),
    't_shared': ('n_shared', 'u32(ptr)'), 't_modded': ('n_modded', 'u64(u64)'), 't_entry': ('n_entry', 'u64(u64)'),
}


def run(*args, **kw):
    r = subprocess.run([str(a) for a in args], capture_output=True, text=True, **kw)
    if r.returncode:
        raise SystemExit(f'{args[0]} ... {args[-1]}\n{r.stdout}{r.stderr}')
    return r.stdout


def tool(name):
    p = Path(CC).with_name(name + Path(CC).suffix)
    return p if p.is_file() else name


class Game:
    """game.c as an ExeFS main: symbols {name: offset}, word(offset), the image."""

    def __init__(self, d):
        o, elf, script = d / 'game.o', d / 'game.elf', d / 'game.ld'
        run(CC, '--target=aarch64-none-elf', '-mcpu=cortex-a57', '-O2', '-ffreestanding', '-fno-pic', '-mcmodel=small',
            '-ffp-contract=off', '-mno-outline-atomics', '-fno-asynchronous-unwind-tables', '-c', HERE / 'game.c', '-o', o)
        script.write_text('SECTIONS { .text 0x8 : { *(.text*) } .rodata %#x : { *(.rodata*) } .data %#x : { *(.data*) }\n'
                          '.bss %#x : { *(.bss*) *(COMMON) } /DISCARD/ : { *(.comment) *(.note*) } }'
                          % (RO + 0x100, DATA + 0x10, DATA + 0x800))
        run(tool('ld.lld'), '-T', script, '--no-gc-sections', '-e', 't_ints', o, '-o', elf)
        self.at = {f[0]: int(f[2], 16) for f in map(str.split, run(tool('llvm-nm'), '-P', elf).splitlines())}

        def section(name):
            out = d / 'section.bin'
            out.unlink(missing_ok=True)
            run(tool('llvm-objcopy'), '-O', 'binary', '-j', name, elf, out)
            return out.read_bytes() if out.is_file() else b''
        text = struct.pack('<II', 0x14000002, RO) + section('.text')
        ro = b'MOD0' + struct.pack('<6i', DATA - RO, 0, 0, -RO, -RO, 0)
        ro = ro.ljust(0x100, b'\0') + section('.rodata')
        data = bytes(16) + section('.data')      # an empty .dynamic, then .data
        bss = max(self.at.values()) + 0x1000 - DATA - len(data)
        assert len(text) <= RO and len(ro) <= DATA - RO
        hdr, off = bytearray(0x100), 0x100
        hdr[:4] = b'NSO0'
        for i, (mem, s) in enumerate(((0, text), (RO, ro), (DATA, data))):
            struct.pack_into('<IIII', hdr, 0x10 + 0x10 * i, off, mem, len(s), bss if i == 2 else 0)
            struct.pack_into('<I', hdr, 0x60 + 4 * i, len(s))
            off += len(s)
        hdr[0x40:0x60] = BUILD_ID
        self.nso = bytes(hdr) + text + ro + data
        self.image = text.ljust(RO, b'\0') + ro.ljust(DATA - RO, b'\0') + data + bytes(bss)
        self.functions = {n: a for n, a in self.at.items() if n.startswith('t_')}

    def word(self, off):
        return struct.unpack_from('<I', self.image, off)[0]

    def find(self, name, word):
        """The offset of the instruction word in the function."""
        a = self.at[name]
        while self.word(a) != word:
            assert self.word(a) != 0xD65F03C0, f'{name} has no {word:08x}'
            a += 4
        return a

    def branch(self, a, name):
        return 0x14000000 | (self.at[name] - a >> 2) & 0x3FFFFFF


class Replace(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.d = Path(tempfile.mkdtemp(prefix='replace-'))
        cls.addClassCleanup(shutil.rmtree, cls.d, ignore_errors=True)
        cls.game = g = Game(cls.d)
        (cls.d / 'exefs').mkdir()
        (cls.d / 'exefs' / 'main').write_bytes(g.nso)
        deep, entry = g.find('t_deep', 0x91019000), g.at['t_entry']      # add x0, x0, #100
        cls.patches = '\n'.join([
            'set mod_deep TEST_DEEP 0', f'site mod_deep main {deep:x} 91019000 91032000',
            'set mod_entry TEST_ENTRY 0', f'site mod_entry main {entry:x} {g.word(entry):08x} d503201f',
            'set mod_hook TEST_HOOK 0', f'code mod_hook main {entry:x} {g.word(entry):08x} {g.branch(entry, "t_hook"):08x}',
            'entry main ' + ' '.join(f'{a:x}' for a in g.functions.values()), f'hook main {entry:x}', ''])
        (cls.d / 'patches.txt').write_text(cls.patches)
        cls.addresses = ''.join(f'#define AT_{n} {BASE + a:#x}ull\n' for n, a in g.at.items() if n[:2] in ('t_', 'g_'))
        cls.addresses += f'#define GAME_BASE {BASE:#x}ull\n#define GAME_DATA {DATA:#x}\n'
        cls.repo, cls.commit = cls.native('repo', cls.table())

    @classmethod
    def line(cls, name, signature=None, word=None, offset=None, ours=None, tail=''):
        a = cls.game.at[name] if offset is None else offset
        s, sig = SIGNATURES[name]
        return f'replace ours main {a:x} {cls.game.word(a) if word is None else word:08x} {ours or s} {signature or sig}{tail}'

    @classmethod
    def table(cls, *lines, build_id=BUILD_ID.hex()):
        if not lines:   # t_apply gets a pointer to t_square: named, so that the check has a copy of it
            tail = {'t_apply': f' calls=main+{cls.game.at["t_square"]:x}'}
            lines = [cls.line(n, tail=tail.get(n, '')) for n in SIGNATURES]
        return '\n'.join([f'buildid main {build_id}', 'set ours TEST_OURS 0', *lines, ''])

    @classmethod
    def native(cls, name, table, source=None, other=None):
        """A native repository with one commit: (folder, commit)."""
        r = cls.d / name
        for f, text in {'replace/test.txt': table, 'src/ours.c': source or (HERE / 'ours.c').read_text(),
                        'include/ours.h': (HERE / 'ours.h').read_text(), 'include/addresses.h': cls.addresses,
                        'notes.txt': 'not taken', **(other or {})}.items():
            (r / f).parent.mkdir(parents=True, exist_ok=True)
            (r / f).write_text(text)
        git = ['git', '-C', r, '-c', 'user.name=t', '-c', 'user.email=t@localhost', '-c', 'core.autocrlf=false']
        run('git', 'init', '-q', r)
        run(*git, 'add', '-A')
        run(*git, 'commit', '-qm', 'x')
        return r, run(*git, 'rev-parse', 'HEAD').strip()

    def gen(self, out, *args, patches='patches.txt', ok=True):
        r = subprocess.run([sys.executable, str(ROOT / 'recomp' / 'gen.py'), '--exefs', str(self.d / 'exefs'), '--out',
                            str(self.d / out), '--modules', 'main', '--jobs', '1', '--chunk-fns', '8', '--patches',
                            str(self.d / patches), *map(str, args)], capture_output=True, text=True)
        self.assertEqual(r.returncode == 0, ok, r.stderr)
        return r.stderr

    def build(self, out, *args):
        """Lift with the native repository, then compile as tools/build_game.py does: the harness's path."""
        self.gen(out, '--native', f'{self.repo}@{self.commit}', *args)
        gen, work = self.d / out, self.d / f'{out}-build'
        work.mkdir()
        ours = native_build.Replacements(gen, work)
        rt = ROOT / 'runtime'
        inc = ['-I', rt, '-I', gen]
        gen_flags = build_game.GEN_FLAGS + inc
        rt_flags = build_game.RT_FLAGS + ['-Werror=implicit-function-declaration'] + inc
        checked = native_build.CHECKED_FLAGS if ours.check else []
        native = build_game.RT_FLAGS + native_build.NATIVE_FLAGS + ['-Werror', '-I', gen / 'native' / 'include', '-I', rt,
                                                                    '-include', gen / 'replaced.h', *checked]
        image = ','.join(map(str, self.game.image))
        (work / 'image.c').write_text(f'const unsigned char game_image[] = {{{image}}};\n'
                                      f'const unsigned game_image_size = {len(self.game.image)};\n')
        (work / 'addresses.h').write_text(self.addresses)
        jobs = [(s, native) for s in ours.sources]
        with ThreadPoolExecutor(os.cpu_count()) as pool:
            def compile_all(jobs):
                def one(job):
                    src, flags = job
                    o = work / (Path(src).stem + '.o') if src not in ours.sources else ours.object(src)
                    o.parent.mkdir(parents=True, exist_ok=True)
                    run(CC, *flags, '-c', src, '-o', o)
                    return o
                return list(pool.map(one, jobs))
            objs = compile_all(jobs)
            unseen, self.reasons = ours.check_symbols(native_build.nm_tool(CC))
            jobs = [(p, gen_flags) for p in sorted((gen / 'main').glob('*.c'))]
            jobs += [(p, rt_flags) for p in (gen / 'replace.c', rt / 'replace.c', rt / 'patches.c', rt / 'fma.c', rt / 'simd_lib.c', *platform_layer.sources())][1:]
            jobs += [(HERE / 'harness.c', rt_flags + ['-ffp-contract=off', '-I', work] + ['-DCHECKER'] * ours.check), (work / 'image.c', rt_flags)]
            shutil.copy(gen / 'replace.c', work / 'bridges.c')   # its object must not take runtime/replace.c's name here
            jobs.append((work / 'bridges.c', rt_flags))
            if ours.check:
                (work / 'replace_unseen.c').write_text(unseen)
                jobs += [(gen / 'replace_checked.c', gen_flags + checked), (work / 'replace_unseen.c', rt_flags),
                         (rt / 'replace_check.c', rt_flags)]
            objs += compile_all(jobs)
        exe = work / ('t.exe' if os.name == 'nt' else 't')
        run(CC, '-fuse-ld=lld', *objs, *platform_layer.LIBS, '-o', exe)
        return exe

    def modes(self, exe, *modes):
        for m in modes:
            r = subprocess.run([str(exe), m], capture_output=True, text=True, timeout=120)
            self.assertEqual(r.returncode, 0, f'{m}: {r.returncode}\n{r.stdout[-6000:]}{r.stderr[-2000:]}')

    def test_plain_build(self):
        exe = self.build('plain')
        self.assertFalse((self.d / 'plain' / 'replace_checked.c').exists())
        self.modes(exe, 'lifted', 'ours', 'mods')

    def test_check_build(self):
        exe = self.build('checked', '--replace-check')
        self.assertEqual([r for r in self.reasons if r], [])
        self.modes(exe, 'lifted', 'ours', 'mods', 'check')


    def stops(self, message, table=None, source=None, spec=None, *args):
        """The lift with this native repository ends with the message."""
        name = f'repo-{self.id().split(".")[-1]}-{len(list(self.d.iterdir()))}'
        repo, commit = self.native(name, table or self.table(), source)
        self.assertIn(message, self.gen('stop', '--native', spec(repo, commit) if spec else f'{repo}@{commit}', *args, ok=False))

    def test_wrong_tables(self):
        g, line = self.game, self.line
        self.stops('has no table for this version of the game', self.table(line('t_i8'), build_id='77' * 20))
        self.stops('needs one `buildid main', 'set ours TEST_OURS 0\n')
        self.stops('site lines are not allowed', self.table(line('t_i8'), 'site ours main 8 0 0'))
        self.stops('replaces no function', self.table('set other TEST_OTHER 0'))
        self.stops('n_i8 expects 12345678: another version of the game or a wrong address', self.table(line('t_i8', word=0x12345678)))
        self.stops('n_i8 replaces main+', self.table(line('t_i8', offset=g.at['t_i8'] + 4)))   # inside a function
        self.stops('is replaced twice', self.table(line('t_i8'), line('t_i8')))
        self.stops('unknown argument type \'int\'', self.table(line('t_i8', 'i8(int)')))
        self.stops('unknown result type', self.table(line('t_i8', 'f32x9()')))
        self.stops('with different signatures', self.table(line('t_i8'), line('t_bool', ours='n_i8')))
        self.stops('which the runtime watches', self.table(
            f'replace ours main {g.at["t_calls_modded"]:x} {g.word(g.at["t_calls_modded"]):08x} n_all u64(u64)'))
        self.stops('expected <folder>@<commit hash>', spec=lambda r, c: f'{r}@master')
        self.stops('has no commit 0123456789', spec=lambda r, c: f'{r}@0123456789')

    def test_missing_function(self):
        repo, commit = self.native('repo-missing', self.table(self.line('t_i8', ours='n_nowhere')))
        self.gen('missing', '--native', f'{repo}@{commit}')
        ours = native_build.Replacements(self.d / 'missing', self.d / 'missing-build')
        for s in ours.sources:
            ours.object(s).parent.mkdir(parents=True, exist_ok=True)
            run(CC, *build_game.RT_FLAGS, '-I', self.d / 'missing/native/include', '-I', ROOT / 'runtime', '-c', s, '-o', ours.object(s))
        with self.assertRaises(SystemExit) as e:
            ours.check_symbols(native_build.nm_tool(CC))
        self.assertIn(f'native commit {commit[:12]} lists n_nowhere (for main+', str(e.exception))

    def test_functions_the_check_refuses(self):
        source = '''#include <stdlib.h>
        #include <math.h>
        #include <stdint.h>
        int8_t n_i8(int32_t a) { return (int8_t)(sqrtf((float)a) + strtol(getenv("X"), 0, 10)); }'''
        repo, commit = self.native('repo-unseen', self.table(self.line('t_i8')), source)
        self.gen('unseen', '--native', f'{repo}@{commit}', '--replace-check')
        ours = native_build.Replacements(self.d / 'unseen', self.d / 'unseen-build')
        o = ours.object(ours.sources[0])
        o.parent.mkdir(parents=True, exist_ok=True)
        run(CC, *build_game.RT_FLAGS, *native_build.NATIVE_FLAGS, *native_build.CHECKED_FLAGS, '-c', ours.sources[0], '-o', o)
        text, reasons = ours.check_symbols(native_build.nm_tool(CC))
        self.assertRegex(reasons[0], r'^ours\.c uses \w+, whose memory writes the check cannot see$')
        self.assertIn(reasons[0], text)

    def files(self, out):
        return {p.relative_to(self.d / out).as_posix(): p.read_bytes() for p in sorted((self.d / out).rglob('*'))
                if p.is_file() and p.name not in ('manifest.json', 'lift_cache.json')}

    def test_without_replacements_nothing_changes(self):
        """No replace line: no file, no word of it in the generated C. One line changes its own chunk and patches.h."""
        self.gen('none')
        plain = self.files('none')
        self.assertFalse([n for n in plain if n.startswith('repl') or n.startswith('native')])
        self.assertFalse([n for n, b in plain.items() if b'replace' in b])
        repo, commit = self.native('repo-one', self.table(self.line('t_inner')))
        self.gen('none', '--native', f'{repo}@{commit}', '--replace-check')
        one = self.files('none')
        a = BASE + self.game.at['t_inner']
        changed = [n for n in plain if plain[n] != one[n]]
        self.assertEqual(len(changed), 2)
        chunk = next(n for n in changed if n != 'patches.h')
        self.assertIn(f'void RT_LIFTED f_{a:x}(CpuB *cb) {{ Cpu *const c = rt_cpu(cb);\n    if (__builtin_expect(rt_replace_on[0], 0)) '.encode(), one[chunk])
        self.assertIn('native/src/ours.c', one)
        self.assertNotIn('native/notes.txt', one)
        self.gen('none')
        self.assertEqual(self.files('none'), plain)


class Signatures(unittest.TestCase):
    def test_checked_copy(self):
        text = '\n'.join(['void RT_LIFTED f_1000(CpuB *cb) {', '    { SPILL; f_2000(CPUB(c)); }', '    { SPILL; f_3000(CPUB(c)); }',
                          '    { SPILL; __attribute__((musttail)) return f_3000(CPUB(c)); }', '    c->pc = x3; rt_dispatch(CPUB(c));',
                          '    RT_PLT_DIRECT(c, f_2000, 0x2000ull);', '    RT_PLT_DIRECT(c, f_3000, 0x3000ull);', '}'])
        self.assertEqual(replace.checked_copy(text, 0x1000, {0x1000, 0x2000}).split('\n'), [
            'void RT_LIFTED fk_1000(CpuB *cb) {', '    { SPILL; fk_2000(CPUB(c)); }', '    { SPILL; c->pc = 0x3000ull; rt_replace_dispatch(CPUB(c)); }',
            '    { SPILL; c->pc = 0x3000ull; __attribute__((musttail)) return rt_replace_dispatch(CPUB(c)); }',
            '    c->pc = x3; rt_replace_dispatch(CPUB(c));', '    RT_REPLACE_PLT(c, fk_2000, 0x2000ull);',
            '    RT_REPLACE_PLT(c, rt_replace_dispatch, 0x3000ull);', '}'])

    def test_what_cannot_run_twice(self):
        for word, what in {0xD4000021: 'system call', 0x885FFC20: 'lock', 0xB8E00020: 'lock', 0x889FFC20: 'lock',
                           0xD5033BBF: 'barrier', 0xD503207F: 'wait', 0xD53BE040: 'clock', 0xD50B7E20: 'cache'}.items():
            self.assertIn(what, replace.impure_word(word) or '', hex(word))
        for word in (0xD503201F, 0xD65F03C0, 0xD53BD040, 0xD53B4400, 0xD50B7420, 0xB9400020, 0xF8216802, 0x9B017C00):
            self.assertIsNone(replace.impure_word(word), hex(word))


def main():
    global CC
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', default=compiler())
    args, rest = ap.parse_known_args()
    CC = shutil.which(args.cc) or args.cc
    unittest.main(argv=[sys.argv[0], *rest])


if __name__ == '__main__':
    main()
