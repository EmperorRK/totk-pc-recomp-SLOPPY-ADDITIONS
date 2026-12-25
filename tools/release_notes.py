"""Print one release's GitHub release notes from its CHANGELOG.md entry.

    python tools/release_notes.py 1.3.3 > notes.md
    gh release create v1.3.3 --title 1.3.3 --notes-file notes.md ...      (or: gh release edit v1.3.3 --notes-file notes.md)

The changelog is written first and the release notes come from it, so the two cannot say different things. The entry
is the text under "## <version> — <date>" up to the next "## " heading. The release page is short: the entry's
"In short:" line, a highlights list, a link to the full entry in CHANGELOG.md and the install/update footer. Exits 1
when CHANGELOG.md has no entry for that version.

Highlights: an entry starts its changes with a "Highlights:" line followed by a list of 5 to 8 one-line items, printed
as they are (tools/check_release_docs.py requires it for the current release). For older entries without one, the
first MAX_HIGHLIGHTS bullets are used, each cut to its bold lead and first sentence.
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


MAX_HIGHLIGHTS = 8


def anchor(text, version):
    """GitHub's anchor for the entry's heading: lower case, punctuation other than "-" dropped, spaces to "-"."""
    m = re.search(rf'^## ({re.escape(version)}(?=\s|$)[^\n]*)', text, re.M)
    heading = m.group(1).strip().lower() if m else version
    return re.sub(r'[^\w\- ]', '', heading).replace(' ', '-')


def in_short(body):
    m = re.search(r'^\**In short:?\**:?\s*(.+?)(?=\n\s*\n|\Z)', body, re.M | re.S)
    return ' '.join(m.group(1).split()) if m else None


def bullets(text):
    """The top-level "- " items of a Markdown list, each with its wrapped lines joined."""
    items = []
    for line in text.split('\n'):
        if line.startswith('- '):
            items.append(line[2:].strip())
        elif items and line.startswith('  ') and line.strip() and not line.lstrip().startswith(('- ', '* ')):
            items[-1] += ' ' + line.strip()
        elif line.strip() and not line.startswith(' '):
            if items:
                break
    return items


def shorten(item):
    """Keep a bullet's bold lead and its first sentence: "**Name:** what changed." """
    m = re.match(r'(\*\*.+?\*\*\s*)(.*)', item)
    lead, rest = (m.group(1), m.group(2)) if m else ('', item)
    s = re.match(r'(.+?[.!?])(?=\s|$)', rest)
    return lead + (s.group(1) if s else rest)


def highlights(body):
    """Return the entry's highlights list as Markdown lines: its "Highlights:" list, or for older entries without one
    the first MAX_HIGHLIGHTS bullets shortened. tools/check_release_docs.py requires the list for the current release."""
    m = re.search(r'^\**Highlights:?\**:?\s*\n\s*\n?(.*?)(?=\n\s*\n|\Z)', body, re.M | re.S)
    if m:
        return [f'- {item}' for item in bullets(m.group(1))]
    return [f'- {shorten(item)}' for item in bullets(body)[:MAX_HIGHLIGHTS]]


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
    link = f'{REPO}/blob/main/CHANGELOG.md#{anchor(text, version)}'
    items = highlights(body)
    parts = []
    summary = in_short(body)
    if summary:
        parts.append(f'**In short:** {summary}')
    if items:
        parts.append('## Highlights\n\n' + '\n'.join(items))
    parts.append(f'Every change, with details: [the full {version} entry in CHANGELOG.md]({link}).')
    body = '\n\n'.join(parts)
    # The footer names the one download and the two ways to update; README.md "Updating" has the same steps in full.
    # installer/updatecheck.py release_changes cuts the in-game notes at this heading, so a new name goes there too.
    print(f'# {version}\n\n{body}\n\n'
          f'## Install or update\n\n'
          f'Download `SLOPPY-ADDITIONS-{version}-windows.zip`. It installs and updates.\n\n'
          f'- **From the game (already playing):** *F1 › General › Updates* (from 1.9.0 on *F1 › System › General*) downloads only the files that changed '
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
