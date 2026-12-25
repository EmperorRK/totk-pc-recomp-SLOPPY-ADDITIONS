"""The larger Dream Home's functions (runtime/dream_home.c) against the game's own code, on houses of up to 15 rooms.

usage: dream_home_diff.py <main> [<main> ...]     (needs unicorn; main of 1.2.1 or 1.4.3, read only)

Every loop over the rooms that counts in bytes must be one of the patch sites or lie in the code they replace.
Each function takes the place of a stretch of the game's code. For random houses the test runs that stretch in Unicorn
and the function here, then compares where they go on, the registers used from there on and the whole controller. The C
part also fills a house with 128 rooms and walks every loop over it.
"""
import argparse
import ctypes
import random
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from unicorn import UC_ARCH_ARM64, UC_MODE_ARM, Uc, UcError
from unicorn.arm64_const import UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_X0, UC_ARM64_REG_X29, UC_ARM64_REG_X30

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'recomp'))
from nso import Nso   # noqa: E402

BUILDS = {'9b4e43650501a4d4': 121, '277178b7dba1b6d4': 143}
M32, RET, ROUNDS = 0xffffffff, 0xf00000, 400
CODE, SPACE, SIZE = 0x10000000, 0x20000000, 0x8b48
REG = [UC_ARM64_REG_X0 + i for i in range(29)] + [UC_ARM64_REG_X29, UC_ARM64_REG_X30, UC_ARM64_REG_SP]
room = lambda i: 0x20 + i * 0xa8

# name: (first instruction, controller register, {where it goes on: what is compared there}, more). In place of
# registers: a function of the registers and the version's own way to say "none".
FUNCTIONS = {
    'add': (0x15a0ff8, 0x1b41a0c), 'count': (0x15a7e14, 0x1b441b8), 'count_type': (0x1fd6918, 0x1b44024),
    'ready': (0x15a1518, 0x1b41f34), 'picture': (0x15a6908, 0x1b466a8), 'area': (0x15a28f0, 0x1b437f4)}
HELPERS = {'valid': (0x9ee828, 0x1b2f20), 'area': (0x15a29d4, 0x1b438bc)}
# stretches: name -> per version (start, controller register, [ends], {end: value of the function's result there})
INLINE = {
    'unplace': {121: (0x159fdf0, 20, {0x159fea4: ()}), 143: (0x1b42008, 0, {0x1b420bc: (0,)})},
    'renumber': {121: (0x159f298, 19, {0x159f4e0: ()}), 143: (0x1b40398, 19, {0x1b40928: ()})},
    'all_ready': {121: (0x1401b04, 19, {0x14024f8: ()}), 143: (0x1b4724c, 19, {0x1b47a6c: (22,)})},
    'any_placed': {121: (0x1401b38, 19, {0x1401c28: (), 0x14039a4: ()}),
                   143: (0x1b47284, 19, {0x1b47344: (21,), 0x1b48e2c: ()})},
    'pair': {121: (0x1403c70, 19, {0x1403fe8: (21, 28)}), 143: (0x1b4909c, 19, {0x1b493e8: (20, 23)})},
    'match': {121: (0x15a1e30, 19, {0x15a1fa4: (), 0x15a1f98: ()}), 143: (0x1b42950, 19, {0x1b42c10: (), 0x1b42ab8: ()})},
    'find20': {121: (0x15a6074, 20, {0x15a6420: (0, 1, 2), 0x15a63e0: ()}),
               143: (0x1b45f88, 20, {0x1b46368: (0, 1, 2), 0x1b461c0: ()})},
    'find19': {121: (0x15a58a0, 19, {0x15a58c4: (8,), 0x15a5b94: ()}),
               143: (0x1b4580c, 19, {0x1b45910: (8, 9), 0x1b458dc: ()})},
    'count_inline': {143: (0x1b47138, 19, {0x1b471fc: ()})},
}
# the camera's use of find20 and the second one of find19: the same functions at other places
AGAIN = [('find20', {121: (0x15a4eb4, 20, {0x15a4ed8: (1,), 0x15a51a8: ()}),
                     143: (0x1b4500c, 20, {0x1b452dc: (1,), 0x1b4515c: ()})}),
         ('find19', {121: (0x15a5c08, 19, {0x15a5c2c: (8,), 0x15a5f1c: ()}),
                     143: (0x1b45b8c, 19, {0x1b45c80: (8, 9), 0x1b45c5c: ()})})]
