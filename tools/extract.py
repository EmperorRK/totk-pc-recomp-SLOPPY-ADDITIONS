"""Extract verified ExeFS and RomFS from the game files named in config.local.toml (or CLI args).

Uses the repository's own game-file reader (installer/core) without hactool or external extraction scripts.
Key values are read from the keys file and never printed.
"""
from __future__ import annotations

import argparse
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

from installer.core import find as finder  # noqa: E402
from installer.core import gameparts  # noqa: E402
from installer.core.engine import Engine  # noqa: E402


def _extract_one(base: Path, update: Path, keys: Path, work: Path, skip_romfs: bool = False) -> Path:
    info = finder.find([base, update, keys])
    if info['problems']:
        prob = info['problems'][0]
        sys.exit(f'extract failed: {prob["reason"]} ({prob.get("detail") or prob.get("file") or ""})')
    version = info['version']
    tag = 'v' + version.replace('.', '')
    dest = work / 'extracted' / tag
    dest.mkdir(parents=True, exist_ok=True)
    parts = [gameparts.Code(info)]
    if not skip_romfs:
        parts.append(gameparts.Data(info))
    engine = Engine(dest, parts)
    warnings = engine.run()
    if warnings:
        sys.exit(f'extract warnings: {warnings}')
    print(f'extracted {version} into {dest}')
    return dest


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--config', type=Path, default=ROOT / 'config.local.toml')
    ap.add_argument('--base', type=Path)
    ap.add_argument('--update', type=Path)
    ap.add_argument('--keys', type=Path)
    ap.add_argument('--work', type=Path)
    ap.add_argument('--skip-base-romfs', action='store_true',
                    help='accepted for compatibility; base-only RomFS is never written')
    ap.add_argument('--exefs-only', action='store_true', help='extract ExeFS only, skip 17 GB RomFS merge')
    args = ap.parse_args(argv)

    if args.base and args.update and args.keys:
        work = (args.work or ROOT / 'build').resolve()
        _extract_one(args.base, args.update, args.keys, work, skip_romfs=args.exefs_only)
        return 0

    if not args.config.is_file():
        sys.exit(f'missing config file: {args.config}')
    cfg = tomllib.loads(args.config.read_text(encoding='utf-8'))
    inp = cfg.get('input') or {}
    base = Path(inp['base'])
    keys = Path(inp['keys'])
    updates = inp.get('updates') or ([inp['update']] if inp.get('update') else [])
    work = (args.work or ROOT / cfg.get('work', {}).get('dir', 'build')).resolve()
    if not updates:
        sys.exit('no updates configured in config.local.toml')
    for upd in updates:
        _extract_one(base, Path(upd), keys, work, skip_romfs=args.exefs_only)
    return 0


if __name__ == '__main__':
    sys.exit(main())
