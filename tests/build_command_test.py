"""Build command arguments through real Ninja and a POSIX shell, using only synthetic paths and source files."""
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import build_game as build  # noqa: E402

NINJA, SHELL = shutil.which('ninja'), shutil.which('sh')


@unittest.skipUnless(NINJA, 'no Ninja on PATH')
class CommandTest(unittest.TestCase):
    def setUp(self):
        parent = Path(tempfile.gettempdir()) / 'totk-tests'   # as in platform_test.py
        parent.mkdir(exist_ok=True)
        tmp = tempfile.TemporaryDirectory(prefix='build command ', dir=parent)
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.probe = self.folder / 'arguments.py'
        self.probe.write_text('import json, pathlib, sys\n'
                              'pathlib.Path(sys.argv[1]).write_text(json.dumps(sys.argv[2:]))\n')

    def ninja(self, target, command, posix=False, bindings=''):
        if posix:
            # Ninja on Unix uses sh -c. An expanded response file lets Windows exercise those same shell bytes too.
            shell = subprocess.list2cmdline([SHELL]) if os.name == 'nt' else shlex.quote(SHELL)
            text = (f'rule probe\n  command = {shell.replace("$", "$$")} $out.rsp\n'
                    f'  rspfile = $out.rsp\n  rspfile_content = {command}\n')
        else:
            text = f'rule probe\n  command = {command}\n'
        (self.folder / 'build.ninja').write_text(bindings + text + f'build {target}: probe\n', encoding='utf-8')
        env = dict(os.environ, BUILD_QUOTE_TEST='expanded', MSYS2_ARG_CONV_EXCL='*')
        run = subprocess.run([NINJA, '-f', 'build.ninja', target], cwd=self.folder, env=env,
                             capture_output=True, text=True, timeout=30)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)

    @unittest.skipUnless(SHELL, 'no POSIX shell on PATH')
    def test_posix_arguments_survive_ninja_and_the_shell(self):
        values = ('ordinary/path', 'path with spaces', 'path/$BUILD_QUOTE_TEST/include',
                  'path with spaces/$BUILD_QUOTE_TEST/include', "path/O'Reilly/include",
                  'path/(parentheses)/include', 'path/double"quote/include',
                  'path/$(printf expanded)/include')
        for index, value in enumerate(values):
            with self.subTest(value=value), patch.object(build, 'WIN', False):
                target = f'posix-{index}.json'
                command = ' '.join(build.cmd_arg(arg) for arg in
                                   (Path(sys.executable).as_posix(), self.probe.as_posix(), target, value))
                self.ninja(target, command, posix=True)
                self.assertEqual(json.loads((self.folder / target).read_text()), [value])

    @unittest.skipUnless(os.name == 'nt', 'native Windows command parsing')
    def test_windows_paths_still_survive_native_ninja_commands(self):
        values = ['ordinary/path', 'path with spaces', 'path/$BUILD_QUOTE_TEST/include', "path/O'Reilly/include"]
        with patch.object(build, 'WIN', True):
            command = ' '.join(build.cmd_arg(arg) for arg in
                               (Path(sys.executable).as_posix(), self.probe.as_posix(), 'windows.json', *values))
        self.ninja('windows.json', command)
        self.assertEqual(json.loads((self.folder / 'windows.json').read_text()), values)

    @unittest.skipUnless(SHELL and (os.environ.get('CC') or shutil.which('clang')), 'needs a POSIX shell and clang')
    def test_compiler_finds_headers_in_a_path_with_shell_metacharacters(self):
        include = self.folder / "O'Reilly $BUILD_QUOTE_TEST (headers)"
        include.mkdir()
        (include / 'synthetic.h').write_text('#define SYNTHETIC_VALUE 42\n')
        source = self.folder / 'probe.c'
        source.write_text('#include <synthetic.h>\nint main(void) { return SYNTHETIC_VALUE != 42; }\n')
        compiler = os.environ.get('CC') or shutil.which('clang')
        target = 'probe.exe' if os.name == 'nt' else 'probe'
        with patch.object(build, 'WIN', False):
            command = f'{build.cmd_arg(Path(compiler).as_posix())} -I {build.cmd_path(include)} '
            command += f'{build.cmd_path(source)} -o {build.cmd_arg(target)}'
        self.ninja(target, command, posix=True)
        run = subprocess.run([str(self.folder / target)], timeout=10)
        self.assertEqual(run.returncode, 0)

    @unittest.skipUnless(SHELL and (os.environ.get('CC') or shutil.which('clang')), 'needs a POSIX shell and clang')
    def test_linker_writes_the_map_in_the_literal_build_directory(self):
        self.link_map(posix=True)

    @unittest.skipUnless(os.name == 'nt' and (os.environ.get('CC') or shutil.which('clang')), 'native Windows linker')
    def test_windows_linker_keeps_the_map_path_as_one_argument(self):
        self.link_map(posix=False)

    def link_map(self, posix):
        output = self.folder / "O'Reilly $BUILD_QUOTE_TEST (output), comma"
        output.mkdir()
        source = self.folder / 'link.c'
        source.write_text('int main(void) { return 0; }\n')
        compiler = os.environ.get('CC') or shutil.which('clang')
        target = 'link.exe' if os.name == 'nt' else 'link'
        with patch.object(build, 'WIN', not posix), patch.object(build, 'vma_include', return_value=self.folder), \
                patch.object(build, 'runtime_sources', return_value=[]):
            # Use production Ninja bindings, but link only our own tiny program, without runtime or game inputs.
            ninja, _, _ = build.ninja_file(self.folder, output, {}, 1)
            bindings = '\n'.join(line for line in ninja.splitlines()
                                 if line.startswith(('builddir = ', 'ldflags = '))) + '\n'
            command = (f'{build.cmd_arg(Path(compiler).as_posix())} {build.cmd_path(source)} '
                       f'$ldflags -o {build.cmd_arg(target)}')
        self.ninja(target, command, posix=posix, bindings=bindings)
        self.assertTrue((output / 'totk.map').is_file(), 'the linker must write the map at the requested path')
        self.assertIn('main', (output / 'totk.map').read_text())


