"""The rules of recomp/jumptables.py on small functions written for them, also those that no table of the game needs.

Each entry of CASES is a function in ARM64 assembly with a `br` at @br, and the places it can go to by the meaning of the
code: a list of labels, or None where the code proves nothing and the resolver must say so. The tables have entries behind
their end that lead to @wrong, so a bound that is off by one shows. tests/jumptables_check.py is the same question for the
game's own tables.

No game files. Usage: jumptables_rules_test.py [name of a case]...      (needs a clang with the AArch64 target, and lld)
"""
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / folder) for folder in ('recomp', 'tests', 'tests/diff')]
import jumptables  # noqa: E402
from common import compiler, compiler_env, scratch  # noqa: E402
from made_nso import Made  # noqa: E402
from module import Module  # noqa: E402

BASE = 0x7100000000
DATA = 0x3000          # where the writable segment has to come out

# The usual end: the table's byte times 4 from @a0 on, with the index in w8.
JUMP = 'adr x9, @table; ldrb w10, [x9, w8, uxtw]; adr x11, @a0; add x11, x11, w10, uxtb #2; @br: br x11;'
# Blocks that keep everything, more than a path reaches back: only facts about the whole function get over them.
FAR = ' '.join(f'tbz w7, #{n}, @out;' for n in range(6))
CHECK = 'cmp w8, #2; b.hi @out;'
THREE = '@a0 @a1 @a2'


def bound(compare, *leave):
    """The two forms of a check: leave when it fails, and go on over a jump when it holds."""
    away, stay = leave
    return f'{compare}; b.{away} @out; {JUMP}', f'{compare}; b.{stay} @in; b @out; @in: {JUMP}'


