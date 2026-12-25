"""installer/core/buildparts.py: the language in totk.ini, the file hash, and texts for every part and reason.

    python tests/setup_core_build_test.py
"""
import json
import re
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer.core import buildparts, gameparts, gamefiles  # noqa: E402

TEXT = json.loads((ROOT / 'installer/core/text/en.json').read_text(encoding='utf-8'))


class BuildTest(unittest.TestCase):
    def test_language(self):
        example = (ROOT / 'totk.ini.example').read_text(encoding='utf-8')
        new = buildparts.with_language(example, 'ja-JP')
        changed = [(a, b) for a, b in zip(example.splitlines(), new.splitlines()) if a != b]
        self.assertEqual(changed, [('# locale = en-US', 'locale = ja-JP'), ('# lang = en-US', 'lang = ja-JP')])
        self.assertEqual(buildparts.with_language(new, 'ja-JP'), new)
        self.assertEqual(buildparts.with_language('[a]\r\nlang = x\r\n[language]\r\nlang = de\r\nlang = fr\r\nz = 1\r\n', 'nl-NL'),
                         '[a]\r\nlang = x\r\n[language]\r\nlang = nl-NL\r\nz = 1\r\nlocale = nl-NL\r\n')
        self.assertEqual(buildparts.with_language('a = 1', 'nl-NL'), 'a = 1\n[language]\nlang = nl-NL\nlocale = nl-NL\n')

    def test_hash_follows_content_not_place(self):
        with tempfile.TemporaryDirectory() as tmp:
            for name, text in (('one', 'x'), ('two', 'x'), ('three', 'y')):
                folder = Path(tmp, name, 'kit')
                folder.mkdir(parents=True)
                (folder / 'a').write_text(text)
            one, two, three = (buildparts.digest(Path(tmp, name, 'kit')) for name in ('one', 'two', 'three'))
        self.assertEqual(one, two)
        self.assertNotEqual(one, three)

    def test_texts(self):
        parts = [*buildparts.ALL, gameparts.Code, gameparts.Data]
        self.assertEqual([p.name for p in parts if 'part_' + p.name not in TEXT], [])
        code = ''.join(p.read_text(encoding='utf-8') for p in (ROOT / 'installer/core').glob('*.py'))
        reasons = {*gamefiles.REASONS, *re.findall(r"Failed\('(\w+)'", code), *re.findall(r"'reason': '(\w+)'", code)}
        self.assertEqual([r for r in reasons if 'bad_' + r not in TEXT], [])

    def test_this_pc_has_a_level(self):
        self.assertIn(buildparts.cpu_level(), ('v2', 'v3'))


if __name__ == '__main__':
    unittest.main()
