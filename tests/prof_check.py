"""The sampling profiler (runtime/prof_win.c, prof_tally.c): its counters against made-up samples, and whole profiles of a
small process whose threads do known things, read back with tools/prof_report.py.

    python tests/prof_check.py --cc clang [--old FOLDER] [--mutants]

--old FOLDER: an older runtime/ with prof_win.c; the same process is profiled with it and the shares are printed side by side.
--mutants: plants faults in the counters and the profiler and expects each to be noticed. Windows only but for the counters.
"""
import argparse
import collections
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RT = ROOT / 'runtime'
sys.path.insert(0, str(ROOT / 'tools'))
import prof_report  # noqa: E402

WIN = os.name == 'nt'
RUNS = {
    'plain': {},
    'chains': {'TOTK_PROFILE_CHAINS': '1'},
    'frames': {'TOTK_PROFILE_CHAINS': '0', 'TOTK_PROFILE_FRAMES': '30-50'},
    'world': {'TOTK_PROFILE_FRAMES': 'w0.3-0.6'},
    'render': {'TOTK_PROFILE_RENDER': '1'},
    'slow': {'TOTK_PROFILE_SLOW': '60'},
}
MUTANTS = [   # file, text, fault, and the run that must notice it (none: the counters' own test)
    ('prof_tally.c', 'c->pc == pc && c->tid == tid', 'c->pc == pc'),
    ('prof_tally.c', 'pcs.n == pcs.room', 'pcs.n + 9 == pcs.room'),
    ('prof_tally.c', 'chains.used += depth;', 'chains.used += depth - 1;'),
    ('prof_tally.c', 'trail.tail += TRAIL_HEAD +', 'trail.tail += 2 * TRAIL_HEAD +'),
    ('prof_win.c', 'samples++, s->n++', 'samples++, s->n += 2', 'plain'),
    ('prof_win.c', 'if (*regs[i] - real < n)', 'if (!depth && *regs[i] - real < n)', 'chains'),
    ('prof_win.c', 'if (s->h || s->n) fprintf(f, "thread', 'if (s->h) fprintf(f, "thread', 'plain'),
    ('prof_win.c', 'f < opt.frame_hi', 'f < opt.frame_hi + 90', 'frames'),
    ('prof_win.c', 'if (opt.only_render && s->tid != prof_render_tid) continue;', '', 'render'),
    ('prof_win.c', 'op[1] == 0x05', 'op[1] == 0x06', 'plain'),
    ('prof_win.c', 'interval < opt.slow_ns', 'interval < 9 * opt.slow_ns', 'slow'),
]


class Wrong(Exception):
    pass


class Late(Wrong):
    """A time or an amount is off, which a busy PC can cause too: worth another run."""


def need(ok, what, kind=Wrong):
    if not ok:
        raise kind(what)


def build(cc, folder, sources, flags):
    folder.mkdir(parents=True, exist_ok=True)
    exe = folder / 'check.exe'
    cmd = [cc, '-std=gnu17', '-O1', '-Wall', '-march=x86-64-v3', *flags, '-I', str(RT), *map(str, sources), '-o', str(exe)]
    if WIN:
        cmd += ['-D_WIN32_WINNT=0x0A00', '-lpsapi']
    run = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
    if run.returncode:
        raise RuntimeError(run.stderr[:3000])
    return exe


def check_tally(exe):
    try:
        out = subprocess.run([str(exe)], capture_output=True, text=True, timeout=10, check=True).stdout
    except (subprocess.TimeoutExpired, subprocess.CalledProcessError) as e:
        raise Wrong(f'the counters end badly: {type(e).__name__}') from None
    pcs, chains, rips, stacks, given, trail = collections.Counter(), collections.Counter(), {}, {}, [], []
    for line in out.splitlines():
        kind, *p = line.split()
        if kind == 'pc':
            key = (p[0], p[1])
            need((p[2] == '1') == (key in pcs or len(pcs) < 300), 'an address dropped or kept wrongly')
            if p[2] == '1':
                pcs[key] += 1
        elif kind == 'chain':
            key = tuple(p[1:])
            need((p[0] == '1') == (key in chains or len(chains) < 60), 'a chain dropped or kept wrongly')
            if p[0] == '1':
                chains[key] += 1
            given.append(p[1:])
        elif kind == 'rip':
            rips[p[0], p[2]] = int(p[1])
        elif kind == 'stack':
            stacks[tuple(p[1:])] = int(p[0])
        elif kind == 'trail':
            trail.append(p)
    need(rips == dict(pcs) and list(rips.values()) == sorted(rips.values(), reverse=True), 'the rip lines')
    need(stacks == dict(chains) and list(stacks.values()) == sorted(stacks.values(), reverse=True), 'the stack lines')
    words, first = 0, len(given)
    while first and words + 4 + len(given[first - 1]) <= 500:
        first -= 1
        words += 4 + len(given[first])
    need(len(trail) == len(given) - first, 'the length of the trail')
    for i, t in enumerate(trail, first):
        need([int(x) for x in t[:3]] == [i, 2 * i, 3 * i] and t[4:] == given[i], 'the trail')


