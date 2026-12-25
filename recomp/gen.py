"""The translator: C for the code modules of the game and of mods.

  gen.py --exefs build/extracted/v121/exefs --out generated/v121 --patches recomp/patches-v121.txt

It places the modules (recomp/layout.py), finds the functions of each (recomp/discover.py) and shares them out over chunks, C
files of about --chunk-bytes. The chunks depend only on the input. Worker processes write them (recomp/workers.py,
recomp/emit.py), but for those that an earlier run wrote from the same input (recomp/liftcache.py). A file whose text stays the
same is not written, so that the build does not compile it again.

In --out:
  layout.h, layout.json    where the modules are (recomp/layout.py)
  patches.h                the sets of the patch table, for the runtime (recomp/patches.py)
  replaced.h, replace.c, replace.json, replace_checked.c, native/
                           our own functions for lifted ones, if the table has any (recomp/replace.py)
and for each module, in a folder of its name (recomp/outputs.py):
  <module>_NNNN.c          the chunks
  <module>_table.c         the functions by address, for rt_dispatch
  manifest.json            the chunks and statistics, for tools/build_game.py
  folded.txt               the bytes of the module that are constants in the C, which no mod's data write can change
  lift_cache.json          what the next run needs to know which chunks it can keep
"""
import argparse
import os
import shutil
import sys
import time
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'recomp'), str(ROOT / 'tools')]

import liftcache  # noqa: E402
import outputs  # noqa: E402
import patches  # noqa: E402
import regs  # noqa: E402
import replace  # noqa: E402
import vlocals  # noqa: E402
from check_content import GENERATED_MARKER  # noqa: E402
from discover import (checked_starts, discover, estimate_sizes, jump_slots, open_module, partition,  # noqa: E402
                      plt_bindings, plt_stubs, symbol_defs)
from emit import Emitter, code_copies, fn_proto, header, includes  # noqa: E402
from layout import layout, plugin_files, write as write_layout  # noqa: E402
from workers import Lift, Task, emit_chunks, pick_jobs  # noqa: E402

PROGRESS_EVERY = 200   # chunks


def say(text):
    """The installer reads some of these lines (installer/steps.py DISCOVERED, EMITTED)."""
    print(text, file=sys.stderr, flush=True)


# ---------------------------------------------------------------- arguments

def parse_arguments():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    add = ap.add_argument
    add('--exefs', type=Path, required=True, help="the folder of the game's modules")
    add('--out', type=Path, required=True)
    add('--modules', default='main,subsdk0,sdk', help="which of the game's modules to lift (default: %(default)s)")
    add('--plugins', default='', help="the NSO files of mods' code modules in load order, with commas between them; they become "
                                      'plugin0 and on, behind sdk')
    add('--patches', type=Path, help='the patch table (recomp/patches.py)')
    add('--pre-init-plugins', action='store_true',
        help="for a build that runs the init of the plugins: lift them as their files are, and the game's modules as the patch "
             'table of an earlier run has them, so that those need no new compile when the table is complete')
    add('--native', metavar='DIR@COMMIT', help='take our own functions from this commit of a native repository '
                                               '(tools/native_source.py, docs/native-functions.md)')
    add('--replace-check', action='store_true', help='for test builds: also write what TOTK_REPLACE_CHECK needs to run our '
                                                     'functions and the lifted ones on the same input (runtime/replace_check.c)')
    add('--jobs', type=int, help='worker processes (default: what TOTK_LIFT_JOBS says, else by processors and free memory)')
    add('--no-cache', action='store_true', help='lift all chunks, also with the environment variable TOTK_LIFT_CACHE=0')
    add('--limit', type=int, default=0, help='lift only the first N functions of each module')
    add('--chunk-fns', type=int, default=3000, help='functions in a chunk at most (default: %(default)s)')
    add('--chunk-bytes', type=int, default=3000000, help='bytes of C in a chunk, by estimate (default: %(default)s)')
    add('--big-fn', type=int, default=300000, help='a function above this many bytes gets its own chunk (default: %(default)s)')
    add('--reg-locals', type=int, default=regs.LOCALS,
        help='general registers a function may keep in locals (recomp/regs.py; default: %(default)s)')
    add('--no-callee-saved-trust', action='store_true',
        help='load X19-X29 and SP again after each call, to tell a callee that breaks them from an error of the generator')
    add('--v-locals', type=int, default=vlocals.LOCALS,
        help='V registers a function may keep in locals (recomp/vlocals.py; default: %(default)s)')
    add('--v-trust', action='store_true', help='do not load V8-V15 again after a call: the ABI preserves their low halves only')
    add('--fn-enter-all', action='store_true', help='an entry watch in every function, for a profile of all calls')
    add('--plt-direct', action=argparse.BooleanOptionalAction, default=True,
        help='let a PLT stub go straight to the function its symbol resolves to, while the GOT says so too '
             '(runtime/pltdirect.h; default: on)')
    return ap.parse_args()


