"""Native .tkcl mod merger orchestration: discovery, pre-merge inspection/time preview, and atomic merge execution.

Wraps tools/tkmerge (totk_tkmerge[.exe], MIT TKMM-Team/TkSharp) behind a clean Python API used by
installer/steps.py (MergeMods step) and installer/gui.py (pre-merge preview screen + live EWMA ETA).

Each archive is prepared once: merged alone onto the game into its own folder, which stays until the archive changes
or leaves the mods folder. Switching archives on or off or reordering them then merges again only the files two
enabled archives both write with different contents (the shared files); the game serves every other file from the
folder of the archive that wrote it. All output stays inside <dest>/build-cache/, so user files in <dest>/mods/ are
never changed:
    build-cache/mods-prepared/<id>/  one archive alone (id: prepare_id)
        prepare.stamp               written last; the folder counts only with it
        index.tsv                   every RomFS file written: path, size, XXH3-64 (totk_tkmerge merge --index)
        romfs/                      the archive merged alone onto the game
        extracted/<mod_name>/       its filtered exefs/ (UltraCam/WiiXLaunch stripped) and cheats/
    build-cache/mods-merged/        the enabled archives together
        merge.stamp                 key=value commit marker read by both installer and runtime/mods.c
        romfs/                      the shared files only, merged from every enabled archive that writes them
        extracted/<mod_name>/       the code parts of every archive present, enabled or not (copied from its prepared
                                    folder), so switching an archive on or off needs no new lift
"""
from __future__ import annotations

import hashlib
import json
import os
import re
import shutil
import subprocess
import time
from dataclasses import dataclass, field
from pathlib import Path

from . import ini, state as statefile

MERGED_DIR = 'mods-merged'
STAGING_DIR = 'mods-merged.staging'
OLD_DIR = 'mods-merged.old'
STAMP_NAME = 'merge.stamp'
BENCH_NAME = 'merge-bench.json'
PREPARED_DIR = 'mods-prepared'
PREPARE_STAMP = 'prepare.stamp'
INDEX_NAME = 'index.tsv'
OPTIONS_NAME = 'options.tsv'
STAMP_FORMAT = '3'
# The game's resource size table: every prepared archive writes one, and the game merges all the tables it is given
# (runtime/rom_sizes.c rom_sizes_build), so it is never a shared file.
RESTBL_PREFIX = 'System/Resource/ResourceSizeTable.'
# The game reads one message archive, Mals/<locale>.Product.<n>.sarc.zs for the chosen language (game_locale,
# text_target). That archive is the base layer of the mods' text: a folder mod that ships message archives for other
# languages only (the ZGW converter's mods\ZGW has Mals/USen alone) shares it with the game, and the merge puts the mod's
# message changes on it, so its added menus and lines reach every language, in the mod's closest language where it
# has no translation (text_base_needed, folder_conflicts).
# Optional imported 1.4.3 Brazilian Portuguese text archive on a 1.2.1 install (tools/import_ptbr.py). With Portuguese
# chosen, 1.2.1 reads Mals/EUen (runtime/ov_system.c ov_language) and the game serves this file in its place
# (runtime/rom_patches.c portuguese), under every mod: it is then the text base, and every folder mod's messages are
# merged onto it (ptbr_base), as texture packs sit under the mods.
PTBR_REL = Path('romfs-pt-br') / 'Mals' / 'EUen.Product.121.sarc.zs'
PTBR_TARGET = 'Mals/EUen.Product.121.sarc.zs'
PTBR_LANGS = ('pt-BR', 'pt')


def ptbr_pack_path(dest: Path) -> Path:
    return dest / PTBR_REL

# RomFS file suffixes that TkSharp merges semantically (SARC/pack/BYML/MSBT/EventFlow). Non-mergeable assets
# (textures, audio, shaders) are served directly by runtime/rom_mods.c in load order without copying into build-cache.
MERGEABLE_EXTS = (
    '.pack.zs', '.sarc.zs', '.blarc.zs', '.bfarc.zs', '.byml.zs', '.bgyml.zs', '.msbt.zs', '.bfevfl.zs',
    '.pack', '.sarc', '.blarc', '.bfarc', '.byml', '.bgyml', '.msbt', '.bfevfl',
    # The tables of every sound and effect (tools/tkmerge/LinkTables.cs)
    '.bslnk.zs', '.belnk.zs', '.bslnk', '.belnk',
)

# Switch TOTK_LANG (installer/ini.py LANGUAGES) -> TotK Mals locale code (runtime/ui_text.c ui_text_game_langs).
LANG_TO_MALS: dict[str, str] = {
    'en-US': 'USen', 'en-GB': 'EUen', 'ja': 'JPja', 'fr': 'EUfr', 'fr-CA': 'USfr',
    'de': 'EUde', 'it': 'EUit', 'es': 'EUes', 'es-419': 'USes', 'pt-BR': 'USpt',
    'pt': 'USpt', 'nl': 'EUnl', 'ru': 'EUru', 'ko': 'KRko',
    'zh-Hans': 'CNzh', 'zh-CN': 'CNzh', 'zh-Hant': 'TWzh', 'zh-TW': 'TWzh',
}


