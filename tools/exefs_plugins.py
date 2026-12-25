"""Builds the plugins of the mods (exefs/subsdk*, made with exlaunch) into the game.

A plugin is a module like the game's own, and is lifted like one. But what it hooks is only known once its init has run,
as that writes into the game's code. So the setup lifts twice. This tool runs in between, on a totk.exe that has the
plugins in its layout: it lets the init of each plugin run on that (runtime/plugin_record.c), reads what it wrote, and
turns it into lines for the second lift.

  python tools/exefs_plugins.py --exe <totk.exe> --out <dir> [--exefs <dir>]
  python tools/exefs_plugins.py --check <dir>/<plugin>/run1 [--exefs <dir>]
      either with --mods <mods folder> --patches <patch file> --patches-out <patch file> --status <file>

--out gets the records: list/ of a run without any init, which tells the plugins, and run1 and run2 for each plugin.
In a run only the init of that plugin runs, so one that crashes, hangs or does something that cannot be built in is left
out alone. run2 has another clock, and with it other random addresses. Data may differ between the two; code may not, as
the game compares each start with run1 (runtime/plugin_init.c). --check reads a record that is there already.

--patches-out is --patches with a set for every plugin that can be built in, `ordered` as for the mods' patch files. In
recomp/patches.py's terms: `plugin` and `expect` for the start, a `site` or `code` line for each hook, and what the lift
needs to know about the plugin. --status has a line for every plugin in the form of tools/exefs_patches.py, with the kinds
`plugin` (note: its module and number of hooks) and `unsupported` (why).

What a plugin may do is in the lists below. Its hooks are read by plugin_hooks.py, its code by plugin_code.py.
--entries-out gets an `entry` line for each place in main that an init called and the lift had no function for: with those
lines in a new lift the init can go on.
"""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from exefs_patches import builtin_sites  # noqa: E402
from modcode import fnv, mod_folders, mod_part, site_line, write_lines  # noqa: E402
from nso import Nso  # noqa: E402
import patches  # noqa: E402
from plugin_code import made_by_init, reach, waiting_loops  # noqa: E402
from plugin_hooks import Reader, hook_impls  # noqa: E402
from plugin_record import Record, differences  # noqa: E402


# ---- what a plugin may do
def nn(space, name, *arguments):
    """The linker's names of nn::<space>::<name> with each of these argument lists."""
    return {f'_ZN2nn{len(space)}{space}{len(name)}{name}E{a}' for a in arguments}


FILE, FOLDER = 'NS0_10FileHandleE', 'NS0_15DirectoryHandleE'
LIBC = {'malloc', 'free', 'memcpy', 'memmove', 'memset', 'memcmp', 'strlen', 'snprintf'}   # its own memory, the game's heap
PRINT = nn('util', 'SNPrintf', 'PcmPKcz')
VERSION = nn('oe', 'GetDisplayVersion', 'PNS0_14DisplayVersionE')   # the runtime says which game this is
LOOKUP = nn('ro', 'LookupSymbol', 'PmPKc')                          # answered by runtime/plugin_env.c, not by nn::ro
TICKS = nn('os', 'GetSystemTickFrequency', 'v')
NEW_MUTEX = nn('os', 'InitializeMutex', 'PNS0_9MutexTypeEbi')
RANDOM = {   # std::mt19937_64 makes its next numbers, for the random addresses
    '_ZNSt23mersenne_twister_engineImLm64ELm312ELm156ELm31ELm13043109905998158313ELm29ELm6148914691236517205'
    'ELm17ELm8202884508482404352ELm37ELm18444473444759240704ELm43ELm6364136223846793005EE11_M_gen_randEv'}
