"""The setup steps of docs/installer.md, in order: check, kit, fonts, extract, merge_mods, lift, compile,
romfs_patches, prepare_shaders, pc_prompts, shapes, color_looks, dlss, fsr, cleanup.

Extraction runs in this process through tools/extract.py (the package's sibling tools/, which ships with it); fonts
runs the vendored extract_shared_fonts.py on the firmware folder; lift, compile, the RomFS patches and the shader
preparation run the bundled Python on recomp/gen.py, tools/build_game.py, tools/make_romfs_patches.py and
tools/prepare_shaders.py, whose output goes to <temp>/logs/<step>-<tool>.log and is read for progress. No Win32 call
here: the host check is a small C program built with the bundled clang (hostcheck.c).

Install folder: exefs/, romfs/ (romfs.bin, index.json), profile/, shared-fonts/ (Chinese and Korean text), totk.exe
and its DLLs, nvngx_dlss.dll (with --dlss), amd_fidelityfx_loader_vk.dll and amd_fidelityfx_upscaler_vk.dll (with
--fsr), romfs-index.bin, romfs-patches/, romfs-patches-xbox/,
romfs-patches-xbox-label/, romfs-patches-pc/, romfs-patches-<w>x<h>/ and romfs-patches-<style>-<w>x<h>/ (for the
screen shapes and the prompts style this player needs, installer/screens.py), totk_xlate.exe, the
shader state of totk.exe --prepare-shaders, totk.ini, totk-install.json, and on Windows build-kit/ (Kit): the release
folder the steps after the kit step run from, and the game's rebuild with them.
Temp folder (build-cache/work in the install folder on Windows, .setup-temp there on Linux, <temp>/<dest name>-<hash>
with --temp or in a repository; installer/layout.py temp_for): check/ (ExeFS of both inputs, the host check),
unpacked/ (the NSP of an NSZ or XCZ input until the extraction is done), gen/ (C), build/ (objects), logs/. The cleanup keeps gen/, build/ and
logs/: the next run lifts into the same gen/, where recomp/gen.py lifts again only the chunks whose inputs changed (its
lift cache, gen/<mod>/lift_cache.json) and rewrites only those whose C changed, and Ninja in build/ recompiles only
those. A change of the mods' code cheats then costs a few seconds of lift and the chunks holding its sites, not a full
lift or compile.

Install folder build-cache/: cheats.status (tools/cheats.py), exefs.status and exefs.data (tools/exefs_patches.py),
plugins.status (tools/exefs_plugins.py; plugins.stale is the game's list of plugins whose start differed) and
rebuild.txt, the command that starts this setup in its rebuild mode on the install folder (installer/gui.py --rebuild),
one argument per line, relative to the install folder for the build kit; totk.exe runs it at start when an enabled mod
has code cheats the build lacks (runtime/mods_rebuild.c).
"""
import filecmp
import glob
import hashlib
import http.client
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import threading
import time
import urllib.request
from pathlib import Path, PurePosixPath

if os.name == 'nt':
    import winreg
else:
    winreg = None

from . import ini, merge, presets, romfslite, screens
from . import layout as layouts
from .layout import EXE, SUPPORTED, version_tag
from .runner import InstallError, Step

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'tools'))
import extract  # noqa: E402
import ncz  # noqa: E402
import release_manifest  # noqa: E402
import runtime_abi  # noqa: E402
import shader_list  # noqa: E402
from extract_exefs import (common_tickets, container_entries, load_keys, nca_ctr_key, nca_inventory,  # noqa: E402
                           program_nca)

GiB = 1 << 30
DEST_EXTRA = 4 * GiB      # beside the RomFS: shader and pipeline caches (about 2 GB), exefs, totk.exe, seed files
TEMP_NEED = 3 * GiB       # generated C (about 0.9 GB) and objects
KIT_NEED = 1 * GiB        # the build kit (Kit), about 0.65 GB
HOSTCHECK = Path(__file__).resolve().parent / 'hostcheck.c'
STAMP = '.install-key'
# Bump this when the installer changes plugin discovery, the service build or how its records are applied.
# Unrelated installer steps can change on every release without affecting the generated code.
PLUGIN_STAGE_VERSION = 'plugin-stage-2'
PLUGIN_ENTRY_ROUNDS = 4   # plugin lifts at most: each finds where an init called into main past a function start


# ---- helpers

def file_sha256(path, progress=None):
    """SHA-256 hex of a file; progress(done, total) after each block."""
    h = hashlib.sha256()
    total = path.stat().st_size
    done = 0
    with open(path, 'rb', buffering=0) as f:
        buf = bytearray(8 << 20)
        view = memoryview(buf)
        while n := f.readinto(buf):
            h.update(view[:n])
            done += n
            if progress:
                progress(done, total)
    return h.hexdigest()


class TextFile:
    """A text file that fingerprint() reads with its line endings turned to LF, so a copy whose CRLF a checkout or an
    archive tool added gives the same key (#1625). An LF file gives the key a plain Path gives."""

    def __init__(self, path):
        self.path = Path(path)


def fingerprint(*parts):
    """SHA-256 over strings and the contents of files and directory trees (a missing path counts as missing)."""
    h = hashlib.sha256()
    for p in parts:
        if isinstance(p, TextFile):
            if p.path.is_file():
                text = p.path.read_bytes().replace(b'\r\n', b'\n')
                h.update(p.path.name.encode() + b'\0' + hashlib.sha256(text).digest())
            else:
                h.update(b'missing\0' + p.path.name.encode())
        elif isinstance(p, Path):
            if p.is_dir():
                for f in sorted(p.rglob('*')):
                    if f.is_file() and '__pycache__' not in f.parts:
                        h.update(f.relative_to(p).as_posix().encode() + b'\0' + bytes.fromhex(file_sha256(f)))
            elif p.is_file():
                h.update(p.name.encode() + b'\0' + bytes.fromhex(file_sha256(p)))
            else:
                h.update(b'missing\0' + p.name.encode())
        else:
            h.update(str(p).encode())
        h.update(b'\1')
    return h.hexdigest()


def remove(path):
    if path.is_dir() and not path.is_symlink():
        shutil.rmtree(path)
    elif path.exists() or path.is_symlink():
        path.unlink()


KIT_RETRY_SECONDS = 30   # how long the kit step retries a rename or delete a scanner or indexer blocks
KIT_RETRY_PAUSE = 0.5


def retrying(action, rep, what, seconds=None):
    """Run action until it stops raising OSError, for at most `seconds` (KIT_RETRY_SECONDS). An antivirus scanner or the
    search indexer opens files just written and holds them for a few seconds without FILE_SHARE_DELETE; renaming or
    deleting a folder that contains one fails with a sharing or access error until it lets go. Each distinct failure
    goes to the log with its OS error; the last one is raised when time runs out."""
    deadline = time.monotonic() + (KIT_RETRY_SECONDS if seconds is None else seconds)
    seen = None
    while True:
        try:
            return action()
        except OSError as e:
            text = f'{what}: {e}'
            if text != seen:
                rep.log(f'kit: {text} (winerror {getattr(e, "winerror", None)}), retrying')
                seen = text
            if time.monotonic() >= deadline:
                raise
            time.sleep(KIT_RETRY_PAUSE)


def replace_file(src, dst):
    """Copy src over dst through a temporary name, so a cancelled copy never leaves half a file under dst's name."""
    tmp = dst.with_name(dst.name + '.tmp')
    shutil.copy2(src, tmp)
    os.replace(tmp, dst)


def kill_tree(proc):
    if proc.poll() is not None:
        return
    if os.name == 'nt':
        subprocess.run(['taskkill', '/T', '/F', '/PID', str(proc.pid)], capture_output=True)
        return
    try:   # run_tool starts each tool in a session of its own: the group holds ninja, clang and the game
        os.killpg(proc.pid, signal.SIGKILL)
    except OSError:
        proc.kill()


def parse_host(text):
    """The host check's JSON object, or None when it did not finish (a crash leaves the parts it flushed)."""
    try:
        host = json.loads(text)
    except ValueError:
        return None
    return host if isinstance(host, dict) and 'devices' in host else None


def processor_name():
    """The processor's name for the log: a build that fails at random is often the processor's or the memory's doing."""
    try:
        if winreg:
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'HARDWARE\DESCRIPTION\System\CentralProcessor\0') as key:
                return winreg.QueryValueEx(key, 'ProcessorNameString')[0].strip()
        for line in Path('/proc/cpuinfo').read_text(encoding='utf-8', errors='replace').splitlines():
            if line.startswith('model name'):
                return line.partition(':')[2].strip()
    except OSError:
        pass
    return 'unknown'


def exit_code(code):
    """A process exit code as Windows reports crashes (0xC0000005 for an access violation), else as a number."""
    if os.name == 'nt' and code is not None and (code < 0 or code >= 0xC0000000):
        return f'0x{code & 0xFFFFFFFF:08X}'
    return str(code)


def layer_manifests():
    """Implicit Vulkan layer manifests where the Khronos loader looks for them (its docs, LoaderLayerInterface.md,
    "Layer Discovery"): the folders in VK_IMPLICIT_LAYER_PATH or VK_ADD_IMPLICIT_LAYER_PATH, then on Windows the
    manifests HKLM and HKCU\\SOFTWARE\\Khronos\\Vulkan\\ImplicitLayers enable with a DWORD 0, read in the 64-bit view
    the 64-bit probe and game use; elsewhere the implicit_layer.d folders. Layers a driver registers under its display
    adapter's key are not listed."""
    found = []
    for var in ('VK_IMPLICIT_LAYER_PATH', 'VK_ADD_IMPLICIT_LAYER_PATH'):
        for part in filter(None, os.environ.get(var, '').split(os.pathsep)):
            p = Path(part)
            found += sorted(p.glob('*.json')) if p.is_dir() else [p]
    if winreg:
        for root in (winreg.HKEY_LOCAL_MACHINE, winreg.HKEY_CURRENT_USER):
            try:
                key = winreg.OpenKey(root, r'SOFTWARE\Khronos\Vulkan\ImplicitLayers', 0,
                                     winreg.KEY_READ | winreg.KEY_WOW64_64KEY)
            except OSError:
                continue
            with key:
                i = 0
                while True:
                    try:
                        path, enabled, _ = winreg.EnumValue(key, i)
                    except OSError:
                        break
                    i += 1
                    if enabled == 0:   # a DWORD 0 enables the manifest, anything else skips it
                        found.append(Path(path))
    else:
        home = Path.home()
        config = [os.environ.get('XDG_CONFIG_HOME') or home / '.config',
                  *(os.environ.get('XDG_CONFIG_DIRS') or '/etc/xdg').split(':'), '/usr/local/etc', '/etc']
        data = [os.environ.get('XDG_DATA_HOME') or home / '.local' / 'share',
                *(os.environ.get('XDG_DATA_DIRS') or '/usr/local/share:/usr/share').split(':')]
        for base in filter(None, config + data):
            found += sorted((Path(base) / 'vulkan' / 'implicit_layer.d').glob('*.json'))
    return found


def implicit_vulkan_layers():
    """(layer name, manifest path) of each readable implicit Vulkan layer manifest of layer_manifests(), for the
    search for the layer that crashes the host check. A manifest the loader cannot read loads no layer and is left
    out; a manifest listed twice counts once."""
    layers = []
    for path in dict.fromkeys(layer_manifests()):
        try:
            manifest = json.loads(path.read_text(encoding='utf-8-sig'))
        except (OSError, ValueError):
            continue
        entries = (manifest.get('layers') or [manifest.get('layer')]) if isinstance(manifest, dict) else []
        for entry in entries:
            name = entry.get('name') if isinstance(entry, dict) else None
            if isinstance(name, str) and (name, path) not in layers:
                layers.append((name, path))
    return layers


def linux_glibc():
    """(major, minor) of the C library this Linux process runs on, None elsewhere or when it is not glibc."""
    try:
        name = os.confstr('CS_GNU_LIBC_VERSION') if sys.platform.startswith('linux') else None
    except (ValueError, OSError):
        return None
    m = re.match(r'glibc (\d+)\.(\d+)', name or '')
    return (int(m.group(1)), int(m.group(2))) if m else None


# The bundled clang, lld and the cryptography wheel are built against glibc 2.34 (tools/make_release_linux.py
# GLIBC_FLOOR); on an older one they cannot start
GLIBC_NEEDED = (2, 34)

# The libraries the release puts next to the game (libSDL3.so.0 from the Steam Runtime sysroot) link system libraries
# that a minimal system may lack: libXss.so.1 on AnataseOS (#1315, #1428), libdecor-0.so.0 on Batocera (#1419). The
# loader then stops the game before it runs, after the half hour of lift and compile, as `totk --prepare-shaders`
# with exit code 127. The package that provides a common one, by distribution family.
LIBRARY_PACKAGES = {
    'libXss.so.1': ('libXScrnSaver', 'libxss1', 'libxss'),
    'libdecor-0.so.0': ('libdecor', 'libdecor-0-0', 'libdecor'),
    'libXi.so.6': ('libXi', 'libxi6', 'libxi'),
    'libXrandr.so.2': ('libXrandr', 'libxrandr2', 'libxrandr'),
    'libXcursor.so.1': ('libXcursor', 'libxcursor1', 'libxcursor'),
    'libXinerama.so.1': ('libXinerama', 'libxinerama1', 'libxinerama'),
    'libXext.so.6': ('libXext', 'libxext6', 'libxext'),
    'libXfixes.so.3': ('libXfixes', 'libxfixes3', 'libxfixes'),
    'libX11.so.6': ('libX11', 'libx11-6', 'libx11'),
    'libxkbcommon.so.0': ('libxkbcommon', 'libxkbcommon0', 'libxkbcommon'),
    'libwayland-client.so.0': ('libwayland-client', 'libwayland-client0', 'wayland'),
    'libasound.so.2': ('alsa-lib', 'libasound2', 'alsa-lib'),
}
LDD_NOT_FOUND = re.compile(r'^\s*(\S+) => not found', re.M)
LOADER_NOT_FOUND = re.compile(r'error while loading shared libraries: (\S+?): cannot open shared object file')


def library_packages(libraries):
    """The packages that provide the known ones of libraries, as " (Fedora: ..., Debian/Ubuntu: ..., Arch: ...)" for
    the message; "" when none is known."""
    known = [LIBRARY_PACKAGES[n] for n in libraries if n in LIBRARY_PACKAGES]
    if not known:
        return ''
    return ' (' + ', '.join(f'{family}: {" ".join(p[i] for p in known)}'
                            for i, family in enumerate(('Fedora', 'Debian/Ubuntu', 'Arch'))) + ')'


def loader_missing(log):
    """The libraries the system's loader could not find in a tool's log ("error while loading shared libraries"), in
    order, each once."""
    log = Path(log)
    text = log.read_text(encoding='utf-8', errors='replace') if log.is_file() else ''
    return list(dict.fromkeys(LOADER_NOT_FOUND.findall(text)))


def missing_libraries(paths):
    """Linux: the shared libraries `ldd` reports as not found for paths, in order, each once; [] elsewhere, when ldd
    cannot run, or when nothing is missing."""
    if not sys.platform.startswith('linux'):
        return []
    found = []
    for p in paths:
        try:
            r = subprocess.run(['ldd', str(p)], capture_output=True, text=True, errors='replace', timeout=60)
        except (OSError, subprocess.SubprocessError):
            return []
        found += [n for n in LDD_NOT_FOUND.findall(r.stdout) if n not in found]
    return found


def linux_kernel():
    """(major, minor) of the running Linux kernel, None elsewhere."""
    if not sys.platform.startswith('linux'):
        return None
    m = re.match(r'(\d+)\.(\d+)', os.uname().release)
    return (int(m.group(1)), int(m.group(2))) if m else None


def _log_lines(log):
    try:
        return Path(log).read_text(encoding='utf-8', errors='replace').splitlines()
    except OSError:
        return []


# recomp/gen.py emit_chunks: failures of worker processes that went away on a second try, and the end after too many
EMIT_RECOVERED, EMIT_GAVE_UP = 'emit: recovered from ', 'emit: gave up: '
NINJA_FAILED = re.compile(r'^FAILED: \[code=(-?\d+)\]')


def crash_code(code):
    """Whether a process exit code says the process crashed: a Windows exception (0xC0000005 is an access violation),
    or on Linux a signal, which a shell reports as 128 + its number. Not a missing DLL (0xC0000135) or Ctrl+C."""
    if os.name == 'nt':
        return code & 0xFFFFFFFF in (0xC0000005, 0xC0000006, 0xC000001D, 0xC0000094, 0xC0000096, 0xC00000FD, 0xC0000374,
                                     0xC0000409, 0x80000003)
    return -code in (4, 6, 7, 8, 11) or code - 128 in (4, 6, 7, 8, 11)


def compiler_crashed(log):
    """Whether a tools/build_game.py run failed because the compiler or linker itself crashed."""
    for line in _log_lines(log):
        m = NINJA_FAILED.match(line)
        if m and crash_code(int(m.group(1))) or ': error: clang frontend command failed due to signal' in line:
            return True
    return False


def tool_crashed(code, log):
    """Whether a failed tool run was a crash rather than an answer: its own process, gen.py's workers or the compiler."""
    return crash_code(code) or compiler_crashed(log) or any(line.startswith(EMIT_GAVE_UP) for line in _log_lines(log))


def failure_text(log):
    """The line that says why a tool run failed: its first error line, else its last line. Without times, so that the
    same failure reads the same in the next run."""
    lines = [line.strip() for line in _log_lines(log) if line.strip()]
    line = next((x for x in lines if re.search(r'error\b', x, re.I)), lines[-1] if lines else '')
    return re.sub(r'\d+\.\d+ ?s\b', 'N s', line)[:500]


def link_output_locked(log):
    """Whether a build failed because another program holds the exe the linker writes: ld.lld cannot write it and clang
    cannot remove it (Permission denied). A game started from the temp build folder does that, and so does an
    antivirus that flagged or quarantined the new totk.exe there (#1122)."""
    try:
        text = Path(log).read_text(encoding='utf-8', errors='replace')
    except OSError:
        return False
    return 'failed to write output' in text and 'Permission denied' in text


def tool_log(ctx, name):
    """The log file of a tool run: <temp>/logs/<name>.log, and <name>-2.log, -3 ... when the same Setup run runs the tool
    again, so that the reason a first try failed stays readable. The logs of the Setup run before go to logs/previous/."""
    logs = ctx.temp / 'logs'
    logs.mkdir(parents=True, exist_ok=True)
    with RUNNING_LOCK:
        if not hasattr(ctx, 'tool_runs'):
            ctx.tool_runs = {}
        n = ctx.tool_runs[name] = ctx.tool_runs.get(name, 0) + 1
    if n > 1:
        return logs / f'{name}-{n}.log'
    previous = logs / 'previous'
    ours = re.compile(re.escape(name) + r'(-\d+)?\.log')
    for folder in (previous, logs):
        for f in [f for f in folder.glob(f'{glob.escape(name)}*.log') if ours.fullmatch(f.name)]:
            try:
                if folder == previous:
                    f.unlink()
                else:
                    previous.mkdir(exist_ok=True)
                    f.replace(previous / f.name)
            except OSError:   # open in an editor: this run overwrites or keeps it
                pass
    return logs / f'{name}.log'


def run_tool(ctx, step, script, args, parse=None, cwd=None):
    """Run a tool script with the bundled Python. Its output goes to a log of its own (tool_log) and, line by line, to
    parse(line). Returns (exit code, log path)."""
    log = tool_log(ctx, f'{step}-{Path(script).stem}')
    command = [str(ctx.layout.python), '-c', extract.RUN_SCRIPT, str(script), *map(str, args)]
    ctx.reporter.log('run ' + ' '.join(command[3:]))
    env = dict(os.environ, PYTHONUNBUFFERED='1', PYTHONIOENCODING='utf-8')
    with open(log, 'w', encoding='utf-8', newline='\n') as out:
        proc = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=cwd or ctx.layout.root,
                                env=env, text=True, encoding='utf-8', errors='replace', bufsize=1,
                                start_new_session=os.name != 'nt')
        with RUNNING_LOCK:
            RUNNING.add(proc)
        try:
            for line in proc.stdout:
                out.write(line)
                if parse:
                    parse(line.rstrip())
            code = proc.wait()
        except BaseException:
            kill_tree(proc)
            raise
        finally:
            with RUNNING_LOCK:
                RUNNING.discard(proc)
    ctx.reporter.log(f'{Path(script).name}: exit code {code}; output in {log}')
    return code, log