def lang_to_mals_locale(lang: str | None) -> str:
    """Map a Switch language code (totk.ini lang / TOTK_LANG) to TotK's Mals locale code; default USen."""
    if not lang:
        return 'USen'
    return LANG_TO_MALS.get(lang.strip(), 'USen')


def game_language(dest: Path) -> str | None:
    """The game language of <dest> as a Switch code: totk.ini lang, else totk-install.json lang, else None."""
    ini_path = dest / 'totk.ini'
    lang = None
    if ini_path.is_file():
        try:
            lang = ini.get_language(ini_path.read_text(encoding='utf-8-sig', errors='replace'))
        except OSError:
            pass
    if not lang:
        try:
            st = statefile.load(dest)
            lang = (st or {}).get('lang')
        except Exception:
            pass
    return lang


def game_before_140(dest: Path) -> bool:
    """True when <dest> is built from an update before 1.4.0 (an install that records no version is 1.2.1,
    installer/steps.py game_version). Those have no Portuguese text of their own."""
    try:
        version = (statefile.load(dest) or {}).get('version') or '1.2.1'
        return tuple(int(x) for x in str(version).split('.')[:2]) < (1, 4)
    except Exception:
        return True


def game_locale(dest: Path) -> str:
    """The Mals locale the game reads for <dest>'s language (game_language, default USen). Portuguese on a build before
    1.4.0 reads EUen (runtime/ov_system.c ov_language), which the imported Portuguese archive replaces when present."""
    lang = game_language(dest)
    if lang and lang.strip() in PTBR_LANGS and game_before_140(dest):
        return 'EUen'
    return lang_to_mals_locale(lang)


def ptbr_base(dest: Path) -> Path | None:
    """The imported Portuguese archive when the game serves it (runtime/ov_system.c ov_pt_br_pack_active): present, a
    build before 1.4.0, and Portuguese chosen. The mods' text merges onto it then; else None. A player of another
    language keeps the mods' text on the game's own archive, even with the import present."""
    pack = ptbr_pack_path(dest)
    lang = game_language(dest)
    try:
        present = pack.is_file()
    except OSError:
        present = False
    if present and lang and lang.strip() in PTBR_LANGS and game_before_140(dest):
        return pack
    return None


def mals_locale(rel_posix: str) -> str | None:
    """The locale of a message archive path (Mals/USen.Product.121.sarc.zs -> USen), else None. Four letters, as
    runtime/mods_merge.c is_mals_path reads them."""
    if not rel_posix.startswith('Mals/'):
        return None
    name = rel_posix[5:]
    return name[:4] if name.find('.Product.') == 4 and '/' not in name else None


_mals_names: dict[tuple[str, int, int], list[str]] = {}


def text_target(dest: Path) -> str:
    """The message archive the game reads for <dest>'s language: Mals/<game_locale>.Product.<n>.sarc.zs, <n> as the
    game's RomFS names it (romfs/index.json, written by the extraction), else 121 on a build before 1.4.0 and 142 after.
    The setup passes it to the merge (--only), so it must be the game's exact path."""
    locale = game_locale(dest)
    index = dest / 'romfs' / 'index.json'
    try:
        st = index.stat()
        sig = (str(index), st.st_size, st.st_mtime_ns)
        names = _mals_names.get(sig)
        if names is None:
            text = index.read_bytes()
            names = sorted({m.decode() for m in re.findall(rb'"(Mals/[A-Za-z]{4}\.Product\.\d+\.sarc\.zs)"', text)})
            _mals_names.clear()
            _mals_names[sig] = names
        for name in names:
            if mals_locale(name) == locale:
                return name
    except OSError:
        pass
    return f'Mals/{locale}.Product.{"121" if game_before_140(dest) else "142"}.sarc.zs'


def folder_needs_text_base(romfs: Path, locale: str) -> bool:
    """True when a folder mod ships message archives (romfs/Mals) but none for <locale>: served as it is, the game never
    reads its messages, so they are merged onto the game's archive for <locale> (runtime/mods_merge.c folder_needs_text_base).
    A mod that ships its own archive for the language replaces it whole, as before."""
    try:
        names = [n for n in os.listdir(romfs / 'Mals') if mals_locale(f'Mals/{n}')]
    except OSError:
        return False
    return bool(names) and not any(mals_locale(f'Mals/{n}') == locale for n in names)


def text_base_needed(dest: Path, folders: list[FolderModInput] | None = None) -> bool:
    """True when the game's text is a layer of its own under the folder mods (folder_conflicts): the imported Portuguese
    text is served (ptbr_base), or an enabled folder mod's messages miss the game's language (folder_needs_text_base)."""
    if folders is None:
        folders = discover_folder_mods(dest)
    if not folders:
        return False
    if ptbr_base(dest) is not None:
        return True
    locale = game_locale(dest)
    return any(folder_needs_text_base(f.romfs, locale) for f in folders)


def text_layer_path(rel_posix: str, target: str) -> str:
    """The path a mod's file counts under when shared files are found: every message archive a mod ships, whatever its
    locale, is merged into the one the game reads, <target> (text_target). The merge takes the mod's closest locale for
    it (tools/tkmerge/FolderModAdapter.cs, TkSharp MalsMerger GetBestMals)."""
    return target if mals_locale(rel_posix) else rel_posix


