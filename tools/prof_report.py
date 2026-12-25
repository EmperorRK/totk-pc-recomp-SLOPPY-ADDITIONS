"""Says where the time went in a TOTK_PROFILE recording (runtime/prof_win.c).

    python tools/prof_report.py <profile> <totk.map> [--top 40] [--chains 30]

The profiler looks at every thread once a millisecond and notes the address it is at. The map of the link
(build/<version>/totk.map) turns addresses into functions; it lists starts and no sizes, so an address belongs to the
last symbol before it.

The report has the shares of generated game code, runtime and system libraries, the top functions, and the threads.
With per-thread lines in the file it adds milliseconds per frame and a table per thread. With call chains
(TOTK_PROFILE_RENDER=1, TOTK_PROFILE_CHAINS=1) it adds the time of functions with everything they call, and who calls
into each library. Files of older profilers lack some of this; the report leaves it out, and says so when their writer
kept only the most frequent addresses.
"""
import argparse
import bisect
import sys
from collections import Counter, defaultdict
from functools import lru_cache
from pathlib import Path

COUNTERS = ('samples', 'dropped', 'ticks', 'window_ns', 'window_tsc', 'window_frames', 'chainless', 'stacks_dropped')
GAME_ROLES = ('main', 'guest')   # the threads of the game itself; render and replay are ours
# A thread seen in one of these waits for something or for a message.
WAITING = tuple(f'outside: {library}' for library in ('ntdll', 'win32u', 'KERNELBASE'))
CALLERS, CHAINS_PER_LIBRARY, CHAIN_LENGTH = 12, 6, 4
THREADS, GUEST_FUNCTIONS = 12, 25


class Profile:
    def __init__(self, path):
        self.base = 0
        self.count = dict.fromkeys(COUNTERS, 0)
        self.addresses = []   # (address, samples, thread or None)
        self.modules = []     # (start, size, path)
        self.threads = []     # (thread, samples, samples inside the exe)
        self.roles = {}       # thread -> (role, samples at a system call, cycles before, cycles after)
        self.chains = []      # (samples, addresses from the innermost call out)
        self.cut = False      # the file stops in the middle of a line
        text = Path(path).read_text()
        lines = text.splitlines()
        if text and not text.endswith('\n'):
            self.cut = True
            print(f'WARNING: {path}: line {len(lines)} is incomplete ({lines.pop()}), the profile ends there',
                  file=sys.stderr)
        for number, line in enumerate(lines, 1):
            try:
                self._read(line)
            except (IndexError, ValueError):
                sys.exit(f'{path}: line {number} cannot be parsed ({line})')

    def _read(self, line):
        if not line.strip():
            return
        word, *rest = line.split()
        if word in self.count:
            self.count[word] = int(rest[0])
        elif word == 'base':
            self.base = int(rest[0], 16)
        elif word == 'module':
            self.modules.append((int(rest[0], 16), int(rest[1], 16), line.split(None, 3)[3]))   # paths have spaces
        elif word == 'thread':
            thread, samples, in_exe = rest
            self.threads.append((int(thread), int(samples), int(in_exe)))
        elif word == 'tinfo':
            self.roles[int(rest[0])] = (rest[1], int(rest[2]), int(rest[3]), int(rest[4]))
        elif word == 'rip':
            self.addresses.append((int(rest[0], 16), int(rest[1]), int(rest[2]) if len(rest) > 2 else None))
        elif word == 'stack':
            self.chains.append((int(rest[0]), [int(address, 16) for address in rest[1:]]))

    def per_frame(self):
        """Milliseconds per frame of (one sample, one processor cycle); None when the file has no time window."""
        c = self.count
        if not all(c[name] for name in ('ticks', 'window_ns', 'window_tsc', 'window_frames')):
            return None
        ms = c['window_ns'] / 1e6 / c['window_frames']
        return ms / c['ticks'], ms / c['window_tsc']


