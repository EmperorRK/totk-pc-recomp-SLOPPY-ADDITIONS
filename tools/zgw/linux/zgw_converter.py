#!/usr/bin/env python3
"""ZGW converter for Linux: installs a TKMM merge of ZGW into a TotK Recomp install as <game>/mods/ZGW.

The Linux counterpart of ZGW-Core.ps1 and ZGW-GUI.ps1, which need Windows PowerShell. It does the same job:

  - finds the TKMM merge result inside whatever folder the user picked (RomfsLiteEX, romfs, exefs, possibly inside
    atmosphere/contents/0100F2C0115B6000);
  - builds <game>/mods/ZGW from it (the RomfsLiteEX parts merged into one romfs, UltraCam and WiiXLaunch plugins left
    out, cheats copied), next to the old copy, and swaps it in only when the copy is complete;
  - clears build-cache/plugins.status and build-cache/rebuild.skip only when the mod's code (its exefs) changed, so a
    romfs-only update keeps the last plugin verdict and needs no rebuild;
  - checks an install without changing anything, and removes the mod again.

It never patches build files. Every Linux release (the AppImage) ships ZGW support built in, and the game rebuilds
from the AppImage. A Windows install with a build-kit is recognised too: when its build files are not the ones with
built-in support, the report says to use the Windows converter (ZGW-GUI.cmd) for that install.

Only the standard library is used, so the file also runs with any system python3 (3.8 or newer):

    python3 zgw_converter.py                          the window (tkinter)
    python3 zgw_converter.py --source DIR --game DIR  install from the command line
    python3 zgw_converter.py --check GAME             the check report; exit 0 when the install can run ZGW
    python3 zgw_converter.py --remove GAME            delete mods/ZGW
    python3 zgw_converter.py --source DIR --detect-only
"""
import argparse
import hashlib
import json
import os
import queue
import re
import shutil
import subprocess
import sys
import threading
import time
import uuid
from collections import deque
from datetime import datetime
from pathlib import Path

TITLE_ID = '0100F2C0115B6000'
MOD_NAME = 'ZGW'

# Which game update a TKMM export was made for: the exefs build id decides, the product number in ZGW's file names is
# the fallback (ZGW-Core.ps1 $ZgwBuildIds / $ZgwProductVersions).
BUILD_IDS = {'9B4E43650501A4D4': '1.2.1', '277178B7DBA1B6D4': '1.4.3', '5CB42B1CF25469FB': '1.4.2'}
PRODUCT_VERSIONS = {'110': '1.2.1', '121': '1.2.1', '140': '1.4.3', '143': '1.4.3'}
SHADER_PATTERN = re.compile(r'^material\.Product\.\d+\.product\.Nin_NX_NVN\.bfsha\.zs$', re.I)

# The build files of a Windows build-kit that has ZGW support built in (ZGW-Core.ps1 $ZgwBuiltIn and the patch's New
# hashes): either set means the install needs no patch.
BUILT_IN_SETS = [
    {'runtime/plugin_init.c': '9a42da4e73fc4ff73827dafb7bef57d6e356d83db652319ed626a309b620d4ee',
     'tools/exefs_plugins.py': '38c363e7c987a5b1df26296e2c1ce0571d27ffc6216a7994a49e4f91bca6b46a',
     'recomp/patches.py': '585512b9e4f75e881e27caa0a3ea5cd73ffaa109520380f7ad9da474f0241257',
     'recomp/gen.py': 'eb6902362b4313c5ca8401d73d9994298b44a233530ff55aee9fb199402b9fda'},
    {'runtime/plugin_init.c': '1573fb61d1b9ebf76f3b069cb6f2578359e8d3f59394af67748e11d63d9b131e',
     'tools/exefs_plugins.py': '38c363e7c987a5b1df26296e2c1ce0571d27ffc6216a7994a49e4f91bca6b46a',
     'recomp/patches.py': '3dde875fbbc8507244be4bbfc59b9d8c39aaafdc351064ea13fa7280df3a96f6',
     'recomp/gen.py': '016efb7b2459a318317ee9b3b9576139ceca14b003b2cf8fd95c1dee7f50eb46'},
]
# A Windows kit is rebuilt by newer releases with their own build files; the files are only judged on releases of the
# 0.5.1 / 1.3 line, where the Windows converter patches them. Newer kits (1.4 and later) always carry the support.
OLD_LINE = re.compile(r'^(0\.5\.1\+|1\.[0-3](\.|-))')

SKIP_DIRS = {'node_modules', '.git', '.cache', 'proc', 'sys', 'dev', 'Trash', '.Trash', '.local', '.steam',
             'snap', 'Windows', '$Recycle.Bin', 'System Volume Information'}


class ZgwError(Exception):
    pass


def log_to(log, text, kind='info', percent=-1):
    if log:
        try:
            log(text, kind, percent)
        except Exception:
            pass


def fmt_size(n):
    for unit, size in (('GB', 1 << 30), ('MB', 1 << 20), ('KB', 1 << 10)):
        if n >= size:
            return f'{n / size:,.{2 if unit == "GB" else (1 if unit == "MB" else 0)}f} {unit}'
    return f'{n:,} bytes'


def full_path(p):
    if not p or not str(p).strip():
        return None
    return Path(os.path.abspath(os.path.expanduser(str(p).strip().strip('"'))))


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def text_snippet(path, limit=8 << 20):
    """The file's bytes read as Latin-1 (up to limit), for marker strings in a plugin."""
    try:
        with open(path, 'rb') as f:
            return f.read(limit).decode('latin-1')
    except OSError:
        return ''


def plugin_kind(path):
    """ZGW's plugin also carries "UltraCam" strings, so ZGW is checked first."""
    text = text_snippet(path)
    if 'ZGW' in text:
        return 'ZGW'
    if 'UltraCam' in text:
        return 'UltraCam'
    if 'WiiXLaunch' in text or 'wxlm' in text:
        return 'WiiXLaunch'
    return 'Other'


def is_subsdk(name):
    return re.fullmatch(r'subsdk\d*', name) is not None


# ---- the TKMM merge result -------------------------------------------------------------------------------------------

def _is_root(d):
    return any((d / m).is_dir() for m in ('RomfsLiteEX', 'romfs', 'romfslite', 'exefs'))