def is_mergeable_path(rel_posix: str) -> bool:
    """True when a RomFS-relative path is a container or data file the merge combines (excluding RESTBL and TexToGo)."""
    low = rel_posix.lower()
    if low.startswith('textogo/') or rel_posix.startswith(RESTBL_PREFIX):
        return False
    return low.endswith(MERGEABLE_EXTS)


@dataclass(frozen=True)
class TkclInput:
    name: str
    path: Path
    size: int
    mtime_ns: int


@dataclass(frozen=True)
class FolderModInput:
    name: str
    path: Path
    romfs: Path


@dataclass
class FilteredPlugin:
    mod: str
    file: str
    kind: str


@dataclass
class ModInspectInfo:
    name: str
    path: str
    mod_id: str
    title: str
    version: str
    author: str
    changelog_game_version: int
    option_group_count: int
    zip_entries: int
    changelog_entries: int
    sarc_entries: int
    data_entries: int
    copy_entries: int
    compressed_bytes: int
    uncompressed_bytes: int
    estimated_output_bytes: int
    mals_count: int
    patch_count: int
    cheat_count: int
    kept_plugins: list[dict] = field(default_factory=list)
    filtered_plugins: list[FilteredPlugin] = field(default_factory=list)


@dataclass
class MergePreview:
    mods: list[ModInspectInfo]
    game_version: int
    nso_build_id: str
    total_entries: int
    total_bytes: int
    estimated_output_bytes: int
    need_bytes: int
    free_bytes: int
    space_ok: bool
    est_merge_low_s: float
    est_merge_high_s: float
    est_rebuild_s: float
    needs_code_rebuild: bool
    calibrated: bool
    filtered_plugins: list[FilteredPlugin] = field(default_factory=list)
    warnings: list[str] = field(default_factory=list)


def fnv32(data: bytes) -> int:
    """FNV-1a 32-bit hash matching runtime/mods.c and tools/cheats.py."""
    h = 0x811C9DC5
    for b in data:
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def read_ini_mods(dest: Path) -> tuple[list[str], set[str], str]:
    """Read mods_order, mods_disabled, and mods_merge from <dest>/totk.ini. The game's section headers only group
    (runtime/cfg.c), and it writes a key without a line of its own at the top, so the keys count wherever they are."""
    order: list[str] = []
    disabled: set[str] = set()
    mode = 'auto'
    ini_path = dest / 'totk.ini'
    if not ini_path.is_file():
        return order, disabled, mode
    try:
        text = ini_path.read_text(encoding='utf-8', errors='replace')
    except OSError:
        return order, disabled, mode

    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith(('#', ';')):
            continue
        if line.startswith('[') or '=' not in line:
            continue
        k, v = (part.strip() for part in line.split('=', 1))
        kl = k.lower().removeprefix('totk_')
        if kl == 'mods_order' and v:
            order = [x for x in v.split('|') if x]
        elif kl == 'mods_disabled' and v:
            disabled = {x for x in v.split('|') if x}
        elif kl == 'mods_merge' and v:
            mode = v.lower()
    return order, disabled, mode


def discover_tkcl_mods(dest: Path) -> list[TkclInput]:
    """Enabled .tkcl files directly in <dest>/mods/, sorted in TOTK_MODS_ORDER (topmost = highest priority)."""
    return _scan_tkcl(dest, with_disabled=False)


def discover_all_tkcl(dest: Path) -> list[TkclInput]:
    """Every .tkcl file directly in <dest>/mods/, switched off ones too, in the same order: each one is prepared, so
    switching it on later needs no merge of its own."""
    return _scan_tkcl(dest, with_disabled=True)


def _scan_tkcl(dest: Path, with_disabled: bool) -> list[TkclInput]:
    mods_dir = dest / 'mods'
    if not mods_dir.is_dir():
        return []
    order, disabled, mode = read_ini_mods(dest)
    if mode == 'off':
        return []
    pos = {name: i for i, name in enumerate(order)}
    found: list[TkclInput] = []
    for entry in mods_dir.iterdir():
        if not entry.is_file() or entry.suffix.lower() != '.tkcl':
            continue
        if '|' in entry.name:   # runtime/mods.c marks it MOD_BAD_NAME and leaves it out of the merge key
            continue
        if entry.name in disabled and not with_disabled:
            continue
        try:
            st = entry.stat()
        except OSError:
            continue
        found.append(TkclInput(name=entry.name, path=entry, size=st.st_size, mtime_ns=st.st_mtime_ns))
    found.sort(key=lambda m: (0, pos[m.name]) if m.name in pos else (1, m.name))
    return found


def merge_settings(dest: Path) -> tuple[str, str]:
    """Raw settings the runtime can compare without parsing the option groups."""
    try:
        text = (dest / 'totk.ini').read_text(encoding='utf-8-sig', errors='replace')
    except OSError:
        return '', ''
    value = ''
    for line in text.splitlines():
        key, _, raw = line.partition('=')
        if key.strip().lower() in ('mods_options', 'totk_mods_options') and raw.strip():
            value = raw.strip().strip('"')
    return ini.get_language(text) or '', value


