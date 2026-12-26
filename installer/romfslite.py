"""TKMM's split export (RomfsLiteEX) in the mods folder, made into the plain romfs folder the game reads.

TKMM writes the merge of a big mod such as ZGW as RomfsLiteEX/TKMM001, TKMM002, ... instead of romfs: the game's files
in buckets of 3000, read on a Switch by the UltraCam or ZGW plugin. The port serves files natively and reads one
RomFS folder per mod, so the setup joins the buckets where they are (installer/core/modparts.py Merge, before anything
reads the mods). Files are renamed, not copied: it takes seconds and no disk space. runtime/mods.c keeps such a mod off
until then (MOD_PARTS_LATER) and asks for the setup.

Rules, the same as the ZGW converter's (tools/zgw):
- the lower numbered part wins a path two parts hold, and the parts win over a plain romfs folder beside them;
- a romfs folder this module made earlier (it left ROMFS_MARK) is replaced: the player put a newer export on top of it;
- the Switch-only plugins UltraCam and WiiXLaunch move from exefs to switch-only/, since a plugin the port cannot run
  keeps the whole mod off.

A join that was stopped goes on at the next run: the files collect in JOINING, which becomes romfs in one rename after
the parts are gone, so JOINING or RomfsLiteEX in a mod always means unfinished work.
"""
import os
import re
import shutil
import sys
from pathlib import Path

TITLE = '0100F2C0115B6000'
PREFIXES = ('', f'atmosphere/contents/{TITLE}', f'contents/{TITLE}', TITLE)   # as runtime/mods.c mods_find_part
PARTS_NAMES = ('RomfsLiteEX', 'RomfsliteEX')
PLAIN_NAMES = ('romfs', 'RomFS', 'romfslite')
JOINING = 'romfs.joining'
ROMFS_MARK = 'romfs-joined.txt'
SWITCH_ONLY = 'switch-only'


class PartsError(Exception):
    pass


def is_link(p):
    """A symbolic link, or on Windows a junction (any reparse point)."""
    try:
        st = os.lstat(p)
    except OSError:
        return False
    return os.path.islink(p) or bool(getattr(st, 'st_file_attributes', 0) & 0x400)


def parts_root(mod):
    """The folder of mod that holds RomfsLiteEX (or an unfinished join), or None."""
    for prefix in PREFIXES:
        root = Path(mod) / prefix
        if any((root / n).is_dir() for n in PARTS_NAMES + (JOINING,)):
            return root
    return None


def split_mods(dest, disabled=()):
    """The switched-on mod folders of <dest>/mods that still have to be joined, by name."""
    try:
        entries = sorted((Path(dest) / 'mods').iterdir(), key=lambda p: p.name)
    except OSError:
        return []
    return [p for p in entries if p.name not in disabled and '|' not in p.name and p.is_dir() and not is_link(p)
            and parts_root(p)]