def title_root(path):
    """The folder holding RomfsLiteEX / romfs / exefs: the folder itself or a parent (a part folder was picked), the
    usual TKMM and emulator layouts below it, else the best match of a bounded search three levels down."""
    p = full_path(path)
    if not p or not p.is_dir():
        return None
    cursor = p
    for _ in range(5):
        if _is_root(cursor):
            return cursor
        if cursor.parent == cursor:
            break
        cursor = cursor.parent
    for sub in (TITLE_ID, f'contents/{TITLE_ID}', f'atmosphere/contents/{TITLE_ID}', f'load/{TITLE_ID}'):
        c = p / sub
        if c.is_dir() and _is_root(c):
            return c
    best, best_score, visited = None, 0, 0
    todo = deque([(p, 0)])
    first = True
    while todo:
        node, depth = todo.popleft()
        if not first and _is_root(node):
            score = 1 + 2 * (node / 'exefs').is_dir() + 3 * (node / 'RomfsLiteEX').is_dir() + 2 * (node.name == TITLE_ID)
            if score > best_score:
                best, best_score = node, score
            continue
        first = False
        if depth >= 3:
            continue
        try:
            children = sorted(c for c in node.iterdir() if c.is_dir() and not c.is_symlink())
        except OSError:
            continue
        for c in children:
            visited += 1
            if visited > 15000:
                return best
            if c.name not in SKIP_DIRS:
                todo.append((c, depth + 1))
    return best


def _walk_files(root):
    """(relative posix path, full path, size) of every regular file below root, symlinks left out."""
    out = []
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = sorted(d for d in dirnames if not os.path.islink(os.path.join(dirpath, d)))
        for name in sorted(filenames):
            full = os.path.join(dirpath, name)
            if os.path.islink(full) or not os.path.isfile(full):
                continue
            out.append((os.path.relpath(full, root).replace(os.sep, '/'), full, os.path.getsize(full)))
    return out


def merge_target(exefs_names, romfs_rels):
    """Which game update a merge (or an installed mod) is for: (version or None, build id, product, evidence)."""
    build_id = ''
    for name in exefs_names:
        m = re.search(r'([0-9A-Fa-f]{16})[0-9A-Fa-f]*\.ips$', name)
        if m:
            build_id = m.group(1).upper()
            break
    product = ''
    for rel in romfs_rels:
        m = re.search(r'(?:^|/)Shader/material\.Product\.(\d+)\.', rel, re.I)
        if m:
            product = m.group(1)
            break
    if not product:
        for rel in romfs_rels:
            m = re.search(r'\.Product\.(\d+)\.', rel)
            if m:
                product = m.group(1)
                break
    if build_id in BUILD_IDS:
        return BUILD_IDS[build_id], build_id, product, f'the exefs build id {build_id}'
    if product in PRODUCT_VERSIONS:
        return PRODUCT_VERSIONS[product], build_id, product, f'the product number {product} in its file names'
    if build_id:
        return None, build_id, product, f'the exefs build id {build_id}, which is not one this tool knows'
    if product:
        return None, build_id, product, f'the product number {product}, which is not one this tool knows'
    return None, build_id, product, 'nothing in it names a game update'


def source_inventory(path, log=None, quick=False):
    """Everything the install copies from the merge result, and what it warns about."""
    root = title_root(path)
    if not root:
        raise ZgwError(f'No TKMM merge result in "{path}". Pick the folder TKMM merged into: it holds a RomfsLiteEX or '
                       f'romfs folder, and an exefs folder, sometimes inside atmosphere/contents/{TITLE_ID}.')
    log_to(log, f'Using the TKMM merge result in {root}', 'step')
    inv = {'root': root, 'parts': [], 'romfs': [], 'conflicts': [], 'exefs': [], 'skipped': [], 'cheats': [],
           'has_romfs': False, 'has_plugin': False, 'shader': None, 'warnings': []}
    seen = {}

    def add(folder, label):
        for rel, full, size in _walk_files(folder):
            key = rel.lower()
            if key in seen:
                inv['conflicts'].append((rel, seen[key], label))
                continue
            seen[key] = label
            inv['romfs'].append((rel, full, size))

    lite = root / 'RomfsLiteEX'
    if lite.is_dir():
        def order(d):
            m = re.search(r'(\d+)\s*$', d.name)
            return (int(m.group(1)) if m else sys.maxsize, d.name)
        parts = sorted((d for d in lite.iterdir() if d.is_dir()), key=order)
        inv['parts'] = [d.name for d in parts]
        inv['has_romfs'] = bool(parts)
        if not quick:
            for d in parts:
                add(d, f'RomfsLiteEX/{d.name}')
    for plain in ('romfs', 'romfslite'):
        if (root / plain).is_dir():
            inv['has_romfs'] = True
            if not quick:
                add(root / plain, plain)

    exefs = root / 'exefs'
    if exefs.is_dir():
        for f in sorted(exefs.iterdir()):
            if not f.is_file() or f.is_symlink():
                continue
            kind = plugin_kind(f) if is_subsdk(f.name) else 'Other'
            if kind == 'ZGW':
                inv['has_plugin'] = True
            if kind == 'UltraCam':
                inv['skipped'].append((f.name, 'UltraCam cannot run in TotK Recomp, and the port has its own '
                                                'resolution and upscaling options.'))
                continue
            if kind == 'WiiXLaunch':
                inv['skipped'].append((f.name, 'WiiXLaunch is a Switch-only loader that TotK Recomp cannot run.'))
                continue
            inv['exefs'].append((f.name, str(f), f.stat().st_size))

    cheats = root / 'cheats'
    inv['has_cheats'] = cheats.is_dir()
    if inv['has_cheats'] and not quick:
        inv['cheats'] = _walk_files(cheats)

    if not quick:
        inv['shader'] = any(SHADER_PATTERN.match(rel.rsplit('/', 1)[-1]) for rel, _, _ in inv['romfs'])
    version, build_id, product, evidence = merge_target([n for n, _, _ in inv['exefs']], [r for r, _, _ in inv['romfs']])
    inv['merge'] = {'version': version, 'build_id': build_id, 'product': product, 'evidence': evidence}
    inv['bytes'] = sum(s for *_, s in inv['romfs'] + inv['exefs'] + inv['cheats'])
    inv['files'] = len(inv['romfs']) + len(inv['exefs']) + len(inv['cheats'])

    w = inv['warnings']
    if not inv['has_romfs']:
        w.append('The merge result has no RomfsLiteEX or romfs folder. Only its exefs files would be installed.')
    if not inv['has_plugin']:
        w.append('No ZGW plugin (exefs/subsdk*) was found. Is ZGW ticked in the TKMM profile you merged? The mod '
                 'would be installed without its code.')
    if inv['shader'] is False:
        w.append("ZGW's Shader file (Shader/material.Product.<n>.product.Nin_NX_NVN.bfsha.zs) was not found in the "
                 'merge result. Outfits or armour may be invisible. Run the merge again from a complete export.')
    if not version:
        w.append(f'The merge does not say which game update it is for ({evidence}). Check the update you picked in TKMM.')
    if inv['conflicts']:
        w.append(f'{len(inv["conflicts"])} file(s) appeared in more than one part; the copy from the lower-numbered '
                 'part was kept.')
    return inv


