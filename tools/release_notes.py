"""Print one release's section of CHANGELOG.md, to start its GitHub release notes from.

    python tools/release_notes.py 1.3.3 > notes.md
    gh release create v1.3.3 --notes-file notes.md ...      (or: gh release edit v1.3.3 --notes-file notes.md)

The changelog is written first and the release notes come from it, so the two cannot say different things. The section
is the text under "## <version> — <date>" up to the next "## " heading; the output adds a title line and a link to the
whole changelog. Exits 1 when CHANGELOG.md has no section for that version.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = 'https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS'


def section(text, version):
    m = re.search(rf'^## {re.escape(version)}\b[^\n]*\n(.*?)(?=^## |\Z)', text, re.M | re.S)
    return m.group(1).strip() if m else None


def main(argv):
    if len(argv) != 1:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    version = argv[0].lstrip('v')
    body = section((ROOT / 'CHANGELOG.md').read_text(encoding='utf-8'), version)
    if body is None:
        print(f'release_notes: CHANGELOG.md has no "## {version}" section', file=sys.stderr)
        return 1
    print(f'# SLOPPY ADDITIONS {version}\n\n{body}\n\nInstall or update: run the setup in '
          f'SLOPPY-ADDITIONS-{version}-windows.zip ([README]({REPO}#installing)); saves, settings and mods are kept. '
          f'Already set up? When the release page offers SLOPPY-ADDITIONS-{version}-update-windows.zip, unpack it '
          f'into your existing setup folder and download only what changed. '
          f'All releases: [CHANGELOG.md]({REPO}/blob/main/CHANGELOG.md).')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
