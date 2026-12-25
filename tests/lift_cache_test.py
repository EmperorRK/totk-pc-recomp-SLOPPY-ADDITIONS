"""recomp/gen.py's lift cache (<mod>/lift_cache.json) on a module it makes itself: a run with unchanged inputs reuses
every chunk, a changed patch site, spin wait or function hook lifts only the chunk that holds it, a site two ordered
sets contest tests its pick byte (recomp/patches.py `ordered`) while one ordered set alone is emitted as an unordered
one, a chunk file or cache entry changed behind the cache's back is not taken, a cache that cannot be written only warns, TOTK_LIFT_CACHE=0 and a change to
the generator's sources or options lift everything, a bound PLT stub (--plt-direct) keys its chunk, a hook on the
patch page is called as the host function it is (compiled and run), and the output always equals a --no-cache lift's,
folded.txt included. No game files.

Run with .venv (lz4 and numpy, as recomp/): python tests/lift_cache_test.py
"""
import hashlib
import inspect
import json
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tests'))
sys.path.insert(0, str(ROOT / 'tests' / 'diff'))
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'recomp'))
import emit  # noqa: E402
import gen  # noqa: E402
import layout  # noqa: E402
import patches  # noqa: E402
from liftcache import ChunkKeys  # noqa: E402
from check_content import GENERATED_MARKER  # noqa: E402
from common import MSYS_BIN, compiler  # noqa: E402
# The jump table module and the NSO writer of tests/exefs_patches_test.py; a change there changes this test's module,
# and test_reuse_and_invalidation checks that it still has its jump table (folded.txt 1020 1024).
from exefs_patches_test import JT_DATA, JT_RO, JT_TEXT, MOV_W8_100, MOV_W8_200, RET, nso  # noqa: E402

MOV_W8_300 = 0x52806008


def bl(pc, target):
    return 0x94000000 | (((target - pc) >> 2) & 0x3FFFFFF)


# The jump table module of tests/exefs_patches_test.py (fn at 0x8, its table in .rodata) and two more functions after
# it that call each other, so both are function starts: g: bl h; ret, h: mov w8, #0x100; bl g; ret. With --chunk-fns 1
# each of fn, g and h is a chunk of its own; h's mov is the patch site.
G = len(JT_TEXT)
H = G + 8
TEXT = JT_TEXT + struct.pack('<5I', bl(G, H), RET, MOV_W8_100, bl(H + 4, G), RET)
# fn's `b.hi Ldefault` at 0xc, as a spin wait back-edge to Ldefault (0x48): patches.check accepts it, the lift gates it
SPIN = 'spin main 48 c'


def patch_file(*replacements, first=None, spin=False, hooks=(), ordered=False, cheat=None):
    """A patch file with set a patching h's mov with each replacement (sets a0, a1, ...); first: a set defined before
    them, which moves their indices; spin: SPIN too; hooks: a hook line with these function offsets; ordered: the a
    sets are ordered (recomp/patches.py); cheat: an unordered set c with this replacement at the site, before them."""
    lines = [f'set {first} TEST_{first.upper()} 0'] if first else []
    if cheat:
        lines += ['set c TEST_C 0', f'site c main {H:x} {MOV_W8_100:08x} {cheat:08x}']
    for i, w in enumerate(replacements):
        lines += [f'set a{i} TEST_A{i} 0' + (' ordered' if ordered else ''),
                  f'site a{i} main {H:x} {MOV_W8_100:08x} {w:08x}']
    if spin:
        lines.append(SPIN)
    if hooks:
        lines.append('hook main ' + ' '.join(f'{o:x}' for o in hooks))
    return '\n'.join(lines) + '\n'


class CheckedStarts(unittest.TestCase):
    def test_many_entries_share_one_index_and_only_dispatch_accepts_orig(self):
        base = 0x10000
        offsets = set(range(0, 0x6000, 4))
        starts = Mock()
        starts.tolist.return_value = [base + o for o in offsets]
        table = patches.Table(plugins={'p': {'seeds': {0, 0x6000}}}, entries={'p': offsets})
        index = gen.checked_starts('p', base, starts, {base + 0x6000: base}, table)
        starts.tolist.assert_called_once_with()
        self.assertEqual(index, set(starts.tolist.return_value))

    def test_bad_seeds_and_entries_are_reported_once_in_address_order(self):
        table = patches.Table(plugins={'p': {'seeds': {12, 4}}}, entries={'p': {0, 8, 12}})
        starts = Mock()
        starts.tolist.return_value = [0x1000]
        with self.assertRaises(SystemExit) as error:
            gen.checked_starts('p', 0x1000, starts, {}, table)
        self.assertEqual(str(error.exception), 'p: the seeds 0x1004, 0x1008, 0x100c are no function starts')