def emitter_options(args):
    return {'reg_locals': args.reg_locals, 'callee_saved': not args.no_callee_saved_trust, 'v_locals': args.v_locals,
            'v_trust': args.v_trust, 'fn_enter_all': args.fn_enter_all, 'plt_direct': args.plt_direct}


# ---------------------------------------------------------------- a module before the lift

@dataclass
class Lifted:
    """A module as it is lifted. Addresses are absolute."""
    name: str
    path: Path
    base: int
    lo: int                 # the lifted range
    hi: int
    starts: np.ndarray      # its function starts, without those of copies
    functions: list         # [(entry, end)] to lift: all, or the first --limit
    sizes: np.ndarray       # about how many bytes of C each function makes
    chunks: list            # [(first, end)], by index in functions
    copies: dict            # {trampoline: the function whose unpatched copy takes its place}
    inputs: dict            # patches.Table.inputs_for
    key: str
    found: dict             # statistics of the search
    seconds: float          # it took
    exports: dict = field(default_factory=dict)   # discover.symbol_defs, with --plt-direct
    stubs: list = field(default_factory=list)     # discover.plt_stubs, of a module of the game
    slots: dict = field(default_factory=dict)     # and discover.jump_slots
    plt: dict | None = None                       # {stub: the function it is bound to}, None if not asked for


def prepare(name, path, base, table, args, bases, generator):
    """The Lifted of a module."""
    began = time.perf_counter()
    plugin = name in args.files
    mod = open_module(name, path, base, table, plugin=plugin)
    patches.check(table, mod, name)
    starts, found = discover(mod)
    sizes = estimate_sizes(mod, starts)
    copies = table.orig_entries(name, bases)
    own = ~np.isin(starts, np.array(sorted(copies), dtype=np.int64))
    starts, sizes = starts[own], sizes[own]
    named = checked_starts(name, base, starts, copies, table)
    functions = list(zip(starts.tolist(), [*starts[1:].tolist(), mod.hi]))[:args.limit or None]
    inputs = table.inputs_for(name, base)
    _need_starts(name, base, inputs, named, {entry for entry, _ in functions}, table)
    chunks = partition(sizes[:len(functions)], args.chunk_fns, args.chunk_bytes, args.big_fn)
    key = liftcache.module_key(generator, name, path, base, starts, table.plugin_inputs(name))
    module = Lifted(name, path, base, mod.lo, mod.hi, starts, functions, sizes, chunks, copies, inputs, key, found, 0.0)
    if args.plt_direct:
        module.exports = symbol_defs(mod)
        if not plugin:   # what a plugin imports, the runtime watches (runtime/loader.c resolve)
            module.stubs, module.slots, module.plt = plt_stubs(mod, named), jump_slots(mod), {}
    module.seconds = time.perf_counter() - began
    say(f'{name}: {found["functions"]} functions ({found["seeds"]} seeds, {found["rounds"]} rounds), {len(chunks)} chunks, '
        f'discovery {module.seconds:.1f}s')
    return module


