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
STAMP_FORMAT = '2'
# The game's resource size table: every prepared archive writes one, and the game merges all the tables it is given
# (runtime/romfs.c restbl_overlay), so it is never a shared file.
RESTBL_PREFIX = 'System/Resource/ResourceSizeTable.'


@dataclass(frozen=True)
class TkclInput:
    name: str
    path: Path
    size: int
    mtime_ns: int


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
    """Read mods_order, mods_disabled, and mods_merge from <dest>/totk.ini."""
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

    in_mods = False
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith(('#', ';')):
            continue
        if line.startswith('[') and line.endswith(']'):
            in_mods = line[1:-1].strip().lower() == 'mods'
            continue
        if not in_mods or '=' not in line:
            continue
        k, v = (part.strip() for part in line.split('=', 1))
        kl = k.lower()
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


def mods_key(inputs: list[TkclInput]) -> str:
    """8-hex FNV-1a key matching runtime/mods.c's check over ordered enabled .tkcl (name, size)."""
    h = 0x811C9DC5
    for m in inputs:
        payload = f'{m.name}\0{m.size}\0'.encode('utf-8')
        for b in payload:
            h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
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
    """The game RomFS a prepared archive was merged onto: size and write time of <dest>/romfs/romfs.bin (the setup
    writes it once per extract). '' when it is missing."""
    try:
        st = (dest / 'romfs' / 'romfs.bin').stat()
    except OSError:
        return ''
    return f'{st.st_size}:{st.st_mtime_ns}'


def prepare_id(inp: TkclInput, helper_id: str) -> str:
    """The folder name of an archive's prepared merge: changes with the archive file (name, size, write time) and the
    helper build, and with nothing else, so the folder is reused across mod lists and orders. The game it was merged
    onto is in its stamp (is_prepared): the keys that take this id are made before Extract runs (runner plan)."""
    raw = f'{inp.name}\0{inp.size}\0{inp.mtime_ns}\0{helper_id}'.encode('utf-8')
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
    return f'game={game_key(dest)}' in text.splitlines()


def archives_key(inputs: list[TkclInput], helper_id: str) -> str:
    """What build-cache/mods-merged/extracted holds: the prepared archives present, enabled or not, by name. The lift
    reads those code parts, so its key takes this one; the mod list and order are left out, and switching an archive on
    or off lifts nothing."""
    parts = sorted(f'{m.name}\0{prepare_id(m, helper_id)}' for m in inputs)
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
    """True when build-cache/mods-merged was made for these enabled archives in this order (mods_key), for the archives
    present (archives_key), and each of them is still prepared."""
    if all_inputs is None:
        all_inputs = discover_all_tkcl(dest)
    if not all_inputs:
        return not merged_root(dest).exists() and not prepared_root(dest).exists()
    st = read_stamp(dest)
    if not st or st.get('format') != STAMP_FORMAT:
        return False
    if st.get('mods_key') != mods_key(inputs) or st.get('archives_key') != archives_key(all_inputs, helper_id):
        return False
    if helper_id and st.get('tkmerge_id') != helper_id:
        return False
    return (merged_root(dest) / 'romfs').is_dir() and all(is_prepared(dest, prepare_id(m, helper_id)) for m in all_inputs)


def unprepared(dest: Path, helper_exe: Path | None = None) -> list[TkclInput]:
    """The archives present that have no prepared merge yet: the slow part of a merge (one full merge each)."""
    helper_id = tkmerge_id(helper_exe)
    return [m for m in discover_all_tkcl(dest) if not is_prepared(dest, prepare_id(m, helper_id))]


def pending_merge(dest: Path, helper_exe: Path | None = None) -> bool:
    """True when the .tkcl archives of <dest>/mods/ need a merge: one is not prepared yet, or the enabled ones or their
    order changed since build-cache/mods-merged was written."""
    inputs, all_inputs = discover_tkcl_mods(dest), discover_all_tkcl(dest)
    if not all_inputs:
        return False
    return not merge_is_current(dest, inputs, tkmerge_id(helper_exe), all_inputs)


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
                shared: int, unresolved: list[str], filtered: list[dict]) -> None:
    """Write merge.stamp LAST inside staging before the atomic swap. Plain key=value lines for C + Python.
    prepared=<name><TAB><id> names the prepared folder of each enabled archive, in the mod order: the game serves each
    archive's files from build-cache/mods-prepared/<id>/romfs and the shared files from romfs/ here (runtime/mods.c)."""
    tab = '\t'
    lines = [
        f'format={STAMP_FORMAT}',
        f'mods_key={mods_key(inputs)}',
        f'archives_key={archives}',
        f'tkmerge_id={helper_id}',
        f'shared_files={shared}',
    ]
    for m in inputs:
        lines.append(f'mod={m.name}{tab}{m.size}')
        lines.append(f'prepared={m.name}{tab}{prepared[m.name]}')
    for path in unresolved:
        lines.append(f'unresolved={path}')
    for fp in filtered:
        lines.append(f'filtered={fp.get("mod", "")}{tab}{fp.get("file", "")}{tab}{fp.get("kind", "")}')
    (staging / STAMP_NAME).write_text('\n'.join(lines) + '\n', encoding='utf-8', newline='\n')
