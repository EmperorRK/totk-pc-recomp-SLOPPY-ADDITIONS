"""Runs a build on a throw-away copy of the test profile, with a chosen save and recorded input, and keeps the log.

    python tools/run_game.py build/v143 --save <backup> --seconds 15 --tag idle --env TOTK_TRACE=perf
    python tools/run_game.py build/v143 --save <backup> --script <input.txt> --seconds 18 --tag fight --quiet

<backup> is a folder of build/save-backup. --script defaults to tools/input/load_save.txt, which goes from the title
screen into the first save slot; a recording made with TOTK_INPUT_RECORD works the same way.

build/profile is only ever read. The run gets <exe dir>/prof-<tag>, deleted at the end. The log starts and ends with
the number of other games and builds that ran, because a timing taken next to them means nothing; --quiet waits until
there are none and lets one measured run at a time through on this machine.
"""
import argparse
import os
import shutil
import subprocess
import sys
import threading
import time
from contextlib import contextmanager
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PROFILE = ROOT / 'build' / 'profile'
SAVES = ROOT / 'build' / 'save-backup'
LOCKS = ROOT / 'build' / 'run-slots'
QUIET_LOCK = ROOT / 'build' / '.gpu-run.lock'
MAX_RUNS = int(os.environ.get('TOTK_MAX_RUNS', '3'))   # a 16 GB graphics card holds no more
GAME = 'totk.exe' if os.name == 'nt' else 'totk'
BUILDERS = ('ninja.exe', 'totk_ninja.exe')
LOADED = b'world clock starts'   # runtime/frame_rate.c, at the first world frame after a save has loaded
NEVER_LOADED = 124               # exit code of a run stopped before that


# ---- one machine, several runs: files locked by the system, which lets go of them when their holder dies

LOCK_BYTE = 1 << 16   # past the text in the file: Windows keeps others from reading a locked byte


def lock_file(path):
    """The open, locked file, or None while another process has it."""
    path.parent.mkdir(parents=True, exist_ok=True)
    f = open(path, 'a+b')
    try:
        if os.name == 'nt':
            import msvcrt
            f.seek(LOCK_BYTE)
            msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        f.close()
        return None
    return f


def take_slot():
    """Waits for one of the MAX_RUNS places. The place is held as long as the returned file is open."""
    while True:
        for i in range(MAX_RUNS):
            if slot := lock_file(LOCKS / f'slot{i}.lock'):
                return slot
        time.sleep(5)


def take_quiet_lock(exe_dir):
    """Waits until no other measured run is going, and writes into the lock who has it now."""
    told = False
    while not (held := lock_file(QUIET_LOCK)):
        if not told:
            holder = QUIET_LOCK.read_text(encoding='utf-8', errors='replace').strip()
            print(f'run_game: --quiet waits for {holder or "another measured run"}', flush=True)
            told = True
        time.sleep(2)
    held.seek(0)
    held.truncate()
    held.write(f'pid {os.getpid()}, build {exe_dir}'.encode())
    held.flush()
    return held


def count(image):
    """Running processes with this file name."""
    if os.name == 'nt':
        listing = subprocess.run(['tasklist', '/FI', f'IMAGENAME eq {image}', '/NH'], capture_output=True, text=True)
        return sum(line.lower().startswith(image) for line in listing.stdout.splitlines())
    listing = subprocess.run(['ps', '-A', '-o', 'comm='], capture_output=True, text=True).stdout
    return listing.split('\n').count(image.removesuffix('.exe'))


def others():
    return count(GAME), sum(count(image) for image in BUILDERS)


# ---- the profile copy

def check_profile_destination(target):
    source, target = PROFILE.resolve(), Path(target).resolve()
    if source.is_relative_to(target) or target.is_relative_to(source):
        raise ValueError(f'{target}: the profile copy would overlap the original profile')


def profile_copy(target, save):
    """A fresh copy of the test profile at target, its save replaced by the backup `save` when one is named."""
    check_profile_destination(target)
    if target.exists():
        shutil.rmtree(target)
    shutil.copytree(PROFILE, target)
    if not save:
        return
    users = [folder for folder in (target / 'save').iterdir() if folder.is_dir()]
    if len(users) != 1:
        sys.exit(f'run_game: {target / "save"} should hold one user, it holds {len(users)}')
    shutil.rmtree(users[0])
    shutil.copytree(SAVES / save, users[0])


# ---- the run

def stop_process(process):
    """Ends the game if it still runs. Its profile may only be deleted afterwards."""
    if process.poll() is not None:
        return
    process.terminate()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()


