"""Extract verified Switch shared fonts (nn::pl) from a firmware folder into build/extracted/firmware/shared-fonts.

Uses installer/core/fontparts.py directly; key values are never printed.
"""
from __future__ import annotations

import argparse
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

from installer.core import fontparts  # noqa: E402
from installer.core.engine import Engine, Failed  # noqa: E402


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--config', type=Path, default=ROOT / 'config.local.toml')
    ap.add_argument('--firmware', type=Path, help='firmware NCA folder (default: input.firmware of config)')
    ap.add_argument('--keys', type=Path, help='prod.keys (default: input.keys of config)')
    ap.add_argument('--out', type=Path, help='output shared-fonts folder')
    args = ap.parse_args(argv)

    cfg = tomllib.loads(args.config.read_text(encoding='utf-8')) if args.config.is_file() else {}
    inp = cfg.get('input') or {}
    firmware = args.firmware or (Path(inp['firmware']) if inp.get('firmware') else None)
    keys = args.keys or (Path(inp['keys']) if inp.get('keys') else None)
    if not firmware:
        sys.exit('error: pass --firmware <folder> or set input.firmware in config.local.toml')
    if not keys:
        sys.exit('error: pass --keys <prod.keys> or set input.keys in config.local.toml')

    out = (args.out or ROOT / cfg.get('work', {}).get('dir', 'build') / 'extracted' / 'firmware' / 'shared-fonts').resolve()
    dest = out.parent
    dest.mkdir(parents=True, exist_ok=True)
    if fontparts.there(dest):
        print(f'{out} already holds verified shared fonts')
        return 0
    try:
        warnings = Engine(dest, [fontparts.Fonts(firmware, keys)]).run()
    except Failed as err:
        sys.exit(f'error: {err.reason}: {err.detail}')
    if warnings:
        err = next(iter(warnings.values()))
        sys.exit(f'error: {err.reason}: {err.detail}')
    print(f'extracted shared fonts into {out}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