# 1.4.3 returns "none" from two places in each lookup, the second one past the instruction that clears w0
SAME = {0x1b45160: 0x1b4515c, 0x1b458e0: 0x1b458dc, 0x1b45c90: 0x1b45c5c}

# the controller's constructor on 1.4.3 makes the first 15 rooms in a loop; host_init copies one of them for the others
MAKES_ROOMS = {0x19592d8}


def loops_covered(image):
    """Every loop over the rooms that counts in bytes (cmp x, #15 * 0xa8) is a site or lies in code we replace."""
    text = (ROOT / f'recomp/patches-v{VERSION}.txt').read_text(encoding='utf-8')
    sites = {int(at, 16) for at in re.findall(r'^site dream_home main (\w+)', text, re.M)}
    replaced = [(s[VERSION][0], min(s[VERSION][2])) for _, s in list(INLINE.items()) + AGAIN if VERSION in s]
    size = image.text[1] & ~3
    loops = [4 * i for i, (word,) in enumerate(struct.iter_unpack('<I', image.image[:size]))
             if word & 0xfffffc1f == 0xf1000000 | 15 * 0xa8 << 10 | 31]
    left = [at for at in loops if at not in sites | MAKES_ROOMS and not any(a <= at < b for a, b in replaced)]
    assert len(loops) > 4 and not left, f'1.{VERSION}: these loops still end at 15 rooms: {[hex(at) for at in left]}'


def branch(name, regs):
    """Which of the ends the site's last instruction takes after the function: 0 the first, 1 the second."""
    return {'any_placed': regs[8] & M32 == 0, 'match': regs[0] & 1 == 0, 'find20': regs[1] >> 31 & 1,
            'find19': regs[8 if VERSION == 121 else 9] >> 31 & 1}.get(name, 0)


def house(rng):
    """A controller of the game's with random rooms: small ids and few types, so that equal ones are common."""
    b = bytearray(rng.randbytes(0x12b8)) + bytes(SIZE - 0x12b8)
    full, mostly = rng.random(), rng.choice((0, 0, 0.1, 0.5))
    for i in range(15):
        r = room(i)
        b[r] = (rng.random() < full) | rng.choice((0, 2, 2)) | rng.choice((0, 0x40))
        struct.pack_into('<II', b, r + 0x38, rng.choice((0xc, 0xc, 0, 3, 17)), rng.choice((i, rng.randrange(15))))
        for link in (0x40, 0x58, 0x80):
            struct.pack_into('<I', b, r + link + 0x10, 1 if rng.random() > mostly else rng.randrange(24))
        if rng.random() < .8:
            struct.pack_into('<I', b, r + 0x58 + 0x10, 2 * i + 1)
    n = rng.randrange(6)
    struct.pack_into('<IIQ', b, 0xec8, n, 15, SPACE + 0xf80)
    for k in range(n):
        struct.pack_into('<Q', b, 0xf80 + 8 * k, SPACE + 0x1010 + 0x20 * k)
        struct.pack_into('<I', b, 0x1014 + 0x20 * k, rng.choice((0xc, 0, 3, 17)))
    struct.pack_into('<I', b, 0xe04, rng.choice((0, 77, 0x7ffffffe)))
    return bytes(b)


