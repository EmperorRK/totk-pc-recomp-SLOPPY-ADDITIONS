"""Locate tools, libraries and metadata in a release folder or a source checkout."""
from __future__ import annotations

import hashlib
import os
import shutil
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path

WIN = os.name == 'nt'
EXE = '.exe' if WIN else ''
NINJA_NAME = 'totk_ninja.exe' if WIN else 'ninja'
UCRT = Path(r'C:\msys64\ucrt64\bin')
SUPPORTED = ('1.2.1', '1.4.3', '1.1.0')
KIT = 'build-kit'
KIT_ITEMS = (
    'python', 'llvm', 'runtime', 'bin', 'recomp', 'tools', 'data', 'installer',
    'licenses', 'THIRD_PARTY_NOTICES.md', 'LICENSE', 'totk.ini.example', 'VERSION',
)
TEMP_IN_DEST = Path('build-cache', 'work') if WIN else Path('.setup-temp')


def version_tag(version: str) -> str:
    return 'v' + version.replace('.', '')


@dataclass(frozen=True)
class Layout:
    root: Path
    dev: bool
    release: str
    python: Path
    tools: Path
    recomp: Path
    llvm: Path
    deps: Path | None
    runtime: Path
    runtime_lib: Path
    ninja: Path
    xlate: Path
    dlls: tuple[Path, ...] = field(default_factory=tuple)
    shader_list: Path | None = None
    ini_example: Path | None = None
    temp: Path | None = None
    sysroot: Path | None = None
    runtime_lib_v2: Path | None = None
    pgo_dir: Path | None = None
    tkmerge: Path | None = None

    @property
    def clang(self) -> Path:
        return self.llvm / 'bin' / ('clang' + EXE)

    def runtime_lib_for(self, cpu: str) -> Path | None:
        chosen = self.runtime_lib_v2 if cpu == 'v2' else self.runtime_lib
        if chosen and chosen.is_file():
            return chosen
        return None if self.dev else chosen

    def pgo(self, version: str) -> Path | None:
        if not self.pgo_dir:
            return None
        candidate = self.pgo_dir / f'pgo-{version_tag(version)}.profdata'
        return candidate if candidate.is_file() else None

    def patches(self, version: str) -> Path:
        return self.recomp / f'patches-{version_tag(version)}.txt'

    def expected(self, version: str) -> Path:
        return self.tools / 'data' / f'expected-v{version}.json'

    def missing(self, cpu: str = 'v3') -> list[str]:
        """List required kit paths that are absent for the given CPU level."""
        rt_lib = self.runtime_lib_for(cpu)
        required: list[Path] = [
            self.python,
            *(self.tools / f'build_{part}.py' for part in ('game', 'file', 'kit', 'objects', 'parts')),
            self.tools / 'prepare_shaders.py',
            self.tools / 'pack_shader_cache.py',
            self.tools / 'make_romfs_patches.py',
            self.tools / 'ultrawide_layout.py',
            self.tools / 'button_icons.py',
            self.tools / 'fast_quick_menu.py',
            self.recomp / 'gen.py',
            self.root / 'installer' / 'core' / 'window.py',
            self.clang,
            self.runtime,
            self.ninja,
            self.xlate,
            *self.dlls,
        ]
        if self.deps:
            required.extend([self.deps / 'include', self.deps / 'lib'])
        if rt_lib:
            required.append(rt_lib)
        for ver in SUPPORTED:
            required.extend([self.patches(ver), self.expected(ver)])
        if self.shader_list:
            required.append(self.shader_list)
        if self.sysroot:
            required.append(self.sysroot)
        return [str(p) for p in required if not p.exists()]


def release_python(root: Path | str) -> Path:
    return Path(root) / 'python' / ('python.exe' if WIN else 'bin/python3')


def is_release(root: Path | str) -> bool:
    return release_python(root).is_file()