# Files: the runtime has them on the PC (runtime/fs_host.c), the SD card in the player's profile and the game's own files
FILES = set().union(*(nn('fs', name, *arguments) for name, *arguments in (
    ('MountSdCard', 'PKc'), ('MountRom', 'PKc', 'PKcPvm'), ('QueryMountRomCacheSize', 'Pm'), ('Unmount', 'PKc'),
    ('MountCacheStorage', 'PKc', 'PKci'), ('MountTemporaryStorage', 'PKc'), ('IsMounted', 'PKc'), ('IsPathMounted', 'PKc'),
    ('Commit', 'PKc'), ('CommitSaveData', 'PKc'), ('GetFreeSpaceSize', 'PlPKc'), ('GetTotalSpaceSize', 'PlPKc'),
    ('IsSaveDataExisting', 'RKNS_7account3UidE', 'PbRKNS_7account3UidE'),
    ('OpenFile', 'PNS0_10FileHandleEPKci'), ('CloseFile', FILE), ('GetFileSize', 'Pl' + FILE), ('SetFileSize', FILE + 'l'),
    ('ReadFile', FILE + 'lPvm', 'Pm' + FILE + 'lPvm', FILE + 'lPvmRKNS0_10ReadOptionE',
     'Pm' + FILE + 'lPvmRKNS0_10ReadOptionE'),
    ('WriteFile', FILE + 'lPKvmRKNS0_11WriteOptionE'), ('FlushFile', FILE), ('GetFileOpenMode', FILE),
    ('QueryRange', 'PNS0_14QueryRangeInfoE' + FILE + 'll'), ('ReadFileAtOnce', 'PKcPvm'),
    ('CreateAndWriteFileAtOnce', 'PKcPKvm'), ('CreateFile', 'PKcl', 'PKcli'), ('DeleteFile', 'PKc'),
    ('RenameFile', 'PKcS2_'), ('GetFileTimeStampForDebug', 'PNS0_13FileTimeStampEPKc'),
    ('GetFileTimeStampRawForDebug', 'PNS0_16FileTimeStampRawEPKc'), ('GetEntryType', 'PNS0_18DirectoryEntryTypeEPKc'),
    ('CreateDirectory', 'PKc'), ('OpenDirectory', 'PNS0_15DirectoryHandleEPKci'), ('CloseDirectory', FOLDER),
    ('ReadDirectory', 'PlPNS0_14DirectoryEntryE' + FOLDER + 'l'), ('GetDirectoryEntryCount', 'Pl' + FOLDER),
    ('RenameDirectory', 'PKcS2_'), ('DeleteDirectory', 'PKc'), ('DeleteDirectoryRecursively', 'PKc'),
    ('CleanDirectoryRecursively', 'PKc'))))
MUTEXES = NEW_MUTEX | nn('os', 'LockMutex', 'PNS0_9MutexTypeE') | nn('os', 'TryLockMutex', 'PNS0_9MutexTypeE') \
    | nn('os', 'UnlockMutex', 'PNS0_9MutexTypeE')
LANGUAGE = nn('oe', 'GetDesiredLanguage', 'v') | {'_ZN2nn8settings6detail15GetLanguageCodeEPNS0_12LanguageCodeE'}

# An init runs at every start, so what it calls must do no harm the second time either.
INIT_SVCS = {0x01: 'SetHeapSize', 0x06: 'QueryMemory', 0x1E: 'GetSystemTick', 0x27: 'OutputDebugString',
             0x29: 'GetInfo', 0x74: 'MapProcessMemory', 0x75: 'UnmapProcessMemory'}
INIT_INFO = {*range(2, 8), *range(12, 19), 65001}   # what GetInfo has an answer to (runtime/plugin_env.c, runtime/svc.c)
INIT_IMPORTS = LIBC | PRINT | VERSION | LOOKUP | TICKS | NEW_MUTEX | RANDOM
# The code of its hooks runs on the game's threads, so it may do what the game does there.
HOOK_IMPORTS = LIBC | PRINT | VERSION | LOOKUP | TICKS | MUTEXES | FILES | LANGUAGE | nn('os', 'GetCurrentThread', 'v')
HOOK_SVCS = {0x06, 0x08, 0x09, 0x0B, 0x16, 0x18, 0x1E, 0x21, 0x26, 0x27, 0x29, 0x74, 0x75}
# ZGW 1.4.3 also has CreateSession in reach, for a service it looks up only when it does not know the version of the game.
# VERSION tells it. If it gets there after all, the runtime stops with the number of the svc in the log.
HOOK_SVCS |= {0x40}
# And it may call what the game imports, as the port runs that already. Not these: the game uses them when it starts and
# never again, so nobody knows what a call in between does.
START_ONLY = re.compile(r'_ZN2nn2ro|__nnmusl_init|SetMemoryAllocatorForThreadLocal|^glslc')


