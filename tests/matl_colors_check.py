"""The material view's colours (runtime/shaders/matl_colors.glsl): one for each kind of runtime/vk_matlayer.h that a surface
can have, and no two so close that the legend cannot tell them apart. Run with python tests/matl_colors_check.py."""
import itertools
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
COLORS = {int(k): tuple(map(float, rgb.split(','))) for k, rgb in re.findall(
    r'^MATL_COLOR\((\d+), ([\d., ]+)\)', (ROOT / 'runtime/shaders/matl_colors.glsl').read_text(encoding='utf-8'), re.M)}
HAIR = int(re.search(r'VK_MATL_KIND_HAIR = (\d+)', (ROOT / 'runtime/vk_matlayer.h').read_text(encoding='utf-8'))[1])


def oklab(c):
    lms = [sum(m * v for m, v in zip(row, c)) ** (1 / 3) for row in (
        (.4122214708, .5363325363, .0514459929), (.2119034982, .6806995451, .1073969566), (.0883024619, .2817188376, .6299787005))]
    return [sum(m * v for m, v in zip(row, lms)) for row in (
        (.2104542553, .7936177850, -.0040720468), (1.9779984951, -2.4285922050, .4505937099), (.0259040371, .7827717662, -.8086757660))]


class Colors(unittest.TestCase):
    def test_every_kind_has_one(self):
        self.assertEqual(sorted(COLORS), list(range(HAIR)))   # hair is no mark, so the view leaves it as it is

    def test_they_are_told_apart(self):
        for a, b in itertools.combinations(COLORS, 2):
            apart = sum((x - y) ** 2 for x, y in zip(oklab(COLORS[a]), oklab(COLORS[b]))) ** 0.5
            self.assertGreater(apart, 0.08, f'kinds {a} and {b}')


if __name__ == '__main__':
    unittest.main()
