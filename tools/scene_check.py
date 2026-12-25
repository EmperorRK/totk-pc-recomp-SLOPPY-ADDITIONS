"""Runs a fixed set of game scenes and compares pictures, frame time and log health with a stored baseline.

    python tools/scene_check.py record <scenes.json> --store <dir> --build v121=<build dir> [--repeat 5] [--only <text>]
    python tools/scene_check.py check  <scenes.json> --store <dir> --build v121=<build dir> [--only <text>]
    python tools/scene_check.py show   <scenes.json> --store <dir>

record keeps the sound runs of an interrupted record of the same build and settings. It measures
how much unchanged runs differ and stores that as the baseline; check runs every scene once and exits with 1 when a run
differs from the baseline by more than that, and with 2 when only the frame time could not be judged. Saves, pictures and
profiles come from the game: the scene file and the store belong outside the repository.

One launch gives everything, in separate windows of the world clock, so no measurement disturbs another:
frame time ("time"), the critical path ("crit"), the CPU profile ("prof"), then the pictures ("shots", read back from
the GPU, which stalls the frame).

The scene file (JSON):
  run_game     another checkout's tools/run_game.py whose profile and save backups to use (optional)
  turn         a command that takes "take <name> <minutes>m <limit>" and "give <name>" around the runs of a scene (optional)
  turn_name    that name (default scene-check); turn_limit: how long the wait may last (default 1h)
  shared       true: other games may be open meanwhile, so every frame time is only a rough number
  env, ini     environment and totk.ini lines of every run
  quiet_load   the share of the processors other programs may use, on average until the time window ends, for a run's
               times to count (default 0.15)
  mods         name -> {"ini": [...], "expect": <text the log must hold>, "reject": <text it must not hold>}
  scenes       name -> {"save": {version: save}, "script": [input lines], "env", "ini", "seconds", and the windows
               "time", "crit", "prof" [lo, hi] and "shots" [lo, hi, step]; "versions", "mods" limit where it runs;
               "loads": the number of finished loading screens the log must show, the first save load included; the last
               one's length is judged as a time;
               "still": true: the camera does not move, so every baseline picture is a reference for every moment;
               "frames": true counts the windows in presented frames, for menus, which stop the world clock}
"""
import argparse
import contextlib
import ctypes
import hashlib
import json
import math
import os
import re
import shutil
import statistics
import subprocess
import sys
import threading
import time
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
CELL = 10          # picture blocks of 10x10 pixels: averages out grass, particles and other fine motion
NO_TIMES = 'no frame times in the time window'
MAX_ODD = 25       # a baseline whose unchanged runs differ by more lasting odd blocks than this could not show a missing object
MAX_ONE = 100      # nor one whose limit for a single picture is above this: its runs do not show the same scene
RUN_EXTRA = 35     # seconds a run needs besides its own: the start, the save load, the reports; beside other games 65
ODD = 25           # a block this many levels (of 255) away from every reference is odd
PERF = re.compile(r'perf: frame (\d+): interval avg ([\d.]+) ms max ([\d.]+) ms.*?replay avg ([\d.]+) ms; ab \d+/(\d+); '
                  r'world (-?[\d.]+) s; main avg ([\d.]+) ms; workers avg ([\d.]+) ms')
GPU = re.compile(r'perf: frame \d+: gpu avg ([\d.]+) ms.*bound: (\w+)')
END = re.compile(r'validation errors (\d+), shader failures (\d+), draws skipped (\d+)')
LOAD = re.compile(r'\bload \d+: ([\d.]+) s')
CRASH = re.compile(r'crash report|device lost|access violation|\bfatal\b', re.I)
TIMES = ('interval', 'replay', 'main', 'workers', 'gpu', 'load')
LOAD_SCRIPT = ROOT / 'tools' / 'input' / 'load_save.txt'


def system_times():
    """(busy, all) processor time of the machine so far, in 100 ns, summed over the logical processors."""
    v = [ctypes.c_uint64() for _ in range(3)]
    ctypes.windll.kernel32.GetSystemTimes(*(ctypes.byref(x) for x in v))
    idle, kernel, user = (x.value for x in v)   # kernel time includes idle time
    return kernel + user - idle, kernel + user


def process_time(handle):
    v = [ctypes.c_uint64() for _ in range(4)]
    if not ctypes.windll.kernel32.GetProcessTimes(ctypes.c_void_p(handle), *(ctypes.byref(x) for x in v)):
        return None
    return v[2].value + v[3].value