def game_imports(exefs):
    """What the game's main imports, without the ones for its start; nothing when there is no main."""
    main = Path(exefs or '') / 'main'
    if not exefs or not main.is_file():
        return frozenset()
    return frozenset(symbol[0] for symbol in Nso(main).imports() if not START_ONLY.search(symbol[0]))


def init_reasons(record, game):
    """Why what the init did in its run cannot be done again at every start."""
    if record.refused:
        yield f'the run was refused: {record.refused}'
    for svc in record.svcs:
        if svc not in INIT_SVCS:
            yield f'the init called svc {svc:#x}'
    for question in record.get_info:
        if question not in INIT_INFO:
            yield f'the init asked GetInfo id {question}'
    for name, calls in record.imports.items():
        if calls and name not in INIT_IMPORTS | game:
            yield f'the init called the import {name}'


def hook_reasons(record, hooks, impls, game):
    """(why the code its hooks get to cannot run in the game, a line about each plugin)"""
    reasons, notes = [], []
    for plugin in record.readable:
        own = [h for h in hooks if plugin.has(h.stub)]
        starts = {at for h in hooks for at in (h.stub, h.callback, h.target, *h.to) if plugin.has(at)}
        starts |= {at for at in impls if plugin.has(at)} | made_by_init(plugin, trampolines(hooks))
        found = reach(plugin, starts, {h.stub for h in own})
        reasons += [f'the code its hooks reach has svc {svc:#x}' for svc in sorted(found.svcs - HOOK_SVCS)]
        reasons += [f'the code its hooks reach calls the import {name}' for name in sorted(found.imports - HOOK_IMPORTS - game)]
        notes.append(f'{plugin.name}: hooks reach {len(starts)} roots, imports {", ".join(sorted(found.imports)) or "none"}, '
                     f'{found.register_calls} indirect calls not followed'
                     + (f', {len(found.outside)} branches out of its .text' if found.outside else ''))
    return reasons, notes


def trampolines(hooks):
    """Those of the hooks. The lift does not run them: `@call` runs the game's own instruction, and `orig` a copy of the
    function without the hook. So they are no starts of code either, which would cut the game's functions in two."""
    return {h.trampoline for h in hooks if h.trampoline is not None}


def judge(record, impls, game=frozenset()):
    """(hooks, reasons against building it in, lines about each plugin) of a record. impls: hook_impls of it."""
    reader = Reader(record, impls, HOOK_SVCS)
    reasons, notes = hook_reasons(record, reader.hooks, impls, game)
    return reader.hooks, [*init_reasons(record, game), *reader.reasons, *reasons], notes


# ---- lines for the second lift
def ways_back(record, hooks, plugin):
    """(places in main, addresses in the plugin) where the lift must start a function: where the plugin's code comes back
    to the game, and where its veneers go."""
    main = record.main
    hooks = [h for h in hooks if not h.on_header]
    # The plugin may point the veneer of a hook at other code later, and that comes back behind the hook as well
    back = {h.at + 4 for h in hooks if h.kind == 'branch' or h.kind == 'replace' and h.trampoline is None}
    back |= {at for h in hooks for at in h.back}
    made = made_by_init(plugin, trampolines(hooks))
    starts = {at for h in hooks for at in (h.target, *h.to) if plugin.has(at)} | made
    found = reach(plugin, starts)
    back |= {at - main.base for at in found.outside if at in main.text and at % 4 == 0}
    return sorted(back), {at for at in found.veneers | made if plugin.has(at)}


def expected(name, record, hooks):
    """`expect` lines: what the init must write again at every start. Data that is no pointer to code shapes nothing in
    the lift, and may well be another number in the game than here, so there only the place counts."""
    kinds = {h.at: h for h in hooks}
    pointers = {h.at + half for h in hooks if h.kind == 'data' and h.target is not None for half in (0, 4)}
    for write in record.writes:
        at = write['offset']
        if write['module'] == 'main' and at in kinds:
            exact = kinds[at].kind != 'data' or at in pointers
            yield f'expect {name} main {at:x} ' + (f'{write["old"]:08x} {write["new"]:08x}' if exact else '* *')