def _need_starts(name, base, inputs, starts, lifted, table):
    """Stops if the patch table names a function that is none, or, for `replace`, one that is not lifted."""
    replaced = inputs['replaced']
    for what, addresses in (('orig needs a copy of', inputs['origs'] - starts), ('hook watches', (inputs['hooks'] or set()) - starts),
                            *((f'{table.replaces[replaced[a]].symbol} replaces', {a}) for a in sorted(replaced.keys() - lifted))):
        if addresses:
            where = ', '.join(f'{name}+{a - base:#x}' for a in sorted(addresses))
            raise SystemExit(f'the patch table: {what} {where}, which is no function start')


def bind_stubs(modules, order):
    """Fills in Lifted.plt: which function each PLT stub of the game's modules leads to."""
    starts = {a for m in modules.values() for a in m.starts.tolist()}
    exports = {name: m.exports for name, m in modules.items()}
    for name, m in modules.items():
        if m.plt is not None:
            m.plt = plt_bindings(m.stubs, m.slots, exports, order, starts)
            say(f'{name}: {len(m.plt)} of {len(m.stubs)} PLT stubs bound')


# ---------------------------------------------------------------- our own functions

REPLACE_FILES = 'replaced.h', 'replace.c', 'replace_checked.c', 'replace.json'


def write_replacements(args, table, native, lift):
    """The files of the table's `replace` lines (recomp/replace.py), and native/ with the sources --native took. Without any,
    those of an earlier run go."""
    texts = {}
    if native:
        native.write(args.out / 'native')
    else:
        shutil.rmtree(args.out / 'native', ignore_errors=True)
    if table.replaces:
        # A plugin's code is no part of a game function: a call into it leaves the copies
        mods = {name: open_module(name, path, base, table) for name, (path, base) in lift.files.items()
                if name not in args.files}
        bases = {name: base for name, (_, base) in lift.files.items()}
        leaves = {a: 'new code from a mod' for name in mods
                  for a in code_copies(table.codes_for(name, bases[name]), lift.starts[name].tolist())}
        graph = replace.Graph(mods, lift.starts, lift.plt, {name: table.spins_for(name, bases[name]) for name in mods}, leaves)
        try:
            results, copies, missing = replace.analyse(table, graph, bases)
            texts['replaced.h'] = replace.header_text(table, header)
        except (replace.ReplaceError, replace.SignatureError) as e:
            raise SystemExit(f'replace: {e}') from None
        texts['replace.c'] = replace.source_text(table, results, copies, missing, args.replace_check, header)
        texts['replace.json'] = replace.json_text(table, results, args.replace_check, native and native.record(),
                                                  GENERATED_MARKER)
        if args.replace_check:
            texts['replace_checked.c'] = _checked_copies(copies, mods, bases, lift)
        for r, result in zip(table.replaces, results):
            others = [table.sets[k][0] for k in result['conflicts']]
            aside = f'; steps aside for {len(others)} sets ({", ".join(others[:6])}{" ..." if len(others) > 6 else ""})'
            say(f'replace: {r.symbol} for {r.module}+{r.offset:#x}, set {table.sets[r.set][0]}{aside if others else ""}'
                + (f'; no check: {result["refuse"]}' if args.replace_check and result['refuse'] else ''))
    for name in REPLACE_FILES:
        if name in texts:
            outputs.write_if_changed(args.out / name, texts[name])
        else:
            (args.out / name).unlink(missing_ok=True)