def load(path):
    """What tools/prof_report.py reads from a profile, by the names of its lines."""
    p = prof_report.Profile(path)
    return {**p.count, 'threads': p.threads, 'tinfo': p.roles, 'stacks': p.chains, 'rips': [(a, n) for a, n, _ in p.addresses],
            'rip_threads': [row for row in p.addresses if row[2] is not None]}


def run_all(exe, folder, names):
    """name -> (what the process said, its profile, the slow files), all runs at once: they mostly wait."""
    def one(name):
        folder.mkdir(parents=True, exist_ok=True)
        path = folder / f'{name}.txt'
        env = {k: v for k, v in os.environ.items() if not k.startswith('TOTK_PROFILE')}
        said = subprocess.run([str(exe)], env={**env, 'TOTK_PROFILE': str(path), **RUNS[name]}, capture_output=True, text=True,
                              timeout=60)
        if said.returncode:
            raise Wrong(f'the process ended with {said.returncode}: {said.stdout[-300:]}')
        return name, (said.stdout, load(path), sorted(folder.glob(f'{name}.txt.f*')))
    with ThreadPoolExecutor(3) as pool:
        return dict(pool.map(one, names))


def facts(said):
    at = {p[1]: int(p[2], 16) for p in map(str.split, said.splitlines()) if p and p[0] == 'at'}
    tid = {p[1]: int(p[2]) for p in map(str.split, said.splitlines()) if p and p[0] == 'tid'}
    return at, tid


def share_in(prof, tid, lo):
    """Of the thread's samples, those in the function that begins at lo (they are short: 512 bytes)."""
    mine = [(r, n) for r, n, t in prof['rip_threads'] if t == tid]
    return sum(n for r, n in mine if lo <= r < lo + 512) / max(sum(n for _, n in mine), 1)


def deepest_with(prof, lo):
    return max((sum(lo <= r < lo + 512 for r in chain) for _, chain in prof['stacks']), default=0)


def check_run(name, said, prof, slow):
    at, tid = facts(said)
    n = {t: c for t, c, _ in prof['threads']}
    role = {t: v[0] for t, v in prof['tinfo'].items()}
    need(prof['samples'] == sum(n.values()), 'thread lines add up to the samples')
    need(prof['samples'] == prof['dropped'] + sum(c for _, c in prof['rips']), 'rip lines add up to the samples')
    need(prof['ticks'] > 10 and prof['window_ns'] > 0 and prof['window_tsc'] > 0, 'the window', Late)
    need(role.get(tid['worker']) == 'main' and role.get(tid['render']) == 'render' and role.get(tid['waiter']) == 'guest', 'roles')
    if name in ('chains', 'render', 'slow'):
        need(sum(c for c, _ in prof['stacks']) + prof['chainless'] + prof['stacks_dropped'] == prof['samples'], 'stack lines add up')
    else:
        need(not prof['stacks'], 'no chains unless asked for')
    if name == 'render':
        need(set(t for t, c in n.items() if c) == {tid['render']}, 'only the render thread')
        return
    need(share_in(prof, tid['worker'], at['leaf_work']) > .5, 'the worker works in leaf_work', Late)
    cycles = {t: v[3] - v[2] for t, v in prof['tinfo'].items()}
    need(cycles[tid['worker']] > .5 * prof['window_tsc'] and cycles[tid['waiter']] < .01 * prof['window_tsc'], 'the cycles', Late)
    if name != 'slow':
        w = prof['tinfo'][tid['waiter']]
        need(n[tid['waiter']] and w[1] == n[tid['waiter']], 'a waiting thread is after a syscall')
    if name in ('plain', 'chains'):
        need(n.get(tid['brief'], 0) > 20, 'a thread that ended keeps its line', Late)
    if name in ('chains', 'slow'):
        need(deepest_with(prof, at['based_frame']) >= 9, 'chains through frames based on rbp')
    if name == 'frames':
        # A round on a busy PC can take longer than a few frames: the window may open or close late
        need(5 <= prof['window_frames'] <= 30, 'the frames of the window', Late)
    if name == 'world':
        need(2.4e8 < prof['window_ns'] < 3.6e8, 'the seconds of the window', Late)
    if name == 'slow':
        need([p.name for p in slow] == ['slow.txt.f60'], 'one file for the one slow frame', Late)
        text = [x.split() for x in slow[0].read_text().splitlines()]
        head = {x[0]: x[1:] for x in text[:5]}
        need(head['frame'][0] == '60' and 85 < float(head['frame'][2]) < 200, 'the slow frame and its length', Late)
        need(text[4] == ['main', str(tid['worker']), 'render', str(tid['render']), 'replay', '0'], 'the threads of the slow file')
        plain = [x[2:] for x in text if x[0] == 'stack']
        timed = [x for x in text if x[0] == 'tstack']
        need(plain and plain == [x[3:] for x in timed], 'stack and tstack lines are the same samples')
        times = [float(x[2]) for x in timed]
        need(times == sorted(times) and 0 <= times[0] < 10 and times[-1] < 20 + float(head['frame'][2]) + 1, 'the times', Late)
        # The slow frame is the work of 90 ms that began about 20 ms into the window
        render = [x for x in timed if int(x[1]) == tid['render'] and 25 < float(x[2]) < 105]
        busy = [x for x in render if any(at['slow_work'] <= int(r, 16) < at['slow_work'] + 512 for r in x[3:])]
        need(len(busy) > .8 * len(render), 'the render thread was in slow_work', Late)
    else:
        need(not slow, 'no slow files unless asked for')


