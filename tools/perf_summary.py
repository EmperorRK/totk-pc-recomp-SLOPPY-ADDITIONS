"""Condenses what a game log measured (TOTK_TRACE=perf, and sched for the threads) over a range of frames.

    python tools/perf_summary.py build/v121/logs/fight.log 1560 2600
    python tools/perf_summary.py --frametime before.log after.log

The first form lists every window after the first frame up to the last one (defaults: 1560, the end) and closes with
SUMMARY lines: frame rate, GPU, memory, and the dirty census when the log has one. The census part answers what a
device-local copy of the buffer pools would cost: data to upload per frame and per submit, by pool class.

--frametime prints the one-minute reports of each log side by side. Every report has its own 1% low, which cannot be
worked out again from window averages, and it names no frames: this form takes logs only.
"""
import argparse
import statistics
import sys
from collections import Counter

import perflog

POOLS = ('cached', 'uncached', 'other')   # the order of the triples in a census line
KIB_PER_MIB = 1024


def show(value, digits=0):
    return 'n/a' if value is None else f'{value:.{digits}f}'


def percentile95(values):
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(0.95 * len(ordered)))] if ordered else 0.0


class Census:
    """The dirty census reports of the range. Per-frame figures are averaged by the frames each report covers."""

    def __init__(self):
        self.reports = []
        self.frames = []   # one [cached, uncached, other] in KiB per frame

    def mean(self, field, pool=0):
        total = sum(r['frames'][0] for _, r in self.reports)
        return sum(r[field][pool] * r['frames'][0] for _, r in self.reports if field in r) / total

    def print(self):
        if not self.reports:
            return
        for i, pool in enumerate(POOLS):
            mib = [f[i] / KIB_PER_MIB for f in self.frames]
            print(f'SUMMARY dirty {pool}: eager MiB/frame avg {self.mean("eager_mib", i):.3f} p95 {percentile95(mib):.3f} '
                  f'max {max(mib, default=0):.3f}; lazy avg {self.mean("lazy_mib", i):.3f}; '
                  f'first use avg {self.mean("first_mib", i):.3f}; '
                  f'FlushMappedRange pool {self.mean("flush_pool_calls", i):.1f} calls '
                  f'{self.mean("flush_pool_mib", i):.3f} MiB, buffer {self.mean("flush_buf_calls", i):.1f} calls '
                  f'{self.mean("flush_buf_mib", i):.3f} MiB per frame')
        mib = [sum(f) / KIB_PER_MIB for f in self.frames]
        eager = sum(self.mean('eager_mib', i) for i in range(len(POOLS)))
        print(f'SUMMARY dirty all: eager MiB/frame avg {eager:.3f} p95 {percentile95(mib):.3f} '
              f'max {max(mib, default=0):.3f}; submits/frame {self.mean("submits_per_frame"):.2f}; '
              f'per submit avg {self.mean("avg_mib"):.3f} MiB max {max(r["max_mib"][0] for _, r in self.reports):.3f} MiB')
        frame, last = self.reports[-1]
        pools = ', '.join(f'{pool} {last["live_pools"][i]:.0f} pools {last["live_mib"][i]:.1f} MiB '
                          f'(ever {last["ever_pools"][i]:.0f} / {last["ever_mib"][i]:.1f} MiB)'
                          for i, pool in enumerate(POOLS))
        print(f'SUMMARY mirror at frame {frame}: {pools}; untracked {last["untracked_mib"][0]:.1f} MiB')
        print(f'SUMMARY dirty census cost: {self.mean("queries_per_frame"):.1f} write-watch queries, '
              f'{self.mean("scan_ms_per_frame"):.3f} ms per frame')