def release_layout(root: Path | str) -> Layout:
    base = Path(root)
    ver_file = base / 'VERSION'
    rel = ver_file.read_text(encoding='utf-8').strip() if ver_file.is_file() else 'unknown'
    dlls = (base / 'bin' / 'SDL3.dll', base / 'bin' / 'libopus-0.dll') if WIN else (base / 'bin' / 'libSDL3.so.0',)
    return Layout(
        root=base,
        dev=False,
        release=rel,
        python=release_python(base),
        tools=base / 'tools',
        recomp=base / 'recomp',
        llvm=base / 'llvm',
        deps=base / 'runtime' / 'deps',
        runtime=base / 'runtime',
        runtime_lib=base / 'runtime' / 'libtotkrt.a',
        runtime_lib_v2=base / 'runtime' / 'libtotkrt-v2.a',
        ninja=base / 'bin' / NINJA_NAME,
        xlate=base / 'bin' / ('totk_xlate' + EXE),
        tkmerge=base / 'bin' / ('totk_tkmerge' + EXE),
        dlls=dlls,
        shader_list=base / 'data' / 'shader_list.tsv',
        ini_example=base / 'totk.ini.example',
        pgo_dir=base / 'data',
        temp=None,
        sysroot=None if WIN else base / 'llvm' / 'sysroot',
    )


def _git_short(root: Path) -> str:
    res = subprocess.run(['git', '-C', str(root), 'rev-parse', '--short', 'HEAD'],
                         capture_output=True, text=True)
    return res.stdout.strip() if res.returncode == 0 else ''


def dev_layout(root: Path | str) -> Layout:
    base = Path(root)
    semver = (base / 'VERSION').read_text(encoding='utf-8').strip()
    rel = f'{semver}-dev+{_git_short(base) or "unknown"}'
    if WIN:
        embed = base / 'build' / 'py314-embed' / 'py' / 'python.exe'
        llvm_trees = sorted(p.parent.parent for p in (base / 'toolchain').glob('llvm-mingw-*/llvm-mingw-*/bin/clang.exe'))
        deps = base / 'toolchain' / 'deps-mingw'
        return Layout(
            root=base,
            dev=True,
            release=rel,
            python=embed if embed.is_file() else Path(sys.executable),
            tools=base / 'tools',
            recomp=base / 'recomp',
            llvm=llvm_trees[-1] if llvm_trees else base / 'toolchain' / 'llvm-mingw-missing',
            deps=deps,
            runtime=base / 'runtime',
            runtime_lib=base / 'build' / 'install-rtlib' / 'libtotkrt.a',
            runtime_lib_v2=base / 'build' / 'install-rtlib' / 'libtotkrt-v2.a',
            ninja=UCRT / 'ninja.exe',
            xlate=base / 'build' / 'xlate' / 'totk_xlate.exe',
            tkmerge=base / 'build' / 'tkmerge' / 'totk_tkmerge.exe',
            dlls=tuple(sorted((deps / 'bin').glob('*.dll'))),
            shader_list=None,
            ini_example=base / 'totk.ini.example',
            temp=base / 'build' / 'install-temp',
            pgo_dir=base / 'build' / 'pgo',
        )
    clang = shutil.which('clang')
    ninja = shutil.which('ninja')
    return Layout(
        root=base,
        dev=True,
        release=rel,
        python=Path(sys.executable),
        tools=base / 'tools',
        recomp=base / 'recomp',
        llvm=Path(clang).parent.parent if clang else base / 'toolchain' / 'clang-missing',
        deps=None,
        runtime=base / 'runtime',
        runtime_lib=base / 'build' / 'install-rtlib' / 'libtotkrt.a',
        runtime_lib_v2=base / 'build' / 'install-rtlib' / 'libtotkrt-v2.a',
        ninja=Path(ninja) if ninja else base / 'toolchain' / 'ninja-missing',
        xlate=base / 'build' / 'xlate' / 'totk_xlate',
        tkmerge=base / 'build' / 'tkmerge' / 'totk_tkmerge',
        shader_list=None,
        ini_example=base / 'totk.ini.example',
        temp=base / 'build' / 'install-temp',
    )


def find(root: Path | str | None = None) -> Layout:
    base = Path(root or Path(__file__).resolve().parent.parent).resolve()
    return release_layout(base) if is_release(base) else dev_layout(base)


def uses_kit(layout: Layout) -> bool:
    return WIN and not layout.dev


def kit_folder(dest: Path | str) -> Path:
    return Path(dest) / KIT


def temp_folder(base: Path | str, dest: Path | str) -> Path:
    target = Path(dest)
    key = str(target).lower() if WIN else str(target)
    digest = hashlib.sha256(key.encode('utf-8')).hexdigest()[:8]
    return Path(base) / f'{target.name or "root"}-{digest}'


def temp_for(layout: Layout, dest: Path | str, override: Path | str | None = None) -> Path:
    base = override or layout.temp
    return temp_folder(Path(base).resolve(), dest) if base else Path(dest) / TEMP_IN_DEST
