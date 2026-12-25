"""The count of play time (runtime/playtime.c): that it counts what it should, and never loses a player's number.

    python tests/playtime_test.py --cc path/to/clang

Players start, play and end the game at random (playtime_test.c does it, with the real platform layer). Between two runs
somebody writes something into playtime.txt, removes it, or puts a folder in its place; while the game runs, files fail or
another program holds them. A model in this file says after every step what the menu must show and what every file must
hold.
"""
import argparse
import concurrent.futures
import os
from pathlib import Path
import random
import re
import shutil
import subprocess
import tempfile

import platform_layer

CENTURY = 100 * 365 * 24 * 3600
GOOD = re.compile(rb'(?:\xef\xbb\xbf)?total_seconds[ \t]+([0-9]+)\r?\n?')


def meaning(text):
    """The seconds a playtime.txt gives; None: damaged."""
    good = GOOD.fullmatch(text)
    return int(good[1]) if good and int(good[1]) <= CENTURY else None


def some_text(r):
    """What an editor, a crash or a player may leave in the file: often right, or wrong in one place."""
    number = r.choice([b'0', b'42', b'00042', b'%d' % r.randrange(10 ** 7), b'%d' % CENTURY, b'%d' % (CENTURY + 1), b'',
                       b'-1', b'+5', b'-0', b'twelve', b'1.5', b'0x10', b'9' * 20, b'18446744073709551616',
                       b'18446744073709551658', b'-18446744073709551615', b'0' * 40 + b'7'])
    parts = [r.choice([b'', b'', b'\xef\xbb\xbf']), b'total_seconds', r.choice([b' ', b'\t', b' \t  ']), number,
             r.choice([b'\n', b'\r\n', b'\r', b''])]
    kind = r.randrange(9)
    if kind == 0:
        parts[r.randrange(5)] = r.choice([b'', b' ', b'\n', b'\0', b'\xef\xbb', b'\xff\xfe', b'Total_seconds', b'seconds',
                                          b'total_second', b'total_seconds_', b'\n\n', b'\n\r', b' \n'])
    elif kind == 1:
        parts.insert(r.randrange(6), r.choice([b' ', b'x', b'\0', b'\n', b'\xef\xbb\xbf', b'extra', b'total_seconds 3\n']))
    elif kind == 2:
        parts.append(r.choice([b'\n', b'\r', b'\r\n', b' ', b'\0', b'\n\n', b'0']))
    elif kind == 3:
        return r.choice([b'', b'\0', b'\n', b'\xef\xbb\xbf', b'total_seconds', b'\0' * 17, b'x' * 70000, b'total_seconds 1'])
    return b''.join(parts)


