"""tools/perf_summary.py and tools/ab_summary.py on the logs of made-up runs.

    python tests/log_reports_test.py [--runs N] [--seed S]

A run is a list of windows whose figures this test makes up and keeps. Its log is printed with the format strings found
in the runtime's own source (perf.c, kernel.c, vk_memory.c), so a changed log line that the tools no longer understand
fails here. What the tools then say has to agree with the figures, to the digits the log carries. Between the lines
stands what else a log holds; some logs lack the fields that older builds did not write. Standard library only.
"""
import argparse
import contextlib
import io
import random
import re
import sys
import tempfile
from collections import Counter
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import ab_summary  # noqa: E402
import perf_summary  # noqa: E402

STATES = 'run', 'core', 'host', 'sleep', 'sync', 'cv', 'lock', 'addr'
CENSUS = ('eager', 'lazy', 'first', 'pool_calls', 'pool_mib', 'buf_calls', 'buf_mib')
NOISE = ('gfx: frame 1700: something else', 'perf: replay command buffer parts per submission 1.50', 'plain words',
         'perf: thread cycle clock calibrated: 3.000 cycles per ns', 'sched:   0x12 wake to run avg 1.0 us', '',
         'frametime:   worst frame 110: 174.1 ms; shader translation 0.0', 'perf: slow frame 1700: 80.0 ms; blocked')


class Formats:
    """The format strings of a C file; [start] is the only one that begins so, ready for Python's %."""

    def __init__(self, file):
        source = re.sub(r'^\s*//.*', '', (ROOT / 'runtime' / file).read_text(encoding='utf-8'), flags=re.M)
        literal = r'"(?:[^"\\\n]|\\.)*"'
        self.file, self.all = file, []
        for run in re.findall(rf'{literal}(?:\s*{literal})*', source):
            text = ''.join(part[1:-1] for part in re.findall(literal, run)).replace('\\"', '"')
            self.all.append(re.sub(r'(%#?(?:\.\d+)?)l+(?=[dux])', r'\1', text))

    def __getitem__(self, start):
        found = {text for text in self.all if text.startswith(start)}
        assert len(found) == 1, f'runtime/{self.file} has {len(found)} format strings that begin with {start!r}'
        return found.pop()


PERF, KERNEL, MEMORY = Formats('perf.c'), Formats('kernel.c'), Formats('vk_memory.c')
wrong = []


def need(ok, what):
    if not ok:
        wrong.append(what)


def close(got, true, step=0.0, share=0.0):
    """Equal but for the rounding of a figure to `step`, and a share of it."""
    return abs(got - true) <= 0.51 * step + share * abs(true) + 1e-9


def figures(text):
    return [float(x) for x in re.findall(r'(?<![\w.])[-+]?\d+(?:\.\d+)?', text)]


# ---- making a run and its log

def make_window(r, frame, frames):
    longest = r.uniform(5, 90)
    w = {'frame': frame, 'frames': frames, 'ms': r.uniform(4, 45), 'world': r.uniform(0, 400), 'in_b': 0}
    w.update(longest=w['ms'] + longest, replay=r.choice([0, r.uniform(0.5, 9)]), main=r.uniform(1, 20), workers=r.uniform(1, 20),
             shares=[r.randrange(101) for _ in range(7)])
    w['gpu'] = r.uniform(1, 40) if r.random() < 0.7 else None
    w['vram'] = (r.randrange(1000, 9000), r.randrange(6000, 12000)) if r.random() < 0.7 else None
    w['waits'], w['ram'] = (r.uniform(0, 5), r.uniform(0, 5)), (r.randrange(500, 9000), r.randrange(500, 9000))
    w['bound'] = r.choice(['gpu', 'cpu', 'pace'])
    return w


