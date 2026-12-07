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
    # The footer says which of the two downloads to take; README.md "Updating" has the same steps in full.
    print(f'# SLOPPY ADDITIONS {version}\n\n{body}\n\n'
          f'## Which download?\n\n'
          f'- **Already playing an earlier release:** take `SLOPPY-ADDITIONS-{version}-update-windows.zip`, unpack it '
          f'into your **setup folder** (the one with `TotK-Setup.exe`, not the one with `totk.exe`), start '
          f'`TotK-Setup.exe` from there and press *Start*. If the setup says the folder holds other tools, use the '
          f'full download instead; your install has not been touched at that point.\n'
          f'- **New install, or the quick update was refused:** take `SLOPPY-ADDITIONS-{version}-windows.zip`, unpack '
          f'it into a new folder and run its `TotK-Setup.exe` ([README]({REPO}#installing)); pick your existing '
          f'install folder to update it.\n\n'
          f'Saves, settings and mods are kept either way ([updating]({REPO}#updating)). '
          f'All releases: [CHANGELOG.md]({REPO}/blob/main/CHANGELOG.md).')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
