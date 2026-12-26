"""runtime/dispatch.c and runtime/hostfn.c with made-up modules (dispatch_check.c), in both calling conventions of lifted code.

Usage: dispatch_check.py [--cc CLANG] [--runtime FOLDER]
Every wrong table and wrong jump has to end the program with exit code 70, and versions with a planted fault have to fail.
"""
import argparse
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import platform_layer

ROOT = Path(__file__).resolve().parent.parent
FATAL = [*range(1, 15), *range(20, 31)]
CONVENTIONS = {'platform': [], 'system-v': ['-DRT_LIFTED_ABI=2', '-mno-red-zone']}
FAULTS = {   # name: file, its line, the wrong one
    'the low bits ignored': ('dispatch.c', 'return at >> 2 | at << 62;', 'return at >> 2;'),
    'one slot too many': ('dispatch.c', 'if (slot < table.slots && table.offsets[slot])', 'if (slot <= table.slots + 16384 && table.offsets[slot])'),
    'the last slot missing': ('dispatch.c', '/ 4 + 1;', '/ 4;'),
    'the first function at offset 0': ('dispatch.c', '(uintptr_t)host.low - 1;', '(uintptr_t)host.low;'),
    'no preemption at a jump': ('dispatch.c', 'if (__builtin_expect(c->thread && kern_preempt_pending(c->thread), 0))', 'if (0)'),
    'no return by a jump': ('dispatch.c', 'if (c->pc != c->x[30] || !module_of(c->pc)) nowhere(c);', 'nowhere(c);'),
    'hooks of another page': ('dispatch.c', 'hook_pages[i].fn[pc % HOOK_PAGE / 4]', 'hook_pages[0].fn[pc % HOOK_PAGE / 4]'),
    'hooks in modules': ('dispatch.c', 'if (m) rt_fatal(', 'if (0) rt_fatal('),
    'overlapping modules': ('dispatch.c', '< modules[i - 1]->size)', '< 0)'),
    'modules not sorted': ('dispatch.c', 'qsort(modules', '(void)by_base; if (0) qsort(modules'),
    'a start twice': ('dispatch.c', 'next = a + 4;', 'next = a;'),
    'a slot outside the GOT': ('dispatch.c', 'at < m->size && m->size - at >= 8', '1'),
    'host words not told apart': ('dispatch.c', '< RT_PLT_HOSTFN_SLOTS ? HOST', '< RT_PLT_HOSTFN_SLOTS + 0x1000 ? HOST'),
    'lines without end': ('dispatch.c', '__atomic_fetch_add(&lines, 1, __ATOMIC_RELAXED) < MOST_LINES', '1'),
    'every name a new function': ('hostfn.c', '|| strcmp(functions[i].name, name)', '|| functions[i].name != name'),
    'one function for all its names': ('hostfn.c', '(functions[i].fn != fn || strcmp(functions[i].name, name))', 'functions[i].fn != fn'),
    'an address between two functions': ('hostfn.c', 'i = at >> 4 | at << 60;', 'i = at >> 4;'),
    'files read on the core': ('hostfn.c', 'if (__builtin_expect(f->waits != 0, 0))', 'if (0)'),
    'the count of host calls stays': ('hostfn.c', 'int left = *depth - 1;', 'int left = *depth;'),
    'an inner call gives the core up': ('hostfn.c', '&& !left)', ')'),
    'the outermost call does not': ('hostfn.c', '&& !left) kern_host_left(thread);', '&& left < 0) kern_host_left(thread);'),
    'x30 not restored': ('hostfn.c', 'c->x[30] = return_to;', ''),
    'pc not restored': ('hostfn.c', 'c->pc = pc;', ''),
    'calls always counted': ('hostfn.c', 'if (__builtin_expect(rt_trace & (RT_TRACE_HOSTCALL | RT_TRACE_HOSTCOUNT), 0))', ''),
    'added overrides come last': ('hostfn.c', 'for (int i = 0; i < added_count; i++)', 'if (!linked(0, name)) for (int i = 0; i < added_count; i++)'),
    'observers for overrides': ('hostfn.c', 'return linked(1, name);', 'return linked(0, name);'),
    'late functions': ('hostfn.c', 'if (sealed) rt_fatal("host', 'if (0) rt_fatal("host'),
}


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    ap.add_argument('--runtime', type=Path, default=ROOT / 'runtime')
    a = ap.parse_args()
    parent = Path(tempfile.gettempdir()) / 'totk-tests'   # as in platform_test.py
    parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent, ignore_cleanup_errors=True) as folder:
        work = Path(folder)
        flags = ['-Wall', '-D_WIN32_WINNT=0x0A00', '-I', str(a.runtime), *platform_layer.flags(work)]

        def cc(source, out, *more):
            subprocess.run([a.cc, *more, *flags, '-c', str(source), '-o', str(out)], check=True)
            return str(out)

        def link(name, *objects):
            exe = work / f'{name}.exe'
            subprocess.run([a.cc, *objects, '-o', str(exe), *platform_layer.LIBS], check=True)
            return exe

        def run(exe, *args):
            try:
                r = subprocess.run([str(exe), *map(str, args)], capture_output=True, text=True, timeout=20)
                return r.returncode, r.stdout
            except subprocess.TimeoutExpired:
                return 'no end', ''

        def all_of(exe):
            code, out = run(exe)
            wrong = [f'the main part: {code} {out}'] if code else []
            return wrong + [f'fatal case {n}: {c} {o}' for n in FATAL for c, o in [run(exe, n)] if c != 70 or 'FATAL: ' not in o]

        with ThreadPoolExecutor(4) as pool:
            layer = [pool.submit(cc, s, work / f'{Path(s).stem}.o') for s in (*platform_layer.sources(), work / 'stub.c')]
            part = {(n, f): pool.submit(cc, (ROOT / 'tests' if f == 'dispatch_check.c' else a.runtime) / f, work / f'{n}-{f}.o', *more)
                    for n, more in CONVENTIONS.items() for f in ('dispatch.c', 'hostfn.c', 'dispatch_check.c')}
            layer = [o.result() for o in layer]
            part = {k: o.result() for k, o in part.items()}
            wrong = []
            for n in CONVENTIONS:
                wrong += all_of(link(n, *layer, *(o for (m, _), o in part.items() if m == n)))
            print(f'{len(CONVENTIONS)} calling conventions, {len(FATAL)} fatal cases each: {len(wrong)} wrong', *wrong, sep='\n')
            if a.runtime != ROOT / 'runtime':
                return int(bool(wrong))

            def fault(item):
                i, (name, (file, old, new)) = item
                text = (a.runtime / file).read_text('utf-8')
                if text.count(old) != 1:
                    return f'{name}: its line is not in {file} once'
                source = work / f'fault{i}.c'
                source.write_text(text.replace(old, new), 'utf-8')
                mine = cc(source, work / f'fault{i}.o', '-w', *CONVENTIONS['system-v'])
                exe = link(f'fault{i}', *layer, mine, *(o for (m, f), o in part.items() if m == 'system-v' and f != file))
                return None if all_of(exe) else f'{name}: not noticed'

            missed = [m for m in pool.map(fault, enumerate(FAULTS.items())) if m]
        print(f'{len(FAULTS) - len(missed)} of {len(FAULTS)} planted faults noticed', *missed, sep='\n')
        return int(bool(wrong or missed))


if __name__ == '__main__':
    sys.exit(main())
