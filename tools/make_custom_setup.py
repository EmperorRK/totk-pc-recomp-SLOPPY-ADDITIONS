"""Assemble a standalone custom TotK-Setup Windows folder and optional zip from a stock release base.

    python tools\\make_custom_setup.py --base <stock TotK-Setup-0.5.1> --out D:\\TotK-Setup-0.5.1-Custom \\
        --gen "<test install>\\build-cache\\work\\gen" --zip D:\\TotK-Setup-0.5.1-Custom-windows.zip

Clones the immutable toolchain and binary dependencies read-only from --base (python/, llvm/, bin/,
runtime/deps/, data/, licenses/, THIRD_PARTY_NOTICES.md), builds TotK-Setup.exe and both libtotkrt.a
(x86-64-v3) and libtotkrt-v2.a (x86-64-v2) from the current repo's runtime/, syncs runtime headers,
install-side sources, recomp/, tools/, installer/, totk.ini.example, stamps VERSION as
<semver>-custom+<short_sha>, and runs check_content + clean-env bundle & GUI selftests.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import time
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_game  # noqa: E402
import build_tkmerge  # noqa: E402
import check_content  # noqa: E402
import license_texts  # noqa: E402
import pgo  # noqa: E402
import release_manifest  # noqa: E402
import runtime_abi  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer.layout import KIT_ITEMS  # noqa: E402

# Immutable toolchain/binary items cloned read-only from the stock --base setup folder.
IMMUTABLE_DIRS = ('python', 'llvm', 'bin', 'data', 'licenses')
IMMUTABLE_FILES = ('THIRD_PARTY_NOTICES.md',)

# Repo scripts/data matching tools/make_release.py (all installer steps & runtime helpers).
TOOLS_FILES = [
    'build_game.py', 'build_file.py', 'build_kit.py', 'build_objects.py', 'build_parts.py',
    'build_shaders.py', 'button_icons.py', 'color_looks.py', 'fast_quick_menu.py', 'check_content.py', 'check_isa.py',
    'extract.py', 'hostmem.py', 'import_ptbr.py', 'make_romfs_patches.py', 'pack_shader_cache.py',
    'prepare_shaders.py', 'release_manifest.py', 'romfs_index.py', 'runtime_abi.py', 'shader_census.py',
    'shader_list.py', 'ultrawide_layout.py', 'modcode.py', 'cheats.py', 'exefs_patches.py', 'exefs_plugins.py', 'plugin_record.py',
    'plugin_hooks.py', 'plugin_code.py', 'txtg.py',
    'imgops.py', 'ground_bands.py', 'zgw_skin.py', 'zgw_eyes.py', 'zgw_face.py', 'zgw_matmaps.py', 'zgw_outfit_maps.py', 'matl_index.py',
]
TOOLS_DIRS = ['data']   # --online adds coop
RUNTIME_SUFFIXES = {'.h', '.inc', '.ico'}
PROBES = ['--probe-kernel', '--probe-vkexec', '--probe-nvn-tex', '--probe-shader']


def copy_tree(src, dst, skip=lambda rel: False):
    """Copy src into dst file by file (sorted), skipping entries where skip(posix_rel) is True."""
    for p in sorted(src.rglob('*')):
        rel = p.relative_to(src)
        if p.is_dir() or skip(rel.as_posix()):
            continue
        (dst / rel).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(p, dst / rel)


def clean_env(*path_dirs):
    """Sanitized environment with only Windows system directories plus path_dirs on PATH."""
    system = os.environ.get('SystemRoot', r'C:\Windows')
    keep = ('SYSTEMROOT', 'SYSTEMDRIVE', 'TEMP', 'TMP', 'USERPROFILE', 'LOCALAPPDATA',
            'APPDATA', 'COMSPEC', 'PATHEXT', 'NUMBER_OF_PROCESSORS')
    env = {k: v for k, v in os.environ.items() if k.upper() in keep}
    env['PATH'] = os.pathsep.join([*(str(Path(d)) for d in path_dirs), rf'{system}\System32', system])
    return env


def run(cmd, **kw):
    print('+', ' '.join(str(c) for c in cmd), flush=True)
    return subprocess.run([str(c) for c in cmd], check=True, **kw)


def mib(n):
    return f'{n / (1 << 20):.1f} MiB'


def dir_size(p):
    return sum(f.stat().st_size for f in Path(p).rglob('*') if f.is_file())


def git(*args):
    r = subprocess.run(['git', '-C', str(ROOT), *args], capture_output=True, text=True)
    return r.stdout.strip() if r.returncode == 0 else ''


def custom_version():
    """'<VERSION>-custom+<short_sha>' for a release (built on main, or at the tag v<VERSION>), and
    '<VERSION>-<branch>+<short_sha>' for a test build from any other branch, so players and testers can tell them apart:
    tools/build_game.py display_version shows '1.5.0' for the first and '1.5.0 (<branch>)' for the second."""
    sha = git('rev-parse', '--short', 'HEAD')
    if not sha:
        sys.exit('custom_version: git rev-parse failed')
    base_ver = (ROOT / 'VERSION').read_text(encoding='utf-8').strip()
    branch = git('rev-parse', '--abbrev-ref', 'HEAD')
    if branch == 'main' or git('tag', '--points-at', 'HEAD').split().count(f'v{base_ver}'):
        return f'{base_ver}-custom+{sha}'
    # a detached HEAD off any tag is named by its commit; a branch name is reduced to semver's [0-9A-Za-z-]
    name = ''.join(c if c.isascii() and (c.isalnum() or c == '-') else '-' for c in branch)
    if branch in ('', 'HEAD') or name.strip('-') == 'custom':
        name = f'test-{sha}'
    return f'{base_ver}-{name}+{sha}'


# ---- assembly steps --------------------------------------------------------------------------------------------------

def clone_base(base, out):
    """Copy immutable toolchain, binary dependencies, data, and launcher read-only from --base."""
    base = base.resolve()
    out = out.resolve()
    if out == base or base in out.parents or out in base.parents:
        sys.exit(f'refusing to write --out ({out}) overlapping --base ({base})')
    for d in IMMUTABLE_DIRS:
        src = base / d
        if not src.is_dir():
            sys.exit(f'missing directory in --base: {src}')
        copy_tree(src, out / d, lambda r: '__pycache__' in r)
    deps_src = base / 'runtime' / 'deps'
    if not deps_src.is_dir():
        sys.exit(f'missing runtime/deps in --base: {deps_src}')
    copy_tree(deps_src, out / 'runtime' / 'deps')
    for f in IMMUTABLE_FILES:
        src = base / f
        if not src.is_file():
            sys.exit(f'missing file in --base: {src}')
        shutil.copy2(src, out / f)
    # Setup ships Ninja as bin/totk_ninja.exe (installer/layout.py NINJA_NAME: Discord took a running ninja.exe for
    # Mark of the Ninja). Base kits from before that rename have bin/ninja.exe only, so the copy takes the new name.
    old_ninja, ninja = out / 'bin' / 'ninja.exe', out / 'bin' / 'totk_ninja.exe'
    if old_ninja.is_file():
        if ninja.is_file():
            old_ninja.unlink()
        else:
            old_ninja.rename(ninja)
    if not ninja.is_file():
        sys.exit(f'missing Ninja in --base: neither bin/totk_ninja.exe nor bin/ninja.exe in {base}')
    # Strip legacy components when cloning from an older --base (hactool, Tcl/Tk, cryptography/cffi/pycparser).
    for rel in (
        'bin/hactool.exe',
        'python/_tkinter.pyd', 'python/tcl90.dll', 'python/tcl9tk90.dll', 'python/zlib1.dll',
        'python/tkinter', 'python/tcl',
        'licenses/hactool-LICENSE.txt', 'licenses/tcl-license.terms', 'licenses/tk-license.terms',
        'licenses/libXft-copyright.txt', 'licenses/libXrender-copyright.txt',
    ):
        target = out / rel
        if target.is_dir():
            shutil.rmtree(target)
        elif target.is_file():
            target.unlink()
    site = out / 'python' / 'Lib' / 'site-packages'
    if site.is_dir():
        for pattern in ('cryptography', 'cryptography-*', 'cffi', 'cffi-*', 'pycparser', 'pycparser-*', '_cffi_backend*.pyd'):
            for item in site.glob(pattern):
                if item.is_dir():
                    shutil.rmtree(item)
                else:
                    item.unlink()


def add_skin_tools(out):
    """What tools/zgw_skin.py needs beyond the base: astcenc in tools/astcenc/ and Pillow in the bundled Python when
    the base's predates it (both pinned in tools/make_release.py PINS, and its licence text)."""
    import tarfile
    import make_release
    dst = out / 'tools' / 'astcenc'
    dst.mkdir(parents=True, exist_ok=True)
    for exe in ('astcenc-avx2.exe', 'astcenc-sse2.exe'):
        shutil.copy2(make_release.unpack('astcenc') / 'bin' / exe, dst / exe)
    lic = out / 'licenses' / 'astcenc-LICENSE.txt'
    if not lic.is_file():
        with tarfile.open(make_release.fetch('astcenc-src')) as t:
            lic.write_bytes(t.extractfile('astc-encoder-5.7.1/LICENSE.txt').read())
    site = out / 'python' / 'Lib' / 'site-packages'
    if not (site / 'PIL').is_dir():
        with zipfile.ZipFile(make_release.fetch('pillow-win')) as z:
            z.extractall(site)