def open_process(exe):
    """A handle (query only) of the running process of this file, or None: other games of the same name may be open."""
    k = ctypes.windll.kernel32
    k.OpenProcess.restype = ctypes.c_void_p
    out = subprocess.run(['tasklist', '/FI', f'IMAGENAME eq {exe.name}', '/NH', '/FO', 'CSV'], capture_output=True,
                         text=True).stdout
    for pid in re.findall(r'^"[^"]+","(\d+)"', out, re.M):
        if handle := k.OpenProcess(0x1000, False, int(pid)):
            path, size = ctypes.create_unicode_buffer(1024), ctypes.c_uint32(1024)
            if (k.QueryFullProcessImageNameW(ctypes.c_void_p(handle), 0, path, ctypes.byref(size))
                    and Path(path.value).resolve() == exe.resolve()):
                return handle
            k.CloseHandle(ctypes.c_void_p(handle))
    return None


def cpu_load(seconds=2.0):
    """The share of all logical processors in use, by every process, over the next seconds."""
    a = system_times()
    time.sleep(seconds)
    b = system_times()
    return (b[0] - a[0]) / max(b[1] - a[1], 1)


class OtherLoad(threading.Thread):
    """Measures the share of the processors that programs other than the game in exe use, from the start of the world clock to the
    end of the time window. The start of the game, the later measurements and the clean-up do not touch the times."""

    def __init__(self, exe, log, scene, step=1.0):
        super().__init__(daemon=True)
        self.exe, self.log, self.end, self.frames, self.step = exe, log, scene['time'][1], scene.get('frames'), step
        self.done, self.share = threading.Event(), 1.0   # 1: not measured, which counts as busy

    def position(self):
        """None before the world clock starts, then the world time (or frame) the log has reached."""
        try:
            text = self.log.read_text(encoding='utf-8', errors='replace')
        except OSError:
            return None
        if 'world clock starts' not in text:
            return None
        last = None
        for last in PERF.finditer(text):
            pass
        return 0.0 if not last else float(last[1] if self.frames else last[6])

    def run(self):
        while (at := self.position()) is None or at >= self.end:   # a log of an earlier run is gone before the start
            if self.done.wait(self.step):
                return
        handle = open_process(self.exe)
        if not handle:
            return
        first = system_times(), process_time(handle)
        while not self.done.wait(self.step) and self.position() < self.end:
            pass
        last = system_times(), process_time(handle)
        ctypes.windll.kernel32.CloseHandle(ctypes.c_void_p(handle))
        if None not in (first[1], last[1]) and not self.done.is_set():
            busy = last[0][0] - first[0][0] - (last[1] - first[1])
            self.share = max(0.0, busy / max(last[0][1] - first[0][1], 1))

    def stop(self):
        self.done.set()
        self.join(timeout=10)
        return self.share


def parse_log(text, scene, mods):
    """What one log says: the frame numbers of the time window, and everything that makes the run a failure."""
    r, bad = {}, []
    windows, gpu, bound, last = [], [], {}, None
    lo, hi = scene['time']
    for line in text.splitlines():
        if m := PERF.search(line):
            v = [float(x) for x in m.groups()]
            frame, *v = v
            # the window ends at this frame or world time: take it when it also began inside the range
            start, end = (frame - v[3], frame) if scene.get('frames') else (v[4] - v[0] * v[3] / 1000, v[4])
            last = v if lo <= start and end <= hi else None
            if last:
                windows.append(v)
        elif last and (m := GPU.search(line)):
            gpu.append((float(m[1]), last[3]))
            bound[m[2]] = bound.get(m[2], 0) + 1
    if windows:
        n = sum(w[3] for w in windows)
        for name, i in (('interval', 0), ('replay', 2), ('main', 5), ('workers', 6)):
            r[name] = round(sum(w[i] * w[3] for w in windows) / n, 3)
        r['window_sd'] = round(statistics.pstdev([w[0] for w in windows]), 3)
        r['worst'] = max(w[1] for w in windows)
        r['frames'] = int(n)
    if gpu:
        r['gpu'] = round(sum(g * n for g, n in gpu) / sum(n for _, n in gpu), 3)
        r['bound'] = bound
    r['slow_frames'] = text.count('perf: slow frame')
    r['loads'] = [float(x) for x in LOAD.findall(text)]
    if scene.get('loads', 0) > 1 and len(r['loads']) >= scene['loads']:
        r['load'] = r['loads'][scene['loads'] - 1] * 1000   # ms, as every other time
    if 'world clock starts' not in text:
        bad.append('the world was not reached')
    elif not windows:
        bad.append(NO_TIMES)
    if m := END.search(text):
        for name, v in zip(('validation errors', 'shader failures', 'draws skipped'), m.groups()):
            if int(v):
                bad.append(f'{name}: {v}')
    else:
        bad.append('the run did not end normally')
    for line in text.splitlines():
        if CRASH.search(line) and 'crash reporter' not in line:
            bad.append('log: ' + line.strip()[:160])
            break
    if mods.get('expect') and mods['expect'] not in text:
        bad.append(f'the log lacks "{mods["expect"]}"')
    if mods.get('reject') and mods['reject'] in text:
        bad.append(f'the log holds "{mods["reject"]}"')
    if len(r['loads']) < scene.get('loads', 0):
        bad.append(f'{len(r["loads"])} loading screens finished, {scene["loads"]} expected')
    r['bad'] = bad
    return r


