"""Frame timing (runtime/perf.c, perf_ab.c, frame_stats.c), the overlay's numbers (perfmon.c) and the flight recorder
(flight.c) over made-up runs with an emulated clock.

    python tests/perf_check.py --cc clang --deps FOLDER [--old FOLDER] [--mutants]

--deps: the folder with include/vulkan (a Setup folder's runtime/deps). Without --old it checks what the lines must say.
--old FOLDER: an older runtime/ (perf.c, perfmon.c, flight.c and their headers); its output is compared line by line.
--mutants: plants faults and expects each to change something.
"""
import argparse
import difflib
import os
import re
import struct
import subprocess
import sys
import tempfile
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RT = ROOT / 'runtime'
UNDER_TEST = ['perf.c', 'perf_ab.c', 'frame_stats.c', 'perfmon.c', 'gpu_sensors.c', 'flight.c', 'png_thumb.c']
SHARED = [RT / 'deflate_fixed.c', RT / 'platform/common.c', RT / 'platform' / ('win32.c' if os.name == 'nt' else 'linux.c')]
FAKED = ('plat_now_ns plat_thread_id plat_thread_perf_core plat_cpu_cores plat_process_affinity plat_process_memory '
         'plat_load_open plat_load_close plat_cpu_load plat_gpu_load plat_mem_info').split()
SEEDS = [1, 2, 3, 4, 5, 6]
MUTANTS = [
    ('perf.c', 'me == prof_render_tid || me == prof_replay_tid', '1'),
    ('perf.c', 'sum.worst[at - 1].interval < f->interval', 'sum.worst[at - 1].interval > f->interval'),
    ('perf.c', 'f->interval > win.slowest.interval', 'f->interval < win.slowest.interval'),
    ('perf.c', 'rt_trace & RT_TRACE_GFX ? 0 : before[i]', 'before[i]'),
    ('perf.c', 'pace >= 0.15', 'pace >= 0.95'),
    ('perf.c', 'sums_add(&taken, &f.of);', ''),
    ('frame_stats.c', '(b->all % share != 0)', '1'),
    ('perf_ab.c', "== 'b'", "== 'a'"),
    ('perfmon.c', '10 * SECOND ? f->now - 10 * SECOND', '2 * SECOND ? f->now - 2 * SECOND'),
    ('flight.c', 'pending = (Trigger){why, f->number', 'pending = (Trigger){why, f->number + 1'),
]


def objects(cc, deps, folder, runtime, files, flags=()):
    folder.mkdir(parents=True, exist_ok=True)
    base = [cc, '-std=gnu17', '-O1', '-Wall', '-fno-strict-aliasing', '-march=x86-64-v3', '-ffunction-sections', '-fdata-sections',
            '-flto', '-I', str(runtime), '-I', str(RT), '-I', str(deps / 'include'), '-I', str(deps / 'include/vma'), *flags]
    if os.name == 'nt':
        base.append('-D_WIN32_WINNT=0x0A00')

    def one(path):
        obj = folder / (path.stem + '.o')
        fake = [f'-D{n}=real_{n}' for n in FAKED] if path.parent.name == 'platform' else []
        if path.name == 'flight.c':
            fake = ['-Dplat_event_set=seen_event_set', '-Dplat_thread_spawn=seen_spawn', '-Dplat_sleep_ms=no_rest']
        run = subprocess.run([*base, *fake, '-c', str(path), '-o', str(obj)], capture_output=True, text=True, timeout=120)
        if run.returncode:
            raise RuntimeError(run.stderr[:3000])
        return str(obj)
    with ThreadPoolExecutor(6) as pool:
        return list(pool.map(one, files))


def link(cc, folder, objs):
    exe = folder / ('perf_check.exe' if os.name == 'nt' else 'perf_check')
    libs = ['-lbcrypt', '-lpsapi', '-luser32', '-lwinmm', '-lole32', '-lshell32', '-luuid', '-Wl,--exclude-all-symbols'] \
        if os.name == 'nt' else ['-lpthread', '-ldl', '-lm']
    run = subprocess.run([cc, '-O1', '-flto', '-Wl,--gc-sections', *objs, '-o', str(exe), *libs], capture_output=True, text=True)
    if run.returncode:
        raise RuntimeError(run.stderr[:3000])
    return exe


