"""The Discord status (runtime/discord_rpc.c, discord_wire.c) against a pretended client in memory. No real Discord
client is contacted.

    python tests/discord_check.py --cc clang [--old FOLDER] [--mutants]

--old FOLDER: an older runtime/ whose discord_rpc.c is one file; what both send to the client is compared.
--mutants: plants faults in the source and expects the cases to notice each one.
"""
import argparse
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CASES = 'usual ping unrelated app off bye alone mute cut nonsense bad'.split()
MUTANTS = [
    ('discord_wire.c', 'v = v << 8 | p[i]', 'v = v << 8 | p[3 - i]'),
    ('discord_wire.c', 'd->length > DISCORD_FRAME_MAX', '0'),
    ('discord_wire.c', "c == '\"' || c == '\\\\' ?", '0 ?'),
    ('discord_rpc.c', 'say(c, DISCORD_PONG, c->in.text)', '(void)0'),
    ('discord_rpc.c', 'if (strcmp(want.app, told.app))', 'if (1)'),
    ('discord_rpc.c', 'else if (c->in.op == DISCORD_BYE) hang_up(c);', ''),
    ('discord_rpc.c', 'zgw != told_zgw || ', ''),
    ('discord_rpc.c', 'said_alone = 1;', ''),
    ('discord_rpc.c', 'if (!good(v))', 'if (good == NULL)'),
    ('discord_rpc.c', 'show_at = plat_now_ms() + REPEAT_MS', 'show_at = UINT64_MAX'),
]


def build(cc, folder, name, sources, label='1.5.0'):
    exe = folder / (name + ('.exe' if os.name == 'nt' else ''))
    text = label.replace('\\', '\\\\').replace('"', '\\"')
    run = subprocess.run([cc, '-O1', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT / 'runtime'), '-DLABEL="' + text + '"',
                          str(ROOT / 'tests/discord_check.c'), *map(str, sources), '-o', str(exe)],
                         capture_output=True, text=True, timeout=120)
    if run.returncode:
        sys.exit(run.stderr)
    return exe


def run_case(exe, case):
    try:
        return subprocess.run([str(exe), case], capture_output=True, text=True, encoding='utf-8', timeout=20)
    except subprocess.TimeoutExpired:
        return subprocess.CompletedProcess([], 99, 'FAIL discord: the case did not end\n', '')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', required=True)
    parser.add_argument('--old', type=Path)
    parser.add_argument('--mutants', action='store_true')
    args = parser.parse_args()
    ours = [ROOT / 'runtime/discord_rpc.c', ROOT / 'runtime/discord_wire.c']
    bad = 0
    with tempfile.TemporaryDirectory(prefix='totk-discord-') as temp, ThreadPoolExecutor(6) as pool:
        folder = Path(temp)
        exe = pool.submit(build, args.cc, folder, 'check', ours)
        quoted = pool.submit(build, args.cc, folder, 'label', ours, 'a"b\\c')
        exe, quoted = exe.result(), quoted.result()
        for r in pool.map(lambda c: run_case(*c), [(exe, c) for c in CASES] + [(quoted, 'label')]):
            print(r.stdout, end='')
            bad += r.returncode != 0
        if args.old:
            old = build(args.cc, folder, 'old', [args.old / 'discord_rpc.c'])
            a, b = run_case(old, 'print').stdout, run_case(exe, 'print').stdout
            # The one difference wanted: the old code connected again after any setting, here the picture's at 20 s
            before = [x for x in a.replace('\\u00b7', '\u00b7').splitlines() if not x.startswith('20000 0 ')]
            same = bool(before) and before == b.splitlines()
            print('old and new send the same:', same)
            bad += not same
            if not same:
                print('--- old\n' + a + '--- new\n' + b)
        if args.mutants:
            def mutant(i):
                name, good, fault = MUTANTS[i]
                sub = folder / f'm{i}'
                sub.mkdir()
                for p in ours:
                    text = p.read_text(encoding='utf-8')
                    if p.name == name:
                        assert text.count(good) == 1, good
                        text = text.replace(good, fault)
                    (sub / p.name).write_text('#pragma clang diagnostic ignored "-Wunused"\n' + text, encoding='utf-8')
                files = [sub / p.name for p in ours]
                label = 'a"b\\c' if "c == '" in good else '1.5.0'
                exe = build(args.cc, sub, 'm', files, label)
                cases = ['label'] if label != '1.5.0' else CASES
                return any(run_case(exe, c).returncode for c in cases)
            for i, found in enumerate(pool.map(mutant, range(len(MUTANTS)))):
                bad += not found
                print(f'planted fault {i + 1}:', 'found' if found else 'NOT FOUND: ' + MUTANTS[i][1])
    print('FAILED' if bad else 'all passed')
    return bad != 0


if __name__ == '__main__':
    sys.exit(main())
