"""Check that the prepared-archive mod system serves the same RomFS as one full merge of the same archives.

For each order of the archives given, it merges them all at once (totk_tkmerge merge), prepares each alone (merge
--index), finds the shared files (installer/merge.py shared_files), merges those again (merge --only), and then compares
what the game would serve (runtime/mods.c: the shared files first, else the highest archive's prepared copy) with the
full merge, file by file. The resource size table is left out: the game rebuilds it from every table it is given
(runtime/rom_sizes.c rom_sizes_build). A pack (SARC) counts as the same when its members are: TkSharp's merge collects pack
members from parallel tasks, so two runs of the same merge can store them in another order.

    python tests/mod_system_check.py --romfs <install> --helper build/tkmerge/totk_tkmerge.exe --work <dir>
        --mod A=<a.tkcl> --mod B=<b.tkcl> [...]

Fixture archives that share a pack and sound files: tests/tkmerge_fixtures (dotnet run). Exit 0 when every order
matches. Needs Python 3.14 (compression.zstd, for the packs): uv run --no-project --python 3.14 python tests/...
"""
from __future__ import annotations

import argparse
import itertools
import json
import shutil
import struct
import subprocess
import sys
from pathlib import Path

from compression import zstd

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from installer import merge  # noqa: E402


def run(cmd: list[str]) -> None:
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit(f'failed ({r.returncode}): {" ".join(cmd)}\n{r.stderr[-2000:]}')


def files(root: Path) -> dict[str, Path]:
    return {p.relative_to(root).as_posix(): p for p in root.rglob('*') if p.is_file()}


def sarc_members(data: bytes) -> dict[str, bytes] | None:
    """The members of a SARC archive by name, None when data is not one."""
    if data[:4] != b'SARC':
        return None
    data_off = struct.unpack_from('<I', data, 0x0C)[0]
    count = struct.unpack_from('<H', data, 0x14 + 6)[0]
    names = 0x14 + 12 + 16 * count + 8
    out = {}
    for i in range(count):
        attr, start, end = struct.unpack_from('<III', data, 0x14 + 12 + 16 * i + 4)
        at = names + (attr & 0xFFFF) * 4
        out[data[at:data.index(b'\0', at)].decode('utf-8')] = data[data_off + start:data_off + end]
    return out


class Game:
    """The game's zstd dictionaries (Pack/ZsDic.pack.zs of the install's romfs.bin), to open .zs packs."""

    def __init__(self, install: Path):
        index = json.loads((install / 'romfs' / 'index.json').read_text(encoding='utf-8'))
        entry = next(f for f in index['files'] if f['path'] == 'Pack/ZsDic.pack.zs')
        with open(install / 'romfs' / 'romfs.bin', 'rb') as fh:
            fh.seek(entry['offset'])
            dicts = sarc_members(zstd.decompress(fh.read(entry['size']))) or {}
        self.dicts = [zstd.ZstdDict(d) for d in dicts.values()]

    def unpack(self, data: bytes) -> bytes:
        for d in self.dicts:
            try:
                return zstd.decompress(data, zstd_dict=d)
            except zstd.ZstdError:
                pass
        return zstd.decompress(data)

    def same(self, a: Path, b: Path) -> bool:
        x, y = a.read_bytes(), b.read_bytes()
        if x == y:
            return True
        if not a.name.endswith(('.pack.zs', '.sarc.zs')):
            return False
        return sarc_members(self.unpack(x)) == sarc_members(self.unpack(y))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument('--romfs', required=True)
    ap.add_argument('--helper', required=True)
    ap.add_argument('--work', required=True, type=Path)
    ap.add_argument('--mod', action='append', required=True, help='name=path, two or more')
    ap.add_argument('--options-fixture', type=Path, help='Options.tkcl from tests/tkmerge_fixtures')
    args = ap.parse_args()
    mods = [tuple(m.split('=', 1)) for m in args.mod]
    work: Path = args.work
    if work.exists():
        shutil.rmtree(work)

    game = Game(Path(args.romfs))
    if args.options_fixture:
        cmd = [args.helper, 'merge', '--romfs', args.romfs, '--mod', f'Options.tkcl={args.options_fixture}']
        first, second = work / 'default', work / 'override'
        manifest = first / merge.OPTIONS_NAME
        run(cmd + ['--out', str(first), '--options-out', str(manifest)])
        rows = [line.split('\t') for line in manifest.read_text(encoding='utf-8').splitlines()]
        selected = next(row[2] for row in rows if row[0] == 'O' and row[4] == 'Second')
        run(cmd + ['--out', str(second), '--options', f'Options.tkcl={selected}'])
        for folder, suffix in ((first, '002'), (second, '012')):
            voices = list((folder / 'romfs/Voice/Resource/EUes').rglob('*.bwav'))
            if len(voices) != 1 or not voices[0].name.endswith(f'_{suffix}_b.bwav'):
                raise SystemExit(f'Wrong voice selection in {folder}: {voices}')
        print('Archive defaults and option override OK')
    prepared: dict[str, dict[str, str]] = {}
    for name, path in mods:
        out = work / 'prep' / name
        run([args.helper, 'merge', '--romfs', args.romfs, '--out', str(out), '--mod', f'{name}={path}',
             '--index', str(out / merge.INDEX_NAME)])
        prepared[name] = merge.read_index(out / merge.INDEX_NAME)

    failed = 0
    for order in itertools.permutations(mods):
        label = ' > '.join(n for n, _ in order)
        tag = '-'.join(n for n, _ in order)
        full = work / f'full-{tag}'
        run([args.helper, 'merge', '--romfs', args.romfs, '--out', str(full)] +
            [a for n, p in order for a in ('--mod', f'{n}={p}')])

        shared, involved = merge.shared_files([prepared[n] for n, _ in order])
        out = work / f'shared-{tag}'
        if shared:
            out.mkdir(parents=True)
            only = out / 'only.txt'
            only.write_text('\n'.join(shared) + '\n', encoding='utf-8')
            run([args.helper, 'merge', '--romfs', args.romfs, '--out', str(out), '--only', str(only)] +
                [a for i, (n, p) in enumerate(order) if i in involved for a in ('--mod', f'{n}={p}')])

        want = {k: v for k, v in files(full / 'romfs').items() if not k.startswith(merge.RESTBL_PREFIX)}
        served: dict[str, Path] = {}
        layers = [files(out / 'romfs')] if (out / 'romfs').is_dir() else []
        layers += [files(work / 'prep' / n / 'romfs') for n, _ in order]
        for layer in layers:
            for k, v in layer.items():
                if not k.startswith(merge.RESTBL_PREFIX):
                    served.setdefault(k, v)

        missing = sorted(set(want) - set(served))
        extra = sorted(set(served) - set(want))
        differ = sorted(k for k in set(want) & set(served) if not game.same(want[k], served[k]))
        ok = not (missing or extra or differ)
        failed += not ok
        print(f'{label}: {len(want)} files, {len(shared)} shared, {"OK" if ok else "MISMATCH"}')
        for what, paths in (('missing', missing), ('extra', extra), ('differ', differ)):
            for p in paths[:20]:
                print(f'  {what}: {p}')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
