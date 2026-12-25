"""Build the shader translator, build/xlate/totk_xlate(.exe): Ryujinx's shader translator plus our changes, as
one native program that turns the game's Maxwell shaders into SPIR-V.

The translator is tools/vendor/ryujinx. A copy of it gets our files, tools/xlate/totk, and the places that call them,
tools/xlate/hooks.patch. tools/xlate/Program.cs is the program around it. Needs the .NET 10
SDK and, on Windows, the MSVC build tools (docs/building.md). A program for Linux has to be built on Linux.

    python tools/build_xlate.py [--out DIR] [--id-only] [--llvm DIR] [--sysroot DIR]

Beside the program goes totk_xlate.id, a hash of everything that decides what the translator answers. The runtime puts
it in the key of every cached shader (runtime/gfx_shader.c), so a changed translator never meets old answers.
--id-only writes that file for a program already built; it is up to you that it was built from these sources.
"""
import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VENDOR = ROOT / 'tools' / 'vendor' / 'ryujinx'
OURS = ROOT / 'tools' / 'xlate'
PROGRAM_SOURCES = ('Program.cs', 'totk_xlate.csproj')
HOOKS = OURS / 'hooks.patch'
ADDED = 'src/Ryujinx.Graphics.Shader/Totk'   # where our files go in the copy
WINDOWS = os.name == 'nt'
PROGRAM = 'totk_xlate.exe' if WINDOWS else 'totk_xlate'

# Stands for this script in the identity. Give it a new value when a change to the build below changes what the
# program answers: every player then translates all shaders again. Other edits here leave it alone.
RECIPE = '3303dae259efd463c31fe2329f302bf82f86c6fde47d07b54aa58d682047fce4'

# Sources that answer exactly as earlier ones did keep their identity, so nobody has to translate again: the hash of
# the sources, and the identity they go by. Only for a change proven to give the same bytes for the game's shaders.
SAME_ANSWERS = {
    '53b4f869e1b7210e5d6737225ddf9cfc049c5b4d4d9fa5a3da7b16795c81bde5':
        'fce84bf26aa7b62a2778a0dbc87320f3d60b86f05a223e82b7e3063e2b3b5b97',
}


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def our_files():
    return sorted((OURS / 'totk').glob('*.cs'))


def is_build_output(parts):
    """src/<project>/obj and src/<project>/bin, which an editor leaves behind."""
    return len(parts) > 2 and parts[0] == 'src' and parts[2] in ('obj', 'bin')


def vendor_files():
    """(path inside the vendored tree, file), in the order the identity hashes them."""
    for path in sorted(VENDOR.rglob('*')):
        inside = path.relative_to(VENDOR)
        if path.is_file() and not is_build_output(inside.parts):
            yield inside.as_posix(), path


def sources_hash():
    """The hash over the build recipe, our program, our changes and the vendored sources."""
    entries = [('build_xlate.py', RECIPE)]
    entries += [(p.name, sha256(p)) for p in [*(OURS / name for name in PROGRAM_SOURCES), HOOKS, *our_files()]]
    entries += [(f'vendor/{name}', sha256(path)) for name, path in vendor_files()]
    return hashlib.sha256(b''.join(f'{name}\0{digest}\n'.encode() for name, digest in entries)).hexdigest()


def identity():
    sources = sources_hash()
    return SAME_ANSWERS.get(sources, sources)


def write_identity(program):
    value = identity()
    target = program.with_suffix('.id')
    target.write_text(value + '\n', encoding='ascii')
    print(f'translator identity {value[:16]} -> {target}')


def check_vendor():
    """Stop when the vendored tree is no longer the upstream copy it claims to be. The upstream checkout under refs/ may
    stand at another commit and have other line ends, so its Git objects are compared and not its files."""
    checkout = ROOT / 'refs' / 'MacNativeGames'
    if not (checkout / 'vendor' / 'ryujinx').is_dir():
        print('no refs/MacNativeGames: the vendored translator is not compared with upstream')
        return
    fetch = (ROOT / 'tools' / 'fetch_refs.sh').read_text(encoding='utf-8')
    pin = re.search(r'^\s*fetch\s+MacNativeGames\s+\S+\s+(\S+)', fetch, re.M)
    if not pin:
        sys.exit('tools/fetch_refs.sh names no MacNativeGames commit')
    listing = subprocess.run(['git', '-C', str(checkout), 'ls-tree', '-r', f'{pin[1]}:vendor/ryujinx'],
                             capture_output=True, text=True)
    if listing.returncode:
        sys.exit(f'refs/MacNativeGames does not have the pinned commit: {listing.stderr.strip()}')
    upstream = {}
    for line in listing.stdout.splitlines():
        about, name = line.split('\t', 1)
        upstream[name] = about.split()[2]
    here = {}
    for name, path in vendor_files():
        data = path.read_bytes()
        here[name] = hashlib.sha1(f'blob {len(data)}\0'.encode() + data).hexdigest()
    different = sorted(name for name, _ in here.items() ^ upstream.items())
    if different:
        names = list(dict.fromkeys(different))
        sys.exit(f'tools/vendor/ryujinx differs from upstream in {len(names)} files: {", ".join(names[:5])} ...')
    print(f'the vendored translator matches upstream ({len(here)} files)')


