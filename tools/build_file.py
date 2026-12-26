"""build.ninja: which files the game is made of and the command for each.

Standard library only.
"""
import json
import os
import re
import sys
from pathlib import Path

LIBRARY = 'libtotkrt.a'
VERSION_HEADER = 'totk_version.h'
CHECKER = 'replace_check.c'         # of runtime/, for a lift with --replace-check alone (tools/native_build.py)
FFX = Path('third_party/FidelityFX')
# With a profile LLVM makes code that never ran small. In a function that can be entered at every instruction (a jump the
# translator does not know) that takes the compiler minutes: 540 s for one file of 1.4.3 instead of 19 s. The files with this many
# such instructions do without.
ENTRIES_MANY = 1000
KEEP_SPEED = '-mllvm -pgso=false'

# runtime/ headers with a game version's own addresses. What includes one is compiled in the install, not into the library, which
# one release has for all versions: there the addresses of one version would be in every install.
OF_A_VERSION = re.compile(r'^\s*#\s*include\s+"(patches|romfs_config)\.h"', re.M)


def sources(runtime, windows, skip=()):
    """The C and C++ files of runtime/ for this system: *_win and totk.rc, or *_linux; *_sdl is the window's off Windows."""
    places = ('*.c', '*.cpp', '*.rc', 'platform/*.c', 'ui/*.cpp', 'third_party/imgui/*.cpp', 'third_party/imgui/backends/*.cpp',
              *(f'{FFX.as_posix()}/sdk/src/{d}/*.cpp' for d in ('shared', 'backends/vk', 'components/*')))
    not_ours = ('_sdl', '_linux') if windows else ('_win',)
    return sorted(p for place in places for p in runtime.glob(place)
                  if p.name not in skip and not p.stem.endswith(not_ours) and (windows or p.suffix != '.rc'))


def install_side(runtime):
    """The names of the files that are compiled in the install, with the player's own headers."""
    return {p.name for pattern in ('*.c', '*.cpp') for p in runtime.glob(pattern) if OF_A_VERSION.search(p.read_text(encoding='utf-8', errors='replace'))}


def generated(gen, module):
    """The C files of a lifted module (recomp/gen.py's manifest.json) and the names of those with many entries."""
    folder = gen / module
    info = json.loads((folder / 'manifest.json').read_text(encoding='utf-8'))
    files = [folder / c for c in info['chunks']]
    if folder / f'{module}_table.c' not in files:
        files.append(folder / f'{module}_table.c')
    lost = [f for f in files if not f.is_file()]
    if lost:
        sys.exit(f'{module}: {len(lost)} files of its manifest.json are missing, first {lost[0]}')
    return files, {c['file'] for c in info.get('chunk_info', []) if c.get('entries', 0) >= ENTRIES_MANY}


