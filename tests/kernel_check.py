"""The kernel (runtime/kernel.c, runtime/kern_*.c) on real threads (kernel_check.c).

Usage: kernel_check.py [--cc CLANG] [--runtime FOLDER] [--seeds N] [--time]
Versions with a planted fault have to fail. --time measures instead.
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
FILES = ('kernel.c', 'kern_wait.c', 'kern_object.c', 'kern_core.c', 'kern_interrupt.c', 'kern_thread.c', 'kern_fiber.c', 'kern_trace.c')
FAULTS = {   # name: file, its line, the wrong one, the parts that notice
    'first come, not best': ('kern_wait.c', '(uint64_t)t->priority << 56 | kern_number()', 'kern_number()', 'order'),
    'last come first': ('kern_wait.c', '->wait.rank < w->rank', '->wait.rank >> 56 < w->rank >> 56', 'order'),
    'a new priority does not move it': ('kernel.c', 'wait_requeue(it); ', '', 'order'),
    'no bit for more waiters': ('kern_wait.c', '(new->wait.next ? WAITERS : 0)', '0', 'order'),
    'always the bit': ('kern_wait.c', '(new->wait.next ? WAITERS : 0)', 'WAITERS', 'order'),
    'the key after the mutex': ('kern_wait.c', '    store(key, 1);\n    pass_on(mutex);\n', '    pass_on(mutex);\n    kern_unlock();\n    for (int i = 0; i < 300; i++) plat_pause();\n    kern_lock();\n    store(key, 1);\n', 'signals'),
    'the key stays': ('kern_wait.c', 'if (!t) store(key, 0);', '', 'order'),
    'the key goes too soon': ('kern_wait.c', 'if (!t) store(key, 0);', 'store(key, 0);', 'order'),
    'a signal without the mutex': ('kern_wait.c', '    if (!now) {\n', '    if (1) {\n', 'order'),
    'one signal wakes two': ('kern_wait.c', 'for (int n = 0; t && (count <= 0 || n < count); n++) {\n        take', 'for (int n = 0; t && (count <= 0 || n <= count); n++) {\n        take', 'order'),
    'all minus 1': ('kern_wait.c', '? -2u :', '? -1u :', 'order'),
    'more waiters than count': ('kern_wait.c', 'waiting <= count ? -1u : 0', '-1u', 'order'),
    'no decrement': ('kern_wait.c', 'now - 1)', 'now)', 'order'),
    'a time-out too soon': ('kern_wait.c', 'if (now >= end) {', 'if (now + 400000 >= end) {', 'objects'),
    'a time-out that stays in the queue': ('kern_wait.c', 'wait_end(t, TIMED_OUT);', '{ t->over = 1; w->result = TIMED_OUT; w->kind = KERN_WAIT_NONE; }', 'objects storm'),
    'wake-ups get lost': ('kern_wait.c', 'if (t != kern_self) plat_cond_signal(&t->wake_up);', '', 'order'),
    'no time counts as woken': ('kern_wait.c', 'if (!ns) return TIMED_OUT;', 'if (!ns) return DONE;', 'objects'),
    'only one waits for the event': ('kern_object.c', 'if (t->wait.objects[i] == o) {', 'if (t->wait.objects[0] == o) {', 'objects'),
    'a poll uses the cancellation up': ('kern_object.c', 'else if (!ns) result = TIMED_OUT;', 'else if (!ns) result = TIMED_OUT, t->cancelled = 0;', 'objects'),
    'no regard for cancellations': ('kern_object.c', 'else if (t) t->cancelled = 1;', '', 'objects'),
    'a wait lets its objects go': ('kern_object.c', 'for (int i = 0; i < count; i++) objects[i]->references++;', 'if (0) objects[0]->references++;', 'objects'),
    'handles are not used again': ('kern_object.c', 'if (i < maybe_free) maybe_free = i;', '', 'objects'),
    'a gone system event is signalled': ('kern_object.c', 'exists(event) ? handle_get', '1 ? handle_get', 'objects'),
    'four cores': ('kern_int.h', 'CORES = 3,', 'CORES = 4,', 'storm'),
    'cores that are not allowed': ('kern_core.c', 'return (int)(t->cores >> core & 1);', 'return 1;', 'storm way'),
    'the first that waits, not the best': ('kern_core.c', 'if (at < best) best = at, pick = p;', 'if (at < UINT64_MAX) best = at, pick = p;', 'yield'),
    'nobody is asked': ('kern_core.c', '__atomic_store_n(&t->rival->preempt, 1, __ATOMIC_RELEASE);', '', 'way'),
    'equals have to go': ('kern_core.c', 'waits_for(t, thread_priority(t) - 1)', 'waits_for(t, thread_priority(t))', 'way'),
    'a yield keeps the core': ('kern_core.c', 'int leaves = t->core >= 0 && waits_for(t, thread_priority(t));', 'int leaves = 0;', 'yield'),
    'nothing is lent': ('kern_wait.c', 'return !t->contended || !kern_inherits ?', 'return 1 ?', 'way'),
    'lent to the next one only': ('kern_wait.c', 'lent(t, 8)', 'lent(t, 1)', 'way'),
    'spin locks are interrupted': ('kern_interrupt.c', '!__atomic_load_n(&state[0], __ATOMIC_RELAXED)', '1', 'way'),
    'nobody tells the spin lock': ('kern_interrupt.c', '__atomic_store_n(&state[1], 1, __ATOMIC_RELAXED);', '', 'way'),
    'the flags are lost': ('kern_interrupt.c', '"popfq\\n"', '"leaq 8(%rsp), %rsp\\ncmpq %rsp, %rsp\\n"', 'way'),
    'half of the vectors': ('kern_interrupt.c', '#define VECTOR "%ymm"', '#define VECTOR "%xmm"', 'way'),
    'the rounding is lost': ('kern_interrupt.c', '"ldmxcsr 32(%rsp)\\n"', '', 'way'),
    'a register is lost': ('kern_interrupt.c', 'r11, r10, r9, r8, rdi, rsi, rdx, rcx, rax\\n"\n        "popq', 'r10, r11, r9, r8, rdi, rsi, rdx, rcx, rax\\n"\n        "popq', 'way'),
    'fibers without the thread': ('kern_fiber.c', '    c->tpidrro = from->tpidrro;\n', '', 'fibers'),
    'the depth goes to the wrong thread': ('kern_fiber.c', 'arrive()->host_depth = depth;', 'arrive(), t->host_depth = depth;', 'fibers'),
    'a fiber stays in use': ('kern_fiber.c', 'if (t->left) __atomic_store_n(&t->left->in_use, 0, __ATOMIC_RELEASE);', '', 'fibers'),
    'the end of a thread is silent': ('kern_thread.c', '    object_signal(&t->object);\n', '    t->object.signaled = 1;\n', 'objects'),
}


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    ap.add_argument('--runtime', type=Path, default=ROOT / 'runtime')
    ap.add_argument('--seeds', type=int, default=3)
    ap.add_argument('--time', action='store_true')
    ap.add_argument('--keep', type=Path, help='only build the test, as this file')
    ap.add_argument('--only', default='', help='only the planted faults with this in their name')
    a = ap.parse_args()
    ours = a.runtime == ROOT / 'runtime'
    parent = Path(tempfile.gettempdir()) / 'totk-tests'   # as in platform_test.py
    parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent, ignore_cleanup_errors=True) as folder:
        work = Path(folder)
        flags = platform_layer.flags(work)

        def cc(source, out, headers, *more):
            subprocess.run([a.cc, *more, '-I', str(headers), *flags, '-c', str(source), '-o', str(out)], check=True)
            return str(out)

        def link(name, *objects):
            exe = work / f'{name}.exe'
            subprocess.run([a.cc, *objects, '-o', str(exe), *platform_layer.LIBS], check=True)
            return exe

        def run(exe, *arguments, **settings):
            env = {k: v for k, v in os.environ.items() if not k.startswith('TOTK_')} | settings | ({} if ours else {'OLD_KERNEL': '1'})
            r = subprocess.run([str(exe), *map(str, arguments)], capture_output=True, text=True, env=env)
            return r.returncode, f'{arguments} {settings}: exit {r.returncode:#x}\n{r.stdout}'

        with ThreadPoolExecutor(4) as pool:
            fixed = [pool.submit(cc, s, work / f'{Path(s).stem}.o', ROOT / 'runtime') for s in (*platform_layer.sources(), work / 'stub.c')]
            fixed.append(pool.submit(cc, ROOT / 'tests/kernel_check.c', work / 'test.o', a.runtime, *([] if ours else ['-DOLD'])))
            parts = {f: pool.submit(cc, a.runtime / f, work / f'{f}.o', a.runtime, '-Wall') for f in FILES if (a.runtime / f).exists()}
            fixed, parts = [o.result() for o in fixed], {f: o.result() for f, o in parts.items()}
        exe = link('ours', *fixed, *parts.values())
        if a.keep:
            a.keep.write_bytes(exe.read_bytes())
            return 0
        if a.time:
            for _ in range(3):
                print(run(exe, 1, 'time')[1])
            return 0
        # Two at a time: each run wants several processors
        with ThreadPoolExecutor(2) as pool:
            cases = [((seed,), {}) for seed in range(1, a.seeds + 1)] + [((7, 'way', 'storm'), {'TOTK_ASYNC_PREEMPT': m}) for m in '02']
            cases += [((8, 'returns'), {}), ((9, 'storm', 'order'), {'TOTK_KSPIN_US': '0'}), ((10, 'storm'), {'TRACED': '1'})]
            results = list(pool.map(lambda x: run(exe, *x[0], **x[1]), cases))
        wrong = [text for code, text in results if code]
        print(f'{len(cases)} runs, {len(wrong)} wrong', *wrong, sep='\n')
        if not ours or os.environ.get('NO_FAULTS'):
            if os.environ.get('SHOW'):
                print(*(t for _, t in results), sep='\n')
            return int(bool(wrong))

        def fault(item):
            i, (name, (file, old, new, noticed_by)) = item
            source = (a.runtime / file).read_text('utf-8')
            if source.count(old) != 1:
                return f'{name}: its line is in {file} {source.count(old)} times'
            mine = work / f'fault{i}'
            mine.mkdir()
            (mine / file).write_text(source.replace(old, new), 'utf-8')
            again = [f for f in FILES if f == file or file.endswith('.h')]
            for f in again:
                if f != file:
                    (mine / f).write_bytes((a.runtime / f).read_bytes())
            objects = parts | {f: cc(mine / f, mine / f'{f}.o', a.runtime, '-w', '-iquote', str(mine)) for f in again}
            # Most show with the first seed; one that needs luck gets more on a busy PC
            bad = link(f'fault{i}', *fixed, *objects.values())
            return None if any(run(bad, seed, *noticed_by.split())[0] for seed in range(1, 7)) else f'{name}: not noticed'

        faults = {k: v for k, v in FAULTS.items() if a.only in k}
        with ThreadPoolExecutor(4) as pool:
            missed = [m for m in pool.map(fault, enumerate(faults.items())) if m]
        print(f'{len(faults) - len(missed)} of {len(faults)} planted faults noticed', *missed, sep='\n')
        return int(bool(wrong or missed))


if __name__ == '__main__':
    sys.exit(main())
