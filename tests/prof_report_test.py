"""tools/prof_report.py on the profiles of made-up programs.

    python tests/prof_report_test.py [--programs N] [--seed S]

A made-up program has functions, libraries and threads, and the test draws the samples itself: which thread, inside which
function, called by which. From these it writes the profile and the map of the link, and adds up on its own what the
report has to say. Each profile is read again with Windows line ends (the same report), cut off in the middle (the
report up to there, with a warning) and with a broken line (an error that names it). tests/prof_check.py has real
profiles; this one runs anywhere. Standard library only.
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
import prof_report  # noqa: E402

BASE = 0x140000000
LIBRARIES = {'ntdll.dll': 0x7FF800000000, 'win32u.dll': 0x7FF810000000, 'KERNELBASE.dll': 0x7FF820000000,
             'driver core.dll': 0x7FF830000000}
WAITING = 'ntdll.dll', 'win32u.dll', 'KERNELBASE.dll'
CPP = ('main', 'fence_wait', 'sample_add(int)', 'sample_pair(int, int)', 'ns::visit(std::pair<int, int> const&)', '(anonymous namespace)::go()',
       'operator new(unsigned long long)', 'f_not_the_game(int)::{lambda(auto:1)#1}::operator()(int) const')


class Wrong(Exception):
    pass


def need(ok, what):
    if not ok:
        raise Wrong(what)


class Program:
    def __init__(self, r):
        self.r = r
        names = r.sample(CPP, r.randrange(3, len(CPP))) + [f'f_{0x7000000000 + r.randrange(1 << 26):x}' for _ in range(r.randrange(3, 60))]
        r.shuffle(names)
        self.functions, at = [], 0x1000 + r.randrange(0, 0x100)
        for name in dict.fromkeys(names):
            size = r.choice([1, 16, r.randrange(1, 0x2000)])
            self.functions.append((name, at, size))
            at += size
        self.size = at + 0x100                     # of the exe in memory; what is past the last symbol counts as that one
        self.threads = {r.randrange(1, 60000): role for role in ('main', 'render', 'replay', 'guest', 'guest', 'other')}
        self.samples = [self.sample() for _ in range(r.randrange(1, 400))]

    def place(self, inside=None):
        """(address, its name, the library or None)"""
        r = self.r
        if inside is None:
            inside = r.random() < 0.7
        if inside:
            name, at, size = r.choice(self.functions[:8] if r.random() < 0.5 else self.functions)
            return BASE + at + r.choice([0, size - 1, r.randrange(size)]), name, None
        if r.random() < 0.05:
            return 0x5000 + r.randrange(99), 'unknown', 'unknown'
        library = r.choice(list(LIBRARIES))
        offset = r.choice([0, 0xFFFF, r.randrange(4) * 0x80])
        return LIBRARIES[library] + offset, f'{library}!+{offset:#x}', library

    def sample(self):
        chain = [self.place()]
        while self.r.random() < 0.75 and len(chain) < 9:
            chain.append(self.place(None if self.r.random() < 0.3 else True))
        return self.r.choice(list(self.threads)), chain

    def map(self):
        row = lambda at, size, align, rest: f'{at:08x} {size:08x} {align:5d} {rest}\n'
        text = 'Address  Size     Align Out     In      Symbol\n' + row(0x1000, self.size, 4096, '.text')
        for i, (name, at, size) in enumerate(self.functions):
            if i % 5 == 0:
                text += row(at, size, 16, ' ' * 8 + f'obj dir/part {i} (copy).o:(.text)')
            text += row(at, 0, 0, ' ' * 16 + name)
            if self.r.random() < 0.2:              # another name of the same place: the first counts
                text += row(at, 0, 0, ' ' * 16 + 'alias_of_it(int)')
        return text


class Profile:
    """The file, and what a report of it has to say."""

    def __init__(self, program):
        r = program.r
        self.program, self.with_threads, self.with_window = program, r.random() < 0.7, r.random() < 0.7
        self.with_chains, self.dropped = r.random() < 0.7, r.choice([0, 0, r.randrange(1, 50)])
        self.unwritten, self.chainless = r.choice([0, 0, r.randrange(1, 50)]), r.choice([0, r.randrange(9)])
        self.rounds, self.frames = r.randrange(500, 5000), r.randrange(1, 300)
        self.ns, self.tsc = self.rounds * 1000000 + r.randrange(10**6), self.rounds * 3000000
        self.taken = len(program.samples) + self.dropped + self.unwritten
        # Per thread: how often it was at a system call, its cycles before and after
        self.info = {}
        for thread in program.threads:
            seen = sum(t == thread for t, _ in program.samples)
            before = r.randrange(1 << 40)
            self.info[thread] = r.randrange(seen + 1), before, before + r.choice([0, r.randrange(self.tsc)])
        self.lines = self.write()

    def write(self):
        p, r = self.program, self.program.r
        lines = ['totk-prof 1', f'base {BASE:x}', 'period_us 1000', f'samples {self.taken}', f'dropped {self.dropped}']
        if self.with_window:
            lines += [f'ticks {self.rounds}', f'window_ns {self.ns}', f'window_tsc {self.tsc}', f'window_frames {self.frames}']
        if self.with_chains:
            lines += [f'chainless {self.chainless}', 'stacks_dropped 0']
        for thread, role in p.threads.items():
            mine = [chain for t, chain in p.samples if t == thread]
            lines.append(f'thread {thread} {len(mine)} {sum(chain[0][2] is None for chain in mine)}')
            lines.append('tinfo {} {} {} {} {}'.format(thread, role, *self.info[thread]))
        lines += [f'module {BASE:x} {p.size:x} C:\\Games (x86)\\TotK Recomp\\totk.exe']
        lines += [f'module {at:x} 10000 C:\\Windows\\System 32\\{name}' for name, at in LIBRARIES.items()]
        places = Counter((chain[0][0], thread if self.with_threads else '') for thread, chain in p.samples)
        rows = [f'rip {address:x} {n} {thread}'.rstrip() for (address, thread), n in places.items()]
        if self.with_chains:
            rows += [f'stack {n} ' + ' '.join(f'{a:x}' for a in chain)
                     for chain, n in Counter(tuple(a for a, _, _ in chain) for _, chain in p.samples).items()]
        r.shuffle(rows)
        return lines + rows


def report(folder, text, *more, ends='\n'):
    path = folder / 'game.prof'
    path.write_bytes(text.replace('\n', ends).encode())
    out, err, code = io.StringIO(), io.StringIO(), 0
    with mock.patch.object(sys, 'argv', ['prof_report', str(path), str(folder / 'totk.map'), *map(str, more)]), \
            contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        try:
            prof_report.main()
        except SystemExit as stop:
            code = stop.code
    return code, out.getvalue(), err.getvalue()


def sections(text):
    """{first words of a heading: the lines below it}"""
    found, rows = {}, []
    for line in text.splitlines():
        if line and not line.startswith(' '):
            rows = found.setdefault(line, [])
        elif line:
            rows.append(line)
    return found


def part(found, start):
    headings = [h for h in found if h.startswith(start)]
    need(len(headings) == 1, f'{len(headings)} headings begin with {start!r}')
    return headings[0], found[headings[0]]


def ranking(rows, true, top, whole, pattern, what, unit=None):
    """Rows `share% [ms] count name`: the most frequent ones in order, each with its own count."""
    got = [re.fullmatch(pattern, row) for row in rows]
    need(all(got), f'{what}: {rows[:3]}')
    counts = [int(m['n']) for m in got]
    need(counts == sorted(true.values(), reverse=True)[:top], f'{what}: counts {counts[:9]}, should be {true.most_common(9)}')
    need(len({m['name'] for m in got}) == len(got), f'{what}: a name twice')
    for m, n in zip(got, counts):
        need(true[m['name']] == n, f'{what}: {m["name"]} has {n}, should be {true[m["name"]]}')
        if whole:
            need(abs(float(m['share']) - 100 * n / whole) < 0.0051, f'{what}: {m[0]!r} of {whole}')
        if unit:
            need(abs(float(m['ms']) - unit * n) < 0.00051, f'{what}: {m[0]!r}, one sample is {unit} ms')


SHARE = r' +(?P<share>[\d.]+)% +'
COUNT = r'(?P<n>\d+)  (?P<name>.+)'


def check(prof, text, top, deep):
    p, found = prof.program, sections(text)
    all_, inner = len(p.samples), [(thread, chain[0]) for thread, chain in p.samples]
    unit = prof.ns / 1e6 / prof.frames / prof.rounds if prof.with_window else None
    waits = sum(library in WAITING for _, (_, _, library) in inner)

    head = part(found, 'samples ')[0]
    need(head.startswith(f'samples {prof.taken} (in rip lines {all_}, dropped {prof.dropped})')
         and abs(float(re.search(r'([\d.]+)%$', head)[1]) - 100 * waits / all_) < 0.051, head)
    warned = [int(m[1]) for m in re.finditer(r'^WARNING: (\d+) samples.*rip line', text, re.M)]
    need(warned == [prof.unwritten] * bool(prof.unwritten), f'{warned} for {prof.unwritten} samples in no line')

    kinds = Counter(f'outside: {library}' if library else 'guest (f_*)' if name.startswith('f_') else 'runtime host (exe)'
                    for _, (_, name, library) in inner)
    rows = part(found, 'category')[1]
    ranking(rows, kinds, 99, all_, SHARE + r'(?P<running>[\d.]+%)? +' + COUNT, 'categories')
    for row in rows:
        shares = re.findall(r'([\d.]+)%', row)
        kind = row.split('  ')[-1]
        need(len(shares) == (1 if kind[9:] in WAITING else 2) and (len(shares) == 1 or
             abs(float(shares[1]) - 100 * kinds[kind] / (all_ - waits)) < 0.0051), f'{row!r}: {waits} of {all_} wait')
    heading, rows = part(found, f'top {top} functions')
    need(('ms per frame' in heading) == bool(unit), heading)
    ranking(rows, Counter(name for _, (_, name, _) in inner), top, all_, SHARE + (r'(?P<ms>[\d.]+) +' if unit else '') + COUNT, 'functions', unit)
    rows = [re.fullmatch(r'  tid +(\d+) +(\d+) +([\d.]+)% in exe', row).groups() for row in part(found, 'threads (samples')[1]]
    need([int(n) for _, n, _ in rows] == sorted((sum(t == thread for t, _ in inner) for thread in p.threads), reverse=True), f'threads {rows}')
    for thread, n, share in rows:
        mine = [library is None for t, (_, _, library) in inner if t == int(thread)]
        need(len(mine) == int(n) and abs(float(share) - 100 * sum(mine) / max(1, len(mine))) < 0.051, f'thread {thread}: {n}, {share}%')

    per_thread = prof.with_window and prof.with_threads
    need(any(h.startswith('threads, ms per frame') for h in found) == per_thread, 'the table of threads')
    if per_thread:
        thread_table(prof, found, inner, unit)
    need(any(h.startswith('call chains') for h in found) == prof.with_chains, 'the call chains')
    if prof.with_chains:
        chains(prof, found, text, deep)


def thread_table(prof, found, inner, unit):
    p = prof.program
    rows = {int(f[0]): f[1:] for f in (row.split() for row in part(found, 'threads, ms per frame')[1][1:])}
    guest = Counter(t for t, (_, name, _) in inner if name.startswith('f_'))
    order = []
    for thread, role in p.threads.items():
        at_call, before, after = prof.info[thread]
        used = (after - before) * prof.ns / 1e6 / prof.frames / prof.tsc
        running = unit * (sum(t == thread for t, _ in inner) - at_call)
        if thread not in rows:
            need(used < 0.05 and running == 0, f'thread {thread} is missing: {used} ms')
            continue
        need(used > 0.0499 or running, f'thread {thread} did nothing and is listed')
        order.append((list(rows).index(thread), used))
        got = rows[thread]
        true = used, running, unit * at_call, unit * guest[thread], used - running
        need(got[0] == role and all(abs(float(g) - t) < 0.0051 for g, t in zip(got[1:], true)), f'thread {thread}: {got}, should be {role} {true}')
    need([u for _, u in sorted(order)] == sorted((u for _, u in order), reverse=True), 'the threads are not in order')
    said = part(found, 'guest f_ ms/frame by role')[0]
    by_role = Counter()
    for thread, n in guest.items():
        by_role[p.threads[thread]] += n
    got = dict(re.findall(r'(\w+) ([\d.]+)', said.split(': ')[1].split(';')[0]))
    need(all(abs(float(got.get(role, 0)) - unit * n) < 0.0051 for role, n in by_role.items()), f'{said} for {by_role}')
    need(abs(float(said.rsplit(' ', 1)[1]) - unit * (by_role['main'] + by_role['guest'])) < 0.0051, said)
    game = Counter(name for t, (_, name, _) in inner if name.startswith('f_') and p.threads[t] in ('main', 'guest'))
    ranking(part(found, 'top 25 guest functions')[1], game, 25, 0, r' +(?P<ms>[\d.]+) +' + COUNT, 'guest functions', unit)


def chains(prof, found, text, deep):
    p = prof.program
    all_ = len(p.samples)
    head = part(found, 'call chains')[0]
    different = len({tuple(a for a, _, _ in chain) for _, chain in p.samples})
    need(head.startswith(f'call chains: {all_} samples in {different} chains') and head.endswith(f'no stack copy {prof.chainless}'), head)
    lost = prof.taken - all_ - prof.chainless
    warned = [int(m[1]) for m in re.finditer(r'^WARNING: (-?\d+) samples are in no stack line', text, re.M)]
    need(warned == [lost] * bool(lost), f'{warned} for {lost} samples in no chain')
    within = Counter(name for _, chain in p.samples for name in {name for _, name, _ in chain})
    ranking(part(found, f'inclusive, top {deep}')[1], within, deep, all_, SHARE + COUNT, 'inclusive')
    # Per library: who of ours called into it, and through whom
    callers, paths = {}, {}
    for _, chain in p.samples:
        library = chain[0][2]
        if library:
            ours = [i for i, (_, _, outside) in enumerate(chain) if outside is None]
            who = chain[ours[0]][1] if ours else '(no exe frame in the chain)'
            callers.setdefault(library, Counter())[who] += 1
            if ours:
                paths.setdefault(library, Counter())[' < '.join(name for _, name, _ in chain[ours[0]:ours[0] + 4])] += 1
    headings = [h for h in found if h.endswith('exe callers')]
    need({h.split(':')[0] for h in headings} == set(callers), f'{headings} for {set(callers)}')
    totals = [callers[h.split(':')[0]].total() for h in headings]
    need(totals == sorted(totals, reverse=True), 'the libraries are not in order')
    for h, n in zip(headings, totals):
        library = h.split(':')[0]
        need(abs(float(re.search(r'([\d.]+)%', h)[1]) - 100 * n / all_) < 0.0051, h)
        rows = [row for row in found[h] if not row.startswith(' ' * 7)]
        ranking([row for row in rows if re.match(r'  +[\d.]+% +\d+  ', row)], callers[library], 12, all_, SHARE + COUNT, f'callers of {library}')
        shown = [re.fullmatch(r' +([\d.]+)%  (.+)', row).groups() for row in found[h] if not re.match(r'  +[\d.]+% +\d+  ', row)]
        true = paths.get(library, Counter())
        need(len(shown) == min(6, len(true)) and all(abs(float(share) - 100 * true[path] / all_) < 0.0051 for share, path in shown)
             and [true[path] for _, path in shown] == sorted(true.values(), reverse=True)[:6], f'paths into {library}: {shown}')


def one(r, folder):
    program = Program(r)
    prof = Profile(program)
    (folder / 'totk.map').write_text(program.map(), encoding='utf-8')
    text = '\n'.join(prof.lines) + '\n'
    top, deep = r.choice([(40, 30), (r.randrange(1, 9), r.randrange(1, 9))])
    options = ('--top', top, '--chains', deep) if top != 40 else ()
    code, out, err = report(folder, text, *options)
    need(not code and not err, f'exit {code}, {err!r}')
    check(prof, out, top, deep)
    need(report(folder, text, *options, ends='\r\n') == (code, out, err), 'another report with Windows line ends')

    # Cut off inside a line: the report of what is whole, a warning, and nobody blames the writer for what is missing
    at = r.randrange(text.index('\n') + 2, len(text) - 1)
    at += text[at - 1] == '\n'
    whole = text[:text.rindex('\n', 0, at) + 1]
    quiet = lambda s: [line for line in s.splitlines() if not line.startswith('WARNING')]
    code, cut, err = report(folder, text[:at], *options)
    need(not code and 'is incomplete' in err and f'line {whole.count(chr(10)) + 1} ' in err, f'cut at {at}: exit {code}, {err!r}')
    need(cut.splitlines() == quiet(report(folder, whole, *options)[1]), f'cut at {at}: not the report up to there')

    # A whole line that cannot be read
    words = {'base', 'samples', 'module', 'thread', 'tinfo', 'rip', 'stack', 'ticks', 'chainless'}
    n = r.choice([i for i, line in enumerate(prof.lines) if line.split()[0] in words])
    word, *rest = prof.lines[n].split(' ')
    broken = [*prof.lines[:n], r.choice([word, f'{word} no number', word + ' ' + ' '.join(rest[:1]) if word in ('module', 'thread', 'tinfo', 'rip') else word]), *prof.lines[n + 1:]]
    code, _, _ = report(folder, '\n'.join(broken) + '\n')
    need(isinstance(code, str) and f'line {n + 1} cannot be parsed' in code, f'{broken[n]!r} as line {n + 1}: exit {code!r}')


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--programs', type=int, default=150)
    ap.add_argument('--seed', type=int, default=1)
    a = ap.parse_args()
    failed = 0
    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        for i in range(a.programs):
            try:
                one(random.Random(f'{a.seed} {i}'), folder)
            except Wrong as e:
                failed += 1
                if failed <= 5:
                    print(f'program {i}: {str(e)[:500]}')
        for text in '', 'totk-prof 1\n', f'totk-prof 1\nsamples 3\nbase {BASE:x}\nstack 3\n\n':     # nothing was sampled, or a chain is empty
            code, out, err = report(folder, text)
            if code or err or 'samples' not in out:
                failed += 1
                print(f'{text!r}: exit {code}, {err!r}')
    print(f'prof_report_test: {a.programs} programs, {failed} wrong')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
