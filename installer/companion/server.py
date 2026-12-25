"""The companion's local web server: web/ for the window and a small JSON API for its pages.

Only this machine can reach it, and only the window this run opened can use it:
- it listens on 127.0.0.1 only, on a port the OS picks;
- every request must name 127.0.0.1:<port> or localhost:<port> as its Host (a web page elsewhere cannot rebind a
  name of its own to this port and read the answers);
- every /api/ call carries this run's random token, in the X-Companion-Token header (the event stream and downloads,
  which a browser opens without custom headers, take ?t=). The window gets the token once, in its start URL;
- a POST must be application/json, which a form on another site cannot send without a token-less preflight.

Pages register their calls with @route(method, path); a handler gets (app, query, body) and returns (status, object)
for JSON, or a Raw for a file download. Server-Sent Events on /api/events push to the open window: "show" (go to a
page, sent by a second start) and whatever later pages publish with app.publish.

The process ends by itself: IDLE_EXIT seconds after the last window closed, or FIRST_WINDOW seconds after the start
when no window ever connected (the browser failed to start). The next F1 or shortcut starts a new one.
"""
import json
import mimetypes
import queue
import secrets
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, unquote, urlsplit

WEB = Path(__file__).resolve().parent / 'web'
IDLE_EXIT = 20
FIRST_WINDOW = 90
TITLE = 'TotK Companion'
PAGES = ('home', 'start', 'saves', 'report', 'mods', 'map', 'editor', 'wiki', 'builds')
MAX_BODY = 1 << 20

ROUTES = {}
PAGE_MODULES = ('api_play', 'api_saves', 'api_report', 'api_manager', 'api_mods', 'api_map', 'api_wiki', 'api_builds')   # each registers its calls with @route when imported


def version():
    """The release's VERSION file (the root above installer/), None when there is none."""
    try:
        return (Path(__file__).resolve().parents[2] / 'VERSION').read_text(encoding='utf-8').strip()
    except OSError:
        return None


def load_pages():
    import importlib
    for name in PAGE_MODULES:
        importlib.import_module(f'{__package__}.{name}')


def route(method, path):
    def wrap(fn):
        ROUTES[(method, path)] = fn
        return fn
    return wrap


class Raw:
    """A download: bytes (or a file path, streamed) with its type and file name."""
    def __init__(self, data=None, path=None, ctype='application/octet-stream', filename=None, cache=None):
        self.data, self.path, self.ctype, self.filename, self.cache = data, path, ctype, filename, cache


class _Server(ThreadingHTTPServer):
    def handle_error(self, request, client_address):
        pass   # a window closing mid-request resets its connection; under pythonw there is no console to tell


class App:
    def __init__(self, state, install=None, profile=None, idle_exit=IDLE_EXIT, first_window=FIRST_WINDOW):
        self.state = Path(state)
        self.install = Path(install) if install else None
        self.profile = Path(profile) if profile else None
        self.token = secrets.token_urlsafe(24)
        self.idle_exit, self.first_window = idle_exit, first_window
        self.clients = []
        self.lock = threading.Lock()
        self.started = time.monotonic()
        self.last_client = None   # monotonic time the last window disconnected; None while one is connected or never
        self.ever_connected = False
        self.httpd = None
        self.opener = None        # callable(page) that opens a new window; set by __main__
        self.data = {}            # per-page caches and state
        self.closing = False      # an update waits for this process to end
        load_pages()

    @property
    def port(self):
        return self.httpd.server_address[1]

    def url(self, page='home'):
        page = page if page in PAGES else 'home'
        return f'http://127.0.0.1:{self.port}/?t={self.token}#/{page}'

    def publish(self, event, payload):
        msg = f'event: {event}\ndata: {json.dumps(payload)}\n\n'.encode()
        with self.lock:
            for q in self.clients:
                q.put(msg)

    def window_count(self):
        with self.lock:
            return len(self.clients)

    def show(self, page):
        page = page if page in PAGES else 'home'
        if self.window_count():
            self.publish('show', {'page': page})
            from . import browser
            browser.raise_window(TITLE)
            return 'shown'
        if self.opener:
            self.opener(page)
            return 'opened'
        return 'none'

    def should_exit(self):
        now = time.monotonic()
        if self.closing:
            return True
        with self.lock:
            if self.clients:
                return False
            if not self.ever_connected:
                return now - self.started > self.first_window
            return self.last_client is not None and now - self.last_client > self.idle_exit

    def serve(self):
        self.httpd = _Server(('127.0.0.1', 0), _handler(self))
        self.httpd.daemon_threads = True
        return self.httpd

    def run_until_idle(self, poll=1.0):
        t = threading.Thread(target=self.httpd.serve_forever, kwargs={'poll_interval': 0.25}, daemon=True)
        t.start()
        try:
            while not self.should_exit():
                time.sleep(poll)
        finally:
            self.httpd.shutdown()
            self.httpd.server_close()