class BuildFile:
    """objects: {module, 'runtime' or 'replace': [files]}; target: what the build makes."""

    def __init__(self, kit, gen, out, runtime, jobs):
        self.kit, self.gen, self.out, self.runtime = kit, gen, out, runtime
        self.objects = {}
        self.lines = ['# Written by tools/build_file.py; do not edit.', 'ninja_required_version = 1.10', f'builddir = {kit.path(out)}']
        cache = os.environ.get('SCCACHE')       # a program that remembers what a compiler made of the same input
        self.set('cc', f'{kit.quote(cache)} {kit.tool(kit.clang)}' if cache else kit.tool(kit.clang))
        own = f'-I {kit.arg(runtime)} -I {kit.arg(gen)}'
        ffx = runtime / FFX
        more = [out, *([kit.deps / 'include'] if kit.deps else []), kit.vma(), runtime / 'third_party/imgui', ffx / 'sdk/include', ffx / 'sdk/src/backends/shared', ffx / 'spirv']
        self.set('genflags', f'{" ".join(kit.gen)} {own}')
        self.set('rtflags', ' '.join([*kit.rt, own, *(f'-I {kit.arg(d)}' for d in more)]))
        # The map tells where every function went (tools/prof_report.py, totk.sym). -Xlinker: a path may have a comma
        self.set('ldflags', ' '.join([*kit.link, '-Xlinker', kit.quote(f'--Map={kit.place(out / "totk.map").as_posix()}')]))
        self.set('libs', ' '.join(kit.libs))
        self.lines += ['pool gen', f'  depth = {jobs}']
        self.compiler('cc_gen', '$genflags')
        self.compiler('cc_rt', '$rtflags')
        # AMD's files expect Microsoft's compiler
        self.compiler('cc_ffx', f'$rtflags -include ffx_compat.h -I {kit.arg(ffx)} -I {kit.arg(ffx / "sdk/src/shared")} -w')
        self.rule('rc', f'{kit.tool(kit.windres)} -I {kit.arg(runtime)} -I {kit.arg(out)} -O coff $in -o $out', 'RC $in')

    def set(self, name, value):
        self.lines.append(f'{name} = {value}')

    def rule(self, name, command, says, *more):
        self.lines += [f'rule {name}', f'  command = {command}', f'  description = {says}', *(f'  {m}' for m in more)]

    def compiler(self, name, flags):
        self.rule(name, f'$cc {flags} -MD -MF $out.d -c $in -o $out', 'CC $in', 'deps = gcc', 'depfile = $out.d')

    def edge(self, made, rule, inputs, also=(), *settings):
        """also: what it depends on beside its inputs."""
        path = self.kit.path
        text = f'build {path(made)}: {rule} {" ".join(map(path, inputs))}'
        self.lines += [f'{text} | {" ".join(map(path, also))}' if also else text, *(f'  {s}' for s in settings)]

    # ---- what there is
    def module(self, name, there=()):
        """there: objects that lie in the build folder already, made by another build."""
        files, slow = generated(self.gen, name)
        profile = [self.kit.profile] if self.kit.profile else []
        for f in files:
            o = self.gen_object(name, f)
            if o not in there:
                self.edge(o, 'cc_gen', [f], profile, 'pool = gen', *([f'genflags = $genflags {KEEP_SPEED}'] if profile and f.name in slow else []))
            self.objects.setdefault(name, []).append(o)

    def gen_object(self, module, f):
        return self.out / 'obj' / module / f'{f.stem}.o'

    def runtime_files(self, files, also=()):
        """also: what each depends on that the compiler does not see."""
        profile = [self.kit.profile] if self.kit.profile else []
        for f in files:
            inside = f.relative_to(self.runtime) if f.is_relative_to(self.runtime) else Path(f.name)
            o = self.out / 'obj' / 'runtime' / inside.with_suffix('.o')
            if f.suffix == '.rc':       # nothing tells Ninja what it embeds
                self.edge(o, 'rc', [f], [*(self.runtime / n for n in ('totk.manifest', 'totk.ico', 'versioninfo.inc')), self.out / VERSION_HEADER])
            else:
                self.edge(o, 'cc_ffx' if inside.is_relative_to(FFX / 'sdk') else 'cc_rt', [f], [*profile, *also])
            self.objects.setdefault('runtime', []).append(o)

    def replacements(self, ours):
        """Behind the runtime: the game's interruptions take all from the first lifted function to the last for lifted code."""
        lines, self.objects['replace'] = ours.ninja(self.kit.rt, self.runtime, self.kit.path, self.kit.arg)
        self.lines += lines

    # ---- what is made of it
    def library(self):
        # The names go through a file: Windows takes 32,767 characters of a command, and an output folder with a long path passes that
        self.rule('ar', f'{self.kit.tool(self.kit.ar)} rcs $out @$out.rsp', 'AR $out', 'rspfile = $out.rsp', 'rspfile_content = $in_newline')
        self._target(self.out / LIBRARY, 'ar')

    def program(self, library=None, also=()):
        """also: what the link depends on beside the objects."""
        # The whole library: some of our files have a stand-in for what another one does better, and a linker that takes files as
        # it needs them would stop at the stand-in
        ours = f' -Wl,--whole-archive {self.kit.arg(library)} -Wl,--no-whole-archive' if library else ''
        self.rule('link', f'$cc $ldflags @$out.rsp{ours} $libs -o $out', 'LINK $out', 'rspfile = $out.rsp', 'rspfile_content = $in_newline')
        self._target(self.out / ('totk.exe' if self.kit.windows else 'totk'), 'link', [*([library] if library else []), *also])

    def _target(self, target, rule, also=()):
        every = [o for objects in self.objects.values() for o in objects]
        self.edge(target, rule, every, also)
        self.lines += [f'build objects: phony {" ".join(map(self.kit.path, every))}', f'default {self.kit.path(target)}', '']
        self.target = target

    def text(self):
        return '\n'.join(self.lines)