# ---- the game folder -------------------------------------------------------------------------------------------------

def read_install_json(game):
    try:
        data = json.loads((game / 'totk-install.json').read_text(encoding='utf-8'))
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


def running_in(game):
    """Names of running processes whose program lies in the game folder (the game, its rebuild), or whose command
    line names it (the AppImage's --rebuild <folder>). Linux only; elsewhere nothing is found."""
    found = set()
    proc = Path('/proc')
    if not proc.is_dir():
        return []
    g = str(game)
    me = str(os.getpid())
    for p in proc.iterdir():
        if not p.name.isdigit() or p.name == me:
            continue
        try:
            exe = os.readlink(p / 'exe')
        except OSError:
            exe = ''
        # Only the game's own program counts: an unrelated program that happens to live below the picked folder
        # (this converter's AppImage mount under /tmp, say) does not lock the install.
        if exe and os.path.dirname(exe) == g and os.path.basename(exe) in ('totk', 'totk.exe'):
            found.add(os.path.basename(exe))
            continue
        try:
            args = (p / 'cmdline').read_bytes().split(b'\0')
        except OSError:
            continue
        if b'--rebuild' in args and any(a.decode('utf-8', 'replace').rstrip('/') == g for a in args):
            found.add('rebuild')
    return sorted(found)


def game_info(path, name=MOD_NAME):
    """The install's facts and what blocks an install: its program, release, game update, strays in its own exefs."""
    g = full_path(path)
    info = {'path': g, 'program': None, 'release': '', 'update': '', 'kit': False, 'blocking': [], 'warnings': [],
            'strays': [], 'running': []}
    if not g:
        info['blocking'].append('Choose your TotK Recomp folder first.')
        return info
    if not g.is_dir():
        info['blocking'].append(f'That folder does not exist: {g}')
        return info
    for exe in ('totk', 'totk.exe'):
        if (g / exe).is_file():
            info['program'] = exe
            break
    data = read_install_json(g)
    info['release'] = str(data.get('release') or '').strip()
    info['update'] = str(data.get('version') or '').strip()
    kit_version = g / 'build-kit' / 'VERSION'
    if kit_version.is_file():
        info['kit'] = True
        try:
            info['release'] = kit_version.read_text(encoding='utf-8').strip() or info['release']
        except OSError:
            pass
    if not info['program']:
        info['blocking'].append('No totk (or totk.exe) in that folder. Pick the TotK Recomp folder itself: the one '
                                'the setup built the game into.')
    elif not info['release'] and not data:
        info['blocking'].append('No totk-install.json in that folder. That does not look like a TotK Recomp install '
                                'made by its setup.')
    base = g / 'exefs'
    if base.is_dir():
        info['strays'] = sorted(f.name for f in base.iterdir() if f.is_file() and f.name != 'subsdk0'
                                and (is_subsdk(f.name) or f.name.lower().endswith('.ips')))
    if info['strays']:
        info['blocking'].append("The game's own exefs folder has mod files in it (" + ', '.join(info['strays']) +
                                "). Those break the game's memory layout. Move them out of exefs first.")
    info['running'] = running_in(g)
    if info['running']:
        info['blocking'].append('TotK Recomp is running (' + ', '.join(info['running']) + '). Close the game and its '
                                'rebuild window first.')
    info['mod'] = g / 'mods' / name
    return info


def build_support(info):
    """('built-in' | 'windows-converter' | 'unknown', text): whether the install's build accepts ZGW's plugin."""
    g = info['path']
    if not info['kit']:
        return 'built-in', 'ZGW support is built into the Linux release (the game rebuilds from the AppImage)'
    files = {}
    for rel in BUILT_IN_SETS[0]:
        f = g / 'build-kit' / rel
        try:
            files[rel] = sha256(f) if f.is_file() else ''
        except OSError:
            files[rel] = ''
    if any(all(files[rel] == h for rel, h in s.items()) for s in BUILT_IN_SETS):
        return 'built-in', 'ZGW support included with this release'
    if not OLD_LINE.match(info['release'] or ''):
        return 'built-in', f'{info["release"]} carries ZGW support in its own build files'
    return 'windows-converter', ('this Windows build-kit needs the ZGW build-file patch: run ZGW-GUI.cmd from '
                                 'ZGW-Converter.zip on Windows for this install')


def plugin_signature(exefs):
    if not exefs.is_dir():
        return ''
    parts = []
    for f in sorted(exefs.iterdir()):
        if f.is_file():
            try:
                parts.append(f'{f.name}|{f.stat().st_size}|{sha256(f)}')
            except OSError:
                parts.append(f'{f.name}|?')
    return ';'.join(parts)


def clear_build_cache(game, log=None):
    for name in ('plugins.status', 'rebuild.skip'):
        p = game / 'build-cache' / name
        if p.is_file():
            try:
                p.unlink()
                log_to(log, f'Cleared build-cache/{name}')
            except OSError as e:
                log_to(log, f'Could not remove build-cache/{name} (is the game running?): {e}', 'warn')


def free_space(path):
    try:
        return shutil.disk_usage(path).free
    except OSError:
        return None


def _inside(child, parent):
    try:
        child.relative_to(parent)
        return True
    except ValueError:
        return False


