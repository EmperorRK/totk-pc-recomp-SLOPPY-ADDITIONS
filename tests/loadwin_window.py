"""Opens the real loading window (runtime/loadwin_win.c) and clicks through it with messages: Details, the copy button, the
close button, a failure, a flood of log lines, the game window's arrival.

    python tests/loadwin_window.py --cc clang [--runtime FOLDER]

It opens behind every other window, takes no focus and uses no clipboard; the failure asks for the foreground, as in a
player's run, for half a second. Windows only.
"""
import argparse
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BEGIN = ['open 1 buttons 3', 'asked 1 chars 38 small 1', 'details 1 1', 'clipboard 44 early line', 'details closed 1']
ENDS = {
    'leave': ['gone 1 taking 0', 'kept p/loading-time.txt start_ms'],
    'burst': ['follows 1', 'reader stays 1, moved up 1', 'gone 1 taking 0'],
    'close': ['the player closed the loading window; the game exits', 'exit 0'],
    'fatal': ['failed: window 1, log open 1', 'back from lw_fatal'],
    'crash': ['failed: window 1, log open 1', 'back from lw_fatal'],
}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', required=True)
    ap.add_argument('--runtime', type=Path, default=ROOT / 'runtime')
    a = ap.parse_args()
    if os.name != 'nt':
        print('loadwin_window: Windows only')
        return 0
    failed = 0
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / 'window.exe'
        sources = [a.runtime / f for f in ('loadwin.c', 'loadwin_win.c', 'start_clock.c', 'hearts.c')]
        subprocess.check_call([a.cc, '-std=gnu17', '-O1', '-Wall', '-D_WIN32_WINNT=0x0A00', '-I', str(a.runtime), '-I',
                               str(ROOT / 'runtime'), str(ROOT / 'tests/loadwin_window.c'),
                               *[str(s) for s in sources if s.exists()], '-o', str(exe), '-lgdi32', '-luser32', '-ldwmapi'])
        with ThreadPoolExecutor(5) as pool:
            runs = pool.map(lambda e: subprocess.run([str(exe), e], capture_output=True, timeout=30), ENDS)
            for end, r in zip(ENDS, runs):
                said = r.stdout.decode('utf-8', 'replace')
                missing = [x for x in BEGIN + ENDS[end] if x not in said]
                if r.returncode or 'still here' in said:
                    missing.append(f'a clean end (exit {r.returncode})')
                print(f'{end}: ' + ('ok' if not missing else f'MISSING {missing}\n{said}'))
                failed += bool(missing)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