def window_line(w, old=False):
    line = PERF['perf: frame %u: interval avg'] % (w['frame'], w['ms'], w['longest'], 1000 / w['ms'], *w['shares'])
    line += PERF['; pipelines built in background'] % ((7,) * 7) + PERF['; slowest frame: xlate'] % ((3,) * 7)
    if not old:
        line += PERF['; render busy avg'] % (1, w['replay'], w['in_b'], w['frames'], w['world'], w['main'], w['workers'])
        line += PERF['; per frame: draws'] % ((9,) * 5)
    return line


def gpu_line(w):
    line = PERF['perf: frame %u: gpu avg '] % w['frame']
    line += PERF['%.2f ms (%u parts timed'] % (w['gpu'], 12, 3) if w['gpu'] is not None else 'n/a'
    line += PERF['; fence wait per frame'] % w['waits']
    line += PERF['%.0f of %.0f MiB'] % (*w['vram'], '') if w['vram'] else 'n/a'
    return line + PERF['; ram working set'] % (*w['ram'], w['bound'])


def make_threads(r):
    return [{'render': i == 1, 'handle': 0x10 + i, 'prio': r.randrange(-2, 60), 'mask': 1 << i,
             'states': [r.randrange(101) for _ in STATES], 'cpu': r.randrange(101), 'blocks': r.randrange(900),
             'preempted': r.randrange(90)} for i in range(3)]


def sched_lines(frame, threads):
    yield KERNEL['sched: frame %u'] % (frame, *(1,) * 11, '')
    for t in threads:
        states = ''.join(KERNEL[' %s %.0f%%'] % pair for pair in zip(STATES, t['states']))
        yield KERNEL['sched: %s%#x p%d'] % ('render ' if t['render'] else '', t['handle'], t['prio'], t['mask'], states, t['cpu'],
                                            t['blocks'], t['preempted'], 'main')
    yield KERNEL['sched: %s wait %d'] % ('main', 2, 'cv', '', 0x1234, ', woken by 0x11', 12.5)


def make_census(r, frame):
    three = lambda top: [round(r.uniform(0, top), 1) for _ in range(3)]
    whole = lambda top: [r.randrange(top) for _ in range(3)]
    return {'frame': frame, 'frames': r.randrange(3, 40), 'submits': r.uniform(1, 6), 'submit': (r.uniform(0, 2), r.uniform(2, 9)),
            'pools': [whole(50), three(900), whole(80), three(1500)], 'untracked': r.uniform(0, 50), 'cost': (r.uniform(1, 30), r.random()),
            **{name: three(9) for name in CENSUS}}


def census_lines(r, c):
    c['kib'] = [[r.randrange(4000) for _ in range(3)] for _ in range(c['frames'])]
    yield MEMORY['mem: dirty frame %u'] % (c['frame'], c['frames'], c['submits'], *(v for name in CENSUS for v in c[name]), *c['submit'],
                                           *(v for four in c['pools'] for v in four), c['untracked'], *c['cost'])
    yield MEMORY['mem: dirty frames KiB'] + ''.join(MEMORY[' %u/%u/%u'] % tuple(k) for k in c['kib'])


def written(r, lines):
    """The lines as a log has them: some with the runtime's tag in front, others in between."""
    out = []
    for line in lines:
        out += r.sample(NOISE, r.choice([0, 0, 1, 2]))
        out.append(r.choice(['', '[host] ']) + line if not line.startswith('run_game') else line)
    return '\n'.join(out) + '\n'


def ask(tool, *args):
    out, code = io.StringIO(), 0
    with mock.patch.object(sys, 'argv', [tool.__name__, *map(str, args)]), contextlib.redirect_stdout(out), \
            contextlib.redirect_stderr(io.StringIO()):
        try:
            code = tool.main() or 0
        except SystemExit as stop:
            code = stop.code
    return code, out.getvalue().splitlines()


# ---- the summary of one log