def check_pgo_headers(out):
    """Verify the bundled PGO profiles' recorded runtime header digests match this repo."""
    for rec_path in sorted((out / 'data').glob('pgo-*.json')):
        record = json.loads(rec_path.read_text(encoding='utf-8'))
        stale = pgo.stale_headers(record, ROOT)
        if stale:
            print(f'make_custom_setup: warning: {rec_path.name} stale headers: {", ".join(stale)}', file=sys.stderr)
        else:
            print(f'pgo check: {rec_path.name} headers compatible (0 stale)')


def build_runtime(out, gen, work_dir, version_tag='v121', online=False):
    """Build libtotkrt.a (v3) and libtotkrt-v2.a (v2) with <out>'s llvm, then copy headers & INSTALL_SIDE C files."""
    rt = out / 'runtime'
    llvm = out / 'llvm'
    py = out / 'python' / 'python.exe'
    ninja = out / 'bin' / 'totk_ninja.exe'
    deps = rt / 'deps'
    pgo_files = sorted((out / 'data').glob('pgo-*.profdata'))
    pgo_arg = ['--pgo', pgo_files[-1]] if pgo_files else []
    env = clean_env(out / 'python', llvm / 'bin', out / 'bin')

    for cpu, lib_name in (('v3', 'libtotkrt.a'), ('v2', 'libtotkrt-v2.a')):
        bdir = work_dir / f'rtlib-{cpu}'
        bdir.mkdir(parents=True, exist_ok=True)
        run([py, '-B', ROOT / 'tools' / 'build_game.py', '--make-runtime-lib',
             '--toolchain', llvm, '--cpu', cpu, '--version', version_tag,
             '--deps', deps, '--ninja', ninja, '--gen', gen, '--out', bdir, *pgo_arg,
             *(['--online'] if online else [])],
            env=env)
        shutil.copy2(bdir / 'libtotkrt.a', rt / lib_name)

    # The companion builds the existing CPU map tile decoder with the kit's Clang.
    shutil.copy2(ROOT / 'runtime' / 'tex_astc.c', rt / 'tex_astc.c')
    for p in sorted((ROOT / 'runtime').rglob('*')):
        if p.is_file() and p.suffix in RUNTIME_SUFFIXES:
            rel = p.relative_to(ROOT / 'runtime')
            if rel.parts[0] == 'deps':
                continue
            (rt / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(p, rt / rel)
    for name in sorted(build_game.INSTALL_SIDE):
        shutil.copy2(ROOT / 'runtime' / name, rt / name)
    # the installer's narrow runtime digests (tools/runtime_abi.py): a runtime change outside shader preparation or
    # the plugin service run keeps the prepared shaders and the plugin lift across updates
    runtime_abi.write_abi_files(ROOT / 'runtime', rt)

    if not online:
        return
    # The co-op server program, shipped in bin/: its own main and the room, world and areas a hosting game has too.
    run([llvm / 'bin' / 'clang.exe', '-O2', '-std=gnu2x', '-I', ROOT / 'runtime', ROOT / 'server' / 'totk_coop_server.c',
         *(ROOT / 'runtime' / f for f in ('coop_relay.c', 'coop_world.c', 'coop_areas.c')),
         '-lws2_32', '-lbcrypt', '-o', out / 'bin' / 'totk-coop-server.exe'], env=env)


def sync_sources(out, online=False):
    """Copy recomp/, tools/, installer/, totk.ini.example, and stamp custom VERSION."""
    copy_tree(ROOT / 'recomp', out / 'recomp',
              lambda r: not r.endswith(('.py', '.txt', '.pchtxt')) or '__pycache__' in r)
    (out / 'tools').mkdir(exist_ok=True)
    for f in TOOLS_FILES:
        shutil.copy2(ROOT / 'tools' / f, out / 'tools' / f)
    for d in TOOLS_DIRS + (['coop'] if online else []):
        copy_tree(ROOT / 'tools' / d, out / 'tools' / d,
                  lambda r: '__pycache__' in r or r.endswith('.md'))
    copy_tree(ROOT / 'installer', out / 'installer',
              lambda r: '__pycache__' in r or r in ('core/start.c', 'core/start.rc', 'core/AppRun'))
    shutil.copy2(ROOT / 'totk.ini.example', out / 'totk.ini.example')
    shutil.copy2(ROOT / 'THIRD_PARTY_NOTICES.md', out / 'THIRD_PARTY_NOTICES.md')
    shutil.copy2(ROOT / 'LICENSE', out / 'LICENSE')
    license_texts.copy_texts(out / 'licenses', 'windows')   # the base may be from before some of these were there
    license_texts.require_texts(out, 'windows')
    tkmerge_dir = ROOT / 'build' / 'tkmerge'
    missing = [name for name in ('totk_tkmerge.exe', 'totk_tkmerge.id') if not (tkmerge_dir / name).is_file()]
    if missing:
        sys.exit(f'missing {", ".join(missing)} in {tkmerge_dir}: run `python tools/build_tkmerge.py` first (it reads '
                 'refs/TkSharp, which tools/fetch_refs.sh clones)')
    # The installer passes the flags the current tools/tkmerge source defines (merge --index); a helper built from older
    # source ignores them and the mod merge step fails one step later. The .id is build_tkmerge.compute_id over that
    # source, so a mismatch means the binary is stale.
    built_id = (tkmerge_dir / 'totk_tkmerge.id').read_text(encoding='utf-8').strip()
    want_id = build_tkmerge.compute_id(build_tkmerge.tksharp_pin())
    if built_id != want_id:
        sys.exit(f'{tkmerge_dir / "totk_tkmerge.exe"} is stale (id {built_id[:16]}, the source is {want_id[:16]}): '
                 'run `python tools/build_tkmerge.py` again')
    for name in ('totk_tkmerge.exe', 'totk_tkmerge.id'):
        shutil.copy2(tkmerge_dir / name, out / 'bin' / name)
    ver = custom_version()
    (out / 'VERSION').write_text(ver + '\n', encoding='utf-8')
    print(f'VERSION: {ver}')


# ---- verification, prove & zip ---------------------------------------------------------------------------------------

def check_folder(out):
    """Strip any stray __pycache__ and run check_content over every file in the custom setup folder."""
    for pc in list(out.rglob('__pycache__')):
        if pc.is_dir():
            shutil.rmtree(pc, ignore_errors=True)
    bad = []
    nfiles = 0
    for p in sorted(out.rglob('*')):
        if p.is_file():
            nfiles += 1
            bad += [f'{p.relative_to(out)}: {prob}' for prob in check_content.problems_for(p, allow_large=True)]
    if bad:
        sys.exit('game-derived content detected in custom setup folder:\n' + '\n'.join(bad))
    print(f'check_content: {nfiles} files, 0 hits')


def build_launcher(out):
    """TotK-Setup.exe from installer/launcher, built with the folder's llvm/ by tools/make_release.py build_launcher,
    so it carries this release's version information (the stock base's launcher has none)."""
    import make_release   # noqa: PLC0415 - only this step needs it
    make_release.build_launcher(out, out / 'llvm', custom_version())


def write_recomplauncher(out):
    """recomplauncher.json and recomplauncher.cmd at the top of the folder, written by tools/make_release.py
    write_recomplauncher. RecompLauncher reads the manifest only from a release download, so a release built here
    without it cannot be added to the launcher's catalog or set up by it."""
    import make_release   # noqa: PLC0415 - only this step needs it
    make_release.write_recomplauncher(out)


def check_bundle(out, work_dir):
    """Verify layout completeness (v3 & v2), absence of legacy components, command runner, and window selftest."""
    import make_release   # noqa: PLC0415
    make_release.check_no_legacy(out)
    env = clean_env(out / 'python')
    py = out / 'python' / 'python.exe'
    # 1. Verify installer.layout.release_layout missing() == [] for both v3 and v2
    r = subprocess.run([str(py), '-B', '-c',
                        'import sys; from pathlib import Path; import installer.layout as L; '
                        'lay = L.release_layout(Path(".")); '
                        'm3, m2 = lay.missing("v3"), lay.missing("v2"); '
                        'print("layout:", lay.release, "missing_v3:", m3, "missing_v2:", m2); '
                        'sys.exit(1 if (m3 or m2) else 0)'],
                       cwd=out, env=env, capture_output=True, text=True, timeout=60)
    if r.returncode:
        sys.exit(f'layout check failed:\n{r.stdout}\n{r.stderr}')
    print(r.stdout.strip())

    # 2. Run installer.core.command without game files (must exit 1 with a clear message)
    chk = work_dir / 'bundle'
    shutil.rmtree(chk, ignore_errors=True)
    r = subprocess.run([str(py), '-B', '-m', 'installer.core.command', '--lang', 'en-US',
                        '--dest', str(chk / 'install')],
                       cwd=out, env=env, capture_output=True, text=True, timeout=120)
    if r.returncode != 1 or not r.stdout.strip():
        sys.exit(f'bundle check failed: exit={r.returncode}\n{r.stdout[-2000:]}\n{r.stderr[-2000:]}')
    print('bundle check: installer.core.command ran cleanly and rejected missing inputs')

    # 3. Run window selftest across all languages over loopback
    r = subprocess.run([str(py), '-B', '-m', 'installer.gui', '--selftest'],
                       cwd=out, env=env, capture_output=True, text=True, timeout=120)
    if r.returncode:
        sys.exit(f'window selftest failed (exit={r.returncode}):\n{r.stdout[-2000:]}\n{r.stderr[-2000:]}')
    print('bundle check:', r.stdout.strip())


def prove(out, gen, exefs, romfs, work_dir, cpu='v3', version_tag='v121'):
    """Compile generated C and link totk.exe using ONLY <out>'s tools, then run all 4 runtime probes."""
    out = out.resolve()
    chk = (work_dir / f'prove-{cpu}').resolve()
    chk.mkdir(parents=True, exist_ok=True)
    env = clean_env(out / 'python', out / 'llvm' / 'bin', out / 'bin')
    pgo_file = out / 'data' / f'pgo-{version_tag}.profdata'
    rt_lib = out / 'runtime' / ('libtotkrt-v2.a' if cpu == 'v2' else 'libtotkrt.a')
    t0 = time.time()
    run([out / 'python' / 'python.exe', '-B', out / 'tools' / 'build_game.py',
         '--toolchain', out / 'llvm', '--cpu', cpu,
         '--deps', out / 'runtime' / 'deps', '--runtime', out / 'runtime',
         '--runtime-lib', rt_lib, '--ninja', out / 'bin' / 'totk_ninja.exe',
         '--version', version_tag, '--gen', gen, '--out', chk,
         '--exefs', exefs, '--romfs', romfs, '--profile', chk / 'profile',
         *(['--pgo', pgo_file] if pgo_file.is_file() else [])],
        env=env)
    print(f'prove ({cpu}): compile+link done in {time.time() - t0:.1f} s ({mib((chk / "totk.exe").stat().st_size)})')
    for f in ('SDL3.dll', 'libopus-0.dll', 'totk_xlate.exe', 'totk_xlate.id'):
        if (out / 'bin' / f).is_file():
            shutil.copy2(out / 'bin' / f, chk / f)
    failed = []
    for probe in PROBES:
        r = subprocess.run([str(chk / 'totk.exe'), probe], cwd=chk, env=clean_env(chk),
                           capture_output=True, text=True, timeout=600)
        tail = (r.stdout.strip().splitlines() or r.stderr.strip().splitlines() or [''])[-1]
        print(f'prove ({cpu}) {probe}: exit {r.returncode}: {tail}')
        if r.returncode:
            failed.append(probe)
    if failed:
        sys.exit(f'prove ({cpu}) failed probes: {failed}')


def sizes(out):
    rows = [(p.name, dir_size(p) if p.is_dir() else p.stat().st_size) for p in sorted(out.iterdir())]
    for name, n in rows:
        print(f'  {name:26} {mib(n):>12}')
    print(f'  {"total":26} {mib(sum(n for _, n in rows)):>12}')


def write_zip(out, path):
    path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for p in sorted(out.rglob('*')):
            if p.is_file():
                info = zipfile.ZipInfo((Path(out.name) / p.relative_to(out)).as_posix(), (1980, 1, 1, 0, 0, 0))
                info.compress_type = zipfile.ZIP_DEFLATED
                info.external_attr = 0o644 << 16
                z.writestr(info, p.read_bytes(), compresslevel=6)
    print(f'zip written: {path} ({mib(path.stat().st_size)})')


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--base', type=Path, help='read-only stock TotK-Setup-0.5.1 folder')
    ap.add_argument('--out', type=Path, required=True, help='output custom TotK-Setup folder')
    ap.add_argument('--gen', type=Path, required=True, help='generated C directory (read-only) for runtime-lib/prove')
    ap.add_argument('--work', type=Path, default=ROOT / 'build' / 'custom-setup-work',
                    help='temporary build/check directory (default: build/custom-setup-work)')
    ap.add_argument('--version-tag', default='v121', help='game version tag matching --gen (default: v121)')
    ap.add_argument('--zip', type=Path, help='optional output .zip archive path')
    ap.add_argument('--update-zip', type=Path,
                    help='optional small update download path (unpacked over an existing setup folder)')
    ap.add_argument('--online', action='store_true',
                    help='a setup for testing online co-op: its game can use online co-op (runtime/cfg.h RT_ONLINE), it shows the Online tab, makes the CoopPeer mod and has the server')
    ap.add_argument('--prove-only', action='store_true', help='skip assembly and run --prove on existing --out')
    ap.add_argument('--prove', choices=('none', 'v3', 'v2', 'both'), default='none',
                    help='run clean-env compile+link+4-probe verification for v3, v2, or both')
    ap.add_argument('--exefs', type=Path, help='ExeFS dir (required when --prove != none)')
    ap.add_argument('--romfs', type=Path, help='RomFS dir (required when --prove != none)')
    args = ap.parse_args()

    out = args.out.resolve()
    work = args.work.resolve()
    work.mkdir(parents=True, exist_ok=True)

    if not args.prove_only:
        if not args.base:
            sys.exit('--base is required unless --prove-only is passed')
        if out.exists():
            shutil.rmtree(out)
        out.mkdir(parents=True)
        clone_base(args.base, out)
        check_pgo_headers(out)
        sync_sources(out, args.online)
        add_skin_tools(out)
        build_launcher(out)
        write_recomplauncher(out)
        build_runtime(out, args.gen.resolve(), work, args.version_tag, args.online)
        if args.online:   # marks a Setup for testing online co-op
            (out / 'tools' / 'coop' / 'online').write_text('This setup is for testing online co-op.\n', encoding='utf-8')
        release_manifest.write_manifest(out, KIT_ITEMS, (out / 'VERSION').read_text(encoding='utf-8').strip())
        check_folder(out)
        check_bundle(out, work)
        sizes(out)
        if args.zip:
            write_zip(out, args.zip.resolve())
        if args.update_zip:
            import make_release   # noqa: PLC0415 - only this step needs it
            make_release.write_update_zip(out, args.update_zip.resolve())

    if args.prove != 'none':
        if not args.exefs or not args.romfs:
            sys.exit('--exefs and --romfs are required for --prove')
        cpus = ('v3', 'v2') if args.prove == 'both' else (args.prove,)
        for cpu in cpus:
            prove(out, args.gen.resolve(), args.exefs.resolve(), args.romfs.resolve(),
                  work, cpu=cpu, version_tag=args.version_tag)


if __name__ == '__main__':
    main()


