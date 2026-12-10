"""Whether a newer release of this fork exists on GitHub.

The setup window asks the GitHub releases API once, in the background, and shows a link to the release page when the
latest tag is newer than this release. Nothing depends on the answer: no network, a rate limit, a proxy or a broken
answer is ignored, and the setup runs exactly as before. The request is small and goes out only once per window.

The repository is the fork's, as recomplauncher.json and the README name it. The response's `tag_name` is the release
tag (`v1.3.6`); `html_url` opens its release page, whose assets include the small update download. Only the numeric
version is compared, so `1.3.5-custom+b2bd0848` is the same release as tag `v1.3.5`.

Under RecompLauncher (RECOMPLAUNCHER=1) nothing here is asked: the launcher installs every release itself and keeps
track of the version it installed, so the setup window and the game leave updates to it (launcher_managed).

Standard library only (the release's Python carries no HTTP library beyond urllib).
"""
import http.client
import json
import os
import re
import urllib.request

REPO = 'EmperorRK/totk-pc-recomp-SLOPPY-ADDITIONS'
LATEST_URL = 'https://api.github.com/repos/' + REPO + '/releases/latest'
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


def latest_answer(timeout=TIMEOUT, opener=urllib.request.urlopen):
    """The GitHub API's record of the latest release, as it answered (a dict; its assets list the downloads)."""
    request = urllib.request.Request(LATEST_URL, headers={'Accept': 'application/vnd.github+json',
                                                          'User-Agent': 'TotK-Setup'})
    with opener(request, timeout=timeout) as response:
        release = json.loads(response.read(1 << 20).decode('utf-8'))
    if not isinstance(release, dict):
        raise ValueError('the release answer is not an object')
    return release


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