def hook_lines(name, record, hook):
    """The lines that build one hook in."""
    def place(at):
        module = record.code_at(at)
        return module.name, f'{at - module.base:x}'

    if hook.kind == 'inline':
        yield f'site {name} main {hook.at:x} {hook.old:08x} @call:{"+".join(place(hook.stub))} {hook.old:08x}'
    elif hook.kind == 'code':
        yield f'code {name} main {hook.at:x} {hook.old:08x} {hook.new:08x}'
    elif hook.kind != 'data':
        yield f'site {name} main {hook.at:x} {hook.old:08x} {hook.new:08x}'
        if hook.trampoline is not None:
            yield f'orig {name} {" ".join(place(hook.trampoline))} main {hook.at:x}'


def set_lines(name, record, hooks, folder, plugin):
    """The lines of recomp/patches.py for a plugin and its hooks, but for the `set` line. folder: its record's."""
    lifted = [h for h in hooks if not h.on_header]
    sha = hashlib.sha256(plugin.image[:plugin.text_end]).hexdigest()
    image = json.dumps((Path(folder) / plugin.image_name).resolve().as_posix(), ensure_ascii=False)
    lines = [f'plugin {name} {plugin.name} {sha} {image}', *expected(name, record, hooks)]
    lines += [line for h in lifted for line in hook_lines(name, record, h)]
    back, ahead = ways_back(record, hooks, plugin)
    stubs = {h.stub for h in lifted if h.kind == 'inline'}
    seeds = ahead | {at for h in lifted for at in (h.target, h.callback, h.impl, *h.to) if at is not None}
    for at in sorted(stubs, key=lambda at: (record.code_at(at).name, at)):
        module = record.code_at(at)
        lines.append(f'stub {module.name} {at - module.base:x}')
    for module in sorted(record.readable, key=lambda m: m.name):
        places = sorted(at - module.base for at in seeds if module.has(at))
        lines += [f'seed {module.name} ' + ' '.join(f'{at:x}' for at in places)] if places else []
    lines += ['entry main ' + ' '.join(f'{at:x}' for at in back)] if back else []
    for head, jumps in sorted(waiting_loops(plugin).items()):
        lines.append(f'spin {plugin.name} {head:x} ' + ' '.join(f'{at:x}' for at in jumps) + '   # a loop with a yield')
    return lines + event_getters(name, record, plugin) + new_returns(plugin)


# ---- two places in ZGW's plugin. The ideas and the vtable are from akashroshan135's ZGW adapter (issue #26 of the fork
# EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS); the code is our own.
EVENT_GETTER = (0xb40000c0, 0xf9400400, 0xb4000080, 0xf9400400, 0xb4000040, 0xf940fc00, 0xd65f03c0)
AS_VTABLE = {143: 0x3678648}   # by version of the game: the vtable of game::component::AS in main


def places_of(plugin, words):
    """The offsets where these words stand in its code."""
    first, count = words[0], len(words)
    return [4 * i for i, word in enumerate(plugin.words) if word == first and plugin.words[i:i + count] == words]