def print_event(kind, frame, r):
    if kind == 'window':
        print(f'perf {frame}: {show(r["fps"], 1)} fps max {show(r["longest"], 2)} pacing {show(r["pacing"])}% '
              f'pipe {show(r["pipeline"])}% tex {show(r["texture"])}%')
    elif kind == 'gpu':
        print(f'  gpu {frame}: {show(r["gpu"], 2)} ms, fence wait render {show(r["render_wait"], 2)} '
              f'other {show(r["other_wait"], 2)} ms, vram {show(r["vram"])} MiB, ram ws {show(r["resident"])} '
              f'private {show(r["private"])} MiB, bound {r["bound"]}')
    elif kind == 'sched':
        print(f'  sched {frame}: {r}')
    elif kind == 'thread':
        states = ' '.join(f'{s} {show(r[s])}' for s in perflog.THREAD_STATES)
        print(f'    {"render " if r["render"] else ""}{r["handle"]} {r["place"]} {states} blk {show(r["blocks"])} '
              f'pre {show(r["preempted"])}')
    elif kind == 'wait':
        thread, rank, what = r
        print(f'    {thread} wait {rank}: {what}')


def summarize(path, first, last):
    windows, gpu, census = {}, [], Census()
    for kind, frame, record in perflog.events(path):
        if kind == 'text':
            print(record)
            continue
        if frame is None or not first < frame <= last:
            continue
        print_event(kind, frame, record)
        if kind == 'window':
            windows[frame] = record
        elif kind == 'gpu':
            gpu.append((frame, record))
        elif kind == 'dirty':
            census.reports.append((frame, record))
        elif kind == 'dirty_frames':
            census.frames += record

    if windows:
        # A window is a number of frames, not a stretch of time: all frames over all time is the harmonic mean of the
        # rates, weighted by the frames.
        rates = [w['fps'] for w in windows.values()]
        mean = statistics.harmonic_mean(rates, weights=[w['frames'] for w in windows.values()])
        print(f'SUMMARY frames {first}-{last}: mean fps {mean:.1f}, min window fps {min(rates):.1f}, '
              f'max frame {max(w["longest"] for w in windows.values()):.1f} ms')
    if gpu:
        timed = [(r['gpu'], windows[f]['frames'] if f in windows else perflog.WINDOW_FRAMES)
                 for f, r in gpu if r['gpu'] is not None]
        busy = f'gpu mean {sum(ms * n for ms, n in timed) / sum(n for _, n in timed):.2f} ms' if timed else 'gpu n/a'
        # The budget moves with what other programs hold: name the one that applied at the peak.
        peak = max((r for _, r in gpu if r['vram'] is not None), key=lambda r: r['vram'], default=None)
        vram = f'vram max {peak["vram"]:.0f} of {peak["budget"]:.0f} MiB' if peak else 'vram n/a'
        bound = ', '.join(f'{k} {n}' for k, n in sorted(Counter(r['bound'] for _, r in gpu).items()))
        print(f'SUMMARY gpu: {busy}, {vram}, ram ws max {max(r["resident"] for _, r in gpu):.0f} MiB, '
              f'private max {max(r["private"] for _, r in gpu):.0f} MiB; bound windows: {bound}')
    census.print()


def periods(paths):
    for path in paths:
        reports = [text for kind, _, text in perflog.events(path) if kind == 'period']
        for text in reports or ['no frametime reports']:
            print(f'SUMMARY {path}: {text}')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--frametime', nargs='+', metavar='LOG', help='compare the one-minute reports of these logs')
    ap.add_argument('log', nargs='?')
    ap.add_argument('first', nargs='?', type=int, default=1560, help='windows after this frame (default 1560)')
    ap.add_argument('last', nargs='?', type=int, default=10**9, help='up to this frame (default: the end)')
    a = ap.parse_args()
    if bool(a.frametime) == bool(a.log):
        ap.error('give one log with a frame range, or --frametime with logs')
    if a.frametime:
        periods(a.frametime)
    else:
        summarize(a.log, a.first, a.last)


if __name__ == '__main__':
    sys.exit(main())
