"""tools/worktree.py: whatever is done with its worktrees, the shared data of the main checkout stays whole.

    python tests/worktree_test.py [--steps N] [--seed S]

A scratch repository plays the main checkout. Its ignored folders and files hold data of which the test has a list. Then
come random steps: worktrees are made, worked in, committed, merged and taken away, by the tool with each of its options
and by hand in ways that walk over the links (`git worktree remove --force`, deleting the folder). A small model says
which steps the tool must refuse, which branches and worktrees there are, and what the shared data is after a worktree
wrote into it. After every step all of it is compared. Needs git; no game files.
"""
import argparse
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import worktree as tool  # noqa: E402

# What a worktree shares with the main checkout
DIRS = 'build', 'generated', 'refs', 'toolchain', '.venv', '.venv-py314', 'game', '.claude', 'notes'
FILES = 'config.local.toml', 'CLAUDE.local.md'

ENV = {**os.environ, 'GIT_CONFIG_GLOBAL': os.devnull, 'GIT_CONFIG_NOSYSTEM': '1', 'GIT_AUTHOR_NAME': 'x', 'GIT_AUTHOR_EMAIL': 'x@x',
       'GIT_COMMITTER_NAME': 'x', 'GIT_COMMITTER_EMAIL': 'x@x', 'PYTHONDONTWRITEBYTECODE': '1'}


class Wrong(Exception):
    pass


def need(ok, what):
    if not ok:
        raise Wrong(what)


def is_link(path):
    return os.path.islink(path) or os.path.isjunction(path)


def delete(folder):
    """The folder of a test, with git's files, which are read-only."""
    for path in folder.rglob('*'):
        if path.is_file() and not is_link(path):
            path.chmod(0o666)
    shutil.rmtree(folder, ignore_errors=True)


def unlink_all(tree):
    """Takes the links in a folder away, so that deleting it cannot walk into them."""
    for path in tree.glob('*') if tree.is_dir() else ():
        if os.path.isjunction(path):
            os.rmdir(path)
        elif os.path.islink(path):
            os.unlink(path)


