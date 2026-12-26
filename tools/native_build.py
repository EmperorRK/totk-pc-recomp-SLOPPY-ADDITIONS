"""The compile side of `replace` lines (recomp/replace.py), for tools/build_game.py: our own functions in place of lifted
ones. Everything comes from <gen>/replace.json and the files the lift wrote beside it, so there is nothing to pass twice;
without that file build_game.py does not import this one.

Compiled in addition: <gen>/replace.c (the bridges), the sources in <gen>/native (gen.py --native) and, when the lift had
--replace-check, runtime/replace_check.c, <gen>/replace_checked.c and <out>/replace_unseen.c. The native sources compile
first: their symbols tell whether every listed function exists, and which of them call code whose memory writes the check
could not see (replace_unseen.c).

Standard library only.
"""
import json
import re
import subprocess
import sys
from pathlib import Path

from check_content import GENERATED_MARKER

# Every store of the compiled code calls __asan_store<n> first, every memcpy and the like is __asan_memcpy: functions of
# runtime/replace_check.c. No shadow memory, no red zones, no checks of reads.
CHECKED_FLAGS = ['-fsanitize=address', '-fno-sanitize-address-use-after-scope'] + [f for o in (
    'instrumentation-with-call-threshold=0', 'stack=0', 'globals=0', 'opt-globals=0', 'instrument-reads=0',
    'instrument-dynamic-allocas=0', 'use-after-return=never') for f in ('-mllvm', f'-asan-{o}')]
# Replacements answer bit for bit: no fused multiply-add the source does not ask for, and math functions leave errno alone
NATIVE_FLAGS = ['-ffp-contract=off', '-fno-math-errno']

# What a checked function may call outside the native sources: it writes no memory but the caller's own locals
PURE = re.compile(r'''(mem(cmp|chr)|bcmp|str(len|nlen|cmp|ncmp|chr|rchr)|abort|rt_log|rt_fatal
    |rt_native_call(_x)?|rt_replace_lifted(_x)?|rt_replace_on|__asan_\w+
    |(a?(sin|cos|tan)h?|atan2|hypot|cbrt|exp[2m]?1?|log(2|10|1p|b)?|pow|sqrt|fabs|fma|fmod|remainder|floor|ceil|trunc|round
       |roundeven|l?lround|l?lrint|rint|nearbyint|copysign|fmin|fmax|fdim|ldexp|scalbn|nextafter|sincos)f?
    |__(u?divti3|u?modti3|multi3|ashlti3|ashrti3|lshrti3|popcount[sd]i2)|_+chkstk(_ms)?|__stack_chk_fail|_fltused)''', re.X)


class Replacements:
    def __init__(self, gen, out):
        self.gen, self.out = gen, out
        self.info = json.loads((gen / 'replace.json').read_text(encoding='utf-8'))
        self.check = self.info['check']
        native = self.info['native']
        self.commit = native['commit'] if native else None
        self.sources = [gen / 'native' / s for s in native['sources']] if native else []

    def object(self, src):
        base = self.gen if src.is_relative_to(self.gen) else self.out
        return self.out / 'obj' / 'replace' / src.relative_to(base).with_suffix('.o')

    def native_objects(self):
        return [self.object(s) for s in self.sources]

    def ninja(self, rt_flags, runtime, path, arg):
        """(build.ninja lines, objects) for the files outside runtime/. path, arg: those of build_kit.py's
        Kit."""
        checked = ' '.join(CHECKED_FLAGS) if self.check else ''
        native = f'{" ".join(rt_flags + NATIVE_FLAGS)} -I {arg(self.gen / "native" / "include")} -I {arg(runtime)} ' \
                 f'-include {arg(self.gen / "replaced.h")} {checked}'
        tail = ['  deps = gcc', '  depfile = $out.d', '  description = CC $in', '']
        lines = ['', 'rule cc_native', f'  command = $cc {native} -MD -MF $out.d -c $in -o $out', *tail,
                 'rule cc_checked', f'  command = $cc $genflags {checked} -MD -MF $out.d -c $in -o $out', *tail]
        edges = [(self.gen / 'replace.c', 'cc_rt')] + [(s, 'cc_native') for s in self.sources]
        if self.check:
            edges += [(self.gen / 'replace_checked.c', 'cc_checked'), (self.out / 'replace_unseen.c', 'cc_rt')]
        lines += [f'build {path(self.object(s))}: {rule} {path(s)}' for s, rule in edges]
        return lines, [self.object(s) for s, _ in edges]

    def check_symbols(self, nm):
        """Stop when a listed function has no definition; with the checker, write replace_unseen.c. The native objects are
        compiled."""
        objects = {o: symbols(nm, o) for o in self.native_objects()}
        where = {}
        for o, (defined, _) in objects.items():
            for s in defined:
                where.setdefault(s, o)
        wanted = [f for f in self.info['functions'] if f['native']]
        missing = [f'{f["symbol"]} (for {f["at"]})' for f in wanted if f['symbol'] not in where]
        if missing:
            sys.exit(f'build_game: native commit {self.commit[:12]} lists {", ".join(missing)}, but no file in its src/ '
                     'defines it (a static function does not count)')
        if self.check:
            reasons = [unseen(f['symbol'], objects, where) if f['native'] else
                       'our function is not compiled with the native sources' for f in self.info['functions']]
            text = [f'// {GENERATED_MARKER} by tools/native_build.py: replacements whose writes the check cannot see.',
                    '#include "replace.h"', 'static const char *const unseen[] = {',
                    *(f'    {json.dumps(r) if r else "NULL"},' for r in reasons), '};',
                    'const char *rt_replace_unseen(int i) { return unseen[i]; }', '']
            return '\n'.join(text), reasons
        return None, []


def symbols(nm, obj):
    """(defined, undefined) external symbols of an object."""
    r = subprocess.run([str(nm), '-P', '-g', str(obj)], capture_output=True, text=True)
    if r.returncode:
        sys.exit(f'build_game: {nm} {obj}: {r.stderr.strip()}')
    defined, undefined = set(), set()
    for line in r.stdout.splitlines():
        f = line.split()
        if len(f) < 2 or f[0].startswith('.refptr.'):   # mingw's pointer to an extern variable, whose name is listed too
            continue
        (undefined if f[1] in 'Uw' else defined).add(f[0])
    return defined, undefined


def unseen(symbol, objects, where):
    """Why the check could miss a write of the function, or None. Object by object: every function of a file counts for
    all of them, so a file that mixes both kinds is refused whole."""
    todo, seen = [where[symbol]], set()
    while todo:
        o = todo.pop()
        if o in seen:
            continue
        seen.add(o)
        for s in sorted(objects[o][1]):
            if s in where:
                todo.append(where[s])
            elif not PURE.fullmatch(s):
                return f'{o.stem}.c uses {s}, whose memory writes the check cannot see'
    return None


def nm_tool(clang):
    """llvm-nm beside the compiler, else the one on PATH."""
    p = Path(clang).with_name('llvm-nm' + Path(clang).suffix)
    return p if p.is_file() else 'llvm-nm'