def _handler(app):
    class Handler(BaseHTTPRequestHandler):
        server_version = 'TotKCompanion'
        protocol_version = 'HTTP/1.1'

        def log_message(self, *a):   # no console, no log file: requests can carry the token
            pass

        def _send(self, status, body, ctype='application/json; charset=utf-8', extra=None):
            self.send_response(status)
            self.send_header('Content-Type', ctype)
            self.send_header('Content-Length', str(len(body)))
            self.send_header('Cache-Control', (extra or {}).pop('Cache-Control', 'no-store'))
            self.send_header('X-Content-Type-Options', 'nosniff')
            self.send_header('Referrer-Policy', 'no-referrer')
            for k, v in (extra or {}).items():
                self.send_header(k, v)
            self.end_headers()
            if self.command != 'HEAD':
                self.wfile.write(body)

        def _json(self, status, obj):
            self._send(status, json.dumps(obj, ensure_ascii=False).encode('utf-8'))

        def _host_ok(self):
            host = self.headers.get('Host', '')
            return host in (f'127.0.0.1:{app.port}', f'localhost:{app.port}')

        def _token_ok(self, query):
            given = self.headers.get('X-Companion-Token') or (query.get('t') or [''])[0]
            return secrets.compare_digest(given.encode(), app.token.encode())

        def do_GET(self):
            self._dispatch('GET')

        def do_POST(self):
            self._dispatch('POST')

        def _dispatch(self, method):
            if not self._host_ok():
                return self._json(403, {'error': 'host'})
            parts = urlsplit(self.path)
            query = parse_qs(parts.query)
            if not parts.path.startswith('/api/'):
                return self._static(parts.path) if method == 'GET' else self._json(405, {'error': 'method'})
            if not self._token_ok(query):
                return self._json(403, {'error': 'token'})
            if parts.path == '/api/events' and method == 'GET':
                return self._events()
            body = None
            if method == 'POST':
                if not self.headers.get('Content-Type', '').startswith('application/json'):
                    return self._json(415, {'error': 'json only'})
                n = int(self.headers.get('Content-Length') or 0)
                if n > MAX_BODY:
                    return self._json(413, {'error': 'too large'})
                try:
                    body = json.loads(self.rfile.read(n) or b'null')
                except ValueError:
                    return self._json(400, {'error': 'bad json'})
            fn = ROUTES.get((method, parts.path))
            if not fn:
                return self._json(404, {'error': 'no such call'})
            try:
                result = fn(app, query, body)
            except Exception as e:   # a page's failure is reported to that page; the server goes on
                return self._json(500, {'error': f'{type(e).__name__}: {e}'})
            if isinstance(result, Raw):
                return self._raw(result)
            status, obj = result
            self._json(status, obj)

        def _raw(self, r):
            extra = {}
            if r.filename:
                extra['Content-Disposition'] = f'attachment; filename="{r.filename}"'
            if r.cache:
                extra['Cache-Control'] = r.cache
            data = r.data if r.data is not None else Path(r.path).read_bytes()
            self._send(200, data, r.ctype, extra)

        def _static(self, path):
            if path == '/theme.css':
                from . import theme
                return self._send(200, theme.css(app.install).encode(), 'text/css; charset=utf-8')
            rel = 'index.html' if path in ('/', '/index.html') else path.lstrip('/')
            target = (WEB / rel).resolve()
            if WEB not in target.parents or not target.is_file():
                return self._wiki(path)
            ctype = mimetypes.guess_type(target.name)[0] or 'application/octet-stream'
            if ctype.startswith('text/') or ctype in ('application/javascript', 'image/svg+xml'):
                ctype += '; charset=utf-8'
            self._send(200, target.read_bytes(), ctype,
                       {'Content-Security-Policy': "default-src 'self'; img-src 'self' data: blob: https://images.gamebanana.com; "
                                                   "style-src 'self' 'unsafe-inline'; connect-src 'self'; "
                                                   "frame-ancestors 'none'"})

        def _wiki(self, path):
            """The ZGW wiki copy (zgw_wiki.py), which links its files from the site root. The tab shows it in a
            sandboxed frame without the window's origin, so its scripts cannot reach the token: the files allow any
            origin to read them (they hold nothing of the player's), and the policy keeps them off the network."""
            from . import zgw_wiki
            target = zgw_wiki.serve_path(app.state, unquote(path))
            if not target:
                return self._json(404, {'error': 'not found'})
            origins = f'http://127.0.0.1:{app.port} http://localhost:{app.port}'
            self._send(200, zgw_wiki.page_bytes(target), zgw_wiki.content_type(target),
                       {'Cache-Control': 'no-cache', 'Access-Control-Allow-Origin': '*',
                        'Content-Security-Policy': "default-src 'self'; script-src 'self' 'unsafe-inline'; "
                                                   "style-src 'self' 'unsafe-inline'; img-src 'self' data: blob:; "
                                                   "font-src 'self' data:; connect-src 'self'; "
                                                   f"frame-ancestors {origins}"})

        def _events(self):
            q = queue.Queue()
            with app.lock:
                app.clients.append(q)
                app.ever_connected = True
                app.last_client = None
            self.send_response(200)
            self.send_header('Content-Type', 'text/event-stream')
            self.send_header('Cache-Control', 'no-store')
            self.send_header('Connection', 'close')
            self.end_headers()
            self.close_connection = True
            try:
                self.wfile.write(b'event: hello\ndata: {}\n\n')
                self.wfile.flush()
                while True:
                    try:
                        msg = q.get(timeout=5)
                    except queue.Empty:
                        msg = b': keepalive\n\n'
                    if msg is None:
                        break
                    self.wfile.write(msg)
                    self.wfile.flush()
            except OSError:
                pass
            finally:
                with app.lock:
                    app.clients.remove(q)
                    if not app.clients:
                        app.last_client = time.monotonic()

    return Handler