def changed_sources(build):
    """A copy of the vendored sources with our files in it and the hooks that call them."""
    tree = build / 'ryujinx'
    shutil.rmtree(tree, ignore_errors=True)
    for name, path in vendor_files():
        target = tree / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, target)
    (tree / ADDED).mkdir()
    for path in our_files():
        shutil.copy2(path, tree / ADDED / path.name)
    # Git must not look for a repository above the copy: inside one it skips the files of a patch without a word.
    alone = os.environ | {'GIT_CEILING_DIRECTORIES': str(build)}
    done = subprocess.run(['git', 'apply', '--whitespace=nowarn', str(HOOKS)],
                          cwd=tree, env=alone, capture_output=True, text=True)
    if done.returncode:
        sys.exit(f'{HOOKS.name} does not apply:\n{done.stdout}{done.stderr}')
    return tree


def with_visual_studio(env):
    """NativeAOT finds the MSVC linker by calling vswhere, which the Visual Studio installer keeps off the PATH."""
    programs = os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')
    folder = Path(programs) / 'Microsoft Visual Studio' / 'Installer'
    if (folder / 'vswhere.exe').is_file():
        env['PATH'] = f'{folder}{os.pathsep}{env["PATH"]}'
    elif not shutil.which('vswhere'):
        sys.exit(f'vswhere.exe is neither in {folder} nor on the PATH: install the MSVC build tools')


def build_program(build, llvm, sysroot):
    dotnet = shutil.which('dotnet') or sys.exit('dotnet is not on the PATH: install the .NET 10 SDK')
    env = dict(os.environ)
    if WINDOWS:
        with_visual_studio(env)
    check_vendor()
    build.mkdir(parents=True, exist_ok=True)
    tree = changed_sources(build)
    project, published = build / 'xlate', build / 'publish'
    for folder in (project, published):
        shutil.rmtree(folder, ignore_errors=True)
    project.mkdir()
    for name in PROGRAM_SOURCES:
        shutil.copy2(OURS / name, project / name)

    settings = {'PublishAot': 'true', 'InvariantGlobalization': 'true', 'RyuSrc': tree}
    if llvm:
        env['PATH'] = f'{llvm.resolve() / "bin"}{os.pathsep}{env["PATH"]}'
        settings |= {'CppCompilerAndLinker': 'clang', 'LinkerFlavor': 'lld'}
    if sysroot:
        settings['SysRoot'] = sysroot.resolve()
    command = [dotnet, 'publish', str(project / 'totk_xlate.csproj'), '-c', 'Release',
               '-r', 'win-x64' if WINDOWS else 'linux-x64', '-o', str(published)]
    command += [f'-p:{name}={value}' for name, value in settings.items()]
    if subprocess.run(command, env=env).returncode:
        sys.exit('dotnet publish failed')
    return Path(shutil.copy2(published / PROGRAM, build / PROGRAM))


def main():
    ap = argparse.ArgumentParser(description='Build the shader translator.')
    ap.add_argument('--out', type=Path, default=ROOT / 'build' / 'xlate', help='build here instead of build/xlate')
    ap.add_argument('--id-only', action='store_true', help='write only totk_xlate.id, for a program already built')
    ap.add_argument('--llvm', type=Path, help='Linux: link with the clang and lld of this LLVM folder')
    ap.add_argument('--sysroot', type=Path, help="Linux: link against this folder's C library, not this machine's")
    args = ap.parse_args()
    build = args.out.resolve()
    program = build / PROGRAM
    if not args.id_only:
        began = time.monotonic()
        build_program(build, args.llvm, args.sysroot)
        print(f'built {program}: {program.stat().st_size / 1e6:.1f} MB in {time.monotonic() - began:.0f} s')
    write_identity(program)


if __name__ == '__main__':
    main()
