"""Write the index the runtime finds the game's files with, romfs-index.bin, and romfs_config.h, which ties a build of
totk.exe to the game image it was made for.

    python tools/romfs_index.py --romfs build/extracted/v121/romfs --out build/v121

tools/extract.py leaves the game's files in one image, romfs.bin, and says in index.json where in it each file lies.
runtime/romfs.c maps romfs-index.bin and looks names up by halving the table, so the rows stand in strcmp's order:

    header   "TOTKRFS1", the number of files, where the names start (8 bytes each)
    rows     offset and size in the image (8 bytes each), where among the names its own starts, and that name's length
             with its closing zero (4 bytes each)
    names    each path as UTF-8, closed by a zero

Neither file is touched when it would stay the same, or every build would compile romfs.c again.
"""
import argparse
import hashlib
import json
import struct
import sys
import time
from pathlib import Path

from check_content import GENERATED_MARKER

HEADER = struct.Struct('<8sQQ')
ROW = struct.Struct('<QQII')


def fail(problem):
    sys.exit(f'romfs_index: {problem}')


def pack(files, image_size):
    """romfs-index.bin for index.json's list of files. Messages name an entry by number: paths are game content."""
    names, rows = bytearray(), bytearray()
    last = b''
    for number, (name, offset, size) in enumerate(sorted((f['path'].encode(), f['offset'], f['size']) for f in files)):
        if not name or name[:1] == b'/' or b'\\' in name or b'\0' in name:
            fail(f'index.json: entry {number} has no usable path')
        if name == last:
            fail(f'index.json: entry {number} repeats the path before it')
        if min(offset, size) < 0 or offset + size > image_size:
            fail(f'index.json: entry {number} lies outside the image')
        rows += ROW.pack(offset, size, len(names), len(name) + 1)
        names += name + b'\0'
        last = name
    return HEADER.pack(b'TOTKRFS1', len(files), HEADER.size + len(rows)) + rows + names


def update(path, data):
    if not path.is_file() or path.read_bytes() != data:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)


def config(headline, **values):
    lines = [f'// {headline}; do not edit. {GENERATED_MARKER}', '#pragma once']
    lines += [f'#define ROMFS_{name} ' + (f'"{value}"' if isinstance(value, str) else f'{value}ull')
              for name, value in values.items()]
    return ('\n'.join(lines) + '\n').encode()


def write(romfs, out):
    """Write both files into out for the extracted game in romfs -> (files, bytes of the index, seconds)."""
    began = time.monotonic()
    about = json.loads((romfs / 'index.json').read_text(encoding='utf-8'))
    if about.get('status') != 'pass':
        fail(f'{romfs / "index.json"} is not from a finished extraction')
    image, size = romfs / 'romfs.bin', about['romfs_size']
    if not image.is_file():
        fail(f'no {image}')
    if image.stat().st_size != size:
        fail(f'{image} is not the size index.json gives')
    index = pack(about['files'], size)
    update(out / 'romfs-index.bin', index)
    update(out / 'romfs_config.h',
           config('RomFS image and index identity, written by tools/romfs_index.py', IMAGE_SIZE=size,
                  IMAGE_SHA256=about['romfs_sha256'].lower(), INDEX_SHA256=hashlib.sha256(index).hexdigest(),
                  FILE_COUNT=len(about['files'])))
    return len(about['files']), len(index), time.monotonic() - began


def write_placeholder(out):
    """romfs_config.h for a machine without the game: totk.exe builds, and says at start that it has no game files."""
    (out / 'romfs-index.bin').unlink(missing_ok=True)
    text = config('No RomFS found by tools/romfs_index.py', IMAGE_SIZE=0, IMAGE_SHA256='', INDEX_SHA256='', FILE_COUNT=0)
    update(out / 'romfs_config.h', text.replace(b'#pragma once\n', b'#pragma once\n#define ROMFS_MISSING 1\n'))


def main():
    ap = argparse.ArgumentParser(description="Write the runtime's index of the game's files.")
    ap.add_argument('--romfs', type=Path, required=True, help='the folder with romfs.bin and index.json')
    ap.add_argument('--out', type=Path, required=True, help='the build folder')
    args = ap.parse_args()
    files, size, seconds = write(args.romfs.resolve(), args.out.resolve())
    print(f'romfs index: {files} files, {size:,} bytes, {seconds:.1f} s')


if __name__ == '__main__':
    main()
