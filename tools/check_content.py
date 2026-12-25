"""Keeps game content out of this public repository: game files, keys, and code generated from the game.

    python tools/check_content.py             every file git tracks or would add
    python tools/check_content.py --staged    the files of the next commit

CI runs it on every push and pull request; `git config core.hooksPath .githooks` runs it before each commit. Standard
library only: it has to work before any environment exists.
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

# The generator writes this into every file it makes. Put together here, so this file does not carry it itself.
GENERATED_MARKER = '_'.join(('TOTK_RECOMP', 'GENERATED', 'FROM', 'GAME', 'CODE'))

MAX_KIB = 1024
FORBIDDEN_TYPES = frozenset((
    '.xci .xcz .nsp .nsz .nca .ncz .tik .cert .keys '                             # cartridge and download packages
    '.nso .nro .nrr .npdm '                                                       # programs
    '.pack .sarc .szs .zs .byml .bgyml .msbt .bfres .bntx .bnsh .sharcb '         # data, models, textures, shaders
    '.bars .bwav .bfwav .bfstm .webm .bfttf .bfotf').split())                     # sound, movies, fonts
# The parts of a program have no file type.
FORBIDDEN_NAMES = frozenset(('main', 'main.npdm', 'rtld', 'sdk', 'subsdk0', 'subsdk1'))
# `some_key_name = 32 or more hex digits`, as key files write it. The start of the line may not run over line ends: a
# file of empty lines would take minutes.
KEY = re.compile(rb'^[^\S\n]*\w*(?:key|kek|seed)\w*\s*=\s*[0-9a-f]{32,}\s*$', re.MULTILINE | re.IGNORECASE)


def problems_for(path, allow_large=False):
    """What is wrong with this file, as a list of texts. allow_large is for release folders, whose compiler and
    libraries are over the limit: such a file is only searched for the generator's marker."""
    problems = []
    if path.suffix.lower() in FORBIDDEN_TYPES:
        problems.append(f'blocked file type {path.suffix}')
    if path.name.lower() in FORBIDDEN_NAMES:
        problems.append('name of a Switch executable module')
    if not path.is_file():
        return problems
    kib = path.stat().st_size / 1024
    large = kib > MAX_KIB
    if large and not allow_large:
        return problems + [f'{int(kib)} KiB, over the {MAX_KIB} KiB limit']
    data = path.read_bytes()
    if GENERATED_MARKER.encode() in data:
        problems.append('generated from game code')
    if not large and KEY.search(data):
        problems.append('contains a key in prod.keys format')
    return problems


def files_to_check(staged):
    command = (['diff', '--cached', '--name-only', '--diff-filter=ACMR'] if staged
               else ['ls-files', '--cached', '--others', '--exclude-standard'])
    listing = subprocess.run(['git', *command, '-z'], check=True, capture_output=True).stdout
    return [Path(name) for name in listing.decode('utf-8').split('\0') if name]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--staged', action='store_true', help='only the files staged for the next commit')
    a = ap.parse_args()
    found = [f'{path}: {problem}' for path in files_to_check(a.staged) for problem in problems_for(path)]
    if not found:
        return 0
    print(*found, sep='\n')
    print('\nGame files, keys and code generated from the game never go into this repository: CONTRIBUTING.md.')
    return 1


if __name__ == '__main__':
    sys.exit(main())