def event_getters(name, record, plugin):
    """ZGW has a small function that goes from an event to its actor: cbz x0; ldr x0, [x0, #8]; cbz x0; ldr x0, [x0, #8];
    cbz x0; ldr x0, [x0, #0x1f8]; ret. On 1.4.3 the ambush of the mimics gives it a game::component::AS, whose actor is at
    +0x18 and whose +8 is a text, so the game crashed. There the first load is replaced: it takes +0x18 when the object
    has the vtable of that class, and +8 as before when not. x9 to x12 are free in such a function, and the flags stay."""
    vtable = AS_VTABLE.get(record.game_version)
    lines = []
    for at in places_of(plugin, EVENT_GETTER) if vtable else ():
        site, goal = at + 4, record.main.base + vtable
        words = [0xf9400009,                                            # ldr x9, [x0]
                 patches.adrp(plugin.base + site, goal, 10),            # adrp x10, the vtable
                 0x91000000 | (goal & 0xfff) << 10 | 10 << 5 | 10,      # add x10, x10, the rest of it
                 0xca0a0129,                                            # eor x9, x9, x10: 0 when it is that class
                 0xcb0903eb,                                            # neg x11, x9
                 0xaa09016b,                                            # orr x11, x11, x9
                 0x937ffd6b,                                            # asr x11, x11, #63: 0 then, all ones if not
                 0xf9400c0c,                                            # ldr x12, [x0, #0x18]
                 0xf9400400,                                            # ldr x0, [x0, #8]
                 0x8a0b0000,                                            # and x0, x0, x11
                 0x8a2b018c,                                            # bic x12, x12, x11
                 0xaa0c0000,                                            # orr x0, x0, x12
                 0xb4000000 | 5 << 5 | 11]                              # cbz x11, the function's ret
        lines.append(f'site {name} {plugin.name} {site:x} {EVENT_GETTER[1]:08x} ' + ' '.join(f'{w:08x}' for w in words)
                     + '   # ZGW getter: 1.4.3 AS component')
    return lines


def new_returns(plugin):
    """ZGW calls one of its callbacks so that it returns somewhere else: adrp x16; add x16; ldar x30, [x16]; b <callback>,
    with the address in a word of its data. The lift must be told (recomp/emit.py Emitter.trampoline)."""
    lines = []
    for i, word in enumerate(plugin.words[2:-1], 2):
        if word != patches.TRAMP_LDAR:
            continue
        at = 4 * (i - 2)
        slot, callback = patches.trampoline_target(plugin.words[i - 2:i + 2], plugin.base + at) or (0, 0)
        if plugin.text_end <= slot - plugin.base < len(plugin.image):
            lines.append(f'trampoline {plugin.name} {at:x} {slot - plugin.base:x} {callback - plugin.base:x}'
                         '   # ZGW: re-bases LR before its callback')
    return lines


# ---- the mods folder
def plugin_files(mods):
    """[(mod, path in the mod, file)] of all plugins, by mod name. A mod's own exefs/main is not one."""
    out = []
    for mod in mod_folders(mods):
        exefs = mod_part(mod, 'exefs')
        files = sorted(exefs.iterdir(), key=lambda f: f.name.lower()) if exefs else []
        out += [(mod.name, f.relative_to(mod).as_posix(), f) for f in files
                if f.name.lower().startswith('subsdk') and f.is_file()]
    return out


class Result:
    """What came out of the runs of a plugin. reasons: why it is not built in."""

    def __init__(self, module, record, folder, hooks, reasons):
        self.module, self.record, self.folder, self.hooks, self.reasons = module, record, folder, hooks, reasons


def write_out(results, args):
    text = args.patches.read_text(encoding='utf-8') if args.patches else ''
    ports, files = builtin_sites(text), {f.resolve(): (f'{mod}/{path}', f) for mod, path, f in plugin_files(args.mods)}
    status, lines = [], []
    for result in results:
        module, file = result.module, result.module.file
        name, found = files.get(Path(file or '').resolve(), (None, None))
        if not found:
            print(f'plugins: {module.name}: {file} is not under {args.mods}')
            continue
        ids = f'{fnv(name.encode())}\t{fnv(found.read_bytes())}'
        if result.reasons:
            why = ' '.join(result.reasons[0].split())
            status.append(f'{ids}\tunsupported\t-\t{why}')
            print(f'plugins: unsupported {name} ({why})')
            continue
        plugin = result.record.by_name[module.name]
        # A record can hold several plugins. Data that points at none of them is this one's, whose init ran.
        hooks = [h for h in result.hooks if (h.stub or h.target or plugin.base) in range(plugin.base, plugin.end)]
        over = ', '.join(sorted({port for h in hooks for port in ports.get(h.at, ())}))
        key, label = ids[:8], name.encode('ascii', 'replace').decode()
        lines += [f'set mod_{key.lower()} TOTK_MODPATCH_{key} 0 ordered   # {label}',
                  *set_lines(f'mod_{key.lower()}', result.record, hooks, result.folder, plugin)]
        status.append(f'{ids}\tplugin\t{over.replace(" ", "") or "-"}\t{module.name}, {len(hooks)} hooks')
        print(f'plugins: plugin {name} as {module.name}, {len(hooks)} hooks' + (f', over {over}' if over else ''))
    if lines:
        text += '\n'.join(['', '# Mod plugins (tools/exefs_plugins.py)', *lines, ''])   # installer/steps.py PLUGIN_MARKER
    args.patches_out.write_text(text, encoding='utf-8')
    write_lines(args.status, status)


