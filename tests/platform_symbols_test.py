"""Every function the platform layer's headers (api_*.h) declare is defined for Windows and for Linux.

A function only the Windows side had made the Setup of 1.9.0 stop on every Linux PC: the game is linked on the
player's machine, so nothing before that showed the gap. Reads the sources only; needs no compiler.
"""
import re
import sys
from pathlib import Path

PLATFORM = Path(__file__).resolve().parent.parent / 'runtime' / 'platform'
# a declaration or definition starts its line with the return type (after an attribute); indented lines are calls
FUNCTION = re.compile(r'^(?!static\b|#|/)(?:__attribute__\(\(\w+\)\) )?[A-Za-z_][\w \t*]*?\b(plat_\w+)\((?:[^;{}]|\n)*?\)\s*(;|\{)', re.M)
LABEL = re.compile(r'^\s*"(plat_\w+):', re.M)   # a function written in assembly


def functions(files, end):
    text = '\n'.join(re.sub(r'//[^\n]*', '', p.read_text(encoding='utf-8')) for p in files)
    return {m[1] for m in FUNCTION.finditer(text) if m[2] == end} | (set(LABEL.findall(text)) if end == '{' else set())


sources = sorted(PLATFORM.glob('plat_*.c'))
declared = functions(sorted(PLATFORM.glob('api_*.h')), ';')
common = functions([p for p in sources if not p.stem.endswith(('_win', '_linux'))], '{')
if len(declared) < 40:
    sys.exit(f'api_*.h: only {len(declared)} declarations found; the pattern no longer fits the files')
failed = False
for system in ('win', 'linux'):
    missing = sorted(declared - common - functions([p for p in sources if p.stem.endswith('_' + system)], '{'))
    if missing:
        failed = True
        print(f'{system}: not defined: {", ".join(missing)}')
if failed:
    sys.exit(1)
print(f'{len(declared)} platform functions, all defined for Windows and Linux')