class Repository:
    def __init__(self, folder, r):
        self.r, self.main, self.trees = r, folder / 'main checkout', {}      # tag -> what the model knows of it
        self.log = []
        (self.main / 'tools').mkdir(parents=True)
        shutil.copy(ROOT / 'tools/worktree.py', self.main / 'tools')
        # Two of the shared things are missing, as in most checkouts, and a folder the tool does not know is ignored too
        self.dirs = r.sample(DIRS, len(DIRS) - 2)
        self.files = r.sample(FILES, r.choice([1, 2]))
        ignored = [*(f'/{d}' for d in DIRS), *(f'/{f}' for f in FILES), '/.worktrees/']
        (self.main / '.gitignore').write_text('\n'.join(ignored) + '\n')
        self.git('init', '-q', '-b', tool.BASE_BRANCH)
        self.git('add', '.')
        self.git('commit', '-qm', 'start')
        self.first = self.git('rev-parse', 'HEAD')
        self.branches = {tool.BASE_BRANCH}
        self.data = {}
        for d in self.dirs:
            for name in 'top.bin', 'in/deep/er.bin':
                self.write(self.main / d / name, f'{d} {name}')
                self.data[f'{d}/{name}'] = f'{d} {name}'
        for f in self.files:
            self.write(self.main / f, f)
            self.data[f] = f

    @staticmethod
    def write(path, text):
        path.parent.mkdir(parents=True, exist_ok=True)
        with open(path, 'w') as f:             # into the file, so that its other names see it
            f.write(text)

    def git(self, *args, at=None):
        done = subprocess.run(['git', *args], cwd=at or self.main, env=ENV, capture_output=True, text=True)
        need(done.returncode == 0, f'git {args}: {done.stderr}')
        return done.stdout.strip()

    def tool(self, *args, fails=False, at=None):
        """Runs the tool, now and then the copy of it in another worktree."""
        done = subprocess.run([sys.executable, str((at or self.main) / 'tools/worktree.py'), *args], cwd=at or self.main, env=ENV,
                              capture_output=True, text=True)
        need((done.returncode != 0) == bool(fails), f'worktree.py {" ".join(args)}: exit {done.returncode}, should '
             + (f'refuse: {fails}' if fails else 'work') + f'\n{done.stdout}{done.stderr}')
        need('Traceback' not in done.stderr, done.stderr)
        return done.stdout

    def from_where(self):
        """The main checkout, or a worktree: the tool finds the main one by itself."""
        return self.r.choice([self.main, self.main, *(t['path'] for t in self.trees.values())])

    # ---- the steps

    def new(self):
        r = self.r
        tag = r.choice(['a', 'b-1', 'C.2_x', '7'])
        if r.random() < 0.15:
            bad = r.choice(['../out', 'a/b', '..', '.hidden', '-x', 'a b', 'a\\b', 'é', 'a\n'])
            self.tool('new', *(['--'] if bad[0] == '-' else []), bad, fails=f'{bad!r} is no tag')
            return
        path = self.main / '.worktrees' / tag
        if tag in self.trees or f'task/{tag}' in self.branches:
            self.tool('new', tag, fails='it is there already', at=self.from_where())
            return
        old = r.random() < 0.2
        said = self.tool('new', tag, *(['--base', self.first] if old else []), at=self.from_where())
        need(said.splitlines() == [str(path)] or Path(said.strip()).samefile(path), f'new prints {said!r}')
        self.branches.add(f'task/{tag}')
        self.trees[tag] = {'path': path, 'dirty': False, 'tip': self.first if old else self.git('rev-parse', tool.BASE_BRANCH)}
        for name in *DIRS, *FILES:
            need(os.path.lexists(path / name) == (name in self.dirs or name in self.files), f'{name} in a new worktree')

    def work(self, kind=None):
        if not self.trees:
            return self.new()
        tree, r = self.r.choice(list(self.trees.values())), self.r
        kind = kind or r.choice(['file', 'commit', 'commit', 'data', 'data', 'clean'])
        if kind == 'file':
            self.write(tree['path'] / f'note {r.random()}', 'x')
            tree['dirty'] = True
        elif kind == 'clean' and tree['dirty']:
            for note in tree['path'].glob('note *'):
                if not self.git('ls-files', note.name, at=tree['path']):
                    note.unlink()
            tree['dirty'] = False
        elif kind == 'commit':
            self.write(tree['path'] / f'work {r.random()}.txt', 'x')
            tree['dirty'] = False
            self.git('add', '.', at=tree['path'])
            self.git('commit', '-qm', 'work', at=tree['path'])
            tree['tip'] = self.git('rev-parse', 'HEAD', at=tree['path'])
        elif kind == 'data':                   # what a build in the worktree leaves in a shared folder
            name = f'{r.choice(self.dirs)}/built {r.randrange(5)}.bin' if r.random() < 0.7 else r.choice(self.files)
            self.write(tree['path'] / name, text := str(r.random()))
            self.data[name] = text

    def merge(self):
        if self.trees:
            tag = self.r.choice(list(self.trees))
            self.git('merge', '-q', '-m', 'merge', f'task/{tag}')

    def is_merged(self, tag):
        return subprocess.run(['git', 'merge-base', '--is-ancestor', self.trees[tag]['tip'], tool.BASE_BRANCH], cwd=self.main, env=ENV).returncode == 0

    def remove(self):
        r = self.r
        if not self.trees or r.random() < 0.1:
            self.tool('remove', 'never-was', fails='there is no such worktree')
            return
        tag = r.choice(list(self.trees))
        self.remove_this(tag, r.random() < 0.3, r.random() < 0.5)

    def remove_this(self, tag, force, branch):
        why = not force and ('it has changes' if self.trees[tag]['dirty'] else branch and not self.is_merged(tag) and 'its branch is not merged')
        self.tool('remove', tag, *(['--force'] if force else []), *(['--delete-branch'] if branch else []), fails=why, at=None)
        if not why:
            self.gone(tag, branch)

    def refused_then_forced(self, kind):
        """Work that only --force may throw away: a change ('file') or an unmerged branch ('commit')."""
        while not self.trees:
            self.new()
        while not any(tree['dirty'] if kind == 'file' else not tree['dirty'] and not self.is_merged(tag) for tag, tree in self.trees.items()):
            self.work(kind)
        tag = next(tag for tag, tree in self.trees.items() if (tree['dirty'] if kind == 'file' else not tree['dirty'] and not self.is_merged(tag)))
        self.remove_this(tag, False, kind == 'commit')
        self.check()
        self.remove_this(tag, True, kind == 'commit')

    def by_hand(self):
        if not self.trees:
            return
        tag = self.r.choice(list(self.trees))
        path = self.trees[tag]['path']
        if self.r.random() < 0.5:
            self.git('worktree', 'remove', '--force', str(path))
            unlink_all(path)                   # git may leave the folder with links in it
            shutil.rmtree(path, ignore_errors=True)
        else:
            shutil.rmtree(path)
            self.git('worktree', 'prune')
        self.gone(tag, False)

    def gone(self, tag, branch):
        path = self.trees.pop(tag)['path']
        need(not os.path.lexists(path), f'{path} is still there')
        if branch:
            self.branches.discard(f'task/{tag}')

    # ---- what has to be true after each

    def check(self):
        there = {}
        for name in [*self.dirs, *self.files]:
            path = self.main / name
            need(path.exists() and not is_link(path), f'{name} of the main checkout is gone')
            for file in [path] if path.is_file() else (p for p in path.rglob('*') if p.is_file()):
                there[file.relative_to(self.main).as_posix()] = file.read_text()
        need(there == self.data, f'shared data: {({k: there.get(k) for k in {*there, *self.data} if there.get(k) != self.data.get(k)})}')
        need(set(self.git('branch', '--format=%(refname:short)').split()) == self.branches, f'the branches are not {self.branches}')
        need(self.git('status', '--porcelain') == '', 'the main checkout is not clean')
        rows = self.tool('list', at=self.from_where()).splitlines() if self.r.random() < 0.4 else None
        need(rows is None or len(rows) == 1 + len(self.trees), f'{len(self.trees)} worktrees and the main one, and the list says {rows}')
        for tag, tree in self.trees.items():
            for name in *self.dirs, *self.files:
                need(os.path.lexists(tree['path'] / name) and (tree['path'] / name).samefile(self.main / name), f'{tag} does not share {name} any more')
            need((self.git('status', '--porcelain', at=tree['path']) != '') == tree['dirty'], f'{tag}: git status shows the links, or no change')
            if rows is None:
                continue
            behind, ahead = self.git('rev-list', '--left-right', '--count', f'{tool.BASE_BRANCH}...{tree["tip"]}').split()
            row = [m for row in rows if (m := re.fullmatch(rf'(.+)  task/{re.escape(tag)}  ahead (\d+) behind (\d+)  (\w+)', row))]
            need(len(row) == 1 and Path(row[0][1]).samefile(tree['path'])
                 and row[0].groups()[1:] == (ahead, behind, 'dirty' if tree['dirty'] else 'clean'), f'{tag}, ahead {ahead} behind {behind}: {rows}')