# ---- the runs
OTHER_CLOCK = 0x0123456789AB   # ticks


def run(exe, out, ticks, timeout, only):
    """Lets the init of the module `only` run ('-': none) and leaves its record in out. (exit code, why there is no record
    or None); a run that the runtime refused has one."""
    out.mkdir(parents=True, exist_ok=True)
    for old in [f for f in out.iterdir() if f.is_file() and (f.name in ('record.json', 'run.log') or f.suffix == '.img')]:
        old.unlink()
    env = {name: value for name, value in os.environ.items() if not name.upper().startswith('TOTK_MODPATCH_')}
    env |= {'TOTK_PLUGIN_TICK_OFFSET': f'{ticks:#x}', 'TOTK_PLUGIN_ONLY': only, 'TOTK_BACKGROUND_WINDOW': '1',
            'TOTK_ASSUME_FOCUS': '1'}
    code, why = None, None
    try:
        done = subprocess.run([str(exe), '--plugin-init', str(out)], env=env, capture_output=True, timeout=timeout)
        code, log = done.returncode, (done.stdout or b'') + (done.stderr or b'')
    except subprocess.TimeoutExpired as late:
        log, why = (late.stdout or b'') + (late.stderr or b''), f'its init did not return within {timeout} s'
    log = log.decode(errors='replace').replace('\r\n', '\n')
    (out / 'run.log').write_text(log, encoding='utf-8')
    if not why and not (out / 'record.json').is_file():
        fatal = re.search(r'FATAL:(.*)', log)
        why = (f'its init crashed the service run: {fatal[1].strip()}' if fatal else
               f'its init ended the service run without a record (exit {code & 0xFFFFFFFF:#x})')
    return code, why


def describe(record, hook, impls):
    """A hook for the log of the setup."""
    name = record.name
    was = f'main+{hook.at:#x} (was {hook.old:#010x}) ->'
    if hook.kind == 'inline':
        return (f'inline hook {was} stub {name(hook.stub)} -> {impls.get(hook.impl, hex(hook.impl))}, callback {name(hook.callback)}, trampoline '
                f'{name(hook.trampoline)} ({hook.relocated or None}; back to site+4)')
    if hook.kind in ('code', 'data'):
        line = f'{hook.kind} main+{hook.at:#x} {hook.old:#010x} -> {hook.new:#010x}'
        line += f' (points at {name(hook.target)})' if hook.target is not None else ''
        line += f', to {", ".join(map(name, sorted(hook.to)))}' if hook.to else ''
        return line + (f', back to {", ".join(f"main+{at:#x}" for at in sorted(hook.back))}' if hook.back else '')
    line = f'{hook.kind} {was} {"bl" if hook.kind == "call" else "b"} {name(hook.target)}'
    return line + (f', Orig trampoline {name(hook.trampoline)}' if hook.trampoline is not None else '')


def report(record, label, game=frozenset()):
    """Judges a record and prints what is in it: (hooks, reasons)."""
    impls = hook_impls(record)
    hooks, reasons, notes = judge(record, impls, game)

    def counts(numbers, names={}):
        return ', '.join(f'{names.get(k, k)} x{n}' for k, n in numbers.items())

    for note in notes:
        print(f'  {note}')
    svcs = {INIT_SVCS.get(svc, hex(svc)): n for svc, n in record.svcs.items()}
    print(f'{label}: {len(record.writes)} words written into game modules, {len(record.aliases)} process-memory maps, '
          f'svcs {counts(svcs)}; GetInfo {counts(record.get_info)}; imports {counts(record.imports)}')
    for hook in hooks:
        print(f'  {describe(record, hook, impls)}')
        if hook.on_header:
            print(f'  note: main+{hook.at:#x} is main\'s module header, not code: the plugin has no address for this game '
                  f'update there, and this hook does nothing, as on the Switch')
    for reason in reasons:
        print(f'  REFUSED: {reason}')
    if not reasons:
        print(f'  accepted: {len(hooks)} hooks')
    return hooks, reasons