def run_steady(ctx, step, script, args, parse=None, done=None):
    """run_tool, and once more when it fails: an unstable processor or memory makes a tool fail at random, and one such
    failure must not cost the player a mod's code. A second try that works marks the build as unsteady (warn_unsteady).
    done(): whether a failed run did its work all the same (tools/exefs_plugins.py with refused plugins).
    Returns (exit code, log path) of the last try, with code 0 when done."""
    log = None
    for attempt in range(2):
        first = log
        code, log = run_tool(ctx, step, script, args, parse)
        if code and done and done():
            code = 0
        if not code:
            if attempt:
                unsteady(ctx, first)
            elif any(line.startswith(EMIT_RECOVERED) for line in _log_lines(log)):
                unsteady(ctx, log)
            break
    return code, log


def run_build(ctx, step, args, parse=None, restart=None):
    """tools/build_game.py; when the compiler crashed, once more with half the compile jobs. Ninja keeps the objects
    that are done. restart() is called before the second try, for the progress. Returns run_tool's result."""
    build = ctx.layout.tools / 'build_game.py'
    code, log = run_tool(ctx, step, build, args, parse)
    if code and compiler_crashed(log):
        first = log
        jobs = next((int(m.group(1)) for line in _log_lines(log) if (m := re.search(r', (\d+) jobs$', line))), 2)
        ctx.reporter.log(f'the compiler crashed; trying again with {max(1, jobs // 2)} jobs')
        if restart:
            restart()
        code, log = run_tool(ctx, step, build, [*args, '--jobs', max(1, jobs // 2)], parse)
        if not code:
            unsteady(ctx, first)
    return code, log


def unsteady(ctx, log):
    """Note that a tool failed and then worked with the same input; log: the failed try's."""
    ctx.reporter.log(f'a tool failed at first and worked on another try; the failure is in {log}')
    if not getattr(ctx, 'unsteady', None):
        ctx.unsteady = log


def warn_unsteady(ctx):
    """Tell the player once per Setup run: a PC that makes the tools fail at random can also have built the game wrong
    without any tool noticing."""
    log = getattr(ctx, 'unsteady', None)
    if log and not getattr(ctx, 'unsteady_told', False):
        ctx.unsteady_told = True
        ctx.reporter.warning('warn.unsteady_build', log=str(log), folder=str(ctx.temp))


# The tool processes run_tool has running, so run_tools_parallel can stop the ones its threads started.
RUNNING, RUNNING_LOCK = set(), threading.Lock()


def run_tools_parallel(ctx, jobs):
    """run_tool for each (step, script, args) of jobs at once, each on a thread of its own. Returns their (exit code,
    log path) in jobs' order. A cancel (KeyboardInterrupt in this thread) or another failure here stops every tool
    still running before it is raised: on Linux run_tool starts each in a session of its own, which Ctrl+C or the
    window's cancel does not reach."""
    results = [None] * len(jobs)
    errors = []

    def work(i, job):
        try:
            results[i] = run_tool(ctx, *job)
        except BaseException as e:   # raised again in the calling thread
            errors.append(e)

    threads = [threading.Thread(target=work, args=(i, job), daemon=True) for i, job in enumerate(jobs)]
    try:
        for t in threads:
            t.start()
        for t in threads:
            while t.is_alive():
                t.join(0.2)   # a short wait, so a KeyboardInterrupt reaches this thread
    except BaseException:
        with RUNNING_LOCK:
            running = list(RUNNING)
        for proc in running:
            kill_tree(proc)
        for t in threads:
            t.join(10)
        raise
    if errors:
        raise errors[0]
    return results


def free_bytes(path):
    """Free bytes on the disk of path (its nearest existing parent) and that parent's device."""
    p = Path(path)
    # An unavailable drive or share has no existing ancestor: let disk_usage report its OS error at the root.
    while not p.exists() and p.parent != p:
        p = p.parent
    return shutil.disk_usage(p).free, os.stat(p).st_dev


def raise_if_damaged(error, name, path):
    """InstallError check.input_damaged when a reader's ValueError says the file's data fails its hashes or ends early
    (extract.DAMAGE_TEXT)."""
    if extract.DAMAGE_TEXT.search(str(error)):
        raise InstallError('check.input_damaged', input=name, path=str(path), detail=str(error)) from None


def game_file(ctx, name):
    """The file the extraction reads for the base or the update: the NSP that Check.unpack made from an NSZ or XCZ,
    else the chosen file itself."""
    return getattr(ctx, 'unpacked', {}).get(name) or Path(getattr(ctx.options, name))


def game_version(ctx):
    """The update this install is built from: what the check identified, else the recorded one. An install made before
    1.4.3 support records no version, and that install is 1.2.1: name it here rather than leaning on SUPPORTED's order."""
    return ctx.state.get('version', '1.2.1')


def expected_update(ctx):
    return extract.load_expected()[game_version(ctx)]


# Releases before 0.3.1 recorded the 0x20000 update as 1.1.1 (pull request #220); it is 1.1.0 (#371), with the same
# files, hashes and patch sites under new names.
RENAMED_VERSIONS = {'1.1.1': '1.1.0'}


def migrate_state(ctx):
    """Bring a state an older setup wrote up to date; the extraction it recorded stays in both cases, and
    Extract.current and the full check of output another release kept (runner.Context.verify_kept) still test the
    files against the expected hashes.

    - A recorded update is read by its current name, and the extraction's record gets the key of the renamed
      expected file.
    - An extraction recorded with the key over the expected file's raw bytes (before #1625) gets the LF key when the
      file it was recorded from is this one: an install from a CRLF copy keeps its extraction."""
    old = ctx.state.get('version')
    record = ctx.state['steps'].get('extract')
    if old in RENAMED_VERSIONS:
        ctx.state['version'] = RENAMED_VERSIONS[old]
        if record:
            record['key'] = Extract().key(ctx)
        ctx.reporter.log(f'state: the update recorded as {old} is {ctx.state["version"]}')
    if record:   # an install made before 1.4.3 records no version and is 1.2.1 (game_version)
        step = Extract()
        key = step.key(ctx)
        if record.get('key') != key and record.get('key') == step.legacy_key(ctx):
            record['key'] = key
            ctx.reporter.log('state: the extraction key now reads the expected file as LF text')


def shader_list_text(layout):
    if layout.shader_list:
        return layout.shader_list.read_text(encoding='utf-8')
    try:
        return shader_list.history(layout.root / 'refs' / 'MacNativeGames')
    except subprocess.CalledProcessError:
        raise InstallError('prepare.shader_list_missing')


class Watch(threading.Thread):
    """Polls a measure() of bytes written while a long call runs and reports it as progress."""

    def __init__(self, reporter, step):
        super().__init__(daemon=True)
        self.reporter, self.step = reporter, step
        self.phase, self.measure, self.total = None, None, None
        self.stopped = threading.Event()

    def set(self, phase, measure=None, total=None):
        self.phase, self.measure, self.total = phase, measure, total
        self.reporter.progress(self.step, phase, 0 if total else None, total, 'bytes' if total else None, force=True)

    def run(self):
        while not self.stopped.wait(1.0):
            phase, measure, total = self.phase, self.measure, self.total
            if phase and measure:
                try:
                    done = min(measure(), total)
                except OSError:
                    continue
                self.reporter.progress(self.step, phase, done, total, 'bytes')

    def stop(self):
        self.stopped.set()


def size_of(paths):
    return sum(p.stat().st_size for p in paths if p.is_file())


# The Switch system shared fonts (runtime/ov_system.c): TotK falls back to them for Chinese, Korean and Traditional
# Chinese text. tools/vendor/macnativegames/extract_shared_fonts.py writes these names.
SHARED_FONTS = 'shared-fonts'
FONT_LANGUAGES = (*ini.NEED_SHARED_FONTS, 'auto')   # Automatic can resolve to Chinese or Korean.
SHARED_FONT_FILES = ('0-standard.bfttf', '1-chinese-simplified.bfttf', '2-chinese-simplified-extension.bfttf',
                     '3-chinese-traditional.bfttf', '4-korean.bfttf', '5-nintendo-extension.bfttf')
FONTS_NEED = 32 << 20     # the six BFTTF files and their manifest


def requested_lang(ctx):
    """An explicit choice wins. On resume/update the player may have changed the game language."""
    lang = getattr(ctx.options, 'lang', None)
    if lang or ctx.mode == 'install':
        return ini.canonical_language(lang)
    return ini.installed_language(ctx.dest, ctx.state)


def firmware_dir(value):
    """The firmware NCA folder behind a --firmware path: the folder itself, or its registered/ child (the emulators'
    layout, Contents/registered)."""
    if not value:
        return None
    path = Path(value)
    return path / 'registered' if (path / 'registered').is_dir() else path


def firmware_has_ncas(folder):
    """Whether folder holds firmware NCAs: .nca files, or the hashed directories with a 00 file (registered/)."""
    try:
        entries = list(Path(folder).iterdir())
    except OSError:
        return False
    return any((e.is_file() and e.suffix.lower() == '.nca') or (e.is_dir() and (e / '00').is_file()) for e in entries)


def firmware_stamp(folder):
    """A cheap identity of the firmware NCAs: names, sizes and mtimes, not their contents (the folder is ~326 MB)."""
    try:
        entries = sorted(Path(folder).iterdir())
    except OSError:
        return 'missing'
    rows = []
    for entry in entries:
        if entry.is_dir():
            file = entry / '00'
            if not file.is_file():
                continue
        elif not entry.is_file() or entry.suffix.lower() != '.nca':
            continue
        else:
            file = entry
        st = file.stat()
        rows.append((entry.name, st.st_size, st.st_mtime_ns))
    return rows


def shared_fonts_ready(dest):
    """Whether dest/shared-fonts holds a complete set that the game can load."""
    folder = Path(dest) / SHARED_FONTS
    return (folder / 'manifest.json').is_file() and all((folder / name).is_file() for name in SHARED_FONT_FILES)


# ---- 1. check

UPDATE_TITLE_ID = '0100F2C0115B6800'


def base_misuse(records):
    """Name why a file chosen as the base game holds an update or a combined package, or return None.

    The Meta NCA (content type 1) carries the package's own title id: the update's id (...800) for an update NSP, and
    several Meta NCAs mean base, update and DLC repacked into one file.
    """
    metadata = [r['title_id'] for r, _ in records if r['content_type'] == 1]
    if len(metadata) > 1:
        return 'check.base_combined'
    if UPDATE_TITLE_ID in metadata:
        return 'check.base_is_update'
    return None


UPDATE_MANIFEST = 'update-manifest.json'


def update_base_problem(ctx):
    """An update download (tools/make_release.py write_update_zip) is unpacked over the setup folder of an earlier full
    setup and carries update-manifest.json: the files it expects that folder to hold (python/, llvm/, runtime/deps/ and
    the pinned bin files), each with its size and SHA-256. Returns None when this is a full setup or the files match,
    else the message id and its parameters.

    The update zip leaves those files out because they are hundreds of megabytes and identical between releases; a
    mismatch means the update would run the new setup code on a toolchain it was not built with, so it is refused
    rather than risking a broken build."""
    root = ctx.layout.root
    manifest = root / UPDATE_MANIFEST
    if not manifest.is_file():
        return None
    try:
        record = json.loads(manifest.read_text(encoding='utf-8'))
        expect, version = record['expect'], str(record.get('version', ''))
        if not isinstance(expect, dict) or not expect:
            raise ValueError
    except (OSError, ValueError, KeyError, TypeError):
        return 'check.update_base_mismatch', {'version': '', 'paths': UPDATE_MANIFEST}
    missing, wrong, done = [], [], 0
    total = sum(int(w.get('size', 0)) for w in expect.values() if isinstance(w, dict))
    for rel, want in expect.items():
        path = PurePosixPath(rel)
        if not isinstance(want, dict) or not rel or path.is_absolute() or '..' in path.parts or '\\' in rel \
                or (path.parts and path.parts[0].endswith(':')):
            wrong.append(str(rel))
            continue
        try:
            st = (root / path).stat()
        except OSError:
            missing.append(rel)
            continue
        if st.st_size != want.get('size'):
            wrong.append(rel)
            continue
        done += st.st_size
        if file_sha256(root / path) != want.get('sha256'):
            wrong.append(rel)
        ctx.reporter.progress('check', 'update_files', min(done, total), total, 'bytes')
    if not missing and not wrong:
        ctx.update_manifest = manifest   # Cleanup deletes it: it guards this one update, not later runs
        return None
    if len(missing) == len(expect):
        return 'check.update_needs_base', {'version': version}
    return 'check.update_base_mismatch', {'version': version, 'paths': ', '.join((missing + wrong)[:3])}


class Check(Step):
    id = 'check'
    always = True

    def key(self, ctx):
        # The compile step fingerprints the CPU level, and every key is computed before a step runs: probe the host
        # here, once, so both steps see the same answer (the check step itself is always run). A failed probe is
        # reported by run(), where the error names this step.
        try:
            self.host(ctx)
        except InstallError:
            pass
        return ''

    def run(self, ctx):
        layout, rep, dest = ctx.layout, ctx.reporter, ctx.dest
        problem = update_base_problem(ctx)
        if problem:
            raise InstallError(*problem)
        missing = layout.missing(getattr(ctx, 'cpu', 'v3'))
        if missing:
            raise InstallError('check.release_incomplete', paths=missing[:5])
        if dest.exists() and not dest.is_dir():
            raise InstallError('check.dest_not_folder', path=str(dest))
        # A temp folder inside the install folder (installer/cli.py) is ours. A totk.ini alone is the player's settings
        # (RecompLauncher writes its settings there before the first setup run): Cleanup's ini.write keeps its lines.
        own = (ctx.temp, *ctx.temp.parents, dest / 'totk.ini')
        if ctx.mode == 'install' and dest.is_dir() and any(p not in own for p in dest.iterdir()):
            raise InstallError('check.dest_not_empty', path=str(dest))
        lang = requested_lang(ctx)
        if not lang:
            raise InstallError('check.lang_missing')
        if lang not in ini.LANGUAGE_CHOICES:
            raise InstallError('check.lang_unknown', lang=lang, known=', '.join(ini.LANGUAGE_CHOICES))
        firmware = firmware_dir(getattr(ctx.options, 'firmware', None))
        if firmware is not None:
            if not firmware.is_dir():
                raise InstallError('check.firmware_missing', path=str(firmware))
            if not firmware_has_ncas(firmware):
                raise InstallError('check.firmware_empty', path=str(firmware))
        if lang in FONT_LANGUAGES:
            if firmware is None:
                if lang in ini.NEED_SHARED_FONTS:
                    rep.warning('warn.lang_needs_fonts', lang=lang)
            elif not shared_fonts_ready(dest):
                keys = getattr(ctx.options, 'keys', None)
                if not keys or not Path(keys).is_file():
                    raise InstallError('check.fonts_keys_needed')
                try:
                    key_values = load_keys(Path(keys))
                except (ValueError, OSError, UnicodeDecodeError):
                    raise InstallError('check.keys_unreadable') from None
                if 'header_key' not in key_values:
                    raise InstallError('check.keys_no_header_key')
        if (sys.platform == 'linux' and ctx.will_run('prepare_shaders')
                and not (os.environ.get('DISPLAY') or os.environ.get('WAYLAND_DISPLAY'))):
            # totk --prepare-shaders opens a window and needs a present-capable queue family; without a display it
            # fails after lift and compile (~15 min), so stop here
            raise InstallError('check.no_display')
        ctx.lang = lang
        ctx.temp.mkdir(parents=True, exist_ok=True)

        rep.progress('check', 'host', force=True)
        rep.log(f'processor: {processor_name()}, {os.cpu_count()} threads')
        self.host(ctx)
        rep.progress('check', 'verify', force=True)
        ctx.verify_kept('check')
        ncas = 0
        if ctx.will_run('extract'):
            rep.progress('check', 'inputs', force=True)
            ncas = self.inputs(ctx)
        self.space(ctx, ncas)
        if ctx.will_run('extract'):
            rep.progress('check', 'versions', force=True)
            self.versions(ctx)
        return {}

    def host(self, ctx):
        """Builds and runs the host check once per run: key() asks first and run() reports, so a failure is kept on
        ctx and raised again rather than a crashing probe and its retries running twice."""
        if getattr(ctx, 'host', None) is not None:
            return
        if getattr(ctx, 'host_error', None) is not None:
            raise ctx.host_error
        try:
            self.check_host(ctx)
        except InstallError as e:
            ctx.host_error = e
            raise

    def check_host(self, ctx):
        layout, work = ctx.layout, ctx.temp / 'check'
        glibc = linux_glibc()
        if glibc and glibc < GLIBC_NEEDED and not layout.dev:
            raise InstallError('check.glibc_old', version='.'.join(map(str, glibc)),
                               need='.'.join(map(str, GLIBC_NEEDED)))
        work.mkdir(parents=True, exist_ok=True)
        exe = work / ('hostcheck' + EXE)
        command = [str(layout.clang), '-O1', str(HOSTCHECK), '-o', str(exe)]
        if layout.deps:
            command += ['-I', str(layout.deps / 'include')]
        if layout.sysroot:
            command += [f'--sysroot={layout.sysroot}', '-fuse-ld=lld']
        if os.name != 'nt':
            command.append('-ldl')
        r = subprocess.run(command, capture_output=True, text=True, errors='replace')
        if r.returncode:
            ctx.reporter.log(r.stdout + r.stderr)
            raise InstallError('check.toolchain_broken', detail=(r.stderr or r.stdout).strip()[-400:])
        host = self.probe_host(ctx, exe)
        if not host['x86_64_v2']:
            raise InstallError('check.cpu_too_old')
        # Before lift and compile: the game would not start without these (LIBRARY_PACKAGES); a repository build links
        # the system's own libraries
        missing = [] if layout.dev else missing_libraries(layout.dlls)
        if missing:
            raise InstallError('check.libraries_missing', libraries=', '.join(missing),
                               packages=library_packages(missing))
        # v3 is the faster build; v2 runs on CPUs without AVX2/FMA (runtime/fma.c supplies the fused multiply-add).
        ctx.cpu = 'v3' if host['x86_64_v3'] else 'v2'
        if not host['loader']:
            raise InstallError('check.vulkan_missing')
        devices = host['devices']
        if not devices:
            raise InstallError('check.vulkan_no_device')
        if not any(tuple(d['api'][:2]) >= (1, 3) for d in devices):
            raise InstallError('check.vulkan_too_old',
                               devices=', '.join(f'{d["name"]} ({d["api"][0]}.{d["api"][1]})' for d in devices))
        kernel = linux_kernel()
        if kernel and kernel < (6, 7):
            # Without userfaultfd's asynchronous write protection nothing tracks the CPU's writes: the game copies whole
            # pools to the GPU at each submit and its texture checks see every page as changed (docs/building.md, Linux)
            ctx.reporter.warning('warn.kernel_old', version='.'.join(map(str, kernel)))
        ctx.host = host

    # Windows refuses to start a program a policy does not trust (issue #875): Smart App Control and other App Control
    # policies (4551 "An Application Control policy has blocked this file"; 4556-4559 and 4580-4583 the same with the
    # reputation verdict, among them 4559 "Unable to contact reputation service for unknown file"), group policy (1260
    # "This program is blocked by group policy") and an antivirus that flags or removes the file (225, 226). hostcheck
    # is the first program the setup builds on this PC; totk.exe is built the same way and unsigned too, so the install
    # cannot go on.
    BLOCKED_WINERRORS = {225, 226, 1260, 4551, 4556, 4557, 4558, 4559, 4580, 4581, 4582, 4583}
    LAYER_TRIES = 16   # implicit layers tried one by one in the search for the one that crashes the probe

    def probe_host(self, ctx, exe):
        """Runs the host check check_host() built and returns its JSON. A probe that crashes inside Vulkan is run again
        with the implicit Vulkan layers off (VK_LOADER_LAYERS_DISABLE=~implicit~, Vulkan loader 1.3.234 or later):
        overlays, recorders and tuning tools install such layers, and a broken one kills every Vulkan program at
        vkCreateInstance (issue #1345, exit code 0xC0000005 after "Checking the processor and the graphics card").
        When that run passes, each listed layer is turned off alone to name the one that crashes. The install stops
        either way: totk.exe --prepare-shaders in the prepare step and the game itself load the same layers
        (runtime/vk_device.c create_instance), so going on would fail after lift and compile."""
        rep = ctx.reporter
        r = self.run_probe(exe)
        # The JSON can be complete before vkDestroyInstance crashes. Only a successful exit proves this run passed,
        # including the retries below that diagnose implicit layers.
        host = parse_host(r.stdout) if r.returncode == 0 else None
        if host is not None:
            rep.log(f'host: {r.stdout.strip()}')
            return host
        code = exit_code(r.returncode)
        rep.log(f'host: the check stopped with exit code {code}; it printed {r.stdout.strip()!r}')
        if '"loader": true' not in r.stdout:
            raise InstallError('check.host_probe_failed', code=code)
        retry = self.run_probe(exe, dict(os.environ, VK_LOADER_LAYERS_DISABLE='~implicit~'))
        if retry.returncode != 0 or parse_host(retry.stdout) is None:
            rep.log(f'host: without implicit Vulkan layers too: exit code {exit_code(retry.returncode)}, '
                    f'{retry.stdout.strip()!r}')
            raise InstallError('check.vulkan_crash', code=code)
        layers = implicit_vulkan_layers()
        rep.log(f'host: passes with the implicit Vulkan layers off; installed: '
                f'{", ".join(f"{n} ({p})" for n, p in layers) or "none listed"}')
        culprits = []
        for name, path in layers[:self.LAYER_TRIES]:
            candidate = self.run_probe(exe, dict(os.environ, VK_LOADER_LAYERS_DISABLE=name))
            if candidate.returncode == 0 and parse_host(candidate.stdout) is not None:
                culprits.append((name, path))
        if culprits:
            rep.log(f'host: passes without {", ".join(n for n, _ in culprits)}')
            raise InstallError('check.vulkan_layer_crash', code=code,
                               layers=', '.join(f'{n} ({p})' for n, p in culprits),
                               disable=','.join(n for n, _ in culprits))
        raise InstallError('check.vulkan_layers_crash', code=code,
                           layers=', '.join(f'{n} ({p})' for n, p in layers) or '?')

    def run_probe(self, exe, env=None):
        try:
            return subprocess.run([str(exe)], capture_output=True, text=True, errors='replace', env=env)
        except OSError as e:
            if getattr(e, 'winerror', None) in self.BLOCKED_WINERRORS:
                raise InstallError('check.host_blocked', path=str(exe), detail=e.strerror or str(e)) from None
            raise InstallError('check.host_probe_failed',
                               code=f'{getattr(e, "winerror", None) or e.errno}: {e.strerror or e}') from None

    def inputs(self, ctx):
        """Open both files with the keys as the extraction will. Returns the bytes of both Program NCAs."""
        o = ctx.options
        for name in ('base', 'update', 'keys'):
            path = getattr(o, name)
            if not path:
                raise InstallError('check.inputs_needed')
            if not Path(path).is_file():
                raise InstallError('check.input_missing', input=name, path=str(path))
        try:
            keys = load_keys(Path(o.keys))
        except (ValueError, OSError, UnicodeDecodeError):
            raise InstallError('check.keys_unreadable') from None
        if 'header_key' not in keys:
            raise InstallError('check.keys_no_header_key')
        self.unpack(ctx)
        total = 0
        for name, is_update in (('base', False), ('update', True)):
            path = game_file(ctx, name)
            with path.open('rb') as f:
                total += self.open_input(f, path, keys, name, is_update)
        del keys
        return total

    def unpack(self, ctx):
        """Unpack an NSZ or XCZ (a game file compressed by the nsz tool) into <temp>/unpacked/<base|update>.nsp with
        tools/ncz.py, which checks every NCA against its hash; the extraction then reads that NSP. An earlier run's NSP
        of the same file is reused. The extract step removes the folder once it is done."""
        o, rep, folder = ctx.options, ctx.reporter, ctx.temp / 'unpacked'
        ctx.unpacked = {}
        jobs = []
        for name in ('base', 'update'):
            path = Path(getattr(o, name))
            try:
                found = ncz.compressed(path)
                if found is None:
                    continue
                if name == 'update' and found[0] != 'nsz':
                    raise InstallError('check.update_not_nsp')
                size = ncz.unpacked_size(path)
            except ValueError as e:
                raise_if_damaged(e, name, path)
                raise InstallError('check.not_game_file', input=name) from None
            st = path.stat()
            jobs.append((name, path, size, f'{path.resolve()}\n{st.st_size}\n{st.st_mtime_ns}\n{size}\n'))
        if not jobs:
            remove(folder)
            return
        done = []
        for name, path, size, tag in jobs:
            target, stamp = folder / f'{name}.nsp', folder / f'{name}.source'
            try:
                if target.stat().st_size == size and stamp.read_text(encoding='utf-8') == tag:
                    done.append(name)
                    ctx.unpacked[name] = target
            except OSError:
                pass
        need = sum(size for name, _, size, _ in jobs if name not in done)
        free, _ = free_bytes(folder)
        rep.log(f'unpack: {", ".join(name for name, *_ in jobs)}: {need / GiB:.1f} GiB to write, '
                f'{free / GiB:.1f} free')
        if need > free:
            raise InstallError('check.disk_space', path=str(folder), need_gb=round(need / 1e9, 1),
                               free_gb=round(free / 1e9, 1))
        for name, path, size, tag in jobs:
            if name in done:
                continue
            target, stamp = folder / f'{name}.nsp', folder / f'{name}.source'
            remove(stamp)
            try:
                folder.mkdir(parents=True, exist_ok=True)
                ncz.unpack(path, target, lambda d, t, n=name: rep.progress('check', 'unpack_' + n, d, t, 'bytes'))
                stamp.write_text(tag, encoding='utf-8')
            except ncz.DamagedFile as e:
                raise InstallError('check.input_damaged', input=name, path=str(e.path), detail=e.detail) from None
            except ValueError as e:
                raise_if_damaged(e, name, path)
                raise InstallError('check.unpack_failed', input=name, detail=str(e)) from None
            except OSError as e:
                raise InstallError('check.unpack_failed', input=name, detail=str(e)) from None
            ctx.unpacked[name] = target

    @staticmethod
    def open_input(f, path, keys, name, is_update):
        try:
            kind, entries = container_entries(f, path.stat().st_size)
        except ValueError as e:
            raise_if_damaged(e, name, path)
            raise InstallError('check.not_game_file', input=name) from None
        if is_update and kind != 'nsp':
            raise InstallError('check.update_not_nsp')
        try:
            tickets = common_tickets(f, entries)
        except ValueError as e:
            if 'Personalized' in str(e):
                raise InstallError('check.ticket_personalized', input=name) from None
            raise_if_damaged(e, name, path)
            raise InstallError('check.file_unreadable', input=name, detail=str(e)) from None
        try:
            records = nca_inventory(f, entries, keys)
        except ValueError as e:
            if 'NCA3' in str(e):
                raise InstallError('check.keys_wrong', input=name) from None
            raise_if_damaged(e, name, path)
            raise InstallError('check.file_unreadable', input=name, detail=str(e)) from None
        try:
            record, header = program_nca(records, update=is_update)
        except ValueError as e:
            if is_update and 'BKTR' in str(e):
                raise InstallError('check.update_is_base') from None
            if not is_update:
                reason = base_misuse(records)
                if reason:
                    raise InstallError(reason) from None
            raise InstallError('check.update_not_totk' if is_update else 'check.base_not_totk', detail=str(e)) from None
        try:
            nca_ctr_key(header, keys, tickets)
        except ValueError as e:
            if 'ticket' in str(e):
                raise InstallError('check.ticket_missing', input=name) from None
            raise InstallError('check.keys_too_old', input=name,
                               generation=max(header[0x206], header[0x220])) from None
        return record['size']

    def space(self, ctx, ncas):
        dest_need = temp_need = 0
        if ctx.will_run('extract'):
            # the update is identified after this estimate: the larger RomFS of the supported ones
            dest_need += max(extract.load_expected()[v]['romfs']['size'] for v in SUPPORTED) + ncas
            romfs = ctx.dest / 'romfs' / 'romfs.bin'
            if romfs.is_file():   # a resumed extraction replaces it
                dest_need -= romfs.stat().st_size
        if ctx.will_run('fonts'):
            dest_need += FONTS_NEED
        if ctx.will_run('kit') and layouts.uses_kit(ctx.layout):
            dest_need += KIT_NEED
        if ctx.will_run('romfs_patches') or ctx.will_run('prepare_shaders') or ctx.will_run('extract'):
            dest_need += DEST_EXTRA
        if ctx.will_run('lift') or ctx.will_run('compile'):
            temp_need += TEMP_NEED
        dest_free, dest_dev = free_bytes(ctx.dest)
        temp_free, temp_dev = free_bytes(ctx.temp)
        ctx.reporter.log(f'space: install folder needs {dest_need / GiB:.1f} GiB of {dest_free / GiB:.1f} free, '
                         f'temp folder {temp_need / GiB:.1f} GiB of {temp_free / GiB:.1f}')
        if dest_dev == temp_dev:
            dest_need += temp_need
            temp_need = 0
        ctx.reporter.emit('space', dest=str(ctx.dest), need=dest_need, free=dest_free, temp=str(ctx.temp),
                          temp_need=temp_need, temp_free=temp_free, same_disk=dest_dev == temp_dev)
        for path, need, free in ((ctx.dest, dest_need, dest_free), (ctx.temp, temp_need, temp_free)):
            if need > free:
                raise InstallError('check.disk_space', path=str(path), need_gb=round(need / 1e9, 1),
                                   free_gb=round(free / 1e9, 1))

    def versions(self, ctx):
        """Extract both ExeFS into the temp folder (verifying every block) and identify the versions by hash."""
        o, work = ctx.options, ctx.temp / 'check'
        logs = ctx.temp / 'logs'
        logs.mkdir(parents=True, exist_ok=True)
        versions = extract.load_expected()
        for name, is_update in (('base', False), ('update', True)):
            out = work / name
            remove(out)
            try:
                extract.extract_exefs(game_file(ctx, name), Path(o.keys), out, logs, update=is_update)
            except extract.DamagedFile as e:
                raise InstallError('check.input_damaged', input=name, path=str(getattr(o, name)),
                                   detail=e.detail) from None
            except ValueError:
                raise InstallError('check.exefs_failed', input=name, log=str(logs / f'extract_exefs-{name}.log')) \
                    from None
        problems = extract.exefs_problems(work / 'base' / 'exefs', versions['1.0.0'])
        if problems:
            raise InstallError('check.base_wrong_version', modules=', '.join(problems))
        try:
            found = extract.identify_update(work / 'update' / 'exefs', versions)['display_version']
        except ValueError:
            found = 'unknown'
        if found not in SUPPORTED:
            raise InstallError('check.update_wrong_version', found=found, wanted=' / '.join(SUPPORTED))
        if found != game_version(ctx):   # another update than the recorded one: every step builds again from it
            ctx.reporter.log(f'check: update {found} (recorded {game_version(ctx)})')
            ctx.state['version'] = found
            ctx.keys = {}
            ctx.plan(ctx.forced | {'extract', 'lift', 'compile', 'romfs_patches', 'prepare_shaders'})
        ctx.state['version'] = found


# ---- 1b. build kit

def same_file(src, old):
    """Whether old holds src's bytes, by size and content. The timestamps cannot decide: an update zip stamps every
    file with the same time, and a changed file can keep its size."""
    try:
        a, b = src.stat(), old.stat()
        return a.st_size == b.st_size and filecmp.cmp(src, old, shallow=False)
    except OSError:
        return False


def reuse_file(old, dst):
    """Put old in dst with its bytes and timestamp, not a fresh copy: a hard link on a file system that has them, else a
    copy2 that keeps the timestamp. Ninja compares timestamps, so rewritten files would recompile the lifted C."""
    try:
        os.link(old, dst)
    except OSError:
        shutil.copy2(old, dst)


def unchanged_kit_files(files, root, kit, manifest, old_manifest):
    """The set of files rel (relative to root) whose old kit file can be reused: the two release manifests name the
    same size and SHA-256 for it; without one of them, the files themselves are compared."""
    reusable = set()
    for f in files:
        rel = f.relative_to(root).as_posix()
        want, have = (manifest or {}).get(rel), (old_manifest or {}).get(rel)
        if want and have and want.get('size') == have.get('size') and want.get('sha256') == have.get('sha256'):
            reusable.add(rel)
        elif (manifest is None or old_manifest is None) and same_file(f, kit / rel):
            reusable.add(rel)
    return reusable


class Kit(Step):
    """The build kit (installer/layout.py, Windows release): the release folder without TotK-Setup.exe, copied into
    <install>/build-kit. Every step after this one runs its tools from there (settle), and the game's rebuild for its
    mods starts the setup window from there, so the setup folder can go once the install is done and the install
    folder can move. A newer setup replaces the kit; the kit's own rebuild keeps it. The steps' keys fingerprint file
    contents, not paths, so the kit, a copy of the setup's files, keeps every step the setup recorded.

    An update reuses the files that did not change from the old kit: release-files.json names every file's size and
    SHA-256, and an unchanged file is hard-linked (or copied with its old timestamp) instead of rewritten, so Ninja
    sees the same mtimes and recompiles nothing. Without the old kit's list (an install made before it existed) the
    files themselves are compared."""

    id = 'kit'

    def key(self, ctx):
        return fingerprint('kit-1', ctx.layout.release if layouts.uses_kit(ctx.layout) else 'none')

    def current(self, ctx, record):
        if not layouts.uses_kit(ctx.layout):
            return True
        kit = layouts.kit_folder(ctx.dest)
        if not layouts.is_release(kit):
            return False
        found = layouts.release_layout(kit)
        return found.release == ctx.layout.release and not found.missing(getattr(ctx, 'cpu', 'v3'))

    def run(self, ctx):
        layout, rep = ctx.layout, ctx.reporter
        if not layouts.uses_kit(layout):
            return {}
        kit = layouts.kit_folder(ctx.dest)
        if layout.root.resolve() == kit.resolve():   # the kit's own rebuild: it is in place
            return {}
        new, old = kit.with_name(layouts.KIT + '.new'), kit.with_name(layouts.KIT + '.old')
        try:
            # A previous swap may have stopped between renames. Restore the installed tools before cleanup can fail.
            if kit.exists():
                retrying(lambda: remove(old), rep, f'delete {old}')
            elif old.exists():
                retrying(lambda: os.replace(old, kit), rep, f'put back {kit}')
            retrying(lambda: remove(new), rep, f'delete {new}')   # what a cancelled or failed run left
        except OSError as e:
            raise InstallError('kit.in_use', path=str(e.filename or old)) from None
        files = []
        for name in layouts.KIT_ITEMS:
            src = layout.root / name
            if src.is_dir():
                files += [f for f in sorted(src.rglob('*')) if f.is_file() and '__pycache__' not in f.parts]
            elif src.is_file():
                files.append(src)
        # The release's own file list: the kit keeps it, so the next setup can reuse the files this one leaves in place
        listed = layout.root / release_manifest.NAME
        if listed.is_file():
            files.append(listed)
        new_record = release_manifest.load(layout.root)
        old_record = release_manifest.load(kit)
        manifest = new_record['files'] if new_record else None
        old_manifest = old_record['files'] if old_record else None
        reusable = unchanged_kit_files(files, layout.root, kit, manifest, old_manifest)
        total, done = size_of(files), 0
        rep.progress('kit', 'copy', 0, total, 'bytes', force=True)
        try:
            for f in files:
                rel = f.relative_to(layout.root)
                dst = new / rel
                dst.parent.mkdir(parents=True, exist_ok=True)
                if rel.as_posix() in reusable:
                    reuse_file(kit / rel, dst)   # the old file's timestamp: an unchanged object stays unchanged
                else:
                    shutil.copy2(f, dst)
                done += f.stat().st_size
                rep.progress('kit', 'copy', done, total, 'bytes')
        except OSError as e:
            raise InstallError('kit.copy_failed', path=str(e.filename or new), detail=str(e)) from None
        # An open rebuild window, or a layout generator the game's settings menu started, holds files of the old kit:
        # then nothing is replaced, and the message asks to close the game and run the setup again
        # A scanner or indexer holding a file of build-kit.new blocks the rename for a few seconds, so each failed swap
        # puts the old kit back and the swap is tried again for up to KIT_RETRY_SECONDS.
        def swap():
            moved = False
            try:
                if kit.exists():
                    os.replace(kit, old)
                    moved = True
                os.replace(new, kit)
            except BaseException:
                # Ctrl+C/installer cancellation must put the installed tools back too, then propagate.
                if moved and not kit.exists():
                    retrying(lambda: os.replace(old, kit), rep, f'put back {kit}')   # the game keeps the kit it had
                raise
        try:
            retrying(swap, rep, f'replace {kit}')
        except OSError:
            raise InstallError('kit.in_use', path=str(kit)) from None
        try:
            retrying(lambda: remove(old), rep, f'delete {old}', seconds=10)
        except OSError as e:
            rep.log(f'kit: the old kit stays until the next run: {e}')
        rep.log(f'kit: {len(files)} files, {total / GiB:.2f} GiB in {kit}')
        return {'bytes': total}

    def settle(self, ctx):
        if not layouts.uses_kit(ctx.layout):
            return
        kit = layouts.kit_folder(ctx.dest).resolve()
        if ctx.layout.root.resolve() != kit:
            ctx.layout = layouts.release_layout(kit)
            ctx.reporter.log(f'kit: the next steps run from {kit}')


def adopt_old_temp(layout, dest, temp):
    """An install by a setup before the build kit has its temp folder (generated C, lift cache, objects) in that
    setup's folder: <setup>/temp/<install name>-<hash>, the setup build-cache/rebuild.txt names. The first run of a
    setup with the build kit moves it into the install folder when both are on one disk, and the steps' keys decide
    what of it still holds. On another disk the new temp folder starts empty: an update recompiles everything anyway
    (the compiler's path is in every compile command), so a copy would save only part of the lift.
    Runs before the run's log opens in temp; returns the line for the log, None when there was nothing to move."""
    if not layouts.uses_kit(layout) or temp != dest / layouts.TEMP_IN_DEST or temp.exists():
        return None
    try:
        lines = (dest / 'build-cache' / 'rebuild.txt').read_text(encoding='utf-8').splitlines()
    except OSError:
        return None
    if len(lines) < 4 or lines[1] != '-c' or not os.path.isabs(lines[3]):
        return None
    old = layouts.temp_folder(Path(lines[3]) / 'temp', dest)
    if not (old / 'gen').is_dir():
        return None
    try:
        temp.parent.mkdir(parents=True, exist_ok=True)
        os.replace(old, temp)
        return f'temp: moved the temp folder of the setup in {lines[3]} to {temp}'
    except OSError as e:
        return f'temp: the temp folder {old} stays where it is ({e}); {temp} starts empty'


# ---- 2. fonts

class Fonts(Step):
    """The Switch system fonts for Chinese, Korean and Traditional Chinese text (tools/extract_fonts.py, which runs the
    vendored extract_shared_fonts.py). The firmware folder is optional: without it the setup warns and the game runs
    with those glyphs missing. The extraction verifies the firmware NCAs and writes the six BFTTF files the console
    puts in shared memory."""

    id = 'fonts'

    def key(self, ctx):
        lang = requested_lang(ctx)
        if lang not in FONT_LANGUAGES:
            return fingerprint('fonts-1', 'not-needed')
        firmware = firmware_dir(getattr(ctx.options, 'firmware', None))
        if firmware is None:
            return fingerprint('fonts-1', 'no-firmware')
        return fingerprint('fonts-1', lang, str(firmware), firmware_stamp(firmware))

    def current(self, ctx, record):
        target = ctx.dest / SHARED_FONTS
        if not target.exists() and target.with_name(SHARED_FONTS + '.old').exists():
            return False
        if requested_lang(ctx) not in FONT_LANGUAGES or not getattr(ctx.options, 'firmware', None):
            return True
        return shared_fonts_ready(ctx.dest)

    def verify(self, ctx, record):
        # An update run may omit --firmware; the installed set still has to be there for these languages.
        if requested_lang(ctx) in FONT_LANGUAGES:
            if requested_lang(ctx) == 'auto' and not getattr(ctx.options, 'firmware', None):
                return True
            return shared_fonts_ready(ctx.dest)
        return True

    def run(self, ctx):
        target = ctx.dest / SHARED_FONTS
        new, old = target.with_name(SHARED_FONTS + '.new'), target.with_name(SHARED_FONTS + '.old')
        # Recover a run stopped between the two renames, even when this run needs no extraction.
        try:
            if not target.exists() and old.exists():
                os.replace(old, target)
        except OSError as e:
            raise InstallError('fonts.copy_failed', path=str(target), detail=str(e)) from None
        lang = getattr(ctx, 'lang', None) or requested_lang(ctx)
        if lang not in FONT_LANGUAGES:
            return {}
        firmware = firmware_dir(getattr(ctx.options, 'firmware', None))
        if firmware is None:
            return {}   # Check warned: the game runs, some text may not show
        keys = getattr(ctx.options, 'keys', None)
        if not keys:
            raise InstallError('check.fonts_keys_needed')
        out = ctx.temp / 'shared-fonts'
        remove(out)
        ctx.reporter.progress('fonts', 'extract', force=True)
        tool = ctx.layout.tools / 'vendor' / 'macnativegames' / 'extract_shared_fonts.py'
        code, log = run_tool(ctx, 'fonts', tool, ['--keys', keys, '--firmware', firmware, '--output', out])
        if code:
            detail = ''
            try:
                detail = log.read_text(encoding='utf-8', errors='replace').strip().splitlines()[-1][:300]
            except (OSError, IndexError):
                pass
            raise InstallError('fonts.failed', code=code, detail=detail, log=str(log))
        missing = [name for name in SHARED_FONT_FILES if not (out / name).is_file()]
        if missing or not (out / 'manifest.json').is_file():
            raise InstallError('fonts.incomplete', files=', '.join(missing) or 'manifest.json')
        ctx.reporter.progress('fonts', 'copy', force=True)

        def clean(path):
            try:
                remove(path)
            except OSError as e:
                ctx.reporter.log(f'fonts: could not remove {path}: {e}')

        try:
            ctx.dest.mkdir(parents=True, exist_ok=True)
            remove(new)
            # Stage on the destination's volume: the extraction may have used a different --temp drive.
            shutil.copytree(out, new)
            remove(old)   # target is present whenever an earlier backup needed recovery
            if target.exists():
                os.replace(target, old)
            os.replace(new, target)
        except (OSError, KeyboardInterrupt) as e:
            if not target.exists() and old.exists():
                try:
                    os.replace(old, target)
                except OSError as rollback_error:
                    ctx.reporter.log(f'fonts: the previous set remains in {old}: {rollback_error}')
            clean(new)
            if isinstance(e, KeyboardInterrupt):
                raise
            raise InstallError('fonts.copy_failed', path=str(target), detail=str(e)) from None
        clean(old)
        clean(out)
        return {'files': len(SHARED_FONT_FILES)}


# ---- 3. extract

class Extract(Step):
    id = 'extract'

    def key(self, ctx):
        # The output is whatever matches the expected hashes, whichever files and tools produced it. The expected
        # file is read as LF text: a release unpacked with CRLF must not discard an extraction made from LF (#1625).
        return fingerprint('extract-1', TextFile(ctx.layout.expected(game_version(ctx))))

    def legacy_key(self, ctx):
        """The key before #1625, over the expected file's raw bytes: what an install from a CRLF copy recorded."""
        return fingerprint('extract-1', ctx.layout.expected(game_version(ctx)))

    def current(self, ctx, record):
        # Another update file than the recorded one (1.2.1 -> 1.4.3) extracts again; the check then identifies it.
        update, known = getattr(ctx.options, 'update', None), ctx.state['inputs'].get('update')
        if update and known and Path(update).is_file():
            st = Path(update).stat()
            if (st.st_size, st.st_mtime_ns) != (known.get('size'), known.get('mtime_ns')) \
                    and file_sha256(Path(update)) != known.get('sha256'):
                return False
        expected = expected_update(ctx)
        romfs = ctx.dest / 'romfs'
        if extract.exefs_problems(ctx.dest / 'exefs', expected) or not extract.romfs_verified(romfs, expected):
            return False
        # Only the size decides here: a copy to another file system or OS keeps the bytes but not always the exact
        # timestamp (#1625: 3.9 ms apart). A timestamp that differs makes unconfirmed() ask for the full hash instead.
        return (romfs / 'romfs.bin').stat().st_size == record.get('romfs_size')

    def unconfirmed(self, ctx, record):
        try:
            return (ctx.dest / 'romfs' / 'romfs.bin').stat().st_mtime_ns != record.get('romfs_mtime_ns')
        except OSError:
            return True   # verify() then reports the missing image as a failed check

    def verify_on_release_change(self, ctx, record):
        # current() already checked the ExeFS modules and the RomFS index.json against the expected hashes, and the
        # image's size; unconfirmed() asks for the full hash when the timestamp differs (a copy to another file
        # system). A release change alone does not need the 17 GB image hashed again on every update.
        return False

    def verify(self, ctx, record):
        image = ctx.dest / 'romfs' / 'romfs.bin'
        rep = ctx.reporter
        mtime = image.stat().st_mtime_ns
        digest = file_sha256(image, lambda d, t: rep.progress('check', 'verify_romfs', d, t, 'bytes'))
        if digest != expected_update(ctx)['romfs']['sha256']:
            return False
        record['romfs_mtime_ns'] = mtime   # confirmed: the next run takes the cheap check again
        return True

    def run(self, ctx):
        o, dest, rep = ctx.options, ctx.dest, ctx.reporter
        expected = expected_update(ctx)
        keys = Path(o.keys)
        inputs = {}
        for name, path in (('base', Path(o.base)), ('update', Path(o.update))):
            known = ctx.state['inputs'].get(name, {})
            st = path.stat()
            if known.get('size') == st.st_size and known.get('mtime_ns') == st.st_mtime_ns and known.get('sha256'):
                inputs[name] = known
                continue
            digest = file_sha256(path, lambda d, t, n=name: rep.progress('extract', 'hash_' + n, d, t, 'bytes'))
            inputs[name] = {'name': path.name, 'size': st.st_size, 'mtime_ns': st.st_mtime_ns, 'sha256': digest}
        ctx.state['inputs'] = inputs
        ctx.save()
        base, update = game_file(ctx, 'base'), game_file(ctx, 'update')

        dest.mkdir(parents=True, exist_ok=True)
        for stale in dest.glob('update-merge-*'):   # a killed merge leaves its NCA copies (and key copies) behind
            remove(stale)
        rep.progress('extract', 'exefs', force=True)
        staged = ctx.temp / 'check' / 'update' / 'exefs'
        if not staged.is_dir():
            remove(ctx.temp / 'check' / 'update')
            try:
                extract.extract_exefs(update, keys, ctx.temp / 'check' / 'update', ctx.temp / 'logs', update=True)
            except extract.DamagedFile as e:
                raise InstallError('check.input_damaged', input='update', path=str(o.update), detail=e.detail) from None
            except ValueError:
                raise InstallError('check.exefs_failed', input='update',
                                   log=str(ctx.temp / 'logs' / 'extract_exefs-update.log')) from None
        remove(dest / 'exefs')
        shutil.move(staged, dest / 'exefs')
        problems = extract.exefs_problems(dest / 'exefs', expected)
        if problems:
            raise InstallError('extract.exefs_mismatch', version=game_version(ctx), modules=', '.join(problems))
        if extract.sha256(dest / 'exefs' / 'main.npdm') != expected['exefs_sha256']['main.npdm']:
            rep.warning('warn.npdm_differs', version=game_version(ctx))

        romfs = dest / 'romfs'
        if self.id in ctx.forced:
            remove(romfs)   # the full hash failed: index.json still claims the extraction's hash
        if not extract.romfs_verified(romfs, expected):
            self.merge(ctx, base, update, keys, romfs, expected)
        report = json.loads((romfs / 'index.json').read_text())
        if report['romfs_size'] != expected['romfs']['size'] or report['romfs_sha256'] != expected['romfs']['sha256']:
            raise InstallError('extract.romfs_mismatch', version=game_version(ctx), size=report['romfs_size'],
                               sha256=report['romfs_sha256'][:16])
        (dest / 'profile').mkdir(exist_ok=True)
        remove(ctx.temp / 'unpacked')   # the NSPs unpacked from an NSZ or XCZ (Check.unpack)
        st = (romfs / 'romfs.bin').stat()
        return {'romfs_size': st.st_size, 'romfs_mtime_ns': st.st_mtime_ns}

    def merge(self, ctx, base, update, keys, romfs, expected):
        dest, logs = ctx.dest, ctx.temp / 'logs'
        ncas = extract.merge_space(base, update, keys)
        watch = Watch(ctx.reporter, 'extract')

        def phase(name):
            if name == 'copy':
                watch.set('copy', lambda: size_of(dest.glob('update-merge-*/*.nca')), ncas)
            elif name == 'merge':
                watch.set('merge', lambda: size_of(dest.glob('update-merge-*/result/romfs.bin')),
                          expected['romfs']['size'])
            else:
                watch.set(name)

        watch.start()
        try:
            extract.merge_update_romfs(base, update, keys, ctx.layout.hactool, romfs, logs, phase=phase)
        except extract.DamagedFile as e:
            name = 'base' if e.path == base else 'update'
            raise InstallError('check.input_damaged', input=name, path=str(getattr(ctx.options, name)),
                               detail=e.detail) from None
        except ValueError as e:
            raise InstallError('extract.romfs_merge_failed', detail=str(e), log=str(logs / 'merge_romfs-'
                                                                                     f'{dest.name}.log')) from None
        finally:
            watch.stop()


# ---- 3b. merge_mods (native .tkcl merger via totk_tkmerge)


# ---- 3b. Recomp no-cel-shading changes for ZGW's Zelda (on when ZGW is found, a mod patch)

ZGW_SKIN_PATCH = 'zgw-clean-skin'   # its folder under mod-patches/ and its id in mod_patches_off
ZGW_SKIN_LABEL = "Recomp no-cel-shading changes for ZGW's Zelda"   # the Mods tab's text (patch.txt label=)
ZGW_SKIN_MOD = 'ZGW Clean Skin'     # where setups before the mod patches wrote it; removed when it holds the stamp
ZGW_SKIN_STAMP = '.zgw-clean-skin'   # in the folder this step wrote; a folder without it is the player's and stays
ZGW_SKIN_FILE = 'ZeldaV3_RaulSkin_Alb.0.txtg'
ZGW_SKIN_TOOLS = ('zgw_skin.py', 'zgw_eyes.py', 'zgw_face.py', 'zgw_matmaps.py', 'zgw_outfit_maps.py',
                  'matl_index.py', 'txtg.py', 'imgops.py')


def zgw_skin_setting(dest, choice=None):
    """The texture size the patch is made at, or None for no patch. On unless totk.ini's zgw_clean_skin is 0 (or
    off/no/false): 4096 when it is 4096, else 2048, also without the key. choice is the setup's switch (--zgw-skin,
    the Options & details tick box): 'off' makes none, 'on' makes one even when totk.ini says 0, at 4096 when it says
    4096; None leaves it to totk.ini."""
    value = ini.zgw_skin_value(dest)
    if choice == 'off' or (choice is None and value in ini.ZGW_SKIN_OFF):
        return None
    return 4096 if value == '4096' else 2048


def zgw_skin_choice(ctx):
    return getattr(getattr(ctx, 'options', None), 'zgw_skin', None)


def zgw_skin_save_choice(dest, choice):
    """Write the setup's switch into totk.ini ([mods] zgw_clean_skin), so later runs without it (updates, the game's
    rebuild) keep it: 0 for off; for on, 1 unless the key already asks for 1 or more (4096 stays)."""
    if choice not in ('on', 'off'):
        return
    value = ini.zgw_skin_value(dest)
    if choice == 'on' and value is not None and value not in ini.ZGW_SKIN_OFF:
        return
    path = dest / 'totk.ini'
    try:
        text = path.read_text(encoding='utf-8', errors='replace')
    except OSError:
        return
    new = ini.set_key(text, 'zgw_clean_skin', '0' if choice == 'off' else '1', section='mods')
    if new != text:
        path.write_text(new, encoding='utf-8', newline='\n')


def zgw_skin_source(dest):
    """(the mod's name in <dest>/mods, a folder holding its romfs/) of the enabled mod that ships ZGW's skin
    (romfs/TexToGo/<ZGW_SKIN_FILE>), or None: a folder mod first, else an enabled .tkcl archive through its prepared
    merge (the prepared= line of build-cache/mods-merged/merge.stamp, which runtime/mods_merge.c reads the same way), so ZGW
    as a .tkcl gets the patch too. The name is patch.txt's target=."""
    mods = dest / 'mods'
    _, disabled, _ = merge.read_ini_mods(dest)
    try:
        entries = sorted(mods.iterdir(), key=lambda p: p.name)
    except OSError:
        return None
    for p in entries:
        if p.is_dir() and p.name != ZGW_SKIN_MOD and p.name not in disabled:
            romfs = merge.resolve_folder_romfs(p)   # an export may sit in atmosphere/contents/<title id>
            if romfs and romfs.name == 'romfs' and (romfs / 'TexToGo' / ZGW_SKIN_FILE).is_file():
                return p.name, romfs.parent
    prepared = {}
    try:
        for line in merge.stamp_path(dest).read_text(encoding='utf-8', errors='replace').splitlines():
            if line.startswith('prepared=') and '\t' in line:
                name, pid = line[len('prepared='):].split('\t', 1)
                prepared[name] = pid.strip()
    except OSError:
        return None
    for p in entries:
        pid = prepared.get(p.name)
        if (p.is_file() and p.name.lower().endswith('.tkcl') and p.name not in disabled and pid
                and merge.is_prepared(dest, pid)):
            folder = merge.prepared_dir(dest, pid)
            if (folder / 'romfs' / 'TexToGo' / ZGW_SKIN_FILE).is_file():
                return p.name, folder
    return None


def zgw_skin_set_order(dest, order):
    path = dest / 'totk.ini'
    try:
        text = path.read_text(encoding='utf-8', errors='replace')
    except OSError:
        text = ''
    new = ini.set_key(text, 'mods_order', '|'.join(order), section='mods')
    if new != text:
        path.write_text(new, encoding='utf-8', newline='\n')


def mod_patch_text(target, label, made, source, when=None, romfs=None, desc=None, order=0, default_off=False):
    """patch.txt of a mod patch (runtime/mods.c, mod patches): its target mod's folder name, its menu text, the
    condition the game uses it under (when=cel_off: only when the game starts with cel shading off) and one source line
    per file of made/romfs that the target's RomFS (romfs, by default source/romfs) has, with that file's size and SHA-256. The game uses
    the patch only while every source file is unchanged. desc: the menu's description in place of the general one. order: of
    two patches of one mod that hold the same file, the higher one's is used. default_off: off until the player
    switches it on in the Mods tab."""
    lines = ['# A mod patch made by the setup from your own copy of the mod (runtime/mods.c, mod patches).',
             f'target={target}', f'label={label}'] + ([f'when={when}'] if when else [])
    lines += ([f'desc={desc}'] if desc else []) + ([f'order={order}'] if order else [])
    lines += ['default=off'] if default_off else []
    root = made / 'romfs'
    for f in sorted(p for p in root.rglob('*') if p.is_file()):
        rel = f.relative_to(root).as_posix()
        src = (romfs or source / 'romfs') / rel
        if src.is_file():
            lines.append(f'source={rel}\t{src.stat().st_size}\t{file_sha256(src)}')
    return '\n'.join(lines) + '\n'


class ZgwSkin(Step):
    """The recomp no-cel-shading changes for ZGW's Zelda: her ZGW skin, face, eyes and nails fitted to the port's
    lighting with cel shading off (tools/zgw_skin.py), her face models' shading (tools/zgw_face.py) and skin and outfit
    materials (the patch's material-maps/, which runtime/matl_list.c reads), made from the player's own ZGW files into the mod patch
    mod-patches/zgw-clean-skin, which the game loads directly above ZGW when it starts with cel shading off (patch.txt
    when=cel_off; the Mods tab has its switch). The model and textures it starts from are the ZGW team's work. On whenever an enabled ZGW folder mod is found, unless the setup's
    tick box (--zgw-skin off) or totk.ini's zgw_clean_skin = 0 turns it off; zgw_clean_skin = 4096 makes 4096x4096
    textures (zgw_skin_setting). Without an enabled ZGW folder mod, or switched off, the step removes the patch (only
    one holding its stamp). It also removes mods/ZGW Clean Skin, where earlier setups wrote it, when that folder holds the stamp.
    The same tool still writes a standalone mod folder for use outside this game (tools/zgw_skin.py --out). Optional:
    a failure warns and leaves the game as it was."""

    id = 'zgw_skin'

    def key(self, ctx):
        size, found = zgw_skin_setting(ctx.dest, zgw_skin_choice(ctx)), zgw_skin_source(ctx.dest)
        if not size or not found:
            return 'off'
        target, source = found
        tex = source / 'romfs' / 'TexToGo'
        files = sorted(tex.glob('ZeldaV3_*.txtg'))
        models = sorted((source / 'romfs' / 'Model').glob('*.bfres.mc'))   # the face models (tools/zgw_face.py)
        # Outfit IDs depend on the albedos, and the metal masks on their specular textures.
        outfits = sorted(f for f in tex.glob('Armor_*.txtg') if '_Alb' in f.name or f.name.endswith('_Spm.txtg'))
        outfit_inputs = []
        for f in outfits:
            stat = f.stat()
            outfit_inputs.append(f'{f.name}:{stat.st_size}:{stat.st_mtime_ns}')
        return fingerprint('zgw-skin-6', size, target, *outfit_inputs,
                           *(ctx.layout.tools / n for n in ZGW_SKIN_TOOLS),
                           *files, *(f'{f.name}:{f.stat().st_size}' for f in models))

    def current(self, ctx, record):
        out = ctx.dest / 'mod-patches' / ZGW_SKIN_PATCH
        if (ctx.dest / 'mods' / ZGW_SKIN_MOD / ZGW_SKIN_STAMP).is_file():
            return False
        if ctx.keys.get(self.id) == 'off':
            return not (out / ZGW_SKIN_STAMP).is_file()
        maps = out / 'material-maps'
        return ((out / ZGW_SKIN_STAMP).is_file() and (out / 'patch.txt').is_file()
                and (maps / 'zgw-outfits.maps').is_file() and (maps / 'zgw-outfits.marks').is_file())

    def remove_output(self, ctx):
        old = ctx.dest / 'mods' / ZGW_SKIN_MOD
        if (old / ZGW_SKIN_STAMP).is_file():
            remove(old)
            order, _, _ = merge.read_ini_mods(ctx.dest)
            if ZGW_SKIN_MOD in order:
                zgw_skin_set_order(ctx.dest, [n for n in order if n != ZGW_SKIN_MOD])
        out = ctx.dest / 'mod-patches' / ZGW_SKIN_PATCH
        if (out / ZGW_SKIN_STAMP).is_file():
            remove(out)

    def run(self, ctx):
        dest = ctx.dest
        size, found = zgw_skin_setting(dest, zgw_skin_choice(ctx)), zgw_skin_source(dest)
        if not size or not found:
            self.remove_output(ctx)
            return {}
        target, source = found
        out = dest / 'mod-patches' / ZGW_SKIN_PATCH
        if out.exists() and not (out / ZGW_SKIN_STAMP).is_file():
            ctx.reporter.warning('warn.zgw_skin_failed', code='-', log=f'{out} is a folder of yours; left as it is')
            return {}
        work = ctx.temp / 'zgw-skin'
        remove(work)
        code, log = run_tool(ctx, 'zgw_skin', ctx.layout.tools / 'zgw_skin.py',
                             ['--zgw', source, '--out', work, '--size', size, '--previous', out])
        if code:
            remove(work)
            ctx.reporter.warning('warn.zgw_skin_failed', code=code, log=str(log))
            return {}
        (work / 'patch.txt').write_text(mod_patch_text(target, ZGW_SKIN_LABEL, work, source, when='cel_off'), encoding='utf-8',
                                        newline='\n')
        (work / ZGW_SKIN_STAMP).write_text(ctx.keys.get(self.id, ''), encoding='utf-8')
        self.remove_output(ctx)   # the patch it replaces, and the mod folder earlier setups wrote
        out.parent.mkdir(parents=True, exist_ok=True)
        shutil.move(str(work), str(out))
        return {}


COOP_PEER_MOD = 'CoopPeer'
COOP_PEER_STAMP = '.coop-peer.stamp'


class CoopPeer(Step):
    """Builds mods/CoopPeer from the player's own 1.4.3 RomFS (layered over ZGW when ZGW is enabled) so online co-op
    can draw other players and the story characters a player can be, and copies totk-coop-server.exe into the install folder when shipped.
    Only for a setup made for testing online co-op (make_custom_setup.py --online), whose tools/coop has the file
    ONLINE_MARK; any other leaves the mods alone. Optional: a failure warns and leaves the game playable solo."""

    id = 'coop_peer'
    ONLINE_MARK = 'online'

    def _tool(self, ctx):
        return ctx.layout.tools / 'coop' / 'build_mod.py'

    def _server_bin(self, ctx):
        return ctx.layout.root / 'bin' / ('totk-coop-server' + layouts.EXE)

    def key(self, ctx):
        tool = self._tool(ctx)
        if (ctx.state.get('version') != '1.4.3' or not tool.is_file()
                or not (tool.parent / self.ONLINE_MARK).is_file()):
            return 'off'
        found = zgw_skin_source(ctx.dest)
        zgw_tag = 'none'
        if found:
            target, source = found
            rsdb = source / 'romfs' / 'RSDB'
            files = sorted(rsdb.glob('*ActorInfo*.zs')) if rsdb.is_dir() else []
            files += [f for f in (source / 'romfs' / 'Pack' / 'Actor' / 'Player.pack.zs',
                                  source / 'romfs' / 'Model' / 'Link.Link_RaulSkin.bfres.mc') if f.is_file()]
            zgw_tag = f'{target}:' + ','.join(f'{f.name}:{f.stat().st_size}' for f in files)
        srv = self._server_bin(ctx)
        return fingerprint('coop-peer-2', ctx.keys.get('extract', ''), tool.parent, zgw_tag,
                           srv if srv.is_file() else 'no-srv')

    def current(self, ctx, record):
        if ctx.keys.get(self.id) == 'off':
            return True
        out = ctx.dest / 'mods' / COOP_PEER_MOD
        srv = self._server_bin(ctx)
        srv_ok = (not srv.is_file()) or (ctx.dest / srv.name).is_file()
        return (out / COOP_PEER_STAMP).is_file() and srv_ok

    def run(self, ctx):
        if ctx.keys.get(self.id) == 'off':
            return {}
        dest = ctx.dest
        self._show_tab(dest)
        srv = self._server_bin(ctx)
        if srv.is_file():
            shutil.copy2(srv, dest / srv.name)
        out = dest / 'mods' / COOP_PEER_MOD
        if out.exists() and not (out / COOP_PEER_STAMP).is_file():
            ctx.reporter.warning('warn.coop_peer_failed', code='-', log=f'{out} is a folder of yours; left as it is')
            return {}
        work = ctx.temp / 'coop-peer'
        remove(work)
        args = []
        found = zgw_skin_source(dest)
        if found and (found[1] / 'romfs').is_dir():
            args += ['--over', str(found[1] / 'romfs')]
        args += [str(dest / 'romfs'), str(work)]
        code, log = run_tool(ctx, 'coop_peer', self._tool(ctx), args)
        if code:
            remove(work)
            ctx.reporter.warning('warn.coop_peer_failed', code=code, log=str(log))
            return {}
        (work / COOP_PEER_STAMP).write_text(ctx.keys.get(self.id, ''), encoding='utf-8')
        remove(out)
        out.parent.mkdir(parents=True, exist_ok=True)
        shutil.move(str(work), str(out))
        self._put_first(dest)
        self._merge_again(ctx)
        return {}

    @staticmethod
    def _show_tab(dest):
        """online_tab = 1 in totk.ini (runtime/cfg.c cfg_online), unless the file has the key already."""
        path = dest / 'totk.ini'
        text = path.read_text(encoding='utf-8', errors='replace') if path.is_file() else ''
        if not re.search(r'(?im)^\s*online_tab\s*=', text):
            path.write_text(ini.set_key(text, 'online_tab', '1', section='online'), encoding='utf-8', newline='\n')

    @staticmethod
    def _put_first(dest):
        """The co-op mod on top of the order, with every other mod still in it."""
        order, _, _ = merge.read_ini_mods(dest)
        if COOP_PEER_MOD in order:
            return
        others = [m.name for m in (*merge.discover_all_tkcl(dest), *merge.discover_folder_mods(dest))]
        zgw_skin_set_order(dest, [COOP_PEER_MOD, *dict.fromkeys(n for n in (*order, *others) if n != COOP_PEER_MOD)])

    @staticmethod
    def _merge_again(ctx):
        """The mod is made from ZGW's merge, so it comes after that step, but its actor rows belong in the shared files
        that step wrote. The archives stay prepared: this only merges the shared files."""
        if not merge.discover_tkcl_mods(ctx.dest) and len(merge.discover_folder_mods(ctx.dest)) < 2:
            return
        again = MergeMods()
        if again.current(ctx, None):
            return
        try:
            again.run(ctx)
        except InstallError as e:   # the game is still playable alone, as after any failure of this step
            ctx.reporter.warning('warn.coop_peer_failed', code='-', log=str(e))


# ---- 3c. the red bands in a 4K texture pack's ground colours (a mod patch)

GROUND_BANDS_PATCH = 'ground-bands-'   # + 8 hex digits of the mod's name: its folder under mod-patches/
GROUND_BANDS_LABEL = 'Remove the reddish lines from its ground texture'   # the Mods tab's text (patch.txt label=)
GROUND_BANDS_STAMP = '.ground-bands'   # in the folders this step wrote; a folder without it is the player's and stays
GROUND_BANDS_FILE = 'TexToGo/MaterialAlb.txtg'
GROUND_BANDS_CLEAN = 3   # tools/ground_bands.py: the file has no bands


def ground_bands_sources(dest):
    """(patch folder name, the mod's name, its RomFS root) of every folder mod with ground colours of its own, switched
    on or off: the menu switches between a 4K pack and its 1440p copy without a setup run."""
    out = []
    try:
        entries = sorted((dest / 'mods').iterdir(), key=lambda p: p.name)
    except OSError:
        return out
    for p in entries:
        romfs = merge.resolve_folder_romfs(p) if p.is_dir() else None
        if romfs and (romfs / GROUND_BANDS_FILE).is_file():
            out.append((GROUND_BANDS_PATCH + hashlib.sha256(p.name.encode()).hexdigest()[:8], p.name, romfs))
    return out


class GroundBands(Step):
    """The HDPacks 4K pack's ground colours without their reddish bands, which draw long parallel lines across snow and
    sand (tools/ground_bands.py): made from the player's own pack and game files into one mod patch per pack,
    mod-patches/ground-bands-<id>, which the game loads directly above the pack; the pack itself is not changed and the
    Mods tab has the switch. A mod whose ground has no such bands gets no patch. Optional: a failure warns and is
    tried again on the next run."""

    id = 'ground_bands'

    def key(self, ctx):
        found = ground_bands_sources(ctx.dest)
        if not found:
            return 'none'
        files = []
        for _, name, romfs in found:
            stat = (romfs / GROUND_BANDS_FILE).stat()
            files.append(f'{name}:{stat.st_size}:{stat.st_mtime_ns}')
        return fingerprint('ground-bands-1', ctx.keys['extract'], *files,
                           *(ctx.layout.tools / n for n in ('ground_bands.py', 'txtg.py')))

    @staticmethod
    def written(ctx):
        """The names of the patch folders this step wrote."""
        return sorted(p.parent.name for p in (ctx.dest / 'mod-patches').glob(
            f'{GROUND_BANDS_PATCH}*/{GROUND_BANDS_STAMP}'))

    def current(self, ctx, record):
        return not record.get('failed') and self.written(ctx) == record.get('patches', [])

    def run(self, ctx):
        patches, made, failed = ctx.dest / 'mod-patches', [], False
        work = ctx.temp / 'ground-bands'
        for id, name, romfs in ground_bands_sources(ctx.dest):
            out = patches / id
            remove(work)
            code, log = run_tool(ctx, f'ground_bands-{id[-8:]}', ctx.layout.tools / 'ground_bands.py',
                                 ['--romfs', ctx.dest / 'romfs', '--file', romfs / GROUND_BANDS_FILE,
                                  '--out', work / 'romfs' / GROUND_BANDS_FILE])
            if code == GROUND_BANDS_CLEAN:
                continue
            if code or (out.exists() and not (out / GROUND_BANDS_STAMP).is_file()):
                failed = True
                ctx.reporter.warning('warn.ground_bands_failed', mod=name, code=code,
                                     log=str(log) if code else f'{out} is a folder of yours; left as it is')
                continue
            (work / 'patch.txt').write_text(mod_patch_text(name, GROUND_BANDS_LABEL, work, None, romfs=romfs),
                                            encoding='utf-8', newline='\n')
            (work / GROUND_BANDS_STAMP).write_text(ctx.keys.get(self.id, ''), encoding='utf-8')
            remove(out)
            patches.mkdir(parents=True, exist_ok=True)
            shutil.move(str(work), str(out))
            made.append(id)
        remove(work)
        for old in self.written(ctx):   # of a mod that is gone, or that has other ground colours now
            if old not in made:
                remove(patches / old)
        return {'patches': sorted(made), **({'failed': True} if failed else {})}


class MergeMods(Step):
    """The .tkcl archives and conflicting loose folder mods of <dest>/mods (installer/merge.py has the layout). Each
    .tkcl archive present, switched on or off, is prepared once: merged alone onto the game into
    build-cache/mods-prepared/<id>, kept until the archive file, game locale or selected options change. Then the
    shared files across enabled .tkcl archives and conflicting mergeable files in enabled folder mods are merged
    together (totk_tkmerge merge --only) into build-cache/mods-merged/romfs; the game serves every other file directly
    from its folder mod or prepared archive."""
    id = 'merge_mods'

    def key(self, ctx):
        all_inputs = merge.discover_all_tkcl(ctx.dest)
        inputs = merge.discover_tkcl_mods(ctx.dest)
        helper_id = merge.tkmerge_id(ctx.layout.tkmerge)
        locale = merge.game_locale(ctx.dest)
        options = merge.read_ini_mod_options(ctx.dest)
        # The key must be identical before and after the first prepare. current() checks the conflicting files
        # against the completed indexes, which do not exist yet on the first pass.
        folders = merge.discover_folder_mods(ctx.dest)
        # One folder mod needs the merge too when the game's text is its base: its messages miss the game's language,
        # or the imported Portuguese text is served (merge.text_base_needed, merge.folder_conflicts).
        if not all_inputs and len(folders) < 2 and not merge.text_base_needed(ctx.dest, folders):
            return 'none'
        return fingerprint('merge-mods-3', ctx.keys['extract'], helper_id, locale,
                           merge.game_key(ctx.dest),
                           merge.runtime_key(ctx.dest, inputs, bool(folders)),
                           merge.archives_key(all_inputs, helper_id, locale, options))

    def current(self, ctx, record):
        if self.split_mods(ctx):
            return False
        return merge.merge_is_current(ctx.dest, merge.discover_tkcl_mods(ctx.dest), merge.tkmerge_id(ctx.layout.tkmerge))

    @staticmethod
    def split_mods(ctx):
        # Not a merge: mods_merge = off leaves it on, as the game cannot read the parts at all.
        return romfslite.split_mods(ctx.dest, merge.read_ini_mods(ctx.dest)[1])

    def join_parts(self, ctx):
        """Join the switched-on mods TKMM exported in parts (installer/romfslite.py)."""
        rep, split = ctx.reporter, self.split_mods(ctx)
        for mod in split:
            try:
                result = romfslite.join(
                    mod, lambda done, total: rep.progress('merge_mods', 'parts', done, total, 'files'),
                    lambda action, what: retrying(action, rep, what))
            except (OSError, romfslite.PartsError) as e:
                raise InstallError('merge.parts_failed', mod=mod.name, detail=str(e)) from None
            rep.log(f'merge_mods: {mod.name}: joined {result["files"]} files of its RomfsLiteEX parts into romfs '
                    f'({result["duplicates"]} duplicates left out)')
            for file, kind in result['skipped']:
                rep.warning('warn.merge_plugin_filtered', mod=mod.name, file=file, kind=kind)
        if split:
            # rebuild.skip names the start that asked for this; a newer export of the same mod must be able to ask again
            (ctx.dest / 'build-cache' / 'rebuild.skip').unlink(missing_ok=True)
            # The keys were made from the mods folder as it was: make them again, so this and the later steps (the lift
            # reads the plugins and patches there) record what the next start will compute.
            ctx.keys.clear()
            ctx.plan(ctx.forced)

    def run(self, ctx):
        self.join_parts(ctx)
        rep, dest = ctx.reporter, ctx.dest
        all_inputs = merge.discover_all_tkcl(dest)
        inputs = merge.discover_tkcl_mods(dest)
        locale = merge.game_locale(dest)
        options = merge.read_ini_mod_options(dest)
        target = merge.merged_root(dest)
        helper = ctx.layout.tkmerge
        helper_id, game = merge.tkmerge_id(helper), merge.game_key(dest)
        ids = {m.name: merge.prepare_id(m, helper_id, locale, options.get(m.name)) for m in all_inputs}

        # Check early if there is neither any .tkcl archive nor any conflicting folder mod
        if not all_inputs:
            _, _, f_items_only = merge.folder_conflicts(dest)
            if not f_items_only:
                for gone in (target, merge.prepared_root(dest)):
                    if gone.exists():
                        retrying(lambda: remove(gone), rep, f'remove {gone}')
                return {'merged': 0}

        if not helper or not helper.is_file():
            raise InstallError('merge.helper_missing', path=str(helper or 'totk_tkmerge'))
        # The imported Portuguese text, when the game serves it, is the base the mods' messages merge onto (EUen).
        ptbr_pack = merge.ptbr_base(dest)
        base_mals_args = ['--base-mals', f'EUen={ptbr_pack}'] if ptbr_pack else []

        # 1. prepare the archives that have no prepared folder yet: one full merge of each, alone
        todo = [m for m in all_inputs if not merge.is_prepared(dest, ids[m.name])]
        filtered: list[dict] = []
        if todo:
            rep.progress('merge_mods', 'inspect', force=True)
            try:
                preview = merge.inspect_and_estimate(helper, dest)
            except Exception as e:
                raise InstallError('merge.inspect_failed', detail=str(e)) from None
            if preview and not preview.space_ok:
                raise InstallError('check.disk_space', path=str(dest),
                                   need_gb=f'{preview.need_bytes / 1e9:.1f}',
                                   free_gb=f'{preview.free_bytes / 1e9:.1f}')
            est_mid = ((preview.est_merge_low_s + preview.est_merge_high_s) / 2.0) if preview else None
            for m in todo:
                folder = merge.prepared_dir(dest, ids[m.name])
                staging = folder.with_name(folder.name + '.staging')
                if staging.exists():
                    retrying(lambda: remove(staging), rep, f'remove {staging}')
                if folder.exists():
                    retrying(lambda: remove(folder), rep, f'remove {folder}')
                cmd = [str(helper), 'merge', '--romfs', str(dest), '--out', str(staging), '--json-progress',
                       *base_mals_args,
                       '--locale', locale,
                       '--mod', f'{m.name}={m.path}',
                       '--index', str(staging / merge.INDEX_NAME),
                       '--options-out', str(staging / merge.OPTIONS_NAME)]
                if m.name in options:
                    cmd += ['--options', f'{m.name}={options[m.name]}']
                result = self.helper_run(ctx, cmd, staging, 'prepare', est_mid if len(todo) == 1 else None)
                filtered += result.get('filtered_plugins') or []
                # Code-only archives can have an empty RomFS overlay.
                (staging / 'romfs').mkdir(exist_ok=True)
                (staging / merge.PREPARE_STAMP).write_text(
                    f'archive={m.name}\nsize={m.size}\ntkmerge_id={helper_id}\ngame={game}\nlocale={locale}\n',
                    encoding='utf-8', newline='\n')
                retrying(lambda: os.replace(staging, folder), rep, f'commit {folder}')
                merge.update_calibration(dest, int(result.get('written_bytes') or 0), float(result.get('merge_s') or 0.0))

        # 2. the shared files across enabled .tkcl archives and conflicting mergeable files in enabled folder mods
        cache_dir = dest / 'build-cache'
        staging = cache_dir / merge.STAGING_DIR
        old = cache_dir / merge.OLD_DIR
        for gone in (staging, old):
            if gone.exists():
                retrying(lambda: remove(gone), rep, f'remove {gone}')
        (staging / 'romfs').mkdir(parents=True)
        prepared_indexes = {m.name: merge.read_index(merge.prepared_dir(dest, ids[m.name]) / merge.INDEX_NAME)
                            for m in inputs}
        tkcl_shared, tkcl_involved = merge.shared_files([prepared_indexes[m.name] for m in inputs])
        folder_shared, involved_folders, f_items = merge.folder_conflicts(
            dest, prepared_indexes if prepared_indexes else None)
        shared = sorted(set(tkcl_shared) | set(folder_shared))
        shared_set = set(shared)
        unresolved: list[str] = []
        if shared:
            order, _, _ = merge.read_ini_mods(dest)
            pos = {name: i for i, name in enumerate(order)}
            # Combine every enabled mod (archive or folder) that writes at least one shared path, in TOTK_MODS_ORDER.
            combined: list[tuple[str, str, bool]] = []
            for i, m in enumerate(inputs):
                if i in tkcl_involved or any(p in shared_set for p in prepared_indexes[m.name]):
                    combined.append((m.name, str(m.path), True))
            for f in involved_folders:
                combined.append((f.name, str(f.romfs), False))
            combined.sort(key=lambda item: (0, pos[item[0]]) if item[0] in pos else (1, item[0]))

            only = staging / 'only.txt'
            only.write_text('\n'.join(shared) + '\n', encoding='utf-8', newline='\n')
            cmd = [str(helper), 'merge', '--romfs', str(dest), '--out', str(staging), '--json-progress',
                   *base_mals_args, '--locale', locale, '--only', str(only)]
            for mname, mpath, is_tkcl in combined:
                cmd += ['--mod', f'{mname}={mpath}']
                if is_tkcl and mname in options:
                    cmd += ['--options', f'{mname}={options[mname]}']
            self.helper_run(ctx, cmd, staging, 'shared', None)
            only.unlink()
            # A shared file the merge did not write stays served by the higher mod's copy, as before this merge
            # existed; the stamp lists it and the setup log names it.
            unresolved = [p for p in shared if not (staging / 'romfs' / p).is_file()]
            for p in unresolved:
                rep.log(f'merge_mods: shared file not merged, the higher mod serves it: {p}')

        # 3. the code parts of every archive present, so the lift has them whether the archive is on or off
        for m in all_inputs:
            src = merge.prepared_dir(dest, ids[m.name]) / 'extracted' / m.name
            if src.is_dir():
                shutil.copytree(src, staging / 'extracted' / m.name)

        # Topmost enabled mod participating in the merge (owns the shared merged RomFS overlay priority in romfs.c).
        order, _, _ = merge.read_ini_mods(dest)
        pos = {name: i for i, name in enumerate(order)}
        participants = [m.name for m in inputs] + [f.name for f in involved_folders]
        participants.sort(key=lambda name: (0, pos[name]) if name in pos else (1, name))
        owner = participants[0] if participants else ''

        rep.progress('merge_mods', 'commit', force=True)
        merge.write_stamp(staging, inputs, helper_id, merge.archives_key(all_inputs, helper_id, locale, options), ids,
                          len(shared), unresolved, filtered, locale=locale, options=options,
                          folder_conflict_items=f_items, owner=owner, dest=dest)
        if target.exists():
            retrying(lambda: os.replace(target, old), rep, f'rotate {target}')
        try:
            retrying(lambda: os.replace(staging, target), rep, f'commit {target}')
        except OSError:
            if old.exists() and not target.exists():
                try:
                    os.replace(old, target)
                except OSError:
                    pass
            raise
        if old.exists():
            retrying(lambda: remove(old), rep, f'cleanup {old}')

        # prepared folders of archives that left the mods folder or changed
        keep = set(ids.values())
        for d in (merge.prepared_root(dest).iterdir() if merge.prepared_root(dest).is_dir() else ()):
            if d.is_dir() and d.name not in keep:
                retrying(lambda: remove(d), rep, f'remove {d}')
        return {
            'mods_key': merge.mods_key(inputs, locale, options, f_items, dest=dest),
            'mods': [m.name for m in inputs],
            'folders': [f.name for f in involved_folders],
            'prepared': [m.name for m in todo],
            'shared': len(shared),
            'unresolved': len(unresolved),
            'locale': locale,
        }

    def helper_run(self, ctx, cmd, staging, phase, est_s):
        """Run one totk_tkmerge merge, reporting its progress under phase; its 'done' event, or InstallError."""
        rep = ctx.reporter
        rep.log(f'merge_mods: running {" ".join(cmd)}')
        kw = ({'creationflags': subprocess.CREATE_NO_WINDOW} if os.name == 'nt' else {'start_new_session': True})
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding='utf-8',
                                errors='replace', **kw)
        result_payload = None
        stderr_lines = []

        def read_stderr():
            assert proc.stderr is not None
            for ln in proc.stderr:
                stderr_lines.append(ln.rstrip())

        err_t = threading.Thread(target=read_stderr, daemon=True)
        err_t.start()
        try:
            assert proc.stdout is not None
            for line in proc.stdout:
                line = line.strip()
                if not line.startswith('{'):
                    if line:
                        rep.log(f'merge_mods: {line}')
                    continue
                try:
                    ev = json.loads(line)
                except ValueError:
                    continue
                et = ev.get('type')
                if et == 'progress':
                    rep.progress('merge_mods', phase,
                                 done=ev.get('done_items'), total=ev.get('total_items'), unit='files',
                                 bytes_done=ev.get('done_bytes'), bytes_total=ev.get('total_bytes'), est_s=est_s)
                elif et == 'warning' and ev.get('code') == 'plugin_filtered':
                    rep.warning('warn.merge_plugin_filtered', mod=ev.get('mod', ''), file=ev.get('file', ''),
                                kind=ev.get('reason', ''))
                elif et == 'warning':
                    # A sound or effect table that could not be combined (tools/tkmerge/LinkTables.cs): the merge goes on
                    rep.log(f"merge_mods: {ev.get('code')}: {ev.get('file', '')} ({ev.get('mod', '')}): {ev.get('reason', '')}")
                elif et == 'done':
                    result_payload = ev
            code = proc.wait()
        except KeyboardInterrupt:
            kill_tree(proc)
            err_t.join(timeout=2)
            if staging.exists():
                shutil.rmtree(staging, ignore_errors=True)
            raise
        err_t.join(timeout=5)
        if code != 0 or result_payload is None:
            if staging.exists():
                shutil.rmtree(staging, ignore_errors=True)
            detail = '\n'.join(stderr_lines[-8:]) or f'exit code {code}'
            raise InstallError('merge.failed', code=code, detail=detail)
        return result_payload


# ---- 4. lift

EMITTED = re.compile(r'^emitted (\d+)/(\d+) chunks')
DISCOVERED = re.compile(r'^(\w+): \d+ functions \(.*discovery')


CHEAT_PLACES = ('cheats', 'atmosphere/contents/0100F2C0115B6000/cheats', 'contents/0100F2C0115B6000/cheats',
                '0100F2C0115B6000/cheats')


def _mod_roots(ctx, merged=True):
    """<dest>/mods plus, with merged, <dest>/build-cache/mods-merged/extracted when a merged cache exists (MergeMods
    removes it once no archive is left to merge)."""
    roots = [ctx.dest / 'mods']
    if merged and merge.stamp_path(ctx.dest).is_file() and merge.extracted_root(ctx.dest).is_dir():
        roots.append(merge.extracted_root(ctx.dest))
    return [r for r in roots if r.is_dir()]


def _mod_rel_posix(f, mods):
    """'<mod folder>/<path in mod>' whether f lives under mods/ or build-cache/mods-merged/extracted/."""
    try:
        return f.relative_to(mods).as_posix()
    except ValueError:
        ext = mods.parent / 'build-cache' / merge.MERGED_DIR / 'extracted'
        return f.relative_to(ext).as_posix()


def cheat_files(ctx, merged=True):
    """The Atmosphere cheat files of the mods folder (<dest>/mods/<mod>/cheats/*.txt and the Atmosphere places, as
    tools/cheats.py finds them), for the lift key. All of them: the ones the build reads go by the build id of the
    installed main, and the keys are computed before Extract runs (runner plan), when a fresh install has no main and an
    update may still have another version's. merged: the merged archives' extracted folders too."""
    return sorted(f for root in _mod_roots(ctx, merged) for mod in root.iterdir() if mod.is_dir() for where in CHEAT_PLACES
                  for f in ((mod / where).glob('*.txt') if (mod / where).is_dir() else ()))


EXEFS_PLACES = ('exefs', 'atmosphere/contents/0100F2C0115B6000/exefs', 'contents/0100F2C0115B6000/exefs',
                '0100F2C0115B6000/exefs')


def exefs_files(ctx, merged=True):
    """The ExeFS patch files of the mods folder (.ips and .pchtxt in each mod's exefs places and its
    atmosphere/exefs_patches/<name>/, as tools/exefs_patches.py finds them), for the lift key. merged: the merged
    archives' extracted folders too."""
    out = []
    for root in _mod_roots(ctx, merged):
        for mod in (m for m in root.iterdir() if m.is_dir()):
            folders = [mod / w for w in EXEFS_PLACES if (mod / w).is_dir()]
            patches = mod / 'atmosphere' / 'exefs_patches'
            folders += [d for d in patches.iterdir() if d.is_dir()] if patches.is_dir() else []
            out += [f for d in folders for f in d.iterdir() if f.is_file() and f.suffix.lower() in ('.ips', '.pchtxt')]
    return sorted(out)


def plugin_files(ctx, merged=True):
    """The exlaunch plugins of the mods folder (each mod's exefs/subsdk*, in the first ExeFS place, as
    tools/exefs_plugins.py finds them), by mod name, for the lift key and the plugin stage. merged: the merged archives'
    extracted folders too."""
    dirs = sorted((m for root in _mod_roots(ctx, merged) for m in root.iterdir() if m.is_dir()), key=lambda m: m.name)
    out = []
    for mod in dirs:
        exefs = next((mod / w for w in EXEFS_PLACES if (mod / w).is_dir()), None)
        if exefs:
            out += sorted((f for f in exefs.iterdir() if f.is_file() and f.name.lower().startswith('subsdk')),
                          key=lambda f: f.name.lower())
    return out


def plugins_status(ctx):
    """The build's plugin status file (tools/exefs_plugins.py --status), which runtime/mods_exefs.c reads."""
    return ctx.dest / 'build-cache' / 'plugins.status'


def plugins_stale(ctx):
    """True when the game listed a plugin whose start differed from the build (build-cache/plugins.stale, runtime/mods.c
    mods_plugin_off): the plugin's record comes from the lift's service run and the exe's patch sets from the compile,
    so both are out of date, while their keys, made of the files the steps read, are unchanged. Only Lift.run clears
    the file."""
    try:
        return bool((ctx.dest / 'build-cache' / 'plugins.stale').read_text(encoding='utf-8', errors='replace').strip())
    except OSError:
        return False


def skipped_file(ctx):
    return ctx.dest / 'build-cache' / 'lift-skipped.json'


def read_skipped(ctx):
    try:
        found = json.loads(skipped_file(ctx).read_text(encoding='utf-8'))
        return found if isinstance(found, dict) else {}
    except (OSError, ValueError):
        return {}


def note_skipped(ctx, reasons, crashed):
    """Record the mod code this lift left out because a tool failed. reasons: {warning id: failure_text}. The next Setup
    run tries again (code_skipped) until two runs in a row fail for the same reasons without a crash: such a mod really
    cannot be built, and trying it at every run would only cost minutes. A change of the mods or the release changes the
    lift's key and tries again anyway. The game starts a rebuild by itself only once for the same mods
    (build-cache/rebuild.skip, runtime/mods_rebuild.c mods_rebuild_start), so this makes no loop."""
    path = skipped_file(ctx)
    if not reasons:
        path.unlink(missing_ok=True)
        return
    before = read_skipped(ctx)
    final = not crashed and before.get('key') == ctx.keys['lift'] and before.get('reasons') == reasons
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps({'key': ctx.keys['lift'], 'reasons': reasons, 'retry': not final}, indent=1) + '\n',
                    encoding='utf-8')


def code_skipped(ctx):
    """True when the last lift left mod code out and it is worth trying again."""
    return bool(read_skipped(ctx).get('retry'))


def built_plugins(status, files, mods):
    """The files of the plugins the status file lists as built (kind `plugin`), in the order of files. The key is
    FNV-1a 32 of "<mod folder>/<path in the mod>", as tools/exefs_plugins.py and runtime/mods_exefs.c compute it."""
    if not status.is_file():
        return []
    built = {line.split('\t')[0] for line in status.read_text(encoding='utf-8').splitlines()
             if len(line.split('\t')) >= 3 and line.split('\t')[2] == 'plugin'}

    def key(f):
        rel = _mod_rel_posix(f, mods)
        h = 0x811C9DC5
        for b in rel.encode():
            h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
        return f'{h:08X}'
    return [f for f in files if key(f) in built]


def exefs_status(ctx):
    """The build's ExeFS patch status file (tools/exefs_patches.py --status), which runtime/mods_exefs.c reads."""
    return ctx.dest / 'build-cache' / 'exefs.status'


def exefs_data(ctx):
    """The data writes of the mods' ExeFS patch files (tools/exefs_patches.py --data), which runtime/mods_exefs.c stores into
    main before the game runs."""
    return ctx.dest / 'build-cache' / 'exefs.data'


def cheats_status(ctx):
    """The build's cheat status file (tools/cheats.py --status), which runtime/cheats.c reads: in build-cache, not in a
    mod's own cheats folder, which the player (or TKMM's merge) may empty."""
    return ctx.dest / 'build-cache' / 'cheats.status'


PLUGIN_MARKER = '\n# Mod plugins (tools/exefs_plugins.py)\n'


def service_patches(ctx, patches):
    """Combine the current patches with the previous run's plugin block for gen.py --pre-init-plugins, so main keeps
    its lift cache and compiled objects across the service build. Returns (path, True) when a previous plugin block
    exists, else (patches, False)."""
    prev = ctx.temp / 'patches-plugins.txt'
    if not prev.is_file():
        return patches, False
    try:
        text = prev.read_text(encoding='utf-8')
    except OSError:
        return patches, False
    _, sep, suffix = text.partition(PLUGIN_MARKER)
    # Calls of stubs that only the plugin's init creates are fine: gen.py --pre-init-plugins writes stand-ins for them.
    if not sep or not suffix.strip():
        return patches, False
    out = ctx.temp / 'patches-service.txt'
    out.write_text(Path(patches).read_text(encoding='utf-8').rstrip('\n') + '\n' + PLUGIN_MARKER + suffix,
                   encoding='utf-8')
    return out, True


class Lift(Step):
    id = 'lift'
    transient = True

    def key(self, ctx):
        # fingerprint takes a file's name and content only; the paths under mods/ go in too, because tools/cheats.py
        # and tools/exefs_patches.py name each patch set after its mod folder, so a renamed folder needs a lift
        # A mod plugin is built by running its init on a totk.exe of this build (tools/exefs_plugins.py), so the part of
        # the runtime that runs that service run is in the key too when there is one, along with the version of that
        # stage: a plugin stage that failed for good (note_skipped) runs again once a release changes it. Only the plugin ABI digest, not the whole runtime: a menu or graphics change rebuilds the
        # exe but does not change what an init does, so the lift (and its two passes) stays.
        # The .tkcl archives' patches, cheats and plugins (build-cache/mods-merged/extracted) go in through
        # merge.archives_key, not as files: the keys are computed before any step runs (runner plan), so a merge that
        # runs now has not yet written the files, and listing them would change this key at the next start and lift
        # again. extracted holds the code parts of every archive present, switched on or off, each from its prepared
        # merge, so archives_key (the archives present and their prepared folders) decides what it holds, and a new mod
        # list or order lifts nothing.
        mods = ctx.dest / 'mods'
        files = cheat_files(ctx, False) + exefs_files(ctx, False) + plugin_files(ctx, False)
        archives = merge.discover_all_tkcl(ctx.dest)
        merge_key = (merge.archives_key(archives, merge.tkmerge_id(ctx.layout.tkmerge),
                                        merge.game_locale(ctx.dest), merge.read_ini_mod_options(ctx.dest))
                     if archives else 'none')
        has_merged_code = merge_key != 'none'
        extra = ([*(ctx.layout.tools / f'{name}.py' for name in ('exefs_plugins', 'plugin_record', 'plugin_hooks', 'plugin_code')),
                  PLUGIN_STAGE_VERSION, PLUGIN_ENTRY_ROUNDS,
                  abi_key(ctx, 'plugin')]
                 if plugin_files(ctx, False) or has_merged_code else [])
        return fingerprint('lift-5', ctx.keys['extract'], ctx.layout.recomp, ctx.layout.patches(game_version(ctx)),
                           ctx.layout.tools / 'modcode.py', ctx.layout.tools / 'cheats.py',
                           ctx.layout.tools / 'exefs_patches.py', *extra,
                           *([merge_key] if has_merged_code else []), *files, *(f.relative_to(mods).as_posix() for f in files))

    def current(self, ctx, record):
        gen = ctx.temp / 'gen'
        stamp = gen / STAMP
        return ((gen / 'layout.json').is_file() and stamp.is_file() and stamp.read_text().strip() == ctx.keys['lift']
                and not plugins_stale(ctx) and not code_skipped(ctx))

    def run(self, ctx):
        # gen/ of the last run stays: gen.py lifts again only the chunks whose inputs changed
        # (gen/<mod>/lift_cache.json; TOTK_LIFT_CACHE=0 lifts all), rewrites only those whose C changed (and removes
        # the ones a smaller partition no longer has), so Ninja recompiles only those
        layout, rep, gen = ctx.layout, ctx.reporter, ctx.temp / 'gen'
        (gen / STAMP).unlink(missing_ok=True)
        rep.progress('lift', 'discover', force=True)

        def parse(line):
            m = EMITTED.match(line)
            if m:
                rep.progress('lift', 'emit', int(m.group(1)), int(m.group(2)), 'chunks')

        # The plugin round below compiles and links a whole totk.exe and runs it, after the emit has reached its last
        # chunk. Without phases of their own the window showed "Writing C code N/N" for all of it: minutes on a Steam
        # Deck, which players took for a hang (#127). The compile reports Ninja's objects as the Compile step does.
        linked = [False]

        def parse_compile(line):
            m = NINJA_LINE.match(line)
            if m and not linked[0]:
                rep.progress('lift', 'plugins_compile', int(m.group(1)), int(m.group(2)), 'objects')
            elif line.startswith('compile: '):   # build_game.py's summary: the link comes next
                linked[0] = True
                rep.progress('lift', 'plugins_link', force=True)

        # The code cheats of the mods' cheat files and the mods' ExeFS patch files become patch sets and data writes
        # (tools/cheats.py, tools/exefs_patches.py); their status files tell the runtime what the build has. Both are
        # the player's downloads, so files the tools refuse cost those cheats or patches, not the install: the game is
        # built without them and the setup warns.
        plain = layout.patches(game_version(ctx))
        # (tool, patch file it writes, its outputs for the runtime: the status first, then the data file, the files it
        # reads, the warning when it fails)
        # The ExeFS stage runs without mods too: it adds the built-in Descend (recomp/descend), whose patch set and data
        # writes take the mods' path (tools/exefs_patches.py Output.descend).
        descend = sorted((layout.recomp / 'descend').glob('*.pchtxt'))
        stages = [('cheats.py', 'patches-cheats.txt', [cheats_status(ctx)], cheat_files(ctx), 'warn.cheats_skipped'),
                  ('exefs_patches.py', 'patches-exefs.txt', [exefs_status(ctx), exefs_data(ctx)],
                   exefs_files(ctx) + descend, 'warn.exefs_skipped')]
        patches, skipped, crashed = plain, {}, []

        def skip(warn, code, log):
            skipped.setdefault(warn, log)
            crashed.append(tool_crashed(code, log))

        def drop(outputs):   # no status: the runtime treats every such file as not built
            for f in outputs:
                f.unlink(missing_ok=True)

        for tool, out, outputs, inputs, warn in stages:
            drop(outputs)
            if not inputs:
                continue
            code, log = run_steady(ctx, 'lift', layout.tools / tool,
                                   ['--exefs', ctx.dest / 'exefs', '--mods', ctx.dest / 'mods', '--patches', patches,
                                    '--out', ctx.temp / out, '--status', outputs[0],
                                    *(['--data', outputs[1]] if len(outputs) > 1 else [])])
            if code:
                drop(outputs)
                skip(warn, code, log)
            else:
                patches = ctx.temp / out
        args = ['--exefs', ctx.dest / 'exefs', '--out', gen]
        # The mods' exlaunch plugins (tools/exefs_plugins.py, after the design in #845 by itaskaev2): a lift with the
        # plugins in the layout, a totk.exe of it in build/ (the compile step's folder, so it recompiles only what
        # the hook sites change after), the plugin service run, and the plugins' patch sets for the lift below. A
        # refused plugin gets its reason in plugins.status; a failed stage costs the plugins, not the install.
        plugins = plugin_files(ctx)
        drop([plugins_status(ctx), ctx.dest / 'build-cache' / 'plugins.stale'])
        lift_plugins = []
        if plugins:
            listed = ['--plugins', ','.join(str(f) for f in plugins)]
            # Reuse the previous plugin block for main during the service build (gen.py --pre-init-plugins) so main's
            # chunks keep their lift cache and compiled objects instead of stripping hooks for Pass 1 and putting them
            # back in Pass 2. If the stale plugin block no longer parses against the current patches, fall back cleanly
            # to lifting Pass 1 from patches alone.
            seed_base, pre_init = service_patches(ctx, patches)
            # An init that calls into main where the lift has no function start crashes its service run; the tool
            # names those addresses (--entries-out), and one more lift with them as `entry` lines lets the init go on
            # (Zonai Fieldworks calls the second word of a 1.4.3 function). Each round adds what the last one found.
            lift_patches, found = seed_base, []
            for _ in range(PLUGIN_ENTRY_ROUNDS):
                while True:
                    extra_args = ['--pre-init-plugins'] if pre_init else []
                    # with the previous plugin block, the second try is the one without it below
                    run = run_tool if pre_init else run_steady
                    code, log = run(ctx, 'lift', layout.recomp / 'gen.py',
                                    args + ['--patches', lift_patches] + listed + extra_args, parse)
                    if not code:
                        linked[0] = False
                        rep.progress('lift', 'plugins_compile', force=True)
                        code, log = run_build(ctx, 'lift', build_args(ctx, gen), parse_compile,
                                              lambda: linked.__setitem__(0, False))
                    if not code or not pre_init:
                        break
                    # A stale block can parse successfully but fail to link.
                    # Retry once without it, before deciding to skip plugins.
                    pre_init, seed_base, lift_patches, found = False, patches, patches, []
                if not code:
                    rep.progress('lift', 'plugins_run', force=True)
                    # the service run's totk.exe loads its DLLs from its own folder, as the installed one does
                    for dll in layout.dlls:
                        replace_file(dll, ctx.temp / 'build' / dll.name)
                    entries_file = ctx.temp / 'plugin-entries.txt'
                    entries_file.unlink(missing_ok=True)
                    exefs_patches = patches
                    if found:
                        exefs_patches = ctx.temp / 'patches-entries-base.txt'
                        exefs_patches.write_text(Path(patches).read_text(encoding='utf-8') + '\n' + '\n'.join(found) + '\n',
                                                 encoding='utf-8')
                    # exit 1 with a status file: refused plugins, their reasons in it; the rest goes on
                    code, log = run_steady(ctx, 'lift', layout.tools / 'exefs_plugins.py', [
                        '--exe', ctx.temp / 'build' / ('totk' + EXE), '--out', ctx.temp / 'plugins', '--mods',
                        ctx.dest / 'mods', '--exefs', ctx.dest / 'exefs', '--patches', exefs_patches,
                        '--patches-out', ctx.temp / 'patches-plugins.txt', '--status', plugins_status(ctx),
                        '--entries-out', entries_file],
                        done=lambda: plugins_status(ctx).is_file() and (ctx.temp / 'patches-plugins.txt').is_file())
                if code:
                    break
                new = [line for line in (entries_file.read_text(encoding='utf-8').splitlines()
                                         if entries_file.is_file() else []) if line and line not in found]
                if not new:
                    break
                found += new
                lift_patches = ctx.temp / 'patches-entries.txt'
                lift_patches.write_text(Path(seed_base).read_text(encoding='utf-8') + '\n' + '\n'.join(found) + '\n',
                                        encoding='utf-8')
            if code:
                drop([plugins_status(ctx)])
                skip('warn.plugins_skipped', code, log)
            else:
                patches = ctx.temp / 'patches-plugins.txt'
                # With one plugin built, the layout keeps every plugin of the service runs: the records hold addresses
                # of that layout. A refused plugin stays loaded at play, its init never runs (no patch set).
                if built_plugins(plugins_status(ctx), plugins, ctx.dest / 'mods'):
                    lift_plugins = plugins
        if lift_plugins:
            args += ['--plugins', ','.join(str(f) for f in lift_plugins)]
        code, log = run_steady(ctx, 'lift', layout.recomp / 'gen.py', args + ['--patches', patches], parse)
        if code and patches != plain:
            for tool, out, outputs, inputs, warn in stages:
                if inputs and warn not in skipped:
                    drop(outputs)
                    skip(warn, code, log)
            if lift_plugins:
                drop([plugins_status(ctx)])
                skip('warn.plugins_skipped', code, log)
            args = ['--exefs', ctx.dest / 'exefs', '--out', gen]
            code, log = run_steady(ctx, 'lift', layout.recomp / 'gen.py', args + ['--patches', plain], parse)
        if code:   # without any mod code, so no mod is to blame
            if tool_crashed(code, log):
                raise InstallError('lift.crashed', log=str(log))
            raise InstallError('lift.failed', code=code, log=str(log))
        # The mods' data writes must stay off the bytes the lifted code reads as constants (its jump tables), which only
        # the lift knows: gen.py lists them in folded.txt, and a file that writes them becomes unsupported
        if exefs_data(ctx).is_file():
            code, log = run_steady(ctx, 'lift', layout.tools / 'exefs_patches.py',
                                   ['--exefs', ctx.dest / 'exefs', '--status', exefs_status(ctx), '--data',
                                    exefs_data(ctx), '--folded', gen / 'main' / 'folded.txt'])
            if code:
                drop([exefs_status(ctx), exefs_data(ctx)])
                skip('warn.exefs_skipped', code, log)
        for warn, log in skipped.items():
            rep.warning(warn, log=str(log))
        note_skipped(ctx, {warn: failure_text(log) for warn, log in skipped.items()}, any(crashed))
        warn_unsteady(ctx)
        (gen / STAMP).write_text(ctx.keys['lift'] + '\n')
        return {}


# ---- 5. compile

NINJA_LINE = re.compile(r'^\[(\d+)/(\d+)\] ')


def runtime_key(ctx):
    """Fingerprint of what totk.exe is built from besides the lifted code: the runtime, the toolchain and the build
    tools. Shader preparation depends on these, not on the code cheats a lift adds."""
    layout, cpu = ctx.layout, getattr(ctx, 'cpu', 'v3')
    # without the lines that name clang's folder: the build kit of a moved install folder is the same toolchain
    clang = '\n'.join(line for line in subprocess.run([str(layout.clang), '--version'], capture_output=True,
                                                       text=True).stdout.splitlines()
                      if not line.startswith(('InstalledDir:', 'Configuration file:')))
    tools = [layout.tools / n for n in ('build_game.py', 'build_file.py', 'build_kit.py', 'build_objects.py', 'build_parts.py', 'romfs_index.py', 'check_content.py', 'check_isa.py')]
    return fingerprint('runtime-1', cpu, layout.runtime_lib_for(cpu), layout.runtime, layout.deps or 'system',
                       layout.sysroot or 'host', *tools, clang, *[d.name for d in layout.dlls])


def abi_key(ctx, kind):
    """A narrow runtime digest ('shader' or 'plugin', tools/runtime_abi.py), or runtime_key() when the release carries
    no such digest (one built before the digest files existed, or a folder that is not a release): a runtime change then
    reruns the step, which is only slower, never wrong."""
    digest = runtime_abi.read_or_compute_abi(ctx.layout.runtime, kind)
    return digest or runtime_key(ctx)


def build_args(ctx, gen):
    """tools/build_game.py's arguments for a totk.exe of the lifted C in gen, built in <temp>/build."""
    layout, dest = ctx.layout, ctx.dest
    cpu = getattr(ctx, 'cpu', 'v3')
    lib = layout.runtime_lib_for(cpu)
    pgo = layout.pgo(game_version(ctx))
    return ['--gen', gen, '--out', ctx.temp / 'build', '--toolchain', layout.llvm, '--cpu', cpu,
            *(['--deps', layout.deps] if layout.deps else []), *(['--sysroot', layout.sysroot] if layout.sysroot else []),
            '--runtime', layout.runtime, *(['--runtime-lib', lib] if lib else ()), *(['--pgo', pgo] if pgo else ()),
            '--ninja', layout.ninja,
            '--version', version_tag(game_version(ctx)), '--expected', layout.expected(game_version(ctx)),
            '--exefs', dest / 'exefs', '--romfs', dest / 'romfs',
            '--profile', dest / 'profile',
            # the build kit and the temp folder move with the install folder: Ninja's paths relative to the kit
            *(['--portable'] if layouts.uses_kit(layout) else [])]


class Compile(Step):
    id = 'compile'

    def key(self, ctx):
        # The release string too: build_game.py bakes the VERSION of the tools' folder into totk.exe (the menu's title
        # line), and a release that leaves the lift and the runtime alone would otherwise keep the old exe and its
        # old version.
        return fingerprint('compile-4', ctx.keys['lift'], runtime_key(ctx), ctx.layout.release,
                           ctx.layout.pgo(game_version(ctx)) or 'no profile')

    def current(self, ctx, record):
        exe = ctx.dest / ('totk' + EXE)
        if not exe.is_file() or not (ctx.dest / 'romfs-index.bin').is_file():
            return False
        if plugins_stale(ctx) or code_skipped(ctx):   # the lift runs (Lift.current), and a transient step runs only with the step after it
            return False
        if not all((ctx.dest / d.name).is_file() for d in ctx.layout.dlls):
            return False
        return file_sha256(exe) == record.get('exe_sha256')

    def run(self, ctx):
        layout, rep, dest = ctx.layout, ctx.reporter, ctx.dest
        build = ctx.temp / 'build'
        phase = ['compile']

        def parse(line):
            m = NINJA_LINE.match(line)
            if m:
                rep.progress('compile', phase[0], int(m.group(1)), int(m.group(2)), 'objects')
            elif line.startswith('compile: '):
                phase[0] = 'link'
                rep.progress('compile', 'link', force=True)

        rep.progress('compile', 'compile', force=True)
        cpu = getattr(ctx, 'cpu', 'v3')
        code, log = run_build(ctx, 'compile', build_args(ctx, ctx.temp / 'gen'), parse,
                              lambda: phase.__setitem__(0, 'compile'))
        exe = build / ('totk' + EXE)
        if code and link_output_locked(log):
            raise InstallError('compile.exe_locked', path=str(exe), log=str(log))
        if code and compiler_crashed(log):
            raise InstallError('compile.crashed', log=str(log))
        if code or not exe.is_file():
            raise InstallError('compile.failed', code=code, log=str(log))
        try:
            replace_file(exe, dest / exe.name)
        except PermissionError:
            raise InstallError('compile.exe_in_use', path=str(dest / exe.name)) from None
        if (build / 'totk.sym').is_file():
            replace_file(build / 'totk.sym', dest / 'totk.sym')
        replace_file(build / 'romfs-index.bin', dest / 'romfs-index.bin')
        for dll in layout.dlls:
            replace_file(dll, dest / dll.name)
        warn_unsteady(ctx)
        return {'exe_sha256': file_sha256(dest / exe.name), 'cpu': cpu}


# ---- 6a. RomFS patches

ROMFS_PATCH_TOOLS = ('make_romfs_patches.py', 'ultrawide_layout.py', 'button_icons.py', 'fast_quick_menu.py')


class RomfsPatches(Step):
    """The game data patches the game runs with: romfs-patches for the Nintendo prompts, and romfs-patches-xbox /
    -xbox-label / -xbox-western / -playstation / -playstation-xbox / -playstation-western for the other prompt
    layouts (tools/make_romfs_patches.py --prompts; runtime/input_map.c input_prompts_folder picks one). All are
    written on every install, so the menu choices work without another run of the setup. Optional folders: when one
    fails, the game keeps the Switch prompts with that layout and the menu says the files are missing, so the setup
    warns once and goes on. The keyboard and mouse prompts are the PcPrompts step's.

    Its own step, keyed by the extraction and the generator only: the prepared shaders do not depend on these folders,
    and a runtime change that leaves the generator alone keeps them (they are 147 s of the 158 s `prepare` used to
    take)."""

    id = 'romfs_patches'

    def key(self, ctx):
        layout = ctx.layout
        tools = [layout.tools / n for n in ROMFS_PATCH_TOOLS]
        return fingerprint('romfs-patches-1', ctx.keys['extract'], *tools)

    def current(self, ctx, record):
        return (ctx.dest / 'romfs-patches' / 'manifest.tsv').is_file()

    def run(self, ctx):
        layout, rep, dest = ctx.layout, ctx.reporter, ctx.dest
        rep.progress('romfs_patches', 'write', force=True)
        # The seven folders are independent and each run is mostly level 19 compression, so they run side by side:
        # about the time of the slowest (47 s) instead of the sum (147 s).
        common = ['--version', version_tag(game_version(ctx)), '--romfs', dest / 'romfs']
        jobs = [('romfs_patches', layout.tools / 'make_romfs_patches.py', common + ['--out', dest / 'romfs-patches'])]
        for style in screens.PAD_PROMPTS:
            jobs.append((f'romfs_patches-{style}', layout.tools / 'make_romfs_patches.py',
                         common + ['--out', dest / f'romfs-patches-{style}', '--prompts', style]))
        for _, _, args in jobs:
            remove(args[args.index('--out') + 1])
        (code, log), *styles = run_tools_parallel(ctx, jobs)
        if code:
            raise InstallError('prepare.romfs_patches_failed', code=code, log=str(log))
        failed = None
        for style, (code, log) in zip(screens.PAD_PROMPTS, styles):
            if code:
                remove(dest / f'romfs-patches-{style}')
                failed = failed or (code, log)
        if failed:
            rep.warning('warn.xbox_prompts_failed', code=failed[0], log=str(failed[1]))
        return {}


# ---- 6b. prepare the shaders

TRANSLATED = re.compile(r'gfx_shader: prepare: (\d+) of (\d+) pairs')
# runtime/vk_pipeline.c lb_warm_prepared: variants the driver crashed on in an earlier run (tools/prepare_shaders.py
# runs the driver step again after such a crash)
SKIPPED = re.compile(r'prepare-shaders: (\d+) variants skipped: the graphics driver crashed')


class PrepareShaders(Step):
    """The shader translations and the driver's stage libraries: tools/prepare_shaders.py reads the shaders from the
    extracted RomFS/ExeFS, writes the seed records, and runs `totk.exe --prepare-shaders`, which translates each
    variant into the shader cache, writes shader-prepared.bin and builds its stage library once; then
    tools/pack_shader_cache.py folds the loose cache files into shader-cache.pack.

    Its key is the extraction, the translator, the shader list and the shader ABI digest (tools/runtime_abi.py): a
    runtime change outside shader translation and pipeline creation keeps the prepared shaders, while a change inside
    them (or a game version or translator update) rebuilds them. A release built before the digest existed falls back
    to the full runtime key and behaves as before."""

    id = 'prepare_shaders'

    def key(self, ctx):
        layout = ctx.layout
        xlate_id = layout.xlate.with_suffix('.id')
        tools = [layout.tools / n for n in ('prepare_shaders.py', 'shader_census.py', 'pack_shader_cache.py')]
        # not the compile key: a rebuild for the mods' code cheats keeps the prepared shaders
        return fingerprint('prepare-shaders-1', ctx.keys['extract'], abi_key(ctx, 'shader'),
                           layout.deps or 'system', layout.xlate, xlate_id, shader_list_text(layout), *tools)

    def current(self, ctx, record):
        dest = ctx.dest
        xlate = dest / ctx.layout.xlate.name
        return ((dest / 'shader-prepared.bin').is_file()
                and xlate.is_file() and file_sha256(xlate) == record.get('xlate_sha256'))

    def run(self, ctx):
        layout, rep, dest = ctx.layout, ctx.reporter, ctx.dest
        xlate = dest / layout.xlate.name
        if xlate.is_file() and file_sha256(xlate) != file_sha256(layout.xlate):
            # Another translator: its cache keys differ, so the old translations would only take space.
            for name in ('shader-cache', 'shader-prepared.bin'):
                remove(dest / name)
        # totk.exe starts totk_xlate.exe as a child while it prepares shaders; a preparation that was stopped from
        # outside leaves that child holding this file, and Windows then refuses to replace it (issue #174).
        try:
            replace_file(layout.xlate, xlate)
        except PermissionError:
            raise InstallError('prepare.xlate_in_use', path=str(xlate)) from None
        xlate_id = layout.xlate.with_suffix('.id')
        if xlate_id.is_file():
            try:
                replace_file(xlate_id, xlate.with_suffix('.id'))
            except PermissionError:
                raise InstallError('prepare.xlate_in_use', path=str(xlate.with_suffix('.id'))) from None
        else:
            remove(xlate.with_suffix('.id'))

        shader_list = layout.shader_list
        if not shader_list:
            shader_list = ctx.temp / 'shader_list.tsv'
            shader_list.write_text(shader_list_text(layout), encoding='utf-8', newline='\n')

        skipped = [0]

        def parse(line):
            m = TRANSLATED.search(line)
            if m:
                rep.progress('prepare_shaders', 'translate', int(m.group(1)), int(m.group(2)), 'shaders')
            elif SKIPPED.search(line):
                skipped[0] = int(SKIPPED.search(line).group(1))
            elif 'listed variants' in line:
                rep.progress('prepare_shaders', 'translate', force=True)
            elif 'gfx_shader: prepare:' in line and 'translated' in line and 'programs' in line:
                rep.progress('prepare_shaders', 'libraries', force=True)

        rep.progress('prepare_shaders', 'seed', force=True)
        code, log = run_tool(ctx, 'prepare_shaders', layout.tools / 'prepare_shaders.py',
                             [dest, '--version', version_tag(game_version(ctx)), '--romfs', dest / 'romfs', '--exefs',
                              dest / 'exefs', '--list', shader_list], parse)
        if code or not (dest / 'shader-prepared.bin').is_file():
            # The loader stopped the game before it ran: name the library rather than exit code 127
            missing = loader_missing(log)
            if missing:
                raise InstallError('prepare.libraries_missing', libraries=', '.join(missing),
                                   packages=library_packages(missing), log=str(log))
            raise InstallError('prepare.shaders_failed', code=code, log=str(log))
        if skipped[0]:
            rep.warning('warn.shaders_skipped', count=skipped[0], log=str(log))

        # One shader-cache.pack instead of four files per shader (~117,000): totk.exe reads the pack first.
        rep.progress('prepare_shaders', 'pack', force=True)
        code, log = run_tool(ctx, 'prepare_shaders', layout.tools / 'pack_shader_cache.py', [dest / 'shader-cache'])
        if code:
            raise InstallError('prepare.pack_failed', code=code, log=str(log))
        return {'xlate_sha256': file_sha256(xlate)}


# ---- 6b. Keyboard and mouse prompts

def bind_lines(dest):
    """The bind_ lines of the install's totk.ini (the Controls tab writes them), '' without the file."""
    try:
        text = (dest / 'totk.ini').read_text(encoding='utf-8-sig', errors='replace')
    except OSError:
        return ''
    # cfg.c accepts the TOTK_ prefix and quoted values. Keep the complete binding lines in the fingerprint and pass
    # the ini to the generator even when its only binding uses that prefix.
    return '\n'.join(line.strip() for line in text.splitlines()
                     if re.match(r'^\s*(?:totk_)?bind_\w+\s*=', line, re.IGNORECASE))


def pc_binds(dest):
    """make_romfs_patches.py's --binds argument for the keyboard and mouse prompts: totk.ini when it has bind_ lines."""
    return ['--binds', dest / 'totk.ini'] if bind_lines(dest) else []


class PcPrompts(Step):
    """romfs-patches-pc (16:9), for prompts = pc: the prompts drawn as the keys and mouse buttons of totk.ini's bind_
    lines (make_romfs_patches.py --prompts pc --binds), the keyboard defaults without them. Its own step, keyed by those
    lines, so running the setup again after a change of the bindings draws the prompts again and leaves the shaders
    alone. The shaped romfs-patches-pc-<w>x<h> are the Shapes step's, which follows this key. Optional like the Xbox
    prompts: a failure warns, and the game keeps the Switch prompts."""
    id = 'pc_prompts'

    def key(self, ctx):
        layout = ctx.layout
        tools = [layout.tools / n for n in ROMFS_PATCH_TOOLS]
        return fingerprint('pc-prompts-1', ctx.keys['extract'], *tools, bind_lines(ctx.dest))

    def current(self, ctx, record):
        return record.get('failed') or (ctx.dest / 'romfs-patches-pc' / 'manifest.tsv').is_file()

    def run(self, ctx):
        layout, rep, dest = ctx.layout, ctx.reporter, ctx.dest
        rep.progress('pc_prompts', 'draw', force=True)
        plain = dest / 'romfs-patches-pc'
        remove(plain)
        code, log = run_tool(ctx, 'prepare-pc', layout.tools / 'make_romfs_patches.py',
                             ['--version', version_tag(game_version(ctx)), '--romfs', dest / 'romfs', '--out', plain,
                              '--prompts', 'pc', *pc_binds(dest)])
        if code:
            remove(plain)
            rep.warning('warn.xbox_prompts_failed', code=code, log=str(log))
            return {'failed': True}
        return {}


# ---- 6b. screen shapes

SHAPED_FOLDER = re.compile(r'^romfs-patches(?:-(?:%s))?-\d+x\d+(?:-hud(?:16|21)x9)?$'
                           % '|'.join(map(re.escape, screens.PROMPTS_STYLES)))
# make_romfs_patches.py writes <folder>.part-<pid> and renames it to <folder> when it is complete. A run that was
# stopped (the PC turned off under a generator the game started, runtime/romfs.c romfs_folders_prepare) leaves its
# folder behind: one whose files did not change for PART_STALE_S is such a leftover, a younger one may belong to a
# generator running now. SHAPED_FOLDER matches neither.
PART_FOLDER = re.compile(r'^romfs-patches[\w.-]*\.part-[\w-]+$')
PART_STALE_S = 3600


def stale_parts(dest, now=None):
    """The leftover .part folders of make_romfs_patches.py runs in dest."""
    now = time.time() if now is None else now
    found = []
    for folder in dest.iterdir() if dest.is_dir() else ():
        if not (folder.is_dir() and not folder.is_symlink() and PART_FOLDER.match(folder.name)):
            continue
        try:
            newest = max([folder.stat().st_mtime] + [f.stat().st_mtime for f in folder.rglob('*')])
        except OSError:
            continue
        if now - newest > PART_STALE_S:
            found.append(folder)
    return found


def hud_width(dest):
    """The selected HUD cap, with the same default as runtime/cfg.c."""
    try:
        text = (dest / 'totk.ini').read_text(encoding='utf-8-sig', errors='replace')
    except OSError:
        text = ''
    value = (screens.ini_value(text, 'hud_width') or 'full').lower()
    return value if value in ('16:9', '21:9') else 'full'


def shape_hud(size, hud):
    """The selected cap when at least 1% narrower than the shape, as make_romfs_patches.py requires."""
    w, h = (int(v) for v in size.split('x'))
    cap = {'16:9': 16 / 9, '21:9': 21 / 9}.get(hud)
    return hud if cap and cap < w / h * 0.99 else None


class Shapes(Step):
    """romfs-patches-<w>x<h> (the UI laid out for a shape, make_romfs_patches.py --aspect) and, with Xbox, PlayStation or
    PC prompts
    in totk.ini, romfs-patches-<style>-<w>x<h> (that layout with those prompts), for the shapes this player needs:
    those of the connected displays and of the totk.ini output_res, one folder per shape (installer/screens.py; the
    game maps its resolution to the folder in runtime/romfs.c overlay_init). A setup before this step wrote all 15
    sizes for every prompts style, 64 folders. The key holds the shapes, prompts style and selected HUD width, so a run after a
    monitor or settings change (or its rebuild mode) writes only these again; the game also starts the generator for a
    folder its settings need and the install lacks, at start and from its menu (runtime/romfs.c romfs_folders_prepare,
    make_romfs_patches.py --background), whose unfinished .part folders the clean-up below leaves alone."""

    id = 'shapes'

    def wanted(self, ctx):
        if not hasattr(ctx, 'shapes_wanted'):
            ctx.shapes_wanted = screens.wanted(ctx.dest)
        return ctx.shapes_wanted

    def key(self, ctx):
        sizes, style = self.wanted(ctx)
        # The pc prompts' shaped folders are drawn from the same bindings as romfs-patches-pc, so they follow its key
        prompts = ctx.keys.get('pc_prompts', '') if style == 'pc' else ''
        # Without a capped folder to write (hud_width full, or no shape wider than the cap) the key stays the one a
        # setup before hud_width wrote, so an existing install does not prepare its shaped folders again
        hud = hud_width(ctx.dest)
        if not any(shape_hud(size, hud) for size in sizes):
            return fingerprint('shapes-2', ctx.keys.get('romfs_patches', ''), prompts, style or 'nintendo', *sizes)
        return fingerprint('shapes-3', ctx.keys.get('romfs_patches', ''), prompts, style or 'nintendo', hud, *sizes)

    def current(self, ctx, record):
        return not record.get('failed') and all((ctx.dest / name / 'manifest.tsv').is_file()
                                               for name in record.get('folders', []))

    def run(self, ctx):
        layout, rep, dest = ctx.layout, ctx.reporter, ctx.dest
        sizes, style = self.wanted(ctx)
        rep.log(f'shapes: displays {screens.displays()}, layouts for {sizes or "none"}, prompts {style or "nintendo"}')
        for old in dest.iterdir() if dest.is_dir() else ():
            if old.is_dir() and SHAPED_FOLDER.match(old.name):
                remove(old)
        version = version_tag(game_version(ctx))
        plain = dest / f'romfs-patches-{style}' if style else None
        folders, failed = [], None
        hud = hud_width(dest)
        for i, size in enumerate(sizes):
            rep.progress('shapes', 'layouts', i, len(sizes), 'shapes', force=True)
            cap = shape_hud(size, hud)
            # Keep the full layout as a fallback, plus only the cap this player selected for this shape.
            for variant in (None, cap) if cap else (None,):
                suffix = '-hud' + variant.replace(':', 'x') if variant else ''
                hud_args = ['--hud', variant] if variant else []
                out = dest / f'romfs-patches-{size}{suffix}'
                code, log = run_tool(ctx, 'shapes', layout.tools / 'make_romfs_patches.py',
                                     ['--version', version, '--romfs', dest / 'romfs', '--out', out, '--aspect', size,
                                      *hud_args])
                if code:
                    raise InstallError('prepare.romfs_patches_failed', code=code, log=str(log))
                folders.append(out.name)
                # Reuse the selected prompts' fonts/messages/table; PC layouts retain the player's bindings.
                if not plain or not (plain / 'manifest.tsv').is_file():
                    continue
                out = dest / f'romfs-patches-{style}-{size}{suffix}'
                code, log = run_tool(ctx, f'shapes-{style}', layout.tools / 'make_romfs_patches.py',
                                     ['--version', version, '--romfs', dest / 'romfs', '--out', out, '--prompts', style,
                                      '--aspect', size, *hud_args, '--reuse', plain,
                                      *(pc_binds(dest) if style == 'pc' else ())])
                if code:
                    remove(out)
                    failed = failed or (code, log)
                else:
                    folders.append(out.name)
        rep.progress('shapes', 'layouts', len(sizes), len(sizes), 'shapes', force=True)
        if failed:
            rep.warning('warn.xbox_prompts_failed', code=failed[0], log=str(failed[1]))
        return {'folders': folders, 'sizes': sizes, 'style': style, 'hud': hud, 'failed': bool(failed)}


# ---- 6b. colour looks

class ColorLooks(Step):
    """The eight colour looks that come with the game (tools/color_looks.py): their LUTs in color-luts/ and presets in
    color-presets/, which F1 > Colour lists. The tool rewrites only its own files (and missing ones), so a preset the
    player changed and saved is kept. The key is the tool's own hash, so a setup writes them again only when the looks
    change; a look the player deleted stays deleted until then. A failure is logged and tried again on the next run:
    the game runs without the looks."""

    id = 'color_looks'

    def key(self, ctx):
        return fingerprint('color-looks-1', file_sha256(ctx.layout.tools / 'color_looks.py'))

    def current(self, ctx, record):
        return not record.get('failed')

    def run(self, ctx):
        code, log = run_tool(ctx, 'color_looks', ctx.layout.tools / 'color_looks.py', ['--dest', ctx.dest])
        if code:
            ctx.reporter.log(f'color_looks: the colour looks were not written (exit {code}, log {log}); '
                             'the next setup run tries again')
            return {'failed': True}
        return {}


# ---- 7. NVIDIA DLSS

# NVIDIA's DLSS library, which NGX loads from the folder of totk.exe (runtime/ngx.c). The setup does not ship it:
# with --dlss it downloads NVIDIA's own copy from the DLSS SDK repository (NVIDIA RTX SDK license) at a pinned tag and
# checks its hash. The game runs without it; dlaa and the DLSS modes then do nothing.
DLSS_DLL = 'nvngx_dlss.dll'
DLSS_VERSION = '310.9.1'
DLSS_URL = f'https://raw.githubusercontent.com/NVIDIA/DLSS/v{DLSS_VERSION}/lib/Windows_x86_64/rel/{DLSS_DLL}'
DLSS_SIZE = 58956912
DLSS_SHA256 = '3975567b8943c53acce397f2b72380092f84f162d00b0d2c7d08a1025c563983'
DLSS_LICENSE = 'https://github.com/NVIDIA/DLSS/blob/main/LICENSE.txt'


def nvidia_rtx(host):
    """An NVIDIA RTX GPU among the host check's Vulkan devices: the GPUs DLSS runs on."""
    return any('NVIDIA' in d['name'].upper() and 'RTX' in d['name'].upper() for d in (host or {}).get('devices', []))


class Dlss(Step):
    """With --dlss on Windows and an NVIDIA RTX GPU: nvngx_dlss.dll next to totk.exe. A DLSS library the player put
    there (another version) is kept. A failed download warns and is tried again on the next run; the game runs
    without it."""

    id = 'dlss'

    def key(self, ctx):
        if not getattr(ctx.options, 'dlss', False):
            return fingerprint('dlss-1', 'off')
        return fingerprint('dlss-1', DLSS_VERSION, DLSS_SHA256)

    def current(self, ctx, record):
        if record.get('failed'):
            return False
        # The host check runs before planning: a portable install may now have an RTX GPU or be on Windows.
        if record.get('skipped') == 'no_rtx':
            return os.name != 'nt' or not nvidia_rtx(getattr(ctx, 'host', None))
        if record.get('skipped') == 'not_windows':
            return os.name != 'nt'
        if record.get('installed') or record.get('kept'):
            return (ctx.dest / DLSS_DLL).is_file()
        return True

    def run(self, ctx):
        if not getattr(ctx.options, 'dlss', False):
            return {}
        if os.name != 'nt':
            return {'skipped': 'not_windows'}
        if not nvidia_rtx(getattr(ctx, 'host', None)):
            # The box is ticked by default, so most players without an RTX GPU never chose it: a log line, no warning
            ctx.reporter.log('dlss: no NVIDIA RTX GPU among the Vulkan devices, nothing downloaded')
            return {'skipped': 'no_rtx'}
        rep, target = ctx.reporter, ctx.dest / DLSS_DLL
        if target.is_file():
            if file_sha256(target) == DLSS_SHA256:
                return {'installed': DLSS_VERSION}
            rep.warning('warn.dlss_kept', path=str(target))
            return {'kept': True}
        part = ctx.temp / (DLSS_DLL + '.part')
        rep.progress('dlss', 'download', 0, DLSS_SIZE, 'bytes', force=True)
        rep.log(f'dlss: {DLSS_URL} (license {DLSS_LICENSE})')
        try:
            part.parent.mkdir(parents=True, exist_ok=True)
            h, done = hashlib.sha256(), 0
            with urllib.request.urlopen(DLSS_URL, timeout=60) as r, open(part, 'wb') as f:
                while block := r.read(1 << 20):
                    f.write(block)
                    h.update(block)
                    done += len(block)
                    rep.progress('dlss', 'download', min(done, DLSS_SIZE), DLSS_SIZE, 'bytes')
            if done != DLSS_SIZE or h.hexdigest() != DLSS_SHA256:
                raise OSError(f'{done} bytes, SHA-256 {h.hexdigest()[:16]}, not the expected file')
            replace_file(part, target)
            remove(part)
        # urllib's errors, timeouts and a bad file; a connection cut mid-file raises http.client.IncompleteRead,
        # which is not an OSError
        except (OSError, http.client.HTTPException) as e:
            remove(part)
            rep.warning('warn.dlss_download_failed', url=DLSS_URL, detail=str(e)[:300])
            return {'failed': True}
        return {'installed': DLSS_VERSION}


# ---- 8. AMD FSR

# AMD's FSR 4 for scene_upscaler = fsr4 (runtime/vk_ffx.c): the ffx-api loader and the upscaler effect, which the
# loader finds next to itself. AMD's FSR SDK license lets them be redistributed in binary form with its notice
# (THIRD_PARTY_NOTICES.md); the setup still does not ship them: with --fsr it downloads AMD's signed copies from the SDK
# repository at a pinned tag and checks their hashes. The game runs without them; scene_upscaler = fsr4 then does
# nothing.
FSR_VERSION = '2.4.0'   # the FSR SDK release; the upscaler DLL is FSR 4.1.2 (FSR 3.1.6 inside goes unused)
FSR_BASE = (f'https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/v{FSR_VERSION}/'
            'Kits/FidelityFX/signedbin/')
FSR_FILES = (   # name, size, SHA-256
    ('amd_fidelityfx_loader_vk.dll', 39184, '38a56a01fb3565c0757d9f5c1e4e69de4b65e5f2e5769b323b200dc1f142bab9'),
    ('amd_fidelityfx_upscaler_vk.dll', 36135696, '4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7'),
)
FSR_LICENSE = f'https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/blob/v{FSR_VERSION}/docs/license.md'


class Fsr(Step):
    """With --fsr on Windows: AMD's FSR loader and upscaler next to totk.exe; the game pins FSR 4 where they offer it
    for the GPU. Libraries the player put there (other versions) are kept. A failed download warns and is tried again
    on the next run; the game runs without them."""

    id = 'fsr'

    def key(self, ctx):
        if not getattr(ctx.options, 'fsr', False):
            return fingerprint('fsr-2', 'off')
        return fingerprint('fsr-2', FSR_VERSION, *(sha for _, _, sha in FSR_FILES))

    def current(self, ctx, record):
        if record.get('failed'):
            return False
        if record.get('kept'):
            present = [(ctx.dest / name, sha) for name, _, sha in FSR_FILES if (ctx.dest / name).is_file()]
            # Older runs kept an interrupted install's matching half as if it belonged to the player.
            # A differing library still belongs to the player; only a missing pinned member needs repair.
            return any(file_sha256(path) != sha for path, sha in present) or len(present) == len(FSR_FILES)
        return not record.get('installed') or all((ctx.dest / name).is_file() for name, _, _ in FSR_FILES)

    def run(self, ctx):
        if not getattr(ctx.options, 'fsr', False):
            return {}
        if os.name != 'nt':
            return {'skipped': 'not_windows'}
        rep = ctx.reporter
        present = [ctx.dest / name for name, _, _ in FSR_FILES if (ctx.dest / name).is_file()]
        if any(path.is_file() and file_sha256(path) != sha for name, _, sha in FSR_FILES
               for path in (ctx.dest / name,)):
            # Never mix the pinned SDK with a library from another version, even if only one is present.
            rep.warning('warn.fsr_kept', path=str(present[0]))
            return {'kept': True}
        missing = [(name, size, sha) for name, size, sha in FSR_FILES if not (ctx.dest / name).is_file()]
        if not missing:
            return {'installed': FSR_VERSION}
        total, done = sum(size for _, size, _ in missing), 0
        rep.progress('fsr', 'download', 0, total, 'bytes', force=True)
        rep.log(f'fsr: {FSR_BASE} (license {FSR_LICENSE})')
        parts, published = [], []
        try:
            for name, size, sha in missing:
                url, part = FSR_BASE + name, ctx.temp / (name + '.part')
                parts.append(part)
                part.parent.mkdir(parents=True, exist_ok=True)
                h, got = hashlib.sha256(), 0
                with urllib.request.urlopen(url, timeout=60) as r, open(part, 'wb') as f:
                    while block := r.read(1 << 20):
                        f.write(block)
                        h.update(block)
                        got += len(block)
                        rep.progress('fsr', 'download', min(done + got, total), total, 'bytes')
                if got != size or h.hexdigest() != sha:
                    raise OSError(f'{name}: {got} bytes, SHA-256 {h.hexdigest()[:16]}, not the expected file')
                done += size
            # Check all missing members before publishing. A killed run may leave a matching subset, which the
            # next run completes without replacing its existing files.
            for (name, _, _), part in zip(missing, parts):
                target = ctx.dest / name
                replace_file(part, target)
                published.append(target)
                remove(part)
        # urllib's errors, timeouts and a bad file; a connection cut mid-file raises http.client.IncompleteRead,
        # which is not an OSError
        except (OSError, http.client.HTTPException, KeyboardInterrupt) as e:
            for path in [*published, *parts]:
                try:
                    remove(path)
                except OSError as cleanup_error:
                    rep.log(f'fsr: could not remove incomplete install file {path}: {cleanup_error}')
            if isinstance(e, KeyboardInterrupt):
                raise
            rep.warning('warn.fsr_download_failed', url=FSR_BASE, detail=str(e)[:300])
            return {'failed': True}
        return {'installed': FSR_VERSION}


# ---- 9. clean up

class Cleanup(Step):
    id = 'cleanup'
    always = True

    def run(self, ctx):
        rep, dest = ctx.reporter, ctx.dest
        rep.progress('cleanup', 'ini', force=True)
        opts = getattr(ctx, 'options', None)
        want_preset = getattr(opts, 'preset', False) or getattr(opts, 'reset_preset', False)
        force_preset = getattr(opts, 'reset_preset', False)
        preset_settings = None
        if want_preset:
            detected = presets.detect_current(host=getattr(ctx, 'host', None))
            preset_settings = detected.settings
            rep.log(f'cleanup: recommended preset for this PC: {detected.label} ({detected.summary})')
        try:
            ini.write(dest, ctx.lang, ctx.layout.ini_example, preset=preset_settings, force_preset=force_preset)
        except OSError as e:
            raise InstallError('cleanup.ini_failed', detail=str(e)) from None
        zgw_skin_save_choice(dest, zgw_skin_choice(ctx))
        ctx.state['lang'] = ctx.lang
        (dest / 'profile').mkdir(exist_ok=True)
        rep.progress('cleanup', 'temp', force=True)
        for stale in [*dest.glob('update-merge-*'), *stale_parts(dest)]:
            remove(stale)
        for name in ('check', 'unpacked', 'shader_list.tsv', 'shared-fonts'):   # gen/ and build/ stay for the next rebuild
            remove(ctx.temp / name)
        romfs_problem(dest / 'romfs', expected_update(ctx))
        write_rebuild_command(ctx)
        manifest = getattr(ctx, 'update_manifest', None)
        if manifest is not None:
            # The update download's toolchain assertion held for this run, and the output is checked and recorded; a
            # later setup is checked on its own.
            try:
                Path(manifest).unlink(missing_ok=True)
            except OSError as e:
                rep.log(f'cleanup: the update manifest stays: {e}')
        return {}


# Puts the release folder or the build kit (the argument after -c, made absolute: the kit's is relative to the install
# folder) on sys.path and runs installer.gui with the rest. `-m installer.gui` finds the package only through the
# release Python's ._pth: the Linux release's Python and the dev-mode embeddable one lack that entry, and totk.exe
# starts the command in the install folder.
REBUILD_BOOT = ('import os, runpy, sys; sys.path.insert(0, os.path.abspath(sys.argv.pop(1))); '
                "runpy.run_module('installer.gui', run_name='__main__', alter_sys=True)")


def rebuild_command(ctx):
    """The command that starts the setup window in its rebuild mode on this install folder (installer/gui.py
    --rebuild): pythonw beside the setup's Python on Windows, so no console opens. In a repository that is the Python
    running this setup: the tools' embeddable Python there has no tkinter.
    In the Linux AppImage the release folder is the AppImage's mount (/tmp/.mount_*), which goes away when the setup
    exits, so a path into it would fail to start later and the game would keep its old code. The command starts the
    AppImage file itself instead ($APPIMAGE, set by the AppImage runtime); its AppRun passes the arguments to
    installer.gui."""
    layout = ctx.layout
    appimage = os.environ.get('APPIMAGE', '')
    if not layout.dev and appimage and Path(appimage).is_file():
        return [str(Path(appimage).resolve()), '--rebuild', str(ctx.dest)]
    python = Path(sys.executable) if layout.dev else layout.python
    if os.name == 'nt' and python.with_name('pythonw.exe').is_file():
        python = python.with_name('pythonw.exe')
    root, dest = str(layout.root), str(ctx.dest)
    if layouts.uses_kit(layout) and layout.root.resolve() == layouts.kit_folder(ctx.dest).resolve():
        # the build kit: paths relative to the install folder, which totk.exe resolves against its own folder and
        # starts the command in, so a moved install folder keeps its rebuild
        python = Path(layouts.KIT) / python.relative_to(layout.root)
        root, dest = layouts.KIT, '.'
    return [str(python), '-c', REBUILD_BOOT, root, '--root', root, '--rebuild', dest]


def write_rebuild_command(ctx):
    """build-cache/rebuild.txt in the install folder: rebuild_command, one argument per line, for totk.exe."""
    cache = ctx.dest / 'build-cache'
    cache.mkdir(exist_ok=True)
    tmp = cache / 'rebuild.txt.tmp'
    tmp.write_text('\n'.join(rebuild_command(ctx)) + '\n', encoding='utf-8', newline='\n')
    os.replace(tmp, cache / 'rebuild.txt')


def romfs_problem(romfs, expected):
    """Raise cleanup.romfs_unreadable unless romfs/ still holds the verified image. The game opens romfs.bin at start;
    an install whose romfs/ went empty and unreadable after the extraction verified it (a folder Windows was still
    deleting, #107) reported success and the game stopped at its first file read."""
    try:
        ok = extract.romfs_verified(romfs, expected) and (romfs / 'romfs.bin').stat().st_size == expected['romfs']['size']
        if ok:
            with open(romfs / 'romfs.bin', 'rb') as f:
                f.read(1)
    except (OSError, ValueError):
        ok = False
    if not ok:
        raise InstallError('cleanup.romfs_unreadable', path=str(romfs))


def all_steps():
    # ZgwSkin follows MergeMods: ZGW as a .tkcl archive is read from its prepared merge.
    return [Check(), Kit(), Fonts(), Extract(), MergeMods(), ZgwSkin(), CoopPeer(), GroundBands(), Lift(), Compile(), RomfsPatches(), PrepareShaders(),
            PcPrompts(), Shapes(), ColorLooks(), Dlss(), Fsr(), Cleanup()]


def steps_of(layout):
    """all_steps, without the co-op mod's in a setup that is not made for testing online co-op."""
    online = (layout.tools / 'coop' / CoopPeer.ONLINE_MARK).is_file()
    return [s for s in all_steps() if online or s.id != CoopPeer.id]
