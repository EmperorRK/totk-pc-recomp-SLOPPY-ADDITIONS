"""Tests of our sound engine and system services, each compiled with the module it tests and run without the game.

    python tests/services_test.py --cc clang [names]
    python tests/services_test.py --cc clang --module snd_fx.c --use changed.c sound_fx   # another file in a module's place
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

ROOT = Path(__file__).resolve().parents[1]
# test: the modules linked into it. A test that includes its module as text names it in INCLUDED instead.
TESTS = {
    'sound_fx': ['snd_fx.c'],
    'sound_voice': ['snd_voice.c', 'snd_fx.c'],
    'sound_mix': ['snd_mix.c', 'snd_voice.c', 'snd_fx.c'],
    'sound_out': [],
    'sound_service': ['snd_mix.c', 'snd_voice.c', 'snd_fx.c'],
    'sound_category': ['audio_cat.c'],
    'opus': [],
    'ipc': [],
    'movie_fit': ['movie_fit.c'],
    'movie': ['movie_fit.c'],
    'textentry': ['textentry.c'],
    'textentry_sdl': ['textentry.c'],
    'graphics_start': [],
    'ability_target': [],
    'controller': ['rumble.c'],
    'motion': ['motion_fusion.c', 'motion_bias.c'],
    'menu_gate': ['input_map.c'],
    'ui_catalog': ['ui_text.c', 'ui_text_langs.c', 'ui_text_langs_de_fr.c', 'ui_text_langs_es_it.c', 'ui_text_langs_ja_ko.c',
                   'ui_text_langs_nl_vi.c', 'ui_text_langs_zh.c'],
    **{f'system_{name}': [] for name in ('applet', 'account', 'time', 'text', 'nfp')},
}
INCLUDED = {'sound_out': 'snd_out.c', 'sound_service': 'snd_service.c', 'opus': 'ov_opus.c',
            'ipc': 'ipc.c', 'movie': 'movie.c', 'textentry': 'sys_keyboard.c', 'textentry_sdl': 'textentry_sdl.c',
            'graphics_start': 'ov_gfx.c', 'ability_target': 'ov_ability.c', 'controller': 'ov_input.c',
            **{f'system_{name}': f'sys_{name}.c' for name in ('applet', 'account', 'time', 'text', 'nfp')}}

# A function too deep in its file to link: its text alone goes into the test as PIECE.
PIECES = {'motion': ('gamepad_motion.c', 'void input_motion_axes(')}


def function_text(path, start):
    text = path.read_text(encoding='utf-8')
    begin = text.index('\n' + start) + 1
    return text[begin:text.index('\n}\n', begin) + 3]


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--cc', default=shutil.which('clang') or 'clang')
    parser.add_argument('--module', help='the module that --use replaces')
    parser.add_argument('--use', type=Path)
    parser.add_argument('names', nargs='*')
    args = parser.parse_args()
    flags = ['-O2', '-std=gnu11', '-g', '-march=x86-64-v3', '-DRT_CPU_LEVEL=3', '-fno-strict-aliasing', '-Wall', '-Wno-unused-function',
             '-I', str(ROOT / 'tests'), '-I', str(ROOT / 'tests/fake'), '-I', str(ROOT / 'runtime')]
    if os.name == 'nt':
        flags += ['-D_WIN32_WINNT=0x0A00']
    with tempfile.TemporaryDirectory(prefix='services-test-') as temp:
        def run(name):
            place = {m: ROOT / 'runtime' / m for m in TESTS[name] + ([INCLUDED[name]] if name in INCLUDED else [])}
            if args.use and args.module in place:
                place[args.module] = args.use.resolve()
            exe = Path(temp) / (name + '.exe')
            command = [args.cc, *flags, str(ROOT / f'tests/{name}_test.c'), *[str(place[m]) for m in TESTS[name]], '-o', str(exe)]
            if name in INCLUDED:
                command.append(f'-DMODULE="{place[INCLUDED[name]].as_posix()}"')
            if name in PIECES:
                piece = Path(temp) / (name + '_piece.h')
                piece.write_text(function_text(ROOT / 'runtime' / PIECES[name][0], PIECES[name][1]), encoding='utf-8')
                command.append(f'-DPIECE="{piece.as_posix()}"')
            command += ['-static', '-lpthread'] if os.name == 'nt' else ['-lm', '-lpthread']
            built = subprocess.run(command, capture_output=True, text=True)
            if built.returncode:
                return name, 2, 'NOT BUILT\n' + built.stderr[-3000:]
            try:
                done = subprocess.run([str(exe)], capture_output=True, encoding='utf-8', errors='replace', timeout=30)
            except subprocess.TimeoutExpired:
                return name, 1, f'{name}: does not end'
            return name, 1 if done.returncode else 0, (done.stdout + built.stderr).strip() or f'{name}: exit {done.returncode}'
        with ThreadPoolExecutor(4) as pool:
            results = list(pool.map(run, args.names or TESTS))
    for _, _, text in results:
        print(text)
    return max(code for _, code, _ in results)


if __name__ == '__main__':
    sys.exit(main())