def try_plugin(module, args, game):
    """The two runs of a plugin and what they say about it: a Result."""
    records, hooks, reasons = [], [], []
    for number, ticks in ((1, 0), (2, OTHER_CLOCK)):
        folder, label = args.out / module.name / f'run{number}', f'{module.name} run {number}'
        code, why = run(args.exe, folder, ticks, args.timeout, module.name)
        if why:
            print(f'{label}: {why}; see {folder / "run.log"}')
            return Result(module, None, None, [], [why])
        print(f'{label}: exit {code}, tick offset {ticks:#x}')
        records.append(Record.load(folder))
        if number == 1:
            hooks, reasons = report(records[0], label, game)
            if records[0].refused:
                break
    else:
        changed = differences(*records)
        print(f'{module.name} run 1 against run 2: {len(changed)} differences' + (':' if changed else ''))
        for _, line in changed:
            print(f'  {line}')
        reasons += [f'two runs of the init differ in code: {line}' for in_code, line in changed if in_code][:1]
    return Result(module, records[0], args.out / module.name / 'run1', hooks, reasons)


# What the runtime says when it is sent to a place in main that is not the start of a function (runtime/dispatch.c)
NO_FUNCTION = re.compile(r'no function at guest pc 0x[0-9a-f]+ \(main\+0x([0-9a-f]+)\): not a function start')


def write_entries(results, path):
    found = sorted({int(m[1], 16) for r in results for why in r.reasons for m in NO_FUNCTION.finditer(why)})
    path.write_text(''.join(f'entry main {at:x}\n' for at in found), encoding='utf-8')
    if found:
        print('plugins: inits call main where the lift has no function start: ' + ', '.join(f'main+{at:#x}' for at in found))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--exe', type=Path, help='a totk.exe with the plugins in its layout')
    ap.add_argument('--out', type=Path, help='the folder for the records')
    ap.add_argument('--check', type=Path, help='judge the record in this folder; no run')
    ap.add_argument('--timeout', type=int, default=120, help='seconds a run may take')
    ap.add_argument('--exefs', type=Path, help='the game\'s ExeFS: a plugin may call what its main imports')
    ap.add_argument('--mods', type=Path, help='the mods folder')
    ap.add_argument('--patches', type=Path, help='the patch file so far')
    ap.add_argument('--patches-out', type=Path, help='the patch file with the plugins added')
    ap.add_argument('--status', type=Path)
    ap.add_argument('--entries-out', type=Path)
    args = ap.parse_args()
    sys.stdout.reconfigure(errors='replace')
    writes = args.patches_out or args.status
    if writes and not (args.mods and args.patches_out and args.status):
        ap.error('--mods, --patches-out and --status go together')
    game = game_imports(args.exefs)
    if args.check:
        record = Record.load(args.check)
        hooks, reasons = report(record, str(args.check), game)
        results = [Result(plugin, record, args.check, hooks, reasons) for plugin in record.plugins]
        if writes:
            write_out(results, args)
        return 1 if reasons else 0
    if not args.exe or not args.out:
        ap.error('--exe and --out, or --check')
    _, why = run(args.exe, args.out / 'list', 0, args.timeout, '-')
    if why:
        print(f'the service run without inits gave no record: {why}; see {args.out / "list" / "run.log"}')
        return 2
    results = []
    for module in Record.load(args.out / 'list').loaded:
        result = try_plugin(module, args, game)
        print(f'{module.name}: ' + (f'refused: {result.reasons[0]}' if result.reasons else
                                    f'accepted, {len(result.hooks)} hooks'))
        results.append(result)
    if writes:
        write_out(results, args)
    if args.entries_out:
        write_entries(results, args.entries_out)
    return 1 if any(result.reasons for result in results) else 0


if __name__ == '__main__':
    sys.exit(main())
