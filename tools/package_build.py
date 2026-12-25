"""Copy a finished build into one folder that runs on another of your machines, without Python, MSYS2 or .NET.

    python tools/package_build.py [--version v121] [--build DIR] [--exe FILE] [--xlate FILE] [--extracted DIR]
                                  [--out DIR] [--with-romfs] [--no-shader-cache]

The default is build/<version> into build/<version>-portable. The game's big data file, romfs.bin (16 GB), only comes
along with --with-romfs; else put it in the folder's romfs/ yourself, or point TOTK_ROMFS at the folder it is in. Run
`totk.exe --prepare-shaders` once on the other machine.

The folder holds the game's code and data. It is for your own machines: never publish or share it.
"""
import argparse
import os
import shutil
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WINDOWS = os.name == 'nt'
SUFFIX = '.exe' if WINDOWS else ''
LIBRARIES = ('SDL3.dll', 'libopus-0.dll', 'libiconv-2.dll') if WINDOWS else ()   # Linux: installed on the machine
REQUIRED = ('romfs-index.bin', *LIBRARIES)
# Work of earlier runs that saves the other machine time: prepared shaders and pipelines. And the function names for
# crash reports.
WELCOME = ('totk.sym', 'pipeline-cache.bin', 'pipeline-keys.bin', 'shader-answers.bin', 'shader-programs.bin',
           'shader-prepared.bin', 'seed-answers.bin', 'seed-programs.bin')


def files_below(source, target):
    """(file, its copy) for everything below source, without the leftovers of interrupted writes."""
    return [(path, target / path.relative_to(source)) for path in source.rglob('*')
            if path.is_file() and path.suffix != '.tmp']


def copy(pair):
    source, target = pair
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(source, target)
    return target.stat().st_size


def main():
    ap = argparse.ArgumentParser(description='Copy a finished build into a folder that runs anywhere.')
    ap.add_argument('--version', default='v121', help='the game version, which the defaults below follow (v121)')
    ap.add_argument('--build', type=Path, help='the build folder (build/<version>)')
    ap.add_argument('--exe', type=Path, help="another totk.exe than the build folder's")
    ap.add_argument('--xlate', type=Path, default=ROOT / 'build' / 'xlate' / f'totk_xlate{SUFFIX}',
                    help='the shader translator (build/xlate)')
    ap.add_argument('--extracted', type=Path, help='the extracted game (build/extracted/<version>)')
    ap.add_argument('--out', type=Path, help='the folder to write (build/<version>-portable)')
    ap.add_argument('--with-romfs', action='store_true', help='copy romfs.bin too (16 GB)')
    ap.add_argument('--no-shader-cache', action='store_true',
                    help='leave out the translated shaders (2 GB), which the other machine then makes again')
    args = ap.parse_args()
    build = (args.build or ROOT / 'build' / args.version).resolve()
    game = (args.extracted or ROOT / 'build' / 'extracted' / args.version).resolve()
    out = (args.out or ROOT / 'build' / f'{args.version}-portable').resolve()
    fonts = game.parent / 'firmware' / 'shared-fonts'   # one set for all game versions
    romfs = game / 'romfs' / 'romfs.bin'

    files = [((args.exe or build / f'totk{SUFFIX}').resolve(), out / f'totk{SUFFIX}'),
             (args.xlate.resolve(), out / f'totk_xlate{SUFFIX}')]
    files += [(build / name, out / name) for name in REQUIRED]
    folders = [(game / 'exefs', out / 'exefs'), (fonts, out / 'shared-fonts'),
               (build / 'romfs-patches', out / 'romfs-patches')]
    missing = [str(source) for source, _ in files if not source.is_file()]
    missing += [str(source) for source, _ in folders if not source.is_dir()]
    if args.with_romfs and not romfs.is_file():
        missing.append(str(romfs))
    if missing:
        sys.exit(f'package_build: not found: {", ".join(missing)}')
    if out == build:
        sys.exit('package_build: --out is the build folder itself')
    if not any(out.is_relative_to(ROOT / name) for name in ('build', 'generated')) and out.is_relative_to(ROOT):
        sys.exit(f"package_build: {out} is a tracked part of the repository, and the folder holds the game's code")

    for name in WELCOME:
        if (build / name).is_file():
            files.append((build / name, out / name))
        else:
            print(f'package_build: no {name} in {build}, left out')
    identity = args.xlate.resolve().with_suffix('.id')
    if identity.is_file():
        files.append((identity, out / identity.name))
    # The other button prompts and screen shapes the build has (tools/make_romfs_patches.py)
    folders += [(each, out / each.name) for each in sorted(build.glob('romfs-patches-*')) if each.is_dir()]
    if not args.no_shader_cache and (build / 'shader-cache').is_dir():
        folders.append((build / 'shader-cache', out / 'shader-cache'))
    for source, target in folders:
        files += files_below(source, target)
    if args.with_romfs:
        files.append((romfs, out / 'romfs' / 'romfs.bin'))

    (out / 'profile').mkdir(parents=True, exist_ok=True)   # the saves; with it there the game keeps them in the folder
    with ThreadPoolExecutor(16) as pool:
        size = sum(pool.map(copy, files))
    print(f'package_build: {out}: {len(files)} files, {size / 2**30:.2f} GiB')
    if not args.with_romfs:
        print(f'package_build: without romfs.bin: put it in {out / "romfs"} or set TOTK_ROMFS')


if __name__ == '__main__':
    main()
