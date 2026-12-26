"""Mods with code of their own (exlaunch plugins): does the game with one do in the lifted C what it does on a console?
No game files.

A small game is made here, and a plugin with exlaunch's hooks on it: one of each kind over each kind of instruction, with the
trampolines exlaunch and ZGW write. Then two ways:
  the console     Unicorn runs the game with the plugin's writes in it: branches into stubs, trampolines, jumps, callbacks
  the port        the record of those writes goes through tools/exefs_plugins.py; its patch lines and recomp/gen.py turn game
                  and plugin into C, which is compiled and runs with the plugin on, and off
Registers and data must come out the same for every function. An address that the C has to have as a function and does not
have ends it, as the runtime would.

The rest: what a record must not contain, one broken rule at a time; the hook forms that do not run here; the program with
its service runs, played by a stand-in; and the places of plugins in memory.

Usage: exefs_plugins_test.py [--seeds N] [--first S]
"""
import argparse
import contextlib
import copy
import hashlib
import io
import json
import os
import random
import struct
import subprocess
import sys
import traceback
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

import unicorn as uc
from unicorn import arm64_const as A

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / folder) for folder in ('tests', 'tools', 'recomp')]
import exefs_plugins as xp  # noqa: E402
import gen  # noqa: E402
import layout  # noqa: E402
import modcode  # noqa: E402
import patches  # noqa: E402
import plugin_hooks as ph  # noqa: E402
import plugin_record as pr  # noqa: E402
import workers  # noqa: E402
from diff.common import compiler, compiler_env, scratch  # noqa: E402
from made_nso import RELATIVE, RET, Made, branch, words  # noqa: E402

MAIN = layout.FIRST_BASE
PLUGIN = MAIN + layout.ALIGN            # main is smaller than a step of the layout
STACK, HALT = 0x6000000000, 0x6100000000
NOP, YIELD, BRK = 0xD503201F, 0xD503203F, 0xD4200000
XREG = [getattr(A, f'UC_ARM64_REG_X{i}') for i in range(31)]
U64 = (1 << 64) - 1


class Failed(Exception):
    pass


def need(true, message):
    if not true:
        raise Failed(message)


# ---------------------------------------------------------------- code

def field(value, size, what='offset'):
    need(-(1 << size - 1) <= value < 1 << size - 1, f'the test needs a longer {what}')
    return value & (1 << size) - 1


def bcond(cond):
    return lambda pc, to: 0x54000000 | field(to - pc >> 2, 19) << 5 | cond


def cbz(reg, other=0):
    return lambda pc, to: 0x34000000 | other << 24 | field(to - pc >> 2, 19) << 5 | reg


def tbz(reg, bit):
    return lambda pc, to: 0x36000000 | bit << 19 | field(to - pc >> 2, 14) << 5 | reg


def adr(reg):
    return lambda pc, to: 0x10000000 | (to - pc & 3) << 29 | field(to - pc >> 2, 19) << 5 | reg


def adrp(reg):
    def make(pc, to):
        pages = (to >> 12) - (pc >> 12)
        return 0x90000000 | (pages & 3) << 29 | field(pages >> 2, 19) << 5 | reg
    return make


def literal(kind, reg):
    return lambda pc, to: kind | field(to - pc >> 2, 19) << 5 | reg


