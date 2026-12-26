"""Menus and HUD laid out for screens that are not 16:9.

Setup makes one layout for each shape this PC needs: of its screens and of the resolution chosen in totk.ini. The names of
the folders and the rule that finds the shape of a resolution are the game's (runtime/cfg.c cfg_shape_size and screen_default,
runtime/romfs.c); when they differ the game does not find the folder and draws the 16:9 layout.
"""
import os
import re
import shutil
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from .buildparts import _Patches, own_keys, setting
from .engine import Failed

# The game's list (runtime/cfg.c SHAPED), in its order: of two equally close ones the first counts
SIZES = [tuple(map(int, size.split('x'))) for size in (
    '2560x1080 3440x1440 3840x1600 5120x2160 3840x1080 5120x1440 7680x2160 1280x800 1680x1050 1920x1200 2560x1600 '
    '1920x1280 2160x1440 2256x1504 2880x1920 3000x2000 1440x1080 1600x1200 2048x1536 2732x2048 2340x1080 3120x1440 '
    '2400x1080 3200x1440').split()]
SAME = 0.01                                     # shapes that differ by less are one
NARROWEST, WIDEST = 4 / 3 * 0.99, 32 / 9 * 1.01
CAPS = {'16:9': 16 / 9, '21:9': 21 / 9}         # hud_width: how far the HUD may spread on a wider screen
MADE = re.compile(r'romfs-patches(-[a-z-]+?)?-\d+x\d+(-hud\d+x\d+)?')
HALF = re.compile(r'romfs-patches[\w-]*\.part-[\w-]+')
STALE = 3600        # seconds; a younger half folder may belong to a tool the game started


def apart(size, ratio):
    return abs(size[0] / size[1] / ratio - 1)


def common(ratio):
    return abs(ratio / (16 / 9) - 1) <= SAME    # divided this way round, as the game does: it decides at the edge


def folder_size(width, height):
    """The size in the name of the folder for a resolution, or None when the game has no own layout for its shape."""
    ratio = width / height
    if common(ratio):
        return None
    near = min(SIZES, key=lambda size: apart(size, ratio))
    if apart(near, ratio) <= SAME:
        return near
    return (width, height) if NARROWEST <= ratio <= WIDEST else None


def first_choice(width, height):
    """The resolution the game takes by itself on a screen that is not 16:9, or None."""
    ratio = width / height
    fits = sorted(size for size in SIZES if apart(size, ratio) <= SAME and size[0] <= width and size[1] <= height)
    if not fits or common(ratio):
        return None
    return next((size for size in fits if size[1] >= 1080), fits[-1])


def wanted(screens, chosen):
    """The folder sizes for these screens and the resolution of totk.ini ('3440x1440' or None)."""
    sizes = set()
    for screen in screens:
        long, short = max(screen), min(screen)      # a screen that stands upright: the game's window lies
        if short:
            if (own := folder_size(long, short)) in SIZES:
                sizes.add(own)
            if start := first_choice(long, short):
                sizes.add(folder_size(*start))
    if match := re.fullmatch(r'([1-9]\d*)x([1-9]\d*)', (chosen or '').lower()):
        sizes.add(folder_size(int(match[1]), int(match[2])))
    return sorted(sizes - {None})


def screens():
    """[(width, height)] of the connected screens in real pixels; empty when they cannot be asked for."""
    try:
        return _windows_screens() if sys.platform == 'win32' else _linux_screens()
    except (OSError, AttributeError, ValueError):
        return []


def _windows_screens():
    import ctypes
    from ctypes import byref, create_string_buffer
    ask, out = ctypes.WinDLL('user32'), []
    for number in range(64):
        # DISPLAY_DEVICEW: its own size (840), a name of 32 letters, one of 128, then flags; 1 is part of the desktop
        device = create_string_buffer(840)
        ctypes.c_uint32.from_buffer(device).value = 840
        if not ask.EnumDisplayDevicesW(None, number, byref(device), 0):
            break
        if not ctypes.c_uint32.from_buffer(device, 324).value & 1:
            continue
        # DEVMODEW: its size (220) at 68, width and height at 172 and 176; -1 asks for the mode now in use
        mode = create_string_buffer(220)
        ctypes.c_uint16.from_buffer(mode, 68).value = 220
        name = ctypes.c_wchar_p(device.raw[4:68].decode('utf-16-le').split('\0')[0])
        if ask.EnumDisplaySettingsW(name, ctypes.c_uint32(0xFFFFFFFF), byref(mode)):
            out.append((ctypes.c_uint32.from_buffer(mode, 172).value, ctypes.c_uint32.from_buffer(mode, 176).value))
    return out