def install(source, game, name=MOD_NAME, log=None):
    """Build <game>/mods/<name> from the merge result. Returns (summary, warnings); raises ZgwError."""
    started = time.monotonic()
    warnings = []
    log_to(log, 'Checking the TotK Recomp folder...', 'step')
    info = game_info(game, name)
    if info['blocking']:
        raise ZgwError(' '.join(info['blocking']))
    g = info['path']
    log_to(log, f'TotK Recomp {info["release"] or "(release not recorded)"} found in {g}')
    support, support_text = build_support(info)
    if support != 'built-in':
        warnings.append(support_text)
        log_to(log, support_text, 'warn')

    log_to(log, 'Reading the TKMM merge result...', 'step')
    inv = source_inventory(source, log)
    for n, reason in inv['skipped']:
        log_to(log, f'Left out {n}: {reason}')
    for w in inv['warnings']:
        warnings.append(w)
        log_to(log, w, 'warn')
    mv = inv['merge']['version']
    if mv:
        if info['update'] and mv != info['update']:
            w = (f'This merge is made for game update {mv} ({inv["merge"]["evidence"]}), but this install is '
                 f"{info['update']}. ZGW's files and code patch are made per update, so the mod will not load "
                 f'correctly. Merge again in TKMM for {info["update"]}.')
            warnings.append(w)
            log_to(log, w, 'warn')
        else:
            log_to(log, f'Merge is for game update {mv} ({inv["merge"]["evidence"]}); the install is '
                        f'{info["update"] or "not recorded"}.')
    for rel, kept, dropped in inv['conflicts'][:5]:
        log_to(log, f'Overlapping file {rel}: kept {kept}, left out {dropped}', 'warn')

    root = inv['root'].resolve()
    mods = g / 'mods'
    final = mods / name
    if root == g.resolve():
        raise ZgwError('The source folder and the game folder are the same. Pick the folder TKMM merged into, not the '
                       'TotK Recomp folder.')
    if _inside(root, g.resolve()):
        raise ZgwError('The folder you picked is inside the game folder. Pick the separate folder TKMM merged into.')
    if not inv['romfs'] and not inv['exefs']:
        raise ZgwError('The TKMM merge result has no romfs files and no exefs files. Merge again in TKMM, then pick '
                       'the folder it wrote to.')

    mods.mkdir(parents=True, exist_ok=True)
    free = free_space(mods)
    need = int(inv['bytes'] * 1.05) + (300 << 20)
    if free is not None and free < need:
        raise ZgwError(f'Not enough free space on that drive: {fmt_size(need)} needed, {fmt_size(free)} free. Free '
                       'some space, then try again.')

    stamp = uuid.uuid4().hex[:8]
    stage = mods / f'.{name}.installing-{stamp}'
    old = mods / f'.{name}.old-{stamp}'
    total = max(inv['bytes'], 1)
    done_bytes, copied, last = 0, 0, 0.0
    swapped = False
    try:
        log_to(log, f'Copying {inv["files"]} files ({fmt_size(inv["bytes"])})...', 'step')
        jobs = ([(full, stage / 'romfs' / rel, size) for rel, full, size in inv['romfs']] +
                [(full, stage / 'exefs' / n, size) for n, full, size in inv['exefs']] +
                [(full, stage / 'cheats' / rel, size) for rel, full, size in inv['cheats']])
        made = set()
        for src, dst, size in jobs:
            if dst.parent not in made:
                dst.parent.mkdir(parents=True, exist_ok=True)
                made.add(dst.parent)
            shutil.copyfile(src, dst)
            copied += 1
            done_bytes += size
            now = time.monotonic()
            if now - last >= 0.4:
                log_to(log, f'Copying {copied} of {inv["files"]} files', 'progress', int(100 * done_bytes / total))
                last = now
        log_to(log, f'Copying {inv["files"]} of {inv["files"]} files', 'progress', 100)

        if inv['shader'] and not any(SHADER_PATTERN.match(p.name) for p in (stage / 'romfs' / 'Shader').glob('*')):
            raise ZgwError("The copy is incomplete: ZGW's Shader file is missing from the new romfs folder.")
        if inv['has_plugin'] and not any(is_subsdk(p.name) and plugin_kind(p) == 'ZGW'
                                         for p in (stage / 'exefs').glob('subsdk*')):
            raise ZgwError("The copy is incomplete: ZGW's plugin is missing from the new exefs folder.")

        log_to(log, 'Copy complete. Putting it in place...', 'step')
        # The last plugin verdict covers the code (the exefs) of the mod installed now; only new plugin or patch files
        # make it out of date, so a romfs-only update costs no rebuild.
        changed = plugin_signature(final / 'exefs') != plugin_signature(stage / 'exefs')
        if final.exists():
            os.replace(final, old)
        try:
            os.replace(stage, final)
            swapped = True
        except OSError as e:
            if old.exists():
                os.replace(old, final)
            raise ZgwError(f'Could not put the new mod folder in place: {e}')
    except BaseException:
        if not swapped:
            shutil.rmtree(stage, ignore_errors=True)
            if old.exists() and not final.exists():
                try:
                    os.replace(old, final)
                except OSError:
                    pass
        raise

    if old.exists():
        log_to(log, 'Removing the old copy of the mod...', 'step')
        shutil.rmtree(old, ignore_errors=True)
        if old.exists():
            w = f'The old copy of the mod could not be fully removed ({old}). You can delete that folder by hand.'
            warnings.append(w)
            log_to(log, w, 'warn')

    if changed:
        clear_build_cache(g, log)
    else:
        log_to(log, 'Nothing the build depends on changed, so build-cache/plugins.status was left alone: the last '
                    'verdict still stands and the game starts without a rebuild.')
    summary = f'ZGW is installed in {final} ({copied} files, {fmt_size(done_bytes)}).'
    if inv['conflicts']:
        summary += f' {len(inv["conflicts"])} overlapping file(s) were resolved.'
    summary += ' ' + support_text[0].upper() + support_text[1:] + '.'
    if not changed:
        summary += ' The code the build uses did not change, so the next start needs no rebuild.'
    log_to(log, f'Done in {int(time.monotonic() - started)} s.')
    return summary, warnings