def png_pixels(path):
    data, at, body = path.read_bytes(), 8, b''
    assert data[:8] == b'\x89PNG\r\n\x1a\n'
    while at < len(data):
        n, = struct.unpack('>I', data[at:at + 4])
        kind = data[at + 4:at + 8]
        assert zlib.crc32(data[at + 4:at + 8 + n]) == struct.unpack('>I', data[at + 8 + n:at + 12 + n])[0], path
        if kind == b'IHDR':
            w, h = struct.unpack('>II', data[at + 8:at + 16])
        if kind == b'IDAT':
            body += data[at + 8:at + 8 + n]
        at += 12 + n
    raw, stride, out, prev = zlib.decompress(body), 3 * w, [], bytearray(3 * w)
    for y in range(h):
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        assert raw[y * (stride + 1)] == 4
        for i in range(stride):
            a, b, c = line[i - 3] if i > 2 else 0, prev[i], prev[i - 3] if i > 2 else 0
            p = a + b - c
            line[i] = (line[i] + min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]) & 255
        out.append(bytes(line))
        prev = line
    return b''.join(out)


def play(exe, seed, folder, *crash):
    folder.mkdir(parents=True, exist_ok=True)
    run = subprocess.run([str(exe), str(seed), str(folder), *crash], capture_output=True, text=True, timeout=60)
    if run.returncode:
        raise RuntimeError(f'exit {run.returncode}: {run.stdout[-500:]}{run.stderr[-500:]}')
    saves = {}
    for tsv in sorted(folder.glob('*/frames.tsv')):
        saves[tsv.parent.name.split('-')[-1]] = (tsv.read_text(), sorted(p.name for p in tsv.parent.glob('*.png')))
    return run.stdout.replace(str(folder), 'DIR').splitlines(), saves


def close(a, b, step):
    """Two lines alike but for the last printed digit of their numbers (ties round differently)."""
    x, y = re.split(r'(\d+\.\d+)', a), re.split(r'(\d+\.\d+)', b)
    return len(x) == len(y) and all(p == q or (i % 2 and abs(float(p) - float(q)) <= step * 1.01) for i, (p, q) in enumerate(zip(x, y)))


def differences(old, new):
    bad = []
    a = [x for x in old[0] if not x.startswith(('flight: '))]
    b = [x for x in new[0] if not x.startswith(('flight: ', 'crash '))]
    # Two differences wanted: the old code set the affinity it already had at the first present, and counted what came
    # before the first present in the first window
    a = [x for i, x in enumerate(a) if x != 'affinity ffff' or 'affinity 5555' in a[:i]]
    a, b = ([x for x in v if not x.startswith('perf: frame 60: ')] for v in (a, b))
    if len(a) != len(b):
        bad.append('\n'.join(list(difflib.unified_diff(a, b, lineterm='', n=0))[:8]))
    for x, y in zip(a, b):
        if x.startswith('overlay'):   # the 1% lows are of the last 10 s exactly now, of 9 to 10 s before
            x, y = (re.sub(r'low \S+ \S+;', '', v) for v in (x, y))
        if not close(x, y, 0.01):
            bad.append(f'- {x}\n+ {y}')
    n = {k: v for k, v in new[1].items() if k != 'crash'}
    if old[1].keys() != n.keys():
        bad.append(f'saves {list(old[1])} and {list(n)}')
    for k in old[1].keys() & n.keys():
        (ta, pa), (tb, pb) = old[1][k], n[k]
        rows = list(zip(ta.splitlines(), tb.splitlines()))
        if pa != pb or len(ta.splitlines()) != len(tb.splitlines()) or not all(close(x, y, 0.1) for x, y in rows):
            bad.append(f'save {k} differs')
    return bad


