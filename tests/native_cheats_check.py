"""Check native cheat alternatives against each supplied game's main module."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'recomp'))
import gen
from emit import alternatives, site_effect


def check(version, exefs):
    layout = gen.layout(exefs)
    table = gen.patches.load(ROOT / 'recomp' / f'patches-v{version}.txt', layout)
    mod = gen.open_module('main', exefs / 'main', table.bases['main'], table)
    gen.patches.check(table, mod, 'main')
    sites = {}
    horse = None
    for offset, choices in table.sites['main'].items():
        address = mod.base + offset
        for key, words, _ in choices:
            name = table.sets[key][0]
            if name.startswith('native_'):
                sites.setdefault(address, []).append((key, words))
            if name == 'native_horse_stamina':
                horse = address
    assert horse is not None
    # The external infinite-spurs cheat subtracts zero and still publishes NZCV.
    sites[horse].append((len(table.sets), [0x71000108]))
    for address, choices in sites.items():
        site_effect(mod, mod.lift(address), alternatives(choices, address), address)
    print(f'{version}: {len(sites)} native sites checked, including the overlapping horse cheat')


if __name__ == '__main__':
    if len(sys.argv) != 3:
        raise SystemExit('usage: native_cheats_check.py EXEFS_121 EXEFS_143')
    check('121', Path(sys.argv[1]))
    check('143', Path(sys.argv[2]))
