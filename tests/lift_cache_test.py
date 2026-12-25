"""recomp/gen.py on a small module made here: what a change lifts again, what the C then does, and what happens when files,
the cache or worker processes break. No game files.

Each entry of STATES is a patch table or an option, with the chunks that have to be lifted when it comes after another
one, and what the functions then do. The folder of the earlier lift is lifted over and must come out like an empty one, both
on the way there and back. Then the C is compiled and run (skipped without clang).

A new input of the generated C gets a state here; every_input_is_in_the_key fails until it has a part in the key.

Usage: lift_cache_test.py [name of a check]...
"""
import hashlib
import inspect
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import traceback
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / folder) for folder in ('tests', 'recomp', 'tools')]
import emit
import gen
import layout
import patches
from discover import checked_starts
from liftcache import FILE, KEPT, ChunkKeys
from diff.common import compiler
from made_nso import RET, Made, branch, words
from runtime_parts import build

BASE = layout.FIRST_BASE


def mov(value):
    return 0x52800008 | value << 5      # mov w8, #value


# ---------------------------------------------------------------- the module: a function for each chunk

TURN, WAIT, CALLEE, CALLER, END = 0x8, 0x48, 0x54, 0x5C, 0x68
CASES = 0x28
OLD = mov(0x100)                        # callee's first word, which the patches change
TEXT = words(
    branch(0, TURN), 0,
    # turn(w0): a switch over three cases, its table in .rodata; w8 = 12, 10, 11, or 13 for any other
    0x7100081F, 0x540001A8,             # cmp w0, #2; b.hi 0x40
    patches.adrp(BASE + 0x10, BASE + 0x1000, 9), 0x91000129, 0x3860492A,   # x9 = the table; ldrb w10, [x9, w0, uxtw]
    0x1000006B, 0x8B2A096B, 0xD61F0160,                                    # adr x11, 0x28; add x11, x11, w10, uxtb #2; br x11
    mov(10), RET, mov(11), RET, mov(12), RET, mov(13), RET,
    # wait(x1): until the word there is not 0; w8 = the word
    0xB9400028, 0x34FFFFE8, RET,        # ldr w8, [x1]; cbz w8, wait; ret
    OLD, RET,                           # callee: w8 = 0x100
    branch(CALLER, CALLEE, True), 0x11000508, RET)   # caller: callee + 1
MODULE = Made(TEXT, rodata=bytes([4, 0, 2]), functions=[TURN, WAIT, CALLEE, CALLER]).file
ALL = {0, 1, 2, 3}
PAGE_HOST = BASE + 0xB50                # a host function on the patch page: set in host_address()


def site(name, *new, k=''):
    return f'set {name} T_{name.upper()} 0{k}\nsite {name} main {CALLEE:x} {OLD:08x} ' + \
        ' '.join(w if isinstance(w, str) else f'{w:08x}' for w in new) + '\n'


def host_address():
    table = patches.load(None, layout.layout_of([('main', MODULE)]), ('t', '')) if hasattr(layout, 'layout_of') else None
    return table