def _linux_screens(root='/sys/class/drm'):
    """The kernel lists each output's modes, the screen's own first."""
    out = []
    for output in sorted(Path(root).glob('card*-*')):
        try:
            if (output / 'status').read_text().strip() == 'connected':
                width, height = re.match(r'(\d+)x(\d+)', (output / 'modes').read_text()).groups()
                out.append((int(width), int(height)))
        except (OSError, AttributeError):
            continue        # nothing there, or an output without modes
    return out


def prompts(folder):
    """The button pictures the player's settings ask for, as in the folder names, or None for the game's own."""
    style, pad = ((setting(folder / 'totk.ini', name) or '').lower() for name in ('prompts', 'pad_layout'))
    if not style and pad == 'xbox_prompts':
        style = 'xbox'
    layout = 'nintendo' if pad in ('nintendo', 'xbox_prompts') else 'western' if pad == 'western' else 'label'
    return {'pc': 'pc',
            'xbox': {'nintendo': 'xbox', 'western': 'xbox-western', 'label': 'xbox-label'}[layout],
            'playstation': {'nintendo': 'playstation', 'western': 'playstation-western', 'label': 'playstation-xbox'}[layout],
            }.get('playstation' if style == 'ps' else style)


class Shapes(_Patches):
    """The folders themselves. Those of screens that are gone go too: the game makes one again when it misses it."""
    name, optional, after = 'shapes', True, ('kit', 'settings', 'prompts')

    def __init__(self, kit, version, language, folder):
        super().__init__(kit, version, language)
        self.folder = Path(folder)

    def folders(self):
        """{folder name: the tool's arguments}"""
        style, out = prompts(self.folder), {}
        cap = (setting(self.folder / 'totk.ini', 'hud_width') or '').lower()
        for width, height in wanted(screens(), setting(self.folder / 'totk.ini', 'output_res')):
            huds = [('', ())]
            if cap in CAPS and CAPS[cap] < width / height * 0.99:
                huds.append(('-hud' + cap.replace(':', 'x'), ('--hud', cap)))
            for end, hud in huds:
                shape = ('--aspect', f'{width}x{height}', *hud)
                out[f'romfs-patches-{width}x{height}{end}'] = shape
                if style:
                    keys = ('--binds', self.folder / 'totk.ini') if style == 'pc' else ()
                    plain = self.folder / f'romfs-patches-{style}'
                    same = ('--reuse', plain) if (plain / 'manifest.tsv').is_file() else ()
                    out[f'romfs-patches-{style}-{width}x{height}{end}'] = (*shape, '--prompts', style, *keys, *same)
        return out

    def key(self):
        names = sorted(self.folders())
        return [super().key(), names, own_keys(self.folder) if any('-pc-' in name for name in names) else '']

    def ready(self, folder):
        return all((folder / name / 'manifest.tsv').is_file() for name in self.folders())

    def make(self, job):
        folders, done = self.folders(), []
        for old in job.folder.glob('romfs-patches*'):
            if not old.is_dir() or old.is_symlink():
                continue
            if MADE.fullmatch(old.name) and old.name not in folders or \
                    HALF.fullmatch(old.name) and time.time() - newest(old) > STALE:
                shutil.rmtree(old, ignore_errors=True)

        def one(name):
            self.one(job, name, *folders[name])
            done.append(name)
            job.progress(len(done), len(folders), 'styles')
        with ThreadPoolExecutor(2) as pool:
            list(pool.map(one, folders))
        if not self.ready(job.folder):
            raise Failed('patches', 'manifest.tsv')


def newest(folder):
    try:
        return max(os.stat(path).st_mtime for path in (folder, *folder.rglob('*')))
    except OSError:
        return time.time()
