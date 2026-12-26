"""The larger Dream Home's patch sites (recomp/patches-v*.txt, set dream_home) and runtime/dream_home.c agree: every
host call has a function at its place of the patch page, every function is called, and both versions have the same
kinds of sites. The game data's write queue for Vector3 arrays takes what a full house stores in one frame: the game
stops itself when a queue is full. Needs no game files.
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PAGES = {'121': 0x472b000, '143': 0x3adf000}
# host functions only one version's code needs (its compiler kept the loop in other registers or inline)
ONLY = {'121': {'step23', 'step25', 'off26_20', 'off28', 'next8_20', 'next8_21', 'next8_22', 'next8_24'},
        '143': {'count_inline', 'step24', 'off25_20', 'off26', 'next21', 'next22', 'next23', 'next24'}}

source = (ROOT / 'runtime/dream_home.c').read_text(encoding='utf-8')
ROOMS = int(re.search(r'define HOUSE_ROOMS (\d+)', (ROOT / 'runtime/house_schema.h').read_text(encoding='utf-8')).group(1))
hosts = {int(at, 16): name for at, name in re.findall(r'\bX\(([0-9a-f]{3}), (\w+)\)', source)}
assert len(hosts) == 39 and len(set(hosts.values())) == 39 and sorted(hosts) == list(range(0x400, 0x670, 0x10))
for version, page in PAGES.items():
    lines = (ROOT / f'recomp/patches-v{version}.txt').read_text(encoding='utf-8').splitlines()
    sets = [line.split()[1] for line in lines if line.startswith('set ')]
    assert sets.count('dream_home') == 1 and 'set dream_home TOTK_DREAM_HOME 0' in lines
    sites = [line.split('#')[0].split() for line in lines if line.startswith('site ')]
    ours = [s for s in sites if s[1] == 'dream_home']
    places = [s[3] for s in ours]
    assert len(set(places)) == len(places)
    shared = set(places) & {s[3] for s in sites if s[1] != 'dream_home' and s[2] == 'main'}
    assert not shared, f'{version}: other sets patch {sorted(shared)}'
    calls = {int(word.split('+')[1], 16) - page for s in ours for word in s[5:] if word.startswith('@call:main+')}
    others = {int(word.split('+')[1], 16) - page for s in sites if s[1] != 'dream_home'
              for word in s[5:] if word.startswith('@call:main+')}
    assert not others & set(hosts), f'{version}: another set calls into this part of the page'
    # movk x9, #n, lsl #32: the queue's size, in the game's own setup of its game data module. Talking to the shopkeeper
    # and leaving with "I'm done" stores a position and three rotation rows of every room; the rest is for the game.
    queue = [s for s in ours if s[4] == 'f2c01009']
    assert len(queue) == 1 and len(queue[0]) == 6, f'{version}: no site for the queue of Vector3 arrays'
    word = int(queue[0][5], 16)
    assert word & 0xffe0001f == 0xf2c00009 and (word >> 5 & 0xffff) >= 4 * ROOMS + 128, f'{version}: the queue is too short'
    skipped = set().union(*(v for k, v in ONLY.items() if k != version))
    assert {hosts[c] for c in calls} == set(hosts.values()) - skipped, version
    print(f'1.{version[1]}.{version[2]}: {len(ours)} sites, {len(calls)} host functions')