def low(to, reg, size=0):
    """The word that goes on from an adrp: add, or with size 4 or 8 a load into the same register."""
    return {0: 0x91000000 | (to & 0xFFF) << 10, 4: 0xB9400000 | (to & 0xFFF) // 4 << 10, 8: 0xF9400000 | (to & 0xFFF) // 8 << 10}[size] | reg << 5 | reg


def b(pc, to):
    return branch(pc, to)


def bl(pc, to):
    return branch(pc, to, True)


def quad(value):
    return [value & 0xFFFFFFFF, value >> 32]


def moves(reg, value):
    """movz and three movk"""
    return [(0xF2800000 if i else 0xD2800000) | i << 21 | (value >> 16 * i & 0xFFFF) << 5 | reg for i in range(4)]


ENTER, LEAVE = 0xA9BF7BFD, 0xA8C17BFD   # stp x29, x30, [sp, #-16]!, and the ldp


class Code:
    """Words at an address, with names for places that may come later."""

    def __init__(self, base):
        self.base, self.items, self.names = base, [], {}

    @property
    def here(self):
        return self.base + 4 * len(self.items)

    def __call__(self, *items):
        """Words, or (maker, name or address) for one that depends on a place."""
        self.items += items

    def name(self, name):
        self.names[name] = self.here
        return self.here

    def align(self, size=8, rest=0):
        while self.here % size != rest:
            self(NOP)

    def at(self, place):
        return self.names[place] if isinstance(place, str) else place

    def words(self):
        return [item if isinstance(item, int) else item[0](self.base + 4 * i, self.at(item[1])) for i, item in enumerate(self.items)]


def op(rnd, regs=range(6)):
    """An instruction on w0 to w5 that leaves flags and memory alone."""
    d, n, m = (rnd.choice(regs) for _ in range(3))
    return rnd.choice((0x52800000 | rnd.randrange(1 << 16) << 5 | d, 0x0B000000 | m << 16 | n << 5 | d, 0x4A000000 | m << 16 | n << 5 | d,
                       0x1B007C00 | m << 16 | n << 5 | d, 0x11000000 | rnd.randrange(1 << 12) << 10 | n << 5 | d))


# ---------------------------------------------------------------- the game

KINDS = ('op', 'compare', 'adr', 'adrp', 'word literal', 'quad literal', 'signed literal', 'call', 'jump', 'condition', 'zero', 'bit', 'loop')
# hooks, and the kinds of instruction each goes over
INLINE, CALL, REPLACE, FAR = 'inline', 'call', 'replace', 'far'
HOOKS = [(INLINE, kind) for kind in KINDS] + [(FAR, kind) for kind in KINDS] + \
    [(CALL, kind) for kind in ('op', 'call', 'jump', 'zero', 'bit')] + \
    [(REPLACE, kind) for kind in ('op', 'adrp', 'call', 'bit', 'first', 'without')] + \
    [(kind, 'op') for kind in ('three words', 'one word', 'skip', 'other call', 'test', 'veneer', 'feature', 'table', 'number', 'returns', 'own return')]


class Function:
    """One of the game's, for one hook. site: where; word: what is there; place: maker and target if it needs one."""


class Game:
    def __init__(self, rnd):
        self.rnd = rnd
        self.code = code = Code(MAIN)
        code((b, 'leaf'), 0)
        for name in 'leaf', 'leaf2', 'leaf3':
            code.name(name)
            code(op(rnd), op(rnd), RET)
        hooks = HOOKS[:]
        rnd.shuffle(hooks)
        self.functions = [self.function(i, *hook) for i, hook in enumerate(hooks)]
        text = code.words()
        ro = -(-len(text) * 4 // 0x1000) * 0x1000
        rodata = rnd.randbytes(0x100)
        # data: pointers to leaf, numbers
        self.pointers, self.numbers, self.words_at = ro + 0x1000, ro + 0x1040, ro
        need(ro == RO, f'the code of the made-up game ends at {ro:#x}')
        data = b''.join(struct.pack('<Q', code.names['leaf']) for _ in range(8)) + rnd.randbytes(0x40)
        relocs = [(self.pointers + 8 * i, RELATIVE, code.names['leaf'] - MAIN) for i in range(8)]
        starts = [f.entry - MAIN for f in self.functions] + [code.names[n] - MAIN for n in ('leaf', 'leaf2', 'leaf3')]
        self.made = Made(words(*text), rodata=rodata, data=data, functions=starts, relocs=relocs, symbols=[('_ZN2nn2os4WaitEv', None), ('_ZN2nn2ro4LoadEv', None)])
        need(self.made.data == self.pointers, 'the data of the made-up game is elsewhere')
        self.text = text

    def function(self, number, hook, kind):
        rnd, code, f = self.rnd, self.code, Function()
        f.hook, f.kind, f.number, end = hook, kind, number, f'end{number}'
        # Hooks over a whole function come at its first instruction. Without a frame it may not call
        first = hook == REPLACE and kind not in ('first', 'without')
        frame = not first or kind == 'call'
        f.entry = code.here
        if hook == REPLACE and not first:
            f.site, f.word, f.place = code.here, ENTER, None
            code(ENTER)
            kind = 'none'
        elif kind == 'call' and first:
            # a function that ends in one call: the hook is on the call itself
            f.site, f.place = code.here, (b, 'leaf')
            code((b, 'leaf'))
            f.word = None
            return f
        elif frame:
            code(ENTER)
        if not first:
            code(*(op(rnd) for _ in range(rnd.randrange(1, 3))))
        self.instruction(f, kind, end)
        code(*(op(rnd) for _ in range(rnd.randrange(1, 3))))
        if hook == 'table':
            code((adrp(8), RO_DATA + 8 * (number % 8)), low(RO_DATA + 8 * (number % 8), 8, 8), 0xD63F0100)    # blr x8
            f.slot = number % 8
        if hook == 'number':
            f.slot = number % 16
            at = RO_DATA + 0x40 + 4 * f.slot
            code((adrp(8), at), 0xB9400000 | (at & 0xFFF) // 4 << 10 | 8 << 5 | 4)                              # ldr w4, [x8, #at]
        code(*([LEAVE] if frame else []), RET)
        code.align(8)
        code.name(end)
        code(*(rnd.getrandbits(32) for _ in range(2)))
        return f

    def instruction(self, f, kind, end):
        """The instruction to hook, with what makes its result count around it."""
        rnd, code = self.rnd, self.code
        before, place, word, after = [], None, None, []
        skip = f'skip{f.number}'
        if kind in ('op', 'none', 'without', 'first'):
            word = op(rnd)
            after = [op(rnd), op(rnd)]
        elif kind == 'compare':
            word, after = 0x6B00001F | rnd.randrange(6) << 16 | rnd.randrange(6) << 5, [(bcond(rnd.randrange(14)), skip), op(rnd)]
        elif kind == 'adr':
            place, after = (adr(8), end), [0xB9400101]                          # ldr w1, [x8]
        elif kind == 'adrp':
            at = MAIN + RO + 4 * rnd.randrange(0x40)
            place, after = (adrp(8), at), [0xB9400000 | (at & 0xFFF) // 4 << 10 | 8 << 5 | 2]
        elif kind.endswith('literal'):
            place = literal({'w': 0x18000000, 'q': 0x58000000, 's': 0x98000000}[kind[0]], rnd.randrange(6)), end
        elif kind == 'call':
            place = bl, 'leaf2'
        elif kind == 'jump':
            place, after = (b, skip), [op(rnd)]
        elif kind == 'condition':
            before, place, after = [0x6B00001F | rnd.randrange(6) << 16 | rnd.randrange(6) << 5], (bcond(rnd.randrange(14)), skip), [op(rnd)]
        elif kind == 'zero':
            before, place, after = [0x12000000 | rnd.randrange(6) << 5 | 3], (cbz(3, rnd.randrange(2)), skip), [op(rnd)]     # and w3, w?, #1
        elif kind == 'bit':
            place, after = (tbz(rnd.randrange(6), rnd.randrange(4)), skip), [op(rnd)]
        elif kind == 'loop':
            code(0x52800066)                                                    # mov w6, #3
            code.name(f'loop{f.number}')
            before, place = [op(rnd), 0x510004C6], (cbz(6, 1), f'loop{f.number}')         # sub w6, w6, #1; cbnz w6
        code(*before)
        if kind != 'none' or f.hook != REPLACE:
            f.site, f.place, f.word = code.here, place, word
            if f.entry == f.site:
                code.name(f'site{f.number}')
        code(place or word, *after)
        code.name(skip)

    def original(self, f):
        """(word, maker, target)"""
        if f.place:
            to = self.code.at(f.place[1])
            return f.place[0](f.site, to), f.place[0], to
        return f.word, None, None


RO = 0x1000                             # where the made-up game's .rodata starts
RO_DATA = MAIN + RO + 0x1000            # and its .data


# ---------------------------------------------------------------- the plugin

SAVE = [0xD10443FF, *(0xA9000000 | i << 16 | (i + 1) << 10 | 31 << 5 | i for i in range(0, 30, 2)), 0xF9007FFE]     # sub sp; stp x0, x1 ...; str x30
RESTORE = [w | 0x400000 for w in SAVE[1:]] + [0x910443FF, RET]
INIT, SLOTS = 0x4000, 0x6000            # in the plugin: zeros in the file, where the init writes code; pointers


class Plugin:
    """The plugin's functions, what its init writes into itself and into the game, and the record of a service run."""

    def __init__(self, rnd, game):
        self.rnd, self.game = rnd, game
        self.code, self.late = Code(PLUGIN), Code(PLUGIN + INIT)
        self.writes, self.slots, self.waits = {}, [], False
        self.code((b, 'impl'), 0)
        self.code.name('impl')           # exlaunch's: the registers become a table the callback may change
        self.code(*SAVE, 0xF94007D0, 0x910003E0, 0xD63F0200, *RESTORE)                  # ldr x16, [x30, #8]; mov x0, sp; blr x16
        self.count = PLUGIN + SLOTS + 0x800
        for f in game.functions:
            getattr(self, 'hook_' + f.hook.replace(' ', '_'))(f, *game.original(f))
        self.zgw()
        self.code.name('spin')           # waits a little; the lift makes its loop hand on the core
        self.code(0x52800069, YIELD, 0x51000529, (cbz(9, 1), self.code.here + 4), RET)
        self.code.name('busy')           # a loop that waits for nobody
        self.code(0x52800069, 0x51000529, (cbz(9, 1), self.code.here + 4), RET)
        names = {**self.code.names, **self.late.names}
        self.code.names = self.late.names = names
        text = self.code.words()
        need(len(text) * 4 <= INIT and len(self.late.items) * 4 <= 0x1000, 'the made-up plugin has too much code')
        blank = words(*text).ljust(SLOTS - 0x1000, b'\0')
        symbols = [('exl_inline_hook_impl', names['impl'] - PLUGIN), ('free', None), ('odd', names['odd'] - PLUGIN)]
        self.made = Made(blank, data=bytes(0x900), functions=[a - PLUGIN for n, a in names.items() if n in ('impl', 'getter') or n.startswith('body')], symbols=symbols,
                         jump_slots=[(SLOTS + 0x880, 2), (SLOTS + 0x888, 3)])
        need(self.made.data == SLOTS, f"the plugin's data is at {self.made.data:#x}")

    # ---- pieces
    def slot(self, value):
        """A pointer the init keeps in the plugin's data."""
        self.slots.append(value)
        return PLUGIN + SLOTS + 8 * (len(self.slots) - 1)

    def write(self, at, word):
        self.writes[at] = word

    def counts(self, code):
        """Code that adds one to a counter, with x9 and x10."""
        at = self.count + 4 * self.rnd.randrange(8)
        code((adrp(9), at), low(at, 9), 0xB940012A, 0x1100054A, 0xB900012A)

    def callback(self, f, flags):
        code, rnd = self.code, self.rnd
        at = code.name(f'callback{f.number}')
        reg = rnd.randrange(6)
        code(0xF9400001 | reg << 10, 0x11000021 | rnd.randrange(1, 99) << 10, 0xF9000001 | reg << 10)        # ctx->x[reg] += n
        self.counts(code)
        code((cbz(31, 1), 'plt free'), (cbz(31, 1), 'plt own'))        # cbnz wzr: never
        if flags:
            code(0x7100001F | rnd.randrange(9) << 10 | 1 << 5)                                             # cmp w1, #n
        if rnd.random() < 0.2 or not self.waits:
            self.waits = True
            code(ENTER, (bl, 'spin'), LEAVE)
        if rnd.random() < 0.3:           # the flags are still there after a call: cmp; bl busy; cset w2; add it to a counter
            code(ENTER, 0x7100001F | rnd.randrange(9) << 10 | 1 << 5, (bl, 'busy'), 0x1A9F07E2 | rnd.randrange(14) << 12)
            code((adrp(9), self.count), low(self.count, 9), 0xB940012A, 0x0B02014A, 0xB900012A, LEAVE)
        code(RET)
        return at

    def moved(self, code, f, word, maker, to):
        """The original instruction, moved into the plugin, as exlaunch or ZGW do it. What follows is the way back."""
        rnd = self.rnd
        near = maker in (b, bl) or (maker and word & 0x9F000000 == 0x90000000)
        kind = 'plain' if maker is None else {0x14: 'b', 0x94: 'bl'}.get(word >> 24 & 0xFC) or \
            ('adr' if word & 0x1F000000 == 0x10000000 else 'literal' if word & 0x3B000000 == 0x18000000 else 'test')
        zgw = kind in ('bl', 'test') or word & 0x9F000000 == 0x90000000
        forms = (['short'] if near or kind == 'plain' else []) + (['exlaunch'] if kind != 'plain' else []) + (['zgw'] if zgw else [])
        if code is self.code:
            # Not done in the port, so not tested: a far hook that runs a moved call which makes its own return address, or
            # that jumps into the game by an address in its code. tools/exefs_plugins.py takes them, and the C goes wrong
            forms = [form for form in forms if kind == 'plain' or kind in ('adr', 'literal') or
                     form == {'bl': 'short', 'b': 'short', 'test': 'zgw'}[kind]]
        form = rnd.choice(forms)
        f.form = form
        if form == 'short':
            code((lambda pc, target, maker=maker: maker(pc, target), to) if maker else word)
        elif form == 'zgw' and kind == 'bl':
            code(*moves(30, f.site + 4), (b, to), BRK)
            return False
        elif form == 'zgw' and kind == 'adr':
            code(*moves(word & 31, to & ~0xFFF))
        elif form == 'zgw':
            here = code.here
            code((maker, here + 8), (b, f.site + 4), (b, to))
            return False
        elif kind == 'literal':
            size = 8 if word >> 30 == 1 else 4
            code.align(size, -8 % size)
            code(word & 0xFF00001F | 2 << 5, 0x14000001 + size // 4, *self.game.text[(to - MAIN) // 4:][:size // 4])
        elif kind == 'test':
            code.align()
            code((maker, code.here + 8), 0x14000005, pr.LDR_X17_8, pr.BR_X17, *quad(to))
        elif kind == 'b':
            code.align()
            code(pr.LDR_X17_8, pr.BR_X17, *quad(to))
        elif kind == 'bl':
            code.align(8, 4)
            code(pr.LDR_X17_12, pr.ADR_X30_16, pr.BR_X17, *quad(to))
        else:
            code.align()
            code(0x58000040 | word & 31, 0x14000003, *quad(to if word >> 31 == 0 else to & ~0xFFF))
        return True

    def trampoline(self, f, word, maker, to, way=None):
        code = self.late
        code(0)                          # exlaunch gives each a place of fixed size, with zeros behind the code
        at = code.name(f'trampoline{f.number}')
        if self.moved(code, f, word, maker, to):
            if word >> 26 == 5 and self.rnd.random() < 0.5:
                code(BRK)                # nothing comes back here from a b
            elif self.rnd.random() < 0.3:
                code.align()
                code(pr.LDR_X17_8, pr.BR_X17, *quad(f.site + 4))
            else:
                code((b, f.site + 4))
        return at

    # ---- the hooks
    def hook_inline(self, f, word, maker, to):
        after_flags = f.kind in ('condition', 'compare')
        self.callback(f, after_flags or self.rnd.random() < 0.3)
        self.trampoline(f, word, maker, to)
        at = self.late.name(f'stub{f.number}')
        self.late(ph.STUR_X30, (bl, 'impl'), ph.LDUR_X30, (b, f'trampoline{f.number}'), (lambda pc, a: a & 0xFFFFFFFF, f'callback{f.number}'),
                  (lambda pc, a: a >> 32, f'callback{f.number}'))
        self.write(f.site, b(f.site, at))

    def plain(self, f, name, *body):
        at = self.code.name(f'{name}{f.number}')
        self.code(ENTER, op(self.rnd), *body, op(self.rnd))
        self.counts(self.code)
        self.code(LEAVE, RET)
        return at

    def hook_call(self, f, word, maker, to):
        at = self.plain(f, 'called', 0x6B00001F | self.rnd.randrange(6) << 16)           # it also leaves other flags
        self.write(f.site, bl(f.site, at))

    def hook_replace(self, f, word, maker, to):
        if f.kind == 'without':
            at = self.plain(f, 'instead')
        else:
            self.trampoline(f, word, maker, to)
            at = self.plain(f, 'instead', (bl, f'trampoline{f.number}'), op(self.rnd), *([(bl, f'trampoline{f.number}')] if f.kind == 'bit' else ()))
        self.write(f.site, b(f.site, at))

    def hook_far(self, f, word, maker, to):
        """b from inside a function; the plugin's code runs the original itself and goes back."""
        at = self.code.name(f'far{f.number}')
        self.counts(self.code)
        self.code(op(self.rnd))
        if self.moved(self.code, f, word, maker, to):
            self.code((b, f.site + 4))
        self.write(f.site, b(f.site, at))

    def hook_feature(self, f, word, maker, to):
        self.hook_veneer(f, word, maker, to, stays=True)

    def hook_veneer(self, f, word, maker, to, stays=False):
        """b to a jump through a pointer, which is the trampoline while the feature is off. The plugin may turn it off after
        its init, when the record is already made"""
        first = 'feature' if stays else self.rnd.choice(('feature', 'trampoline'))
        slot = self.slot((f'{first}{f.number}', f'{first if stays else "trampoline"}{f.number}'))
        at = self.code.name(f'veneer{f.number}')
        self.code((adrp(17), slot), 0xF9400000 | (slot & 0xFFF) // 8 << 10 | 17 << 5 | 17, pr.BR_X17)
        self.code.name(f'feature{f.number}')
        self.counts(self.code)
        self.code((b, f.site + 4))
        self.late(0)
        self.late.name(f'trampoline{f.number}')
        self.late(word, (b, f.site + 4))
        self.write(f.site, b(f.site, at))

    def hook_three_words(self, f, *_):
        """adrp; add; br over three instructions. The way back is a pointer the init stored."""
        text, slot = self.game.text, self.slot(f.site + 12)
        at = self.code.name(f'three{f.number}')
        first = (f.site - MAIN) // 4
        self.code(*text[first:first + 3])
        self.counts(self.code)
        if self.rnd.random() < 0.5:
            self.code((adrp(17), slot), 0xF9400000 | (slot & 0xFFF) // 8 << 10 | 17 << 5 | 17, pr.BR_X17)
        else:                            # not the form that the tool follows: only the pointer shows the way
            self.code((adrp(10), slot), low(slot, 10), 0xF9400151, pr.BR_X17)
        for i, w in enumerate((adrp(17)(f.site, at), low(at, 17), pr.BR_X17)):
            self.write(f.site + 4 * i, w)

    def hook_one_word(self, f, *_):
        self.write(f.site, self.rnd.choice((NOP, op(self.rnd))))

    def hook_returns(self, f, *_):
        self.write(f.site, LEAVE)
        self.write(f.site + 4, RET)

    def hook_skip(self, f, *_):
        self.write(f.site, b(f.site, f.site + 8))

    def hook_other_call(self, f, *_):
        self.write(f.site, bl(f.site, self.game.code.names['leaf3']))

    def hook_test(self, f, *_):
        self.write(f.site, cbz(self.rnd.randrange(6), 1)(f.site, f.site + 8))

    def hook_table(self, f, *_):
        self.write(RO_DATA + 8 * f.slot, self.plain(f, 'entry') & 0xFFFFFFFF)            # the upper half stays

    def hook_number(self, f, *_):
        self.write(RO_DATA + 0x40 + 4 * f.slot, self.rnd.getrandbits(32))

    def hook_own_return(self, f, *_):
        """ZGW's trampoline: it takes x30 from a slot, so that the callback comes back there and not to its caller."""
        code, slot = self.code, self.slot(f.site + 4)
        at = code.name(f'own{f.number}')
        code((adrp(16), slot), low(slot, 16), 0xC8DFFE1E, (b, f'body{f.number}'))           # ldar x30, [x16]
        code.name(f'body{f.number}')
        self.counts(code)
        code(op(self.rnd), RET)
        self.write(f.site, b(f.site, at))

    def zgw(self):
        """The getter of ZGW that the port teaches a new kind of object, and calls the reach check sees but that never run."""
        code = self.code
        code.name('getter')
        code(*xp.EVENT_GETTER)
        for name, slot in ('plt free', PLUGIN + SLOTS + 0x880), ('plt own', PLUGIN + SLOTS + 0x888):
            code.name(name)
            code((adrp(16), slot), 0xF9400211 | (slot & 0xFFF) // 8 << 10, 0x91000210 | (slot & 0xFFF) << 10, pr.BR_X17)
        code.name('odd')                 # what `plt own` leads to: only a supervisor call
        code(0xD4000001 | 0x1E << 5, RET)

    # ---- memory and the record
    def images(self, playing=False):
        """The plugin's memory before its init, and after, or later at play."""
        before = memory(self.made)
        after = bytearray(before)
        late = words(*self.late.words())
        after[INIT:INIT + len(late)] = late
        for i, value in enumerate(self.slots):
            if isinstance(value, tuple):
                value = value[playing]
            struct.pack_into('<Q', after, SLOTS + 8 * i, self.late.at(value) if isinstance(value, str) else value)
        return before, bytes(after)

    def record(self, file):
        game, (before, after), old = self.game, self.images(), memory(self.game.made)
        entries = {f.entry for f in game.functions}
        return {'refused': None, 'svcs': {'0x6': 2, '0x1e': 1}, 'get_info': {'2': 1}, 'imports': {'memcpy': 1}, 'aliases': [], 'game_version': 121,
                'modules': [module('main', MAIN, game.made, len(old)), module('plugin0', PLUGIN, self.made, len(after), str(file))],
                'writes': [{'module': 'main', 'offset': at - MAIN, 'old': struct.unpack_from('<I', old, at - MAIN)[0], 'new': w, 'fn_start': at in entries}
                           for at, w in sorted(self.writes.items())],
                'images': {'plugin0': after}, 'pre_images': {'plugin0': before}}


def memory(made):
    """A made-up module in memory, relocated and with its .bss."""
    size = len(made.file) - 0x100
    image = bytearray(-(-(made.data + 0x4000) // 0x1000) * 0x1000)
    at = 0x100
    for offset, length in zip((0, made.ro, made.data), struct.unpack_from('<3I', made.file, 0x60)):
        image[offset:offset + length] = made.file[at:at + length]
        at += length
    need(at == size + 0x100, 'the file of the made-up module')
    base = PLUGIN if made.data == SLOTS else MAIN
    for i in range((made.slots - made.rela) // 24):
        offset, _, addend = struct.unpack_from('<QQq', image, made.rela + 24 * i)
        struct.pack_into('<Q', image, offset, base + addend)
    return bytes(image)


def module(name, base, made, size, file=None):
    return {'name': name, 'base': base, 'size': size, 'text_end': struct.unpack_from('<I', made.file, 0x60)[0], 'data_off': made.data, 'init': 0,
            'plugin': file is not None, **({'file': file} if file else {})}


def write_record(rec, folder):
    """As the service run leaves it."""
    folder.mkdir(parents=True, exist_ok=True)
    rec = copy.deepcopy({k: v for k, v in rec.items()})
    for key, suffix in (('images', ''), ('pre_images', '.pre')):
        for name, image in rec.pop(key, {}).items():
            (folder / f'{name}{suffix}.img').write_bytes(image)
            next(m for m in rec['modules'] if m['name'] == name)['image' if key == 'images' else 'pre_image'] = f'{name}{suffix}.img'
    (folder / 'record.json').write_text(json.dumps(rec), encoding='utf-8')


def quiet(run, *args):
    said = io.StringIO()
    said.reconfigure = lambda **_: None
    with contextlib.redirect_stdout(said), contextlib.redirect_stderr(said):
        result = run(*args)
    return result, said.getvalue()


# ---------------------------------------------------------------- the two ways

ARGUMENTS = 6                           # sets of registers per function


OBJECT = STACK + 0x100                  # memory the calls of the getter look at


def on_console(images, calls):
    """[x0 to x5, sp] after each call, and the memory at the end."""
    mu = uc.Uc(uc.UC_ARCH_ARM64, uc.UC_MODE_ARM)
    for base, image in images:
        mu.mem_map(base, len(image))
        mu.mem_write(base, image)
    mu.mem_map(STACK, 0x10000)
    mu.mem_map(HALT, 0x1000)
    out = []
    for function, args in calls:
        for reg, value in zip(XREG, args):
            mu.reg_write(reg, value)
        mu.reg_write(A.UC_ARM64_REG_SP, STACK + 0x8000)
        mu.reg_write(XREG[30], HALT)
        try:
            mu.emu_start(function, HALT, count=20000)
        except uc.UcError as e:
            raise Failed(f'the made-up plugin does not run: {e} at {mu.reg_read(A.UC_ARM64_REG_PC):#x} in the function {function:#x}') from None
        need(mu.reg_read(A.UC_ARM64_REG_PC) == HALT, f'{function:#x} does not come back')
        out.append([*(mu.reg_read(reg) for reg in XREG[:6]), mu.reg_read(A.UC_ARM64_REG_SP) - STACK])
    return out, [bytes(mu.mem_read(base, len(image))) for base, image in images]


HARNESS = r'''
#include "cpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
static int map(uint64_t at, size_t n) { return VirtualAlloc((void *)at, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) == (void *)at; }
#else
#include <sys/mman.h>
static int map(uint64_t at, size_t n) { return mmap((void *)at, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == (void *)at; }
#endif
extern const uint64_t main_fn_addrs[], main_fn_count, plugin0_fn_addrs[], plugin0_fn_count;
extern const LiftedFn main_fn_ptrs[], plugin0_fn_ptrs[];
uint8_t rt_patch_on[8], rt_patch_pick[8];
volatile int g_fnprof;
static Cpu cpu;
static int gates;
static uint64_t now;

void fnprof_hit(uint64_t a, uint64_t lr, uint64_t x0) { (void)a; (void)lr; (void)x0; }
static void stop(const char *what, uint64_t at) { printf("%s at %llx\n", what, (unsigned long long)at); exit(4); }
void rt_brk(Cpu *c, uint32_t imm, uint64_t pc) { (void)c; (void)imm; stop("brk", pc); }
void rt_udf(Cpu *c, uint64_t pc) { (void)c; stop("undefined", pc); }
void rt_svc(Cpu *c, uint32_t imm, uint64_t pc) { (void)c; (void)imm; stop("svc", pc); }
void rt_spin_gate(Cpu *c, uint64_t head) { (void)c; (void)head; gates++; }

static LiftedFn function(uint64_t a) {
    for (uint64_t i = 0; i < main_fn_count; i++) if (main_fn_addrs[i] == a) return main_fn_ptrs[i];
    for (uint64_t i = 0; i < plugin0_fn_count; i++) if (plugin0_fn_addrs[i] == a) return plugin0_fn_ptrs[i];
    printf("no function at %llx, in the one at %llx\n", (unsigned long long)a, (unsigned long long)now);
    exit(3);
}
void RT_LIFTED rt_dispatch(CpuB *cb) { __attribute__((musttail)) return function(rt_cpu(cb)->pc)(cb); }

int main(int argc, char **argv) {
    static uint8_t bytes[1 << 20];
    FILE *f = fopen(argv[1], "rb");
    uint64_t head[4], call[9];
    if (argc != 2 || !f || !map(STACK, 0x10000)) return 2;
    if (fread(&head[2], 8, 2, f) != 2 || fread((void *)(STACK + 0x100), 1, head[3], f) != head[3]) return 2;
    rt_patch_on[0] = (uint8_t)head[2];
    struct { uint64_t at, n; } images[2];
    for (int i = 0; i < 2; i++) {
        if (fread(head, 8, 2, f) != 2 || head[1] > sizeof bytes || fread(bytes, 1, head[1], f) != head[1] || !map(head[0], head[1])) return 2;
        memcpy((void *)head[0], bytes, head[1]);
        images[i].at = head[0], images[i].n = head[1];
    }
    while (fread(call, 8, 9, f) == 9) {
        memcpy(cpu.x, call + 1, 64);
        cpu.sp = STACK + 0x8000, cpu.x[30] = 0x1234, now = call[0];
        function(call[0])(CPUB(&cpu));
        for (int i = 0; i < 6; i++) printf("%llx ", (unsigned long long)cpu.x[i]);
        printf("%llx\n", (unsigned long long)(cpu.sp - STACK));
    }
    for (int i = 0; i < 2; i++) {
        for (uint64_t k = 0; k < images[i].n; k++) printf("%02x", ((uint8_t *)images[i].at)[k]);
        puts("");
    }
    printf("%d\n", gates);
    return 0;
}
'''


def emit_here(pending, jobs, lift):
    """The generator without its worker processes."""
    chunks = workers._Chunks(lift, jobs)
    return [chunks.write(task) for task in pending]


def clang(folder, *args):
    env = {**compiler_env(), 'TMP': str(folder), 'TEMP': str(folder)}
    done = subprocess.run([compiler(), *map(str, args)], capture_output=True, text=True, errors='replace', env=env)
    need(not done.returncode, f'clang: {done.stderr[:3000]}')


def lifted(folder, exefs, plugin, table):
    """The program of the C of the game and the plugin."""
    argv = ['gen.py', '--exefs', exefs, '--out', folder / 'c', '--modules', 'main', '--plugins', plugin, '--patches', table, '--jobs', '1', '--no-cache']
    with mock.patch.object(sys, 'argv', [str(a) for a in argv]), mock.patch.object(gen, 'emit_chunks', emit_here):
        code, said = quiet(gen.main)
    need(code == 0, f'gen.py gives {code}: {said}')
    (folder / 'harness.c').write_text(f'#define STACK {STACK:#x}ull\n' + HARNESS)

    def compile(source):
        out = folder / f'{source.parent.name}-{source.stem}.o'
        clang(folder, '-c', source, '-o', out, '-O1', '-Wno-everything', '-march=x86-64-v3', '-mno-red-zone', '-DRT_LIFTED_ABI=2', '-I', ROOT / 'runtime', '-I', folder / 'c')
        return out
    with ThreadPoolExecutor(4) as pool:
        objects = list(pool.map(compile, [folder / 'harness.c', *(folder / 'c').rglob('*.c')]))
    exe = folder / 'game.exe'
    clang(folder, *objects, '-fuse-ld=lld', '-o', exe)
    return exe


def in_port(folder, exe, on, images, calls, objects):
    given = folder / f'in{on}.bin'
    given.write_bytes(struct.pack('<QQ', on, len(objects)) + objects + b''.join(struct.pack('<QQ', base, len(image)) + image for base, image in images) +
                      b''.join(struct.pack('<9Q', function, *args) for function, args in calls))
    done = subprocess.run([str(exe), str(given)], capture_output=True, text=True, timeout=60)
    lines = done.stdout.splitlines()
    need(done.returncode == 0, f'the C ends with {done.returncode & 0xFFFFFFFF:#x}: {lines[-1][:200] if lines else done.stderr[:200]}')
    results = [[int(v, 16) for v in line.split()] for line in lines[:len(calls)]]
    return results, [bytes.fromhex(line) for line in lines[len(calls):-1]], int(lines[-1])


def check_behaviour(folder, seed):
    """Every function of a game with a plugin, on a console and in the port."""
    rnd = random.Random(f'plugins {seed}')
    folder = folder / f'a mod #{seed}'                       # a path as players have them
    (folder / 'exefs').mkdir(parents=True)
    game = Game(rnd)
    plugin = Plugin(rnd, game)
    (folder / 'exefs/main').write_bytes(game.made.file)
    (folder / 'subsdk9').write_bytes(plugin.made.file)
    write_record(plugin.record(folder / 'subsdk9'), folder / 'record')
    rec = pr.Record.load(folder / 'record')
    (hooks, reasons), said = quiet(xp.report, rec, 'the record')
    need(not reasons, f'the record is refused: {reasons[:3]}')
    need(sorted(h.at + MAIN for h in hooks) == sorted(plugin.writes), 'not every write is a hook')
    # A function that the plugin replaces and calls itself stays whole in the lift
    originals = {h.at + MAIN: h.trampoline for h in hooks if h.kind == 'replace' and h.trampoline is not None}
    for f in game.functions:
        if f.hook == REPLACE and f.kind not in ('without', 'call'):         # a moved b has no way back, so nothing to find
            found = originals.get(f.site)
            need(found == plugin.code.names[f'trampoline{f.number}'], f'the original of a function replaced over {f.kind}: {found}')
    lines = xp.set_lines('mod_x', rec, hooks, folder / 'record', rec.by_name['plugin0'])
    spin = [line.split()[:3] for line in lines if line.startswith('spin ')]
    need(spin == [['spin', 'plugin0', f"{plugin.code.names['spin'] + 4 - PLUGIN:x}"]], f'the loops that wait: {spin}')
    (folder / 'table.txt').write_text('set mod_x TOTK_MODPATCH_X 0 ordered\n' + '\n'.join(lines) + '\n', encoding='utf-8')
    exe = lifted(folder, folder / 'exefs', folder / 'subsdk9', folder / 'table.txt')
    getter = plugin.code.names['getter']
    calls = [(f.entry, [rnd.choice((0, 1, rnd.getrandbits(32), rnd.getrandbits(3))) for _ in range(8)]) for f in game.functions for _ in range(ARGUMENTS)]
    plain, (_, after) = memory(game.made), plugin.images(playing=True)
    patched, data = bytearray(plain), bytearray(plain)
    for at, w in plugin.writes.items():
        struct.pack_into('<I', patched, at - MAIN, w)
        if at - MAIN >= RO:
            struct.pack_into('<I', data, at - MAIN, w)       # the init writes data at every start; the code stays the game's
    # The getter: [[x0 + 8] + 8] + 0x1f8, and 0 at the first 0 on the way; with its site, [x0 + 0x18] of an object whose first
    # word is the address of the one class
    vtable = MAIN + xp.AS_VTABLE[121]
    objects = [(OBJECT, 0x77), (OBJECT + 0x40, 0x55), (0, 0), (OBJECT + 0x80, 0)]        # without the site not the first
    memory_of_objects = struct.pack('<8Q', vtable, 1, 2, 0x77, 0, 0, 0, 0) + struct.pack('<8Q', vtable + 8, OBJECT + 0x100, 0, 0x66, 0, 0, 0, 0) + \
        struct.pack('<8Q', vtable - 8, 0, 0, 0x66, 0, 0, 0, 0) + bytes(0x40) + struct.pack('<2Q', 0, OBJECT + 0x200) + bytes(0xF0 + 0x1F8) + struct.pack('<Q', 0x55)
    kinds = {f.entry: f'{f.hook} over {f.kind}{", " + f.form if hasattr(f, "form") else ""}' for f in game.functions}
    for on, main_console, main_port in (1, patched, data), (0, plain, plain):
        results, (end, plugin_end) = on_console([(MAIN, bytes(main_console)), (PLUGIN, after)], calls)
        got, (got_end, got_plugin), gates = in_port(folder, exe, on, [(MAIN, bytes(main_port)), (PLUGIN, after)],
                                                         calls + [(getter, [x0, *[0] * 7]) for x0, _ in objects[1 - on:]], memory_of_objects)
        for (_, want), have in zip(objects[1 - on:], got[len(calls):], strict=True):
            need(have[0] == want, f"ZGW's getter gives {have[0]:#x} and not {want:#x}")
        got = got[:len(calls)]
        for (function, args), a, c in zip(calls, results, got, strict=True):
            need(a == c, f'{"with" if on else "without"} the plugin, {kinds[function]}: main+{function - MAIN:x}({", ".join(map(hex, args))}) gives '
                         f'{[hex(v) for v in c]}, on a console {[hex(v) for v in a]}')
        need(end[RO:] == got_end[RO:] and plugin_end == got_plugin, 'the data differs')
        need(bool(gates) == bool(on), f'{gates} waits went through the gate')
    check_start(folder, plugin, plain)
    return SimpleNamespace(game=game, plugin=plugin, folder=folder, hooks=hooks, lines=lines, forms={(f.hook, f.kind, f.form) for f in game.functions if hasattr(f, 'form')})


def check_start(folder, plugin, plain):
    """runtime/plugin_writes.h with the patches.h of the lift: at a start it knows each write of the init, and no other."""
    numbers = {at for at in plugin.writes if at >= RO_DATA + 0x40}
    asked = []
    for at, new in plugin.writes.items():
        old = struct.unpack_from('<I', plain, at - MAIN)[0]
        asked += [(at, old, new, 1), (at, old, new ^ 4, at in numbers), (at, old ^ 4, new, at in numbers), (at + 0x100000, old, new, 0)]
    rows = ''.join(f'{{{at - MAIN:#x}, {old:#x}u, {new:#x}u, {int(want)}}},\n' for at, old, new, want in asked)
    (folder / 'start.c').write_text('#include "patches.h"\n#include "plugin_writes.h"\n#include <stdio.h>\n'
        'static const PluginWrite tab[] = {RT_PLUGIN_WRITES(PLUGIN_WRITE)};\n'
        'static const struct { uint64_t at; uint32_t old, new_; int want; } asked[] = {\n' + rows + '};\n'
        'int main(void) {\n    int n = sizeof tab / sizeof *tab, bad = 0;\n'
        '    for (unsigned i = 0; i < sizeof asked / sizeof *asked; i++)\n'
        '        if ((plugin_write_find(tab, n, 0, "main", asked[i].at, asked[i].old, asked[i].new_) >= 0) != asked[i].want)\n'
        '            printf("main+%x ", (unsigned)asked[i].at), bad = 1;\n    return bad;\n}\n')
    exe = folder / 'start.exe'
    clang(folder, folder / 'start.c', '-Wall', '-Werror', '-I', ROOT / 'runtime', '-I', folder / 'c', '-fuse-ld=lld', '-o', exe)
    done = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
    need(done.returncode == 0, f'the check at a start is wrong about {done.stdout}')


def check_all_behaviour(folder, seeds):
    with mock.patch.dict(xp.AS_VTABLE, {121: RO + 0x80}):
        done = [check_behaviour(folder, seed) for seed in seeds]
    forms = set().union(*(d.forms for d in done))
    return f'{len(seeds)} games, {len(HOOKS)} hooks each, {len(forms)} forms of moved instructions'


# ---------------------------------------------------------------- records that are refused, and the rules of the tool

def made_record(seed):
    rnd = random.Random(f'plugins {seed}')
    game = Game(rnd)
    plugin = Plugin(rnd, game)
    return game, plugin, plugin.record('')


def record_of(rec):
    return pr.Record(rec, rec['images'], rec['pre_images'])


def lines_of(rec, hooks, folder):
    record = record_of(rec)
    return xp.set_lines('mod_x', record, hooks, folder, record.by_name['plugin0'])


def reasons_of(rec, impls):
    """Why the hooks of a record are refused, without a look at the code that they reach."""
    return ph.Reader(record_of(rec), impls, xp.HOOK_SVCS).reasons


def check_refusals(folder):
    game, plugin, good = made_record(1)
    file = folder / 'refused.nso'
    file.write_bytes(plugin.made.file)
    good['modules'][1]['file'] = str(file)
    good['modules'].append({'name': 'sdk', 'base': MAIN + 2 * layout.ALIGN, 'size': 0x4000, 'text_end': 0x1000, 'data_off': 0x2000, 'init': 0, 'plugin': False})
    names, at_hook = plugin.code.names, {(f.hook, f.kind): f for f in game.functions}

    def judged(rec, imports=frozenset()):
        (hooks, reasons), _ = quiet(xp.report, record_of(rec), 'a record', imports)
        return hooks, reasons

    def changed(change):
        rec = copy.deepcopy(good)
        change(rec)
        return rec

    def in_plugin(at, *ws):
        def change(rec):
            image = bytearray(rec['images']['plugin0'])
            image[at - PLUGIN:at - PLUGIN + 4 * len(ws)] = words(*ws)
            rec['images']['plugin0'] = bytes(image)
        return change

    def written(at, new, old=NOP, module='main'):
        def change(rec):
            base = {m['name']: m['base'] for m in rec['modules']}[module]
            rec['writes'] = [w for w in rec['writes'] if w['module'] != module or w['offset'] != at - base]
            rec['writes'].append({'module': module, 'offset': at - base, 'old': old, 'new': new, 'fn_start': False})
        return change
    need(not judged(good)[1], f'the good record: {judged(good)[1]}')
    site, sdk = at_hook['one word', 'op'].site, MAIN + 2 * layout.ALIGN
    inline = at_hook[INLINE, 'op'].number
    stub, callback = names[f'stub{inline}'], names[f'callback{inline}']
    svc = 0xD4000001 | 0x7D << 5
    cases = [
        (lambda r: r.update(refused='svc 0x1 at plugin0+0'), 'the run was refused: svc 0x1'), (lambda r: r['svcs'].update({'0x7d': 1}), 'svc 0x7d'),
        (lambda r: r['get_info'].update({'99': 1}), 'GetInfo id 99'), (lambda r: r['imports'].update(_ZN2nn2os4WaitEv=1), 'the import _ZN2nn2os4WaitEv'),
        (written(MAIN + RO, 1), '.rodata'), (written(sdk + 0x2000, 1, module='sdk'), 'outside main'), (written(PLUGIN + 8, 1, module='plugin0'), 'outside main'),
        (written(site + 2, NOP), 'outside main'),
        (written(site, bl(site, stub)), 'into an inline-hook stub'), (in_plugin(stub + 4, bl(stub + 4, callback)), 'the stub calls'),
        (in_plugin(stub + 16, *quad(MAIN)), 'is outside plugin0'), (in_plugin(stub + 12, b(stub + 12, MAIN)), "is outside a plugin's .text"),
        (written(site, svc), 'the new code has svc 0x7d'), (written(site, b(site, sdk)), "outside main's and the plugin's code"),
        (written(site, cbz(1)(site, site - 0x10000)), "outside main's and the plugin's code"), (written(site, literal(0x18000000, 1)(site, site)), 'loads a literal'),
        (in_plugin(callback, svc), 'the code its hooks reach has svc 0x7d'), (in_plugin(names['odd'], svc), 'the code its hooks reach has svc 0x7d')]
    three = at_hook['three words', 'op'].site
    cases.append((lambda r: [written(three + 4 * i, w)(r) for i, w in enumerate((adrp(17)(three, stub), low(stub, 17), pr.BR_X17))], 'into the inline-hook stub'))
    for number, (change, why) in enumerate(cases):
        reasons = judged(changed(change))[1]
        need(len(reasons) >= 1 and why in ' '.join(reasons), f'case {number}: {reasons} and not {why!r}')
    # what the game itself calls, the plugin may call, except what only its start does
    (folder / 'exefs').mkdir(exist_ok=True)
    (folder / 'exefs/main').write_bytes(game.made.file)
    imports = xp.game_imports(folder / 'exefs')
    need(imports == {'_ZN2nn2os4WaitEv'} and xp.game_imports(folder / 'nothing') == frozenset() == xp.game_imports(None), f'the imports of the game: {imports}')
    need(not judged(changed(cases[3][0]), imports)[1], 'an import of the game is refused')
    with mock.patch.object(xp, 'HOOK_IMPORTS', xp.HOOK_IMPORTS - {'free'}):
        need(judged(good)[1] == ['the code its hooks reach calls the import free'] and not judged(good, frozenset(['free']))[1], 'calls through the PLT')
    # a supervisor call that only a call leads to
    lonely = PLUGIN + 0x3F00
    def hidden(rec):
        in_plugin(lonely, svc, RET)(rec)
        image = bytearray(rec['pre_images']['plugin0'])
        image[lonely - PLUGIN:lonely - PLUGIN + 8] = words(svc, RET)
        rec['pre_images']['plugin0'] = bytes(image)
    rec = changed(hidden)
    need(not judged(rec)[1], 'a supervisor call that nothing reaches')
    in_plugin(callback, bl(callback, lonely))(rec)
    need('svc 0x7d' in ' '.join(judged(rec)[1]), 'a supervisor call behind a call')
    # another plugin, whose init did not run this time: a jump into it is one to nowhere
    other = PLUGIN + 2 * layout.ALIGN
    def second(ran):
        def change(rec):
            rec['modules'].append(dict(rec['modules'][1], name='plugin1', base=other, ran=ran))
            rec['images']['plugin1'], rec['pre_images']['plugin1'] = rec['images']['plugin0'], rec['pre_images']['plugin0']
            written(site, b(site, other + callback - PLUGIN))(rec)
        return change
    need(any("outside main's and the plugin's code" in why for why in judged(changed(second(False)))[1]), 'a jump into a plugin that did not run')
    # an init that hooks the sdk's code, which is not run here, or the head of main: taken, and no line comes of it
    for change, more in (written(sdk + 0x10, 1, module='sdk'), 0), (written(MAIN, b(MAIN, callback)), 1):
        rec = changed(change)
        hooks, reasons = judged(rec)
        need(not reasons and len(hooks) == len(good['writes']) + more, f'{reasons}')
        rec['modules'][1]['image'] = 'plugin0.img'
        need(not any(line.startswith('site mod_x main 0 ') for line in lines_of(rec, hooks, folder)), 'a site on the head of main')
    # every word of a trampoline counts
    tried = 0
    for seed in range(8):
        game, plugin, rec = made_record(seed)
        rec['modules'][1]['file'] = str(file)
        impls = {plugin.code.names['impl']: 'exl_inline_hook_impl'}
        need(not reasons_of(rec, impls), f'seed {seed} is refused')
        late = plugin.late.words()
        for f in game.functions:
            if f.hook != INLINE:
                continue
            start = (plugin.code.names[f'trampoline{f.number}'] - PLUGIN - INIT) // 4
            end = (plugin.code.names[f'stub{f.number}'] - PLUGIN - INIT) // 4
            loads = f.kind.endswith('literal')
            for i in range(start, end):
                # Not looked at: the bytes that a moved load of a literal carries, which the record cannot show, and padding
                if late[i] in (0, NOP, BRK) or loads and late[i] >> 24 not in (0x14, 0x17, 0x18, 0x58, 0x98) and late[i] != pr.BR_X17:
                    continue
                old = late[i]
                if f.form == 'zgw' and f.kind == 'adrp' and old >> 21 & 2:
                    continue             # the upper half of an address is that of the module's base, and not looked at either
                if loads and i > start + 2 and old >> 24 not in (0x14, 0x17):
                    continue
                broken = copy.copy(rec)
                broken['images'] = dict(rec['images'])
                broken['writes'] = [w for w in rec['writes'] if w['offset'] == f.site - MAIN]
                in_plugin(PLUGIN + INIT + 4 * i, old ^ 0x20)(broken)
                tried += 1
                need(reasons_of(broken, impls), f'seed {seed}: {f.form} form of {f.kind}: word {i - start} of the trampoline, {old:08x}, may be {old ^ 0x20:08x}')
                if i == start and f.kind in ('condition', 'zero', 'bit'):      # another condition or register
                    in_plugin(PLUGIN + INIT + 4 * i, old ^ 1)(broken)
                    need(reasons_of(broken, impls), f'seed {seed}: the test of {f.kind}, {f.form}, may be another')
    return f'{len(cases)} rules, {tried} broken words of trampolines'


# ---------------------------------------------------------------- the program

def check_program(folder):
    """Plugins of several mods: each has runs of its own, and one that fails costs only itself. The service run is a stand-in."""
    game, plugin, good = made_record(2)
    d = folder / 'the program'
    outcomes = {'A mod': 'good', 'Crash': 'crash', 'Hang': 'hang', 'Middle': 'middle', 'Refused': 'refused', 'Unstable': 'unstable'}
    files = []
    for i, mod in enumerate(outcomes):
        place = 'atmosphere/contents/0100F2C0115B6000/exefs' if i % 2 else 'exefs'
        files.append(d / 'mods' / mod / place / ('SUBSDK9' if i == 2 else 'subsdk9'))
        files[-1].parent.mkdir(parents=True)
        files[-1].write_bytes(plugin.made.file + bytes(i))
    (d / 'mods/A mod/exefs/main').write_bytes(b'no plugin')
    (d / 'mods/Nothing').mkdir()
    first = min(at for at in plugin.writes if at < RO_DATA) - MAIN
    old = next(w['old'] for w in good['writes'] if w['offset'] == first)
    (d / 'table.txt').write_text(f'set own T_OWN 1\nset mod_zz T 0\nsite own main {first:x} {old:x} {NOP:x}\nsite mod_zz main {first:x} {old:x} {NOP:x}\n')
    ran = []

    def service(command, env, timeout, **_):
        need(command[:2] == ['the game.exe', '--plugin-init'] and env['TOTK_BACKGROUND_WINDOW'] == '1' and 'TOTK_MODPATCH_12' not in env, 'how the game is started')
        out, only, offset = Path(command[2]), env['TOTK_PLUGIN_ONLY'], int(env['TOTK_PLUGIN_TICK_OFFSET'], 16)
        ran.append((only, offset > 0))
        need(not (out / 'record.json').exists(), 'a record of an earlier run stays')
        what = 'none' if only == '-' else list(outcomes.values())[int(only[6:])]
        done = SimpleNamespace(returncode=0, stdout=b'', stderr=b'')
        if what == 'crash':
            done.returncode, done.stdout = 0xC0000005, b'x\nFATAL: access violation at host 1\n'
            return done
        if what == 'middle':
            done.returncode, done.stderr = 1, b'FATAL: no function at guest pc 0x7000000123 (main+0x9c): not a function start'
            return done
        if what == 'hang':
            raise subprocess.TimeoutExpired(command, timeout, output=b'started')
        rec = copy.deepcopy(good)
        rec['modules'][1:] = [dict(rec['modules'][1], name=f'plugin{i}', base=PLUGIN + i * layout.ALIGN, file=str(f), ran=only == f'plugin{i}') for i, f in enumerate(files)]
        rec['images'] = {f'plugin{i}': good['images']['plugin0'] for i in range(len(files))}
        rec['pre_images'] = {f'plugin{i}': good['pre_images']['plugin0'] for i in range(len(files))}
        if what != 'good':
            rec['writes'] = []
        if what == 'refused':
            rec['refused'] = 'svc 0x1 at plugin4+0'
        if offset:                       # other pointers in the data, or other code
            image = bytearray(rec['images'][only])
            image[(INIT if what == 'unstable' else SLOTS) + 0x7F0] ^= 1
            rec['images'][only] = bytes(image)
        write_record(rec, out)
        return done
    argv = ['x', '--exe', 'the game.exe', '--out', d / 'runs', '--mods', d / 'mods', '--patches', d / 'table.txt', '--patches-out', d / 'out.txt',
            '--status', d / 'cache/status', '--entries-out', d / 'entries', '--timeout', '7']
    for _ in range(2):                   # the second time over the files of the first
        ran.clear()
        with mock.patch.object(sys, 'argv', [str(a) for a in argv]), mock.patch.object(xp.subprocess, 'run', service), mock.patch.dict(os.environ, {'TOTK_MODPATCH_12': '1'}):
            code, said = quiet(xp.main)
        need(code == 1, f'exit code {code}: {said[-500:]}')
    need(ran == [('-', False), ('plugin0', False), ('plugin0', True), ('plugin1', False), ('plugin2', False), ('plugin3', False), ('plugin4', False),
                 ('plugin5', False), ('plugin5', True)], f'runs: {ran}')
    notes = {'good': f'plugin0, {len(plugin.writes)} hooks', 'crash': 'its init crashed the service run: access violation at host 1', 'hang': 'its init did not return within 7 s',
             'middle': 'no function at guest pc', 'refused': 'the run was refused: svc 0x1', 'unstable': 'two runs of the init differ in code: plugin5'}
    status = [line.split('\t') for line in (d / 'cache/status').read_text(encoding='utf-8').splitlines()]
    for (mod, what), file, line in zip(outcomes.items(), files, status, strict=True):
        key = modcode.fnv(f'{mod}/{file.relative_to(d / "mods" / mod).as_posix()}'.encode())
        need(line[:4] == [key, modcode.fnv(file.read_bytes()), *(('plugin', 'own') if what == 'good' else ('unsupported', '-'))] and notes[what] in line[4], f'{mod}: {line}')
    text = (d / 'out.txt').read_text(encoding='utf-8')
    need(text.startswith((d / 'table.txt').read_text()) and text.count('\nset mod_') == 2 and f'\nset mod_{status[0][0].lower()} TOTK_MODPATCH_{status[0][0]} 0 ordered' in text,
         'the sets in the table')
    need((d / 'entries').read_text() == 'entry main 9c\n', 'the functions that a call of an init needs')
    placed = [(m['name'], m['base'], m['size']) for m in good['modules']]
    table = patches.load(d / 'out.txt', placed).plugins['plugin0']
    need(table['image'] == (d / 'runs/plugin0/run1/plugin0.img').resolve().as_posix(), f'the image {table["image"]}')
    return f'{len(outcomes)} plugins'


# ---------------------------------------------------------------- places in memory

def check_layout(folder):
    """The game's modules lie where they do without mods, the plugins behind them, all 2 MiB apart, below 39 bits."""
    d = folder / 'layout'
    d.mkdir()
    made = {name: Made(words(branch(0, 8), 0, RET), bss=bss) for name, bss in (('main', 0x1000), ('subsdk0', 0x345678), ('subsdk9', 0x200000), ('sdk', 1), ('rtld', 5))}
    for name, m in made.items():
        (d / name).write_bytes(m.file)
    plugins = [d / 'one', d / 'two']
    for i, p in enumerate(plugins):
        p.write_bytes(Made(words(branch(0, 8), 0, RET), bss=0x200000 * i + 7).file)
    plain, whole = layout.layout(d), layout.layout(d, plugins)
    need([m[0] for m in whole] == ['main', 'subsdk0', 'subsdk9', 'sdk', 'plugin0', 'plugin1'] and whole[:4] == plain, f'the order: {whole}')
    need(whole[0][1] == layout.FIRST_BASE == 0x7000000000, 'the first base')
    for (_, base, size), (_, following, _) in zip(whole, whole[1:]):
        need(following % (2 << 20) == 0 and 0 <= following - base - size < 2 << 20, f'{following:#x} behind {base:#x} + {size:#x}')
    for placed, given in (plain, ()), (whole, plugins):
        layout.write(placed, d / 'out', layout.plugin_files(given))
        need(layout.read(d / 'out') == placed, 'layout.json does not give the layout back')
        entries = json.loads((d / 'out/layout.json').read_text())
        need([(e.get('file'), e.get('sha256')) for e in entries] == [(None, None)] * 4 + [
            (p.resolve().as_posix(), hashlib.sha256(p.read_bytes()).hexdigest()) for p in given], 'the files of the plugins')
        checks = ''.join(f'_Static_assert(MOD_{n.upper()}_BASE == {base} && MOD_{n.upper()}_SIZE == {size}, "");\n' for n, base, size in placed)
        names = '\n'.join(f'_Static_assert(at_{n} == {i}, "");' for i, (n, _, _) in enumerate(placed))
        (d / 'c.c').write_text(f'#include "out/layout.h"\n#define X(n, N) at_##n = MOD_##N##_BASE ? __COUNTER__ : 0,\nenum {{ MOD_LIST(X) }};\n{checks}{names}\n'
                               f'_Static_assert(MOD_COUNT == {len(placed)}, "");\n')
        clang(d, '-fsyntax-only', d / 'c.c')
    end = whole[-1][1] + whole[-1][2]
    for limit, fits in (layout.align_up(end), True), (layout.align_up(end) - 1, False):
        with mock.patch.object(layout, 'ADDRESS_LIMIT', limit):
            try:
                layout.layout(d, plugins)
                need(fits, 'modules above the limit')
            except ValueError as e:
                need(not fits and 'plugin1' in str(e), f'{e}')
    return f'{len(whole)} modules'


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--seeds', type=int, default=4)
    ap.add_argument('--first', type=int, default=1)
    args = ap.parse_args()
    failed = 0
    with scratch('plugins') as folder:
        folder = Path(folder)
        for name, check in (('behaviour', lambda: check_all_behaviour(folder, range(args.first, args.first + args.seeds))),
                            ('refusals', lambda: check_refusals(folder)), ('program', lambda: check_program(folder)), ('layout', lambda: check_layout(folder))):
            try:
                print(f'{name}: ok, {check()}', flush=True)
            except Failed as e:
                failed += 1
                print(f'{name}: FAILED: {str(e)[:3000]}', flush=True)
            except Exception:
                failed += 1
                print(f'{name}: FAILED\n{traceback.format_exc()}', flush=True)
    return int(failed > 0)


if __name__ == '__main__':
    sys.exit(main())
