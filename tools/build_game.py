"""Compile the lifted C of one game version, link it with the runtime, and leave build/<version>/totk.exe (totk on Linux).

    .venv\\Scripts\\python tools\\build_game.py --version v121              # generated/v121 -> build/v121/totk.exe
    ... --out build/v121-mine                                            # another folder; takes what is the same from build/v121
    ... --toolchain <llvm-mingw> --out build/v121-llvm                   # with llvm-mingw, as a release does
    ... --make-runtime-lib --out build/lib                               # runtime/ alone, as libtotkrt.a: no game data in it
    ... --runtime-lib build/lib/libtotkrt.a                              # an install: the lifted C, and what needs the player's headers

It writes build.ninja and lets Ninja run it, which compiles what changed since the last time. The parts:

    build_kit.py       the programs, flags, libraries, and how paths are written (--portable: a folder that can move)
    build_file.py      build.ninja: the files and their commands
    build_parts.py     modules.c (what the build knows of the game), the version, totk.sym, the game's changed files
    build_objects.py   checks every object before the link, and takes objects from build/<version>
    hostmem.py         the memory there is, and what the compilers took

The game's folders: --exefs and --romfs, by default extracted/<version> in the folder that config.local.toml names under [work] dir,
where tools/extract.py writes them, or in build/. They go into the exe as the place it looks in when nothing else says one. The build
makes romfs-index.bin and romfs_config.h from the RomFS (romfs_index.py), and without one it stops, because the game would at its
start; --no-romfs builds all the same.

The setup reads the lines "[n/m] ...", "compile: ..." and "..., N jobs".

Standard library only.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import sys
import time
import tomllib

sys.path.insert(0, str(Path(__file__).resolve().parent))    # a release's Python looks nowhere by itself
import build_file  # noqa: E402
import build_objects  # noqa: E402
import build_parts  # noqa: E402
import check_isa  # noqa: E402
import hostmem  # noqa: E402
import romfs_index  # noqa: E402
from build_file import BuildFile, CHECKER, LIBRARY, VERSION_HEADER  # noqa: E402, F401
from build_kit import DEFAULT_DEPS, Kit, LIFTED_ABI, ROOT, VMA_FETCH, WINDOWS  # noqa: E402, F401
from build_objects import file_sha256, write_if_changed  # noqa: E402
from build_parts import display_version, port_version, version_header  # noqa: E402, F401
from build_shaders import stale as stale_shaders  # noqa: E402

RUNTIME = ROOT / 'runtime'
INSTALL_SIDE = build_file.install_side(RUNTIME)     # what a release ships as source, beside the library

GiB = 1 << 30
JOB_MEM = 768 << 20         # for one compile: 120-180 MiB for a file of lifted code, 568 MiB for the largest table (1.2.1)
MEM_BUDGET, MEM_SHARE = 50 * GiB, 0.8


def compile_budget(total, free):
    """What all compiles together may take: most of the RAM, and most of what is free of it now (None: not known). By the RAM alone
    a PC with 8 GiB and a browser open ran out of memory."""
    return min(MEM_BUDGET, *(int(max(0, n) * MEM_SHARE) for n in (total, free) if n is not None))


def mib(n):
    return f'{n / (1 << 20):,.1f} MiB'


def options():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    add, switch = ap.add_argument, lambda name, says: ap.add_argument(name, action='store_true', help=says)
    add('--version', default='v121', help='the game version (default %(default)s)')
    add('--gen', type=Path, help='the lifted C (default generated/<version>)')
    add('--out', type=Path, help='the build folder (default build/<version>)')
    add('--runtime', type=Path, default=RUNTIME, help='another folder in place of runtime/')
    add('--modules', help='of the lifted modules only these, with commas')
    add('--skip-runtime', default='', help='files of runtime/ to leave out, with commas; something else has to define what they do')
    add('--jobs', type=int, help='compiles at a time (default: what the processor and the free memory allow)')
    switch('--compile-only', 'no link')
    switch('--full-build', 'take no object of build/<version>')
    switch('--verbose', 'say for each object that is compiled why the one of build/<version> does not do')
    add('--exefs', type=Path, help="the folder of the game's code that the exe looks in")
    add('--romfs', type=Path, help="the folder of the game's files that the exe looks in, with index.json")
    add('--profile', type=Path, help='the folder for saves and settings (default build/profile for v121, build/profile-<version> for others)')
    switch('--no-romfs', 'build without the index of the RomFS; the exe then stops at its start')
    add('--expected', type=Path, help="the hashes of the game's code (default tools/data/expected-v<number>.json)")
    add('--toolchain', type=Path, help='an LLVM folder with bin/clang: llvm-mingw on Windows')
    add('--deps', type=Path, help=f'the libraries for --toolchain, with include/, lib/ and bin/ (default {DEFAULT_DEPS.relative_to(ROOT).as_posix()})')
    add('--sysroot', type=Path, help='Linux: the C library to build against')
    add('--ninja', type=Path, help='the Ninja to run')
    switch('--portable', "no whole paths in build.ninja, so that the kit's folder can move")
    add('--cpu', choices=('v2', 'v3'), default='v3', help='v2: for processors without AVX2; slower')
    switch('--online', 'with online co-op, which is not finished (docs/online.md)')
    switch('--make-runtime-lib', f'make {LIBRARY} of runtime/ and nothing else')
    add('--runtime-lib', type=Path, help=f'link this {LIBRARY} and compile of runtime/ only what needs headers of the game')
    add('--pgo', metavar='gen|FILE', help='gen: an exe that counts what runs; FILE: compile with that profile (docs/pgo.md)')
    # To compare builds of one lift
    switch('--gen-o2', 'the lifted code at -O2, as with a profile')
    add('--lifted-abi', type=int, choices=(0, 1, 2), default=LIFTED_ABI, help='how lifted functions call each other (runtime/cpu.h)')
    for name, says in (('--fpform', 'cheaper forms of the floating point checks with the same results'), ('--fpnative', 'no check of results where the processor gives the same')):
        add(name, action=argparse.BooleanOptionalAction, default=True, help=f'{says} (runtime/simd_fp.h)')
    return ap.parse_args()


def game_folders(o):
    if not (o.exefs and o.romfs):
        config = ROOT / 'config.local.toml'
        work = tomllib.loads(config.read_text(encoding='utf-8')).get('work', {}).get('dir', 'build') if config.is_file() else 'build'
        extracted = ROOT / work / 'extracted' / o.version
    found = {'exefs': o.exefs or extracted / 'exefs', 'romfs': o.romfs or extracted / 'romfs',
             'profile': o.profile or ROOT / 'build' / ('profile' if o.version == 'v121' else f'profile-{o.version}')}
    return {name: p.resolve() for name, p in found.items()}


def expected_hashes(o):
    if not o.expected and o.version not in build_parts.VERSIONS:
        sys.exit(f'no expected hashes known for {o.version}; pass --expected')
    path = o.expected or ROOT / 'tools' / 'data' / f'expected-v{build_parts.VERSIONS[o.version]}.json'
    return json.loads(path.read_text(encoding='utf-8'))['exefs_sha256']


def install_stamp(out, runtime, library):
    """A file that changes when the library, the sources beside it or a header does. The files of a release all have one date, so to
    Ninja nothing changes when the setup unpacks a new one over the old."""
    side = build_file.install_side(runtime)
    files = [library, *sorted(p for p in runtime.rglob('*') if p.suffix in ('.h', '.inc') or p.parent == runtime and p.name in side)]
    names = [LIBRARY, *(p.relative_to(runtime).as_posix() for p in files[1:])]
    text = ''.join(f'{file_sha256(p)} {name}\n' for p, name in zip(files, names))
    stamp = out / 'obj' / 'runtime' / 'inputs.sha256'
    write_if_changed(stamp, hashlib.sha256(text.encode()).hexdigest() + '\n')
    return stamp


class Build:
    def __init__(self, o):
        self.o = o
        self.gen = (o.gen or ROOT / 'generated' / o.version).resolve()
        self.home = (ROOT / 'build' / o.version).resolve()      # of the build that others take objects from
        self.out = o.out.resolve() if o.out else self.home
        self.runtime = o.runtime.resolve()
        self.library = o.runtime_lib.resolve() if o.runtime_lib else None
        self.kit = Kit(self.out, **vars(o))
        self.kit.check()
        self.env = self.kit.environment()

    # ---- before Ninja
    def look(self):
        """What is there and what is asked for go together, or the build stops here."""
        o, gen = self.o, self.gen
        if not (gen / 'layout.json').is_file():
            sys.exit(f'{gen / "layout.json"} not found: run the generator first')
        if self.library and not self.library.is_file():
            sys.exit(f'{self.library} not found: build it with --make-runtime-lib')
        self.layout, self.hashes, self.folders = build_parts.read_layout(gen), expected_hashes(o), game_folders(o)
        self.has_romfs = (self.folders['romfs'] / 'index.json').is_file()
        if not (self.has_romfs or o.no_romfs or o.make_runtime_lib or o.compile_only):
            sys.exit(f'{self.folders["romfs"] / "index.json"} not found: without the RomFS the game stops at start. Run tools/extract.py, which '
                     'writes extracted/<version> into the [work] dir of config.local.toml, pass --romfs DIR, or --no-romfs to build without it')
        names = [m['name'] for m in self.layout]
        wanted = o.modules.split(',') if o.modules else names
        if not set(wanted) <= set(names):
            sys.exit(f'unknown modules {sorted(set(wanted) - set(names))}; the layout has {names}')
        self.linked = [n for n in names if n in wanted]
        unknown = [m['name'] for m in self.layout if 'file' not in m and m['name'] not in self.hashes]
        if unknown:
            sys.exit(f'no exefs_sha256 for {unknown} in the expected hashes')
        stale = stale_shaders(self.runtime)
        if stale:
            sys.exit(f'{stale[0]}: its SPIR-V header no longer matches; run python tools/build_shaders.py')

    def write_parts(self):
        """Everything beside build.ninja that is compiled in or lies beside the exe."""
        o, out = self.o, self.out
        write_if_changed(out / 'modules.c', build_parts.modules_c(self.gen, self.layout, self.linked, self.hashes, self.folders, o.version))
        write_if_changed(out / VERSION_HEADER, version_header(port_version()))
        if self.has_romfs:
            count, size, seconds = romfs_index.write(self.folders['romfs'], out)
            print(f'romfs index: {count} files, {mib(size)}, {seconds:.1f} s')
        else:
            romfs_index.write_placeholder(out)
            print(f'build_game: warning: no {self.folders["romfs"] / "index.json"}; the game will have no RomFS', file=sys.stderr)
        build_parts.copy_romfs_patches(o.version, out)
        if not self.library:        # the library has the menu's texts, and a release not this script
            from ui_text_ids import id_names, include_text, shipped_text
            write_if_changed(out / 'ui_text_ids.inc', include_text(id_names(self.runtime / 'ui_text.h')))
            write_if_changed(out / 'ui_text_shipped.inc', shipped_text(ROOT / 'lang'))

    def replacements(self):
        """Our own functions in place of lifted ones (recomp/replace.py), or None."""
        if self.o.make_runtime_lib or not (self.gen / 'replace.json').is_file():
            return None
        import native_build
        return native_build.Replacements(self.gen, self.out)

    def take_objects(self, file):
        """Objects of build/<version> for this build in another folder."""
        self.lifted = {}            # {object: whether it is compiled for speed}
        if self.o.make_runtime_lib:
            return set()
        for name in self.linked:
            files, slow = build_file.generated(self.gen, name)
            self.lifted |= {file.gen_object(name, f): f.name in slow for f in files}
        if self.out == self.home or self.o.portable:
            return set()
        began, taken, why = time.monotonic(), set(), {}
        if not self.o.full_build:
            taken, why = build_objects.take(self.out, self.home, lambda: build_objects.Recipes(self.kit, self.runtime, self.gen), self.lifted)
            print(f'build_game: reused {len(taken)} of {len(self.lifted)} generated objects of {self.kit.place(self.home).as_posix()} (hardlinks), compiling '
                  f'{len(why)} ({time.monotonic() - began:.1f} s to check)' + (f': {next(iter(why.values()))}' if why and not taken else ''))
        for object_, reason in why.items() if self.o.verbose else ():
            print(f'  compiles {object_.relative_to(self.out).as_posix()}: {reason}')
        return taken

    def write_ninja(self, jobs):
        o, out, runtime = self.o, self.out, self.runtime
        self.ours = self.replacements()
        skip = {*o.skip_runtime.split(','), *(() if self.ours and self.ours.check else (CHECKER,))}
        file = BuildFile(self.kit, self.gen, out, runtime, jobs)
        self.taken = self.take_objects(file)
        elsewhere = build_objects.give_back(out, self.taken)
        for name in () if o.make_runtime_lib else self.linked:
            file.module(name, self.taken)
        side = build_file.install_side(runtime)
        sources = build_file.sources(runtime, self.kit.windows, skip)
        if o.make_runtime_lib:
            file.runtime_files(p for p in sources if p.name not in side)
            file.library()
        else:
            stamp = []
            if self.library:
                stamp = [install_stamp(out, runtime, self.library)]
                sources = [p for p in sources if p.name in side or p.name == CHECKER]       # the checker is in no library
            file.runtime_files([*sources, out / 'modules.c'], stamp)
            if self.ours:
                file.replacements(self.ours)
            file.program(self.library, [*stamp, *([elsewhere] if elsewhere else [])])
        write_if_changed(out / 'build.ninja', file.text())
        self.file = file

    # ---- Ninja
    def ninja(self, targets):
        """What hostmem.run_measured says of it. A command line has room for some hundred objects."""
        targets = [t if isinstance(t, str) else self.kit.place(t).as_posix() for t in targets]
        for at in range(0, len(targets), 200):
            result = hostmem.run_measured([str(self.kit.ninja), '-f', str(self.out / 'build.ninja'), '-j', str(self.jobs), *targets[at:at + 200]], ROOT, self.env)
            if result[0]:
                break
        return result

    def compile(self):
        if self.ours:
            self.compile_ours()
        code, seconds, one, every = self.ninja(['objects'])
        print(f'compile: {seconds:.1f} s, peak {mib(one)} per process' + (f', {mib(every)} all processes' if every else ''))
        if code:
            sys.exit(code)
        for name, objects in self.file.objects.items():
            print(f'  {name:8} {len(objects):5} objects {mib(sum(o.stat().st_size for o in objects)):>14}')

    def compile_ours(self):
        """Our functions first: the rest needs to know that they are all there."""
        import native_build
        ours = self.ours
        if ours.sources and (code := self.ninja(ours.native_objects())[0]):
            sys.exit(code)
        unseen, reasons = ours.check_symbols(native_build.nm_tool(self.kit.clang))
        if unseen:
            write_if_changed(self.out / 'replace_unseen.c', unseen)
        print(f'build_game: {len(ours.info["functions"])} lifted functions have a replacement'
              + (f', native commit {ours.commit[:12]}' if ours.commit else '')
              + (f'; with the checker, {sum(map(bool, reasons))} out of its reach' if ours.check else ''), flush=True)

    def check(self):
        """No object goes into the game that is not what the compiler wrote."""
        began = time.monotonic()
        every = [o for objects in self.file.objects.values() for o in objects if o not in self.taken]      # those were checked when taken
        hashes = build_objects.Hashes(self.out)
        bad = hashes.spoiled(every)
        for o in bad:
            print(f'build_game: object {self.kit.place(o).as_posix()} does not match its hash; deleting it to recompile')
            o.unlink()
        if bad:
            code = self.ninja(bad)[0]
            if code:
                sys.exit(code)
            hashes.spoiled(bad)
        hashes.save()
        print(f'objects verified: {len(every)}, recompiled after a hash mismatch: {len(bad)} ({time.monotonic() - began:.1f} s)')
        if self.o.cpu == 'v2':      # assembly and attributes in the source ask for more than -march allows
            fail = check_isa.check_objects([*self.file.objects['runtime'], *self.file.objects.get('replace', ())], self.objdump(), self.out / 'obj' / 'runtime' / 'isa-v2.json')
            if fail:
                sys.exit(f'build_game: {fail}')
        if self.out == self.home and self.lifted and not self.o.portable:
            deps = build_objects.read_by_compiler(self.kit.ninja, self.out / 'build.ninja', ROOT, self.env)
            build_objects.record(self.out, build_objects.Recipes(self.kit, self.runtime, self.gen), self.lifted, deps)

    def objdump(self):
        folder = self.kit.clang.parent
        found = [p for name in ('llvm-objdump', 'objdump') if (p := folder / (name + self.kit.clang.suffix)).is_file()]
        return str(found[0]) if found else check_isa.find_objdump()

    def link(self):
        target = self.file.target
        name = self.kit.place(target)
        if self.o.make_runtime_lib:
            target.unlink(missing_ok=True)      # or it keeps what is no longer in runtime/
        code, seconds, one, _ = self.ninja([target])
        print(f'link: {seconds:.1f} s, peak {mib(one)}')
        if code:
            print(f'build_game: link failed for {name.as_posix()}. See the linker errors above.', file=sys.stderr)
            sys.exit(code)
        if self.o.make_runtime_lib:
            print(f'{name}: {mib(target.stat().st_size)}')
            return
        count = build_parts.write_crash_names(self.out / 'totk.map', self.out / 'totk.sym')
        print(f'{name.with_name("totk.sym")}: {count} host symbols')
        for dll in self.kit.dlls:
            write_if_other(dll, self.out / dll.name)
        sizes, whole = build_parts.sections(target)
        print(f'{name}: file {mib(target.stat().st_size)}, image {mib(whole)}; ' + ', '.join(f'{k} {mib(v)}' for k, v in sizes.items() if k.startswith('.') and v))
        if whole > 3 * GiB // 2:
            print('build_game: warning: image over 1.5 GiB; code reaches only 2 GiB', file=sys.stderr)

    def run(self):
        self.look()
        cpus, free = os.cpu_count() or 1, hostmem.available_ram()
        budget = compile_budget(hostmem.total_ram(), free)
        self.jobs = self.o.jobs or max(1, min(cpus, budget // JOB_MEM))
        if not self.o.jobs:
            print(f'build_game: {cpus} CPUs, {mib(budget)} for compile jobs' + ('' if free is None else f' ({mib(free)} free memory)'), flush=True)
        self.write_parts()
        self.write_ninja(self.jobs)
        lifted = [] if self.o.make_runtime_lib else self.linked
        print(f'build_game: {len(self.lifted)} generated files in {len(lifted)} modules ({", ".join(lifted)}), {self.jobs} jobs', flush=True)
        self.compile()
        self.check()
        if not self.o.compile_only:
            self.link()


def write_if_other(source, to):
    if not to.is_file() or to.read_bytes() != source.read_bytes():
        to.write_bytes(source.read_bytes())


if __name__ == '__main__':
    Build(options()).run()
