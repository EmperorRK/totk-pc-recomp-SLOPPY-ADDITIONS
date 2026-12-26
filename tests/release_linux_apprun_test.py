"""Every way the Linux AppImage starts (installer/core/AppRun), run by a real sh.

    python tests/release_linux_apprun_test.py

AppRun lies in a made-up mount. Its python3 is this Python, which reports what it was asked to run and where it would
find it. On this made-up PC the player has installed a package from PyPI that is also called "installer": the one of the
AppImage has to win. Needs sh (Git Bash on Windows) and a Python that is no venv, since a venv never looks at the
player's packages.
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
APPRUN = (ROOT / 'installer' / 'core' / 'AppRun').read_text(encoding='utf-8')

# In the place of the bundled Python: the setup's files come after the player's packages, as totk-release.pth adds them
PYTHON3 = '''
import importlib.util, json, os, site, sys
mount, *asked = sys.argv[1:]
site.addsitedir(mount)
if asked[0] == '-m':
    asked[1:2] = [asked[1], importlib.util.find_spec(asked[1].split('.')[0]).origin]
print(json.dumps({'asked': asked, 'frozen': os.environ.get('PYTHONDONTWRITEBYTECODE'),
                  'tk': [os.environ.get('TCL_LIBRARY', ''), os.environ.get('TK_LIBRARY', '')]}))
sys.exit(7)
'''
GAME = '#!/bin/sh\npwd\nfor a in "$@"; do echo "<$a>"; done\nexit 9\n'
# (what the start gets, what it runs, what that gets)
STARTS = [
    ([], 'installer.core.window', []),
    (['--rebuild', '/games/my totk'], 'installer.core.window', ['--rebuild', '/games/my totk']),
    (['x', '--play'], 'installer.core.window', ['x', '--play']),
    (['--companion', '--port', 'a b', ''], 'installer.companion', ['--port', 'a b', '']),
    (['--launcher-prepare', 'x y'], 'installer.core.command', ['--launcher-prepare', 'x y']),
    (['--make-romfs-patches', '--archive', 'a file.zs', '$HOME'], 'tools/make_romfs_patches.py', ['--archive', 'a file.zs', '$HOME']),
]


def main():
    sh = shutil.which('sh')
    if not sh:
        print('skipped: no sh on PATH')
        return 0
    wrong = []

    def need(ok, what):
        if not ok:
            wrong.append(what)

    with tempfile.TemporaryDirectory() as temp:
        temp = Path(temp).resolve()
        mount, base = temp / 'a mount', temp / 'player'
        files = {mount / 'AppRun': APPRUN, mount / 'installer/__init__.py': '', temp / 'probe/probe.py': PYTHON3,
                 mount / 'python/bin/python3': f'#!/bin/sh\nexec "{Path(sys.executable).as_posix()}" "{(temp / "probe/probe.py").as_posix()}" '
                                               f'"{mount.as_posix()}" "$@"\n'}
        # MSYS2_ARG_CONV_EXCL: Git Bash leaves arguments that look like paths alone
        env = {k: v for k, v in os.environ.items() if not k.startswith('PYTHON')} | {'PYTHONUSERBASE': str(base), 'MSYS2_ARG_CONV_EXCL': '*'}

        def python(code):
            return subprocess.run([sys.executable, '-c', code], env=env, cwd=temp, capture_output=True, text=True, check=True).stdout.strip()
        site = Path(python('import site; print(site.getusersitepackages())'))
        files[site / 'installer/__init__.py'] = '# the one of PyPI'

        def put(path, text):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(text.encode())
            path.chmod(0o755)
        for path, text in files.items():
            put(path, text)
        if not Path(python('import installer; print(installer.__file__)')).is_relative_to(site):
            print(f'{sys.executable} does not look at the packages of the player: run this test with a Python that is no venv')
            return 1

        def start(*args):
            return subprocess.run([sh, (mount / 'AppRun').as_posix(), *args], env=env, cwd=temp, capture_output=True, text=True)

        def same(posix, path):                     # Git Bash has its own names for what is above
            return posix.replace('\\', '/').endswith('/' + path.relative_to(temp).as_posix())
        for args, runs, gets in STARTS:
            done = start(*args)
            need(done.returncode == 7 and done.stdout, f'{args}: exit {done.returncode}, {done.stderr[-300:]}')
            if not done.stdout:
                continue
            said = json.loads(done.stdout)
            if runs.endswith('.py'):
                need(same(said['asked'][0], mount / runs), f'{args}: runs {said["asked"][0]}')
            else:
                need(said['asked'][:2] == ['-m', runs], f'{args}: runs {said["asked"][:2]}')
                need(Path(said['asked'].pop(2)).samefile(mount / 'installer/__init__.py'), f'{args}: takes the player\'s installer')
            need(said['asked'][-len(gets) or len(said['asked']):] == gets and len(said['asked']) == len(gets) + (1 if runs.endswith('.py') else 2),
                 f'{args}: hands on {said["asked"]}')
            need(said['frozen'] == '1', f'{args}: Python would write into the mount')
            need(all(same(got, mount / 'python/lib' / lib) for got, lib in zip(said['tk'], ('tcl9.0', 'tk9.0'))),
                 f'{args}: the window library is looked for in {said["tk"]}')
        # --play: the game the setup has built, in its folder; its exit code is the answer
        need(start('--play').returncode == 2, '--play without a game: another exit code than 2')
        put(mount / 'game/totk', GAME)
        done = start('--play', '--seconds', '5 6')
        folder, *gets = done.stdout.splitlines() or ['']
        need(done.returncode == 9 and same(folder, mount / 'game') and gets == ['<--seconds>', '<5 6>'], f'--play: exit {done.returncode}, {done.stdout}')
    print('\n'.join(wrong))
    print(f'AppRun: {len(STARTS) + 2} starts, {len(wrong)} wrong')
    return bool(wrong)


if __name__ == '__main__':
    sys.exit(main())