class LoadWatch(threading.Thread):
    """Stops a game whose log shows no loaded save in time: it hangs on the title or on a question, and would keep its
    place for nothing."""

    def __init__(self, process, log, seconds):
        super().__init__(daemon=True)
        self.process, self.log, self.seconds = process, log, seconds
        self.over = threading.Event()
        self.gave_up = False

    def run(self):
        deadline, seen = time.monotonic() + self.seconds, b''
        with open(self.log, 'rb') as log:
            while not self.over.is_set() and self.process.poll() is None:
                seen = seen[-len(LOADED):] + log.read()   # the words may arrive in two parts
                if LOADED in seen:
                    return
                if time.monotonic() > deadline:
                    self.gave_up = True
                    stop_process(self.process)
                    return
                self.over.wait(2)

    def finish(self):
        self.over.set()
        if self.is_alive():
            self.join(timeout=5)


@contextmanager
def running(command, cwd, env, log, load_timeout):
    """The started game and its watch (None without a timeout). Neither is left behind, whatever happens inside."""
    process = subprocess.Popen(command, cwd=cwd, env=env, stdout=log, stderr=subprocess.STDOUT)
    watch = None
    try:
        if load_timeout > 0:
            watch = LoadWatch(process, log.name, load_timeout)
            watch.start()
        yield process, watch
    finally:
        stop_process(process)
        if watch:
            watch.finish()


def play(a, exe_dir, profile, log_path):
    env = dict(os.environ, TOTK_ASSUME_FOCUS='1', TOTK_INPUT='none', TOTK_INPUT_SCRIPT=str(a.script.resolve()))
    if not a.show:
        env['TOTK_BACKGROUND_WINDOW'] = '1'
    env.update(assignment.partition('=')[::2] for assignment in a.env)
    command = [str(exe_dir / GAME), '--profile', str(profile), '--seconds', str(a.seconds)]
    if a.shot:
        command += ['--shot', str(a.shot.resolve())]

    def note(text):
        log.write(f'run_game: {text}\n')
        log.flush()

    with open(log_path, 'w', encoding='utf-8', errors='replace') as log:
        note('others running before: totk.exe {}, ninja.exe {}'.format(*others()))
        started = time.monotonic()
        with running(command, exe_dir, env, log, a.load_timeout) as (process, watch):
            code = process.wait()
        if watch and watch.gave_up:
            code = NEVER_LOADED
            note(f'no world clock {a.load_timeout:.0f} s after launch, stopped (stuck on the title or the save dialog)')
            print(f'run_game: {log_path.name}: no save loaded in {a.load_timeout:.0f} s, stopped', flush=True)
        note('rc={} wall={:.0f}s; others running after: totk.exe {}, ninja.exe {}'.format(
            code, time.monotonic() - started, *others()))
    return code


def tag_name(text):
    if '/' in text or '\\' in text:
        raise argparse.ArgumentTypeError('the tag is a name, not a path')
    return text


def arguments():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('exe_dir', type=Path, help='the folder with the built game')
    ap.add_argument('--save', help='folder of build/save-backup; default: the save the profile has')
    ap.add_argument('--script', type=Path, default=ROOT / 'tools' / 'input' / 'load_save.txt', help='input to play')
    ap.add_argument('--seconds', type=float, required=True,
                    help='how long to play: seconds of game time after the save has loaded')
    ap.add_argument('--tag', type=tag_name, default='run', help='name of the profile copy and of the log')
    ap.add_argument('--shot', type=Path, help='PNG of the last frame (builds pipelines in the foreground)')
    ap.add_argument('--log', type=Path, help='default: <exe dir>/logs/<tag>.log')
    ap.add_argument('--env', action='append', default=[], metavar='KEY=VALUE', help='more environment, repeatable')
    ap.add_argument('--quiet', action='store_true', help='a measured run: alone on the machine')
    ap.add_argument('--show', action='store_true', help='open the window in front instead of behind the others')
    ap.add_argument('--load-timeout', type=float, default=150, metavar='S',
                    help=f'stop with code {NEVER_LOADED} when no save has loaded after S seconds (a load takes about 30); '
                         '0: never')
    a = ap.parse_args()
    try:
        check_profile_destination(a.exe_dir.resolve() / f'prof-{a.tag}')
    except ValueError as error:
        ap.error(str(error))
    return a


def main():
    a = arguments()
    exe_dir = a.exe_dir.resolve()
    profile = exe_dir / f'prof-{a.tag}'
    log = (a.log or exe_dir / 'logs' / f'{a.tag}.log').resolve()
    log.parent.mkdir(parents=True, exist_ok=True)
    held = [take_quiet_lock(exe_dir)] if a.quiet else []
    try:
        held.append(take_slot())
        while a.quiet and any(others()):
            time.sleep(10)
        try:
            profile_copy(profile, a.save)
            code = play(a, exe_dir, profile, log)
        finally:
            shutil.rmtree(profile, ignore_errors=True)
    finally:
        for f in held:
            if f:
                f.close()
    print(f'{log}: rc={code}')
    sys.exit(code)


if __name__ == '__main__':
    main()
