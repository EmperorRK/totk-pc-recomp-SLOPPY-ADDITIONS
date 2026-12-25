"""The platform layer (runtime/platform) as other tests need it: its sources of this system, and a build of a C test with
them."""
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
LAYER = ROOT / 'runtime/platform'
WIN = os.name == 'nt'
LIBS = (['-lbcrypt', '-lpsapi', '-luser32', '-lwinmm', '-lole32', '-lshell32', '-luuid', '-ladvapi32'] if WIN
        else ['-lpthread', '-ldl', '-lm'])
# What the Linux files call outside the layer: SDL's clipboard and the settings.
STUB = 'int SDL_SetClipboardText(const char *t) { return t != 0; }\nint cfg_bool(const char *n) { return n != 0; }\n'
STUB_H = 'int SDL_SetClipboardText(const char *text);\n'


def sources(folder=LAYER, without=()):
    """The layer's sources of this system in folder; without: subjects that a test includes itself ('file': plat_file_win.c)."""
    ours, other = ('_win', '_linux') if WIN else ('_linux', '_win')
    left_out = {f'plat_{subject}{ours}' for subject in without}
    return sorted(p for p in folder.glob('*.c') if not p.stem.endswith(other) and p.stem not in left_out)


def flags(folder, layer=LAYER):
    """Compiler arguments; folder is a private one that gets the stand-ins for what lies outside the layer."""
    (folder / 'SDL3').mkdir(parents=True, exist_ok=True)
    (folder / 'SDL3/SDL_clipboard.h').write_text(STUB_H, encoding='utf-8')
    (folder / 'stub.c').write_text('' if WIN else STUB, encoding='utf-8')
    return ['-O2', '-march=x86-64-v3', '-I', str(layer.parent), '-I', str(layer), '-I', str(ROOT / 'runtime'), '-I', str(folder),
            *(['-D_WIN32_WINNT=0x0A00'] if WIN else [])]


# For a test that includes a part of the runtime whose other parts are missing: what nothing calls is dropped, and with it
# what it would need.
PARTIAL = ['-flto', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', *(['-Wl,--exclude-all-symbols'] if WIN else [])]


def build(cc, test, folder, extra=(), without=()):
    """Builds the C file test with the layer into folder and returns the program."""
    exe = folder / ('check.exe' if WIN else 'check')
    subprocess.run([cc, *flags(folder), *PARTIAL, *map(str, extra), str(test), *map(str, sources(without=without)),
                    str(folder / 'stub.c'), '-o', str(exe), *LIBS], check=True)
    return exe
