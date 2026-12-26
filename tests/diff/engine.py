"""Runs C that recomp/ writes next to Unicorn on the original ARM64 code and compares what both leave behind.

A test gives a Suite and a list of Programs: a few guest instructions at an address and the C for them. compare() divides
the programs among worker processes. Each compiles its share into a library with native.c, loads it, and gives Unicorn the
same memory: the images (read only) are shared, the scratch buffer exists once for each side. Then every program runs
from random registers on both sides, and all registers, the flags, the PC and the buffer have to be the same.

A failing case is made simpler before it is shown: every register that is not needed for the difference becomes 0. A
program that crashes or hangs its worker is a failure of that program, and a new worker does the rest.

Unicorn is a Cortex-A57 like the Switch's CPU, unless the suite names another model.
"""
import argparse
import ctypes
import multiprocessing as mp
import os
import platform
import struct
import subprocess
import time
from collections import Counter
from dataclasses import dataclass
from pathlib import Path

import numpy as np
import unicorn as uc
from unicorn import arm64_const as A
from unicorn.unicorn_py3.unicorn import uclib

from common import ROOT, compiler, compiler_env, scratch
from build_kit import Kit
import values

BUF, BUF_SIZE = 0x7200000000, 0x20000
BUF_MIDDLE = BUF + 0x4000      # base registers point here: negative offsets reach 1 KiB, scaled ones 64 KiB
PAGE = 0x10000
# struct State of native.c in 64-bit words
X, SP, NZCV, PC, FPCR, ENDED, V, STATE = slice(0, 31), 31, 32, 33, 34, 35, slice(36, 100), 100
STILL = 0x5EA1ED0000000001     # the C's PC at the start: code without a branch leaves c->pc alone
ENDINGS = 'returned', 'ran into a trap', 'made too many calls'
SILENCE = 60       # seconds without a finished case after which a program counts as hanging
RESTARTS = 25      # crashes after which a share is given up
XREGS = [*range(A.UC_ARM64_REG_X0, A.UC_ARM64_REG_X0 + 29), A.UC_ARM64_REG_X29, A.UC_ARM64_REG_X30]
QREGS = list(range(A.UC_ARM64_REG_Q0, A.UC_ARM64_REG_Q0 + 32))


def aligned(words):
    """Zeroed 64-bit words on a 16-byte boundary, as native.c's vectors need it."""
    raw = np.zeros(words + 2, dtype=np.uint64)
    skip = (-raw.ctypes.data % 16) // 8
    return raw[skip:skip + words]


@dataclass
class Program:
    label: str               # how to name it in a report
    pc: int
    size: int                # bytes
    body: str                # C statements on `Cpu *c`, or whatever Suite.source makes of it
    words: tuple = ()        # its instructions, for Suite.prepare
    branch: bool = False     # the last instruction may go elsewhere
    data: object = None


class Suite:
    """What differs between the tests. It is sent to the workers, so it holds plain data only."""
    name = 'suite'
    model = A.UC_CPU_ARM64_A57
    prelude = ''             # C before the includes
    flags = True             # whether NZCV counts at the end
    pc = True                # and the PC
    every = False            # whether each program needs a case that counts

    def __init__(self, images=()):
        self.images = list(images)      # (address, file)

    def source(self, programs):
        """The C of a share: the programs' functions and the table `tests`."""
        out = [self.prelude, '#include "cpu.h"\n']
        out += [f'static void RT_LIFTED t{k}(CpuB *cb) {{ Cpu *const c = rt_cpu(cb); {p.body} }}\n' for k, p in enumerate(programs)]
        return ''.join(out) + table(f't{k}' for k in range(len(programs)))

    def buffer(self, rng):
        return rng.bytes(BUF_SIZE)

    def begin(self, bench):
        """Called once in each worker."""

    def prepare(self, program, state, pool):
        """Changes random registers so that the program can run from them. state: a row of words, see X to V."""

    def reference(self, bench, program):
        """Runs the program on Unicorn from bench.theirs and leaves the result there. False: this case does not count."""
        return bench.emulate(program)

    def explain(self, bench, program):
        """Further differences: lines of text."""
        return []


def table(names):
    names = list(names)
    return f'const LiftedFn tests[] = {{{", ".join(names)}}};\nconst unsigned test_count = {len(names)};\n'


