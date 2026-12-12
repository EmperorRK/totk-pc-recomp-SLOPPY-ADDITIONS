"""Whether a newer release of this fork exists on GitHub.

The setup window asks the GitHub releases API once, in the background, and shows a link to the release page when the
latest tag is newer than this release. Nothing depends on the answer: no network, a rate limit, a proxy or a broken
answer is ignored, and the setup runs exactly as before. The request is small and goes out only once per window.

The repository is the fork's, as recomplauncher.json and the README name it. The response's `tag_name` is the release
tag (`v1.3.6`); `html_url` opens its release page, whose assets include the small update download. Only the numeric
version is compared, so `1.3.5-custom+b2bd0848` is the same release as tag `v1.3.5`.

Under RecompLauncher (RECOMPLAUNCHER=1) nothing here is asked: the launcher installs every release itself and keeps
track of the version it installed, so the setup window and the game leave updates to it (launcher_managed).

The in-game update also asks for the list of releases (release_list) and keeps the changes of every release newer
than the installed one (notes_since), so a player who skipped releases reads all of them, not only the latest's. The
list is optional: without it the update goes on without notes.

Standard library only (the release's Python carries no HTTP library beyond urllib).
"""
import http.client
import json
import os
import re
import urllib.request

REPO = 'EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS'
LATEST_URL = 'https://api.github.com/repos/' + REPO + '/releases/latest'
LIST_URL = 'https://api.github.com/repos/' + REPO + '/releases?per_page=30'
RELEASES_URL = 'https://github.com/' + REPO + '/releases/latest'
TIMEOUT = 4.0
VERSION = re.compile(r'\d+(?:\.\d+)*')


def launcher_managed(environ=os.environ):
    """Whether RecompLauncher started this program: it sets RECOMPLAUNCHER=1 for the game and its setup step and
    installs every release of this fork itself, so an update from here would replace files under it."""
    return environ.get('RECOMPLAUNCHER') == '1'


def version_tuple(text):
    """The numeric version in a release string: 'v1.3.6' and '1.3.5-custom+b2bd0848' give (1, 3, 6) and (1, 3, 5)."""
    match = VERSION.search(str(text or ''))
    return tuple(int(part) for part in match.group(0).split('.')) if match else ()


def newer(local, remote):
    """Whether remote names a later version than local. An unreadable version is never 'newer'."""
    local, remote = version_tuple(local), version_tuple(remote)
    return bool(local and remote) and remote > local


def api_answer(url, timeout=TIMEOUT, opener=urllib.request.urlopen, limit=1 << 20):
    request = urllib.request.Request(url, headers={'Accept': 'application/vnd.github+json', 'User-Agent': 'TotK-Setup'})
    with opener(request, timeout=timeout) as response:
        return json.loads(response.read(limit).decode('utf-8'))


def latest_answer(timeout=TIMEOUT, opener=urllib.request.urlopen):
    """The GitHub API's record of the latest release, as it answered (a dict; its assets list the downloads)."""
    release = api_answer(LATEST_URL, timeout, opener)
    if not isinstance(release, dict):
        raise ValueError('the release answer is not an object')
    return release


def release_list(timeout=TIMEOUT, opener=urllib.request.urlopen):
    """The 30 newest releases as GitHub lists them (dicts with tag_name, published_at, body), or [] when the list
    could not be read: the notes are a courtesy, never a reason for an update to fail."""
    try:
        answer = api_answer(LIST_URL, timeout, opener, limit=4 << 20)
    except (OSError, ValueError, http.client.HTTPException, AttributeError):
        return []
    return [r for r in answer if isinstance(r, dict)] if isinstance(answer, list) else []


# A release page (tools/release_notes.py) is the release's CHANGELOG.md section followed by the same feature list and
# download advice on every release: only the section is this release's own.
_SHARED = re.compile(r'^## (?:Everything this release includes|Install or update|Which download\?)', re.M)
_DETAILS = re.compile(r'<details>.*?</details>', re.S | re.I)
_LINK = re.compile(r'\[([^\]]*)\]\([^)]*\)')
_ITEM = re.compile(r'(?:[-*] |\d+\. )')   # a list item starts a line of its own
_EMPHASIS = re.compile(r'(?<![\w*])\*([^*\s][^*\n]*?)\*(?![\w*])')   # *F1 › General*, not a "- " or "* " item


def release_changes(body):
    """A release page's own changes as plain text for the game's menu: the title, the repeated sections and the
    developer detail (<details> blocks) dropped, Markdown marks and links reduced to their text, and the lines the
    changelog wraps at 120 columns joined again so the menu wraps them to its own width."""
    text = str(body or '').replace('\r\n', '\n')
    cut = _SHARED.search(text)
    if cut:
        text = text[:cut.start()]
    text = _DETAILS.sub('', text)
    text = _LINK.sub(r'\1', text)
    text = text.replace('**', '').replace('`', '').replace('&gt;', '>').replace('&lt;', '<').replace('&amp;', '&')
    text = text.replace('›', '>')   # "F1 › General": the menu font may lack the arrow
    out = []
    for line in text.split('\n'):
        line = line.strip()
        if line.startswith('# '):
            continue   # the page title: the menu names the version itself
        if line.startswith('#'):
            line = line.lstrip('#').strip()
            out += ['', line, ''] if line else []
        elif not line:
            out.append('')
        elif out and out[-1] and not _ITEM.match(line):
            out[-1] += ' ' + line   # a wrapped line continues the paragraph or list item above it
        else:
            out.append('- ' + line[2:] if line.startswith('* ') else line)
    # Emphasis last: the changelog's wrap can split a *...* pair over two lines, which are one line only now.
    text = _EMPHASIS.sub(r'\1', '\n'.join(out))
    return re.sub(r'\n{3,}', '\n\n', text).strip()


def notes_since(releases, local, latest):
    """The changes of every published release newer than local and no newer than latest, newest first:
    [(version, date 'YYYY-MM-DD', text)]. Drafts and pre-releases are left out, as GitHub's latest release does."""
    top = version_tuple(latest)
    found = {}
    for r in releases:
        if r.get('draft') or r.get('prerelease'):
            continue
        version = str(r.get('tag_name') or '').lstrip('vV')
        number = version_tuple(version)
        if not number or not newer(local, version) or (top and number > top) or number in found:
            continue
        text = release_changes(r.get('body'))
        if text:
            found[number] = (version, str(r.get('published_at') or '')[:10], text)
    return [found[k] for k in sorted(found, reverse=True)]


def latest_release(timeout=TIMEOUT, opener=urllib.request.urlopen):
    """The latest release's version, tag and release page from the GitHub API."""
    release = latest_answer(timeout, opener)
    tag = str(release.get('tag_name') or '')
    return {'version': tag.lstrip('vV'), 'tag': tag, 'url': release.get('html_url') or RELEASES_URL}


def available(local, timeout=TIMEOUT, opener=urllib.request.urlopen):
    """The newer release's record, or None when this release is current or the answer could not be read."""
    try:
        found = latest_release(timeout, opener)
    except (OSError, ValueError, http.client.HTTPException, AttributeError):
        return None
    return found if newer(local, found['version']) else None