def read_ini_mod_options(dest: Path) -> dict[str, str]:
    """An absent archive uses defaults. An explicit empty selection clears optional groups."""
    options = {}
    for item in merge_settings(dest)[1].split('|'):
        name, sep, values = item.partition('=')
        if sep and name.strip():
            options[name.strip()] = ','.join(x.strip() for x in values.split(',') if x.strip())
    return options


def runtime_key(dest: Path, inputs: list[TkclInput], folders: bool) -> str:
    """Hash the settings and interleaved load order visible to runtime/mods_merge.c mods_merge_resolve,
    plus the imported 1.4.3 PT-BR base Mals size when present on a 1.2.1 install."""
    order, _, _ = read_ini_mods(dest)
    pos = {name: i for i, name in enumerate(order)}
    sources = {m.name: str(m.size) for m in inputs}
    if folders:
        sources.update((f.name, 'folder') for f in discover_folder_mods(dest))
    parts = list(merge_settings(dest))
    for name in sorted(sources, key=lambda n: (0, pos[n]) if n in pos else (1, n)):
        parts.extend((name, sources[name]))
    pt = ptbr_pack_path(dest)
    try:
        if pt.is_file():
            parts.extend(('ptbr', str(pt.stat().st_size)))
    except OSError:
        pass
    data = '\0'.join(parts) + '\0'
    return f'{fnv32(data.encode()):08X}'


def resolve_folder_romfs(mod_dir: Path) -> Path | None:
    """Locate a loose folder mod's RomFS root (matching runtime/mods.c and FolderModAdapter.cs)."""
    title = '0100F2C0115B6000'
    for part in ('romfs', 'RomFS', 'romfslite'):
        for prefix in ('', f'atmosphere/contents/{title}', f'contents/{title}', title):
            cand = mod_dir / prefix / part
            if cand.is_dir():
                return cand
    return None


def discover_folder_mods(dest: Path) -> list[FolderModInput]:
    """Enabled loose folder mods with a RomFS directory in <dest>/mods/, sorted in TOTK_MODS_ORDER."""
    mods_dir = dest / 'mods'
    if not mods_dir.is_dir():
        return []
    order, disabled, mode = read_ini_mods(dest)
    if mode == 'off':
        return []
    pos = {name: i for i, name in enumerate(order)}
    found: list[FolderModInput] = []
    for entry in mods_dir.iterdir():
        if not entry.is_dir() or '|' in entry.name or entry.name in disabled:
            continue
        romfs = resolve_folder_romfs(entry)
        if romfs is not None:
            found.append(FolderModInput(name=entry.name, path=entry, romfs=romfs))
    found.sort(key=lambda m: (0, pos[m.name]) if m.name in pos else (1, m.name))
    return found


def scan_folder_mergeable(romfs: Path) -> dict[str, str]:
    """Map RomFS-relative POSIX path -> size and modification time for mergeable files inside a folder mod (skips TexToGo/)."""
    out: dict[str, str] = {}
    for root, dirs, files in os.walk(romfs):
        rel_root = Path(root).relative_to(romfs)
        if rel_root == Path('.'):
            dirs[:] = [d for d in dirs if d.lower() != 'textogo']
        for fn in files:
            rel = (rel_root / fn).as_posix() if rel_root != Path('.') else fn
            if is_mergeable_path(rel):
                try:
                    st = os.stat(os.path.join(root, fn))
                    out[rel] = f'{st.st_size}:{st.st_mtime_ns}'
                except OSError:
                    pass
    return out


def folder_conflicts(
    dest: Path,
    prepared_indexes: dict[str, dict[str, str]] | None = None,
) -> tuple[list[str], list[FolderModInput], list[tuple[str, list[tuple[str, str]]]]]:
    """Find mergeable RomFS paths touched by 2+ enabled mods where at least one is a loose folder mod.

    Returns (shared_paths, involved_folders, conflict_key_items) where conflict_key_items is
    [(folder_name, [(rel, size), ...]), ...] in TOTK_MODS_ORDER for deterministic FNV-1a hashing.
    """
    folders = discover_folder_mods(dest)
    if not folders:
        return [], [], []
    # The game's text is a layer of its own under the mods (text_base_needed): the archive the game reads for its
    # language (or the imported Portuguese text that replaces it) counts as a writer, so a folder mod's messages in
    # another language are merged onto it.
    base = text_base_needed(dest, folders)
    if len(folders) < 2 and not prepared_indexes and not base:
        return [], [], []

    target = text_target(dest)
    folder_maps: list[tuple[FolderModInput, dict[str, str]]] = [(f, scan_folder_mergeable(f.romfs)) for f in folders]
    counts: dict[str, int] = {target: 1} if base else {}
    has_folder: set[str] = set()
    for _, fmap in folder_maps:
        for rel in {text_layer_path(r, target) for r in fmap}:
            counts[rel] = counts.get(rel, 0) + 1
            has_folder.add(rel)
    if prepared_indexes:
        for idx in prepared_indexes.values():
            for rel in {text_layer_path(r, target) for r in idx if is_mergeable_path(r)}:
                counts[rel] = counts.get(rel, 0) + 1

    shared = sorted(rel for rel, cnt in counts.items() if cnt >= 2 and rel in has_folder)
    if not shared:
        return [], [], []
    shared_set = set(shared)
    involved: list[FolderModInput] = []
    key_items: list[tuple[str, list[tuple[str, str]]]] = []
    for f, fmap in folder_maps:
        mine = sorted((rel, fmap[rel]) for rel in fmap if text_layer_path(rel, target) in shared_set)
        if mine:
            involved.append(f)
            key_items.append((f.name, mine))
    return shared, involved, key_items