class Bench:
    """The two machines of a worker."""

    def __init__(self, suite, library, seed):
        lib = ctypes.CDLL(str(library))
        lib.native_map.restype, lib.native_settle.restype = ctypes.c_void_p, ctypes.c_int64
        self.lib, self.suite = lib, suite
        self.mu = mu = uc.Uc(uc.UC_ARCH_ARM64, uc.UC_MODE_ARM)
        mu.ctl_set_cpu_model(suite.model)
        mu.reg_write(A.UC_ARM64_REG_CPACR_EL1, 3 << 20)   # FP and SIMD on
        for address, file in suite.images:
            data = Path(file).read_bytes()
            size = -(-len(data) // PAGE) * PAGE
            at = self.map(address, size)
            ctypes.memmove(at, data, len(data))
            lib.native_protect(ctypes.c_void_p(at), ctypes.c_size_t(size))
            mu.mem_map_ptr(address, size, uc.UC_PROT_READ | uc.UC_PROT_EXEC, at)
        first = suite.buffer(np.random.default_rng([seed, 7]))
        self.buffers = [ctypes.c_void_p(self.map(a, BUF_SIZE)) for a in (BUF, 0, 0)]   # ours, Unicorn's, the first contents
        for b in self.buffers:
            ctypes.memmove(b, first, BUF_SIZE)
        mu.mem_map_ptr(BUF, BUF_SIZE, uc.UC_PROT_READ | uc.UC_PROT_WRITE, self.buffers[1].value)
        self.start, self.ours, self.theirs = aligned(STATE), aligned(STATE), aligned(STATE)
        fields = [*zip(XREGS, range(31)), (A.UC_ARM64_REG_SP, SP), (A.UC_ARM64_REG_NZCV, NZCV),
                  *zip(QREGS, range(V.start, V.stop, 2))]
        self.write = self.registers([*fields, (A.UC_ARM64_REG_FPCR, FPCR)])
        self.read = self.registers([*fields, (A.UC_ARM64_REG_PC, PC)])
        self.buffer_at = None
        self.pool = values.Pool(np.random.default_rng([seed, 1]))
        suite.begin(self)

    def map(self, address, size):
        at = self.lib.native_map(ctypes.c_uint64(address), ctypes.c_size_t(size))
        if not at:
            raise SystemExit(f'cannot map {size:#x} bytes at {address:#x}')
        return at

    def registers(self, fields):
        """The arguments of uc_reg_read_batch and uc_reg_write_batch for registers at their places in self.theirs."""
        n, at = len(fields), self.theirs.ctypes.data
        return (self.mu._uch, (ctypes.c_int * n)(*(r for r, _ in fields)),
                (ctypes.c_void_p * n)(*(at + 8 * word for _, word in fields)), n)

    def put(self):
        """self.theirs into Unicorn's registers; result() is the way back."""
        uclib.uc_reg_write_batch(*self.write)

    def words(self, at, size):
        return struct.unpack(f'<{size // 4}I', self.mu.mem_read(at, size))

    @staticmethod
    def xreg(n):
        return XREGS[n]

    def emulate(self, program):
        self.put()
        end = program.pc + program.size
        count = program.size // 4 if program.branch else 0
        error = uclib.uc_emu_start(self.mu._uch, ctypes.c_uint64(program.pc), ctypes.c_uint64(0 if program.branch else end),
                                   ctypes.c_uint64(0), ctypes.c_size_t(count))
        self.result()
        return error == uc.UC_ERR_OK

    def result(self):
        self.theirs[NZCV] = 0
        uclib.uc_reg_read_batch(*self.read)
        self.theirs[NZCV] &= np.uint64(0xF0000000)

    def settle(self):
        """Compares the two buffers and gives both their first contents again."""
        return self.lib.native_settle(*self.buffers, ctypes.c_size_t(BUF_SIZE))

    def run(self, k, program):
        """One case from self.start. None: it does not count. Else whether both sides agree."""
        self.theirs[:] = self.start
        counts = self.suite.reference(self, program)
        if counts:
            self.ours[:] = self.start
            self.ours[PC] = STILL
            try:
                self.made, self.crash = self.lib.native_run(k, ctypes.c_void_p(self.ours.ctypes.data)), None
            except OSError as e:     # Windows hands a bad access of the C on as an exception; elsewhere it is a crash
                self.crash = str(e)
                self.settle()
                return False
            if self.ours[PC] == STILL:
                self.ours[PC] = program.pc + program.size
            if not self.suite.pc:
                self.ours[PC] = self.theirs[PC] = 0
            if not self.suite.flags:
                self.ours[NZCV] = self.theirs[NZCV] = 0
            self.theirs[ENDED] = 0
        self.buffer_at = self.settle()
        if not counts:
            return None
        return self.buffer_at < 0 and self.ours.tobytes() == self.theirs.tobytes() and not self.suite.explain(self, program)

    def differences(self, program):
        """The outcome of the last case in words."""
        if self.crash:
            return [self.crash]
        ours, theirs = [int(v) for v in self.ours], [int(v) for v in self.theirs]
        if ours[ENDED]:
            return [f'the C {ENDINGS[ours[ENDED]]}']
        out = self.suite.explain(self, program)
        names = {**{i: f'x{i}' for i in range(31)}, SP: 'sp', NZCV: 'nzcv', PC: 'pc'}
        out += [f'{name} {ours[i]:#x}, not {theirs[i]:#x}' for i, name in names.items() if ours[i] != theirs[i]]
        for r in range(32):
            a, b = (s[V][2 * r] | s[V][2 * r + 1] << 64 for s in (ours, theirs))
            if a != b:
                out.append(f'v{r} {a:032x}, not {b:032x}')
        return out + ([f'memory at buffer + {self.buffer_at:#x}'] if self.buffer_at >= 0 else [])

    def simplify(self, k, program):
        """Sets what registers it can to 0 with the case still failing, and gives those left as text."""
        places = [(f'x{i}', slice(i, i + 1)) for i in range(31)] + [('nzcv', slice(NZCV, NZCV + 1)), ('fpcr', slice(FPCR, FPCR + 1))]
        places += [(f'v{r}', slice(V.start + 2 * r, V.start + 2 * r + 2)) for r in range(32)]
        left = []
        for name, at in places:
            old = self.start[at].copy()
            if old.any():
                self.start[at] = 0
                if self.run(k, program) is not False:
                    self.start[at] = old
                    left.append(f'{name}={sum(int(w) << 64 * i for i, w in enumerate(old)):#x}')
        self.run(k, program)
        return left


def build(cc, sources, out, flags):
    here = str(Path(out).parent)     # clang's own temporary files go there too
    command = [cc, '-shared', '-fuse-ld=lld', '-o', str(out), *map(str, sources), *flags]
    return subprocess.run(command, capture_output=True, text=True, errors='replace', env={**compiler_env(), 'TMP': here, 'TEMP': here, 'TMPDIR': here})


def _worker(suite, programs, options, number, first, progress, pipe):
    """Runs programs[first:]. progress: [the program it is at, cases, cases that did not count, programs with a case]."""
    try:
        folder = Path(options['folder'])
        library = folder / f'share{number}{".dll" if os.name == "nt" else ".so"}'
        if not library.exists():
            source = folder / f'share{number}.c'
            source.write_text(suite.source(programs), encoding='utf-8')
            done = build(options['cc'], [source, *options['objects']], library, options['flags'])
            if done.returncode:
                pipe.send(('stop', f'the C does not compile:\n{done.stderr[:3000]}'))
                return
        seed, cases = options['seed'], options['cases']
        bench = Bench(suite, library, seed)
        pool = bench.pool
        pipe.send(('running', None))
        for k in range(first, len(programs)):
            program = programs[k]
            progress[0], counted = k, 0
            pool.rng = np.random.default_rng([seed, number, k])
            states = np.empty((cases, STATE), dtype=np.uint64)
            pool.fill(states, X, SP, NZCV, FPCR, V)
            states[:, PC] = states[:, ENDED] = 0
            for state in states:
                state[SP] = BUF_MIDDLE
                suite.prepare(program, state, pool)
                bench.start[:] = state
                same = bench.run(k, program)
                progress[1] += 1
                if same is None:
                    progress[2] += 1
                    continue
                counted += 1
                if not same:
                    seen = bench.differences(program)
                    if bench.run(k, program):
                        seen.append('and the same case a second time agreed')
                        left = []
                    else:
                        left = bench.simplify(k, program)
                        seen = bench.differences(program)
                    pipe.send(('failure', (program.label, seen, left)))
                    break
            progress[3] += counted > 0
            if not counted:
                pipe.send(('unused', program.label))
        pipe.send(('done', None))
    except Exception as e:
        pipe.send(('stop', f'{type(e).__name__}: {e}'))
        raise


class Share:
    """The programs of one worker, and the workers that have run them so far."""

    def __init__(self, suite, programs, options, number):
        self.fixed, self.programs = (suite, programs, options, number), programs
        self.progress = mp.Array('Q', 4, lock=False)
        self.crashes, self.over = 0, False
        self.begin(0)

    def begin(self, first):
        self.pipe, far = mp.Pipe(duplex=False)
        self.process = mp.Process(target=_worker, args=(*self.fixed, first, self.progress, far), daemon=True)
        self.process.start()
        far.close()
        self.running, self.moved, self.finished = False, time.time(), self.progress[1]

    def poll(self, report):
        """Takes what the worker sent, and looks after one that ended or hangs."""
        alive = self.process.is_alive()
        try:
            while self.pipe.poll():
                what, value = self.pipe.recv()
                if what == 'done':
                    self.over = True
                elif what == 'running':
                    self.running, self.moved = True, time.time()
                else:
                    report[what].append(value)
                    self.over |= what == 'stop'
        except (EOFError, OSError):      # it is gone; the exit code says the rest
            pass
        if self.progress[1] != self.finished:
            self.finished, self.moved = self.progress[1], time.time()
        hangs = alive and self.running and time.time() - self.moved > SILENCE
        if self.over or (alive and not hangs):
            return
        self.process.kill()
        self.process.join()
        self.crashes += 1
        if not self.running or self.crashes > RESTARTS:
            report['stop'].append(f'a worker ended by itself (exit {self.process.exitcode})')
            self.over = True
            return
        k = self.progress[0]
        why = f'did not end within {SILENCE} s' if hangs else f'crashed (exit {self.process.exitcode & 0xFFFFFFFF:#x})'
        report['failure'].append((self.programs[k].label, [why], []))
        self.over = k + 1 >= len(self.programs)
        if not self.over:
            self.begin(k + 1)


def compare(suite, programs, args):
    """Prints a report and gives the exit code: 0 when both sides agree everywhere."""
    began = time.time()
    if not programs:
        print('nothing to test')
        return 1
    with scratch(suite.name) as folder:
        # The game's own flags but for RT_FPNATIVE (runtime/simd_fp.h), whose NaNs may differ in their sign and payload.
        # --cflags comes behind them, so its -march wins
        flags = [f for f in Kit(fpnative=False).gen if not ('RT_LIFTED_ABI' in args.cflags and 'RT_LIFTED_ABI' in f)]
        flags += ['-fvisibility=default', '-I', str(ROOT / 'runtime')]
        flags += [] if os.name == 'nt' else ['-fPIC']
        flags += args.cflags.split()
        # The game's own fma: on a CPU level without the instruction (-march=x86-64-v2) it is the one the C calls.
        parts = [Path(__file__).with_name('native.c'), ROOT / 'runtime/fma.c', ROOT / 'runtime/simd_lib.c']
        objects = [(p, Path(folder) / f'{p.stem}.o') for p in parts if p.exists()]
        started = [subprocess.Popen([compiler(), '-c', str(p), '-o', str(o), *flags], env=compiler_env()) for p, o in objects]
        if any([p.wait() for p in started]):
            return 1
        options = {'folder': folder, 'cc': compiler(), 'flags': flags, 'seed': args.seed, 'cases': args.cases,
                   'objects': [str(o) for _, o in objects]}
        jobs = max(1, min(args.jobs, len(programs) // 20))
        report = {'failure': [], 'unused': [], 'stop': []}
        shares = [Share(suite, programs[n::jobs], options, n) for n in range(jobs)]
        try:
            while not all(s.over for s in shares):
                time.sleep(0.05)
                for s in shares:
                    if not s.over:
                        s.poll(report)
                if report['stop']:
                    break
        finally:
            for s in shares:
                if report['stop']:
                    s.process.kill()
                s.process.join()
    cases, skipped, tested = (sum(s.progress[i] for s in shares) for i in (1, 2, 3))
    for why in report['stop'][:1]:
        print(why)
    failures = report['failure'] + [(label, ['no case counted'], []) for label in report['unused'] if suite.every]
    print(f'{suite.name}: {tested} of {len(programs)} programs tested, {cases - skipped} cases ({skipped} more did not count), '
          f'{len(failures)} programs differ ({time.time() - began:.0f} s)')
    if len(failures) > 1:
        print('  by instruction:', dict(Counter(' '.join(label.split()[1:2]) for label, _, _ in failures).most_common(40)))
    for label, differences, left in sorted(failures)[:args.show]:
        print(f'  {label}: {"; ".join(differences[:4])}')
        if left:
            print(f'      with {" ".join(left[:12])}')
    return 1 if failures or report['stop'] or not tested else 0


def arguments(doc, **defaults):
    """The parser with the options all of these tests have."""
    ap = argparse.ArgumentParser(description=doc.splitlines()[0])
    x86 = platform.machine().lower() in ('amd64', 'x86_64')
    ap.add_argument('--cases', type=int, default=defaults.get('cases', 8), help='random states per program')
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--jobs', type=int, default=min(8, os.cpu_count() or 4), help='worker processes')
    ap.add_argument('--show', type=int, default=30, help='failures shown in full')
    ap.add_argument('--cflags', default='-march=x86-64-v3' if x86 else '', help='for the C, e.g. -march=x86-64-v2')
    return ap