class Player:
    def __init__(self, exe, folder, seed):
        self.r = random.Random(seed)
        self.folder = folder
        self.file, self.copy = folder / 'playtime.txt', folder / 'playtime.txt.bad'
        self.on_disk = {}              # what each file must hold; a folder is None
        self.log = []
        self.game = subprocess.Popen([str(exe)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding='utf-8')
        self.fail = 'none'
        self.held = None
        self.known = self.counts = False
        self.before = self.now = 0     # ms

    def put(self, path, content):
        """Somebody other than the game changes a file; None: a folder; '': nothing there."""
        if path.is_dir():
            path.rmdir()
        path.unlink(missing_ok=True)
        self.on_disk.pop(path.name, None)
        if content is None:
            path.mkdir()
        elif content != '':
            path.write_bytes(content)
        if content != '':
            self.on_disk[path.name] = content
        self.log.append(f'{path.name} := {content if content is None else content[:60]!r}')

    def tell(self, line):
        self.log.append(line)
        self.game.stdin.write(line + '\n')
        self.game.stdin.flush()
        got = self.game.stdout.readline().split()
        assert got, f'the program ended with {self.game.wait()}'
        return [int(x) for x in got]

    def writable(self, path):
        return self.fail != 'write' and self.held != path and self.on_disk.get(path.name, b'') is not None

    def write_total(self):
        """The game writes the total, if that says anything new."""
        total = (self.before + self.now) // 1000
        if self.known and total != self.written and self.writable(self.file):
            self.on_disk[self.file.name] = b'total_seconds %d\n' % total
            self.written = total

    def compare(self, got, not_counted=None):
        total, session = (self.before + self.now) // 1000, self.now // 1000
        assert got[0] == self.known and got[1] == self.counts, f'known, counting: {got[:2]}'
        assert not self.known or got[3:] == [total, session], f'shows {got[3:]}, not {[total, session]}'
        assert not_counted is None or got[2] == not_counted, 'the log does not say that nothing is counted' if not_counted \
            else 'the log says that nothing is counted'
        if self.held:
            return
        there = {p.name: None if p.is_dir() else p.read_bytes() for p in self.folder.iterdir()}
        assert there == self.on_disk, f'the files hold {there}, not {self.on_disk}'

    def start(self, profile=None, scripted=0):
        self.known, self.before, self.now, self.written = False, 0, 0, 0
        found = self.on_disk.get(self.file.name, b'')
        exists = self.file.name in self.on_disk
        if profile is None:
            profile = self.folder.as_posix()
            if self.fail == 'open' or self.held == self.file or (exists and found is None and platform_layer.WIN):
                pass                                    # it is there and cannot be read
            elif not exists or found is None:           # Linux: the platform layer opens files only, a folder is none
                self.known = True
            elif self.fail == 'read' and found:
                pass
            elif meaning(found) is not None:
                self.known = True
                self.written = meaning(found)
                self.before = self.written * 1000
            elif self.writable(self.copy):
                self.known = True
                self.on_disk[self.copy.name] = found
        self.counts = self.known and not scripted and self.fail != 'thread'
        self.since_write = 0
        self.compare(self.tell(f'start {scripted} {profile}'), not self.counts)

    def play(self):
        r = self.r
        ms = r.choice([1000, 1000, 1001, 1015, 1000, 1999, 2000, 2001, 5000, 29999, 30000, 8 * 3600 * 1000])
        frames, focus = r.choice([0, 1, 30, 60]), r.random() < .8
        if self.counts:
            if frames and focus:
                self.now += min(ms, 2000)
            self.since_write += ms
            if self.since_write >= 30000:
                self.since_write = 0
                self.write_total()
        self.compare(self.tell(f'play {ms} {frames} {int(focus)}'))

    def step(self):
        r, kind = self.r, self.r.random()
        if kind < .22:
            what = r.random()
            if what < .5:
                self.put(self.file, some_text(r))
            elif what < .6:
                self.put(self.file, '')
            elif what < .66:
                self.put(self.file, None)
            if r.random() < .3:
                self.put(self.copy, r.choice([None, '', b'an older one']))
            if r.random() < .3:
                self.set_fail(r.choice(['open', 'read', 'write', 'thread']))
            if platform_layer.WIN and r.random() < .15:
                held = r.choice([self.file, self.copy])
                if self.on_disk.get(held.name) is not None:
                    self.tell(f'hold {held.as_posix()}')
                    self.held = held
            unknown = r.random() < .06
            self.start(r.choice(['(none)', '', 'x' * 1100, 'y' * 5000]) if unknown else None, r.choice([0, 0, 0, 0, 1, 30]))
            for _ in range(r.choice([0, 0, 1, 40])):    # sometimes the trouble lasts into the game
                self.play()
            if self.held:
                self.tell('let')
                self.held = None
            if self.fail != 'none' and r.random() < .7:
                self.set_fail('none')
        elif kind < .3:
            self.write_total()
            self.compare(self.tell('save'))
        elif kind < .34:
            self.set_fail(r.choice(['none', 'write']))
        else:
            self.play()

    def set_fail(self, what):
        self.fail = what
        self.tell(f'fail {what}')


def one(exe, folder, seed, steps):
    folder = folder / f'pläyer {seed}'
    folder.mkdir()
    player = Player(exe, folder, seed)
    try:
        player.start()
        for _ in range(steps):
            player.step()
    except AssertionError as error:
        return f'player {seed}: {error}\n  ' + '\n  '.join(player.log[-8:])
    finally:
        player.game.stdin.close()
        player.game.wait(timeout=20)
        player.game.stdout.close()
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--cc', default=shutil.which('clang') or r'C:\msys64\ucrt64\bin\clang.exe')
    parser.add_argument('--players', type=int, default=32)
    parser.add_argument('--steps', type=int, default=180)
    parser.add_argument('--seed', type=int, default=1)
    args = parser.parse_args()
    # The model's own idea of the text, on what matters most
    assert [meaning(t) for t in (b'total_seconds 42\r', b'total_seconds42', b'\xef\xbb\xbftotal_seconds\t7\n',
                                 b'total_seconds 4\n\n')] == [42, None, 7, None]
    with tempfile.TemporaryDirectory(prefix='totk-playtime-') as temp:
        temp = Path(temp)
        exe = platform_layer.build(args.cc, Path(__file__).with_suffix('.c'), temp)
        with concurrent.futures.ThreadPoolExecutor(min(8, os.cpu_count() or 1)) as pool:
            wrong = [w for w in pool.map(lambda s: one(exe, temp, s, args.steps), range(args.seed, args.seed + args.players)) if w]
        probe = subprocess.run([str(exe)], input='probe\n', capture_output=True, text=True, encoding='utf-8')
        if not probe.stdout.startswith('0 '):
            wrong.append('--probe-playtime fails: ' + probe.stderr)
    print('\n'.join(wrong[:5]))
    print(f'{args.players} players, {args.steps} steps each: {len(wrong)} wrong')
    raise SystemExit(bool(wrong))


if __name__ == '__main__':
    main()
