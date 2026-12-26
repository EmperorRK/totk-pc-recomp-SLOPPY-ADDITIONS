"""What the game is built with: the programs, the flags of every kind of file, the libraries, and how a path is written in a command.

Three kinds of kit. On Windows, MSYS2's UCRT64 clang with its libraries, or with --toolchain an llvm-mingw folder and a folder of
libraries (--deps); the second is what a release and the setup use. On Linux, the clang, lld and Ninja on PATH or of --toolchain, with
the system's libraries, or --deps for the ones a release takes along.

Standard library only.
"""
import hashlib
import os
import shlex
import shutil
import subprocess
import sys
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
# In a worktree build/ and generated/ are junctions into the main checkout (tools/worktree.py); this is where they lead
MAIN_ROOT = (ROOT / 'build').resolve().parent
WINDOWS = os.name == 'nt'
UCRT = Path(r'C:\msys64\ucrt64\bin')
DEFAULT_DEPS = ROOT / 'toolchain' / 'deps-mingw'

SYSTEM_LIBS = ['-lpsapi', '-lbcrypt', '-lws2_32', '-luser32', '-lgdi32', '-ldwmapi', '-limm32', '-lwinmm', '-lole32', '-lshell32', '-luuid']
LINUX_LIBS = ['-lvulkan', '-lSDL3', '-lopus', '-lvpx', '-lzstd', '-l:libstdc++.a', '-lm', '-lpthread', '-ldl']
# No position independence: the tables of the lifted functions, hundreds of thousands of pointers, then need no work at every start.
# The last one makes a libSDL3.so.0 beside the game come before the system's.
LINUX_LINK = ['-fuse-ld=lld', '-no-pie', '-Wl,-z,noexecstack', "'-Wl,-rpath,$$ORIGIN'"]

# How lifted functions call each other (runtime/cpu.h RT_LIFTED_ABI); the others are for comparisons
LIFTED_ABI = 2
# LLVM puts the place of a field into the instruction that uses it only when the field's address has at most 100 users. In a large
# lifted function the address of an often used register of the game has hundreds, so it was kept in a register or on the stack and
# loaded before every use: 45 % of the stack traffic of the 20 hottest functions (2026-12-06).
MANY_USERS = ['-mllvm', '-cgp-max-address-users-to-scan=100000']

# The one header a system may not have, as the Windows release takes it: VMA 3.4.0
VMA_FETCH = ('https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/v3.4.0/include/vk_mem_alloc.h',
             '8487b7995ad3b263eb73bc5b9a77d71aa69b6bef5d58a715c02d2663afd81f1a')


def program(name, folder=None):
    """A program of folder, else of MSYS2 or PATH. It may not exist: Kit.check says so."""
    name += '.exe' if WINDOWS else ''
    if folder or WINDOWS:
        return (folder or UCRT) / name
    return Path(shutil.which(name) or f'/usr/bin/{name}')