class WorkerFailures(unittest.TestCase):
    """gen.py emit_chunks: a worker process that dies does not hang the lift (multiprocessing.Pool waits for its chunk
    forever), and the output is that of an undisturbed lift."""

    def setUp(self):
        self.d = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.d, ignore_errors=True)
        (self.d / 'exefs').mkdir()
        (self.d / 'exefs' / 'main').write_bytes(nso(TEXT, JT_RO, JT_DATA))
        (self.d / 'patches.txt').write_text(patch_file(MOV_W8_200))

    def lift(self, out, env, jobs=2):
        """gen.py's result; a lift that hangs fails the test after a minute."""
        return subprocess.run([sys.executable, str(ROOT / 'recomp' / 'gen.py'), '--exefs', str(self.d / 'exefs'),
                               '--out', str(self.d / out), '--modules', 'main', '--jobs', str(jobs), '--chunk-fns', '1',
                               '--patches', str(self.d / 'patches.txt'), '--no-cache'],
                              capture_output=True, text=True, env={**os.environ, **env}, timeout=60)

    def files(self, out):
        return {p.name: p.read_bytes() for p in (self.d / out / 'main').glob('*') if p.suffix in ('.c', '.txt')}

    def assert_recovers(self, env, *said, jobs=2):
        good = self.lift('good', {}, jobs)
        self.assertEqual(good.returncode, 0, good.stderr)
        self.assertNotIn('emit:', good.stderr)
        r = self.lift('gen', env, jobs)
        self.assertEqual(r.returncode, 0, r.stderr)
        for text in said:
            self.assertIn(text, r.stderr)
        self.assertEqual(self.files('gen'), self.files('good'))
        self.assertEqual(len(self.files('gen')), 5)   # three chunks, the table, folded.txt
        return r

    def test_killed_worker(self):
        code = '0xC0000005' if os.name == 'nt' else '139'
        self.assert_recovers({'TOTK_LIFT_TEST_CRASH': '1:die:1'}, f'exit code {code} while it wrote main_0001.c',
                             'emit: retrying with 1', 'emit: recovered from 1 failure that')

    def test_killed_only_worker(self):
        self.assert_recovers({'TOTK_LIFT_TEST_CRASH': '0:die:3'}, 'emit: recovered from 3 failures that', jobs=1)

    def test_worker_that_keeps_crashing_ends_the_lift(self):
        r = self.lift('gen', {'TOTK_LIFT_TEST_CRASH': '1:die:99'})
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('emit: gave up: worker processes keep crashing', r.stderr)
        self.assertIn('main_0001.c', r.stderr)

    def test_error_that_does_not_repeat(self):
        self.assert_recovers({'TOTK_LIFT_TEST_CRASH': '2:raise:1'}, 'emit: main_0002.c failed; trying it again',
                             'emit: recovered from 1 failure that')

    def test_real_error_ends_the_lift(self):
        r = self.lift('gen', {'TOTK_LIFT_TEST_CRASH': '2:raise:99'})
        self.assertEqual(r.returncode, 1)
        self.assertIn('main_0002.c: failed twice: TypeError: test error', r.stderr)
        self.assertNotIn('emit: recovered', r.stderr)

    def test_out_of_memory_halves_the_workers(self):
        r = self.assert_recovers({'TOTK_LIFT_TEST_OOM_ABOVE': '1'}, 'emit: out of memory with 2 workers, retrying with 1')
        self.assertNotIn('emit: recovered', r.stderr)   # a full memory is no sign of a faulty PC