def blocks(path):
    """The picture as CELL x CELL blocks: mean colour and contrast of each."""
    a = np.asarray(Image.open(path).convert('RGB'), np.float32)
    h, w = a.shape[0] // CELL * CELL, a.shape[1] // CELL * CELL
    a = a[:h, :w].reshape(h // CELL, CELL, w // CELL, CELL, 3)
    return np.concatenate([a.mean((1, 3)), a.std((1, 3)).mean(2, keepdims=True)], 2)


def odd_blocks(a, refs):
    """Which blocks of a picture look like that block in none of the reference pictures. Each block has its own nearest
    reference, so a cloud's shadow lying elsewhere in every run is normal once a run showed the spot lit and one shaded."""
    return np.min([np.abs(a - r).max(2) for r in refs], 0) > ODD


def picture_paths(folder):
    return sorted(Path(folder).glob('f*.png'), key=lambda p: int(p.stem[1:]))


def scene_ids(cfg, versions, only):
    for name, s in cfg['scenes'].items():
        for v in s.get('versions', versions):
            for m in s.get('mods', cfg['mods']):
                key = f'{v}/{m}/{name}'
                if v in versions and (not only or any(o in key for o in only)):
                    yield key, v, m, name


@contextlib.contextmanager
def turn(cfg, seconds):
    """Holds the machine's game turn, when the scene file names a command for it: one turn covers a scene's runs."""
    cmd, name = cfg.get('turn'), cfg.get('turn_name', 'scene-check')
    if cmd:
        subprocess.run([*cmd, 'take', name, f'{math.ceil(seconds / 60)}m', cfg.get('turn_limit', '1h')], check=True,
                       stdout=subprocess.DEVNULL, env=dict(os.environ, **({'GAME_TURN': 'share'} if cfg.get('shared') else {})))
    try:
        yield
    finally:
        if cmd:
            subprocess.run([*cmd, 'give', name], check=True, stdout=subprocess.DEVNULL)


def about(cfg, build, mod, name):
    """What a baseline was made from: the exe, the note its maker left in about.txt, and every setting of the runs."""
    note = build / 'about.txt'
    return {'exe': str(build / 'totk.exe'), 'sha256': hashlib.sha256((build / 'totk.exe').read_bytes()).hexdigest(),
            'note': note.read_text(encoding='utf-8').strip() if note.exists() else '',
            'env': cfg.get('env', {}), 'ini': cfg.get('ini', []), 'mods': cfg['mods'][mod], 'scene': cfg['scenes'][name]}


def fingerprint(cfg, build, mod, name):
    """Names the build and the settings of a run, so that record can keep the runs an interrupted one finished."""
    exe = (build / 'totk.exe').stat()
    what = [exe.st_size, exe.st_mtime_ns, cfg.get('env'), cfg.get('ini'), cfg['mods'][mod], cfg['scenes'][name]]
    return hashlib.sha256(json.dumps(what, sort_keys=True).encode()).hexdigest()[:16]


def kept_run(folder, mark):
    try:
        r = json.loads((folder / 'result.json').read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return None
    return r if r.get('fingerprint') == mark and not r['bad'] else None


def launch(cfg, build, key, version, mod, name, out):
    """Runs one scene and returns its result; keeps the log, the pictures and the two reports in out."""
    s, mods = cfg['scenes'][name], cfg['mods'][mod]
    shutil.rmtree(out, ignore_errors=True)
    (out / 'shots').mkdir(parents=True)
    script = out / 'input.txt'
    script.write_text(LOAD_SCRIPT.read_text(encoding='utf-8') + '\n' + '\n'.join(s.get('script', [])) + '\n',
                      encoding='utf-8')
    tag = 'scene-' + key.replace('/', '-')
    w = '' if s.get('frames') else 'w'
    env = {'TOTK_TRACE': 'perf,sched', 'TOTK_SHOTS_DIR': out / 'shots',
           'TOTK_SHOTS': w + '{:g}-{:g}:{:g}'.format(*s['shots'])}
    if s.get('crit'):
        env.update(TOTK_CRIT=w + '{:g}-{:g}'.format(*s['crit']), TOTK_CRIT_OUT=out / 'crit.bin')
    if s.get('prof'):
        env.update(TOTK_PROFILE=out / 'prof.txt', TOTK_PROFILE_FRAMES=w + '{:g}-{:g}'.format(*s['prof']))
    env.update(cfg.get('env', {}))
    env.update(s.get('env', {}))
    runner = cfg.get('run_game') or str(ROOT / 'tools' / 'run_game.py')
    cmd = [sys.executable, runner, str(build), '--save', s['save'][version], '--script', str(script),
           '--seconds', str(s['seconds']), '--tag', tag, '--log', str(out / 'game.log'),
           '--load-timeout', '240']
    for k, v in env.items():
        cmd += ['--env', f'{k}={v}']
    ini = build / 'totk.ini'
    limit = cfg.get('quiet_load', 0.15)
    old = ini.read_bytes() if ini.exists() else None
    try:
        ini.write_text('\n'.join(cfg.get('ini', []) + mods.get('ini', []) + s.get('ini', [])) + '\n', encoding='utf-8')
        load = cpu_load()
        for _ in range(0 if cfg.get('shared') else 4):   # a short wait for a quiet machine; the turn is held meanwhile
            if load < limit:
                break
            time.sleep(4)
            load = cpu_load()
        started, others = time.time(), OtherLoad(build / 'totk.exe', out / 'game.log', s)
        others.start()
        subprocess.run(cmd, stdout=subprocess.DEVNULL)
        during = others.stop()
    finally:
        if old is None:
            ini.unlink(missing_ok=True)
        else:
            ini.write_bytes(old)
    text = (out / 'game.log').read_text(encoding='utf-8', errors='replace')
    r = parse_log(text, s, mods)
    if cfg.get('shared') and NO_TIMES in r['bad']:   # beside other games a frame may take seconds, and no time counts
        r['bad'].remove(NO_TIMES)
    r.update(key=key, fingerprint=fingerprint(cfg, build, mod, name), wall=round(time.time() - started), cpu_before=round(load, 3),
             cpu_others=round(during, 3), quiet=not cfg.get('shared') and load < limit and during < limit, shots=len(picture_paths(out / 'shots')))
    want = int((s['shots'][1] - s['shots'][0]) / s['shots'][2] + 1e-6) + 1
    if r['shots'] < want:
        r['bad'].append(f'{r["shots"]} pictures, {want} expected')
    reports = []
    if (out / 'crit.bin').exists():
        reports.append(('crit.txt', ['crit_path.py', str(out / 'crit.bin')]))
    if (out / 'prof.txt').exists() and (build / 'totk.map').exists():
        reports.append(('prof-report.txt', ['prof_report.py', str(out / 'prof.txt'), str(build / 'totk.map')]))
    jobs = []
    for file, (tool, *args) in reports:
        with open(out / file, 'w', encoding='utf-8') as f:
            jobs.append(subprocess.Popen([sys.executable, str(ROOT / 'tools' / tool), *args], stdout=f,
                                         stderr=subprocess.STDOUT))
    for j in jobs:
        j.wait()
    (out / 'crit.bin').unlink(missing_ok=True)   # up to 128 MiB each; the report stays
    (out / 'result.json').write_text(json.dumps(r, indent=1), encoding='utf-8')
    return r


def odd_counts(folder, runs, still):
    """(per picture of a run the number of its odd blocks, the number of lasting ones). The references are all pictures of
    the other runs when the camera stands still, else those of the same moment and its neighbours. With a still camera a
    block is lasting when it is odd in at least four fifths of the pictures: a fault stays in place, drifting mist does not.
    With a moving camera the median picture stands in for it."""
    got = []
    for i, p in enumerate(picture_paths(folder)):
        refs = [x for r in runs for x in (r if still else r[max(0, i - 1):i + 2])]
        if refs:
            got.append(odd_blocks(blocks(p), refs))
    counts = [int(g.sum()) for g in got]
    if not got:
        return counts, 0
    return counts, int((np.mean(got, 0) >= 0.8).sum()) if still else statistics.median(counts)


def make_baseline(results, folders, still):
    """Limits from repeated unchanged runs. The normal count is that of each run against the others."""
    refs = [[blocks(p) for p in picture_paths(f)] for f in folders]
    seen = [odd_counts(f, refs[:i] + refs[i + 1:], still) for i, f in enumerate(folders)]
    if not all(counts for counts, _ in seen):
        raise SystemExit(f'no pictures to compare in {folders}')
    b = {'runs': len(results), 'pictures': min(len(c) for c, _ in seen), 'seen': seen, 'still': still, 'time': {},
         'lasting_limit': max(5, 1.5 * max(lasting for _, lasting in seen)),
         'one_limit': max(15, 2 * max(max(c) for c, _ in seen))}
    timed = [r for r in results if r['quiet'] and 'interval' in r]
    b['quiet_runs'] = len(timed)
    b['rough'] = {k: [min(v), statistics.median(v), max(v)] for k in TIMES if (v := [r[k] for r in results if k in r])}
    for k in TIMES:
        v = [r[k] for r in timed if k in r]
        if len(v) >= 2:
            mid = statistics.median(v)
            slack = max(0.05 * mid, 0.1, max(v) - min(v))
            b['time'][k] = {'median': round(mid, 3), 'low': min(v), 'high': max(v), 'limit': round(max(v) + slack, 3)}
    return b


def judge(r, folder, base, refs):
    """The reasons this run fails against the baseline, and remarks that do not fail it."""
    fails, notes = list(r['bad']), []
    got, lasting = odd_counts(folder, refs, base['still'])
    r['odd_blocks'], r['lasting'] = got, lasting
    text = (f'odd blocks {got}, limit {base["one_limit"]:g}; {"lasting" if base["still"] else "median"} {lasting:g}, limit '
            f'{base["lasting_limit"]:g}')
    if not got or len(got) < base['pictures']:
        fails.append(f'only {len(got)} of {base["pictures"]} baseline pictures could be compared')
    elif lasting > base['lasting_limit'] or max(got) > base['one_limit']:
        fails.append('pictures differ: ' + text)
    elif max(got):
        notes.append(text)
    if not base['time']:
        notes.append('frame time not judged: the baseline has fewer than two quiet runs; its rough interval was '
                     '{:.2f}-{:.2f} ms'.format(*(base.get('rough', {}).get('interval') or [0, 0, 0])[::2]))
    elif not r['quiet']:
        notes.append(f'frame time not judged: other work ran on the machine (load before {r["cpu_before"]:.0%}, '
                     f'{r["cpu_others"]:.0%} beside the game)')
    else:
        for k, t in base['time'].items():
            if k in r and r[k] > t['limit']:
                text = f'{k} {r[k]:.2f} ms, limit {t["limit"]:.2f} (baseline {t["low"]:.2f}-{t["high"]:.2f})'
                # a player gets the interval and the load; the chains are reported next to them
                (fails if k in ('interval', 'load') else notes).append(text)
    return fails, notes


def line(r):
    t = ', '.join(f'{k} {r[k]:.2f}' for k in TIMES if k in r)
    return (f'{t or "no frame times"} ms; {r["shots"]} pictures; {"quiet" if r["quiet"] else "NOT QUIET"} (others '
            f'{r["cpu_before"]:.0%} before, {r["cpu_others"]:.0%} beside); {r["wall"]} s')


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('mode', choices=('record', 'check', 'show'))
    ap.add_argument('scenes', type=Path)
    ap.add_argument('--store', type=Path, required=True, help='folder of the baseline (outside the repository)')
    ap.add_argument('--build', action='append', default=[], metavar='VERSION=DIR')
    ap.add_argument('--out', type=Path, help='folder of the runs; default <store>/runs')
    ap.add_argument('--only', action='append', help='run only the version/mods/scene names that contain this; repeatable')
    ap.add_argument('--repeat', type=int, default=5, help='runs per scene for record')
    a = ap.parse_args()
    cfg = json.loads(a.scenes.read_text(encoding='utf-8'))
    a.store = a.store.resolve()
    if ROOT in a.store.parents and not (ROOT / 'build') in a.store.parents:
        ap.error('--store must be outside the repository or under build/: it holds pictures of the game')
    if a.mode == 'show':
        for f in sorted(a.store.glob('*/*/*/baseline.json')):
            b = json.loads(f.read_text(encoding='utf-8'))
            t = ', '.join(f'{k} {v["median"]:.2f}' for k, v in b['time'].items())
            print(f'{f.parent.relative_to(a.store).as_posix()}: {b["runs"]} runs, {t or "no quiet times"}')
        return 0
    builds = {v: Path(d).resolve() for v, _, d in (b.partition('=') for b in a.build)}
    if not builds:
        ap.error('--build VERSION=DIR is needed')
    out = (a.out or a.store / 'runs').resolve()
    failed = total = unjudged = 0
    for key, v, m, name in scene_ids(cfg, builds, a.only):
        total += 1
        store = a.store / key
        if a.mode == 'record':
            results, folders = [], []
            mark = fingerprint(cfg, builds[v], m, name)
            todo = [out / key / f'r{i + 1}' for i in range(a.repeat)]
            missing = [f for f in todo if not kept_run(f, mark)]
            with turn(cfg, len(missing) * (cfg['scenes'][name]['seconds'] + RUN_EXTRA + 30 * cfg.get('shared', False))) if missing else contextlib.nullcontext():
                for f in missing:
                    r = launch(cfg, builds[v], key, v, m, name, f)
                    print(f'{key} {f.name}: {line(r)}' + ''.join(f'\n    FAIL {b}' for b in r['bad']), flush=True)
            for f in todo:
                if r := kept_run(f, mark):
                    results.append(r)
                    folders.append(f / 'shots')
            if len(results) < 3:
                print(f'{key}: NO BASELINE, only {len(results)} sound runs (3 needed)', flush=True)
                failed += 1
                continue
            b = make_baseline(results, folders, cfg['scenes'][name].get('still', False))
            if b['lasting_limit'] > MAX_ODD * 1.5 or b['one_limit'] > MAX_ONE:
                print(f'{key}: NO BASELINE, unchanged runs differ too much: odd blocks {b["seen"]}', flush=True)
                failed += 1
                continue
            b['about'] = about(cfg, builds[v], m, name)
            shutil.rmtree(store, ignore_errors=True)
            store.mkdir(parents=True)
            for i, f in enumerate(folders):
                shutil.copytree(f, store / f'ref{i + 1}')
            (store / 'baseline.json').write_text(json.dumps(b, indent=1), encoding='utf-8')
            print(f'{key}: baseline of {len(results)} runs ({b["quiet_runs"]} quiet); odd blocks {b["seen"]}, '
                  f'limits {b["lasting_limit"]:g} lasting {b["one_limit"]:g} one; '
                  f'time {b["time"]}', flush=True)
        else:
            if not (store / 'baseline.json').exists():
                print(f'{key}: FAIL no baseline', flush=True)
                failed += 1
                continue
            base = json.loads((store / 'baseline.json').read_text(encoding='utf-8'))
            refs = [[blocks(p) for p in picture_paths(d)] for d in sorted(store.glob('ref*'))]
            f = out / key / 'check'
            with turn(cfg, cfg['scenes'][name]['seconds'] + RUN_EXTRA + 30 * cfg.get('shared', False)):
                r = launch(cfg, builds[v], key, v, m, name, f)
            fails, notes = judge(r, f / 'shots', base, refs)
            (f / 'result.json').write_text(json.dumps(dict(r, fails=fails, notes=notes), indent=1), encoding='utf-8')
            failed += bool(fails)
            untimed = not fails and any('not judged' in n for n in notes)
            unjudged += untimed
            verdict = 'FAIL' if fails else 'PICTURES AND LOG PASS, TIME NOT JUDGED' if untimed else 'PASS'
            print(f'{key}: {verdict}  {line(r)}' + ''.join(f'\n    FAIL {x}' for x in fails)
                  + ''.join(f'\n    note {x}' for x in notes), flush=True)
    if unjudged:
        print(f'{unjudged} scenes had no judged frame time: the machine or the baseline was not quiet')
    print(f'{total - failed - unjudged} of {total} scenes {"recorded" if a.mode == "record" else "passed"}')
    return 1 if failed or not total else 2 if unjudged else 0


if __name__ == '__main__':
    sys.exit(main())