def life(seed, steps):
    r = random.Random(seed)
    folder = Path(tempfile.mkdtemp(prefix='worktree-test-')).resolve()
    done = []
    try:
        repository = Repository(folder, r)
        for _ in range(steps):
            step = r.choice(['new', 'new', 'work', 'work', 'work', 'merge', 'remove', 'remove', 'by_hand'])
            done.append(step)
            getattr(repository, step)()
            repository.check()
        kind = ('file', 'commit')[seed % 2]
        done.append(f'refused, then forced ({kind})')
        repository.refused_then_forced(kind)
        repository.check()
        return None
    except Wrong as e:
        return f'seed {seed}, after {", ".join(done)}: {e}'
    finally:
        for tree in (folder / 'main checkout/.worktrees').glob('*'):
            unlink_all(tree)
        delete(folder)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--steps', type=int, default=10, help='per repository, of which there are eight')
    ap.add_argument('--seed', type=int, default=1)
    a = ap.parse_args()
    with ThreadPoolExecutor(8) as pool:
        wrong = [w for w in pool.map(lambda i: life(100 * a.seed + i, a.steps), range(8)) if w]
    for text in wrong[:3]:
        print(text[:1500])
    print(f'worktree_test: {8 - len(wrong)} of 8 repositories right after {a.steps} steps each')
    return 1 if wrong else 0


if __name__ == '__main__':
    sys.exit(main())