def check(main):
    global VERSION
    image = Nso(main)
    VERSION = BUILDS[image.build_id[:16]]
    loops_covered(image)
    late = VERSION == 143
    # The connections' load loop: 1.2.1 has turned x19 into the list's address (add x19, x19, #0x9f8), 1.4.3 still reads
    # the list from the controller (ldr w10, [x19, #0x9f8]). link_ctrl in dream_home.c and host_check rely on it.
    at, word = (0x1b40a00, 0xb9400000 | 0x9f8 // 4 << 10 | 19 << 5 | 10) if late else (0x159f524, 0x9127e273)
    assert struct.unpack_from('<I', image.image, at)[0] == word, f'main+{at:#x}: x19 is not what host_link8 expects'
    with tempfile.TemporaryDirectory(prefix='totk-house-', ignore_cleanup_errors=True) as tmp:
        lib = Path(tmp) / 'house.dll'
        (Path(tmp) / 'layout.h').write_text('#define MOD_MAIN_BASE 0x7000000000ull\n')   # a lift writes the real one
        subprocess.run([ARGS.cc, '-O1', '-Wall', '-Wextra', '-Wno-unused-function', '-shared', f'-DGAME_VERSION={VERSION}', '-I', tmp, '-I',
                        str(ROOT / 'runtime'), '-I', str(ROOT / 'runtime/platform'), *[f'-I{i}' for i in ARGS.include],
                        str(ROOT / 'tests/dream_home_diff.c'), '-o', str(lib)], check=True)
        dll = ctypes.CDLL(str(lib))
        dll.host_check.restype = ctypes.c_char_p
        buf = ctypes.create_string_buffer(SIZE + 64)
        why = dll.host_check(buf)
        assert why is None, why.decode()
        # The controller at one address for both: the game's code sees it through Unicorn's own copy
        k = ctypes.WinDLL('kernel32') if sys.platform == 'win32' else None
        assert k, 'this test maps memory with the Windows API'
        k.VirtualAlloc.restype = ctypes.c_void_p
        k.VirtualAlloc.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint, ctypes.c_uint]
        assert k.VirtualAlloc(SPACE, 0x20000, 0x3000, 4) == SPACE

        cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        cpu.mem_map(CODE, (image.text[1] + 0xfff) & ~0xfff)
        cpu.mem_write(CODE, bytes(image.image[:image.text[1]]))
        cpu.mem_map(SPACE, 0x20000)
        stack = SPACE + 0x18000
        for where, code in ((HELPERS['valid'][late], (0xb9401000, 0x12000000, 0xd65f03c0)),     # ldr w0, [x0, #16]
                            (HELPERS['area'][late], (0x38624820, 0x12000000, 0xd65f03c0))):   # ldrb w0, [x1, w2, uxtw]
            cpu.mem_write(CODE + where, struct.pack('<3I', *code))

        def run(name, start, regs, ends, wanted, seed):
            data = house(random.Random(seed))
            for at, blob in ((SPACE, data), (stack, bytes(0x400))):
                cpu.mem_write(at, blob)
                ctypes.memmove(at, blob, len(blob))
            regs = regs(data)
            for at, value in regs.pop('stack', {}).items():
                cpu.mem_write(stack + at, struct.pack('<Q', value))
                ctypes.memmove(stack + at, struct.pack('<Q', value), 8)
            values = [0x5550000 + i for i in range(31)] + [stack]
            for r, v in regs.items():
                values[r] = v
            values[30] = CODE + RET if RET in ends else values[30]
            for r, v in zip(REG, values):
                cpu.reg_write(r, v)
            pc = CODE + start
            for _ in range(20000):
                try:
                    cpu.emu_start(pc, 0, count=1)
                except UcError as error:
                    raise AssertionError(f'{name} {seed}: {error} at {pc - CODE:#x}') from None
                pc = cpu.reg_read(UC_ARM64_REG_PC)
                pc = CODE + SAME.get(pc - CODE, pc - CODE)
                if pc - CODE in ends:
                    break
            else:
                raise AssertionError(f'{name}: the game\'s code did not reach an end, at {pc - CODE:#x}')
            ours = (ctypes.c_uint64 * 32)(*values)
            assert dll.host_run(name.encode(), ours)
            end = list(ends)[branch(name, ours)]
            assert end == pc - CODE, f'{name} {seed}: ends at {end:#x}, the game at {pc - CODE:#x}'
            for r in ends[end]:
                want, got = cpu.reg_read(REG[r]), ours[r]
                assert (want ^ got) & (M32 if got <= M32 else ~0) == 0, f'{name} {seed}: x{r} {got:#x}, the game {want:#x}'
            if name == 'pair' and late:
                assert ctypes.string_at(stack + 0x90, 8) == cpu.mem_read(stack + 0x90, 8), 'pair: what the game put aside'
            if wanted:
                wanted(ours)
            if name != 'count_inline':
                got, want = ctypes.string_at(SPACE, 0x12b8), bytes(cpu.mem_read(SPACE, 0x12b8))
                assert got == want, f'{name} {seed}: the controllers differ from ' + hex(next(i for i in range(0x12b8) if got[i] != want[i]))
            return end

        def total(ours):
            assert ours[8] + ours[9] & M32 == cpu.reg_read(REG[8]) + cpu.reg_read(REG[9]) & M32, 'count_inline'

        for seed in range(ROUNDS):
            rng = random.Random(~seed)
            ordinal, kind = rng.randrange(15), rng.choice((0xc, 0, 3, 17, 5))
            transform = SPACE + 0x17000
            floats = struct.pack('<12f', *(rng.uniform(-9, 9) for _ in range(12)))
            ctypes.memmove(transform, floats, 48)
            cpu.mem_write(transform, floats)
            for name, start in FUNCTIONS.items():
                second = rng.randrange(3) if name == 'ready' else kind
                if name == 'add' and all(house(random.Random(seed))[room(i)] & 1 for i in range(15)):
                    continue   # the game's own house is full, ours goes on
                run(name, start[late], lambda d: {0: SPACE, 1: second, 2: transform}, {RET: (0,)}, None, seed)
            for name, sites in list(INLINE.items()) + AGAIN:
                if VERSION not in sites:
                    continue
                start, owner, ends = sites[VERSION]
                a, b = (SPACE + room(rng.randrange(15)) + 0x58 for _ in range(2))
                pieces = [SPACE + room(i) + 0x58 for i in range(15)]

                def regs(data):
                    out = {owner: SPACE}
                    if name in ('find20',):
                        out[19] = ordinal
                    if name == 'find19':
                        out[1] = ordinal
                    if name == 'pair':
                        out |= {28: a, 21: SPACE + 0x20} if late else {20: a}
                        out['stack'] = pair_stack(pieces, late) | {0x98 if late else 0x130: b}
                    if name == 'match':
                        out[28] = a if rng.random() < .8 else SPACE + 0x17100
                        out |= match_places(pieces, late)
                    if name == 'renumber':
                        out[29] = SPACE + 0x18200
                    if name == 'any_placed' and late:
                        out[8] = 0
                    if name == 'count_inline':
                        out[20] = SPACE
                    return out
                run(name, start, regs, ends, total if name == 'count_inline' else None, seed)
        print(f'1.{VERSION // 10 % 10}.{VERSION % 10}: {len(FUNCTIONS)} functions and '
              f'{sum(VERSION in s for _, s in list(INLINE.items()) + AGAIN)} stretches of code, {ROUNDS} houses each: '
              'the same as the game\'s; 128 rooms filled, counted, found and cleared')
        ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(dll._handle))
        k.VirtualFree.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint]
        assert k.VirtualFree(SPACE, 0, 0x8000)   # the next version's house goes to the same address


# Where the replaced code finds the links of the rooms' pieces, as the code before it put them
def pair_stack(pieces, late):
    at = [0x28, 0x20, 0x18, *range(0x88, 0x28, -8)] if late else range(0x120, 0xa8, -8)
    return dict(zip(at, pieces, strict=True))


def match_places(pieces, late):
    if late:
        return {29: SPACE + 0x18000 + 0xd0, 'stack': dict(zip([0x78, 0x70, *range(0x68, 0, -8)], pieces, strict=True))}
    return dict(zip(range(20, 27), pieces)) | {'stack': dict(zip(range(0x40, 0, -8), pieces[7:]))}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default='clang')
    parser.add_argument('--include', action='append', default=[])
    parser.add_argument('main', nargs='+')
    ARGS = parser.parse_args()
    for path in ARGS.main:
        check(path)
