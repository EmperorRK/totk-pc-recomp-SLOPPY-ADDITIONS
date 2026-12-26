"""tools/run_game.py with a small script in the place of the game.

    python tests/run_game_test.py [--runs N] [--seed S]

The script is a real process. It writes down what it was given (arguments, environment, folder, the profile as it finds
it), spoils its profile the way a game would, prints what the plan says and ends, hangs or has to be stopped. After each
run the test compares that, the log and the exit code with the options, and looks that the original profile is as before
and the copy gone. Then the places for runs on one machine, held by another process, and what the tool refuses before it
touches anything. The game itself is never started, and nothing is called totk.exe. Standard library only.
"""
import argparse
import contextlib
import io
import json
import os
import random
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import run_game as tool  # noqa: E402

PYTHON = getattr(sys, '_base_executable', None) or sys.executable     # a venv's python only starts another one
GAME = r'''
import json, os, sys, time
from pathlib import Path
plan = json.loads(Path(os.environ['PLAN']).read_text())
def files(folder): return {p.relative_to(folder).as_posix(): p.read_text() for p in sorted(folder.rglob('*')) if p.is_file()}
profile = Path(sys.argv[sys.argv.index('--profile') + 1])
Path(plan['seen']).write_text(json.dumps({'args': sys.argv[1:], 'env': dict(os.environ), 'cwd': os.getcwd(), 'profile': files(profile)}))
(profile / 'save/user/slot').write_text('spoiled')
(profile / 'new').write_text('x')
for text, wait in plan['prints']:
    sys.stdout.write(text); sys.stdout.flush(); time.sleep(wait)
sys.exit(plan['code'])
'''
HOLDER = '''
import sys
sys.path.insert(0, sys.argv[1])
import run_game
from pathlib import Path
held = [run_game.lock_file(Path(p)) for p in sys.argv[2:]]
held[0].write(b'pid 1, build somewhere'); held[0].flush()
print('ok' if all(held) else 'no', flush=True)
sys.stdin.read()
'''
wrong = []


def need(ok, what):
    if not ok:
        wrong.append(what)
        print(f'wrong: {what}'[:500])


def files(folder):
    return {p.relative_to(folder).as_posix(): p.read_text() for p in sorted(folder.rglob('*')) if p.is_file()}


class Desk:
    """A made-up checkout with a profile and saves, and the pretended game."""

    def __init__(self, folder):
        self.folder, self.profile, self.saves = folder, folder / 'build/profile', folder / 'build/save-backup'
        self.started, self.interrupt = [], False
        for path, text in {'save/user/slot': 'the first save', 'save/user/deep/slot': 'deep', 'settings.ini': 'x = 1'}.items():
            self.put(self.profile / path, text)
        self.put(self.saves / 'in a cave/slot', 'a cave')
        self.put(self.saves / 'in a cave/more/caption', 'dark')
        self.put(folder / 'game.py', GAME)
        self.put(folder / 'my input.txt', '')
        self.before = files(self.profile), files(self.saves)
        self.real = subprocess.Popen

    @staticmethod
    def put(path, text):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def popen(self, command, **options):
        """In the place of subprocess.Popen: the script instead of the game, and on demand a Ctrl+C while it plays."""
        if Path(command[0]).name != tool.GAME:
            return self.real(command, **options)
        process = self.real([PYTHON, str(self.folder / 'game.py'), *command[1:]], **options)
        self.started.append((command[0], process))
        if self.interrupt:
            wait = process.wait

            def interrupted(*args, **kwargs):
                process.wait = wait
                while not (self.folder / 'seen.json').exists():
                    time.sleep(0.05)
                raise KeyboardInterrupt
            process.wait = interrupted
        return process

    def run(self, *args, plan=(), code=0, **patches):
        """(exit code, what was printed, what the game saw)"""
        seen, said = self.folder / 'seen.json', io.StringIO()
        seen.unlink(missing_ok=True)
        self.put(self.folder / 'plan.json', json.dumps({'seen': str(seen), 'prints': plan, 'code': code}))
        self.started.clear()
        build = self.folder / 'build'
        with contextlib.ExitStack() as stack:
            values = {'PROFILE': self.profile, 'SAVES': self.saves, 'LOCKS': build / 'run-slots', 'QUIET_LOCK': build / '.gpu-run.lock',
                      'others': lambda: (0, 0), **patches}
            for name, value in values.items():
                stack.enter_context(mock.patch.object(tool, name, value))
            stack.enter_context(mock.patch.object(tool.subprocess, 'Popen', self.popen))
            stack.enter_context(mock.patch.dict(os.environ, PLAN=str(self.folder / 'plan.json')))
            stack.enter_context(mock.patch.object(sys, 'argv', ['run_game', *map(str, args)]))
            stack.enter_context(contextlib.redirect_stdout(said))
            stack.enter_context(contextlib.redirect_stderr(said))
            try:
                tool.main()
                answer = None
            except SystemExit as stop:
                answer = stop.code
            except KeyboardInterrupt:
                answer = 'interrupted'
        need((files(self.profile), files(self.saves)) == self.before, f'{args}: the original profile or a save has changed')
        for _, process in self.started:
            need(process.poll() is not None, f'{args}: the game still runs')
        return answer, said.getvalue(), json.loads(seen.read_text()) if seen.exists() else None


