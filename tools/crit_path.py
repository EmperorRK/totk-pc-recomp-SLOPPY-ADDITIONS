"""What each frame really waited for, from a TOTK_CRIT recording (runtime/kernel.c crit_frame).

    python tools/crit_path.py <crit.bin> [--top N]

From every present the tool walks back in time to the present before it, always along the thread that held things up.
Time that thread spent running, waiting for a core, inside a host call or asleep is its own. Where it waited for
another guest thread, the recording says who woke it and when: the stretch from that signal to the end of the wait is
`wake latency`, and the walk goes on along the thread that gave the signal. A wait that no guest thread ended, by a
timeout or a host signal, is charged as a whole to the thread that waited. All shares of a frame add up to its interval.
"""
import argparse
import bisect
import struct
import sys
from collections import Counter, defaultdict

# The file: CRIT_HEADER, the thread rows, then the records of CritEv in runtime/kernel.c.
CRIT_HEADER = struct.Struct('<4sII')
THREAD_ROW = struct.Struct('<IiII')         # handle, priority, flags, host thread id
EVENT = struct.Struct('<QQIIHHI')           # time, object, a, b, kind, state, padding
STATE_CHANGE, WAKE = 0, 1                   # the third kind, 2, is a present
STATES = ('off', 'run', 'core', 'host', 'sleep', 'sync', 'cv', 'lock', 'addr')
WAITS = {STATES.index(s) for s in ('sync', 'cv', 'lock', 'addr')}   # ended by another thread, the rest are its own
MAIN_THREAD, PRESENTS = 1, 2                # thread flags
MAX_STEPS = 100_000                         # per frame; a damaged recording could chase its tail


class Recording:
    def __init__(self, path):
        with open(path, 'rb') as f:
            data = f.read()
        if len(data) < CRIT_HEADER.size or data[:4] != b'CRIT':
            sys.exit(f'{path}: not a TOTK_CRIT recording')
        _, threads, count = CRIT_HEADER.unpack_from(data)
        at = CRIT_HEADER.size
        self.threads = {}
        for handle, priority, flags, _ in THREAD_ROW.iter_unpack(data[at:at + threads * THREAD_ROW.size]):
            self.threads[handle] = (priority, flags)
        at += threads * THREAD_ROW.size
        self.changes = defaultdict(lambda: ([], []))   # thread: times it changed state, the states
        self.wakes = defaultdict(lambda: ([], []))     # thread: times it was signalled, by whom
        self.presents = []                             # (time, thread)
        for time, _, a, b, kind, state, _ in EVENT.iter_unpack(data[at:at + count * EVENT.size]):
            if kind == STATE_CHANGE:
                self.changes[a][0].append(time)
                self.changes[a][1].append(state)
            elif kind == WAKE:
                self.wakes[a][0].append(time)
                self.wakes[a][1].append(b)
            else:
                self.presents.append((time, a))

    def name(self, handle):
        if not handle:
            return 'host'
        priority, flags = self.threads.get(handle, (0, 0))
        role = ' main' if flags & MAIN_THREAD else ' present' if flags & PRESENTS else ''
        return f'{handle:#x} p{priority}{role}'

    def signal(self, thread, since, until):
        """The last wake of `thread` in that time that a guest thread gave: (time, waker), or None."""
        times, wakers = self.wakes[thread]
        i = bisect.bisect_right(times, until) - 1
        return (times[i], wakers[i]) if i >= 0 and times[i] >= since and wakers[i] else None

    def walk(self, thread, start, end):
        """Splits the time from start to end over (thread, what it did), walking back from `thread` at end."""
        spent = Counter()
        now = end
        for _ in range(MAX_STEPS):
            if now <= start:
                break
            times, states = self.changes[thread]
            i = bisect.bisect_left(times, now) - 1
            if i < 0:
                spent[thread, 'unknown'] += now - start
                break
            state, since = states[i], max(times[i], start)
            what = STATES[state] if state < len(STATES) else f's{state}'
            if state in WAITS:
                ended = times[i + 1] if i + 1 < len(times) else now
                signal = self.signal(thread, times[i], ended)
                if signal:
                    given, waker = signal
                    spent[thread, 'wake latency'] += max(0, now - max(given, start))
                    thread, now = waker, min(now, given)
                    continue
                what = f'wait {what} (no guest waker)'
            spent[thread, what] += now - since
            now = since
        return spent


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('crit')
    ap.add_argument('--top', type=int, default=30, help='lines of the list (default 30)')
    a = ap.parse_args()
    recording = Recording(a.crit)
    total, elapsed = Counter(), 0
    for (start, _), (end, thread) in zip(recording.presents, recording.presents[1:]):
        total.update(recording.walk(thread, start, end))
        elapsed += end - start
    frames = len(recording.presents) - 1
    if frames < 1:
        sys.exit('fewer than two presents recorded')

    def per_frame(ns):
        return ns / frames / 1e6

    print(f'{frames} frames, mean interval {per_frame(elapsed):.2f} ms; critical path per frame (ms, share):')
    for (thread, what), ns in total.most_common(a.top):
        print(f'  {per_frame(ns):7.3f}  {100 * ns / elapsed:5.1f}%  {recording.name(thread):24} {what}')
    kinds, threads = Counter(), Counter()
    for (thread, what), ns in total.items():
        kinds[what] += ns
        threads[thread] += ns
    print('by kind: ' + ', '.join(f'{k} {per_frame(ns):.2f}' for k, ns in kinds.most_common()))
    print('by thread: ' + ', '.join(f'{recording.name(t)} {per_frame(ns):.2f}' for t, ns in threads.most_common(10)))


if __name__ == '__main__':
    main()