def remove(game, name=MOD_NAME, log=None):
    g = full_path(game)
    if not g or not g.is_dir():
        raise ZgwError('Choose your TotK Recomp folder first.')
    if not ((g / 'totk').is_file() or (g / 'totk.exe').is_file() or (g / 'totk-install.json').is_file()):
        raise ZgwError('That does not look like a TotK Recomp folder (no totk or totk-install.json in it).')
    running = running_in(g)
    if running:
        raise ZgwError('TotK Recomp is running (' + ', '.join(running) + '). Close the game and its rebuild window first.')
    final = g / 'mods' / name
    if not final.is_dir():
        log_to(log, f'mods/{name} is not there; nothing to remove.')
        return 'There was no ZGW mod folder to remove.'
    if not ((final / 'romfs').is_dir() or (final / 'exefs').is_dir()):
        raise ZgwError(f'mods/{name} does not look like the mod folder (no romfs or exefs inside), so it was not deleted.')
    log_to(log, f'Removing mods/{name}...', 'step')
    shutil.rmtree(final)
    log_to(log, f'Removed mods/{name}')
    clear_build_cache(g, log)
    return 'ZGW was removed from the game; the next start rebuilds the game without its code.'


# ---- the check report ------------------------------------------------------------------------------------------------

def fnv1a(text):
    h = 2166136261
    for b in text.encode('utf-8'):
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return f'{h:08X}'


def plugin_verdict(game, name=MOD_NAME):
    """The build's verdict on the mod's ZGW plugins from build-cache/plugins.status (tools/exefs_plugins.py writes one
    tab-separated row per plugin: <path key> <content hash> plugin|unsupported <sets> <module, N hooks | reason>; the
    key is the FNV-1a of "<mod>/exefs/<file>", as runtime/mods_exefs.c)."""
    v = {'present': False, 'kind': '', 'modules': [], 'hooks': 0, 'reason': '', 'text': '', 'written': None,
         'outdated': False, 'stale': ''}
    exefs = game / 'mods' / name / 'exefs'
    keys, newest = set(), None
    if exefs.is_dir():
        for f in exefs.iterdir():
            if f.is_file() and is_subsdk(f.name) and plugin_kind(f) == 'ZGW':
                keys.add(fnv1a(f'{name}/exefs/{f.name}'))
                newest = max(newest or 0, f.stat().st_mtime)
    status = game / 'build-cache' / 'plugins.status'
    if status.is_file():
        v['written'] = status.stat().st_mtime
        try:
            lines = [l for l in status.read_text(encoding='utf-8', errors='replace').splitlines()
                     if l.split('\t', 1)[0] in keys]
        except OSError:
            lines = []
        v['present'] = bool(lines)
        v['text'] = ' | '.join(lines)
        saw_plugin = saw_unsupported = False
        for line in lines:
            fields = line.split('\t')
            if len(fields) < 3:
                continue
            kind, note = fields[2].strip(), (fields[4].strip() if len(fields) >= 5 else '')
            if kind == 'plugin':
                saw_plugin = True
                m = re.match(r'^([^,]+),\s*(\d+)\s+hooks?$', note)
                if m:
                    v['modules'].append(m.group(1).strip())
                    v['hooks'] += int(m.group(2))
            elif kind == 'unsupported':
                saw_unsupported = True
                v['reason'] = v['reason'] or note
        v['kind'] = 'unsupported' if saw_unsupported else 'plugin' if saw_plugin else ('unknown' if lines else '')
        if newest and newest > v['written'] + 2:
            v['outdated'] = True
    stale = game / 'build-cache' / 'plugins.stale'
    if stale.is_file():
        try:
            v['stale'] = ' '.join(l for l in stale.read_text(encoding='utf-8', errors='replace').splitlines()
                                  if l.split('\t', 1)[0] in keys)
        except OSError:
            pass
    return v


def mod_state(game, name=MOD_NAME):
    m = {'installed': False, 'path': game / 'mods' / name, 'files': 0, 'bytes': 0, 'update': None, 'evidence': '',
         'plugins': [], 'has_plugin': False}
    if not m['path'].is_dir():
        return m
    m['installed'] = True
    for _, _, size in _walk_files(m['path']):
        m['files'] += 1
        m['bytes'] += size
    shader = m['path'] / 'romfs' / 'Shader'
    romfs = [f'Shader/{f.name}' for f in shader.iterdir() if SHADER_PATTERN.match(f.name)] if shader.is_dir() else []
    exefs_dir = m['path'] / 'exefs'
    names = []
    if exefs_dir.is_dir():
        for f in sorted(exefs_dir.iterdir()):
            if not f.is_file():
                continue
            names.append(f.name)
            if is_subsdk(f.name):
                m['plugins'].append(f.name)
                m['has_plugin'] = m['has_plugin'] or plugin_kind(f) == 'ZGW'
    m['update'], _, _, m['evidence'] = merge_target(names, romfs)
    return m


