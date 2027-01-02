"""Report a problem: one zip with what a bug report needs, and nothing private.

In it (each file only when present, text only, every line redacted):
    logs/totk.log, logs/totk.1.log   the last two game runs' logs, at most LOG_TAIL bytes each (the end, where a crash is)
    build-cache/*.status, *.log      the mod, ExeFS patch, plugin and cheat reports, the setup's rebuild logs
    settings.txt                     totk.ini lines whose key the port knows (totk.ini.example); other lines left out
    install.txt                      the release, the game version, the setup's finished steps (no input file names)
    mods.txt                         the folder names in mods/ and totk.ini's mods_order
    system.txt                       OS, CPU count, Python, the companion's version
    README.txt                       what is in it and what was redacted

Never: saves or backups, game files, the keys file or anything near it, profile files, screenshots, crash dumps,
config.local.toml, and no path above the install folder. Redaction replaces the install folder with <install>, the
home folder with <home>, the user name with <user>, the computer name with <computer>, the keys file's path and every
*.keys file name with <keys>, 32-hex-digit tokens (the length of a Switch key) with <hex32>, and e-mail addresses with
<email>. The game's own report (runtime/redact.c) follows the same rules: change both together.

The zip is written to the Desktop (else the companion's folder) as TotK-report-<time>.zip; the page shows every file
and its first lines before anything is written.
"""
import getpass
import io
import json
import os
import platform
import re
import sys
import time
import zipfile
from pathlib import Path

LOG_TAIL = 4 << 20
STATUS_MAX = 2 << 20
TOTAL_MAX = 24 << 20
HEX32 = re.compile(r'(?<![0-9A-Fa-f])[0-9A-Fa-f]{32}(?![0-9A-Fa-f])')
EMAIL = re.compile(r'[\w.+-]+@[\w-]+\.[\w.-]+')
KEYS_NAME = re.compile(r'[\w .()\[\]-]*\.keys\b', re.I)
PRIVATE = re.compile(   # runtime/redact.c has the same fields
    r'((?:coop(?:_host|_port|_password|_name|_room_code|_broker)?|motion_server)[ \t]*=[ \t]*|session: connected to '
    r'|session: no such address: |connected from )[^\r\n]+',
    re.I)
COOP_PORT = re.compile(r'(on port )\d+', re.I)
NEVER = re.compile(r'(\.keys|\.sav|\.dmp|config\.local\.toml|\.nsp|\.xci|\.nca)(\.|$)', re.I)


class Redactor:
    def __init__(self, install=None, home=None, user=None, keys=None, computer=None):
        self.pairs = []
        for value, tag in ((keys, '<keys>'), (install, '<install>'), (home, '<home>')):
            if value:
                v = str(value).rstrip('\\/')
                for form in {v, v.replace('\\', '/'), v.replace('/', '\\')}:
                    if len(form) > 3:
                        self.pairs.append((re.compile(re.escape(form), re.I), tag))
        self.names = [(re.compile(r'(?<![\w])' + re.escape(name) + r'(?![\w])', re.I), tag)
                      for name, tag, least in ((user, '<user>', 2), (computer, '<computer>', 3))
                      if name and len(name) >= least]

    def __call__(self, text):
        text = PRIVATE.sub(r'\1<private>', text)
        text = COOP_PORT.sub(r'\1<private>', text)
        for pat, tag in self.pairs:
            text = pat.sub(tag, text)
        text = KEYS_NAME.sub('<keys>', text)
        text = EMAIL.sub('<email>', text)   # before the names: one of them may be part of an address
        for pat, tag in self.names:
            text = pat.sub(tag, text)
        return HEX32.sub('<hex32>', text)


def default_redactor(install):
    try:
        user = getpass.getuser()
    except Exception:
        user = os.environ.get('USERNAME') or os.environ.get('USER')
    keys = None
    try:
        from .. import recent
        keys = recent.read().get('keys')
    except Exception:
        pass
    return Redactor(install=install, home=str(Path.home()), user=user, keys=keys,
                    computer=os.environ.get('COMPUTERNAME') or platform.node())


def _tail(path, limit):
    with open(path, 'rb') as f:
        f.seek(0, 2)
        size = f.tell()
        f.seek(max(0, size - limit))
        data = f.read()
    text = data.decode('utf-8', errors='replace')
    if size > limit:
        text = f'[... the first {size - limit} bytes left out ...]\n' + text.partition('\n')[2]
    return text


def known_settings(root):
    """The totk.ini keys the port knows, from totk.ini.example in the release folder."""
    keys = set()
    for p in (Path(root) / 'totk.ini.example', Path(__file__).resolve().parents[2] / 'totk.ini.example'):
        try:
            for line in p.read_text(encoding='utf-8').splitlines():
                m = re.match(r'\s*[#;]?\s*([a-z][a-z0-9_]*)\s*=', line)
                if m:
                    keys.add(m.group(1))
        except OSError:
            continue
    return keys


