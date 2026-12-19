"""Build tests/player_fade_check.c with runtime/player_fade.c and run it on ActiveCameraAlphaParam tables.

The tables come from the player's game, decoded out of Pack/Actor/Player.pack.zs (for example
`tkvsc export Pack/Actor/Player.pack.zs Component/ActiveCameraAlphaParam/Player.game__component__ActiveCameraAlphaParam.bgyml`),
and stay under build/; none is in the repository. A mod's Player pack can be checked the same way.

Usage: player_fade_check.py TABLE.bgyml [...]
"""
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests' / 'diff'))
from common import MSYS_BIN, compiler  # noqa: E402


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    work = ROOT / 'build' / 'test' / 'player_fade'
    work.mkdir(parents=True, exist_ok=True)
    exe = work / ('player_fade_check.exe' if os.name == 'nt' else 'player_fade_check')
    env = dict(os.environ)
    if os.name == 'nt' and MSYS_BIN.exists():
        env['PATH'] = str(MSYS_BIN) + os.pathsep + env.get('PATH', '')
    subprocess.check_call([compiler(), '-O1', '-Wall', '-Wextra', '-DPLAYER_FADE_NO_RUNTIME', '-I',
                           str(ROOT / 'runtime'), str(ROOT / 'tests' / 'player_fade_check.c'),
                           str(ROOT / 'runtime' / 'player_fade.c'), '-o', str(exe)], env=env)
    return subprocess.run([str(exe), *sys.argv[1:]], env=env).returncode


if __name__ == '__main__':
    sys.exit(main())
