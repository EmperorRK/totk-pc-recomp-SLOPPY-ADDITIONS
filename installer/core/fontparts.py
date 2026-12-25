"""The console's own fonts, which the game asks for when its text is Chinese or Korean and which are not in the game files.

They come from a copy of the console's firmware the player has: a folder of .nca files, or one where each of those is a
folder with a file 00 in it. Of the few hundred archives five hold a font file or two, the title says which.
"""
import os
import struct
from pathlib import Path

from .engine import Failed, Part, replace
from .gamefiles import DATA, Archive, Keys, Merged, Trouble, files_of

NEED = ('ko', 'zh-Hans', 'zh-Hant')
FOLDER = 'shared-fonts'
# The title of the archive, the start of the file's name in it (the rest is a version), and the name the game looks for
# (runtime/ov_system.c font_files)
FONTS = ((0x0100000000000811, 'nintendo_udsg-r_std_', '0-standard.bfttf'),
         (0x0100000000000814, 'nintendo_udsg-r_org_zh-cn_', '1-chinese-simplified.bfttf'),
         (0x0100000000000814, 'nintendo_udsg-r_ext_zh-cn_', '2-chinese-simplified-extension.bfttf'),
         (0x0100000000000813, 'nintendo_udjxh-db_zh-tw_', '3-chinese-traditional.bfttf'),
         (0x0100000000000812, 'nintendo_udsg-r_ko_', '4-korean.bfttf'),
         (0x0100000000000810, 'nintendo_ext', '5-nintendo-extension.bfttf'))
OUTPUTS = tuple(f'{FOLDER}/{name}' for _, _, name in FONTS)
MOST = 64 << 20         # the game takes no larger font


def there(folder):
    """Whether the game folder has them all."""
    return all((Path(folder) / name).is_file() for name in OUTPUTS)


def is_font(data):
    """The words of the file are masked with one number, which turns the first into a known one; the second is the size."""
    if len(data) < 12:
        return False
    first, size, start = struct.unpack_from('>III', data)
    mask = first ^ 0x7F9A0218
    return (size ^ mask) + 8 == len(data) and start ^ mask in (0x00010000, 0x4F54544F)


def archives(folder):
    """The archive files of a firmware folder, or of the folder "registered" in it."""
    out = []
    for place in (Path(folder), Path(folder) / 'registered'):
        try:
            for entry in sorted(place.iterdir()):
                if entry.suffix.lower() == '.nca':
                    file = entry / '00' if entry.is_dir() else entry
                    out += [file] if file.is_file() else []
        except OSError:
            continue
    return out


def beside(places):
    """A firmware folder in the folders the player chose: one of them, a folder in it, or one in a folder Firmware."""
    def folders(place):
        try:
            with os.scandir(place) as entries:
                return sorted((e.name, e.path) for e in entries if e.is_dir())
        except OSError:
            return []
    for place in (p for p in places if os.path.isdir(p)):
        inner = folders(place)
        deeper = [path for name, folder in inner if 'firmware' in name.lower() for _, path in reversed(folders(folder))]
        for folder in (place, *(path for _, path in inner), *deeper):
            if archives(folder):
                return str(folder)
    return None


class Loose:
    """An archive that lies in a file of its own; Archive wants something with a file and keys."""

    def __init__(self, path, keys):
        self.keys, self.file = keys, open(path, 'rb')
        try:
            self.archive = Archive(self, path.name, 0, path.stat().st_size)
        except BaseException:
            self.file.close()
            raise

    def __enter__(self):
        return self.archive

    def __exit__(self, *_):
        self.file.close()

    def title_key(self, rights, generation):
        raise Trouble('ticket_missing')


def fonts(folder, keys, check=lambda now, total: None):
    """{file name in the game folder: bytes}. Raises Trouble; what the firmware lacks is left out."""
    files, titles, out = archives(folder), {title for title, _, _ in FONTS}, {}
    for number, path in enumerate(files):
        check(number, len(files))
        try:
            with Loose(path, keys) as archive:
                if archive.content != DATA or archive.title not in titles:
                    continue
                data = Merged(archive)
                image = b''.join(data.data())       # a few megabytes, every block checked
        except Trouble as error:
            if error.reason == 'damaged' and path.stat().st_size < 0xC00:
                continue                            # not an archive at all
            raise
        inside = files_of(lambda at, size: image[at:at + size], len(image))
        for title, start, name in FONTS:
            found = [n for n in inside if title == archive.title and n.rpartition('/')[2].startswith(start)]
            if found:
                at, size = inside[max(found)]       # firmware kept from before an update can hold the older one too
                font = image[at:at + size]
                if size > MOST or not is_font(font):
                    raise Trouble('damaged', found[0])
                out[name] = font
    return out


class Fonts(Part):
    """Made when the language needs them or the player gave the firmware; what is there from before stays."""
    name, outputs, optional = 'fonts', OUTPUTS, True

    def __init__(self, firmware, keys):
        self.firmware, self.keys = firmware, keys

    def key(self):
        return 1        # fonts are the same whichever firmware they come from

    def make(self, job):
        if there(job.folder) and all(is_font((job.folder / name).read_bytes()) for name in OUTPUTS):
            return
        if not self.firmware or not self.keys:
            raise Failed('fonts_needed')
        try:
            found = fonts(self.firmware, Keys(self.keys), lambda now, total: job.progress(now, total, 'files'))
        except Trouble as error:
            raise Failed('firmware_keys' if error.reason.startswith('keys') else 'firmware', f'{error.reason} {error.detail}'.strip()) from error
        missing = [name for _, _, name in FONTS if name not in found]
        if missing:
            raise Failed('firmware', ', '.join(missing))
        folder = job.folder / FOLDER
        folder.mkdir(exist_ok=True)
        for name, data in found.items():
            new = folder / (name + '.new')
            new.write_bytes(data)
            replace(new, folder / name)