CASES = {
    # ---- checks
    'below': (bound('cmp w8, #3', 'hs', 'lo')[0], THREE),
    'below, branch taken': (bound('cmp w8, #3', 'hs', 'lo')[1], THREE),
    'up to': (bound('cmp w8, #2', 'hi', 'ls')[0], THREE),
    'up to, branch taken': (bound('cmp w8, #2', 'hi', 'ls')[1], THREE),
    'number on the left, above': ('mov w9, #3; ' + bound('cmp w9, w8', 'ls', 'hi')[0], THREE),
    'number on the left, from': ('mov w9, #2; ' + bound('cmp w9, w8', 'lo', 'hs')[1], THREE),
    'equal': (bound('cmp w8, #1', 'ne', 'eq')[0], '@a1'),
    'zero': (f'cbnz w8, @out; {JUMP}', '@a0'),
    'signed check bounds nothing below': (f'cmp w8, #2; b.gt @out; {JUMP}', None),
    'no check': (JUMP, None),
    'check of another register': (f'cmp w7, #2; b.hi @out; {JUMP}', None),
    'check of the lower half, index is all of it': (CHECK + JUMP.replace('w8, uxtw', 'x8'), None),
    # ---- conditions beside the check
    'one value goes elsewhere': (f'{CHECK} cmp w8, #1; b.eq @out; {JUMP}', '@a0 @a2'),
    'zero goes elsewhere': (f'{CHECK} cbz w8, @out; {JUMP}', '@a1 @a2'),
    'zero goes elsewhere, branch taken': (f'{CHECK} cbnz w8, @in; b @out; @in: {JUMP}', '@a1 @a2'),
    # w8 is written first: the resolver does not relate a bit of the whole x8 to a check of its lower half, and then keeps
    # more targets than needed
    'odd goes elsewhere': (f'mov w8, w0; {CHECK} tbnz w8, #0, @out; {JUMP}', '@a0 @a2'),
    'even goes elsewhere': (f'mov w8, w0; {CHECK} tbz w8, #0, @out; {JUMP}', '@a1'),
    'a bit test of something else': (f'{CHECK} tbz w7, #0, @out; {JUMP}', THREE),
    # ---- ccmp: the check may not have happened
    'ccmp leaves without the check': (f'cmp w7, #0; ccmp w8, #2, #2, eq; b.hi @out; {JUMP}', THREE),
    'ccmp stays without the check': (f'cmp w7, #0; ccmp w8, #2, #0, eq; b.hi @out; {JUMP}', None),
    'ccmn is no check': (f'cmp w7, #0; ccmn w8, #2, #2, eq; b.hi @out; {JUMP}', None),
    # ---- bounds from the way the index is made
    'mask': (f'and w8, w0, #1; {JUMP}', '@a0 @a1'),
    'bits of a value': (f'ubfx w8, w0, #5, #1; {JUMP}', '@a0 @a1'),
    'select': (f'mov w1, #2; cmp w0, #7; csel w8, w1, wzr, eq; {JUMP}', '@a0 @a2'),
    # ---- several ways
    'two ways with their own checks': (f'tbz w7, #0, @other; cmp w8, #0; b.ne @out; b @both; @other: cmp w8, #2; b.ne @out;'
                                       f'@both: {JUMP}', '@a0 @a2'),
    'a way without a check': (f'tbz w7, #0, @both; {CHECK} @both: {JUMP}', None),
    'two constants from far away': (f'cbz w7, @other; mov w8, #0; b @both; @other: mov w8, #2; @both: {FAR} {JUMP}', '@a0 @a2'),
    'a constant and anything': (f'cbz w7, @both; mov w8, #0; @both: {FAR} {JUMP}', None),
    'entered behind the check by other code': (f'{CHECK} @in: {JUMP}', None, 'b @in'),
    'called by other code': (f'{CHECK} {JUMP}', THREE, 'bl @entry; ret'),
    # ---- values that stay and values that do not
    'a copy made far away': (f'ldr w8, [x1]; mov w12, w8; {FAR} cmp w12, #2; b.hi @out; {JUMP}', THREE),
    'upper half cleared on both ways': (f'cbz w7, @other; ldr w8, [x1]; b @both; @other: ldr w8, [x2]; @both: {FAR} {CHECK}'
                                        + JUMP.replace('w8, uxtw', 'x8'), THREE),
    'upper half cleared on one way': (f'cbz w7, @other; ldr w8, [x1]; b @both; @other: ldr x8, [x2]; @both: {FAR} {CHECK}'
                                      + JUMP.replace('w8, uxtw', 'x8'), None),
    'the copy is older': (f'ldr w8, [x1]; @again: mov w12, w8; ldr w8, [x1, #4]; {FAR} cbz w6, @again; cmp w12, #2; b.hi @out;'
                          f'{JUMP}', None),
    'the index is written again': (f'{CHECK} ldr w8, [x1]; {JUMP}', None),
    'a call loses the index': (f'{CHECK} bl @out; {JUMP}', None),
    'a call loses the index, far away': (f'ldr w8, [x1]; mov w12, w8; bl @out; {FAR} cmp w12, #2; b.hi @out; {JUMP}', None),
    'a call keeps x19 to x28': (f'cmp w19, #2; b.hi @out; bl @out; mov w8, w19; {JUMP}', THREE),
    'spilled index': (f'{CHECK} str w8, [sp, #8]; str w7, [sp, #12]; ldr w8, [sp, #8]; {JUMP}', THREE),
    'spilled index overwritten': (f'{CHECK} str w8, [sp, #8]; strb w7, [sp, #9]; ldr w8, [sp, #8]; {JUMP}', None),
    # ---- tables
    'signed bytes': (f'{CHECK} adr x9, @back; ldrsb x10, [x9, w8, uxtw]; adr x11, @a2; add x11, x11, x10, lsl #2; @br: br x11;', THREE),
    'bytes extended later': (f'{CHECK} adr x9, @back; ldrb w10, [x9, w8, uxtw]; adr x11, @a2; add x11, x11, w10, sxtb #2; @br: br x11;', THREE),
    'bytes extended and moved': (f'{CHECK} adr x9, @back; ldrb w10, [x9, w8, uxtw]; sbfiz x10, x10, #2, #8; adr x11, @a2;'
                                 'add x11, x11, x10; @br: br x11;', THREE),
    'words from the table on': (f'{CHECK} adr x9, @far; ldrsw x10, [x9, w8, uxtw #2]; add x9, x9, x10; @br: br x9;', THREE),
    'writable table': (f'{CHECK} {JUMP}'.replace('@table', 'DATA'), None),
    'a target outside the function': (f'cmp w8, #1; b.hi @out; {JUMP}'.replace('@table', '@leaves'), '@a0 @beyond'),
    # ---- what is a computed br at all
    'pointer loaded as a whole': ('ldr x9, [x0]; @br: br x9;', 'not computed'),
    'argument': ('@br: br x1;', 'not computed'),
    'sum of arguments': ('add x9, x0, x1; @br: br x9;', 'not computed'),
    'loaded and moved': ('ldr x9, [x0]; add x9, x9, x1; @br: br x9;', None),
    'fixed address': ('adr x9, @a1; @br: br x9;', '@a1'),
}

