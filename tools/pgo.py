"""Turns the counts of an instrumented build into the profile that build_game.py --pgo FILE compiles with.

    python tools/pgo.py merge build/v143-pgogen --version v143 [--out build/pgo/pgo-v143.profdata]

A build made with `build_game.py --pgo gen` writes <build>/pgo/*.profraw while the game runs, every minute and at the
end, and adds to them run after run. merge joins them with llvm-profdata, which has to come from the compiler that made
the build: the raw format changes between versions.

A profile fits only the code it was counted in, and nothing complains when it does not: a function that has changed
just loses its counts. <out>.json next to the profile therefore records what that code was made from, the recomp/
folder as git knows it and the runtime/ headers whose inline functions end up inside every lifted function.
tools/make_release.py compares both and warns. So merge right after the training runs, in the checkout and at the
commit the build was made from.
"""
import argparse
import datetime
import hashlib
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_game  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
EXE = '.exe' if os.name == 'nt' else ''
DEFAULT_DIR = ROOT / 'build' / 'pgo'   # where tools/make_release.py looks for pgo-<version>.profdata


def llvm_profdata(toolchain):
    """The program: of the named toolchain, else the newest one under toolchain/, else the one on PATH."""
    name = f'llvm-profdata{EXE}'
    if toolchain:
        tool = toolchain / 'bin' / name
    else:
        ours = sorted((ROOT / 'toolchain').glob(f'llvm-mingw-*/llvm-mingw-*/bin/{name}'))
        tool = ours[-1] if ours else Path(shutil.which(name) or name)
    if not tool.is_file():
        sys.exit(f'{tool} not found: pass --toolchain')
    return tool


def output(command, **options):
    done = subprocess.run([str(part) for part in command], capture_output=True, text=True, **options)
    if done.returncode:
        sys.exit(f'{Path(command[0]).name} failed: {(done.stdout + done.stderr).strip()[-2000:]}')
    return done.stdout


def generator_tree():
    """Git's id of the recomp/ folder. Exits when it holds changes no id stands for."""
    if output(['git', '-C', ROOT, 'status', '--porcelain', '--', 'recomp']).strip():
        sys.exit('recomp/ has uncommitted changes: the record could not name the generator the profile fits')
    return output(['git', '-C', ROOT, 'rev-parse', 'HEAD:recomp']).strip()


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()[:16]


def included_headers(deps, runtime):
    """The runtime/ headers in what `ninja -t deps` prints, for the objects of generated code only."""
    headers, generated = set(), False
    for line in deps.splitlines():
        if line and not line[0].isspace():   # `<object>: #deps 12, ...`, its files indented below
            target = line.split(': #deps')[0].replace('\\', '/')
            generated = '/obj/' in target and '/obj/runtime/' not in target
        elif generated and line.strip():
            path = (ROOT / line.strip()).resolve()
            if path.is_relative_to(runtime):
                headers.add(path)
    return headers


def gen_headers(build):
    """{path below runtime/: digest} of the headers the generated code of this build includes."""
    env = dict(os.environ, PATH=f'{build_game.UCRT}{os.pathsep}{os.environ.get("PATH", "")}')
    deps = output([build_game.NINJA, '-f', build / 'build.ninja', '-t', 'deps'], cwd=ROOT, env=env)
    runtime = (ROOT / 'runtime').resolve()
    headers = included_headers(deps, runtime)
    if not headers:
        sys.exit(f'{build} names no header of this runtime/: was it built from this checkout?')
    return {path.relative_to(runtime).as_posix(): digest(path) for path in sorted(headers)}


def stale_headers(record, root):
    """The recorded headers that root/runtime no longer has as they were. None for a record without a header list."""
    if 'gen_headers' not in record:
        return None
    runtime = root / 'runtime'
    return [name for name, was in record['gen_headers'].items()
            if not (runtime / name).is_file() or digest(runtime / name) != was]


def merge(build, out, version, toolchain):
    counts = sorted((build / 'pgo').glob('*.profraw'))
    if not counts:
        sys.exit(f'no .profraw in {build / "pgo"}: run the instrumented game first')
    record = {'version': version, 'recomp_tree': generator_tree(), 'merged': datetime.date.today().isoformat(),
              'raw_files': len(counts), 'gen_headers': gen_headers(build)}
    out.parent.mkdir(parents=True, exist_ok=True)
    unfinished = out.with_suffix('.profdata.tmp')
    try:
        # One unreadable file does not spoil the rest: fail only when all are.
        output([llvm_profdata(toolchain), 'merge', '--failure-mode=all', '-o', unfinished, *counts])
        unfinished.replace(out)
    finally:
        unfinished.unlink(missing_ok=True)
    out.with_suffix('.json').write_text(json.dumps(record, indent=1) + '\n', encoding='utf-8')
    mib = 1 << 20
    print(f'{out}: {len(counts)} raw files ({sum(f.stat().st_size for f in counts) / mib:.1f} MiB) -> '
          f'{out.stat().st_size / mib:.1f} MiB; recomp tree {record["recomp_tree"][:12]}, '
          f'{len(record["gen_headers"])} runtime headers')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = ap.add_subparsers(dest='command', required=True)
    p = commands.add_parser('merge', help='make a profile and its record from <build>/pgo/*.profraw')
    p.add_argument('build', type=Path, help='folder of the instrumented build')
    p.add_argument('--version', required=True, help='the game version it plays: v121, v143')
    p.add_argument('--out', type=Path, help='default: build/pgo/pgo-<version>.profdata')
    p.add_argument('--toolchain', type=Path, help='folder of the llvm-mingw the build was made with')
    a = ap.parse_args()
    out = a.out or DEFAULT_DIR / f'pgo-{a.version}.profdata'
    merge(a.build.resolve(), out.resolve(), a.version, a.toolchain)


if __name__ == '__main__':
    main()
