"""tools/build_game.py and its parts, with a game of four small functions: the commands through the real Ninja and a shell, whole
builds by the real compiler, what is compiled again after a change, and the names for the crash report.

    python tests/build_command_test.py          CC: the clang to use, NINJA: the Ninja; without them those on PATH
"""
import contextlib
import io
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import build_file  # noqa: E402
import build_game  # noqa: E402
import build_kit  # noqa: E402
import build_objects  # noqa: E402
import build_parts  # noqa: E402
from build_kit import Kit  # noqa: E402

WINDOWS = os.name == 'nt'
EXE = '.exe' if WINDOWS else ''
NINJA, SHELL = os.environ.get('NINJA') or shutil.which('ninja'), shutil.which('sh')
CC = os.environ.get('CC') or shutil.which('clang')
AWKWARD = "O'Reilly $BUILD_TEST (a), b"


class Folder(unittest.TestCase):
    def setUp(self):
        parent = Path(tempfile.gettempdir()) / 'totk-tests'     # as in platform_test.py
        parent.mkdir(exist_ok=True)
        made = tempfile.TemporaryDirectory(prefix='build test ', dir=parent, ignore_cleanup_errors=True)
        self.addCleanup(made.cleanup)
        self.dir = Path(made.name).resolve()

    def write(self, files):
        for name, text in files.items():
            p = self.dir / name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(text, encoding='utf-8', newline='\n')