def mods_key(
    inputs: list[TkclInput],
    locale: str | Path = 'USen',
    options: dict[str, str] | None = None,
    folder_conflict_items: list[tuple[str, list[tuple[str, str]]]] | None = None,
    dest: Path | None = None,
) -> str:
    """Installer cache key over locale, ordered enabled .tkcl (name, size, options),
    conflicting mergeable files in enabled folder mods, and the imported 1.4.3 PT-BR base Mals when the game serves it
    (ptbr_base)."""
    if isinstance(locale, Path):
        dest, locale = locale, 'USen'
    h = 0x811C9DC5

    def feed(s: str) -> None:
        nonlocal h
        for b in s.encode('utf-8'):
            h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    if locale and locale != 'USen':
        feed(f'locale={locale}\0')
    for m in inputs:
        feed(f'{m.name}\0{m.size}\0')
        if options and m.name in options:
            feed(f'opt={options[m.name]}\0')
    if folder_conflict_items:
        for fname, items in folder_conflict_items:
            feed(f'folder={fname}\0')
            for rel, sz in items:
                feed(f'{rel}\0{sz}\0')
    pt = ptbr_base(dest) if dest is not None else None
    if pt is not None:
        try:
            feed(f'ptbr\0{pt.stat().st_size}\0')
        except OSError:
            pass
    return f'{h:08X}'


def tkmerge_id(exe: Path | None) -> str:
    if not exe:
        return ''
    id_file = exe.with_suffix('.id')
    try:
        return id_file.read_text(encoding='utf-8').strip() if id_file.is_file() else ''
    except OSError:
        return ''


def merged_root(dest: Path) -> Path:
    return dest / 'build-cache' / MERGED_DIR


def extracted_root(dest: Path) -> Path:
    return merged_root(dest) / 'extracted'


def stamp_path(dest: Path) -> Path:
    return merged_root(dest) / STAMP_NAME


def read_stamp(dest: Path) -> dict[str, str] | None:
    p = stamp_path(dest)
    if not p.is_file():
        return None
    out: dict[str, str] = {}
    try:
        for line in p.read_text(encoding='utf-8', errors='replace').splitlines():
            if '=' in line:
                k, v = line.split('=', 1)
                out[k.strip()] = v.strip()
    except OSError:
        return None
    return out


def game_key(dest: Path) -> str:
    """The game RomFS a prepared archive was merged onto: size and write time of <dest>/romfs/romfs.bin (plus the
    imported 1.4.3 PT-BR base Mals when the game serves it, ptbr_base, so adding or removing it, or choosing Portuguese
    or another language, re-prepares archives onto the right base). '' when romfs.bin is missing."""
    try:
        st = (dest / 'romfs' / 'romfs.bin').stat()
    except OSError:
        return ''
    key = f'{st.st_size}:{st.st_mtime_ns}'
    pt = ptbr_base(dest)
    try:
        if pt is not None:
            pst = pt.stat()
            key += f'|ptbr={pst.st_size}:{pst.st_mtime_ns}'
    except OSError:
        pass
    return key


def prepare_id(inp: TkclInput, helper_id: str, locale: str = 'USen', mod_opts: str | None = None) -> str:
    """The folder name of an archive's prepared merge: changes with the archive file (name, size, write time), the
    helper build, the game locale, and any selected option overrides, so the folder is reused across mod lists and
    orders."""
    parts = [inp.name, str(inp.size), str(inp.mtime_ns), helper_id]
    if locale and locale != 'USen':
        parts.append(f'locale={locale}')
    if mod_opts is not None:
        parts.append(f'opt={mod_opts}')
    raw = '\0'.join(parts).encode('utf-8')
    return hashlib.sha256(raw).hexdigest()[:16]


def prepared_root(dest: Path) -> Path:
    return dest / 'build-cache' / PREPARED_DIR


def prepared_dir(dest: Path, pid: str) -> Path:
    return prepared_root(dest) / pid


def is_prepared(dest: Path, pid: str) -> bool:
    """True when the archive's prepared folder is complete (its stamp is written last) and was merged onto this game."""
    try:
        text = (prepared_dir(dest, pid) / PREPARE_STAMP).read_text(encoding='utf-8')
    except OSError:
        return False
    folder = prepared_dir(dest, pid)
    return (f'game={game_key(dest)}' in text.splitlines() and (folder / 'romfs').is_dir()
            and (folder / INDEX_NAME).is_file())


def archives_key(
    inputs: list[TkclInput],
    helper_id: str,
    locale: str = 'USen',
    options: dict[str, str] | None = None,
) -> str:
    """What build-cache/mods-merged/extracted holds: the prepared archives present, enabled or not, by name. The lift
    reads those code parts, so its key takes this one; the mod list and order are left out, and switching an archive on
    or off lifts nothing."""
    opts = options or {}
    parts = sorted(f'{m.name}\0{prepare_id(m, helper_id, locale, opts.get(m.name))}' for m in inputs)
    return hashlib.sha256('\0\0'.join(parts).encode('utf-8')).hexdigest()[:16]


