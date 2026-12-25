"""The guest's memory (runtime/memory.c, mem_map.c, mem_pages.c, mem_kernel.c) against a model with a record per page (memory_check.c).

Usage: memory_check.py [--cc CLANG] [--runtime FOLDER] [--rounds N] [--seeds N]
Versions with a planted fault have to fail.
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
WIN = os.name == 'nt'
FILES = ('memory.c', 'mem_map.c', 'mem_pages.c', 'mem_kernel.c')
LAYOUT = '#pragma once\n#define MOD_MAIN_BASE 0x7000000000ull\n'
FAULTS = {   # name: file, its line, the wrong one
    'neighbours stay apart': ('mem_map.c', 'before.at >= at || !same_kind(before.kind, kind)', '1'),
    'different owners merge': ('mem_map.h', ' && a.owner == b.owner', ''),
    'the rest of a block is lost': ('mem_map.c', 'if (end < rest) {', 'if (0) {'),
    'the block after is not merged': ('mem_map.c', 'last++;   //', '//'),
    'the list does not grow': ('mem_map.c', 'm->room *= 2;', ''),
    'a wrong block at its first address': ('mem_map.c', 'm->list[middle].at <= a', 'm->list[middle].at < a'),
    'mapping counts what is there': ('memory.c', 'if (b.kind.state == FREE) missing', 'missing'),
    'the pool is not a limit': ('memory.c', '<= layout.pool;', '<= layout.pool + 64 * GIB;'),
    'the heap is not counted': ('memory.c', 'missing + mapped_bytes + pages_heap_size()', 'missing + mapped_bytes'),
    'mapping over a moved stack': ('memory.c', 'if (b.kind.state != FREE) continue;', 'if (b.kind.perm) continue;'),
    'unmapping under a moved stack': ('memory.c', 'moved |= b.kind.attr == MOVED;', ';'),
    'moving a stack twice': ('memory.c', '&& !b.kind.attr;', ';'),
    'a stack that is not copied back': ('memory.c', 'memcpy(host(from), host(to), n);', ''),
    'a stack that is not copied': ('memory.c', 'memcpy(host(to), host(from), n);', ''),
    'the wrong stack unmapped': ('memory.c', ' || stack.kind.owner != from', ''),
    'a part of a stack unmapped': ('memory.c', ' || stack.end != to + n', ''),
    'the old place stays readable': ('memory.c', 'pages_protect(from, n, PLAT_PROT_NONE', 'pages_protect(from, n, PLAT_PROT_READ'),
    'a stack over the main one': ('memory.c', 'main_stack_in(to, n) ? WRONG_STATE : ', ''),
    'the main stack has no memory': ('memory.c', 'pages_commit(at, n, "the main thread\'s stack");', ''),
    'a final permission changed': ('memory.c', 'open &= !(b.kind.attr & PERMISSION_LOCKED);', ';'),
    'plugins cannot write': ('memory.c', 'perm == READ && mem_plugin_writes', '0 && mem_plugin_writes'),
    'the pool always held down': ('memory.c', 'rt_game_version != 121 || ', ''),
    'TOTK_APP_POOL held down': ('memory.c', ' || cfg_get("TOTK_APP_POOL")) return;', ') return;'),
    "co-op's share told to the game": ('memory.c', 'layout.pool - res_coop_pool_extra_bytes()', 'layout.pool'),
    'the constants executable': ('memory.c', '(MemKind){CODE, READ, 0, owner}', '(MemKind){CODE, READ_EXECUTE, 0, owner}'),
    'frozen pages stay writable': ('mem_pages.c', 'turn_pages(a, PLAT_PROT_RW, PLAT_PROT_READ)', '1'),
    'other pages freeze': ('mem_pages.c', 'if (state != from || n == MOST_RUNS) return 0;', 'if (state != from) continue;\n        if (n == MOST_RUNS) return 0;'),
    'a commit leaves a block frozen': ('mem_pages.c', '    thaw_range(r->a, r->n, AWAKE);\n', ''),
    'a thawed block freezes at once': ('mem_pages.c', 'thaw_range(a, n, time_mark());', 'thaw_range(a, n, AWAKE);'),
    'a late fault is a crash': ('mem_pages.c', 'blocks[i] == FROZEN || plat_mem_state(page, page + PAGE, &end) == PLAT_PROT_RW;', 'blocks[i] == FROZEN;'),
    'a refused commit ends the game': ('mem_pages.c', 'if (!rt_oom_wait(text, n, try_commit, &r))', ''),
    'the lazy heap keeps chunks': ('mem_pages.c', '__atomic_store_n(&has_chunk[i], 0, __ATOMIC_RELEASE);', ''),
    'chunks of a range forgotten': ('mem_pages.c', '(end - heap.base + CHUNK - 1) / CHUNK', '(end - heap.base) / CHUNK'),
    'a block of the wrong size': ('mem_kernel.c', '64 - __builtin_clzll(size - 1)', '63 - __builtin_clzll(size - 1)'),
    'blocks not aligned': ('mem_kernel.c', 'size > align ? size : align', 'size'),
    'blocks not cleared': ('mem_kernel.c', 'return memset(block, 0, size ? size : 1);', 'return block;'),
}
ONLY_WINDOWS = {'the lazy heap keeps chunks', 'chunks of a range forgotten'}


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    ap.add_argument('--runtime', type=Path, default=ROOT / 'runtime')
    ap.add_argument('--rounds', type=int, default=12000)
    ap.add_argument('--seeds', type=int, default=4)
    a = ap.parse_args()
    parent = Path(tempfile.gettempdir()) / 'totk-tests'   # as in platform_test.py
    parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent, ignore_cleanup_errors=True) as folder:
        work = Path(folder)
        (work / 'layout.h').write_text(LAYOUT)
        flags = ['-D_WIN32_WINNT=0x0A00', *platform_layer.flags(work)]

        def cc(source, out, headers, *more):
            subprocess.run([a.cc, *more, '-I', str(headers), *flags, '-c', str(source), '-o', str(out)], check=True)
            return str(out)

        def link(name, *objects):
            exe = work / f'{name}.exe'
            subprocess.run([a.cc, *objects, '-o', str(exe), *platform_layer.LIBS], check=True)
            return exe

        def run(exe, seed, **settings):
            env = {k: v for k, v in os.environ.items() if not k.startswith('TOTK_')} | settings
            try:
                r = subprocess.run([str(exe), str(seed), str(a.rounds)], capture_output=True, text=True, timeout=60, env=env)
                return '' if r.returncode == 0 else f'seed {seed} {settings}: exit {r.returncode:#x}\n{r.stdout}'
            except subprocess.TimeoutExpired:
                return f'seed {seed} {settings}: no end'

        # Settings, and whether they are for 1.2.1; the small pool is one the game's requests reach the end of
        cases = [({}, 1), ({'HEAP_KNOWN': '1'}, 1), ({'TOTK_APP_POOL': '0x1c00000'}, 1), ({'TOTK_APP_POOL': '0x110000000'}, 1), ({}, 0)]
        cases += [({'TOTK_HEAP_LAZY': '1'}, 1)] if WIN else []

        with ThreadPoolExecutor(4) as pool:
            layer = [pool.submit(cc, s, work / f'{Path(s).stem}.o', ROOT / 'runtime') for s in (*platform_layer.sources(), work / 'stub.c')]
            parts = {f: pool.submit(cc, a.runtime / f, work / f'{f}.o', a.runtime, '-Wall') for f in FILES if (a.runtime / f).exists()}
            text = (ROOT / 'tests/memory_check.c').read_text('utf-8')
            (work / 'later.c').write_text(text.replace('rt_game_version = 121', 'rt_game_version = 143'), 'utf-8')
            tests = [pool.submit(cc, s, work / f'test{i}.o', a.runtime) for i, s in enumerate((work / 'later.c', ROOT / 'tests/memory_check.c'))]
            layer, tests = [o.result() for o in layer], [o.result() for o in tests]
            parts = {f: o.result() for f, o in parts.items()}

            def exes(name, objects):
                return [link(f'{name}-{i}', *layer, t, *objects.values()) for i, t in enumerate(tests)]

            ours = exes('ours', parts)
            runs = [pool.submit(run, ours[is_121], seed, **settings) for seed in range(1, a.seeds + 1) for settings, is_121 in cases]
            wrong = [w for w in (r.result() for r in runs) if w]
            print(f'{len(runs)} runs of {a.rounds} calls, {len(wrong)} wrong', *wrong, sep='\n')
            if a.runtime != ROOT / 'runtime':
                return int(bool(wrong))

            def fault(item):
                i, (name, (file, old, new)) = item
                source = (a.runtime / file).read_text('utf-8')
                if source.count(old) != 1:
                    return f'{name}: its line is in {file} {source.count(old)} times'
                mine = work / f'fault{i}'
                mine.mkdir()
                (mine / file).write_text(source.replace(old, new), 'utf-8')
                again = [f for f in FILES if f == file or file.endswith('.h')]   # a changed header: all that may read it
                for f in again:
                    if f != file:
                        (mine / f).write_bytes((a.runtime / f).read_bytes())
                objects = parts | {f: cc(mine / f, mine / f'{f}.o', a.runtime, '-w', '-iquote', str(mine)) for f in again}
                exe = exes(f'fault{i}', objects)
                return None if any(run(exe[is_121], 1, **settings) for settings, is_121 in cases) else f'{name}: not noticed'

            if os.environ.get('NO_FAULTS'):
                return int(bool(wrong))
            faults = {k: v for k, v in FAULTS.items() if WIN or k not in ONLY_WINDOWS}
            missed = [m for m in pool.map(fault, enumerate(faults.items())) if m]
        print(f'{len(faults) - len(missed)} of {len(faults)} planted faults noticed', *missed, sep='\n')
        return int(bool(wrong or missed))


if __name__ == '__main__':
    sys.exit(main())