def check(game, name=MOD_NAME):
    """(ok, lines): one line per check, then the next step. Read-only."""
    info = game_info(game, name)
    g = info['path']
    checks = []
    if not g or not g.is_dir():
        checks.append(('Folder', 'fail', info['blocking'][0] if info['blocking'] else 'Choose your TotK Recomp folder.'))
        nxt, kind = 'Point the tool at your TotK Recomp folder (the one the setup built the game into).', 'fail'
        return False, _format(g, checks, nxt)

    checks.append(('Folder', 'ok' if info['program'] else 'fail',
                   f'{g} has {info["program"]}' if info['program'] else 'no totk (or totk.exe) in that folder'))
    checks.append(('Release', 'ok' if info['release'] else 'note', info['release'] or 'not recorded'))
    checks.append(('Game update', 'ok' if info['update'] else 'note',
                   f'{info["update"]} (totk-install.json)' if info['update'] else
                   'this install does not record which game update it runs'))
    checks.append(('Game exefs', 'fail' if info['strays'] else 'ok',
                   f"the game's own exefs folder has mod files in it ({', '.join(info['strays'])}): they break the "
                   'memory layout' if info['strays'] else 'only the base modules'))
    checks.append(('Game', 'todo' if info['running'] else 'ok',
                   f'running ({", ".join(info["running"])}): close it before changing anything' if info['running']
                   else 'not running'))
    support, support_text = build_support(info)
    checks.append(('Build files', 'ok' if support == 'built-in' else 'fail', support_text))

    mod = mod_state(g, name)
    if not mod['installed']:
        checks.append(('Mod folder', 'todo', f'mods/{name} is not there'))
    else:
        text = f'mods/{name}, {mod["files"]} files ({fmt_size(mod["bytes"])})'
        if mod['update']:
            text += f', made for game {mod["update"]} ({mod["evidence"]})'
            bad = info['update'] and mod['update'] != info['update']
            checks.append(('Mod folder', 'fail' if bad else 'ok',
                           text + (f', but this install runs {info["update"]}' if bad else '')))
        else:
            checks.append(('Mod folder', 'note', f'{text}; {mod["evidence"]}'))
        checks.append(('Mod plugin', 'ok' if mod['has_plugin'] else 'fail',
                       f'yes: {", ".join(mod["plugins"])}' if mod['has_plugin'] else
                       f"no ZGW plugin in mods/{name}/exefs. TotK Recomp crashes on ZGW's romfs without its code: "
                       'merge again with ZGW ticked in TKMM.'))

    v = plugin_verdict(g, name)
    when = f' (recorded {datetime.fromtimestamp(v["written"]).strftime("%d/%m/%Y %H:%M")})' if v['written'] else ''
    detail = ', '.join(v['modules']) + (f', {v["hooks"]} hooks' if v['hooks'] else '')
    if not v['present']:
        checks.append(('Plugin', 'todo', 'no ZGW entry yet in build-cache/plugins.status'))
    elif v['kind'] == 'plugin':
        checks.append(('Plugin', 'todo' if v['outdated'] else 'ok', f'accepted as {detail}{when}' +
                       (", but the mod's plugin files changed after that" if v['outdated'] else '')))
    elif v['kind'] == 'unsupported':
        checks.append(('Plugin', 'fail', f'refused: {v["reason"]}'))
    else:
        checks.append(('Plugin', 'note', f'build-cache/plugins.status says: {v["text"]}'))
    if v['stale']:
        checks.append(('Plugin start', 'todo', 'the build recorded a plugin whose start differed and the next start '
                                               f're-checks it ({v["stale"]})'))
    skip = (g / 'build-cache' / 'rebuild.skip').is_file()
    checks.append(('Rebuild gate', 'todo' if skip else 'ok',
                   'build-cache/rebuild.skip is there: a previous cancellation or failure can block a retry for the '
                   'same code' if skip else 'no rebuild.skip'))

    start = False
    prog = info['program'] or 'totk'
    if not info['program']:
        kind, nxt = 'fail', 'No totk in that folder, so it is not a TotK Recomp install. Point the tool at the folder the setup built the game into.'
    elif info['running']:
        kind, nxt = 'todo', 'Close TotK Recomp (and its rebuild window), then check again.'
    elif info['strays']:
        kind, nxt = 'fail', "Move the mod files out of the game's own exefs folder first: they break the game's memory layout."
    elif support != 'built-in':
        kind, nxt = 'fail', support_text[0].upper() + support_text[1:] + '.'
    elif not mod['installed']:
        kind, nxt = 'todo', f'Install ZGW into {g}: pick the folder TKMM merged into and press Install ZGW.'
    elif info['update'] and mod['update'] and mod['update'] != info['update']:
        kind, nxt = 'fail', (f'mods/{name} is made for game {mod["update"]} but this install runs {info["update"]}. '
                             f'Merge ZGW again in TKMM for {info["update"]}, then install that merge.')
    elif not mod['has_plugin']:
        kind, nxt = 'fail', (f"mods/{name} has no ZGW plugin, and ZGW's romfs crashes TotK Recomp without its code. "
                             'Merge again with ZGW ticked in TKMM, then install that merge.')
    elif skip:
        kind, nxt = 'todo', f'Delete build-cache/rebuild.skip (the game is closed), then start {prog}: it rebuilds the game and records the plugin verdict.'
    elif not v['present']:
        kind, start = 'todo', True
        nxt = f'Start {prog}. By default, setup rebuilds changed code and relaunches the game on success. Allow a few minutes.'
    elif v['kind'] == 'unsupported':
        kind, nxt = 'fail', (f"TotK Recomp refused ZGW's plugin: {v['reason']} Do not switch on \"Use ZGW without its "
                             "code\": ZGW's romfs crashes the game without its code.")
    elif v['kind'] != 'plugin':
        kind, nxt = 'fail', 'Could not verify ZGW in build-cache/plugins.status. Check the rebuild log and retry. [ZGW-STATUS]'
    elif v['outdated'] or v['stale']:
        kind, start = 'todo', True
        nxt = f"Start {prog} once so the game re-checks the mod's plugin files; then check again."
    else:
        kind, nxt = 'ok', f'TotK Recomp accepted the ZGW plugin ({detail}).'
    if kind == 'ok' or start:
        nxt += (f' In F1 > Mods, enable {name} if needed and restart after changing it. Leave "Use {name} without its '
                'code" off. After the first run with the mod enabled, restart once for the UI fixes.')
    return kind == 'ok', _format(g, checks, nxt)


def _format(game, checks, nxt):
    marks = {'ok': 'OK  ', 'note': 'NOTE', 'todo': 'TODO', 'fail': 'FAIL'}
    lines = [f'ZGW check: {game or ""}']
    lines += [f'  {marks[state]} {name:<11} {text}' for name, state, text in checks]
    return lines + ['', f'Next: {nxt}']


# ---- finding folders, remembering them -------------------------------------------------------------------------------

def tkmm_merge_output():
    """The folder TKMM merged into last, from its Config.json (TKMM keeps it in the user's data folder)."""
    bases = [os.environ.get('XDG_DATA_HOME') or os.path.expanduser('~/.local/share'), os.path.expanduser('~/.config'),
             os.environ.get('LOCALAPPDATA') or '']
    for base in filter(None, bases):
        try:
            folders = sorted(p for p in Path(base).iterdir() if p.is_dir() and p.name.lower().startswith('tkmm'))
        except OSError:
            continue
        for folder in folders:
            try:
                cfg = json.loads((folder / 'Config.json').read_text(encoding='utf-8-sig'))
            except (OSError, ValueError):
                continue
            cands = [cfg.get('MergeOutput')] + list(cfg.get('ExportLocations') or [])
            for c in cands:
                if isinstance(c, dict):
                    c = c.get('Path') or c.get('SymlinkPath')
                if isinstance(c, str) and c:
                    root = title_root(c)
                    if root:
                        return root
    return None


