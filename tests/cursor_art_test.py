"""The mouse pointer that runtime/cursor_art.c paints, looked at as a player sees it.

    python tests/cursor_art_test.py --cc path/to/clang

For the sizes a screen may ask for:
- the point that clicks is where the arrow's tip is, and nothing solid lies above or to the left of it
- the arrow is in one piece, has a dark edge all the way round, gold inside, and one turquoise gem in the gold
- its two halves mirror each other; outside is only a black shadow, thin, soft, and on the lower right
- it looks the same at every size: a big one made smaller is the small one
- the program writes its own pixels and no others, and the picture does not depend on what the stack held before
"""
import argparse
import math
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SIZES = [16, 20, 24, 32, 40, 48, 64, 80, 96, 128, 160, 192, 256]
LARGE = 128        # from here on the parts of the picture are looked at; a smaller one is compared with one twice its size
PROGRAM = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "input_wsys.h"
int main(int argc, char **argv) {
    FILE *to = fopen(argv[1], "wb");
    for (int i = 2; i < argc; i++) {
        int size = atoi(argv[i]), n = size * size + 128, hot = -1;   // 64 words of nobody's on either side
        uint32_t *words = malloc(n * sizeof *words);
        for (int k = 0; k < n; k++) words[k] = 0xA5000000u + (uint32_t)k;
        cursor_art(words + 64, size, &hot);
        fwrite(&hot, 4, 1, to), fwrite(words, 4, (size_t)n, to);
        free(words);
    }
    return fclose(to);
}
'''


def build_and_paint(cc, folder, before):
    """The words of all sizes when the stack holds before: 'zero' or 'pattern'."""
    exe, out = folder / f'{before}.exe', folder / before
    (folder / 'paint.c').write_text(PROGRAM, encoding='utf-8')
    subprocess.run([cc, '-O2', '-march=x86-64-v3', '-Wall', '-Wextra', '-Werror', f'-ftrivial-auto-var-init={before}',
                    '-I', str(ROOT / 'runtime'), str(folder / 'paint.c'), str(ROOT / 'runtime/cursor_art.c'), '-lm',
                    '-o', str(exe)], check=True)
    subprocess.run([str(exe), str(out), *map(str, SIZES)], check=True)
    data, pictures = out.read_bytes(), {}
    for size in SIZES:
        n = size * size + 128
        hot, *words = struct.unpack_from(f'<i{n}I', data)
        data = data[4 + 4 * n:]
        rest = [(k, w) for k, w in enumerate(words) if (k < 64 or k >= n - 64) and w != 0xA5000000 + k]
        assert not rest, f'size {size}: writes outside its picture'
        pictures[size] = hot, words[64:-64]
    return pictures


def split(word):
    """(cover, red, green, blue), each 0..255"""
    return word >> 24, word >> 16 & 255, word >> 8 & 255, word & 255


def kind(pixel):
    """What a player would call this pixel."""
    a, r, g, b = pixel
    if a < 8:
        return ' '
    if a < 250:
        return '.'                    # soft: shadow, or the rim of the arrow
    if r < 90 and g < 70 and b < 50:
        return '#'                    # the dark edge
    if g > r + 25 and b > r + 25:
        return 'o'                    # turquoise
    if r > g > b and r > 150:
        return '+'                    # gold
    return '?'                        # where two of them meet


def pieces(spots):
    """The connected groups of a set of places, big ones first."""
    left, found = set(spots), []
    while left:
        group, todo = set(), [left.pop()]
        while todo:
            x, y = todo.pop()
            group.add((x, y))
            for near in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                if near in left:
                    left.remove(near)
                    todo.append(near)
        found.append(group)
    return sorted(found, key=len, reverse=True)


def look(size, hot, words):
    """What is wrong with one picture."""
    at = {(i % size, i // size): split(w) for i, w in enumerate(words)}
    what = {p: kind(v) for p, v in at.items()}
    solid = {p for p, k in what.items() if k in '#o+?'}
    wrong = []

    def must(true, text):
        if not true:
            wrong.append(f'size {size}: {text}')

    unit = size / 32
    must(0 <= hot < size, f'the point that clicks is {hot}')
    if not solid or not 0 <= hot < size:
        return wrong + [f'size {size}: no arrow']
    reach = range(hot, hot + size // 16 + 2)
    # The tip
    must(max(at[x, y][0] for x in reach for y in reach) > 200, 'the point that clicks does not lie on the tip')
    must(all(v[0] < 8 for (x, y), v in at.items() if x < hot or y < hot), 'something lies before the tip')
    must(all(at[k, size - 1][0] == 0 and at[size - 1, k][0] == 0 for k in range(size)), 'the picture is cut off')
    if size < LARGE:
        return wrong
    must(.6 * size < max(x for x, _ in solid) < .85 * size, 'the arrow does not fill its square')
    corner = min(min(p) for p in solid)
    must(hot - 1 <= corner <= hot + .5 * unit + 1, f'the arrow begins at {corner}, the point that clicks is {hot}')
    must(max(x for x, y in solid if x == y) < 16 * unit, 'the arrow has no notch at its back')
    # One arrow, dark all round, gold inside, one gem
    must(len(pieces(solid)[0]) > .99 * len(solid), 'the arrow is in several pieces')
    shell = {(x, y) for x, y in solid if any(what.get((x + i, y + j), ' ') in ' .' for i in (-1, 0, 1) for j in (-1, 0, 1))}
    dark = sum(what[p] == '#' for p in shell) / len(shell)
    must(dark > .97, f'only {dark:.0%} of the outline is dark')
    count = {k: sum(v == k for v in what.values()) / unit ** 2 for k in '#o+?.'}
    gold, gem = (pieces(p for p, k in what.items() if k == c) for c in '+o')
    must(count['+'] > 40, 'too little gold')
    must(len(gem) == 1 and 5 < count['o'] < 20, f'the gem: {len(gem)} pieces, {count["o"]:.0f} units')
    if gem:
        x, y = (sum(p[i] for p in gem[0]) / len(gem[0]) / unit for i in (0, 1))
        must(abs(x - y) < 1.2 and 8 < x < 13, f'the gem lies at {x:.1f}, {y:.1f}')
        must(not any(what[near] in ' .' for x, y in gem[0] for near in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1))),
             'the gem sticks out')
        shine = [sum(sum(at[p][1:]) for p in some) / len(some) for some in
                 (sorted(gem[0], key=sum)[:len(gem[0]) // 4], sorted(gem[0], key=sum)[-(len(gem[0]) // 4):])]
        must(shine[0] > shine[1] + 60, 'the gem has no light at its top left')
    if gold:
        tone = [sum(at[p][3] for p in some) / len(some) for some in
                (sorted(gold[0], key=sum)[:len(gold[0]) // 5], sorted(gold[0], key=sum)[-(len(gold[0]) // 5):])]
        must(tone[0] > tone[1] + 30, 'the gold is not paler at the tip')
    # The line of light: gold beside the edge is brighter than gold further in, equally far from the tip
    if gold and size == LARGE:
        edge = [p for p, k in what.items() if k == '#']
        deep = {p: min(math.dist(p, e) for e in edge) / unit for p in gold[0]}
        lit = dull = 0
        for (x, y), d in deep.items():
            within = [q for q in ((x + k, y - k) for k in range(-size, size)) if deep.get(q, 0) > 1.6] if .5 <= d <= .9 else []
            if within:
                lit += sum(at[x, y][1:])
                dull += sum(sum(at[q][1:]) for q in within) / len(within)
        must(lit > dull * 1.05 > 0, 'no line of light along the edge')
    # The rim where no shadow lies: thinner, but as dark as the edge itself. A darkened one gives a dirty seam
    dyes = [at[p][1:] for p in solid if what[p] == '#']
    dye = max(set(dyes), key=dyes.count)
    rim = [v for (x, y), v in at.items() if 8 <= v[0] < 250 and (x + 1, y + 1) in solid
           and not any((x - k, y - k) in solid for k in range(size))]
    must(rim and all(abs(a - b) <= 2 for v in rim for a, b in zip(v[1:], dye)), 'the rim has another colour than the edge')
    # The mirror: x and y change places
    lopsided = [p for p in solid if what[p] in '#+' and (p[1], p[0]) not in solid]
    must(len(lopsided) <= .02 * len(solid), 'the halves of the arrow differ')
    # The shadow: only outside, black, thin, towards the lower right
    soft = {p: v for p, v in at.items() if 0 < v[0] < 120 and not any(
        (p[0] + i, p[1] + j) in solid for i in range(-2, 3) for j in range(-2, 3))}
    if not soft:
        return wrong + [f'size {size}: no shadow']
    must(sum(max(v[1:]) > 0 for v in soft.values()) < .03 * len(soft), 'the shadow has a colour')
    must(all(v[0] <= 100 for v in soft.values()), 'the shadow is too strong')
    must(any(v[0] >= 90 for v in soft.values()), 'the shadow is too weak')
    fading = sum(10 < v[0] < 85 for v in soft.values()) / len(soft)
    must(fading > .25, f'the shadow is hard: only {fading:.0%} of it fades')
    cast = sum(any((x - k, y - k) in solid for k in range(1, int(3 * unit))) for x, y in soft) / len(soft)
    must(cast > .85, f'only {cast:.0%} of the shadow falls to the lower right')
    return wrong


def shrink(size, words):
    """The picture at half the size, colours weighted with what they cover."""
    out = []
    for y in range(0, size, 2):
        for x in range(0, size, 2):
            four = [split(words[(y + j) * size + x + i]) for i in (0, 1) for j in (0, 1)]
            cover = sum(p[0] for p in four)
            out.append((cover / 4, *(sum(p[0] * p[c] for p in four) / max(cover, 1) for c in (1, 2, 3))))
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--cc', default=shutil.which('clang') or r'C:\msys64\ucrt64\bin\clang.exe')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='totk-cursor-') as temp:
        zero, pattern = (build_and_paint(args.cc, Path(temp), before) for before in ('zero', 'pattern'))
    wrong = [f'size {s}: the picture depends on what the stack held' for s in SIZES if zero[s] != pattern[s]]
    for size in SIZES:
        wrong += look(size, *zero[size])
        if 2 * size in SIZES:
            small, big = [split(w) for w in zero[size][1]], shrink(2 * size, zero[2 * size][1])
            off = sum(abs(a[0] - b[0]) + a[0] / 255 * sum(abs(i - j) for i, j in zip(a[1:], b[1:]))
                      for a, b in zip(small, big)) / size ** 2
            if off > 4:
                wrong.append(f'size {size}: differs from size {2 * size} made smaller by {off:.1f}')
    print('\n'.join(wrong))
    print(f'the pointer at {len(SIZES)} sizes: {len(wrong)} things wrong')
    raise SystemExit(bool(wrong))


if __name__ == '__main__':
    main()
