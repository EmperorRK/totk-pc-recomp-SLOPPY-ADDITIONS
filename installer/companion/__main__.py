"""python -m installer.companion [--page NAME] [--install DIR] [--profile DIR] [--play [PROFILE]] [--new]
                                 [--selftest]

--page      the page to show: home, start, saves, report, mods, map, editor (default home)
--install   the game install folder; default: the install this kit sits in (<install>/build-kit), else the last
            install the setup made (installer/recent.py)
--profile   the save profile folder; default: found from the install (installer/companion/profiles.py)
--play      start the game without a window, with this profile (its name) or the one in use, and stay until the game
            closes, so Steam or Playnite sees it running (quickstart.py). A refused start opens the Play page.
--new       start a new companion even when one runs (tests)
--selftest  start the server without a window, call it once and stop; exit code 0 when it answered

A running companion gets the page instead (instance.py) and this process exits at once.
"""
import argparse
import os
import sys
from pathlib import Path

from . import browser, instance, paths, placement, play, quickstart, server


def default_install():
    here = paths.install_of(Path(__file__).resolve().parent)
    if here:
        return here
    try:
        from .. import recent
        dest = recent.load().get('dest')
    except Exception:
        dest = None
    return Path(dest) if dest and paths.is_install(dest) else None


def main(argv=None):
    ap = argparse.ArgumentParser(prog='python -m installer.companion')
    ap.add_argument('--page', default='home')
    ap.add_argument('--install')
    ap.add_argument('--profile')
    ap.add_argument('--play', nargs='?', const='', metavar='PROFILE')
    ap.add_argument('--new', action='store_true')
    ap.add_argument('--selftest', action='store_true')
    a = ap.parse_args(argv)
    if os.environ.get('TOTK_SAFE_START'):   # opened from a safe start's game: its settings are not the player's
        for name in ['PROFILE_DIR', 'MODS_DISABLED', 'SAFE_START', *play.SAFE_SETTINGS]:
            os.environ.pop('TOTK_' + name, None)
    state = paths.state_dir()
    state.mkdir(parents=True, exist_ok=True)
    if a.selftest:
        return selftest(state)
    install = Path(a.install).resolve() if a.install else default_install()
    if a.play is not None:
        game = quickstart.run(install, a.play, state)
        if game:
            return game.wait()
        a.page = 'home'
    if not a.new and instance.hand_over(state, a.page) is not None:
        return 0
    app = server.App(state, install=install, profile=a.profile)
    app.serve()
    instance.write(state, app.port, app.token, os.getpid())

    def opener(page):
        rect = placement.resolve(placement.load(state), placement.monitors())
        return browser.open_window(app.url(page), state / 'browser', rect)

    app.opener = opener
    try:
        opener(a.page)
        app.run_until_idle()
    finally:
        instance.clear(state, app.token)
    return 0


def selftest(state):
    app = server.App(state, idle_exit=0, first_window=0)
    app.serve()
    import threading
    threading.Thread(target=app.httpd.serve_forever, daemon=True).start()
    status, answer = instance.call(app.port, app.token, 'GET', '/api/ping')
    bad, _ = instance.call(app.port, 'wrong', 'GET', '/api/ping')
    app.httpd.shutdown()
    ok = status == 200 and answer.get('app') == 'totk-companion' and bad == 403
    if sys.stdout:
        print('companion selftest:', 'ok' if ok else f'failed ({status}, {bad})')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