def load_map(path):
    """(addresses, names) of the symbols in an lld map, by address; the first of several names counts. A symbol line is
    `address size align`, then 17 spaces where a section or an object file would stand, then the name."""
    names = {}
    with open(path, encoding='utf-8', errors='replace') as lines:
        for line in lines:
            numbers, gap, name = line.rstrip('\n').partition(' ' * 17)
            fields = numbers.split()
            if gap and name and name[0] != ' ' and len(fields) == 3 and len(fields[0]) == 8:
                try:
                    names.setdefault(int(fields[0], 16), name)
                except ValueError:
                    continue
    addresses = sorted(names)
    return addresses, [names[a] for a in addresses]


class Names:
    """Function names for the addresses of a profile; `library!+offset` outside the exe."""

    def __init__(self, profile, symbols):
        self.base, self.modules = profile.base, profile.modules
        self.size = next((size for start, size, _ in profile.modules if start == profile.base), 0)
        self.addresses, self.names = symbols
        self.of = lru_cache(maxsize=None)(self._name)

    def in_exe(self, address):
        return 0 <= address - self.base < self.size

    def _name(self, address):
        if self.in_exe(address):
            i = bisect.bisect_right(self.addresses, address - self.base) - 1
            return self.names[i] if i >= 0 else '?'
        for start, size, path in self.modules:
            if start <= address < start + size:
                return f'{Path(path).name}!+{address - start:#x}'
        return 'unknown'

    def library(self, address):
        return self.of(address).split('!')[0]

    def category(self, address):
        if not self.in_exe(address):
            return f'outside: {self.library(address)}'
        return 'guest (f_*)' if self.of(address).startswith('f_') else 'runtime host (exe)'


def percent(part, whole):
    return 100 * part / (whole or 1)


def report_functions(profile, names, top):
    functions, categories = Counter(), Counter()
    for address, samples, _ in profile.addresses:
        functions[names.of(address)] += samples
        categories[names.category(address)] += samples
    written = functions.total()
    waiting = sum(n for category, n in categories.items() if category.startswith(WAITING))
    taken = profile.count['samples']
    print(f'samples {taken} (in rip lines {written}, dropped {profile.count["dropped"]}), 1 ms nominal period; '
          f'ntdll/win32u/KERNELBASE (blocked threads) {percent(waiting, written):.1f}%')
    missing = taken - profile.count['dropped'] - written
    if missing and not profile.cut:
        print(f'WARNING: {missing} samples ({percent(missing, taken):.1f}%) are in no rip line: the writer of this '
              'profile kept only the top Rips, so shares are of the written samples and absolute times undercount')

    print('\ncategory (% of all samples, % of running samples = all minus ntdll/win32u/KERNELBASE)')
    for category, n in categories.most_common():
        running = '' if category.startswith(WAITING) else f'{percent(n, written - waiting):6.2f}%'
        print(f'  {percent(n, written):6.2f}%  {running:>7}  {n:8d}  {category}')

    unit = profile.per_frame()
    print(f'\ntop {top} functions (% of samples{", ms per frame" if unit else ""})')
    for name, n in functions.most_common(top):
        ms = f'{unit[0] * n:7.3f}  ' if unit else ''
        print(f'  {percent(n, written):6.2f}%  {ms}{n:8d}  {name}')

    print('\nthreads (samples, % of them inside the exe)')
    for thread, n, in_exe in sorted(profile.threads, key=lambda t: -t[1])[:THREADS]:
        print(f'  tid {thread:6d} {n:8d}  {percent(in_exe, n):5.1f}% in exe')


