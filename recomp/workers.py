"""The worker processes that lift chunks, and how many of them.

A chunk is one task. Every worker opens the modules it needs itself and lifts one function at a time, so its memory does not
grow with the number of chunks.
"""
import collections
import multiprocessing
import multiprocessing.connection
import os
import sys
import time
import traceback
from dataclasses import dataclass
from pathlib import Path
from typing import NamedTuple

import hostmem
import outputs
from discover import open_module
from emit import Emitter, chunk_text
from liftcache import Result, digest

WORKER_MEMORY = 1536 << 20   # one worker needs up to 1.3 GiB on 1.4.3
MEMORY_SHARE = 0.8           # of the free memory for all of them
CRASH_ROUNDS = 3   # how often emit_chunks goes on with half the workers after a crash before it gives up
MAX_WORKERS = 60   # connection.wait on Windows takes at most 63 handles


class Task(NamedTuple):
    module: str
    number: int
    path: str
    functions: list   # [(entry, end)]
    key: str          # recomp/liftcache.py ChunkKeys

    @property
    def id(self):
        return self.module, self.number


@dataclass
class Lift:
    """What a worker has to know."""
    files: dict     # {module: (path, base)}
    starts: dict    # {module: function starts}
    table: object   # recomp/patches.py Table
    plt: dict       # {module: {stub: function}}
    options: dict   # of the Emitter