# The places to go to, and behind the function its tables. {i} is the number of the case.
REST = '''
@a0: ret; @a1: ret; @a2: ret; @wrong: ret; @out: ret
@end:
@beyond: ret
@table: .byte 0, 1, 2, 3, 3, 3, 3, 3
@back: .byte -2, -1, 0, 1, 1, 1, 1, 1
@leaves: .byte 0, 5, 3, 3, 3, 3, 3, 3
@far: .word @a0 - @far, @a1 - @far, @a2 - @far, @wrong - @far, @wrong - @far
'''


def assembled(folder):
    """(.text of all cases, [(entry, end, br, [target])])"""
    source, index = ['.globl _start', '_start: b first', '.word 0', 'first: ret'], []
    for i, (code, expected, *around) in enumerate(CASES.values()):
        targets = expected.split() if expected and expected != 'not computed' else []
        text = f'.p2align 2\n@entry: {code}{REST}' + ''.join(f'\n.p2align 2\n{a}' for a in around)
        source.append(text.replace('@', f'case{i}_'))
        places = [f'case{i}_{name.lstrip("@")}' for name in ('entry', 'end', 'br', *targets)]
        index.append(f'.word {len(places)}, ' + ', '.join(f'{name} - _start' for name in places))
    source += ['.p2align 2', 'index:', *index, '.word 0', '.word index - _start']
    asm, out = folder / 'cases.s', folder / 'cases.bin'
    asm.write_text('\n'.join(source).replace(';', '\n') + '\n', encoding='utf-8')
    made = subprocess.run([compiler(), '--target=aarch64-none-elf', '-nostdlib', '-fuse-ld=lld', f'-Wl,--image-base=0,-Ttext=0,--defsym=DATA={DATA},--oformat=binary',
                           str(asm), '-o', str(out)], capture_output=True, text=True, env=compiler_env())
    if made.returncode:
        raise SystemExit(made.stdout + made.stderr)
    text = out.read_bytes()
    numbers = struct.unpack(f'<{len(text) // 4}I', text)
    at, rows = numbers[-1] // 4, []
    while numbers[at]:
        entry, end, br, *targets = numbers[at + 1:at + 1 + numbers[at]]
        rows.append((entry, end, br, targets))
        at += 1 + numbers[at]
    return text, rows


def main():
    wanted = sys.argv[1:] or list(CASES)
    with scratch('jumptables') as d:
        folder = Path(d)
        text, rows = assembled(folder)
        made = Made(text, data=bytes([0, 1, 2, 3, 3, 3, 3, 3]))
        if made.data != DATA:
            raise SystemExit(f'the writable segment is at {made.data:#x}: set DATA to that')
        (folder / 'main').write_bytes(made.file)
        mod = Module('main', folder / 'main', BASE)
    failed = 0
    for (name, (_, expected, *_)), (entry, end, br, targets) in zip(CASES.items(), rows, strict=True):
        if name not in wanted:
            continue
        entry, end, br = BASE + entry, BASE + end, BASE + br
        targets = sorted(BASE + t for t in targets) or None
        found = jumptables.table_targets(mod, br, entry, end)
        inside = targets if targets and all(entry <= t < end for t in targets) else None
        problems = []
        if jumptables.is_computed(mod, br, entry) != (expected != 'not computed'):
            problems.append('is_computed is wrong')
        if found != targets:
            problems.append('table_targets gives %s, not %s' % tuple(
                None if t is None else [hex(a - entry) for a in t] for t in (found, targets)))
        if jumptables.resolve(mod, br, entry, end) != inside:
            problems.append('resolve is wrong')
        if problems:
            failed += 1
            print(f'FAIL {name}: {"; ".join(problems)}')
    print(f'{len(wanted)} cases, {failed} failed')
    return int(failed > 0 or not set(wanted) <= CASES.keys())


if __name__ == '__main__':
    sys.exit(main())