def find_game_folders(max_dirs=20000):
    """TotK Recomp installs (totk beside totk-install.json) up to three levels below home, removable media and /mnt."""
    roots = [Path.home()]
    for media in ('/run/media', '/media', '/mnt'):
        if os.path.isdir(media):
            roots.append(Path(media))
    found, seen, visited = [], set(), 0
    for root in roots:
        stack = [(root, 0)]
        while stack:
            node, depth = stack.pop()
            try:
                children = [c for c in node.iterdir() if c.is_dir() and not c.is_symlink()]
            except OSError:
                continue
            for c in children:
                visited += 1
                if visited > max_dirs:
                    return found
                if c.name in SKIP_DIRS or c in seen:
                    continue
                seen.add(c)
                if (c / 'totk-install.json').is_file() and ((c / 'totk').is_file() or (c / 'totk.exe').is_file()):
                    found.append(c)
                elif depth < 3:
                    stack.append((c, depth + 1))
    return found


def settings_path():
    base = os.environ.get('XDG_CONFIG_HOME') or os.path.expanduser('~/.config')
    return Path(base) / 'ZGW-TotK-Recomp' / 'settings.json'


def load_settings():
    try:
        data = json.loads(settings_path().read_text(encoding='utf-8'))
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


def save_settings(**values):
    try:
        p = settings_path()
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(json.dumps(values, indent=1), encoding='utf-8')
    except OSError:
        pass