def read_index(path: Path) -> dict[str, str]:
    """A prepare index (index.tsv): RomFS path -> '<size>:<hash>'."""
    out: dict[str, str] = {}
    for line in path.read_text(encoding='utf-8').splitlines():
        parts = line.split('\t')
        if len(parts) == 3:
            out[parts[0]] = f'{parts[1]}:{parts[2]}'
    return out


def shared_files(indexes: list[dict[str, str]]) -> tuple[list[str], set[int]]:
    """The shared files of the enabled archives (indexes in the mod order) and the archives that write them: a path
    two archives write with different contents. Two archives that wrote the same bytes merged the same change (each
    file is the game's file with that archive's changes), so either copy is the merge of both. The resource size table
    is never shared (RESTBL_PREFIX)."""
    seen: dict[str, list[tuple[int, str]]] = {}
    for i, idx in enumerate(indexes):
        for path, ident in idx.items():
            if not path.startswith(RESTBL_PREFIX):
                seen.setdefault(path, []).append((i, ident))
    shared, involved = [], set()
    for path, writers in seen.items():
        if len({ident for _, ident in writers}) > 1:
            shared.append(path)
            involved.update(i for i, _ in writers)
    return sorted(shared), involved


def merge_is_current(dest: Path, inputs: list[TkclInput], helper_id: str = '',
                     all_inputs: list[TkclInput] | None = None) -> bool:
    """True when build-cache/mods-merged was made for these enabled archives + conflicting folder mods in this order
    (mods_key), for this locale and option set, for the archives present (archives_key), and each archive is still
    prepared."""
    if all_inputs is None:
        all_inputs = discover_all_tkcl(dest)
    locale = game_locale(dest)
    options = read_ini_mod_options(dest)
    prepared_indexes: dict[str, dict[str, str]] = {}
    for m in inputs:
        pid = prepare_id(m, helper_id, locale, options.get(m.name))
        idx_path = prepared_dir(dest, pid) / INDEX_NAME
        if is_prepared(dest, pid) and idx_path.is_file():
            prepared_indexes[m.name] = read_index(idx_path)
    _, _, f_items = folder_conflicts(dest, prepared_indexes if prepared_indexes else None)
    if not all_inputs and not f_items:
        return not merged_root(dest).exists() and not prepared_root(dest).exists()
    st = read_stamp(dest)
    if not st or st.get('format') != STAMP_FORMAT:
        return False
    if st.get('runtime_key') != runtime_key(dest, inputs, bool(f_items)):
        return False
    if st.get('locale', 'USen') != locale:
        return False
    if st.get('mods_key') != mods_key(inputs, locale, options, f_items, dest=dest):
        return False
    if st.get('archives_key') != archives_key(all_inputs, helper_id, locale, options):
        return False
    if helper_id and st.get('tkmerge_id') != helper_id:
        return False
    return (merged_root(dest) / 'romfs').is_dir() and all(
        is_prepared(dest, prepare_id(m, helper_id, locale, options.get(m.name))) for m in all_inputs
    )


def unprepared(dest: Path, helper_exe: Path | None = None) -> list[TkclInput]:
    """The archives present that have no prepared merge yet: the slow part of a merge (one full merge each)."""
    helper_id = tkmerge_id(helper_exe)
    locale = game_locale(dest)
    options = read_ini_mod_options(dest)
    return [m for m in discover_all_tkcl(dest) if not is_prepared(dest, prepare_id(m, helper_id, locale, options.get(m.name)))]


def pending_merge(dest: Path, helper_exe: Path | None = None) -> bool:
    """True when the .tkcl archives or conflicting folder mods of <dest>/mods/ need a merge."""
    inputs, all_inputs = discover_tkcl_mods(dest), discover_all_tkcl(dest)
    helper_id = tkmerge_id(helper_exe)
    if not all_inputs:
        _, _, f_items = folder_conflicts(dest)
        if not f_items:
            return False
    return not merge_is_current(dest, inputs, helper_id, all_inputs)


