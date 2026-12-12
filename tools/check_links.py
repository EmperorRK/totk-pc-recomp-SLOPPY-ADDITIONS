"""Relative links in the repository's Markdown point at files that exist, and their #anchors at headings that exist.

    python tools/check_links.py            # every tracked .md file outside vendored code
    python tools/check_links.py FILE.md ...

Prints one line per broken link and a summary; exits 1 when any link is broken. Web links are not fetched. Anchors are
matched against GitHub's heading slugs (lower case, punctuation dropped, spaces to hyphens, -1, -2 ... for repeats) and
against explicit <a id="..."> / <a name="..."> anchors. CI runs it beside check_content.py.
"""
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
# Upstream copies keep their own links; they are not this repository's documentation.
SKIP = ('tools/vendor/', 'runtime/third_party/', 'refs/')
FENCE = re.compile(r'```.*?```', re.S)


def tracked_markdown():
    out = subprocess.run(['git', 'ls-files', '*.md'], cwd=ROOT, capture_output=True, text=True, check=True).stdout
    return [ROOT / p for p in out.split() if not p.startswith(SKIP)]


def slugs(path, cache={}):
    """The anchors a link may name in this Markdown file."""
    if path not in cache:
        text = FENCE.sub('', path.read_text(encoding='utf-8', errors='replace'))
        found, seen = set(), {}
        for m in re.finditer(r'^#{1,6} +(.+?) *#*$', text, re.M):
            s = m.group(1).strip().lower()
            s = re.sub(r'[^\w\- ]', '', s).replace(' ', '-')
            n = seen.get(s, 0)
            seen[s] = n + 1
            found.add(s if n == 0 else f'{s}-{n}')
        found.update(re.findall(r'<a +(?:name|id)="([^"]+)"', text))
        cache[path] = found
    return cache[path]


def main(argv):
    files = [ROOT / a for a in argv] if argv else tracked_markdown()
    broken = checked = 0
    for f in files:
        text = FENCE.sub('', f.read_text(encoding='utf-8', errors='replace'))
        text = re.sub(r'`[^`\n]*`', '', text)   # code spans are not links
        links = re.findall(r'\]\(([^)\s]+)\)', text) + re.findall(r'^\[[^\]]+\]: +(\S+)', text, re.M)
        links += re.findall(r'<img\b[^>]*?\bsrc="([^"]+)"', text, re.I)
        for link in links:
            if re.match(r'^[a-z][a-z0-9+.-]*:', link, re.I) or link.startswith('//'):
                continue
            checked += 1
            target, _, anchor = link.partition('#')
            dest = f if not target else (f.parent / target).resolve()
            name = f.relative_to(ROOT).as_posix()
            if not dest.exists():
                print(f'{name}: missing file: {link}')
                broken += 1
            elif anchor and dest.is_file() and dest.suffix == '.md' and anchor.lower() not in slugs(dest):
                print(f'{name}: missing anchor: {link}')
                broken += 1
    print(f'check_links: {len(files)} files, {checked} relative links, {broken} broken')
    return 1 if broken else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
