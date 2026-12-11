"""Build tests/sound_mutes_check.c with runtime/sound_mutes.c and run it on decoded sound-link tables.

The tables come from the player's game (SLink2/slink2.Product.*.bslnk.zs with the zstd frame removed, for example by
`tkvsc export --decompress`) and stay under build/; none is in the repository. Each must give every mute at least one
call; tools/slink_probe.py shows the same calls by name.

The effect-link tables (ELink2/elink2.Product.*.belnk.zs, decoded the same way) check the item sparkle switch.

Usage: sound_mutes_check.py FILE.bslnk|FILE.belnk [...]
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
    work = ROOT / 'build' / 'test' / 'sound_mutes'
    work.mkdir(parents=True, exist_ok=True)
    exe = work / ('sound_mutes_check.exe' if os.name == 'nt' else 'sound_mutes_check')
    env = dict(os.environ)
    if os.name == 'nt' and MSYS_BIN.exists():
        env['PATH'] = str(MSYS_BIN) + os.pathsep + env.get('PATH', '')
    subprocess.check_call([compiler(), '-O1', '-Wall', '-Wextra', '-DSOUND_MUTES_NO_RUNTIME', '-I',
                           str(ROOT / 'runtime'), str(ROOT / 'tests' / 'sound_mutes_check.c'),
                           str(ROOT / 'runtime' / 'sound_mutes.c'), '-o', str(exe)], env=env)
    bad = 0
    for path in sys.argv[1:]:
        r = subprocess.run([str(exe), path], env=env, capture_output=True, text=True)
        print(f'{Path(path).name}: {r.stdout.strip()}' + ('' if r.returncode == 0 else '  FAILED'))
        bad += r.returncode != 0
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