def ordinary(desk, r):
    exe_dir = desk.folder / r.choice(['build/v1', 'a build'])
    exe_dir.mkdir(parents=True, exist_ok=True)
    tag = r.choice([None, 'idle', 'bench-1.2'])
    copy = exe_dir / f'prof-{tag or "run"}'
    if r.random() < 0.5:                       # what a killed run left behind
        desk.put(copy / 'save/other user/old', 'old')
    save, shot, log, show = r.random() < 0.5, r.random() < 0.3, r.random() < 0.3, r.random() < 0.5
    script, extra, quiet = r.random() < 0.3, r.choice([{}, {'TOTK_TRACE': 'perf', 'ODD': 'a=b=c'}, {'TOTK_INPUT': 'mouse'}]), r.random() < 0.3
    seconds, code = r.choice(['1', '2.5']), r.choice([0, 0, 3])
    args = [exe_dir, '--seconds', seconds, *(['--tag', tag] if tag else []), *(['--save', 'in a cave'] if save else []),
            *(['--shot', desk.folder / 'x.png'] if shot else []), *(['--log', desk.folder / 'logs of mine/x.txt'] if log else []),
            *(['--show'] if show else []), *(['--script', desk.folder / 'my input.txt'] if script else []), *(['--quiet'] if quiet else []),
            *(a for k, v in extra.items() for a in ('--env', f'{k}={v}'))]
    counts, naps = iter([(1, 0), (0, 2), (0, 0)] if quiet else []), []
    others = lambda: next(counts, (4, 5))
    loaded = [['boot\nworld clo', 0.1], ['ck starts\nbye\n', 0]]
    answer, said, seen = desk.run(*args, plan=loaded, code=code, others=others, **({'time': FastClock(naps)} if quiet else {}))
    what = f'{[str(a) for a in args[1:]]}'
    need(answer == code and seen and len(desk.started) == 1, f'{what}: exit {answer}, should be {code}: {said}')
    if not seen:
        return
    need(desk.started[0][0] == str(exe_dir / tool.GAME) and Path(seen['cwd']).samefile(exe_dir), f'{what}: started {desk.started[0][0]} in {seen["cwd"]}')
    need(seen['args'] == ['--profile', str(copy), '--seconds', str(float(seconds)), *(['--shot', str(desk.folder / 'x.png')] if shot else [])],
         f'{what}: arguments {seen["args"]}')
    profile = dict(desk.before[0])
    if save:
        profile = {k: v for k, v in profile.items() if not k.startswith('save/')} | {f'save/user/{k[10:]}': v for k, v in desk.before[1].items()}
    need(seen['profile'] == profile, f'{what}: the game gets the profile {seen["profile"]}')
    env = {'TOTK_ASSUME_FOCUS': '1', 'TOTK_INPUT': 'none',
           'TOTK_INPUT_SCRIPT': str(desk.folder / 'my input.txt' if script else ROOT / 'tools/input/load_save.txt'),
           'TOTK_BACKGROUND_WINDOW': None if show else '1', **extra}
    need({k: seen['env'].get(k) for k in env} == env, f'{what}: environment {({k: seen["env"].get(k) for k in env})}')
    need(not copy.exists(), f'{what}: the copy stays')
    path = desk.folder / 'logs of mine/x.txt' if log else exe_dir / f'logs/{tag or "run"}.log'
    lines = path.read_text().splitlines() if path.exists() else ['']
    first, last = (4, 5), (4, 5)
    need(lines[0] == 'run_game: others running before: totk.exe {}, ninja.exe {}'.format(*first) and lines[1:4] == ['boot', 'world clock starts', 'bye']
         and re.fullmatch(rf'run_game: rc={code} wall=\d+s; others running after: totk.exe {last[0]}, ninja.exe {last[1]}', lines[-1]), f'{what}: log {lines}')
    need(str(path) in said and f'rc={code}' in said, f'{what}: prints {said!r}')
    need(not quiet or naps == [10, 10], f'{what}: a measured run starts next to others, after {naps}')


