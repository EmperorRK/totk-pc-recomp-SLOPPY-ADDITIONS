"""The shader variants players of MacNativeGames have met, from its shared list in refs/ (MIT,
games/totk/assets/shader_list.tsv; its docs/shader-list.md describes the rows).

MacNativeGames drops V rows its own renderer can do without: default variants, and variants that differ only in the
types of vertex inputs or color outputs. Our shader answers (runtime/gfx_program.h) still tell those apart, so such a
row names a variant our game asks for: the current list alone would miss most of them, and each one missed is a stutter
in play. A row nobody asks for costs one translation. So history() also returns every V row that was ever dropped. The
list itself never goes into this repository.
"""
import subprocess
import sys

PATH = 'games/totk/assets/shader_list.tsv'


def git(repo, *args):
    return subprocess.run(['git', '-C', str(repo), *args], check=True, capture_output=True, encoding='utf-8').stdout


def history(repo, rev='origin/HEAD'):
    """The list at rev, then every other V row a commit before it ever added, latest first."""
    if git(repo, 'rev-parse', '--is-shallow-repository').strip() == 'true':
        # It would work, with most variants missing and only stutter to show for it.
        sys.exit(f'{repo} is a shallow clone without the shader list\'s history; run tools/fetch_refs.sh')
    rows = dict.fromkeys(git(repo, 'show', f'{rev}:{PATH}').splitlines())
    changes = git(repo, 'log', '-p', '-U0', '--no-renames', '--format=', rev, '--', PATH)
    rows.update(dict.fromkeys(line[1:] for line in changes.splitlines() if line.startswith('+V\t')))
    return '\n'.join(rows) + '\n'