def _load_bench(dest: Path) -> dict | None:
    p = dest / 'build-cache' / BENCH_NAME
    if not p.is_file():
        return None
    try:
        return json.loads(p.read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return None


def _save_bench(dest: Path, data: dict) -> None:
    p = dest / 'build-cache' / BENCH_NAME
    try:
        p.parent.mkdir(parents=True, exist_ok=True)
        tmp = p.with_suffix('.tmp')
        tmp.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8')
        os.replace(tmp, p)
    except OSError:
        pass


def _run_bench(helper: Path, dest: Path) -> dict:
    work = dest / 'build-cache' / 'work'
    work.mkdir(parents=True, exist_ok=True)
    flags = subprocess.CREATE_NO_WINDOW if os.name == 'nt' else 0
    try:
        r = subprocess.run([str(helper), 'bench', '--work', str(work)],
                           capture_output=True, text=True, timeout=15, creationflags=flags)
        if r.returncode == 0:
            for line in r.stdout.splitlines():
                if line.strip().startswith('{'):
                    return json.loads(line)
    except (OSError, ValueError, subprocess.SubprocessError):
        pass
    return {'cpu_count': os.cpu_count() or 4, 'zstd_mb_per_s': 120.0, 'write_mb_per_s': 200.0}


def format_duration(seconds: float) -> str:
    """Human-friendly rounded duration ('~45s', '~2m 15s')."""
    s = max(1, int(round(seconds)))
    if s < 60:
        return f'{s}s'
    m, rem = divmod(s, 60)
    if rem == 0 or m >= 10:
        return f'{m}m'
    return f'{m}m {rem:02d}s'


def inspect_and_estimate(helper: Path, dest: Path) -> MergePreview | None:
    """Run fast header-only `totk_tkmerge inspect` (<2s) and compute disk + time preview for the archives that are not
    prepared yet (unprepared): each needs one full merge, the shared-files merge after it takes seconds."""
    inputs = unprepared(dest, helper)
    if not inputs or not helper or not helper.is_file():
        return None

    cmd = [str(helper), 'inspect', '--romfs', str(dest)]
    for m in inputs:
        cmd += ['--mod', str(m.path)]
    flags = subprocess.CREATE_NO_WINDOW if os.name == 'nt' else 0
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=60, creationflags=flags)
    if r.returncode != 0:
        raise RuntimeError(f'totk_tkmerge inspect failed (exit {r.returncode}): {r.stderr.strip()}')

    payload = json.loads(r.stdout)
    game_ver = int(payload.get('game_version') or 0)
    nso_bid = str(payload.get('nso_build_id') or '')
    # The merge always writes TkSharp's default shop-parameter patch (TkPatch.CreateWithDefaults, 512) with the
    # highest-priority mod; a build id TkSharp does not list gets none.
    default_patch = bool(payload.get('default_patch'))

    mods: list[ModInspectInfo] = []
    all_filtered: list[FilteredPlugin] = []
    total_entries = total_sarc = total_data = total_copy = total_bytes = est_out_bytes = 0
    has_code = False

    for inp, raw in zip(inputs, payload.get('mods') or []):
        kept_p, filt_p = [], []
        for sp in raw.get('subsdk_plugins') or []:
            if sp.get('filtered'):
                fp = FilteredPlugin(mod=inp.name, file=sp.get('file', ''), kind=sp.get('kind', 'SwitchOnly'))
                filt_p.append(fp)
                all_filtered.append(fp)
            else:
                kept_p.append(sp)
        if kept_p or raw.get('patch_count', 0) > 0 or raw.get('cheat_count', 0) > 0:
            has_code = True

        info = ModInspectInfo(
            name=inp.name,
            path=str(inp.path),
            mod_id=str(raw.get('id') or ''),
            title=str(raw.get('name') or inp.name),
            version=str(raw.get('version') or ''),
            author=str(raw.get('author') or ''),
            changelog_game_version=int(raw.get('changelog_game_version') or 0),
            option_group_count=int(raw.get('option_group_count') or 0),
            zip_entries=int(raw.get('zip_entries') or 0),
            changelog_entries=int(raw.get('changelog_entries') or 0),
            sarc_entries=int(raw.get('sarc_entries') or 0),
            data_entries=int(raw.get('data_entries') or 0),
            copy_entries=int(raw.get('copy_entries') or 0),
            compressed_bytes=int(raw.get('compressed_bytes') or 0),
            uncompressed_bytes=int(raw.get('uncompressed_bytes') or 0),
            estimated_output_bytes=int(raw.get('estimated_output_bytes') or 0),
            mals_count=int(raw.get('mals_count') or 0),
            patch_count=int(raw.get('patch_count') or 0),
            cheat_count=int(raw.get('cheat_count') or 0),
            kept_plugins=kept_p,
            filtered_plugins=filt_p,
        )
        mods.append(info)
        total_entries += info.changelog_entries
        total_sarc += info.sarc_entries
        total_data += info.data_entries
        total_copy += info.copy_entries
        total_bytes += info.uncompressed_bytes
        est_out_bytes += info.estimated_output_bytes

    # Time model: prefer EMA-calibrated throughput from past real merges; else cold bench-scaled model.
    bench = _load_bench(dest)
    calibrated = bool(bench and bench.get('runs', 0) >= 1 and bench.get('mb_per_s', 0) > 0)
    if calibrated:
        mb_per_s = float(bench['mb_per_s'])
        est_mid = max(3.0, (total_bytes / 1e6) / mb_per_s + 1.5)
        low_s, high_s = max(2.0, est_mid * 0.85), est_mid * 1.20
    else:
        probe = _run_bench(helper, dest)
        # Empirically calibrated against Phase 0 ZGW (2666 MB, 708 SARC, 8385 data, 35386 copy -> ~46s on 1288/982 MB/s)
        zstd_scale = max(0.35, min(3.5, 1200.0 / max(40.0, float(probe.get('zstd_mb_per_s', 600.0)))))
        io_scale = max(0.4, min(4.0, 950.0 / max(40.0, float(probe.get('write_mb_per_s', 450.0)))))
        est_mid = (
            1.5
            + (total_bytes / 1e6) * 0.009 * io_scale
            + total_sarc * 0.015 * zstd_scale
            + total_data * 0.0007 * zstd_scale
            + total_copy * 0.00014 * io_scale
        )
        est_mid = max(3.0, est_mid)
        low_s, high_s = max(2.0, est_mid * 0.75), est_mid * 1.30

    # Estimate follow-up code rebuild (Lift + Compile) from totk-install.json when plugins/patches exist
    has_code = has_code or default_patch
    est_rebuild_s = 0.0
    if has_code:
        try:
            st = statefile.load(dest)
            steps = (st or {}).get('steps') or {}
            lift_s = float((steps.get('lift') or {}).get('seconds') or 150.0)
            comp_s = float((steps.get('compile') or {}).get('seconds') or 45.0)
            est_rebuild_s = lift_s + comp_s
        except Exception:
            est_rebuild_s = 195.0

    need_bytes = int(est_out_bytes * 1.25) + (1 << 30)
    try:
        free_bytes = shutil.disk_usage(dest).free
    except OSError:
        free_bytes = 0

    warnings: list[str] = []
    if (dest / 'mods' / 'ZGW').is_dir() and any('zgw' in m.name.lower() for m in mods):
        warnings.append('Both mods\\ZGW folder and a ZGW .tkcl archive are enabled; disable one to avoid double loading.')
    if (dest / 'mods').is_dir():
        bad = sorted(e.name for e in (dest / 'mods').iterdir()
                     if e.is_file() and e.suffix.lower() == '.tkcl' and '|' in e.name)
        if bad:
            warnings.append(f'{bad[0]} has "|" in its name, which the mod order list uses; rename the file to merge it.')

    return MergePreview(
        mods=mods,
        game_version=game_ver,
        nso_build_id=nso_bid,
        total_entries=total_entries,
        total_bytes=total_bytes,
        estimated_output_bytes=est_out_bytes,
        need_bytes=need_bytes,
        free_bytes=free_bytes,
        space_ok=free_bytes >= need_bytes,
        est_merge_low_s=round(low_s, 1),
        est_merge_high_s=round(high_s, 1),
        est_rebuild_s=round(est_rebuild_s, 1),
        needs_code_rebuild=has_code,
        calibrated=calibrated,
        filtered_plugins=all_filtered,
        warnings=warnings,
    )


