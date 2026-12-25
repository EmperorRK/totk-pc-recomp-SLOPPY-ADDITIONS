#!/usr/bin/env python3
"""The licence texts kept in licenses/, for the scripts that assemble a download.

licenses/*.txt go with every Setup. licenses/appimage/*.txt cover the program an AppImage starts with and the libraries in
its Python: the Linux Setup carries both groups, the Linux ZGW converter only the second. Texts that come with a pinned
download are copied from there by make_release.py and make_release_linux.py."""
import re
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TEXTS = ROOT / 'licenses'
NOTICES = 'THIRD_PARTY_NOTICES.md'


def copy_texts(dst, package):
    """Copy the texts of a package ('windows', 'linux' or 'converter') into its licenses folder, and the project's own
    licence with them."""
    dst = Path(dst)
    dst.mkdir(parents=True, exist_ok=True)
    if package != 'converter':
        for p in sorted(TEXTS.glob('*.txt')):
            shutil.copy2(p, dst / p.name)
    if package != 'windows':
        (dst / 'appimage').mkdir(exist_ok=True)
        for p in sorted((TEXTS / 'appimage').glob('*.txt')):
            shutil.copy2(p, dst / 'appimage' / p.name)
    shutil.copy2(ROOT / 'LICENSE', dst / 'TotK-Recomp-LICENSE.txt')


def named_texts(notices, package):
    """The licenses/ files the notices name for one package ('windows', 'linux' or 'converter'): those in the tables of
    the code every download holds, and those in the package's own section."""
    section, names = '', set()
    own = {'windows': 'in the installer release', 'linux': 'in the Linux release', 'converter': 'in the Linux ZGW converter'}
    for line in notices.splitlines():
        if line.startswith('## '):
            section = line
        shared = not section.startswith('## Distributed') and package != 'converter'
        if not shared and own[package] not in section:
            continue
        # the installer release's table also holds the rows of the Linux setup's Tcl/Tk and Xft
        if package == 'windows' and 'Linux installer' in line:
            continue
        names.update(re.findall(r'`licenses/([\w.+/-]+\.(?:txt|terms))`', line))
    return names


def missing_texts(out, package):
    """The texts the notices name for this package that its folder does not hold."""
    notices = (ROOT / NOTICES).read_text(encoding='utf-8')
    return sorted(n for n in named_texts(notices, package) if not (Path(out) / 'licenses' / n).is_file())


def require_texts(out, package):
    missing = missing_texts(out, package)
    if missing:
        raise SystemExit(f'{out}: licenses/ lacks {", ".join(missing)}, which {NOTICES} names')