def collect(install, redact):
    """[(name in the zip, text)], in order. install may be None (only system.txt and the README then)."""
    out = []
    inst = Path(install) if install else None
    if inst:
        for name in ('totk.log', 'totk.1.log'):
            p = inst / 'logs' / name
            if p.is_file():
                out.append((f'logs/{name}', redact(_tail(p, LOG_TAIL))))
        cache = inst / 'build-cache'
        if cache.is_dir():
            for p in sorted(cache.iterdir()):
                if p.is_file() and p.suffix in ('.status', '.log') and not NEVER.search(p.name):
                    out.append((f'build-cache/{p.name}', redact(_tail(p, STATUS_MAX))))
        ini = inst / 'totk.ini'
        if ini.is_file():
            known, kept, left = known_settings(inst / 'build-kit'), [], 0
            for line in ini.read_text(encoding='utf-8', errors='replace').splitlines():
                m = re.match(r'\s*([A-Za-z][A-Za-z0-9_]*)\s*=', line)
                if not m:
                    continue
                if m.group(1).lower() in known:
                    kept.append(line.strip())
                else:
                    left += 1
            if left:
                kept.append(f'# {left} line(s) with keys the port does not know were left out')
            out.append(('settings.txt', redact('\n'.join(kept) + '\n')))
        lines = []
        try:
            st = json.loads((inst / 'totk-install.json').read_text(encoding='utf-8'))
            lines.append(f"release: {st.get('release')}")
            lines.append(f"language: {st.get('lang')}")
            for sid, step in sorted((st.get('steps') or {}).items()):
                lines.append(f"step {sid}: finished {step.get('finished')}, release {step.get('release')}")
        except (OSError, ValueError, AttributeError):
            lines.append('no totk-install.json')
        for vp in (inst / 'build-kit' / 'VERSION', inst / 'VERSION'):
            if vp.is_file():
                lines.append(f'build kit VERSION: {vp.read_text(encoding="utf-8").strip()}')
                break
        out.append(('install.txt', redact('\n'.join(lines) + '\n')))
        mods = inst / 'mods'
        names = sorted(p.name for p in mods.iterdir() if p.is_dir()) if mods.is_dir() else []
        order = ''
        if ini.is_file():
            m = re.search(r'^\s*mods_order\s*=\s*(.*)$', ini.read_text(encoding='utf-8', errors='replace'), re.M)
            order = m.group(1).strip() if m else ''
        out.append(('mods.txt', redact('folders in mods/:\n' + ''.join(f'  {n}\n' for n in names) +
                                       f'mods_order: {order or "(not set)"}\n')))
    version = None
    try:
        version = (Path(__file__).resolve().parents[2] / 'VERSION').read_text(encoding='utf-8').strip()
    except OSError:
        pass
    out.append(('system.txt', redact(
        f'os: {platform.platform()}\nmachine: {platform.machine()}\ncpus: {os.cpu_count()}\n'
        f'python: {sys.version.split()[0]}\ncompanion: {version}\n')))
    return out


README = """TOTK: Unbound problem report, made by the TotK Companion on {time}.

It holds the game's last logs, the setup's mod and patch reports, the settings the port knows and a short system
line. It holds no saves, no game files and no keys. Paths above the game folder, your user name, the computer name, key
files, 32-digit hex values and e-mail addresses were replaced by <install>, <home>, <user>, <computer>, <keys>, <hex32>
and <email> before this was written. Co-op passwords, names in settings, connection details and the address of a motion server are marked
<private>.

Files:
{files}
"""


def build(files):
    """The zip as bytes; files over the total cap are cut from the oldest log first."""
    total = 0
    kept = []
    for name, text in files:
        data = text.encode('utf-8')
        if total + len(data) > TOTAL_MAX:
            continue
        total += len(data)
        kept.append((name, data))
    stamp = time.strftime('%Y-%m-%d %H:%M')
    listing = ''.join(f'  {n} ({len(d)} bytes)\n' for n, d in kept)
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('README.txt', README.format(time=stamp, files=listing))
        for name, data in kept:
            z.writestr(name, data)
    return buf.getvalue()


def destination():
    if sys.platform == 'win32':
        try:
            import ctypes
            buf = ctypes.create_unicode_buffer(260)
            ctypes.windll.shell32.SHGetFolderPathW(None, 0x10, None, 0, buf)   # CSIDL_DESKTOPDIRECTORY
            if buf.value and Path(buf.value).is_dir():
                return Path(buf.value)
        except (OSError, AttributeError):
            pass
    d = Path.home() / 'Desktop'
    return d if d.is_dir() else None


def write(data, folder):
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    path = folder / f'TotK-report-{time.strftime("%Y%m%d-%H%M%S")}.zip'
    n = 1
    while path.exists():
        path = folder / f'TotK-report-{time.strftime("%Y%m%d-%H%M%S")}-{n}.zip'
        n += 1
    tmp = path.with_suffix('.zip.tmp')
    tmp.write_bytes(data)
    os.replace(tmp, path)
    return path


def reveal(path):
    """Show the zip in the file manager (Explorer selects it)."""
    import subprocess
    try:
        if sys.platform == 'win32':
            subprocess.Popen(['explorer', '/select,', str(path)])
        else:
            subprocess.Popen(['xdg-open', str(Path(path).parent)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except OSError:
        pass