def _checked_copies(copies, mods, bases, lift):
    """replace_checked.c: the lifted functions once more, for a run beside our own that must not reach anything else."""
    emitters = {name: Emitter(mod, set(lift.starts[name].tolist()), lift.table.for_module(name, bases[name]), hooks=set(),
                              picks=lift.table.picks_for(name, bases[name]), plt=lift.plt.get(name),
                              **{**lift.options, 'fn_enter_all': False}) for name, mod in mods.items()}
    entries = {copy.entry for copy in copies}
    body = [replace.checked_copy(emitters[copy.module].function(copy.entry, copy.end), copy.entry, entries) for copy in copies]
    return (header('copies of lifted functions for TOTK_REPLACE_CHECK') + includes(lift.options['v_locals'])
            + '#include "replace_dispatch.h"\n\nextern uint8_t rt_patch_on[], rt_patch_pick[];\n'
            + ''.join(f'{fn_proto(f"fk_{a:x}")}\n' for a in sorted(entries)) + '\n' + '\n\n'.join(body) + '\n')


# ---------------------------------------------------------------- the lift

def make_tasks(modules, out):
    """The Tasks of all chunks, the large ones first, so that the workers end at about the same time."""
    tasks = []
    for name, m in modules.items():
        keys = liftcache.ChunkKeys(m.key, {**m.inputs, 'plt': m.plt or {}})
        for number, (first, end) in enumerate(m.chunks):
            functions = m.functions[first:end]
            tasks.append((-int(m.sizes[first:end].sum()), Task(name, number, str(out / name / f'{name}_{number:04d}.c'), functions,
                                                              keys.key(number, functions))))
    return [task for _, task in sorted(tasks, key=lambda t: t[0])]


def lift_chunks(tasks, lift, jobs, no_cache):
    """The results of all tasks, from the cache or from the workers. Yields each with the seconds since the start."""
    began = time.perf_counter()
    reused = [] if no_cache else liftcache.reusable(tasks)
    say(f'lifting every chunk ({no_cache})' if no_cache else
        f'reusing {len(reused)} of {len(tasks)} chunks (inputs unchanged), {time.perf_counter() - began:.1f}s')
    for result in reused:
        yield result, 0.0
    known, done = {(r.module, r.number) for r in reused}, len(reused)
    pending = [task for task in tasks if task.id not in known]
    if reused or not pending:
        say(f'emitted {done}/{len(tasks)} chunks, 0s')
    if not pending:
        return
    jobs, why = pick_jobs(jobs)
    if len(pending) < jobs:
        jobs, why = len(pending), f'{len(pending)} chunk{"s" if len(pending) > 1 else ""} to lift'
    say(f'emitting with {jobs} worker{"s" if jobs > 1 else ""} ({why})')
    for result in emit_chunks(pending, jobs, lift):
        done += 1
        seconds = time.perf_counter() - began
        yield result, seconds
        if done % PROGRESS_EVERY == 0 or done == len(tasks):
            say(f'emitted {done}/{len(tasks)} chunks, {seconds:.0f}s')


def write_module(m, folder, results, emit_seconds, stand_ins, errors):
    """The files of a module beside its chunks."""
    began = time.perf_counter()
    results = sorted(results, key=lambda r: r.number)
    table_written = outputs.write_if_changed(folder / f'{m.name}_table.c', outputs.table_of(m, stand_ins))
    folded = outputs.merge_ranges(part for r in results for part in r.folded)
    outputs.write_if_changed(folder / 'folded.txt', outputs.folded_text(m.name, folded))
    removed = outputs.remove_stale(folder, m.name, len(m.chunks), errors)
    manifest = outputs.manifest(m, results, table_written, removed, {
        'discover_s': m.seconds, 'emit_wall_s': emit_seconds, 'emit_worker_s': sum(r.seconds for r in results),
        'table_s': time.perf_counter() - began})
    outputs.write_if_changed(folder / 'manifest.json', outputs.manifest_text(manifest))
    # Last, when all it describes is there. It only saves time, so nothing waits for it and nothing fails with it: an old
    # one has the hashes of the old chunks, and those that were written since do not match
    try:
        outputs.write_if_changed(folder / liftcache.FILE, liftcache.text(m.name, results), wait=False)
    except OSError as e:
        say(f'{m.name}: {liftcache.FILE} not written, the next lift reuses less: {e}')
    s = manifest['stats']
    say(f'{m.name}: {s["emitted_functions"]} functions, {len(results)} chunks ({s["chunks_reused"]} reused), '
        f'{s["c_bytes"] / 1e6:.0f} MB of C, {s["jump_tables"]} jump tables, {s["all_label_fallbacks"]} all-label fallbacks, '
        f'{s["br_dispatch"]} br via dispatch, {s["traps"]} traps ({s["unsupported"]} unsupported)')