def must(out, saves):
    """What a run shows whatever the seed."""
    text, bad = '\n'.join(out), []

    def need(ok, what):
        if not ok:
            bad.append(what)
    need(len(re.findall(r'perf: frame \d+: interval avg', text)) == 100, 'a window line every 60 presents')
    need(text.count('frametime: exit') == 1, 'one exit line')
    need(text.count('power: the game render') == 1, 'a role is logged once')
    need('crash written, again refused' in text, 'the crash save')
    crash = saves.get('crash')
    need(crash and len(crash[0].splitlines()) == 2 + 255 and crash[0].splitlines()[-1].startswith('6000\t'), 'its rows')
    # A save already under way at frame 1500 shows that frame too, and no second one is made
    need(any(k != 'crash' and 1470 <= int(k[1:]) <= 1500 for k in saves) and any(p for _, p in saves.values()), 'the chosen frame and its pictures')
    # Frames add up: the summaries' counts and the windows' frames are the presents but the first
    counts = [int(n) for n in re.findall(r'frametime: (?:60 s|exit): (\d+) frames', text)]
    need(sum(counts) == 5999, f'{sum(counts)} frames in the summaries')
    need(sum(int(n) for n in re.findall(r'; ab \d+/(\d+);', text)) == 5999, 'frames in the windows')
    for name, (tsv, _) in saves.items():
        width = {len(r.split('\t')) for r in tsv.splitlines()[1:]}
        need(width == {3 + 7 + 7 + 1 + 12 + 1}, f'{name}: columns {width}')
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--cc', required=True)
    ap.add_argument('--deps', type=Path, required=True)
    ap.add_argument('--old', type=Path)
    ap.add_argument('--mutants', action='store_true')
    a = ap.parse_args()
    bad = 0
    with tempfile.TemporaryDirectory(prefix='totk-perf-') as temp, ThreadPoolExecutor(6) as pool:
        t = Path(temp)
        shared = objects(a.cc, a.deps, t / 'shared', RT, SHARED)
        harness = objects(a.cc, a.deps, t / 'new', RT, [ROOT / 'tests/perf_check.c'])
        exe = link(a.cc, t / 'new', shared + harness + objects(a.cc, a.deps, t / 'new', RT, [RT / f for f in UNDER_TEST]))
        new = dict(zip(SEEDS, pool.map(lambda s: play(exe, s, t / 'new' / str(s), 'crash'), SEEDS)))
        for s, r in new.items():
            wrong = must(*r)
            bad += bool(wrong)
            print(f'run {s}:', 'ok' if not wrong else 'FAIL ' + '; '.join(wrong))
        left = play(exe, 1, t / 'calm')[1].get('crash')
        print('no crash, no crash folder:', 'ok' if left is None and not list((t / 'calm').glob('*-crash')) else 'FAIL')
        bad += left is not None or bool(list((t / 'calm').glob('*-crash')))
        picture = next((t / 'new').glob('*/*/f*.png'))
        frame, px = int(picture.stem[1:]), png_pixels(picture)
        want = bytes((i % 320 * (c + 1) + (4 * i + c) // 5000 + frame) & 255 for i in range(320 * 180) for c in range(3))
        print('picture:', 'ok' if px == want else 'FAIL')
        bad += px != want
        if a.old:
            files = [ROOT / 'tests/perf_check.c'] + [a.old / f for f in ('perf.c', 'perfmon.c', 'flight.c')]
            old_exe = link(a.cc, t / 'old', shared + objects(a.cc, a.deps, t / 'old', a.old, files, ['-DOLD']))
            for s, r in zip(SEEDS, pool.map(lambda s: play(old_exe, s, t / 'old' / str(s)), SEEDS)):
                d = differences(r, new[s])
                bad += bool(d)
                print(f'old and new, run {s}: {len(r[0])} lines, {len(r[1])} saves:', 'the same' if not d else f'{len(d)} DIFFER')
                if d:
                    print('\n'.join(d[:4]))
        if a.mutants:
            def mutant(i):
                name, good, fault = MUTANTS[i]
                source = (RT / name).read_text(encoding='utf-8')
                assert source.count(good) == 1, good
                sub = t / f'm{i}'
                sub.mkdir()
                (sub / name).write_text(source.replace(good, fault), encoding='utf-8')
                files = [sub / name if f == name else RT / f for f in UNDER_TEST]
                exe = link(a.cc, sub, shared + harness + objects(a.cc, a.deps, sub, RT, files))
                return any(must(*r) or differences((r[0], {k: v for k, v in r[1].items() if k != 'crash'}), new[s])
                           or [x for x in r[0] if x.startswith('overlay')] != [x for x in new[s][0] if x.startswith('overlay')]
                           for s, r in ((s, play(exe, s, sub / str(s), 'crash')) for s in (1, 3)))
            for i, found in enumerate(ThreadPoolExecutor(3).map(mutant, range(len(MUTANTS)))):
                bad += not found
                print(f'planted fault {i + 1}:', 'found' if found else 'NOT FOUND: ' + MUTANTS[i][1])
    print('FAILED' if bad else 'all passed')
    return bad != 0


if __name__ == '__main__':
    sys.exit(main())
