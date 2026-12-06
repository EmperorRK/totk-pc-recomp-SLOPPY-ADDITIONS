"""Native .tkcl mod merger orchestration: discovery, pre-merge inspection/time preview, and atomic merge execution.

Wraps tools/tkmerge (totk_tkmerge[.exe], MIT TKMM-Team/TkSharp) behind a clean Python API used by
installer/steps.py (MergeMods step) and installer/gui.py (pre-merge preview screen + live EWMA ETA).

All merged output stays inside <dest>/build-cache/mods-merged/ so user files in <dest>/mods/ are never mutated:
    build-cache/mods-merged/
        merge.stamp                 key=value commit marker read by both installer and runtime/mods.c
        romfs/                      unified semantically merged RomFS across enabled .tkcl mods
        extracted/<mod_name>/       per-mod filtered exefs/ (UltraCam/WiiXLaunch stripped) and cheats/
"""
from __future__ import annotations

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
        if entry.name in disabled:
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


def merge_is_current(dest: Path, inputs: list[TkclInput], helper_id: str = '') -> bool:
    if not inputs:
        return not merged_root(dest).exists()
    st = read_stamp(dest)
    if not st:
        return False
    if st.get('mods_key') != mods_key(inputs):
        return False
    if helper_id and st.get('tkmerge_id') and st.get('tkmerge_id') != helper_id:
        return False
    return (merged_root(dest) / 'romfs').is_dir()


def pending_merge(dest: Path, helper_exe: Path | None = None) -> bool:
    """True when <dest>/mods/ has enabled .tkcl mods whose merged cache is missing or out of date."""
    inputs = discover_tkcl_mods(dest)
    if not inputs:
        return False
    return not merge_is_current(dest, inputs, tkmerge_id(helper_exe))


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
    """Run fast header-only `totk_tkmerge inspect` (<2s) and compute disk + time preview."""
    inputs = discover_tkcl_mods(dest)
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


def write_stamp(staging: Path, inputs: list[TkclInput], helper_id: str, result: dict) -> None:
    """Write merge.stamp LAST inside staging before atomic swap. Plain key=value lines for C + Python."""
    lines = [
        'format=1',
        f'mods_key={mods_key(inputs)}',
        f'tkmerge_id={helper_id}',
        f'game_version={result.get("game_version", 0)}',
        f'nso_build_id={result.get("nso_build_id", "")}',
        f'written_files={result.get("written_files", 0)}',
        f'written_bytes={result.get("written_bytes", 0)}',
        f'total_s={result.get("total_s", 0)}',
    ]
    for m in inputs:
        lines.append(f'mod={m.name}\t{m.size}')
    for fp in result.get('filtered_plugins') or []:
        lines.append(f'filtered={fp.get("mod", "")}\t{fp.get("file", "")}\t{fp.get("kind", "")}')
    (staging / STAMP_NAME).write_text('\n'.join(lines) + '\n', encoding='utf-8', newline='\n')