# ---- the shell's own calls

@route('GET', '/api/ping')
def _ping(app, query, body):
    return 200, {'app': 'totk-companion', 'windows': app.window_count()}


@route('POST', '/api/show')
def _show(app, query, body):
    page = (body or {}).get('page', 'home')
    return 200, {'result': app.show(page)}


@route('POST', '/api/window')
def _window(app, query, body):
    from . import placement
    try:
        ok = placement.save(app.state, [body[k] for k in ('x', 'y', 'w', 'h')])
    except (KeyError, TypeError, ValueError):
        ok = False
    return (200, {'saved': True}) if ok else (400, {'error': 'bad rect'})


@route('GET', '/api/info')
def _info(app, query, body):
    from . import paths
    profile = app.profile
    try:
        from .api_saves import current_profile
        profile = current_profile(app)[0] or profile
    except (ImportError, OSError):
        pass
    from . import theme
    from ..updatecheck import display_version      # players see the bare number; version stays for reports
    full = version()
    return 200, {'version': full, 'label': display_version(full) if full else None,
                 'install': str(app.install) if app.install else None,
                 'profile': str(profile) if profile else None, 'state': str(app.state),
                 'theme': theme.css(app.install),   # the page loads theme.css again when this changes
                 'install_ok': bool(app.install and paths.is_install(app.install))}
