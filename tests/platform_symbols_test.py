"""Every function platform.h declares is defined for Windows and for Linux.

A function only win32.c had made the Setup of 1.9.0 stop on every Linux PC: the game is linked on the player's machine,
so nothing before that showed the gap. Reads the sources only; needs no compiler.
"""
import re
import sys
from pathlib import Path

PLATFORM = Path(__file__).resolve().parent.parent / 'runtime' / 'platform'
# a declaration or definition starts its line with the return type (after an attribute); indented lines are calls
FUNCTION = re.compile(r'^(?!static\b|#|/)(?:__attribute__\(\(\w+\)\) )?[A-Za-z_][\w \t*]*?\b(plat_\w+)\((?:[^;{}]|\n)*?\)\s*(;|\{)', re.M)


def functions(name, end):
    text = re.sub(r'//[^\n]*', '', (PLATFORM / name).read_text(encoding='utf-8'))
    return {m[1] for m in FUNCTION.finditer(text) if m[2] == end}


# plat_jmp_*: assembly in win32.c, macros over setjmp in platform.h for Linux
declared = functions('platform.h', ';') - {'plat_jmp_save', 'plat_jmp_go'}
common = functions('common.c', '{')
if len(declared) < 40:
    sys.exit(f'platform.h: only {len(declared)} declarations found; the pattern no longer fits the file')
failed = False
for name in ('win32.c', 'linux.c'):
    missing = sorted(declared - common - functions(name, '{'))
    if missing:
        failed = True
        print(f'{name}: not defined: {", ".join(missing)}')
if failed:
    sys.exit(1)
print(f'{len(declared)} platform functions, all defined for Windows and Linux')