def update_calibration(dest: Path, written_bytes: int, merge_s: float) -> None:
    """Update EMA throughput in build-cache/merge-bench.json after a successful merge."""
    if written_bytes < 5_000_000 or merge_s < 1.0:
        return
    measured_mb_s = (written_bytes / 1e6) / merge_s
    prev = _load_bench(dest) or {}
    runs = int(prev.get('runs') or 0)
    old_rate = float(prev.get('mb_per_s') or measured_mb_s)
    alpha = 0.4 if runs > 0 else 1.0
    new_rate = alpha * measured_mb_s + (1.0 - alpha) * old_rate
    _save_bench(dest, {
        'runs': runs + 1,
        'mb_per_s': round(new_rate, 2),
        'last_mb_per_s': round(measured_mb_s, 2),
        'last_seconds': round(merge_s, 2),
        'last_bytes': written_bytes,
    })


def write_stamp(staging: Path, inputs: list[TkclInput], helper_id: str, archives: str, prepared: dict[str, str],
                shared: int, unresolved: list[str], filtered: list[dict], *,
                locale: str = 'USen', options: dict[str, str] | None = None,
                folder_conflict_items: list[tuple[str, list[tuple[str, str]]]] | None = None,
                owner: str = '', dest: Path | None = None) -> None:
    """Write merge.stamp LAST inside staging before the atomic swap. Plain key=value lines for C + Python.
    prepared=<name><TAB><id> names the prepared folder of each archive, including disabled ones: the game serves each
    archive's files from build-cache/mods-prepared/<id>/romfs and the shared files from romfs/ here (runtime/mods.c)."""
    tab = '\t'
    lines = [
        f'format={STAMP_FORMAT}',
        f'locale={locale}',
        f'owner={owner}',
        f'runtime_key={runtime_key(dest or staging.parent.parent, inputs, bool(folder_conflict_items))}',
        f'mods_key={mods_key(inputs, locale, options, folder_conflict_items, dest=dest or staging.parent.parent)}',
        f'archives_key={archives}',
        f'tkmerge_id={helper_id}',
        f'shared_files={shared}',
    ]
    for m in inputs:
        lines.append(f'mod={m.name}{tab}{m.size}')
    # Disabled archives can still be configured in the menu before the player switches them back on.
    for name, pid in prepared.items():
        lines.append(f'prepared={name}{tab}{pid}')
    if folder_conflict_items:
        for fname, items in folder_conflict_items:
            lines.append(f'folder={fname}{tab}{len(items)}')
    for path in unresolved:
        lines.append(f'unresolved={path}')
    for fp in filtered:
        lines.append(f'filtered={fp.get("mod", "")}{tab}{fp.get("file", "")}{tab}{fp.get("kind", "")}')
    (staging / STAMP_NAME).write_text('\n'.join(lines) + '\n', encoding='utf-8', newline='\n')