class LiftedAbiTest(unittest.TestCase):
    def test_the_system_v_form_never_comes_with_a_red_zone(self):
        """runtime/cpu.h RT_LIFTED_ABI 2 on Windows needs -mno-red-zone, in the generated code and in the runtime."""
        for win in (True, False):
            for abi in (0, 1, 2):
                with patch.multiple(build, WIN=win, GEN_FLAGS=[], RT_FLAGS=[]):
                    build.set_lifted_abi(abi)
                    want = [f'-DRT_LIFTED_ABI={abi}'] + ['-mno-red-zone'] * (win and abi == 2)
                    self.assertEqual((build.GEN_FLAGS, build.RT_FLAGS), (want, want))


class CrashSymsTest(unittest.TestCase):
    """tools/build_game.py write_crash_syms: COFF and ELF lld maps, excluding lifted code and internal labels."""

    COFF_MAP = (
        "Address  Size     Align Out     In      Symbol\n"
        "00001000 00100000  4096 .text\n"
        "00001000 00000200    16         build/obj/main/main_0000.o:(.text)\n"
        "00001000 00000000     0                 f_7000001000\n"
        "00001100 00000000     0                 vslow_s\n"
        "00002000 00000300    16         build/obj/runtime/main.o:(.text)\n"
        "00002000 00000000     0                 main\n"
        "00002000 00000000     0                 main\n"
        "00002100 00000000     0                 ..@100.branch_instr\n"
        "00002180 00000000     0                 crash_handler\n"
        "00003000 00000100    16         build/obj/runtime/hostfn.o:(.text)\n"
        "00003000 00000000     0                 hostfn_name\n"
        "00101000 00001000  4096 .rdata\n"
        "00101000 00000010    16         build/obj/runtime/main.o:(.rdata)\n"
        "00101000 00000000     0                 not_code\n"
    )

    ELF_MAP = (
        "             VMA              LMA     Size Align Out     In      Symbol\n"
        "          401000           401000    10000    16 .text\n"
        "          401000           401000      200    16         build/obj/sdk/sdk_0000.o:(.text)\n"
        "          401000           401000       80     1                 f_7005000000\n"
        "          402000           402000      120    16         build/obj/runtime/main.o:(.text)\n"
        "          402000           402000       50     1                 main\n"
        "          402080           402080       40     1                 crash_handler\n"
        "          403000           403000       60    16         build/obj/runtime/hostfn.o:(.text)\n"
        "          403000           403000       30     1                 hostfn_name\n"
    )

    def test_coff_map_filters_lifted_and_labels(self):
        with tempfile.TemporaryDirectory() as tmp:
            m = Path(tmp) / 'totk.map'
            s = Path(tmp) / 'totk.sym'
            m.write_text(self.COFF_MAP, encoding='utf-8')
            count, _ = build.write_crash_syms(m, s)
            lines = s.read_text(encoding='utf-8').splitlines()
        self.assertEqual(count, 3)
        self.assertEqual(lines, [
            '# totk.sym 1 2000 3000',
            '2000 2180 main',
            '2180 2300 crash_handler',
            '3000 3100 hostfn_name',
        ])

    def test_elf_map_uses_vma_and_symbol_sizes(self):
        with tempfile.TemporaryDirectory() as tmp:
            m = Path(tmp) / 'totk.map'
            s = Path(tmp) / 'totk.sym'
            m.write_text(self.ELF_MAP, encoding='utf-8')
            count, _ = build.write_crash_syms(m, s)
            lines = s.read_text(encoding='utf-8').splitlines()
        self.assertEqual(count, 3)
        self.assertEqual(lines, [
            '# totk.sym 1 402000 403000',
            '402000 402050 main',
            '402080 4020c0 crash_handler',
            '403000 403030 hostfn_name',
        ])


if __name__ == '__main__':
    unittest.main(verbosity=2)
