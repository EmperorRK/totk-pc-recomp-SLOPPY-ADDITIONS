"""A second checkout per task: .worktrees/<tag> on branch task/<tag>, sharing the main checkout's ignored data.

    python tools/worktree.py new <tag> [--base REF]                    make it (from main) and print its path
    python tools/worktree.py list                                      every worktree, its branch and its state
    python tools/worktree.py remove <tag> [--delete-branch] [--force]

Git puts only tracked files into a worktree. The builds, the toolchain, the Python environments and the local settings
of the main checkout appear in it as links (LINK_DIRS as junctions, LINK_FILES as hard links), so nothing is copied.

That makes deleting dangerous: whatever walks into a junction deletes the shared data. `remove` therefore takes every
link away by itself first, looks again, and leaves the rest to git only when none is left.
"""
import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

LINK_DIRS = ['build', 'generated', 'refs', 'toolchain', '.venv', '.venv-py314', 'game', '.claude', 'notes']
LINK_FILES = ['config.local.toml', 'CLAUDE.local.md']
BASE_BRANCH = 'main'
TAG = re.compile(r'[A-Za-z0-9][\w.-]*', re.ASCII)


def run_git(where, *args):
    return subprocess.run(['git', '-C', str(where), *args], capture_output=True, text=True)


def git(where, *args):
    """Output of a git command that has to work."""
    done = run_git(where, *args)
    if done.returncode:
        sys.exit(f'git {" ".join(args)}: {(done.stderr or done.stdout).strip()}')
    return done.stdout.strip()


def main_checkout():
    """The checkout that owns .git, also when this script runs from one of its worktrees."""
    here = Path(__file__).resolve().parent
    return Path(git(here, 'rev-parse', '--path-format=absolute', '--git-common-dir')).resolve().parent


def is_dir_link(path):
    return os.path.isjunction(path) or os.path.islink(path)


def link_dir(target, link):
    if os.name == 'nt':
        from _winapi import CreateJunction   # needs no administrator rights, a symlink does
        CreateJunction(str(target), str(link))
    else:
        link.symlink_to(target, target_is_directory=True)


def drop_link(path):
    """Removes a junction or symlink, never what it leads to. Anything else stays; returns whether it was a link."""
    if os.path.isjunction(path):
        os.rmdir(path)
    elif os.path.islink(path):
        os.unlink(path)
    else:
        return False
    return True


def share_data(main, tree):
    shared = []
    for name in LINK_DIRS:
        if (main / name).is_dir() and not os.path.lexists(tree / name):
            link_dir(main / name, tree / name)
            shared.append(name)
    for name in LINK_FILES:
        if (main / name).is_file() and not os.path.lexists(tree / name):
            os.link(main / name, tree / name)
            shared.append(name)
    return shared


def unshare_data(tree):
    for name in LINK_DIRS:
        drop_link(tree / name)
    for name in LINK_FILES:
        # A hard link is one of two names of the file: this takes the name in the worktree only.
        (tree / name).unlink(missing_ok=True)
    left = [name for name in LINK_DIRS if is_dir_link(tree / name)]
    if left:
        sys.exit(f'{tree} still has links to shared data ({", ".join(left)}); the worktree stays')


def new(main, a):
    if not TAG.fullmatch(a.tag):
        sys.exit(f'{a.tag!r} is no tag: letters, digits, dot, dash and underscore')
    tree = main / '.worktrees' / a.tag
    if tree.exists():
        sys.exit(f'{tree} exists')
    git(main, 'worktree', 'add', str(tree), '-b', f'task/{a.tag}', a.base)
    shared = share_data(main, tree)
    print(tree)   # alone on standard output, for scripts
    print(f'shared: {", ".join(shared) or "nothing"}', file=sys.stderr)


def show(main, a):
    for block in git(main, 'worktree', 'list', '--porcelain').split('\n\n'):
        fields = dict(line.partition(' ')[::2] for line in block.splitlines())
        tree = fields['worktree']
        branch = fields.get('branch', '(detached)').removeprefix('refs/heads/')
        counts = run_git(tree, 'rev-list', '--left-right', '--count', f'{BASE_BRANCH}...HEAD')
        behind, ahead = counts.stdout.split() if counts.returncode == 0 else '??'
        state = 'dirty' if run_git(tree, 'status', '--porcelain').stdout.strip() else 'clean'
        print(f'{Path(tree)}  {branch}  ahead {ahead} behind {behind}  {state}')


def remove(main, a):
    tree, branch = main / '.worktrees' / a.tag, f'task/{a.tag}'
    if not tree.is_dir():
        sys.exit(f'{tree} not found')
    if not a.force:
        if git(tree, 'status', '--porcelain'):
            sys.exit(f'{tree} has uncommitted changes; commit them or pass --force')
        if a.delete_branch and run_git(main, 'merge-base', '--is-ancestor', branch, BASE_BRANCH).returncode:
            sys.exit(f'{branch} is not merged into {BASE_BRANCH}; --force deletes it anyway')
    unshare_data(tree)
    git(main, 'worktree', 'remove', *(['--force'] if a.force else []), str(tree))
    print(f'removed {tree}')
    if a.delete_branch:
        git(main, 'branch', '-D', branch)
        print(f'deleted branch {branch}')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = ap.add_subparsers(dest='command', required=True)
    p = commands.add_parser('new', help='make a worktree')
    p.add_argument('tag')
    p.add_argument('--base', default=BASE_BRANCH, help=f'what the branch starts from (default {BASE_BRANCH})')
    p.set_defaults(run=new)
    p = commands.add_parser('list', help='show all worktrees')
    p.set_defaults(run=show)
    p = commands.add_parser('remove', help='take a worktree away, shared data stays')
    p.add_argument('tag')
    p.add_argument('--delete-branch', action='store_true', help='the branch too, when it is merged')
    p.add_argument('--force', action='store_true', help='also with uncommitted or unmerged work')
    p.set_defaults(run=remove)
    a = ap.parse_args()
    a.run(main_checkout(), a)


if __name__ == '__main__':
    main()
