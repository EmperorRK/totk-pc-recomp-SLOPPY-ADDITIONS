"""Check the player guide, menu coverage and generated GitHub release body without game files."""
import re
import subprocess
import sys
from pathlib import Path

import menu_map
import release_notes

ROOT = Path(__file__).resolve().parents[1]


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


def main():
    errors = []
    version = read("VERSION").strip()
    changelog = read("CHANGELOG.md")
    first = re.search(r"^## (\d+(?:\.\d+)+) — ", changelog, re.M)
    if not first or first[1] != version:
        errors.append("The newest dated changelog entry must match VERSION.")
    title = f"What's in {version}"
    anchor = "#whats-in-" + version.replace(".", "")
    if f"## {title}" not in read("README.md").splitlines():
        errors.append(f"README.md needs a heading for {title}.")
    for path in ("README.md", "docs/README.md"):
        if not re.search(rf"\[{re.escape(title)}\]\([^)]*{anchor}\)", read(path)):
            errors.append(f"{path} needs a link to {anchor}.")

    body = subprocess.check_output(
        [sys.executable, "tools/release_notes.py", version], cwd=ROOT, encoding="utf-8")
    changes = release_notes.section(changelog, version) or ""
    summary = release_notes.in_short(changes)
    if not summary:
        errors.append(f"The {version} changelog entry needs an In short: line.")
    elif len(summary.split()) > 25:
        errors.append(f"The {version} In short: line has {len(summary.split())} words; keep it to one sentence of 25 or less.")
    if not re.search(r"^\**Highlights:?\**:?\s*$", changes, re.M):
        errors.append(f"The {version} changelog entry needs a Highlights: list of 5 to 8 one-line items.")
    elif f"**In short:** {summary}" not in body:
        errors.append("The release body must carry the entry's In short: line.")
    if f"SLOPPY-ADDITIONS-{version}-windows.zip" not in body:
        errors.append("The release body must name the installer.")
    items = re.findall(r"^- ", body.split("## Install or update")[0], re.M)
    if not re.search(r"^## Highlights\n\n- ", body, re.M) or not 5 <= len(items) <= release_notes.MAX_HIGHLIGHTS:
        errors.append(f"The release body needs 5 to {release_notes.MAX_HIGHLIGHTS} highlights.")
    if f"CHANGELOG.md#{release_notes.anchor(changelog, version)})" not in body:
        errors.append("The release body must link to the full changelog entry.")
    # installer/updatecheck.py release_changes cuts the in-game "What's new" text at this heading.
    if not re.search(r"^## Install or update$", body, re.M):
        errors.append("The release body lost the Install or update heading the in-game notes cut at.")

    gallery = read("docs/settings-gallery.md")
    defaults = menu_map.defaults()
    labels = menu_map.english_labels()
    pages = [page for _, tab_pages in menu_map.pages_of(menu_map.MENU.read_text(encoding="utf-8")) for page in tab_pages]
    for page, items, _ in pages:
        slug = menu_map.slug(menu_map.menu_label(labels, page))
        image = f"images/tabs/{slug}.png"
        if not (ROOT / "docs" / image).is_file() or f"]({image})" not in gallery:
            errors.append(f"Missing gallery screenshot for {slug}.")
        for item in items:
            if item[0] == "row":
                key = item[1].removeprefix("TOTK_").lower()
                # A `# key =` line with no value documents an empty default (menu_font: empty is the built-in font)
                if key not in defaults:
                    errors.append(f"{slug}: missing documented default for {key}")
    for error in errors:
        print(error, file=sys.stderr)
    if not errors:
        print(f"Release {version}, gallery and menu defaults verified.")
    return int(bool(errors))


if __name__ == "__main__":
    sys.exit(main())