def start_game(game):
    g = full_path(game)
    prog = g / 'totk'
    if not prog.is_file():
        raise ZgwError(f'No totk in {g}.')
    subprocess.Popen([str(prog)], cwd=str(g), start_new_session=True,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


# ---- the window ------------------------------------------------------------------------------------------------------

def run_gui():
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk

    settings = load_settings()
    win = tk.Tk()
    win.title('ZGW for TotK Recomp')
    win.minsize(720, 520)
    events = queue.Queue()
    busy = {'on': False}

    src_var = tk.StringVar(value=settings.get('source') or '')
    game_var = tk.StringVar(value=settings.get('game') or '')
    launch_var = tk.BooleanVar(value=bool(settings.get('launch')))
    src_status = tk.StringVar()
    game_status = tk.StringVar()

    frame = ttk.Frame(win, padding=12)
    frame.pack(fill='both', expand=True)
    frame.columnconfigure(0, weight=1)

    def browse(var):
        start = var.get() or os.path.expanduser('~')
        chosen = filedialog.askdirectory(initialdir=start if os.path.isdir(start) else os.path.expanduser('~'))
        if chosen:
            var.set(chosen)

    ttk.Label(frame, text='1. Your TKMM merge result (the folder TKMM merged into)').grid(row=0, column=0, sticky='w')
    row = ttk.Frame(frame)
    row.grid(row=1, column=0, sticky='ew')
    row.columnconfigure(0, weight=1)
    ttk.Entry(row, textvariable=src_var).grid(row=0, column=0, sticky='ew')
    ttk.Button(row, text='Browse...', command=lambda: browse(src_var)).grid(row=0, column=1, padx=(6, 0))
    ttk.Label(frame, textvariable=src_status, foreground='#2e7d32').grid(row=2, column=0, sticky='w', pady=(2, 8))

    ttk.Label(frame, text='2. Your TotK Recomp folder (the one with totk in it)').grid(row=3, column=0, sticky='w')
    row2 = ttk.Frame(frame)
    row2.grid(row=4, column=0, sticky='ew')
    row2.columnconfigure(0, weight=1)
    ttk.Entry(row2, textvariable=game_var).grid(row=0, column=0, sticky='ew')
    find_btn = ttk.Button(row2, text='Find game folder')
    find_btn.grid(row=0, column=1, padx=(6, 0))
    ttk.Button(row2, text='Browse...', command=lambda: browse(game_var)).grid(row=0, column=2, padx=(6, 0))
    ttk.Label(frame, textvariable=game_status, foreground='#2e7d32').grid(row=5, column=0, sticky='w', pady=(2, 8))

    buttons = ttk.Frame(frame)
    buttons.grid(row=6, column=0, sticky='ew', pady=(4, 6))
    install_btn = ttk.Button(buttons, text='Install ZGW')
    check_btn = ttk.Button(buttons, text='Check this install')
    remove_btn = ttk.Button(buttons, text='Remove ZGW')
    for i, b in enumerate((install_btn, check_btn, remove_btn)):
        b.grid(row=0, column=i, padx=(0, 6))
    ttk.Checkbutton(buttons, text='Start the game after installation', variable=launch_var).grid(row=0, column=3, padx=(12, 0))

    progress = ttk.Progressbar(frame, mode='determinate', maximum=100)
    progress.grid(row=7, column=0, sticky='ew', pady=(0, 6))
    text = tk.Text(frame, height=16, wrap='word', state='disabled', font=('monospace', 9))
    text.grid(row=8, column=0, sticky='nsew')
    frame.rowconfigure(8, weight=1)
    for tag, colour in (('warn', '#b26a00'), ('error', '#c62828'), ('step', '#1565c0')):
        text.tag_configure(tag, foreground=colour)

    def write(line, kind='info'):
        text.configure(state='normal')
        text.insert('end', line + '\n', kind)
        text.see('end')
        text.configure(state='disabled')

    def log(line, kind='info', percent=-1):
        events.put(('log', line, kind, percent))

    def set_busy(on):
        busy['on'] = on
        for b in (install_btn, check_btn, remove_btn, find_btn):
            b.state(['disabled'] if on else ['!disabled'])

    def worker(job, done=None):
        def body():
            try:
                result = job()
                events.put(('done', result, done))
            except ZgwError as e:
                events.put(('error', str(e), None))
            except Exception as e:  # anything unexpected still ends the job and re-enables the window
                events.put(('error', f'{type(e).__name__}: {e}', None))
        set_busy(True)
        progress['value'] = 0
        threading.Thread(target=body, daemon=True).start()

    def pump():
        try:
            while True:
                ev = events.get_nowait()
                if ev[0] == 'log':
                    _, line, kind, percent = ev
                    if kind == 'progress':
                        progress['value'] = max(percent, 0)
                    else:
                        write(line, kind)
                elif ev[0] == 'error':
                    set_busy(False)
                    write(ev[1], 'error')
                    messagebox.showerror('ZGW for TotK Recomp', ev[1])
                elif ev[0] == 'done':
                    set_busy(False)
                    if ev[2]:
                        ev[2](ev[1])
                elif ev[0] == 'status':
                    ev[1].set(ev[2])
        except queue.Empty:
            pass
        win.after(80, pump)

    def remember():
        save_settings(source=src_var.get(), game=game_var.get(), launch=launch_var.get())

    def show_report(result):
        ok, lines = result
        for line in lines:
            write(line, 'info' if ok or not line.startswith('Next') else 'warn')

    def on_install():
        remember()
        if not messagebox.askokcancel('Install ZGW', f'Build mods/{MOD_NAME} in\n{game_var.get()}\nfrom\n'
                                      f'{src_var.get()}?\n\nAn existing mods/{MOD_NAME} is replaced.'):
            return
        src, game, launch = src_var.get(), game_var.get(), launch_var.get()

        def job():
            summary, _ = install(src, game, log=log)
            return summary, check(game), launch, game

        def done(result):
            summary, report, launch, game = result
            write(summary, 'step')
            show_report(report)
            progress['value'] = 100
            if launch:
                try:
                    start_game(game)
                    write('Started the game.', 'step')
                except ZgwError as e:
                    write(str(e), 'error')
        worker(job, done)

    def on_check():
        remember()
        game = game_var.get()
        worker(lambda: check(game), show_report)

    def on_remove():
        remember()
        if not messagebox.askokcancel('Remove ZGW', f'Delete mods/{MOD_NAME} from\n{game_var.get()}?\n\n'
                                      'Your saves and other mods are not touched.'):
            return
        game = game_var.get()
        worker(lambda: remove(game, log=log), lambda msg: write(msg, 'step'))

    def on_find():
        write('Looking for TotK Recomp installs...', 'step')

        def done(found):
            if not found:
                write('No install found. Use Browse... to pick the folder the setup built the game into.', 'warn')
                return
            for f in found:
                write(f'  found {f}')
            game_var.set(str(found[0]))
        worker(find_game_folders, done)

    install_btn.configure(command=on_install)
    check_btn.configure(command=on_check)
    remove_btn.configure(command=on_remove)
    find_btn.configure(command=on_find)

    # Status lines under the two fields, refreshed when the text changes (off the UI thread: the merge search walks).
    def watch(var, status, judge):
        pending = {'id': None}

        def run():
            value = var.get()
            threading.Thread(target=lambda: events.put(('status', status, judge(value))), daemon=True).start()

        def changed(*_):
            if pending['id']:
                win.after_cancel(pending['id'])
            pending['id'] = win.after(400, run)
        var.trace_add('write', changed)
        changed()

    def judge_source(value):
        if not value:
            return ''
        try:
            inv = source_inventory(value, quick=True)
        except ZgwError:
            return 'No TKMM merge result found there.'
        what = f'{len(inv["parts"])} RomfsLiteEX part(s)' if inv['parts'] else 'a romfs folder' if inv['has_romfs'] else 'no romfs'
        plugin = 'ZGW plugin found' if inv['has_plugin'] else 'no ZGW plugin'
        return f'Found a TKMM merge in {inv["root"]}: {what}, {plugin}.'

    def judge_game(value):
        if not value:
            return ''
        info = game_info(value)
        if info['blocking']:
            return info['blocking'][0]
        return f'TotK Recomp {info["release"] or ""} (game {info["update"] or "?"}).'

    watch(src_var, src_status, judge_source)
    watch(game_var, game_status, judge_game)
    if not src_var.get():
        guess = tkmm_merge_output()
        if guess:
            src_var.set(str(guess))
    write('Merge your mods in TKMM, pick the two folders and press Install ZGW. Check this install changes nothing.')
    pump()
    win.mainloop()


# ---- command line ----------------------------------------------------------------------------------------------------

def main(argv=None):
    ap = argparse.ArgumentParser(description='Install a TKMM merge of ZGW into TotK Recomp on Linux.')
    ap.add_argument('--source', help='the folder TKMM merged into')
    ap.add_argument('--game', help='the TotK Recomp folder')
    ap.add_argument('--check', metavar='GAME', help='check an install without changing anything')
    ap.add_argument('--remove', metavar='GAME', help='delete mods/ZGW from an install')
    ap.add_argument('--detect-only', action='store_true', help='with --source: which game update the merge is for')
    ap.add_argument('--name', default=MOD_NAME, help=argparse.SUPPRESS)
    args = ap.parse_args(argv)

    def log(text, kind='info', percent=-1):
        if kind == 'progress':
            print(f'\r{text} ({percent}%)', end='', flush=True)
            if percent >= 100:
                print()
            return
        print(('WARNING: ' if kind == 'warn' else '') + text, flush=True)

    try:
        if args.check:
            ok, lines = check(args.check, args.name)
            print('\n'.join(lines))
            return 0 if ok else 1
        if args.remove:
            print(remove(args.remove, args.name, log))
            return 0
        if args.source and args.detect_only:
            inv = source_inventory(args.source, quick=False)
            m = inv['merge']
            print(f'{inv["root"]}: game update {m["version"] or "unknown"} ({m["evidence"]}); '
                  f"build id '{m['build_id']}', product number '{m['product']}'")
            return 0 if m['version'] else 1
        if args.source or args.game:
            if not (args.source and args.game):
                ap.error('install needs both --source and --game')
            summary, _ = install(args.source, args.game, args.name, log)
            print(summary)
            ok, lines = check(args.game, args.name)
            print('\n'.join(lines))
            return 0
    except ZgwError as e:
        print(f'ERROR: {e}', file=sys.stderr)
        return 1

    if not (os.environ.get('DISPLAY') or os.environ.get('WAYLAND_DISPLAY')) and sys.platform.startswith('linux'):
        ap.print_help()
        return 2
    try:
        run_gui()
    except ImportError as e:
        print(f'The window needs tkinter ({e}). Use the command line instead:', file=sys.stderr)
        ap.print_help()
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