def main():
    args = parse_arguments()
    began = time.perf_counter()
    # Setup sets the variable, which reaches this through its own command line
    no_cache = '--no-cache' if args.no_cache else \
        'TOTK_LIFT_CACHE=0' if os.environ.get('TOTK_LIFT_CACHE', '').strip() == '0' else None
    options = emitter_options(args)

    # The modules and the patch table
    plugins = [Path(plugin) for plugin in args.plugins.split(',') if plugin]
    placed, args.files = layout(args.exefs, plugins), plugin_files(plugins)
    write_layout(placed, args.out, args.files)
    game = args.modules.split(',')
    unknown = {*game, *args.files} - {name for name, _, _ in placed}
    if unknown:
        raise SystemExit(f'not in {args.exefs}: {", ".join(sorted(unknown))}')
    native = None
    if args.native:
        import native_source
        native = native_source.load(args.native, args.exefs / 'main')
    table = patches.load(args.patches, placed, native and native.table) if args.patches or native else patches.Table()
    outside = {r.module for r in table.replaces} - set(game)
    if outside:
        raise SystemExit(f'replace lines for {", ".join(sorted(outside))}: only what --modules names can be replaced, and no plugin')
    # In a pre-init lift the game calls stubs that are not in the plugins yet. Each gets a stand-in, so that the chunks of the
    # game link as they are. The run of the inits does not call them: their sets are off
    stand_ins = {}
    if args.pre_init_plugins:
        table.for_pre_init_plugins(args.files)
        stand_ins = table.calls_into(args.files)
    outputs.write_if_changed(args.out / 'patches.h', patches.header_text(table, GENERATED_MARKER))

    # Their functions
    bases, generator = {name: base for name, base, _ in placed}, liftcache.generator_key(options)
    modules = {}
    for name in bases:
        if name in game or name in args.files:
            path = Path(args.files[name][0]) if name in args.files else args.exefs / name
            modules[name] = prepare(name, path, bases[name], table, args, bases, generator)
            (args.out / name).mkdir(parents=True, exist_ok=True)
    if args.plt_direct:
        bind_stubs(modules, list(bases))
    lift = Lift({name: (str(m.path), m.base) for name, m in modules.items()}, {name: m.starts for name, m in modules.items()},
                table, {name: m.plt for name, m in modules.items() if m.plt is not None}, options)
    write_replacements(args, table, native, lift)

    # The C
    results, seconds = {name: [] for name in modules}, dict.fromkeys(modules, 0.0)
    for result, seconds_now in lift_chunks(make_tasks(modules, args.out), lift, args.jobs, no_cache):
        results[result.module].append(result)
        seconds[result.module] = max(seconds[result.module], seconds_now)
    errors = [r.error for m in results.values() for r in m if r.error]
    for name, m in modules.items():
        write_module(m, args.out / name, results[name], seconds[name],
                     {m.base + offset for offset in stand_ins.get(name, ())}, errors)
    say(f'total {time.perf_counter() - began:.0f}s')
    if errors:
        say('\n  '.join([f'{len(errors)} files could not be written or removed (held open by another process?):', *errors]))
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