def check_runs(exe, folder, names, tries=4):
    """Checks the runs; one that came late runs again, alone."""
    late = []
    for name, r in run_all(exe, folder / str(tries), names).items():
        try:
            check_run(name, *r)
        except Late as e:
            late.append((name, e))
        except Wrong as e:
            raise Wrong(f'{name}: {e}') from None
    for name, e in late:
        if tries == 1:
            raise Wrong(f'{name}: {e}')
        print(f'  {name}: {e}; again', file=sys.stderr)
        check_runs(exe, folder, [name], tries - 1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', required=True)
    ap.add_argument('--old', type=Path)
    ap.add_argument('--mutants', action='store_true')
    a = ap.parse_args()
    harness = ROOT / 'tests/prof_check.c'

    def tally(folder, rt=lambda name: RT / name):
        return build(a.cc, folder / 'tally', [harness, rt('prof_tally.c')], ['-DTALLY'])

    def whole(folder, rt=lambda name: RT / name):
        return build(a.cc, folder / 'run', [harness, rt('prof_win.c'), rt('prof_tally.c')], [])

    failed = 0
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        new = whole(t / 'new') if WIN else None
        try:
            check_tally(tally(t / 'new'))
            if WIN:
                check_runs(new, t / 'out', RUNS)
            print('counters and profiles: ok')
        except Wrong as e:
            print(f'counters and profiles: WRONG, {e}')
            failed += 1
        if a.old and WIN:
            old = build(a.cc, t / 'old', [harness, a.old / 'prof_win.c'], ['-I', str(a.old)])
            sides = [(run_all(exe, t / sub, RUNS)) for exe, sub in ((old, 'old-out'), (new, 'out'))]
            for name in RUNS:
                try:
                    check_run(name, *sides[0][name])
                    print(f'old code, {name}: passes too')
                except Wrong as e:
                    print(f'old code, {name}: fails: {e}')
                for side, label in zip(sides, ('old', 'new')):
                    said, prof, _ = side[name]
                    at, tid = facts(said)
                    m = {x: c for x, c, _ in prof['threads']}
                    print(f'  {label}', ' '.join(f'{w} {m.get(tid[w], 0):5d}' for w in ('worker', 'waiter', 'render', 'brief')),
                          f'  leaf_work {share_in(prof, tid["worker"], at["leaf_work"]):.2f}'
                          f'  deepest {deepest_with(prof, at["based_frame"])}')
        if a.mutants:
            def plant(job):
                i, (name, before, after, *runs) = job
                text = (RT / name).read_text(encoding='utf-8')
                assert text.count(before) == 1, before
                if name != 'prof_tally.c' and not WIN:
                    return i, 'not here'
                sub = t / f'm{i}'
                sub.mkdir()
                (sub / name).write_text(text.replace(before, after), encoding='utf-8')
                try:
                    rt = lambda f: sub / f if f == name else RT / f
                    if runs:
                        check_runs(whole(sub, rt), sub / 'out', runs, 2)
                    else:
                        check_tally(tally(sub, rt))
                except Wrong as e:
                    return i, f'found ({e})'
                return i, 'NOT FOUND'
            with ThreadPoolExecutor(3) as pool:
                for i, verdict in pool.map(plant, enumerate(MUTANTS, 1)):
                    print(f'planted fault {i}: {verdict}')
                    failed += verdict == 'NOT FOUND'
    print('FAILED' if failed else 'all passed')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