class FastClock:
    """The time module, but for a sleep that only notes how long."""

    def __init__(self, naps, then=lambda: None):
        self.naps, self.then = naps, then

    def __getattr__(self, name):
        return getattr(time, name)

    def sleep(self, seconds):
        self.naps.append(seconds)
        self.then()


def stops(desk):
    """Runs that do not end by themselves."""
    build = desk.folder / 'build/v1'
    build.mkdir(parents=True, exist_ok=True)
    start = time.monotonic()
    answer, said, seen = desk.run(build, '--seconds', '1', '--load-timeout', '0.5', plan=[['world clock stops\n', 60]])
    log = (build / 'logs/run.log').read_text()
    need(answer == 124 and seen and 'no world clock' in log and 'rc=124' in log and 'no save loaded' in said, f'a game that hangs: exit {answer}, {said!r}')
    # The words that say a save has loaded, in two parts with a look at the log between them
    answer, _, _ = desk.run(build, '--seconds', '1', '--load-timeout', '5', plan=[['boot\nworld clo', 2.4], ['ck starts\n', 5]], code=6)
    need(answer == 6, f'a game that loads in time and plays on is stopped: exit {answer}')
    answer, _, _ = desk.run(build, '--seconds', '1', '--load-timeout', '0', plan=[['', 3]], code=6)
    need(answer == 6, f'without a timeout: exit {answer}')
    desk.interrupt = True
    answer, _, seen = desk.run(build, '--seconds', '1', plan=[['', 60]])
    desk.interrupt = False
    need(answer == 'interrupted' and seen and not (build / 'prof-run').exists(), f'Ctrl+C: {answer}, or the copy stays')
    need(time.monotonic() - start < 58, 'a game was waited for instead of stopped')

    class Stubborn:                            # it does not end when asked, only when killed
        def __init__(self, alive, asked_enough):
            self.alive, self.asked_enough, self.calls = alive, asked_enough, []

        def poll(self):
            return None if self.alive else 0

        def terminate(self):
            self.calls.append('ask')
            self.alive = not self.asked_enough

        def kill(self):
            self.calls.append('kill')
            self.alive = False

        def wait(self, timeout=None):
            if self.alive:
                assert timeout is not None and timeout < 30, 'waits for ever'
                raise subprocess.TimeoutExpired('game', timeout)
            self.calls.append('ended')
            return 0
    for alive, enough, calls in ((True, True, ['ask', 'ended']), (True, False, ['ask', 'kill', 'ended']), (False, True, [])):
        process = Stubborn(alive, enough)
        tool.stop_process(process)
        need(process.calls == calls, f'stopping a game: {process.calls}, should be {calls}')