def report_threads(profile, names):
    """Per thread, in ms per frame: the cycles it used, the samples that found it running or at a system call, and
    those in generated game code. Cycles without a running sample went into the kernel, or between two looks."""
    sample_ms, cycle_ms = profile.per_frame()
    in_guest, functions = Counter(), Counter()
    for address, n, thread in profile.addresses:
        if thread is not None and names.of(address).startswith('f_'):
            in_guest[thread] += n
            if thread in profile.roles and profile.roles[thread][0] in GAME_ROLES:
                functions[names.of(address)] += n

    c = profile.count
    print(f'\nthreads, ms per frame ({c["window_frames"]} frames, {c["window_ns"] / 1e9:.2f} s, {c["ticks"]} rounds; '
          'running = samples off a syscall return; kernel+unsampled = cycles - running)')
    print(f'  {"tid":>6s} {"role":6s} {"cycles":>7s} {"running":>7s} {"syscall":>7s} {"guest f_":>8s} {"krn+uns":>7s}')
    samples = {thread: n for thread, n, _ in profile.threads}
    used = {thread: max(0, after - before) * cycle_ms for thread, (_, _, before, after) in profile.roles.items()}
    by_role = Counter()
    for thread in sorted(used, key=lambda t: (used[t], t), reverse=True):
        role, at_call, *_ = profile.roles[thread]
        by_role[role] += in_guest[thread]
        running = samples.get(thread, 0) - at_call
        if used[thread] < 0.05 and not running:
            continue
        print(f'  {thread:6d} {role:6s} {used[thread]:7.2f} {sample_ms * running:7.2f} {sample_ms * at_call:7.2f} '
              f'{sample_ms * in_guest[thread]:8.2f} {used[thread] - sample_ms * running:7.2f}')
    roles = ', '.join(f'{role} {sample_ms * n:.2f}' for role, n in by_role.most_common())
    print(f'guest f_ ms/frame by role: {roles}; game threads (main + guest) '
          f'{sample_ms * sum(by_role[role] for role in GAME_ROLES):.2f}')
    print(f'\ntop {GUEST_FUNCTIONS} guest functions on game threads (main + guest), ms per frame')
    for name, n in functions.most_common(GUEST_FUNCTIONS):
        print(f'  {sample_ms * n:7.3f}  {n:8d}  {name}')


def report_chains(profile, names, top):
    c = profile.count
    total = sum(n for n, _ in profile.chains)
    print(f'\ncall chains: {total} samples in {len(profile.chains)} chains (render thread, or every thread with '
          f'TOTK_PROFILE_CHAINS); chain table full {c["stacks_dropped"]}, no stack copy {c["chainless"]}')
    missing = c['samples'] - total - c['stacks_dropped'] - c['chainless']
    if missing and not profile.cut:
        print(f'WARNING: {missing} samples are in no stack line (the writer of this profile kept only the top chains)')

    inclusive = Counter()
    callers, paths = defaultdict(Counter), defaultdict(Counter)   # per library
    for n, chain in profile.chains:
        for name in {names.of(address) for address in chain}:   # once per chain, also when it calls itself
            inclusive[name] += n
        if not chain or names.in_exe(chain[0]):
            continue
        library = names.library(chain[0])
        ours = next((i for i, address in enumerate(chain) if names.in_exe(address)), None)
        if ours is None:
            callers[library]['(no exe frame in the chain)'] += n
            continue
        callers[library][names.of(chain[ours])] += n
        paths[library][' < '.join(names.of(address) for address in chain[ours:ours + CHAIN_LENGTH])] += n

    print(f'\ninclusive, top {top} (% of chain samples)')
    for name, n in inclusive.most_common(top):
        print(f'  {percent(n, total):6.2f}%  {n:8d}  {name}')
    for library, who in sorted(callers.items(), key=lambda item: -item[1].total()):
        print(f'\n{library}: {percent(who.total(), total):.2f}% of chain samples; exe callers')
        for name, n in who.most_common(CALLERS):
            print(f'  {percent(n, total):6.2f}%  {n:8d}  {name}')
        for path, n in paths[library].most_common(CHAINS_PER_LIBRARY):
            print(f'      {percent(n, total):6.2f}%  {path}')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('profile')
    ap.add_argument('map')
    ap.add_argument('--top', type=int, default=40, help='functions in the list')
    ap.add_argument('--chains', type=int, default=30, help='functions in the list with everything they call')
    a = ap.parse_args()
    profile = Profile(a.profile)
    names = Names(profile, load_map(a.map))
    report_functions(profile, names, a.top)
    if profile.per_frame() and profile.roles and any(thread is not None for *_, thread in profile.addresses):
        report_threads(profile, names)
    if profile.chains:
        report_chains(profile, names, a.chains)


if __name__ == '__main__':
    main()