def _lz4_block(src, size):
    """One LZ4 block (an NSO segment) unpacked, or None when it is damaged."""
    out, i, n = bytearray(), 0, len(src)
    try:
        while i < n:
            token = src[i]
            i += 1
            count = token >> 4
            if count == 15:
                while True:
                    b = src[i]
                    i += 1
                    count += b
                    if b != 255:
                        break
            if i + count > n:
                return None
            out += src[i:i + count]
            i += count
            if i >= n:
                break
            back = src[i] | src[i + 1] << 8
            i += 2
            count = (token & 15) + 4
            if count == 19:
                while True:
                    b = src[i]
                    i += 1
                    count += b
                    if b != 255:
                        break
            at = len(out) - back
            if back == 0 or at < 0 or len(out) + count > size:
                return None
            if back >= count:
                out += out[at:at + count]
            else:
                out += (bytes(out[at:]) * (count // back + 1))[:count]
    except IndexError:
        return None
    return bytes(out)


def plugin_kind(path):
    """'UltraCam' or 'WiiXLaunch' for a Switch-only plugin, else ''. As tools/tkmerge/PluginClassifier.cs: over the
    unpacked segments, and ZGW first, because its plugin holds the string UltraCam itself."""
    data = Path(path).read_bytes()
    text = data
    if data[:4] == b'NSO0' and len(data) >= 0x100:
        def u32(at):
            return int.from_bytes(data[at:at + 4], 'little')
        text = b''
        for k in range(3):
            offset, size, packed = u32(0x10 + 16 * k), u32(0x18 + 16 * k), u32(0x60 + 4 * k)
            segment = data[offset:offset + packed]
            text += (_lz4_block(segment, size) or b'') if u32(0x0C) >> k & 1 else segment
    if b'ZGW_Exefs' in text or b'ZGW Exefs' in text or (b'ZGW' in text and b'ZELDAISCUTE' in text):
        return ''
    if b'UltraCam' in text:
        return 'UltraCam'
    if any(s in text for s in (b'WiiXLaunch', b'wiixlaunch', b'wxlm')):
        return 'WiiXLaunch'
    return ''


def _files(root):
    """Every file below root as a relative path. A link stops the join: moving its files would empty a folder elsewhere."""
    out = []
    for folder, dirs, files in os.walk(root):
        for n in dirs + files:
            if is_link(os.path.join(folder, n)):
                raise PartsError(f'{os.path.join(folder, n)} is a link')
        out += [os.path.relpath(os.path.join(folder, n), root) for n in files]
    return out


def _part_order(p):
    m = re.search(r'(\d+)\s*$', p.name)
    return (int(m.group(1)) if m else sys.maxsize, p.name)


def join(mod, progress=lambda done, total: None, retry=lambda action, what: action()):
    """Join the parts of mod folder `mod`. Returns {'files', 'duplicates', 'skipped': [(file, kind)]}, or None when it
    has none. progress(done, total) counts files; retry(action, what) runs one rename or delete."""
    root = parts_root(mod)
    if not root:
        return None
    parts_dirs, seen = [], set()
    for n in PARTS_NAMES:   # both spellings are one folder where the file system ignores case
        p = root / n
        if p.is_dir() and os.stat(p).st_ino not in seen:
            seen.add(os.stat(p).st_ino)
            parts_dirs.append(p)
    sources = [p for d in parts_dirs for p in sorted((c for c in d.iterdir() if c.is_dir()), key=_part_order)]
    mark, joining = root / ROMFS_MARK, root / JOINING
    plain, old = [], []
    for n in PLAIN_NAMES:
        p = root / n
        if p.is_dir() and os.stat(p).st_ino not in seen:
            seen.add(os.stat(p).st_ino)
            (old if mark.is_file() and n == 'romfs' else plain).append(p)
    for p in parts_dirs + sources + plain + old + ([joining] if joining.is_dir() else []):
        if is_link(p):
            raise PartsError(f'{p} is a link')
    work = [(src, _files(src)) for src in sources + plain]   # also finds links before the first rename
    for p in parts_dirs + old:
        _files(p)
    total = sum(len(names) for _, names in work)

    skipped = []
    exefs = root / 'exefs'
    if exefs.is_dir() and not is_link(exefs):
        for f in sorted(exefs.iterdir()):
            if f.is_file() and re.fullmatch(r'subsdk\d*', f.name.lower()) and (kind := plugin_kind(f)):
                (root / SWITCH_ONLY).mkdir(exist_ok=True)
                retry(lambda: os.replace(f, root / SWITCH_ONLY / f.name), f'move {f}')
                skipped.append((f.name, kind))

    joining.mkdir(exist_ok=True)
    done = duplicates = 0
    made = set()
    for src, names in work:
        for rel in names:
            target = joining / rel
            if target.parent not in made:
                target.parent.mkdir(parents=True, exist_ok=True)
                made.add(target.parent)
            if target.exists():
                duplicates += 1   # the copy that wins is there already; this one goes with its folder
            else:
                retry(lambda: os.rename(src / rel, target), f'move {src / rel}')
            done += 1
            if done % 200 == 0 or done == total:
                progress(done, total)
    for p in old + plain + parts_dirs:
        retry(lambda: shutil.rmtree(p) if p.exists() else None, f'remove {p}')
    mark.write_text('romfs was joined from the RomfsLiteEX folder TKMM exported. A newer RomfsLiteEX put beside it '
                    'replaces it at the next start.\n', encoding='utf-8', newline='\n')
    retry(lambda: os.rename(joining, root / 'romfs'), f'rename {joining}')
    return {'files': total - duplicates, 'duplicates': duplicates, 'skipped': skipped}