@unittest.skipUnless(NINJA, 'no Ninja')
class WordsTest(Folder):
    """What Kit.quote writes arrives as the same word, whichever way Ninja starts programs."""
    WORDS = ('plain/path', 'a b/c', 'a/$BUILD_TEST/b', 'a b/$BUILD_TEST/c', "O'Reilly/a", 'a=b,c')

    def arrive(self, kit, words):
        self.write({'say.py': 'import json, sys\njson.dump(sys.argv[2:], open(sys.argv[1], "w"))\n'})
        command = ' '.join(kit.quote(w) for w in (Path(sys.executable).as_posix(), 'say.py', 'said.json', *words))
        if WINDOWS and not kit.windows:     # there Ninja has no shell; the same bytes through a file
            text = f'rule say\n  command = {subprocess.list2cmdline([SHELL])} say.sh\n  rspfile = say.sh\n  rspfile_content = {command}\n'
        else:
            text = f'rule say\n  command = {command}\n'
        self.write({'build.ninja': text + 'build said.json: say\n'})
        ran = subprocess.run([NINJA], cwd=self.dir, env=dict(os.environ, BUILD_TEST='replaced', MSYS2_ARG_CONV_EXCL='*'), capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        self.assertEqual(json.loads((self.dir / 'said.json').read_text()), list(words))

    @unittest.skipUnless(SHELL, 'no sh')
    def test_through_a_shell(self):
        self.arrive(Kit(windows=False), [*self.WORDS, 'a/(b)', 'a"b', '$(echo no)', '`echo no`', '*'])

    @unittest.skipUnless(WINDOWS, 'Windows')
    def test_through_windows(self):
        self.arrive(Kit(windows=True), self.WORDS)


class KitTest(Folder):
    def flags(self, windows, **options):
        kit = Kit(self.dir / 'out', windows=windows, **options)
        return kit, ' '.join(kit.gen), ' '.join(kit.rt), ' '.join(kit.link)

    def test_no_red_zone_with_the_convention_that_uses_the_stack_below(self):
        """runtime/cpu.h RT_LIFTED_ABI 2. Windows writes there."""
        for windows in (True, False):
            for abi in (0, 1, 2):
                for flags in self.flags(windows, lifted_abi=abi)[1:3]:
                    self.assertIn(f'-DRT_LIFTED_ABI={abi}', flags.split())
                    self.assertEqual('-mno-red-zone' in flags, windows and abi == 2)

    def test_options(self):
        kit, gen, rt, link = self.flags(True)
        self.assertEqual(gen.split()[0], '-O1')
        for flag in ('-fno-strict-aliasing', '-march=x86-64-v3', '-DRT_LIFTED_ABI=2'):
            self.assertIn(flag, gen.split())
            self.assertIn(flag, rt.split())
        self.assertEqual(('-DRT_FPNATIVE' in gen, 'RT_ONLINE' in rt, '-DRT_CPU_LEVEL=3' in rt), (True, False, True))
        kit, gen, rt, link = self.flags(True, cpu='v2', online=True, gen_o2=True, fpnative=False)
        self.assertEqual(gen.split()[0], '-O2')
        self.assertEqual(('RT_FP' in gen, '-DRT_ONLINE=1' in rt, '-DRT_CPU_LEVEL=2' in rt, '-march=x86-64-v2' in gen), (False, True, True, True))
        self.assertIn('--stack,16777216', link)     # the threads of the game run on fibers of the main one's size
        self.assertIn('-no-pie', self.flags(False)[3])

    def test_profile(self):
        with self.assertRaises(SystemExit):
            Kit(self.dir, pgo=str(self.dir / 'none'))
        self.write({'p.profdata': ''})
        for windows in (True, False):
            kit, gen, rt, link = self.flags(windows, pgo=str(self.dir / 'p.profdata'))
            self.assertEqual(kit.profile, self.dir / 'p.profdata')
            self.assertTrue(gen.startswith('-O2') and '-fprofile-use=' in gen and '-fprofile-use=' in rt)
            self.assertEqual('section-prefix' in gen, not windows)
        with self.assertRaises(SystemExit):
            Kit(self.dir, windows=True, pgo='gen')
        kit, gen, rt, link = self.flags(True, pgo='gen', toolchain=self.dir)
        self.assertTrue('-fprofile-generate=' in gen and 'TOTK_PGO_GEN' in rt and '-fprofile-generate' in link)
        self.assertIsNone(kit.profile)

    def test_places(self):
        kit = Kit()
        self.assertEqual(kit.place(ROOT / 'runtime' / 'a.c'), Path('runtime/a.c'))
        self.assertEqual(kit.place(self.dir), self.dir)
        self.assertEqual(kit.path(ROOT / 'a b' / 'c$d'), 'a$ b/c$$d')
        if WINDOWS:
            self.assertEqual(kit.path('C:/a b'), 'C$:/a$ b')
        self.write({'llvm/lib/clang/20/x': '', 'llvm/bin/x': ''})
        kit = Kit(toolchain=self.dir / 'llvm', portable=True)
        if not WINDOWS or self.dir.drive == ROOT.drive:
            self.assertEqual((ROOT / kit.place(self.dir)).resolve(), self.dir)
            self.assertFalse(kit.place(self.dir).is_absolute())
        self.assertEqual('-resource-dir' in kit.gen and '-resource-dir' in kit.rt, WINDOWS)
        if WINDOWS:
            (self.dir / 'llvm/lib/clang/21').mkdir()
            with self.assertRaises(SystemExit):
                Kit(toolchain=self.dir / 'llvm', portable=True)

    def test_missing_programs_stop_the_build(self):
        with self.assertRaises(SystemExit) as stop:
            Kit(toolchain=self.dir / 'none').check()
        self.assertIn('clang', str(stop.exception))


class SourcesTest(Folder):
    def test_by_system(self):
        self.write({f'r/{n}': '' for n in ('a.c', 'a.h', 'b.cpp', 'w_win.c', 'w_sdl.c', 'l_linux.c', 'totk.rc', 'platform/p_win.c', 'platform/p_linux.c', 'ui/m.cpp',
                                           'ui/no.c', 'shaders/no.c', 'third_party/imgui/i.cpp', 'third_party/imgui/backends/x_win.cpp', 'third_party/FidelityFX/sdk/src/shared/s.cpp',
                                           'third_party/FidelityFX/sdk/src/backends/vk/v.cpp', 'third_party/FidelityFX/sdk/src/components/fsr/f.cpp', 'left_out.c')})
        def names(windows):
            return {p.name for p in build_file.sources(self.dir / 'r', windows, ['left_out.c'])}
        both = {'a.c', 'b.cpp', 'm.cpp', 'i.cpp', 's.cpp', 'v.cpp', 'f.cpp'}
        self.assertEqual(names(True), both | {'w_win.c', 'totk.rc', 'p_win.c', 'x_win.cpp'})
        self.assertEqual(names(False), both | {'w_sdl.c', 'l_linux.c', 'p_linux.c'})

    def test_what_an_install_compiles_itself(self):
        self.write({'r/a.c': '#include "patches.h"\n', 'r/b.cpp': '  # include "romfs_config.h" // x\n', 'r/c.c': '// #include "patches.h"\n#include "patches_io.h"\n'})
        self.assertEqual(build_file.install_side(self.dir / 'r'), {'a.c', 'b.cpp'})
        real = build_file.install_side(ROOT / 'runtime')
        self.assertTrue(real and real < {p.name for p in build_file.sources(ROOT / 'runtime', WINDOWS)})
        self.assertEqual(build_game.INSTALL_SIDE, real)

    def test_generated(self):
        self.write({'g/m/manifest.json': json.dumps({'chunks': ['m_0.c', 'm_1.c'], 'chunk_info': [{'file': 'm_0.c', 'entries': 999}, {'file': 'm_1.c', 'entries': 1000}]}),
                    'g/m/m_0.c': '', 'g/m/m_table.c': ''})
        with self.assertRaises(SystemExit) as stop:
            build_file.generated(self.dir / 'g', 'm')
        self.assertIn('m_1.c', str(stop.exception))
        self.write({'g/m/m_1.c': ''})
        files, slow = build_file.generated(self.dir / 'g', 'm')
        self.assertEqual(([f.name for f in files], slow), (['m_0.c', 'm_1.c', 'm_table.c'], {'m_1.c'}))


class CrashNamesTest(Folder):
    WINDOWS_MAP = '''\
Address  Size     Align Out     In      Symbol
00001000 00100000  4096 .text
00001000 00000200    16         build/obj/main/main_0000.o:(.text)
00001000 00000000     0                 f_7000001000
00001100 00000000     0                 vslow_s
00002000 00000300    16         build/obj/runtime/main.o:(.text)
00002000 00000000     0                 main
00002000 00000000     0                 main_too
00002100 00000000     0                 ..@100.branch_instr
00002180 00000000     0                 crash_handler
00002300 00000000     0                 behind_its_part
00003000 00000100    16         build/obj/runtime/hostfn.o:(.text)
00003000 00000000     0                 hostfn_name
00003080 00000000     0                 f_7000002000
00101000 00001000  4096 .rdata
00101000 00000010    16         build/obj/runtime/main.o:(.rdata)
00101000 00000000     0                 not_code
'''
    LINUX_MAP = '''\
             VMA              LMA     Size Align Out     In      Symbol
          4002e0           4002e0       1c     1 .interp
          401000           401000    10000    16 .text
          401000           401000      200    16         build/obj/sdk/sdk_0000.o:(.text)
          401000           401000       80     1                 f_7005000000
          402000           402000      120    16         build/obj/runtime/main.o:(.text)
          402000           402000       50     1                 main
          402080           402080       40     1                 crash_handler
          403000           403000       60    16         build/obj/runtime/hostfn.o:(.text)
          403000           403000       30     1                 hostfn_name
'''

    def names(self, text):
        self.write({'totk.map': text})
        count = build_parts.write_crash_names(self.dir / 'totk.map', self.dir / 'totk.sym')
        lines = (self.dir / 'totk.sym').read_text(encoding='utf-8').splitlines()
        self.assertEqual(count, len(lines) - 1)
        self.assertEqual({p.name for p in self.dir.iterdir()}, {'totk.map', 'totk.sym'})
        return lines

    def test_windows(self):
        """A function that takes the place of a game function (f_7000002000) does not hide the others of its file."""
        self.assertEqual(self.names(self.WINDOWS_MAP), ['# totk.sym 1 2000 3000', '2000 2180 main', '2180 2300 crash_handler', '3000 3080 hostfn_name', '3080 3100 f_7000002000'])

    def test_linux(self):
        self.assertEqual(self.names(self.LINUX_MAP), ['# totk.sym 1 2000 3000', '2000 2050 main', '2080 20c0 crash_handler', '3000 3030 hostfn_name'])

    def test_long_name(self):
        line = self.names(self.WINDOWS_MAP.replace('crash_handler', 'x' * 500))[2]
        self.assertEqual(line.split()[2], 'x' * (build_parts.NAME_MOST - 3) + '...')


GAME = {
    'gen/layout.json': json.dumps([{'name': 'main', 'base': '0x7000000000', 'size': '0x2000'}, {'name': 'sdk', 'base': '0x7001000000', 'size': '0x1000'}]),
    'gen/main/manifest.json': json.dumps({'chunks': ['main_0000.c', 'main_0001.c']}),
    'gen/main/main_0000.c': '#include "cpu.h"\n#include "main.h"\nint f_7000001000(void) { return ONE; }\n',
    'gen/main/main_0001.c': '#include "main.h"\nint f_7000002000(void) { return 2; }\n',
    'gen/main/main_table.c': 'int main_table = 3;\n',
    'gen/main/main.h': '#pragma once\n',
    'gen/sdk/manifest.json': json.dumps({'chunks': ['sdk_0000.c', 'sdk_table.c']}),
    'gen/sdk/sdk_0000.c': '#include "cpu.h"\nint f_7001000000(void) { return 4; }\n',
    'gen/sdk/sdk_table.c': 'int sdk_table = 5;\n',
    'runtime/cpu.h': '#pragma once\n#define ONE 1\n',
    'runtime/patches.h': '#define OF_ONE_VERSION 6\n',
    'runtime/main.c': '#include <stdio.h>\nint f_7000001000(void), f_7000002000(void), f_7001000000(void), side(void), glue(void), hostfn_name(void);\nextern int main_table, sdk_table;\n'
                      'int main(void) { printf("%d %d %d %d %d %d %d %d\\n", f_7000001000(), f_7000002000(), main_table, f_7001000000(), sdk_table, side(), glue(), hostfn_name()); return 0; }\n',
    'runtime/hostfn.c': 'int hostfn_name(void) { return 8; }\n',
    'runtime/side.c': '#include "patches.h"\nint side(void) { return OF_ONE_VERSION; }\n',
    'runtime/shaders/note.txt': '',
    'runtime/replace_check.c': '#error not in this build\n',
    'expected.json': json.dumps({'exefs_sha256': {'main': '00' * 32, 'sdk': '11' * 32}}),
}


def recorded_time(table, name):
    return next(int(line.split(' ')[2]) for line in table.read_text().splitlines() if line.endswith(f' {name}'))


@unittest.skipUnless(NINJA and CC, 'no clang and Ninja')
class WholeBuildTest(Folder):
    def setUp(self):
        super().setUp()
        self.dir /= AWKWARD if not WINDOWS else "O'Reilly $BUILD_TEST (a) b"
        self.write(GAME)
        for d in ('include', 'lib', 'bin'):
            (self.dir / 'deps' / d).mkdir(parents=True)

    def build(self, *options, out='game', home=None, fails=False, change=lambda build: None):
        """Returns what it printed. The parts that need the real runtime/ are stood in for: the libraries, modules.c's contents
        and the menu's texts."""
        argv = ['build_game.py', '--version', 'v143', '--gen', self.dir / 'gen', '--runtime', self.dir / 'runtime', '--out', self.dir / out, '--expected', self.dir / 'expected.json',
                '--no-romfs', '--exefs', self.dir, '--romfs', self.dir, '--profile', self.dir, '--ninja', NINJA, '--deps', self.dir / 'deps', '--jobs', '4',
                '--toolchain', Path(CC).resolve().parents[1], *options]
        said = io.StringIO()
        real_run = build_game.hostmem.run_measured

        def run(command, cwd, env):     # Ninja's own words go to a file, so that they are seen here
            with open(self.dir / 'ninja.log', 'a+') as log:
                keep = os.dup(1), os.dup(2)
                os.dup2(log.fileno(), 1), os.dup2(log.fileno(), 2)
                try:
                    return real_run(command, cwd, env)
                finally:
                    for to, fd in enumerate(keep, 1):
                        os.dup2(fd, to), os.close(fd)
        (self.dir / 'ninja.log').write_text('')
        with (contextlib.redirect_stdout(said), contextlib.redirect_stderr(said), patch.object(sys, 'argv', list(map(str, argv))),
              patch.object(build_game.hostmem, 'run_measured', run), patch.object(build_parts, 'modules_c', return_value='int glue(void) { return 7; }\n'),
              patch.object(build_kit, 'SYSTEM_LIBS', []), patch('ui_text_ids.id_names', return_value=[])):
            code = None
            try:
                b = build_game.Build(build_game.options())
                b.home = self.dir / (home or 'nowhere')
                b.kit.libs = []
                change(b)
                b.run()
            except SystemExit as stop:
                code = stop.code
                if isinstance(code, str):
                    print(code)
        self.log = (self.dir / 'ninja.log').read_text(errors='replace')
        self.compiled = sorted(re.split(r'[/\\]', w)[-1].strip('"\'') for w in re.findall(r'\] CC (.*)', self.log))
        self.assertEqual(bool(code), fails, said.getvalue() + self.log)
        return said.getvalue()

    def runs(self, out='game', says='1 2 3 4 5 6 7 8'):
        self.assertEqual(subprocess.run([self.dir / out / f'totk{EXE}'], capture_output=True, text=True).stdout.strip(), says)

    def test_a_build_and_what_a_change_compiles(self):
        said = self.build()
        self.runs()
        self.assertEqual(len(self.compiled), 9)     # 5 generated, 3 of runtime/ and modules.c
        self.assertRegex(said, r', 4 jobs\n')
        self.assertIn('\ncompile: ', said)
        self.assertRegex(self.log, r'\[\d+/\d+\] ')
        self.assertIn('objects verified: 9, recompiled after a hash mismatch: 0', said)
        sym = (self.dir / 'game/totk.sym').read_text()
        self.assertRegex(sym, r'^# totk\.sym 1 [1-9a-f][0-9a-f]* [1-9a-f][0-9a-f]*\n')
        self.assertRegex(sym, r' main\n')
        self.assertNotIn('f_7', sym)
        self.build()
        self.assertNotRegex(self.log, r'\] (CC|LINK)')
        self.write({'runtime/cpu.h': '#pragma once\n#define ONE 11\n'})
        self.build()
        self.assertEqual(self.compiled, ['main_0000.c', 'sdk_0000.c'])
        self.runs(says='11 2 3 4 5 6 7 8')

    def test_a_spoiled_object_is_made_again(self):
        self.build()
        o = self.dir / 'game/obj/main/main_0001.o'
        data, st = bytearray(o.read_bytes()), o.stat()
        data[-1] ^= 4
        o.write_bytes(data)
        os.utime(o, ns=(st.st_atime_ns, st.st_mtime_ns))
        said = self.build()
        self.assertIn('main_0001.o does not match its hash', said)
        self.assertIn('recompiled after a hash mismatch: 1 ', said)
        self.assertEqual(self.compiled, ['main_0001.c'])
        self.runs()
        self.assertIn('hash mismatch: 0 ', self.build())
        o.write_bytes(data)
        os.utime(o, ns=(o.stat().st_atime_ns, recorded_time(self.dir / 'game/obj/objects.sha256', 'main/main_0001.o')))
        self.build('--compile-only')
        self.assertNotEqual(o.read_bytes(), data)

    def test_objects_of_the_main_build(self):
        self.build(out='home', home='home')
        said = self.build(out='mine', home='home')
        self.assertIn('reused 5 of 5 generated objects', said)
        self.assertEqual(self.compiled, ['hostfn.c', 'main.c', 'modules.c', 'side.c'])
        self.runs('mine')
        self.assertTrue(os.path.samefile(self.dir / 'home/obj/main/main_0000.o', self.dir / 'mine/obj/main/main_0000.o'))
        # another lift: one file differs, and in it the build compiles its own, not into the main build's object
        shutil.copytree(self.dir / 'gen', self.dir / 'gen2')
        self.write({'gen2/main/main_0001.c': 'int f_7000002000(void) { return 22; }\n'})
        said = self.build('--gen', self.dir / 'gen2', '--verbose', out='mine', home='home')
        self.assertIn('reused 4 of 5', said)
        self.assertRegex(said, r'compiles obj.main.main_0001\.o: made of something else')
        self.assertIn('main_0001.c', self.compiled)
        self.runs('mine', '1 22 3 4 5 6 7 8')
        self.runs('home')
        # and back again
        self.assertIn('reused 5 of 5', self.build(out='mine', home='home'))
        self.runs('mine')
        for options, reused in ((['--gen-o2'], 0), (['--full-build'], None), (['--lifted-abi', '1'], 0)):
            said = self.build(*options, out='mine', home='home')
            self.assertIn(f'reused {reused} of 5' if reused is not None else 'objects verified: 9', said)
            self.assertEqual(len(self.compiled), 9 if '--lifted-abi' in options else 5, options)      # that one is for runtime/ too
            self.runs('mine')
        self.assertIn('hash mismatch: 0 ', self.build(out='home', home='home'))
        self.assertEqual(self.compiled, [])

    def test_an_object_older_than_the_game_goes_into_it(self):
        self.build(out='home', home='home')
        self.build(out='mine', home='home')
        name = 'gen/main/main_0001.c'
        other = GAME[name].replace('2;', '22;')
        self.write({name: other})
        when = (self.dir / name).stat()
        self.assertIn('reused 4 of 5', self.build(out='mine', home='home'))
        self.runs('mine', '1 22 3 4 5 6 7 8')
        self.write({name: GAME[name]})
        self.assertIn('reused 5 of 5', self.build(out='mine', home='home'))
        self.assertEqual(self.compiled, [])
        self.runs('mine')
        # the other one again with its old date: Ninja remembers making that object, but another lies there now
        self.write({name: other})
        os.utime(self.dir / name, ns=(when.st_atime_ns, when.st_mtime_ns))
        self.build(out='mine', home='home')
        self.runs('mine', '1 22 3 4 5 6 7 8')

    def test_a_header_that_changes_while_it_is_compiled(self):
        def change(b):
            compile_all = b.compile
            b.compile = lambda: (compile_all(), time.sleep(0.05), self.write({'runtime/cpu.h': '#pragma once\n#define ONE 111\n'}))
        self.build(out='home', home='home', change=change)
        self.assertIn('reused 3 of 5', self.build(out='mine', home='home'))
        self.runs('mine', '111 2 3 4 5 6 7 8')

    def test_what_the_main_build_cannot_give(self):
        self.build(out='home', home='home')
        # a header of the lift's own that would now be found before runtime/'s
        self.write({'gen/cpu.h': '#pragma once\n#define ONE 9\n'})
        self.assertIn('reused 3 of 5', self.build(out='mine', home='home'))
        self.runs('mine')
        (self.dir / 'gen/cpu.h').unlink()
        # an object that is no longer what the compiler wrote
        o = self.dir / 'home/obj/sdk/sdk_table.o'
        o.write_bytes(o.read_bytes() + b'x')
        said = self.build('--verbose', out='two', home='home')
        self.assertIn('reused 4 of 5', said)
        self.assertIn('sdk_table.o: the object is not what it was', said)
        # a change that the main build has not seen yet
        self.write({'runtime/cpu.h': '#pragma once\n#define ONE 111\n'})
        self.assertIn('reused 2 of 5', self.build(out='three', home='home'))
        self.runs('three', '111 2 3 4 5 6 7 8')

    @unittest.skipUnless(shutil.which('llvm-ar', path=str(Path(CC or '.').parent)), 'no llvm-ar')
    def test_the_library_of_a_release(self):
        lib = self.dir / 'lib' / build_file.LIBRARY
        self.write({'runtime/alone.c': 'int nobody_calls_it(void) { return 0; }\n'})
        self.build('--make-runtime-lib', out='lib')
        self.assertEqual(self.compiled, ['alone.c', 'hostfn.c', 'main.c'])
        # Windows takes 32,767 characters of a command: the objects' names are in a file
        self.assertIn(' rcs $out @$out.rsp', (self.dir / 'lib/build.ninja').read_text(encoding='utf-8'))
        self.build('--runtime-lib', lib)
        self.assertEqual(len(self.compiled), 7)
        self.assertNotIn('main.c', self.compiled)
        self.runs()
        self.assertIn(' nobody_calls_it\n', (self.dir / 'game/totk.sym').read_text())
        # a new release with the same dates
        side, st = self.dir / 'runtime/side.c', (self.dir / 'runtime/side.c').stat()
        self.write({'runtime/side.c': '#include "patches.h"\nint side(void) { return OF_ONE_VERSION * 11; }\n'})
        os.utime(side, ns=(st.st_atime_ns, st.st_mtime_ns))
        self.build('--runtime-lib', lib)
        self.assertEqual(self.compiled, ['modules.c', 'side.c'])
        self.runs(says='1 2 3 4 5 66 7 8')
        when = lib.stat()
        self.write({'runtime/hostfn.c': 'int hostfn_name(void) { return 88; }\n'})
        self.build('--make-runtime-lib', out='lib')
        os.utime(lib, ns=(when.st_atime_ns, when.st_mtime_ns))
        self.build('--runtime-lib', lib)
        self.runs(says='1 2 3 4 5 66 7 88')
        # a file that is gone does not stay in the library
        self.write({'runtime/extra.c': 'int extra;\n'})
        self.build('--make-runtime-lib', out='lib')
        (self.dir / 'runtime/extra.c').unlink()
        self.build('--make-runtime-lib', out='lib')
        self.assertNotIn(b'extra.o', lib.read_bytes())

    def test_what_stops_it(self):
        self.assertIn("unknown modules ['no']", self.build('--modules', 'main,no', fails=True))
        self.assertIn('build it with --make-runtime-lib', self.build('--runtime-lib', self.dir / 'none.a', fails=True))
        self.write({'runtime/main.c': 'int main(void) { return nowhere(); }\n'})
        self.assertNotIn('link:', self.build(fails=True))
        self.write({'runtime/main.c': 'int nowhere(void); int main(void) { return nowhere(); }\n'})
        self.assertIn('link failed', self.build(fails=True))
        self.build('--compile-only')
        self.write({'expected.json': json.dumps({'exefs_sha256': {'main': '00' * 32}})})
        self.assertIn("no exefs_sha256 for ['sdk']", self.build(fails=True))
        (self.dir / 'gen/layout.json').unlink()
        self.assertIn('run the generator first', self.build(fails=True))

    def test_the_profile_is_something_every_object_is_made_of(self):
        self.write({'gen/main/manifest.json': json.dumps({'chunks': ['main_0000.c', 'main_0001.c'], 'chunk_info': [{'file': 'main_0001.c', 'entries': 5000}]}), 'p.profdata': 'x'})
        said = []
        with patch.object(build_game.Build, 'compile', lambda b: said.append((b.out / 'build.ninja').read_text())), patch.object(build_game.Build, 'check', lambda b: None):
            self.build('--pgo', self.dir / 'p.profdata', '--compile-only')
        edges = re.findall(r'^build .*\.o: cc_\w+ .*\n(?:  .*\n)*', said[0], re.M)
        self.assertEqual(len(edges), 9)
        self.assertTrue(all('p.profdata' in e for e in edges))
        self.assertEqual([('pgso' in e) for e in edges if 'cc_gen' in e], ['main_0001' in e for e in edges if 'cc_gen' in e])


if __name__ == '__main__':
    unittest.main(verbosity=2)