def refused(desk):
    """What must not start. Nothing at all may be written, deleted or waited for."""
    (desk.folder / 'build/v1').mkdir(parents=True, exist_ok=True)
    inside = desk.profile / 'v1'
    everything = lambda: sorted(str(p) for p in desk.folder.rglob('*') if p.name not in ('plan.json', 'seen.json'))
    before = everything()

    def never(*_):
        raise AssertionError('took a place')
    cases = [([desk.profile, '--seconds', '1'], {}), ([inside, '--seconds', '1'], {}), ([desk.folder / 'build', '--seconds', '1', '--tag', 'x'], {'PROFILE': desk.folder / 'build/prof-x'}),
             ([desk.folder / 'build', '--seconds', '1', '--tag', 'x'], {'PROFILE': desk.folder / 'build/prof-x/deeper'}), ([desk.folder / 'build/v1'], {})]
    cases += [([desk.folder / 'build/v1', '--seconds', '1', '--tag', tag], {}) for tag in ('../x', '..\\x', 'a/b', '/x', '../../profile')]
    for args, more in cases:
        try:
            answer, _, _ = desk.run(*args, take_slot=never, take_quiet_lock=never, **more)
        except AssertionError as e:
            answer = e
        need(answer == 2 and not desk.started, f'{[str(a) for a in args]}: {answer}, should be refused')
        need(everything() == before, f'{[str(a) for a in args]}: refused, but files changed')
    for target in (desk.profile, desk.profile.parent, desk.profile / 'x', desk.profile / 'x/../..',
                   desk.folder / 'elsewhere/../build/profile/x'):
        with mock.patch.object(tool, 'PROFILE', desk.profile):
            try:
                tool.profile_copy(target, None)
                need(False, f'a copy of the profile at {target}')
            except ValueError:
                pass
        need(everything() == before, f'a copy to {target} touched something')
    # Two users in the profile: whose save should be replaced?
    desk.put(desk.profile / 'save/second/slot', 'x')
    desk.before = files(desk.profile), files(desk.saves)
    answer, _, _ = desk.run(desk.folder / 'build/v1', '--seconds', '1', '--save', 'in a cave')
    need('one user' in str(answer) and not desk.started and not (desk.folder / 'build/v1/prof-run').exists(), f'two users: {answer}')


def places(desk):
    """The places for runs, some of them held by another process."""
    locks, quiet = desk.folder / 'slots', desk.folder / 'quiet.lock'
    hold = lambda *names: subprocess.Popen([PYTHON, '-c', HOLDER, str(ROOT / 'tools'), *map(str, names)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    with mock.patch.object(tool, 'LOCKS', locks), mock.patch.object(tool, 'QUIET_LOCK', quiet), mock.patch.object(tool, 'MAX_RUNS', 2):
        other = hold(quiet, locks / 'slot0.lock')
        need(other.stdout.readline() == 'ok\n', 'another process gets no lock')
        need(tool.lock_file(quiet) is None, 'one lock, two holders')
        mine = tool.take_slot()                # the second place is free
        need(Path(mine.name).name == 'slot1.lock', f'takes {mine.name}')
        naps = []

        def leave():                           # the other process dies without letting go of anything
            if len(naps) == 3:
                other.kill()
                other.wait()
            if len(naps) > 100:
                raise TimeoutError
        said = io.StringIO()
        with mock.patch.object(tool, 'time', FastClock(naps, leave)), contextlib.redirect_stdout(said):
            try:
                slot = tool.take_slot()
                need(len(naps) >= 3 and Path(slot.name).name == 'slot0.lock', f'a third run of two, after {len(naps)} naps')
                slot.close()
            except TimeoutError:
                need(False, 'the place of a dead process stays taken')
            other, naps[:] = hold(quiet), []
            other.stdout.readline()
            try:
                held = tool.take_quiet_lock(Path('my build'))
                need(said.getvalue().count('waits for pid 1, build somewhere') == 1, f'waits and says {said.getvalue()!r}')
                need(quiet.read_text() == f'pid {os.getpid()}, build my build', f'the lock says {quiet.read_text()!r}')
                need(tool.lock_file(quiet) is None, 'the quiet lock is not held')
                held.close()
            except TimeoutError:
                need(False, 'the quiet lock of a dead process stays taken')
        mine.close()
        again = tool.lock_file(locks / 'slot1.lock')
        need(again is not None, 'a closed lock is not free')
        again.close()
    for pipe in (other.stdin, other.stdout):
        pipe.close()
    need(tool.count(Path(PYTHON).name.lower()) >= 1 and tool.count('no-such-program.exe') == 0, f'counts {tool.count(Path(PYTHON).name.lower())} of this Python')


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--runs', type=int, default=16)
    ap.add_argument('--seed', type=int, default=1)
    a = ap.parse_args()
    with tempfile.TemporaryDirectory(prefix='run-game-', ignore_cleanup_errors=True) as folder:
        desk = Desk(Path(folder).resolve())
        r = random.Random(a.seed)
        for _ in range(a.runs):
            ordinary(desk, r)
        stops(desk)
        places(desk)
        refused(desk)
    print(f'run_game_test: {a.runs} ordinary runs, {len(wrong)} wrong')
    return 1 if wrong else 0


if __name__ == '__main__':
    sys.exit(main())
