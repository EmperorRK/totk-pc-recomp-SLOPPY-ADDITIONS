"""Runs the tests of this folder, several at once, and says of each whether it passed, failed or cannot run here.

    python tests/run_all.py                          all that need no game files and no built game
    python tests/run_all.py --all                    these too
    python tests/run_all.py --only spin_waits_test,diff/simd
    python tests/run_all.py --list

A test is a program of its own, which can be started by itself as its first lines say. TESTS lists them with what each
needs. When something is missing on this PC, the test is skipped and the reason printed; that is no failure. A test that
fails next to others is run once more by itself, as many of them measure time, and the report says when that helped. The
exit code is 1 when a test failed. Uses the standard library only, so any Python can start it.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import tomllib
from typing import NamedTuple

ROOT = Path(__file__).resolve().parents[1]
WIN = os.name == 'nt'
MSYS_BIN = Path(r'C:\msys64\ucrt64\bin')
DOT_EXE = '.exe' if WIN else ''

# Only --all runs what needs one of these
GAME_NEEDS = {'exefs', 'exe', 'romfs', 'embed', 'gui'}
# These measure time or start the game: nothing else runs beside them
ALONE = {'platform_test', 'prof_check', 'perf_check', 'mods_romfs_check', 'loadwin_window'}

# name of the script here, without .py: (Python, needs, arguments, what it does or why it needs that)
#   Python: a virtual environment of this checkout, or 'system', the Python that such an environment was made from
#   needs: None, or names from NEEDS joined with '+'. <name> in an argument becomes what was found for that need
#   <out> in an argument: a folder of this run in build/, which does not exist yet and is deleted afterwards
TESTS = {
    # ---- no game files, no build ----
    'flags_check':              ('.venv', 'cc', [], 'compiles the CPU flag helpers with clang'),
    'nso_check': ('.venv', 'cc', ['--cc', '<cc>'], 'checks the reader of NSO files on blocks and files made in the test'),
    'dispatch_check': ('.venv', 'cc', ['--cc', '<cc>'], 'checks jumps through registers and calls of host functions on made-up modules'),
    'memory_check': ('.venv', 'cc', ['--cc', '<cc>'], 'checks the memory SVCs and frozen blocks against a model'),
    'kernel_check': ('.venv', 'cc', ['--cc', '<cc>'], 'checks threads, waits, events and the three cores'),
    'svc_check': ('.venv', 'cc', ['--cc', '<cc>'], 'checks the table of SVCs'),
    'memx_check': ('.venv', 'cc', ['--cc', '<cc>'], 'checks the inline compares and copies against the C library'),
    'patch_switch_check': ('.venv', 'cc', ['--cc', '<cc>'], 'checks the patch switches against a model'),
    'fma_check': ('.venv', 'cc', ['--cc', '<cc>'], 'checks the software fma against the CPU'),
    'fp_ops_check': ('.venv', 'cc', ['--cc', '<cc>'], 'checks the FP operations against exact results in whole numbers'),
    'fcmp_cond_check': ('.venv', 'cc', ['--cc', '<cc>'], 'compiles lifted FCMP instructions and the branches behind them'),
    'tbl_check': ('.venv', 'cc', ['--cc', '<cc>'], 'checks the table lookups with every index in every lane'),
    'excl_mt': ('.venv', 'cc', ['--cc', '<cc>'], 'checks the exclusive loads and stores step by step and with many threads'),
    'profile_lock_check': ('.venv', 'cc', ['--cc', '<cc>'], 'checks profile exclusion across real OS processes'),
    'save_held_check': ('.venv', 'cc', ['--cc', '<cc>'], 'saves with held files and ends the process at each change'),
    'platform_test': ('system', 'cc', ['--cc', '<cc>'], 'runs the platform layer under many threads, and with planted faults'),
    'settings_test': ('system', 'cc', ['--cc', '<cc>', '--mutants'], 'runs the settings on made-up files and machines, and with planted faults'),
    'playtime_test': ('.venv', 'cc', ['--cc', '<cc>'], 'plays, breaks and locks the file of the play time against a model'),
    'build_tools_test':         ('.venv', 'cc', ['--cc', '<cc>'], 'compiles functions for old and new processors'),
    'build_command_test':       ('.venv', 'ninja', [], 'checks command arguments through Ninja'),
    'log_reports_test':         ('.venv', None, [], ''),
    'pack_shader_cache_test':   ('.venv', None, [], ''),
    'spin_waits_test':          ('.venv', None, [], ''),
    'prof_report_test':         ('.venv', None, [], ''),
    'worktree_test':            ('.venv', None, [], ''),
    'run_game_test':            ('.venv', None, [], ''),
    'setup_core_reader_test':   ('.venv-py314', None, [], ''),
    'setup_core_engine_test':   ('.venv-py314', None, [], ''),
    'setup_core_build_test':    ('.venv-py314', None, [], ''),
    'setup_core_window_test':   ('.venv-py314', None, [], ''),
    'setup_core_command_test':  ('.venv-py314', None, [], ''),
    'files_test': ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the file and save modules into unit tests with clang'),
    'autobuild_code_check': ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the Autobuild code readers and history rules with clang'),
    'romfs_prompts_test':       ('.venv-py314', None, [], ''),
    'prompt_completion_test': ('.venv', 'cc', ['--out', '<out>'], 'compiles production prompt scheduling and completion checks'),
    'hud_layout_test':          ('.venv-py314', None, [], ''),
    'release_linux_apprun_test': ('system', None, [], ''),
    'nso_test':                 ('.venv', None, [], ''),
    'encodings_test':           ('.venv', None, [], ''),
    'exefs_patches_test':       ('.venv', None, [], ''),
    'directory_enumeration_check': ('.venv', 'cc', ['--cc', '<cc>'], 'checks that a folder listing that breaks off is reported as such'),
    'exefs_plugins_test':       ('.venv', 'cc', [], 'lifts, builds and runs a made-up game with a made-up plugin'),
    'plugin_env_check':         ('.venv', 'cc', ['--cc', '<cc>'], 'runs the inits of made up mod plugins, for the record and at the start'),
    'lift_cache_test':          ('.venv', None, [], ''),
    'replace_test':             ('.venv', 'cc', ['--cc', '<cc>'], 'lifts, builds and runs a made-up ARM64 game with functions of its own replaced'),
    'settings_doc_check':       ('.venv', None, [], ''),
    'settings_menu_test':       ('.venv', 'cc', ['--cc', '<cc>'], 'changes, resets and saves settings through the menu in made-up files'),
    'mouse_direct_check':       ('.venv', 'cc', ['--cc', '<cc>'], 'compiles its checks with clang'),
    'hotkeys_check':            ('.venv', 'cc', ['--cc', '<cc>'], 'compiles its checks with clang'),
    'gamepad_check':            ('.venv', 'cc', ['--cc', '<cc>'], 'compiles its checks with clang'),
    'input_check':              ('.venv', 'cc', ['--cc', '<cc>'], 'compiles its checks with clang'),
    'input_script_check':       ('.venv', 'cc', ['--cc', '<cc>'], 'compiles its checks with clang'),
    'input_map_check':          ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the binding map with its checks and planted faults'),
    'input_window_check':       ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the window input with a made-up Windows and SDL'),
    'controller_check':         ('.venv', 'cc', ['--cc', '<cc>'], 'calls the controller functions as the game does'),
    'motion_check':             ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the gyro fusion with its checks and planted faults'),
    'amiibo_check':             ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the amiibo reader with its checks and planted faults'),
    'cheats_vm_check':          ('.venv', 'cc', ['--cc', '<cc>'], 'compiles runtime/cheats.c into a harness with clang'),
    'cheats_files_check':       ('.venv', 'cc', ['--cc', '<cc>'], 'reads folders of made up cheat files, and starts pretended rebuilds'),
    'mods_list_check':          ('.venv', 'cc+deps', ['--cc', '<cc>', '--deps', '<deps>'], 'scans folders of made up mods, orders and switches them, stores their patches'),
    'program_units_check':      ('.venv', 'cc', ['--cc', '<cc>'], 'the start, command line, log, crash report and self-test against a pretended program'),
    'present_units_check':      ('.venv', 'cc+deps', ['--cc', '<cc>', '--deps', '<deps>'], 'the present path and the frame dump against a pretended driver'),
    'render_units_check':       ('.venv', 'cc+deps', ['--cc', '<cc>', '--deps', '<deps>'], 'the memory, submissions and pipelines of the renderer against a pretended driver'),
    'vk_units_check':           ('.venv', 'cc+deps', ['--cc', '<cc>', '--deps', '<deps>'], 'the window back ends and the small renderer files against a pretended system'),
    'sha256_check':             ('.venv', 'cc', ['--cc', '<cc>'], 'compares runtime/sha256.c with Python, with the SHA instructions and in plain C'),
    'gameplay_tweaks_check':    ('.venv', 'cc', ['--cc', '<cc>', '--mutants'], 'plays the wheel and A / D tweaks against a pretended game'),
    'cursor_art_test':          ('.venv', 'cc', ['--cc', '<cc>'], 'paints the mouse pointer at every size and looks at it'),
    'pad_remap_test': ('.venv', 'cc', ['--cc', '<cc>'], 'checks shared gamepad bindings and persistence'),
    'frame_rate_check':         ('.venv', 'cc', ['--cc', '<cc>'], 'checks the frame limit, steps, clocks and pictures'),
    'sync_ahead_check':         ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the production sync-ahead wait selection'),
    'services_test':            ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the sound engine and the system services, each with its own test'),
    'texture_tests':            ('system', 'cc+deps', ['--cc', '<cc>', '--deps', '<deps>'], 'runs the texture modules against models of the game and the GPU'),
    'loadwin_pace':             ('.venv', 'cc', ['--cc', '<cc>'], "the loading window's clock and hearts over made-up starts"),
    'prof_check':               ('.venv', 'cc', ['--cc', '<cc>', '--mutants'], 'the sampling profiler on a process with known threads'),
    'loadwin_window':           ('.venv', 'cc+gui', ['--cc', '<cc>'], 'opens the loading window and clicks through it'),
    'placed_lights_check':      ('.venv', 'cc+deps', ['--cc', '<cc>', '--deps', '<deps>'], 'places, changes and aims lights with a pretended game and GPU'),
    'perf_check':               ('.venv', 'cc+deps', ['--cc', '<cc>', '--deps', '<deps>', '--mutants'], 'frame timing, overlay numbers and flight recorder'),
    'discord_check':            ('.venv', 'cc', ['--cc', '<cc>', '--mutants'], 'the Discord status against a pretended client'),
    'patches_v110_check':       ('.venv', 'cc', [], 'compiles the patched sites for comparison with Unicorn'),
    'diff/atomic':              ('.venv', 'cc', [], 'compiles generated atomic checks for comparison with Unicorn'),
    'diff/simd':                ('.venv', 'cc', [], 'compiles generated SIMD checks for comparison with Unicorn'),
    'diff/symexec':             ('.venv', None, [], ''),
    'jumptables_rules_test':    ('.venv', 'cc', [], 'assembles small functions with jump tables'),
    # ---- read the game or a build ----
    'diff/lift':                ('.venv', 'exefs+cc', ['--exefs', '<exefs>'],
                                 'samples instructions from the game modules; needs an unpacked exefs'),
    'diff/func':                ('.venv', 'exefs+cc', ['--exefs', '<exefs>'],
                                 'lifts whole functions of the game modules; needs an unpacked exefs'),
    'jumptables_check':         ('.venv', 'exefs', ['--exefs', '<exefs>'],
                                 'replays the modules through Unicorn; needs an unpacked exefs'),
    'mods_romfs_check':         ('.venv', 'exe+romfs', ['--exe', '<exe>', '--version', 'v143', '--romfs', '<romfs>'],
                                 'runs the built totk.exe against a mod layout, on the extracted romfs'),
}


# ---- what a test may need

def first(paths):
    return next((p for p in paths if p.is_file()), None)


def on_path(name):
    found = shutil.which(name)
    return Path(found) if found else None


def work_dir():
    """The folder for big files that config.local.toml names, else build/."""
    try:
        return Path(tomllib.loads((ROOT / 'config.local.toml').read_text(encoding='utf-8'))['work']['dir'] or ROOT / 'build')
    except (OSError, ValueError, KeyError, TypeError):
        return ROOT / 'build'


def find_cc():
    if os.environ.get('CC'):
        return on_path(os.environ['CC'])
    return (first([MSYS_BIN / 'clang.exe']) if WIN else None) or on_path('clang')


def find_ninja():
    return (first([MSYS_BIN / 'ninja.exe']) if WIN else None) or on_path('ninja')


def find_deps():
    named = [Path(os.environ['DEPS'])] if os.environ.get('DEPS') else []
    header = first(folder / 'include/vulkan/vulkan.h' for folder in [*named, ROOT / 'toolchain/deps-mingw', MSYS_BIN.parent])
    return header and header.parents[2]


def find_vulkan():
    """The compiler itself, when it finds Vulkan headers that are new enough."""
    cc, source = find_cc(), '#include <vulkan/vulkan_core.h>\n#ifndef VK_EXT_device_fault\n#error old\n#endif\n'
    return cc if cc and not subprocess.run([str(cc), '-E', '-x', 'c', '-'], input=source, capture_output=True, text=True).returncode else None


def find_exefs():
    main = first(folder / 'main' for folder in (work_dir() / 'exefs-v143', work_dir() / 'extracted/v143/exefs', ROOT / 'build/extracted/v143/exefs'))
    return main and main.parent


def find_exe():
    others = sorted(ROOT.glob(f'build/v143-*/totk{DOT_EXE}'), key=lambda p: -p.stat().st_mtime)
    return first([ROOT / f'build/v143/totk{DOT_EXE}', *others])


def find_romfs():
    folders = [ROOT / 'build/extracted/v143/romfs', work_dir() / 'romfs']
    try:                                       # the window of tools/build_gui.py keeps where it last built from
        folders.append(Path(json.loads((ROOT / 'build/build_gui.json').read_text(encoding='utf-8'))['romfs']))
    except (OSError, ValueError, KeyError, TypeError):
        pass
    index = first(folder / 'index.json' for folder in folders)
    return index and index.parent


def find_embed():
    python = first([ROOT / 'build/py314-embed' / ('python.exe' if WIN else 'bin/python3')])
    return python and ROOT / 'build/py314-embed'


NEEDS = {
    'cc': (find_cc, 'no clang: MSYS2 UCRT64, PATH or CC'),
    'ninja': (find_ninja, 'no Ninja: MSYS2 UCRT64 or PATH'),
    'deps': (find_deps, 'no folder with include/vulkan: set DEPS'),
    'vkheaders': (find_vulkan, 'the compiler finds no Vulkan headers with VK_EXT_device_fault'),
    'exefs': (find_exefs, 'no unpacked ExeFS of 1.4.3: tools/extract.py makes it'),
    'romfs': (find_romfs, 'no RomFS of 1.4.3 with index.json: tools/extract.py makes it'),
    'exe': (find_exe, f'no build/v143/totk{DOT_EXE}'),
    'embed': (find_embed, 'no build/py314-embed: tools/make_release.py makes it'),
    'gui': (lambda: None, 'opens windows: start it by hand'),
}


def unlisted():
    files = (p.relative_to(ROOT / 'tests').with_suffix('').as_posix() for p in (ROOT / 'tests').rglob('*.py'))
    return sorted(name for name in files if name.endswith(('_test', '_check')) and name not in TESTS)


# ---- the runs

class Result(NamedTuple):
    name: str
    state: str                                 # PASS, FAIL or SKIP
    seconds: float = 0
    note: str = ''
    output: str = ''


def python(which):
    if which == 'system':
        return getattr(sys, '_base_executable', None) or sys.executable
    own = ROOT / which / ('Scripts/python.exe' if WIN else 'bin/python')
    return str(own) if own.is_file() else sys.executable


def environment():
    """Every test puts its programs into one folder, which a virus scanner can be told to leave alone."""
    temp = Path(tempfile.gettempdir())
    temp = temp if temp.name == 'totk-tests' else temp / 'totk-tests'
    temp.mkdir(parents=True, exist_ok=True)
    env = {**os.environ, 'TEMP': str(temp), 'TMP': str(temp), 'TMPDIR': str(temp)}
    if MSYS_BIN.is_dir():
        env['PATH'] = f'{MSYS_BIN}{os.pathsep}{env.get("PATH", "")}'
    return env


def why_not(name, with_game, found):
    """Why this test cannot run here, or None."""
    needs = set((TESTS[name][1] or '').split('+')) - {''}
    if not (ROOT / f'tests/{name}.py').is_file():
        return 'its file is not in this checkout'
    if needs & GAME_NEEDS and not with_game:
        return f'only with --all: {TESTS[name][3]}'
    return '; '.join(NEEDS[need][1] for need in sorted(needs) if not found[need]) or None


def run(name, found, env, limit):
    which, _, args, _ = TESTS[name]
    start = time.monotonic()
    folder = None
    if '<out>' in args:
        (ROOT / 'build').mkdir(exist_ok=True)
        folder = tempfile.mkdtemp(prefix='test-', dir=ROOT / 'build')
    values = {f'<{need}>': str(value) for need, value in found.items()} | {'<out>': f'{folder}/run'}
    try:
        done = subprocess.run([python(which), str(ROOT / f'tests/{name}.py'), *(values.get(a, a) for a in args)], cwd=ROOT, env=env, timeout=limit,
                              stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding='utf-8', errors='replace')
        state, note, output = ('FAIL', f'exit {done.returncode}', done.stdout) if done.returncode else ('PASS', '', done.stdout)
    except subprocess.TimeoutExpired as late:
        state, note, output = 'FAIL', f'stopped after {limit} s', (late.output or b'').decode('utf-8', 'replace')
    finally:
        if folder:
            shutil.rmtree(folder, ignore_errors=True)
    return Result(name, state, time.monotonic() - start, note, output)


def report(result, verbose):
    print(f'{result.state}  {result.name:30} {result.seconds:6.1f} s  {result.note}'.rstrip(), flush=True)
    lines = result.output.strip().splitlines()
    for line in lines if verbose else lines[-12:] if result.state == 'FAIL' else []:
        print(f'      {line}')


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--all', action='store_true', help='also what needs game files, a built game or a desktop')
    parser.add_argument('--only', help='these tests, with commas between them')
    parser.add_argument('--list', action='store_true', help='show the tests and what they need, and run none')
    parser.add_argument('--jobs', type=int, default=max(1, min(4, (os.cpu_count() or 1) // 4)), help='how many at once (default: %(default)s)')
    parser.add_argument('--timeout', type=int, default=1800, help='seconds for one test (default: %(default)s)')
    parser.add_argument('-v', '--verbose', action='store_true', help='print what every test says')
    args = parser.parse_args()
    if args.list:
        for name, (which, needs, _, why) in TESTS.items():
            print(f'{name:30} {which:12} {needs or "-":14} {why}'.rstrip())
        print(f'\nnot in this table, only to be started by hand: {", ".join(unlisted())}')
        return 0
    names = [n for n in map(str.strip, args.only.split(',')) if n] if args.only else list(TESTS)
    if unknown := [n for n in names if n not in TESTS]:
        parser.error(f'no such test: {", ".join(unknown)}')

    found = {need: find() for need, (find, _) in NEEDS.items()}
    reasons = {name: why_not(name, args.all, found) for name in names}
    env, results = environment(), [Result(name, 'SKIP', note=why) for name, why in reasons.items() if why]
    together = [n for n in names if not reasons[n] and n not in ALONE]
    again = []
    with ThreadPoolExecutor(args.jobs) as pool:
        for result in pool.map(lambda n: run(n, found, env, args.timeout), together):
            if result.state == 'FAIL' and args.jobs > 1:
                again.append(result)
            else:
                results.append(result)
                report(result, args.verbose)
    for name in [n for n in names if not reasons[n] and n in ALONE]:
        results.append(run(name, found, env, args.timeout))
        report(results[-1], args.verbose)
    for before in again:
        result = run(before.name, found, env, args.timeout)
        if result.state == 'PASS':
            result = result._replace(note=f'only by itself; next to others: {before.note}')
        results.append(result)
        report(result, args.verbose)
    for result in results:
        if result.state == 'SKIP':
            report(result, False)
    of = {state: [r.name for r in results if r.state == state] for state in ('PASS', 'FAIL', 'SKIP')}
    print(f'\n{len(of["PASS"])} passed, {len(of["FAIL"])} failed, {len(of["SKIP"])} skipped')
    if of['FAIL']:
        print('failed:', ', '.join(of['FAIL']))
    return 1 if of['FAIL'] else 0


if __name__ == '__main__':
    sys.exit(main())
