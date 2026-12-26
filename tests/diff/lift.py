"""The translator on the instructions the game has, one at a time, against Unicorn.

Takes different instruction words from the code of each ExeFS module, at least one per kind (all bits but the register
fields) as far as --encodings goes, at the address where the game has them. Their C runs from random registers next to
Unicorn (tests/diff/engine.py). Loads and stores get a base in the scratch buffer; branches have to go to the same place.
Left out: exceptions and system instructions, and the atomic accesses that atomic.py has.

--coverage instead lists every word of the modules that the translator does not know or makes a trap of.

Usage: lift.py [--exefs DIR] [--modules main,sdk,subsdk0] [--encodings N] [--cases K] [--seed S] [--jobs J]
       lift.py --coverage [--exefs DIR]
"""
import sys
from collections import Counter
from pathlib import Path

import numpy as np

from common import ROOT, scratch
from a64 import SIGNATURE, dis, is_atomic, is_exception, is_system, prepare_one, single
from arm64 import Unsupported
from engine import Suite, arguments, compare
from lifter import lift
from nso import Nso

SPACING = 0x8000000     # between the modules; the largest has 60 MB


class Lift(Suite):
    name = 'lift'

    def prepare(self, program, state, pool):
        prepare_one(program.words[0], state, pool)


def text(nso):
    start, size = nso.text
    return np.frombuffer(bytes(nso.image[start:start + size]), dtype='<u4')


def trap_or_unknown(w, pc):
    try:
        ins = lift(w, pc)
    except Unsupported:
        return 'unknown'
    return 'trap' if ins.kind == 'trap' and ins.code.startswith('rt_udf') else None


def coverage(modules):
    for name, nso, base in modules:
        words = text(nso)
        different, first, counts = np.unique(words, return_index=True, return_counts=True)
        found = {}
        for w, i, n in zip(different.tolist(), first.tolist(), counts.tolist()):
            why = trap_or_unknown(w, base + nso.text[0] + 4 * i)
            if why:
                found.setdefault((why, dis(w).split()[0]), []).append(n)
        print(f'{name}: {len(words)} words, {len(different)} different; not translated: {sum(map(sum, found.values()))} '
              f'({sum(map(len, found.values()))} different)')
        for (why, mnemonic), n in sorted(found.items(), key=lambda e: -sum(e[1])):
            print(f'  {why:8} {mnemonic:12} {sum(n):8} times, {len(n):6} different')


def choose(name, nso, base, count, rng, unknown):
    """Programs of up to count words of the module."""
    words = text(nso)
    different, first = np.unique(words, return_index=True)
    order = rng.permutation(len(different))
    _, kinds = np.unique(different[order] & np.uint32(SIGNATURE), return_index=True)
    others = np.setdiff1d(np.arange(len(order)), kinds)
    out = []
    for i in order[np.concatenate([rng.permutation(kinds), others])].tolist():
        if len(out) >= count:
            break
        w, pc = int(different[i]), base + nso.text[0] + 4 * int(first[i])
        if is_exception(w) or is_system(w) or is_atomic(w):
            continue
        try:
            out.append(single(w, pc, lift(w, pc)))
        except Unsupported:
            unknown[dis(w).split()[0]] += 1
    print(f'{name}: {len(words)} words, {len(different)} different of {len(kinds)} kinds; {len(out)} taken')
    return out


def main():
    ap = arguments(__doc__, cases=6)
    ap.add_argument('--exefs', type=Path, default=ROOT / 'build/extracted/v121/exefs')
    ap.add_argument('--modules', default='main,sdk,subsdk0')
    ap.add_argument('--encodings', type=int, default=20000, help='per module')
    ap.add_argument('--coverage', action='store_true')
    args = ap.parse_args()
    modules = [(name, Nso(str(args.exefs / name)), 0x7000000000 + n * SPACING) for n, name in enumerate(args.modules.split(','))]
    if args.coverage:
        coverage(modules)
        return 0
    rng, unknown, programs, images = np.random.default_rng(args.seed), Counter(), [], []
    with scratch('lift-images') as folder:
        for name, nso, base in modules:
            image = Path(folder) / f'{name}.img'
            image.write_bytes(bytes(nso.image))
            images.append((base, image))
            programs += choose(name, nso, base, args.encodings, rng, unknown)
        if unknown:
            print('not known to the translator:', dict(unknown.most_common()))
        rng.shuffle(programs)
        return compare(Lift(images), programs, args)


if __name__ == '__main__':
    sys.exit(main())
