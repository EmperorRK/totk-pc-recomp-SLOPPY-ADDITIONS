"""Print one release's section of CHANGELOG.md, to start its GitHub release notes from.

    python tools/release_notes.py 1.3.3 > notes.md
    gh release create v1.3.3 --notes-file notes.md ...      (or: gh release edit v1.3.3 --notes-file notes.md)

The changelog is written first and the release notes come from it, so the two cannot say different things. The section
is the text under "## <version> — <date>" up to the next "## " heading; the output adds a title line and a link to the
whole changelog. Exits 1 when CHANGELOG.md has no section for that version.

A release's own section is often a single fix, so a release page alone would hide what the port can do. When
CHANGELOG.md has a "## Current features" section and the version is 1.3.6 or newer, the notes repeat that
feature list after the release's own changes.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
REPO = 'https://github.com/EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS'


def section(text, version):
    m = re.search(rf'^## {re.escape(version)}(?=\s|$)[^\n]*\n(.*?)(?=^## |\Z)', text, re.M | re.S)
    return m.group(1).strip() if m else None


def version_key(version):
    return tuple(int(part) for part in version.split('.'))


def highlights(text, version):
    """Return (base, body) of the "Current features" section for releases that include the feature list."""
    base = '1.3.6'
    m = re.search(r'^## Current features\n(.*?)(?=^## |\Z)', text, re.M | re.S)
    if not m or version_key(version) < version_key(base):
        return None
    # The section's first paragraph explains the section to changelog readers; the release page needs only the list.
    body = m.group(1).strip()
    paragraphs = body.split('\n\n', 1)
    return base, (paragraphs[1] if len(paragraphs) > 1 and not paragraphs[0].startswith('- ') else body)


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
    # The footer names the one download and the two ways to update; README.md "Updating" has the same steps in full.
    # installer/updatecheck.py release_changes cuts the in-game notes at this heading, so a new name goes there too.
    print(f'# SLOPPY ADDITIONS {version}\n\n{body}\n\n'
          f'## Install or update\n\n'
          f'Download `SLOPPY-ADDITIONS-{version}-windows.zip`. It installs and updates.\n\n'
          f'- **From the game (already playing):** *F1 › General › Updates* downloads only the files that changed '
          f'and installs them; *What\'s new* there lists the changes of every release you skipped.\n'
          f'- **With the download:** unpack it into a new folder, run its `TotK-Setup.exe` '
          f'([README]({REPO}#installing)) and pick your existing install folder to update it, or a new one.\n\n'
          f'On 1.3.7 or earlier the in-game update asks for the full setup: use the download once. '
          f'Saves, settings and mods are kept ([updating]({REPO}#updating)). '
          f'All releases: [CHANGELOG.md]({REPO}/blob/main/CHANGELOG.md).\n\n'
          f'**Linux (experimental, untested):** `SLOPPY-ADDITIONS-{version}-linux-x86_64.AppImage`. In-game updates, '
          f'FSR 4, the DLSS download and AMD GPU readings do not work there; to update, run the new AppImage on your '
          f'install folder. Details and requirements: [Linux (experimental)]({REPO}#linux-experimental).')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
