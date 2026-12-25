"""Compares the two sides of a switch that alternated inside one run (TOTK_AB, runtime/perf.c rt_ab).

    python tools/ab_summary.py <log> [<log> ...] [--skip <seconds>]

Only windows that lie wholly on side A or side B count; those across a change of side and those in the first --skip
seconds of world clock do not. For each side: frame interval, replay time and, where the log has them, the CPU time a
frame takes on the game's main thread and on its workers (render and replay thread left out). Then B - A.

Several logs are read as pairs, each an A B B A run followed by its B A A B run, as tools/ab_series.py makes them. The
mean of a pair cancels what the route itself does to the two sides; the "order bias" is how much that was. A difference
is "resolved" when every pair has the same sign.
"""
import argparse
import sys

import perflog

METRICS = ('interval', 'replay', 'main', 'workers')


def frame_mean(windows, metric):
    """Mean per frame over the windows that have the metric, or None."""
    known = [w for w in windows if w[metric] is not None]
    frames = sum(w['frames'] for w in known)
    return sum(w[metric] * w['frames'] for w in known) / frames if frames else None


def read_sides(path, skip):
    sides = {'A': [], 'B': []}
    for kind, _, w in perflog.events(path):
        if kind != 'window' or w['frames_b'] is None or w['world'] is None or w['world'] < skip:
            continue
        if w['frames_b'] == 0:
            sides['A'].append(w)
        elif w['frames_b'] == w['frames']:
            sides['B'].append(w)
    return sides


def compare(path, skip):
    """Prints one log. Returns B - A per metric (None where a side lacks it), or None without two sides."""
    sides = read_sides(path, skip)
    if not all(sides.values()):
        print('no whole A and B windows (TOTK_AB unset, or the run too short)')
        return None
    means = {}
    for name, windows in sides.items():
        m = means[name] = {metric: frame_mean(windows, metric) for metric in METRICS}
        seconds = sum(w['frames'] * w['interval'] for w in windows) / 1000
        cpu = '' if m['main'] is None else f', main {m["main"]:5.2f} ms, workers {m["workers"]:5.2f} ms'
        print(f'{name}: {len(windows):3d} windows ({seconds:5.1f} s), interval {m["interval"]:6.2f} ms '
              f'({1000 / m["interval"]:5.1f} fps), replay {m["replay"]:5.2f} ms{cpu}')
    a, b = means['A'], means['B']
    delta = {k: None if a[k] is None or b[k] is None else b[k] - a[k] for k in METRICS}
    replay = f'{100 * delta["replay"] / a["replay"]:+.1f}%' if a['replay'] else 'n/a: A is zero'
    print(f'B - A: interval {delta["interval"]:+.2f} ms ({100 * delta["interval"] / a["interval"]:+.1f}%), '
          f'replay {delta["replay"]:+.2f} ms ({replay})')
    if delta['main'] is not None:
        print(f'B - A: main {delta["main"]:+.2f} ms, workers {delta["workers"]:+.2f} ms '
              '(CPU time per frame; thread cycles)')
    return delta


def compare_pairs(deltas):
    pairs = list(zip(deltas[::2], deltas[1::2]))
    print(f'pairs: {len(pairs)} (abba + baab each)')
    for metric in METRICS:
        if any(d[metric] is None for d in deltas):
            continue
        effect = [(abba[metric] + baab[metric]) / 2 for abba, baab in pairs]
        bias = sum(abba[metric] - baab[metric] for abba, baab in pairs) / 2 / len(pairs)
        same_sign = min(effect) > 0 or max(effect) < 0
        print(f'B - A {metric:8s}: {sum(effect) / len(effect):+.2f} ms, pairs {" ".join(f"{e:+.2f}" for e in effect)}, '
              f'order bias {bias:+.2f}, {"resolved" if same_sign else "not resolved"}')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('logs', nargs='+', help='one log, or the two logs of each pair in order')
    ap.add_argument('--skip', type=float, default=10, help='seconds of world clock left out after the load')
    a = ap.parse_args()
    deltas = []
    for path in a.logs:
        if len(a.logs) > 1:
            print(f'== {path}')
        deltas.append(compare(path, a.skip))
    if len(deltas) == 1:
        return 0 if deltas[0] else 1
    if len(deltas) % 2 or None in deltas:
        print('pairs: need an even number of logs, each with whole A and B windows')
        return 1
    compare_pairs(deltas)
    return 0


if __name__ == '__main__':
    sys.exit(main())