def summary(r, folder):
    old, lines, windows, timed, censuses, sched = r.random() < 0.2, [], [], [], [], {}
    texts = ['run_game: others running before: totk.exe 0, ninja.exe 0', 'class discrete (chosen; device type 2)']
    lines += [texts[0], 'mem: ' + texts[1]]
    frame = r.randrange(1000, 2000)
    for _ in range(r.randrange(1, 14)):
        frames = r.choice([60, 60, 60, r.randrange(1, 60)])
        frame += frames
        w = make_window(r, frame, frames)
        if r.random() < 0.9:
            windows.append(w)
            lines.append(window_line(w, old))
        if r.random() < 0.8:                   # also without its window: then a full one is assumed
            timed.append((w, frames if windows and windows[-1] is w and not old else 60))
            lines.append(gpu_line(w))
        if r.random() < 0.3:
            sched[frame] = make_threads(r)
            lines += sched_lines(frame, sched[frame])
        if r.random() < 0.3:
            censuses.append(make_census(r, frame))
            lines += census_lines(r, censuses[-1])
    if old:
        for w in windows:
            w['frames'] = 60
    log = folder / 'game.log'
    log.write_text(written(r, lines), encoding='utf-8')
    ends = [w['frame'] for w, _ in timed] + [w['frame'] for w in windows] + [frame]
    first, last = sorted(r.choice(ends) + r.choice([-1, 0, 0, 1]) for _ in range(2)) if r.random() < 0.7 else (0, 10**9)
    code, out = ask(perf_summary, log, first, last)
    need(code == 0, f'exit {code}')
    inside = lambda things: [t for t in things if first < t['frame'] <= last]
    windows, censuses = inside(windows), inside(censuses)
    timed = [(w, n) for w, n in timed if first < w['frame'] <= last]
    need([line for line in out if line in texts] == texts, 'the lines of run_game and of the memory class do not come through')

    # One row for each thing in the range, with its figures in order
    rows = [line for line in out if re.match(r'perf \d+: ', line)]
    need(len(rows) == len(windows), f'{len(rows)} rows for {len(windows)} windows')
    for row, w in zip(rows, windows):
        got = figures(row)
        true = [w['frame'], 1000 / w['ms'], w['longest'], w['shares'][0], w['shares'][3], w['shares'][5]]
        need(len(got) == 6 and all(map(close, got, true, (0, 0.1, 0.01, 0, 0, 0))), f'{row!r} for {true}')
    rows = [line for line in out if re.match(r'  gpu \d+: ', line)]
    need(len(rows) == len(timed), f'{len(rows)} rows for {len(timed)} GPU lines')
    for row, (w, _) in zip(rows, timed):
        true = [w['frame'], w['gpu'], *w['waits'], w['vram'] and w['vram'][0], *w['ram']]
        got = [float(x) if x != 'n/a' else None for x in re.findall(r'n/a|(?<![\w.])\d+(?:\.\d+)?', row)]
        need(len(got) == 7 and all(a is b is None or None not in (a, b) and close(a, b, 0.01) for a, b in zip(got, true))
             and row.endswith(w['bound']), f'{row!r} for {true}')
    threads = [t for f, some in sched.items() if first < f <= last for t in some]
    rows = [line for line in out if re.match(r'    (render )?0x', line)]
    need(len(rows) == len(threads), f'{len(rows)} rows for {len(threads)} threads')
    for row, t in zip(rows, threads):
        shown = dict(re.findall(r'(\w+) (\d+)(?= |$)', row))
        true = dict(zip(STATES, t['states'])) | {'cpu': t['cpu'], 'blk': t['blocks'], 'pre': t['preempted']}
        need({k: int(shown.get(k, -1)) for k in true} == true and row.strip().startswith('render ') == t['render']
             and f"{t['handle']:#x} p{t['prio']} m{t['mask']:x}" in row, f'{row!r} for {t}')
    need(sum('main wait 2: cv on 0x1234, woken by 0x11: 12.5%' in line for line in out) == len(threads) // 3, 'the waits')

    said = {m[1]: line for line in out if (m := re.match(r'SUMMARY (frames|gpu|dirty \w+(?= census)|dirty \w+|mirror)', line))}
    # The rate is all frames over all time. min and max are single windows'.
    need(('frames' in said) == bool(windows), 'the frame summary')
    if windows:
        got = figures(said['frames'].split(': ', 1)[1])
        spent = sum(w['frames'] * w['ms'] for w in windows)
        need(close(got[0], 1000 * sum(w['frames'] for w in windows) / spent, 0.1, 0.005)
             and close(got[1], min(1000 / w['ms'] for w in windows), 0.1) and close(got[2], max(w['longest'] for w in windows), 0.11),
             f'{said["frames"]} for {len(windows)} windows')
        need(f'frames {first}-{last}:' in said['frames'], said['frames'])
    need(('gpu' in said) == bool(timed), 'the GPU summary')
    if timed:
        known = [(w['gpu'], n) for w, n in timed if w['gpu'] is not None]
        busy = re.search(r'gpu mean ([\d.]+) ms', said['gpu'])
        need(bool(busy) == bool(known), said['gpu'])
        if busy:
            need(close(float(busy[1]), sum(ms * n for ms, n in known) / sum(n for _, n in known), 0.01, 0.005), said['gpu'])
        # vram: the most, and of what at that time
        most = max((w['vram'] for w, _ in timed if w['vram']), key=lambda v: v[0], default=None)
        need((f'vram max {most[0]} of {most[1]} MiB' if most else 'vram n/a') in said['gpu'], said['gpu'])
        ram = [max(w['ram'][i] for w, _ in timed) for i in (0, 1)]
        need(f'ram ws max {ram[0]} MiB, private max {ram[1]} MiB' in said['gpu'], said['gpu'])
        counts = Counter(w['bound'] for w, _ in timed)
        need({k: int(n) for k, n in re.findall(r'(gpu|cpu|pace) (\d+)', said['gpu'].partition('bound windows')[2])} == counts, said['gpu'])
    need(any(k.startswith('dirty') for k in said) == bool(censuses), 'the census')
    if censuses:
        census_summary(said, out, censuses)


def census_summary(said, out, censuses):
    frames = sum(c['frames'] for c in censuses)
    mean = lambda value: sum(value(c) * c['frames'] for c in censuses) / frames
    kib = [k for c in censuses for k in c['kib']]

    def spread(what, got95, got_most, values):
        values = [v / 1024 for v in values]
        below, up_to = (sum(v < got95 - 0.0006 for v in values), sum(v <= got95 + 0.0006 for v in values))
        need(below <= 0.95 * len(values) <= up_to and close(got_most, max(values), 0.001), f'{what}: p95 {got95}, max {got_most}')
    for i, pool in enumerate(('cached', 'uncached', 'other')):
        line = said[f'dirty {pool}'].split(': ', 1)[1]
        eager, _, p95, most, lazy, first, pool_calls, pool_mib, buf_calls, buf_mib = figures(line.replace('p95', '95'))
        for name, got, step in (('eager', eager, .001), ('lazy', lazy, .001), ('first', first, .001), ('pool_calls', pool_calls, .1),
                                ('pool_mib', pool_mib, .001), ('buf_calls', buf_calls, .1), ('buf_mib', buf_mib, .001)):
            need(close(got, mean(lambda c: c[name][i]), step), f'dirty {pool} {name}: {got}')
        spread(f'dirty {pool}', p95, most, [k[i] for k in kib])
    line = said['dirty all'].split(': ', 1)[1]
    eager, _, p95, most, submits, submit, submit_most = figures(line.replace('p95', '95'))
    need(close(eager, sum(mean(lambda c: c['eager'][i]) for i in range(3)), .001) and close(submits, mean(lambda c: c['submits']), .02)
         and close(submit, mean(lambda c: c['submit'][0]), .002) and close(submit_most, max(c['submit'][1] for c in censuses), .001), line)
    spread('dirty all', p95, most, [sum(k) for k in kib])
    last = censuses[-1]
    got = figures(said['mirror'].split(' at frame ')[1])
    true = [last['frame'], *(last['pools'][k][i] for i in range(3) for k in range(4)), last['untracked']]
    need(len(got) == len(true) and all(close(a, b, 0.1) for a, b in zip(got, true)),
         f'{said["mirror"]} for {true}')
    cost = figures(next(line for line in out if line.startswith('SUMMARY dirty census cost')).split(': ')[1])
    need(close(cost[0], mean(lambda c: c['cost'][0]), .2) and close(cost[1], mean(lambda c: c['cost'][1]), .002), f'cost {cost}')


# ---- one-minute reports

def periods(r, folder):
    logs, expected = [], []
    report = PERF['frametime: %s: %u frames in'].removeprefix('frametime: ')
    for i in range(r.randrange(1, 4)):
        reports = [report % ('exit' if k == 3 else '60 s', r.randrange(100, 9000), 60, r.uniform(20, 99), r.uniform(10, 50), 3, 2, 1)
                   for k in r.sample(range(4), r.randrange(4))]
        log = folder / f'run {i}.log'
        log.write_text(written(r, [*('frametime: ' + text for text in reports), window_line(make_window(r, 60, 60))]), encoding='utf-8')
        logs.append(log)
        expected += [f'SUMMARY {log}: {text}' for text in reports or ['no frametime reports']]
    code, out = ask(perf_summary, '--frametime', *logs)
    need(code == 0 and out == expected, f'{out} for {expected}')
    need(ask(perf_summary)[0] == 2 and ask(perf_summary, logs[0], '--frametime', logs[0])[0] == 2, 'no log, or both forms: no error')


# ---- the two sides of a switch

METRICS = 'interval', 'replay', 'main', 'workers'


def ab_run(r, path, cost, lift, skip, old):
    """Writes a log where side B costs `cost` more, and the half of the run where `lift` is positive too. Returns the means."""
    lines, sums = [], {'A': [0] * 5, 'B': [0] * 5}
    base = [r.uniform(8, 30), r.choice([0, 0, r.uniform(1, 5)]), r.uniform(3, 9), r.uniform(3, 9)]
    if cost[1]:
        base[1] = r.uniform(6, 9)
    for i in range(r.randrange(8, 20)):
        side = 'AB'[i % 2] if i < 4 else r.choice('AB')
        frames = r.choice([60, r.randrange(2, 60)])
        w = make_window(r, 60 * i, frames)
        kind = r.choice(['', '', '', 'early', 'both']) if i >= 4 else ''
        value = [max(b + (c if side == 'B' else 0) + (lift if side == 'B' else -lift) * (k == 0), 0) * r.uniform(0.8, 1.2) for k, (b, c) in enumerate(zip(base, cost))]
        if kind:
            value = [900, 800, 700, 600]       # a window that must not count
        w.update(ms=value[0], replay=value[1], main=value[2], workers=value[3], in_b=frames if side == 'B' else 0,
                 world=r.uniform(0, skip - 0.1) if kind == 'early' else r.uniform(skip, 300))
        if kind == 'both':
            w['in_b'] = r.randrange(1, frames)
        line = window_line(w)
        lines.append(line.split('; main avg')[0] if old else line)
        if not kind:
            for k, v in enumerate((*value, 1)):
                sums[side][k] += v * frames
    path.write_text(written(r, lines), encoding='utf-8')
    return {side: [v / s[4] for v in s[:4]] for side, s in sums.items()}


def sides(r, folder):
    skip, old = r.choice([10, 25]), r.random() < 0.3
    more = ['--skip', skip] if skip != 10 else []
    cost = [r.uniform(-4, 4), r.choice([0, r.uniform(-5, 5)]), r.uniform(-2, 2), r.uniform(-2, 2)]
    logs = [folder / f'{i}.log' for i in range(2 * r.randrange(1, 4))]
    means = [ab_run(r, log, cost, r.uniform(-3, 3) * (-1) ** i, skip, old) for i, log in enumerate(logs)]
    deltas = [[b - a for a, b in zip(m['A'], m['B'])] for m in means]

    code, out = ask(ab_summary, logs[0], *more)
    said = '\n'.join(out)
    m = re.search(r'B - A: interval ([-+.\d]+) ms \(([-+.\d]+)%\), replay ([-+.\d]+) ms \((?:([-+.\d]+)%|n/a: A is zero)\)', said)
    need(code == 0 and m, f'exit {code}: {said}')
    if m:
        a = means[0]['A']
        percent = lambda k: 0.06 + 2 / a[k]        # what the rounding of the times in the log does to a percentage
        need(close(float(m[1]), deltas[0][0], 0.04) and abs(float(m[2]) - 100 * deltas[0][0] / a[0]) < percent(0), said)
        need(close(float(m[3]), deltas[0][1], 0.04) and (m[4] is None) == (a[1] == 0)
             and (m[4] is None or abs(float(m[4]) - 100 * deltas[0][1] / a[1]) < percent(1)), said)
    m = re.search(r'main ([-+.\d]+) ms, workers ([-+.\d]+) ms', said)
    need(bool(m) != old and (old or close(float(m[1]), deltas[0][2], 0.04) and close(float(m[2]), deltas[0][3], 0.04)), said)

    code, out = ask(ab_summary, *logs, *more)
    need(code == 0 and f'pairs: {len(logs) // 2} ' in '\n'.join(out) and [line for line in out if line.startswith('== ')] == [f'== {log}' for log in logs],
         f'exit {code}: {out}')
    for k, metric in enumerate(METRICS):
        line = next((line for line in out if re.match(rf'B - A {metric} *: ', line)), None)
        need((line is None) == (old and k > 1), f'{metric}: {line}')
        if not line:
            continue
        pairs = [(deltas[i][k], deltas[i + 1][k]) for i in range(0, len(logs), 2)]
        effect = [(x + y) / 2 for x, y in pairs]
        got = figures(line.split(': ', 1)[1])
        true = [sum(effect) / len(effect), *effect, sum(x - y for x, y in pairs) / 2 / len(pairs)]
        need(len(got) == len(true) and all(close(x, y, 0.04) for x, y in zip(got, true)), f'{line} for {true}')
        if min(map(abs, effect)) > 0.03 or not any(m[side][k] for m in means for side in 'AB'):
            resolved = all(e > 0 for e in effect) or all(e < 0 for e in effect)
            need(line.endswith('not resolved') != resolved, f'{line} for {effect}')

    # Logs that cannot be compared
    one = folder / 'one side.log'
    one.write_text(''.join(window_line({**make_window(r, 60, 60), 'world': 50.0}) + '\n' for _ in range(3)), encoding='utf-8')
    code, out = ask(ab_summary, one)
    need(code == 1 and 'no whole A and B windows' in out[0], f'one side only: exit {code}, {out}')
    for some in ([logs[0], one], [logs[0], logs[1], logs[0]]):
        code, out = ask(ab_summary, *some, *more)
        need(code == 1 and 'even number' in out[-1], f'{len(some)} logs: exit {code}, {out[-1]}')


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--runs', type=int, default=120)
    ap.add_argument('--seed', type=int, default=1)
    a = ap.parse_args()
    for i in range(a.runs):
        r = random.Random(f'{a.seed} {i}')
        for part in (summary, periods, sides):
            before = len(wrong)
            with tempfile.TemporaryDirectory() as folder:
                part(r, Path(folder))
            for what in wrong[before:][:3]:
                if len(wrong) < 40:
                    print(f'run {i}, {part.__name__}: {what}')
    print(f'log_reports_test: {a.runs} runs, {len(wrong)} wrong')
    return 1 if wrong else 0


if __name__ == '__main__':
    sys.exit(main())