class LiftCache(unittest.TestCase):
    def setUp(self):
        self.d = Path(tempfile.mkdtemp())
        (self.d / 'exefs').mkdir()
        (self.d / 'exefs' / 'main').write_bytes(nso(TEXT, JT_RO, JT_DATA))

    def tearDown(self):
        shutil.rmtree(self.d, ignore_errors=True)

    def gen(self, patches, out='gen', *extra, env=None):
        p = self.d / 'patches.txt'
        p.write_text(patches)
        env = {**os.environ, 'TOTK_LIFT_CACHE': '', **(env or {})}
        r = subprocess.run([sys.executable, str(ROOT / 'recomp' / 'gen.py'), '--exefs', str(self.d / 'exefs'),
                            '--out', str(self.d / out), '--modules', 'main', '--jobs', '1', '--chunk-fns', '1',
                            '--patches', str(p), *extra], capture_output=True, text=True, env=env)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.stderr = r.stderr
        return json.loads((self.d / out / 'main' / 'manifest.json').read_text())['stats']

    def files(self, out='gen'):
        """{name: bytes} of everything gen.py wrote except the manifest (timings) and the cache."""
        root = self.d / out
        return {p.relative_to(root).as_posix(): p.read_bytes() for p in sorted(root.rglob('*'))
                if p.is_file() and p.name not in ('manifest.json', 'lift_cache.json')}

    def assert_like_fresh(self, patches):
        """The output under gen/ equals a --no-cache lift of the same inputs into an empty directory."""
        stats = self.gen(patches, 'fresh', '--no-cache')
        self.assertEqual(stats['chunks_reused'], 0)
        self.assertEqual(self.files(), self.files('fresh'))
        shutil.rmtree(self.d / 'fresh')

    def chunk(self, n):
        return self.d / 'gen' / 'main' / f'main_{n:04d}.c'

    def test_reuse_and_invalidation(self):
        stats = self.gen(patch_file(MOV_W8_200))
        self.assertEqual((stats['emitted_functions'], stats['chunks_reused']), (3, 0))
        cache = json.loads((self.d / 'gen' / 'main' / 'lift_cache.json').read_text())
        self.assertEqual(cache['marker'], GENERATED_MARKER)
        self.assertEqual(sorted(cache['chunks']), ['main_0000.c', 'main_0001.c', 'main_0002.c'])
        self.assertIn('rt_patch_on[0]', self.chunk(2).read_text())
        folded = (self.d / 'gen' / 'main' / 'folded.txt').read_text()
        self.assertIn('1020 1024', folded)

        # Same inputs: nothing lifted, nothing written, the jump table's bytes still in folded.txt (replayed from the
        # cache, not read again) and the statistics unchanged.
        mtimes = [self.chunk(n).stat().st_mtime_ns for n in range(3)]
        again = self.gen(patch_file(MOV_W8_200))
        self.assertEqual((again['chunks_reused'], again['chunks_written']), (3, 0))
        self.assertEqual({k: v for k, v in again.items() if not k.startswith('chunks_')},
                         {k: v for k, v in stats.items() if not k.startswith('chunks_')})
        self.assertEqual([self.chunk(n).stat().st_mtime_ns for n in range(3)], mtimes)
        self.assertEqual((self.d / 'gen' / 'main' / 'folded.txt').read_text(), folded)
        self.assert_like_fresh(patch_file(MOV_W8_200))

        # Another replacement word: only h's chunk is lifted.
        self.assertEqual(self.gen(patch_file(MOV_W8_300))['chunks_reused'], 2)
        self.assert_like_fresh(patch_file(MOV_W8_300))

        # A set defined before the site's moves its index (rt_patch_on[1]): h's chunk again.
        self.assertEqual(self.gen(patch_file(MOV_W8_300, first='z'))['chunks_reused'], 2)
        self.assertIn('rt_patch_on[1]', self.chunk(2).read_text())
        self.assert_like_fresh(patch_file(MOV_W8_300, first='z'))

        # A second alternative at the site.
        self.assertEqual(self.gen(patch_file(MOV_W8_300, MOV_W8_200))['chunks_reused'], 2)
        self.assert_like_fresh(patch_file(MOV_W8_300, MOV_W8_200))

    def test_changed_file_is_lifted_again(self):
        """A chunk whose bytes changed while its size and mtime stayed (a flipped bit) is lifted and rewritten."""
        self.gen(patch_file(MOV_W8_200))
        p = self.chunk(0)
        st = p.stat()
        data = bytearray(p.read_bytes())
        data[-2] ^= 0x01
        p.write_bytes(bytes(data))
        os.utime(p, ns=(st.st_atime_ns, st.st_mtime_ns))
        stats = self.gen(patch_file(MOV_W8_200))
        self.assertEqual((stats['chunks_reused'], stats['chunks_written']), (2, 1))
        self.assert_like_fresh(patch_file(MOV_W8_200))

    def test_deleted_file_and_cache(self):
        self.gen(patch_file(MOV_W8_200))
        self.chunk(1).unlink()
        self.assertEqual(self.gen(patch_file(MOV_W8_200))['chunks_reused'], 2)
        (self.d / 'gen' / 'main' / 'lift_cache.json').write_text('{not json')
        self.assertEqual(self.gen(patch_file(MOV_W8_200))['chunks_reused'], 0)
        self.assertEqual(self.gen(patch_file(MOV_W8_200), 'gen', '--no-cache')['chunks_reused'], 0)
        self.assertEqual(self.gen(patch_file(MOV_W8_200))['chunks_reused'], 3)
        self.assert_like_fresh(patch_file(MOV_W8_200))

    def test_ordered_sets(self):
        """Two ordered sets on h's mov make it a contested site: their alternatives test rt_patch_pick[0] (1 for a0, 2
        for a1) and patches.h lists the site; the cheat before them keeps its switch and its place. One ordered set
        alone emits what an unordered one does, header included. The pick is in the key: only h's chunk again."""
        h = lambda: self.chunk(2).read_text()  # noqa: E731
        header = lambda: (self.d / 'gen' / 'patches.h').read_text()  # noqa: E731
        self.gen(patch_file(MOV_W8_300))
        plain, plain_header = h(), header()
        self.assertEqual(self.gen(patch_file(MOV_W8_300, ordered=True))['chunks_reused'], 3)
        self.assertEqual((h(), header()), (plain, plain_header))
        self.assertNotIn('RT_PATCH_PICK', plain_header)

        self.gen(patch_file(MOV_W8_300, MOV_W8_200, cheat=MOV_W8_200))
        self.assertNotIn('rt_patch_pick', h())
        stats = self.gen(patch_file(MOV_W8_300, MOV_W8_200, ordered=True, cheat=MOV_W8_200))
        self.assertEqual(stats['chunks_reused'], 2)
        text = h()
        self.assertIn('extern uint8_t rt_patch_pick[];', text)
        self.assertIn('extern uint8_t rt_patch_on[];', text)
        on, pick1, pick2 = (text.index(s) for s in ('if (rt_patch_on[0])', 'if (rt_patch_pick[0] == 1)',
                                                     'if (rt_patch_pick[0] == 2)'))
        self.assertLess(on, pick1)
        self.assertLess(pick1, pick2)
        self.assertNotIn('rt_patch_on[1]', text)
        self.assertIn('#define RT_PATCH_PICK_COUNT 1', header())
        self.assertIn(f'X(0, "main", {H:#x}, 1, 2)', header())
        self.assert_like_fresh(patch_file(MOV_W8_300, MOV_W8_200, ordered=True, cheat=MOV_W8_200))

    def test_spin_wait_is_in_the_key(self):
        self.gen(patch_file(MOV_W8_200))
        self.assertEqual(self.gen(patch_file(MOV_W8_200, spin=True))['chunks_reused'], 2)
        self.assertIn('rt_spin_gate', self.chunk(0).read_text())
        self.assert_like_fresh(patch_file(MOV_W8_200, spin=True))
        self.assertEqual(self.gen(patch_file(MOV_W8_200))['chunks_reused'], 2)
        self.assertNotIn('rt_spin_gate', self.chunk(0).read_text())

    def test_code_words_are_in_the_key(self):
        """A `code` line (recomp/patches.py: new code a plugin wrote) on h's mov copies h with the new word: f_h tests
        the set and tail-calls fw0_h. Only h's chunk is lifted again, for the line and for another word in it."""
        def code(w):
            return f'set p TEST_P 0 ordered\ncode p main {H:x} {MOV_W8_100:08x} {w:08x}\n'
        self.gen(patch_file(MOV_W8_200))
        self.assertEqual(self.gen(patch_file(MOV_W8_200) + code(MOV_W8_300))['chunks_reused'], 2)
        text, h = self.chunk(2).read_text(), layout.FIRST_BASE + H
        self.assertIn(f'if (rt_patch_on[1]) {{ __attribute__((musttail)) return fw1_{h:x}(CPUB(c)); }}', text)
        self.assertIn(f'static void RT_LIFTED fw1_{h:x}(CpuB *cb) {{', text)
        self.assertIn('x8 = (uint32_t)(0x300ull);', text[text.index(f'static void RT_LIFTED fw1_{h:x}(CpuB *cb) {{'):])
        self.assert_like_fresh(patch_file(MOV_W8_200) + code(MOV_W8_300))
        self.assertEqual(self.gen(patch_file(MOV_W8_200) + code(MOV_W8_200))['chunks_reused'], 2)
        self.assert_like_fresh(patch_file(MOV_W8_200) + code(MOV_W8_200))
        self.assertEqual(self.gen(patch_file(MOV_W8_200))['chunks_reused'], 2)
        self.assertNotIn('fw1_', self.chunk(2).read_text())

    def test_trampoline_is_in_the_key(self):
        """A `trampoline` line (recomp/patches.py) has gen.py emit the fixed body of an LR-rebase trampoline
        (recomp/emit.py Emitter.trampoline): read the continuation from the slot, call the callback, resume the
        dispatch there — not the tail call an ordinary lift makes, whose C return unwinds to the caller. The line is
        in the key: without it only the trampoline's chunk lifts again, and words that are no trampoline at the
        line's offset stop the lift."""
        B = layout.FIRST_BASE

        def text(slot):
            """A module whose .text starts as a real one does (a word, then the MOD0 offset at 0x1040 of .rodata)
            and holds the trampoline at 0x8 (adrp x16,<slot>; add x16,x16,#lo; ldar x30,[x16]; b 0x20) with the
            callback (mov w8, #0x200; ret) at 0x20."""
            return struct.pack('<2I', RET, 0x1040) + struct.pack(
                '<8I', patches.adrp(B + 8, B + slot, 16), 0x91000000 | (slot & 0xFFF) << 10 | 16 << 5 | 16,
                patches.TRAMP_LDAR, 0x14000003, RET, RET, MOV_W8_200, RET)

        def patch(slot, tramp=True):
            # The plugin image is the module's memory image: its .text (here at offset 0, as the NSO's is) with the
            # trampoline in it (recomp/discover.py open_module reads image[t0:t1] and hashes it against the plugin line).
            txt = text(slot)
            blob = nso(txt, JT_RO, JT_DATA)
            (self.d / 'exefs' / 'main').write_bytes(blob)
            image = self.d / 'plugin0.img'
            image.write_bytes(txt)
            return (f'set p TEST_P 0\n'
                    f'plugin p main {hashlib.sha256(txt).hexdigest()} '
                    f'{json.dumps(image.as_posix())}\n'
                    f'seed main 8 20\n' + (f'trampoline main 8 {slot:x} 20\n' if tramp else ''))

        self.gen(patch(0x2100))
        t = self.chunk(0).read_text()
        self.assertIn(f'void RT_LIFTED f_{B + 8:x}(CpuB *cb) {{', t)
        self.assertIn(f'c->x[16] = {B + 0x2100:#x}ull;', t)
        self.assertIn('uint64_t cont = lda64(c->x[16]);', t)
        self.assertIn(f'    f_{B + 0x20:x}(CPUB(c));', t)
        self.assertNotIn(f'musttail)) return f_{B + 0x20:x}', t)
        self.assertIn('c->pc = cont;', t)
        self.assertIn('musttail)) return rt_dispatch(CPUB(c));', t)
        self.assertEqual(self.gen(patch(0x2100))['chunks_reused'], 2)
        self.assert_like_fresh(patch(0x2100))

        # Without the line the trampoline lifts as any function, a tail call of the callback; only its chunk lifts
        # again, for the line.
        self.assertEqual(self.gen(patch(0x2100, tramp=False))['chunks_reused'], 1)
        t = self.chunk(0).read_text()
        self.assertIn(f'musttail)) return f_{B + 0x20:x}(CPUB(c));', t)
        self.assertNotIn('uint64_t cont', t)
        self.assert_like_fresh(patch(0x2100, tramp=False))

        # Words that are no trampoline at the line's offset stop the lift.
        p = self.d / 'patches.txt'
        p.write_text(patch(0x2100) + 'trampoline main 0 2100 20\n')
        r = subprocess.run([sys.executable, str(ROOT / 'recomp' / 'gen.py'), '--exefs', str(self.d / 'exefs'),
                            '--out', str(self.d / 'gen'), '--modules', 'main', '--jobs', '1', '--patches', str(p)],
                           capture_output=True, text=True)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('no trampoline', r.stderr)

    def test_host_hook_on_the_patch_page(self):
        """`@call` on the patch page (recomp/patches.py) reaches a host function of the runtime, which takes the plain
        Cpu pointer in the host's calling convention, while one into a module reaches a lifted function. The linker
        cannot tell the two apart, so the hook is compiled, linked with the lifted code and run, in every form of
        RT_LIFTED_ABI: it must see the registers of the call and its changes must come back."""
        self.gen(patch_file(MOV_W8_200))
        header = (self.d / 'gen' / 'patches.h').read_text()
        page = int(re.search(r'#define RT_PATCH_PAGE (0x[0-9a-f]+)ull', header).group(1), 16)
        g, h, host = layout.FIRST_BASE + G, layout.FIRST_BASE + H, page + 0xb50
        site = f'site a0 main {H:x} {MOV_W8_100:08x} @call:main+{host - layout.FIRST_BASE:x} {MOV_W8_100:08x}\n'
        self.gen('set a0 TEST_A0 0\n' + site)
        text = self.chunk(2).read_text()
        self.assertIn(f'\nvoid f_{host:x}(Cpu *c);\n', text)
        self.assertIn(f' f_{host:x}(c);', text)
        self.assertIn(f' f_{g:x}(CPUB(c));', text)
        self.assert_like_fresh('set a0 TEST_A0 0\n' + site)
        self.gen('set a0 TEST_A0 0\n' + site.replace(f'{host - layout.FIRST_BASE:x}', f'{G:x}'))
        self.assertIn(f' f_{g:x}(CPUB(c));', self.chunk(2).read_text())
        self.assertNotIn('(Cpu *c);', self.chunk(2).read_text())

        (self.d / 'hook.c').write_text(
            '#include "cpu.h"\n#include <stdio.h>\n'
            'uint8_t rt_patch_on[1] = {1};\nstatic Cpu cpu, *seen;\nvolatile int g_fnprof;\n'
            'void fnprof_hit(uint64_t a, uint64_t lr, uint64_t x0) { (void)a; (void)lr; (void)x0; }\n'
            f'void f_{host:x}(Cpu *c) {{ seen = c; c->x[20] = c->x[19] + 1; }}\n'
            f'void RT_LIFTED f_{g:x}(CpuB *cb) {{ rt_cpu(cb)->x[21] = 5; }}\n'
            f'void RT_LIFTED f_{h:x}(CpuB *cb);\n'
            f'int main(void) {{ cpu.x[19] = 41; f_{h:x}(CPUB(&cpu));\n'
            '    return !(seen == &cpu && cpu.x[20] == 42 && cpu.x[21] == 5 && cpu.x[8] == 0x100); }\n')
        self.gen('set a0 TEST_A0 0\n' + site)
        if not shutil.which(compiler()):
            self.skipTest('no clang')
        env = {**os.environ, 'PATH': str(MSYS_BIN) + os.pathsep + os.environ.get('PATH', '')}
        for form in (0, 1, 2):
            exe = self.d / f'hook{form}.exe'
            r = subprocess.run([compiler(), '-O1', '-Wno-return-type', '-march=x86-64-v3', f'-DRT_LIFTED_ABI={form}',
                                '-mno-red-zone', '-I', str(ROOT / 'runtime'), '-I', str(self.d / 'gen'),
                                str(self.chunk(2)), str(self.d / 'hook.c'), '-fuse-ld=lld', '-o', str(exe)],
                               capture_output=True, text=True, env=env)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(subprocess.run([str(exe)]).returncode, 0, f'RT_LIFTED_ABI={form}')

    def test_hooks_are_in_the_key(self):
        """No hook line: FN_ENTER in every function. The first hook line takes it out of every other function, so
        every chunk is lifted; one more hooked function lifts only its chunk; --fn-enter-all puts it back everywhere;
        `hook none` leaves FN_ENTER_OFF in every function, and no hook line may stand beside it; a hook on an address that
        is no function start stops the lift."""
        fn_enter = lambda: ['FN_ENTER(' in self.chunk(n).read_text() for n in range(3)]  # noqa: E731
        self.gen(patch_file(MOV_W8_200))
        self.assertEqual(fn_enter(), [True, True, True])
        self.assertEqual(self.gen(patch_file(MOV_W8_200, hooks=[G]))['chunks_reused'], 0)
        self.assertEqual(fn_enter(), [False, True, False])
        self.assert_like_fresh(patch_file(MOV_W8_200, hooks=[G]))
        self.assertEqual(self.gen(patch_file(MOV_W8_200, hooks=[G, H]))['chunks_reused'], 2)
        self.assertEqual(fn_enter(), [False, True, True])
        self.assert_like_fresh(patch_file(MOV_W8_200, hooks=[G, H]))
        self.assertEqual(self.gen(patch_file(MOV_W8_200, hooks=[G]), 'gen', '--fn-enter-all')['chunks_reused'], 0)
        self.assertEqual(fn_enter(), [True, True, True])
        none = patch_file(MOV_W8_200) + 'hook none\n'
        self.assertEqual(self.gen(none)['chunks_reused'], 0)
        self.assertEqual(fn_enter(), [False, False, False])
        self.assertTrue(all('    FN_ENTER_OFF;\n' in self.chunk(n).read_text() for n in range(3)))
        self.assert_like_fresh(none)
        self.assertEqual(self.gen(patch_file(MOV_W8_200, hooks=[G]))['chunks_reused'], 0)
        self.assertTrue(all('FN_ENTER_OFF' not in self.chunk(n).read_text() for n in range(3)))
        with self.assertRaisesRegex(patches.PatchError, 'hook none'):
            patches.load(None, [('main', 0x10000, 0x6000)], ('test', 'hook none\nhook main 0\n'))
        p = self.d / 'patches.txt'
        p.write_text(patch_file(MOV_W8_200, hooks=[G + 4]))
        r = subprocess.run([sys.executable, str(ROOT / 'recomp' / 'gen.py'), '--exefs', str(self.d / 'exefs'),
                            '--out', str(self.d / 'gen'), '--modules', 'main', '--jobs', '1', '--patches', str(p)],
                           capture_output=True, text=True)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('is no function start', r.stderr)

    def test_changed_cache_entry_is_not_taken(self):
        """A changed result in lift_cache.json (a folded range, here) fails the entry's digest: the chunk is lifted
        and folded.txt keeps the jump table's real bytes."""
        self.gen(patch_file(MOV_W8_200))
        p = self.d / 'gen' / 'main' / 'lift_cache.json'
        data = json.loads(p.read_text())
        self.assertEqual(data['chunks']['main_0000.c']['folded'], [[0x1020, 0x1024]])
        data['chunks']['main_0000.c']['folded'] = [[0x1060, 0x1064]]
        p.write_text(json.dumps(data))
        self.assertEqual(self.gen(patch_file(MOV_W8_200))['chunks_reused'], 2)
        self.assertIn('1020 1024', (self.d / 'gen' / 'main' / 'folded.txt').read_text())
        self.assert_like_fresh(patch_file(MOV_W8_200))

    def test_unwritable_cache_only_warns(self):
        """A cache that cannot be replaced leaves the lift successful, its manifest written; the old cache's entry for
        the chunk the run rewrote no longer matches it."""
        self.gen(patch_file(MOV_W8_200))
        p = self.d / 'gen' / 'main' / 'lift_cache.json'
        os.chmod(p, stat.S_IREAD)
        try:
            self.assertEqual(self.gen(patch_file(MOV_W8_300))['chunks_reused'], 2)
            self.assertIn('lift_cache.json not written', self.stderr)
        finally:
            os.chmod(p, stat.S_IREAD | stat.S_IWRITE)
        self.assertEqual(self.gen(patch_file(MOV_W8_300))['chunks_reused'], 2)
        self.assert_like_fresh(patch_file(MOV_W8_300))

    def test_environment_switch(self):
        self.gen(patch_file(MOV_W8_200))
        self.assertEqual(self.gen(patch_file(MOV_W8_200), env={'TOTK_LIFT_CACHE': '0'})['chunks_reused'], 0)
        self.assertIn('lifting every chunk (TOTK_LIFT_CACHE=0)', self.stderr)
        self.assertEqual(self.gen(patch_file(MOV_W8_200))['chunks_reused'], 3)

    def test_emitter_options_are_in_the_key(self):
        self.gen(patch_file(MOV_W8_200))
        self.assertEqual(self.gen(patch_file(MOV_W8_200), 'gen', '--reg-locals', '0')['chunks_reused'], 0)

    def test_plt_direct(self):
        """gen.py --plt-direct (the default) is in the generator key (this module has no PLT stub, so the text stays
        the same as a --no-plt-direct lift and equals a fresh lift with the option); a bound stub inside a chunk's range is in its key, one outside is not;
        plt_bindings takes the module's own definition, else the first module in load order that defines the symbol,
        and binds only to a function start."""
        self.gen(patch_file(MOV_W8_200), 'gen', '--no-plt-direct')
        before = self.files()
        self.assertEqual(self.gen(patch_file(MOV_W8_200), 'gen')['chunks_reused'], 0)
        manifest = json.loads((self.d / 'gen' / 'main' / 'manifest.json').read_text())
        self.assertEqual((manifest['plt_stubs'], manifest['plt_bound'], manifest['plt_direct']), (0, 0, 0))
        self.assertEqual(self.files(), before)
        self.assertEqual(self.gen(patch_file(MOV_W8_200), 'fresh', '--no-cache')['chunks_reused'], 0)
        self.assertEqual(self.files(), self.files('fresh'))

        def key(plt):
            return ChunkKeys('m', {'plt': plt}).key(0, [(0x1000, 0x1010), (0x1010, 0x1020)])
        self.assertEqual(key({0x2000: 0x5000}), key({}))
        self.assertNotEqual(key({0x1010: 0x5000}), key({}))
        self.assertNotEqual(key({0x1010: 0x6000}), key({0x1010: 0x5000}))

        slots = {0x900: ('own', 0x1100), 0x908: ('ext', None), 0x910: ('nowhere', None), 0x918: ('data', None)}
        defs = {'main': {'ext': 0x7000}, 'sdk': {'ext': 0x8000, 'data': 0x8800}}
        stubs = [(0x10, 0x900), (0x20, 0x908), (0x30, 0x910), (0x40, 0x918), (0x50, 0x920)]
        got = gen.plt_bindings(stubs, slots, defs, ['main', 'sdk'], {0x1100, 0x7000, 0x8000})
        self.assertEqual(got, {0x10: 0x1100, 0x20: 0x7000})
        self.assertEqual(gen.plt_bindings(stubs, slots, defs, ['sdk', 'main'], {0x1100, 0x7000, 0x8000})[0x20], 0x8000)

    def test_every_emitter_input_is_in_the_key(self):
        """The Emitter takes nothing but the module, its starts, the options and what has a part in the key; a change of any
        input at an address of the chunk, or of one without addresses, changes the key."""
        table = patches.Table()
        inputs = {**table.inputs_for('m', 0x1000), 'plt': {}}
        options = {'reg_locals', 'callee_saved', 'v_locals', 'v_trust', 'fn_enter_all', 'plt_direct'}
        self.assertEqual({*inputs, *options, 'self', 'mod', 'starts'}, {*inspect.signature(emit.Emitter.__init__).parameters})
        self.assertEqual(options, {*gen.emitter_options(Mock())})

        def key(**changed):
            return ChunkKeys('m', {**inputs, **changed}).key(0, [(0x1000, 0x1010)])
        inside = {'patched': {0x1004: [(0, [1])]}, 'picks': {0x1004: (0, {1: 1})}, 'codes': {0x1004: [(0, 1)]},
                  'spins': {0x1004: 0x1000}, 'hooks': {0x1000}, 'origs': {0x1000}, 'tramps': {0x1000: (1, 2)},
                  'replaced': {0x1000: 0}, 'plt': {0x1000: 0x5000}}
        keys = [key(), key(hooks_off=True), key(hooks=set()), *(key(**{name: value}) for name, value in inside.items())]
        self.assertEqual(len(set(keys)), len(keys))
        for name, value in inside.items():
            empty = type(value)()
            moved = {a + 0x100 for a in value} if isinstance(value, set) else {a + 0x100: v for a, v in value.items()}
            self.assertEqual(key(**{name: moved}), key(**{name: empty}), name)

    def test_generator_sources_are_in_the_key(self):
        """A copy of the generator lifts everything again after a comment in its lifter.py changes, and nothing
        after a patch table beside it (recomp/patches-*.txt) changes."""
        copy = self.d / 'repo'
        shutil.copytree(ROOT / 'recomp', copy / 'recomp', ignore=shutil.ignore_patterns('__pycache__'))
        (copy / 'tools').mkdir()
        for name in ('check_content.py', 'hostmem.py'):
            shutil.copy2(ROOT / 'tools' / name, copy / 'tools' / name)

        def run():
            r = subprocess.run([sys.executable, str(copy / 'recomp' / 'gen.py'), '--exefs', str(self.d / 'exefs'),
                                '--out', str(self.d / 'gen'), '--modules', 'main', '--jobs', '1', '--chunk-fns', '1'],
                               capture_output=True, text=True, env={**os.environ, 'TOTK_LIFT_CACHE': ''})
            self.assertEqual(r.returncode, 0, r.stderr)
            return json.loads((self.d / 'gen' / 'main' / 'manifest.json').read_text())['stats']['chunks_reused']

        self.assertEqual(run(), 0)
        self.assertEqual(run(), 3)
        table = next((copy / 'recomp').glob('patches-*.txt'))
        table.write_text(table.read_text() + '# another line\n')
        self.assertEqual(run(), 3)
        lifter = copy / 'recomp' / 'lifter.py'
        lifter.write_text(lifter.read_text() + '# another comment\n')
        self.assertEqual(run(), 0)