def pick_jobs(asked):
    """(how many workers, why)"""
    if asked:
        return asked, '--jobs'
    set_to = os.environ.get('TOTK_LIFT_JOBS', '').strip()
    if set_to.isascii() and set_to.isdigit() and int(set_to):
        return int(set_to), 'TOTK_LIFT_JOBS'
    if set_to:
        print(f'ignoring TOTK_LIFT_JOBS={set_to!r}: not a positive integer', file=sys.stderr, flush=True)
    cpus, free = os.cpu_count() or 4, hostmem.available_ram()
    if free is None:
        return cpus, f'{cpus} CPUs, free memory unknown'
    fit = max(1, int(free * MEMORY_SHARE) // WORKER_MEMORY)
    return min(cpus, fit), f'{cpus} CPUs, {free / 2**30:.1f} GiB free memory allows {fit}'


# ---------------------------------------------------------------- in a worker

class _Chunks:
    """Writes chunks. jobs: how many workers there were to be when this one started."""

    def __init__(self, lift, jobs):
        self.lift, self.jobs = lift, jobs
        self.modules = {}   # {name: (its Emitter, the bytes of the module read since the last chunk)}

    def _module(self, name):
        if name not in self.modules:
            lift, (path, base) = self.lift, self.lift.files[name]
            mod = open_module(name, path, base, lift.table)
            mod.record_reads(reads := [])   # the jump tables read what then is a constant in the C: folded.txt
            self.modules[name] = Emitter(mod, set(lift.starts[name].tolist()), **lift.table.inputs_for(name, base),
                                         plt=lift.plt.get(name), **lift.options), reads
        return self.modules[name]

    def write(self, task):
        began = time.perf_counter()
        # For the tests: every other chunk fails as on a PC without memory while there are more workers than this
        limit = os.environ.get('TOTK_LIFT_TEST_OOM_ABOVE')
        if limit and self.jobs > int(limit) and task.number % 2:
            raise MemoryError
        emitter, reads = self._module(task.module)
        for record in (emitter.stats, emitter.unsupported, reads):
            record.clear()
        text, path = chunk_text(task.module, task.number, emitter, task.functions), Path(task.path)
        result = Result(task.module, task.number, path.name, task.key, len(task.functions), len(text), dict(emitter.stats),
                        dict(emitter.unsupported), outputs.merge_ranges(reads), digest(text.encode()))
        try:
            result.written = outputs.write_if_changed(path, text)
            file = path.stat()
            result.size, result.mtime_ns = file.st_size, file.st_mtime_ns
        except OSError as e:
            result.error = f'{path}: {e}'
        result.seconds = time.perf_counter() - began
        return result


def _test_crash(number, tries):
    """Test hook: TOTK_LIFT_TEST_CRASH=<chunk>:<kind>:<times> makes the first <times> tries at that chunk fail as a
    faulty PC does: `die` ends the worker process as an access violation does, `raise` raises an error."""
    hook = os.environ.get('TOTK_LIFT_TEST_CRASH')
    if not hook:
        return
    chunk, kind, times = hook.split(':')
    if number == int(chunk) and tries < int(times):
        if kind == 'die':
            os._exit(0xC0000005 - (1 << 32) if os.name == 'nt' else 139)
        raise TypeError('test error')


def _worker(conn, lift, jobs):
    """Worker process: writes the chunks it receives until the parent sends None or is gone (the pipe closes)."""
    try:
        chunks = _Chunks(lift, jobs)
        while (job := conn.recv()) is not None:
            task, tries = job
            try:
                _test_crash(task.number, tries)
                answer = 'done', chunks.write(task)
            except MemoryError:
                answer = 'memory', None
            except (Exception, SystemExit):
                answer = 'error', traceback.format_exc()
            conn.send(answer)
            if answer[0] != 'done':
                return   # its state may be damaged: the parent takes a new process
    except (EOFError, OSError, KeyboardInterrupt):
        pass


def _exit_text(code):
    """A process exit code, in hex when it is a Windows exception code (0xC0000005: access violation)."""
    return f'0x{code & 0xFFFFFFFF:08X}' if code is not None and not -256 < code < 256 else str(code)


def emit_chunks(pending, jobs, lift):
    """Write the chunks of pending, [Task], on worker processes; yields the liftcache.Result of each. lift: a Lift.

    Not multiprocessing.Pool: when a worker process dies, Pool starts another one but never hands out the lost chunk
    again, so the lift waits for it forever. Here each worker has a pipe of its own, which closes when the process
    ends. Chunk writes are atomic and idempotent, so a lost chunk is simply written again:
    - a worker that died: its exit code is logged and the lift goes on with half the workers, CRASH_ROUNDS times;
    - out of memory: half the workers, down to one;
    - an error in the lifter: once more in a new process. The same chunk failing again is a real error.
    The lines that start with "emit:" are read by installer/steps.py (EMIT_RECOVERED, EMIT_GAVE_UP)."""
    ctx = multiprocessing.get_context('spawn')
    todo, tries, failed = collections.deque(pending), collections.Counter(), set()
    active = {}   # connection: (process, its chunk, the worker count when it started)
    target, rounds, recovered = min(jobs, MAX_WORKERS), 0, 0

    def give(conn, proc, crowd):
        task = todo.popleft()
        active[conn] = proc, task, crowd
        try:
            conn.send((task, tries[task.id]))
        except OSError:
            pass   # the process is gone: the wait below reports its closed pipe

    def halve():
        # Workers above the target finish their chunk first; failures among them belong to the crowd that is already
        # being reduced, so only a failure of the smaller crowd reduces it again.
        nonlocal target
        if len(active) >= target:
            return False
        target = max(1, target // 2)
        return True

    try:
        while todo or active:
            while todo and len(active) < target:
                conn, theirs = ctx.Pipe()
                proc = ctx.Process(target=_worker, args=(theirs, lift, target), daemon=True)
                try:
                    proc.start()
                except OSError:   # it died while it was being sent its data; the wait below reports it
                    if proc.pid is None:
                        raise
                theirs.close()   # so that the pipe closes with the process
                give(conn, proc, target)
            for conn in multiprocessing.connection.wait(list(active)):
                proc, task, crowd = active.pop(conn)
                file = Path(task.path).name
                try:
                    kind, value = conn.recv()
                except Exception:   # the pipe closed, or what came through it is damaged
                    proc.join(5)
                    if proc.is_alive():
                        proc.kill()
                        proc.join()
                    kind, value = 'died', _exit_text(proc.exitcode)
                if kind == 'done':
                    yield value
                    if todo and len(active) < target:
                        give(conn, proc, crowd)
                        continue
                    try:
                        conn.send(None)
                    except OSError:
                        pass
                    conn.close()
                    continue
                conn.close()
                todo.appendleft(task)
                tries[task.id] += 1
                if kind == 'memory':
                    if crowd == 1:   # started when no other worker was wanted
                        raise MemoryError(f'{file}: out of memory with one worker')
                    if halve():
                        print(f'emit: out of memory with {crowd} workers, retrying with {target}', file=sys.stderr, flush=True)
                elif kind == 'died':
                    recovered += 1
                    print(f'emit: a worker process crashed with exit code {value} while it wrote {file}',
                          file=sys.stderr, flush=True)
                    if halve():
                        rounds += 1
                        if rounds > CRASH_ROUNDS:
                            raise SystemExit(f'emit: gave up: worker processes keep crashing, the last one with exit '
                                             f'code {value} in {file}')
                        print(f'emit: retrying with {target}', file=sys.stderr, flush=True)
                else:
                    print(value, file=sys.stderr, flush=True)
                    if task.id in failed:
                        raise SystemExit(f'{file}: failed twice: {value.strip().splitlines()[-1]}')
                    failed.add(task.id)
                    recovered += 1
                    print(f'emit: {file} failed; trying it again in a new process', file=sys.stderr, flush=True)
        if recovered:
            print(f'emit: recovered from {recovered} failure{"s" if recovered != 1 else ""} that did not repeat',
                  file=sys.stderr, flush=True)
    finally:   # after an error, or a cancel: the workers still running are of no use
        for conn, (proc, *_) in active.items():
            proc.kill()
            conn.close()