class Kit:
    """options (tools/build_game.py's): cpu, lifted_abi, fpform, fpnative, online, gen_o2, pgo, toolchain, deps, ninja, sysroot,
    portable. What is not given has the default. folder: the build's own, for --pgo gen."""

    def __init__(self, folder=None, windows=WINDOWS, **options):
        o = {'cpu': 'v3', 'lifted_abi': LIFTED_ABI, 'fpform': True, 'fpnative': True, **options}.get
        self.windows, self.portable = windows, bool(o('portable'))
        self.bin = (o('toolchain') / 'bin').resolve() if o('toolchain') else None      # of an LLVM folder that is not the system's
        self.clang, self.ar = program('clang', self.bin), program('llvm-ar', self.bin)
        self.windres = self.bin / 'llvm-windres.exe' if self.bin else UCRT / 'windres.exe'
        self.ninja = self._ninja(o('ninja'))
        self.profile = None             # the execution profile the code is compiled with; every object depends on it
        self._libraries(o('deps'))

        # -fno-strict-aliasing: both read the game's memory as whatever the moment asks for.
        # -fdenormal-fp-math=dynamic: the game chooses at run time whether denormals count as zero (FPCR.FZ, MXCSR here).
        # Without it clang tests a number that comes from a general register for 0.0 as an integer (tests/diff/random_func.py)
        march = f'-march=x86-64-{o("cpu")}'
        abi = [f'-DRT_LIFTED_ABI={o("lifted_abi")}']
        if windows and o('lifted_abi') == 2:
            abi.append('-mno-red-zone')     # that convention lets a function use the stack below its own, where Windows writes
        self.gen = ['-O2' if o('pgo') or o('gen_o2') else '-O1', '-fno-strict-aliasing', '-Wno-return-type', '-Wno-unused-label', '-fvisibility=hidden',
                    '-fdenormal-fp-math=dynamic', march, *abi]
        self.rt = ['-O2', '-g', '-Wall', '-fno-strict-aliasing', march]
        if windows:
            self.rt.append('-D_WIN32_WINNT=0x0A00')     # Windows 10; llvm-mingw's headers would hide what came after Windows 7
        self.rt += [f'-DRT_CPU_LEVEL={o("cpu")[1:]}', *abi, *(['-DRT_ONLINE=1'] if o('online') else [])]
        if o('pgo'):
            self._profile(o('pgo'), folder)
        self.gen += ['-DRT_FPFORM'] * bool(o('fpform')) + ['-DRT_FPNATIVE'] * bool(o('fpnative'))     # runtime/simd_fp.h
        if self.portable and self.bin and windows:
            self._own_folders()
        if o('sysroot') and not windows:    # then the game needs no newer C library than that one's
            root = ['--target=x86_64-linux-gnu', f'--sysroot={self.arg(o("sysroot").resolve())}']
            self.gen, self.rt, self.link = root + self.gen, root + self.rt, root + self.link

    def _ninja(self, given):
        own = ROOT / 'bin' / ('totk_ninja.exe' if WINDOWS else 'ninja')     # of a release
        usual = program('ninja')
        return given.resolve() if given else own if own.is_file() and not usual.is_file() else usual

    def _libraries(self, deps):
        self.deps = None
        if self.bin and self.windows or deps and not self.windows:      # MSYS2 has its own
            self.deps = (deps or DEFAULT_DEPS).resolve()
        if self.windows:
            self.link = ['-fuse-ld=lld', '-Wl,--stack,16777216']
            cxx = ['libc++.a', 'libc++abi.a', 'libunwind.a'] if self.deps else ['libstdc++.a']
            self.libs = [*SYSTEM_LIBS, '-lvulkan-1', '-lSDL3', '-lopus', *(f'-l:{a}' for a in ('libvpx.a', 'libzstd.a', *cxx, 'libwinpthread.a'))]
            self.dlls = sorted((self.deps / 'bin').glob('*.dll')) if self.deps else [UCRT / d for d in ('SDL3.dll', 'libiconv-2.dll', 'libopus-0.dll')]
        else:
            inside = ('-lopus', '-lvpx', '-lzstd') if self.deps else ()      # a release's game asks the system for less
            self.link = list(LINUX_LINK)
            self.libs = [f'-l:lib{x[2:]}.a' if x in inside else x for x in LINUX_LIBS]
            self.dlls = []
        if self.deps:
            self.libs.insert(0, f'-L {self.arg(self.deps / "lib")}')

    def _profile(self, pgo, out):
        """--pgo gen: the game counts what runs, in <out>/pgo (runtime/platform/plat_process_win.c); --pgo FILE: compile with
        what tools/pgo.py merge made of that."""
        if pgo == 'gen':
            if self.windows and not self.bin:
                sys.exit('--pgo gen needs --toolchain: the clang of MSYS2 has no library that counts')
            flags = [f'-fprofile-generate={self.quote((out / "pgo").resolve().as_posix())}']     # whole: the game runs in another folder
            self.rt.append('-DTOTK_PGO_GEN')
            self.link.append('-fprofile-generate')
        else:
            self.profile = Path(pgo).resolve()
            if not self.profile.is_file():
                sys.exit(f'--pgo {pgo}: no such profile')
            # Code that never ran or has changed since has no counts; that is no reason for a warning in each of 400 files
            flags = [f'-fprofile-use={self.arg(self.profile)}', '-Wno-profile-instr-unprofiled', '-Wno-profile-instr-out-of-date', '-Wno-backend-plugin']
            if not self.windows:            # by default hot and cold functions move apart, and ours in between the lifted ones
                flags += ['-mllvm', '-profile-guided-section-prefix=false']
                self.link.append('-Wl,--call-graph-profile-sort=none')
        flags += ['-mllvm', '-static-func-full-module-prefix=false']        # names in a profile without the path of the file
        self.gen += flags
        self.rt += flags

    def _own_folders(self):
        """clang finds its headers from its whole path. Said relative to ROOT, no whole path is left in Ninja's records."""
        found = sorted((self.bin.parent / 'lib' / 'clang').glob('*'))
        if len(found) != 1:
            sys.exit(f'--portable: {self.bin.parent / "lib" / "clang"} holds {len(found)} version folders')
        where = ['-resource-dir', self.arg(found[0]), f'--sysroot={self.arg(self.bin.parent)}']
        self.gen += where
        self.rt += where

    def check(self):
        """Stop without the programs; and what only this clang can say."""
        for tool in (self.clang, self.ninja):
            if not tool.is_file():
                sys.exit(f'{tool} not found: install {"MSYS2 UCRT64 " if self.windows else ""}clang, lld and ninja (docs/building.md)')
        try_it = subprocess.run([self.clang, *MANY_USERS, '-x', 'c', '-S', '-o', os.devnull, '-'], input='', capture_output=True, text=True)
        if try_it.returncode:
            print(f'build_game: {self.clang} does not take {" ".join(MANY_USERS)}; generated code builds without it', flush=True)
        else:
            self.gen += MANY_USERS

    def environment(self):
        """For Ninja: a compiler finds its own DLLs on PATH."""
        env = dict(os.environ)
        if self.windows or self.bin:
            env['PATH'] = f'{self.bin or UCRT}{os.pathsep}{env.get("PATH", "")}'
        return env

    def vma(self):
        """The folder with vk_mem_alloc.h; without one it is fetched once."""
        system = UCRT.parent / 'include' / 'vma' if self.windows else Path('/usr/include')
        if self.deps or (system / 'vk_mem_alloc.h').is_file():
            return self.deps / 'include' / 'vma' if self.deps else system
        own = ROOT / 'toolchain' / 'vma' / 'vk_mem_alloc.h'
        if not own.is_file():
            url, sha = VMA_FETCH
            print(f'build_game: no {system / own.name}; fetching VMA 3.4.0 into {own.parent}')
            try:
                with urllib.request.urlopen(url, timeout=60) as answer:
                    data = answer.read()
            except OSError as e:
                sys.exit(f'build_game: fetching {url} failed ({e}); install VMA or put vk_mem_alloc.h in {own.parent}')
            if hashlib.sha256(data).hexdigest() != sha:
                sys.exit(f'build_game: {url} does not match the pinned hash')
            own.parent.mkdir(parents=True, exist_ok=True)
            own.write_bytes(data)
        return own.parent

    # ---- paths. Ninja runs in ROOT. What lies below it is written relative to it, and with portable all on its drive: the folder
    # with the kit, the generated C and the build folder can then move, and nothing is compiled again.
    def place(self, p):
        p = Path(p).resolve()
        for root in (ROOT, MAIN_ROOT):
            if p.is_relative_to(root):
                return p.relative_to(root)
        if self.portable and p.drive.lower() == ROOT.drive.lower():
            return Path(os.path.relpath(p, ROOT))
        return p

    def quote(self, text):
        """One word of a command in build.ninja: on Unix a shell reads it, on Windows the program itself; $ is Ninja's."""
        if not self.windows:
            text = shlex.quote(text)
        elif ' ' in text:
            text = f'"{text}"'
        return text.replace('$', '$$')

    def arg(self, p):
        return self.quote(self.place(p).as_posix())

    def tool(self, p):
        if not self.portable:
            return self.quote(p.as_posix())
        # Windows does not find a program by a relative path with forward slashes
        return self.quote(str(self.place(p)) if self.windows else self.place(p).as_posix())

    def path(self, p):
        """A file in a build line."""
        return self.place(p).as_posix().replace('$', '$$').replace(' ', '$ ').replace(':', '$:')