class Picks(unittest.TestCase):
    """recomp/patches.py: which sites are contested and how the patch file declares ordered sets."""

    def table(self, text):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / 'patches.txt'
            p.write_text(text)
            return patches.load(p, [('main', 0x8000000, 0x100000), ('sdk', 0x9000000, 0x100000)])

    def test_contested_sites(self):
        t = self.table('set b E_B 1\nset m1 E_M1 0 ordered\nset m2 E_M2 0 ordered\nset m3 E_M3 0 ordered\n'
                       'site b main 20 d503201f d503201f\nsite m2 main 20 d503201f d503201f\n'
                       'site m1 main 20 d503201f d503201f\nsite m3 main 10 d503201f d503201f\n'
                       'site m3 sdk 30 d503201f d503201f\nsite m1 sdk 30 d503201f d503201f\n')
        self.assertEqual(t.ordered, {1, 2, 3})
        # by module name and offset; the sets in file order of their site lines; main+0x10 has one ordered set
        self.assertEqual(t.picks(), [('main', 0x20, [2, 1]), ('sdk', 0x30, [3, 1])])
        self.assertEqual(t.picks_for('sdk', 0x9000000), {0x9000030: (1, {3: 1, 1: 2})})
        self.assertIn('X(0, "main", 0x20, 2, 1) X(1, "sdk", 0x30, 3, 1)', patches.header_text(t, 'm'))

    def test_bad_keyword(self):
        with self.assertRaises(patches.PatchError):
            self.table('set m E_M 0 sorted\n')


if __name__ == '__main__':
    unittest.main()
