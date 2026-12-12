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
    changes = release_notes.section(changelog, version)
    if not changes or changes not in body or f"SLOPPY-ADDITIONS-{version}-windows.zip" not in body:
        errors.append("Release notes must include the exact release entry and installer name.")
    if not re.search(r"^## Everything this release includes\n\n- ", body, re.M):
        errors.append("The release body is missing the current feature list.")

    gallery = read("docs/settings-gallery.md")
    defaults = menu_map.defaults()
    labels = menu_map.english_labels()
    for tab, items in menu_map.tabs(menu_map.MENU.read_text(encoding="utf-8")):
        slug = menu_map.slug(menu_map.menu_label(labels, tab))
        image = f"images/tabs/{slug}.png"
        if not (ROOT / "docs" / image).is_file() or f"]({image})" not in gallery:
            errors.append(f"Missing gallery screenshot for {slug}.")
        for item in items:
            if item[0] == "row":
                key = item[1].removeprefix("TOTK_").lower()
                if not defaults.get(key):
                    errors.append(f"{slug}: missing documented default for {key}")
    for error in errors:
        print(error, file=sys.stderr)
    if not errors:
        print(f"Release {version}, gallery and menu defaults verified.")
    return int(bool(errors))


if __name__ == "__main__":
    sys.exit(main())
