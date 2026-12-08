"""Print one release's section of CHANGELOG.md, to start its GitHub release notes from.

    python tools/release_notes.py 1.3.3 > notes.md
    gh release create v1.3.3 --notes-file notes.md ...      (or: gh release edit v1.3.3 --notes-file notes.md)

The changelog is written first and the release notes come from it, so the two cannot say different things. The section
is the text under "## <version> — <date>" up to the next "## " heading; the output adds a title line and a link to the
whole changelog. Exits 1 when CHANGELOG.md has no section for that version.

A release's own section is often a single fix, so a release page alone would hide what the port can do. When
CHANGELOG.md has a "## Features in <base> and later" section and the version is <base> or newer, the notes repeat that
feature list after the release's own changes.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = 'https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS'


def section(text, version):
    m = re.search(rf'^## {re.escape(version)}\b[^\n]*\n(.*?)(?=^## |\Z)', text, re.M | re.S)
    return m.group(1).strip() if m else None


def version_key(version):
    return tuple(int(part) for part in version.split('.'))


def highlights(text, version):
    """Return (base, body) of the "Features in <base> and later" section when the version is base or newer."""
    m = re.search(r'^## Features in (\S+) and later[^\n]*\n(.*?)(?=^## |\Z)', text, re.M | re.S)
    if not m or version_key(version) < version_key(m.group(1)):
        return None
    # The section's first paragraph explains the section to changelog readers; the release page needs only the list.
    body = m.group(2).strip()
    paragraphs = body.split('\n\n', 1)
    return m.group(1), (paragraphs[1] if len(paragraphs) > 1 and not paragraphs[0].startswith('- ') else body)


def main(argv):
    if len(argv) != 1:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    version = argv[0].lstrip('v')
    # The changelog has non-ASCII text (dashes, arrows); a Windows console or a redirect would otherwise use cp1252.
    sys.stdout.reconfigure(encoding='utf-8')
    text = (ROOT / 'CHANGELOG.md').read_text(encoding='utf-8')
    body = section(text, version)
    if body is None:
        print(f'release_notes: CHANGELOG.md has no "## {version}" section', file=sys.stderr)
        return 1
    line = highlights(text, version)
    if line:
        body += f'\n\n## Everything this release includes\n\n{line[1]}'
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
