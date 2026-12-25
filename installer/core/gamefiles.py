"""Read the player's own game files: the code (ExeFS) and the data (RomFS) of a base game and its update.

    with Package(path, keys) as base, Package(update_path, keys) as update:
        for name, data in code_files(update.program()): ...
        for block in Merged(base.program(), update.program()).data(): ...

Everything is read in place and decrypted on the way through: no unpacked copy of either package is written, so the
only large file of an install is the finished game data. The formats are those of the public documentation of the console's
file formats (packages PFS0 and HFS0, content archives NCA3, the update's two lookup tables).

Problems raise Trouble with a reason, one of REASONS; the text for the player is the caller's. Key values never appear
in an exception or its text.
"""
import bisect
import hashlib
import struct
from pathlib import Path

from . import aes
from .packed import Damaged, Packed

REASONS = ('not_a_package', 'damaged', 'keys_unreadable', 'keys_no_header_key', 'keys_wrong',
           'keys_too_old', 'ticket_missing', 'ticket_personal', 'no_program', 'several_programs')
UNIT = 0x200             # the size sectors and section borders are counted in
HEADER = 0xC00
BLOCK = 4 << 20          # how much is read at a time
PROGRAM, CONTROL, DATA = 0, 2, 4      # an archive's content type
PLAIN, COUNTER, COUNTER_PATCH = 1, 3, 4   # a section's encryption
TABLE_NODE = 0x4000      # one page of an update's lookup tables


class Trouble(Exception):
    def __init__(self, reason, detail=''):
        super().__init__(f'{reason}: {detail}' if detail else reason)
        self.reason, self.detail = reason, detail


class Keys:
    """The keys file, lines of `name = hex`."""

    def __init__(self, path):
        self._values = {}
        try:
            text = Path(path).read_text(encoding='utf-8-sig')
        except (OSError, UnicodeDecodeError):
            raise Trouble('keys_unreadable') from None
        for line in text.splitlines():
            name, sign, value = line.partition('=')
            if not sign:
                continue
            try:
                self._values[name.strip().lower()] = bytes.fromhex(value.strip())
            except ValueError:
                continue
        if len(self._values.get('header_key', b'')) != 32:
            raise Trouble('keys_no_header_key')

    def header(self):
        return self._values['header_key']

    def numbered(self, name, generation):
        value = self._values.get(f'{name}_{generation:02x}', b'')
        if len(value) != 16:
            raise Trouble('keys_too_old', f'generation {generation + 1}')
        return value


def _exact(file, position, size):
    file.seek(position)
    data = file.read(size)
    if len(data) != size:
        raise Trouble('damaged', 'the file ends early')
    return data


def _listing(file, start, limit):
    """{name: (position, size)} of the PFS0 or HFS0 at start, None when there is neither."""
    head = _exact(file, start, 16)
    magic, count, names_size = struct.unpack('<4sII', head[:12])
    width = {b'PFS0': 0x18, b'HFS0': 0x40}.get(magic)
    if width is None:
        return None
    if count > 0x10000 or names_size > 1 << 24:
        raise Trouble('damaged', 'package index')
    table = _exact(file, start + 16, count * width + names_size)
    names, body = table[count * width:], start + 16 + len(table)
    found = {}
    for i in range(count):
        offset, size, name_at = struct.unpack_from('<QQI', table, i * width)
        name = names[name_at:].split(b'\0', 1)[0].decode('utf-8', 'replace')
        if body + offset + size > limit:
            raise Trouble('damaged', f'{name} lies past the end of the file')
        found[name] = (body + offset, size)
    return found


class Package:
    """An NSP or XCI, or a compressed one (NSZ, XCZ)."""

    def __init__(self, path, keys, folder=None):
        """folder: where what has to be unpacked may lie for a while, else the system's place for temporary files."""
        self.path, self.keys, self.folder, self._archives = Path(path), keys, folder, None
        self.file = open(self.path, 'rb')
        try:
            self.kind, self.entries = self._open()
        except BaseException:
            self.file.close()
            raise

    def __enter__(self):
        return self

    def __exit__(self, *_):
        for archive in self._archives or ():
            archive.close()
        self.file.close()

    def _open(self):
        size = self.path.stat().st_size
        if size < 0x200:
            raise Trouble('not_a_package')
        found = _listing(self.file, 0, size)
        if found is not None:
            return 'nsp', found
        # A cartridge image, with or without the 0x1000 bytes of its key area in front
        for start in (0, 0x1000):
            if size > start + 0x200 and _exact(self.file, start + 0x100, 4) == b'HEAD':
                root_at = struct.unpack('<Q', _exact(self.file, start + 0x130, 8))[0]
                root = _listing(self.file, start + root_at, size)
                if not root or 'secure' not in root:
                    raise Trouble('damaged', 'cartridge index')
                inner = _listing(self.file, root['secure'][0], size)
                if inner is None:
                    raise Trouble('damaged', 'cartridge index')
                return 'xci', inner
        raise Trouble('not_a_package')

    def archives(self):
        """Every content archive."""
        if self._archives is None:
            self._archives = [Archive(self, name, *place) for name, place in self.entries.items()
                              if name.lower().endswith(('.nca', '.ncz'))]
        return self._archives

    def program(self):
        """The one archive with the game's code and data."""
        programs = [a for a in self.archives() if a.content == PROGRAM]
        if len(programs) != 1:
            raise Trouble('several_programs' if programs else 'no_program')
        return programs[0]

    def title_key(self, rights, generation):
        """The key a ticket in the package carries for the archive with these rights."""
        place = self.entries.get(rights.hex() + '.tik')
        if place is None:
            raise Trouble('ticket_missing')
        ticket = _exact(self.file, place[0], min(place[1], 0x400))
        # The signature's length depends on its type; the ticket's own fields follow it
        body = {0: 0x240, 1: 0x140, 2: 0x80}.get((struct.unpack_from('<I', ticket)[0] - 0x10000) % 3)
        if len(ticket) < body + 0x170 or ticket[body + 0x160:body + 0x170] != rights:
            raise Trouble('damaged', 'ticket')
        if ticket[body + 0x141]:
            raise Trouble('ticket_personal')
        return aes.ecb(self.keys.numbered('titlekek', generation), ticket[body + 0x40:body + 0x50])

    def damaged_archive(self, progress=None):
        """The name of the first archive whose bytes do not give the checksum it is named after, else None."""
        total, done = sum(size for _, size in self.entries.values()), 0
        for name, (position, size) in self.entries.items():
            digest, at = hashlib.sha256(), 0
            archive = next((a for a in self.archives() if a.name == name and a.packed), None)
            length = archive.length if archive else size
            while at < length:
                step = min(BLOCK, length - at)
                block = archive.raw(at, step) if archive else _exact(self.file, position + at, step)
                digest.update(block)
                at += step
                if progress:
                    progress(done + size * at // length, total)
            done += size
            if name.lower().endswith(('.nca', '.ncz')) and not name.lower().startswith(digest.hexdigest()[:32]):
                return name
        return None


class Archive:
    """One content archive (NCA3) of a package."""

    def __init__(self, package, name, position, size):
        self.package, self.name, self.position, self.size = package, name, position, size
        keys = package.keys
        head = aes.xts(keys.header(), _exact(package.file, position, HEADER), 0, UNIT)
        if head[0x200:0x204] != b'NCA3':
            raise Trouble('keys_wrong')
        self.head, self.content = head, head[0x205]
        self.title = struct.unpack_from('<Q', head, 0x210)[0]
        # Two fields hold the key generation, the later one for consoles since 3.0.1; 0 and 1 are both the first keys
        self.generation = max(head[0x206], head[0x220], 1) - 1
        self._key, self.packed, self.length = None, None, size
        if name.lower().endswith('.ncz'):
            try:
                self.packed = Packed(lambda at, n: _exact(package.file, position + at, n), size, package.folder)
            except (Damaged, struct.error) as error:
                raise Trouble('damaged', f'{name}: {error}') from error
            self.length = self.packed.size

    def raw(self, at, size):
        """The archive's own bytes, still encrypted."""
        if not self.packed:
            return _exact(self.package.file, self.position + at, size)
        try:
            return self.packed.read(at, size)
        except Damaged as error:
            raise Trouble('damaged', f'{self.name}: {error}') from error

    def close(self):
        if self.packed:
            self.packed.close()

    def key(self):
        if self._key is None:
            rights = self.head[0x230:0x240]
            if any(rights):
                self._key = self.package.title_key(rights, self.generation)
            else:
                area = ('application', 'ocean', 'system')[min(self.head[0x207], 2)]
                self._key = aes.ecb(self.package.keys.numbered('key_area_key_' + area, self.generation),
                                    self.head[0x320:0x330])
        return self._key

    def sections(self):
        found = []
        for i in range(4):
            start, end = struct.unpack_from('<II', self.head, 0x240 + 16 * i)
            if end > start:
                info = self.head[0x400 + UNIT * i:0x600 + UNIT * i]
                if hashlib.sha256(info).digest() != self.head[0x280 + 32 * i:0x2A0 + 32 * i]:
                    raise Trouble('damaged', f'{self.name}: section header')
                found.append(Section(self, info, start * UNIT, (end - start) * UNIT))
        return found

    def code(self):
        return self._one(lambda s: not s.is_data)

    def data(self):
        return self._one(lambda s: s.is_data)

    def data_is_patch(self):
        """Whether this is an update: its data only makes sense on top of the base game's."""
        return self.data().is_patch

    def _one(self, wanted):
        """The first matching section: an archive's code comes before its logo, the other package of files."""
        for section in self.sections():
            if wanted(section):
                return section
        raise Trouble('no_program', self.name)


class Section:
    def __init__(self, archive, info, start, size):
        self.archive, self.info, self.start, self.size = archive, info, start, size
        self.is_data, self.encryption = info[2] == 0, info[4]
        if self.encryption not in (PLAIN, COUNTER, COUNTER_PATCH):
            raise Trouble('damaged', f'{archive.name}: encryption {self.encryption}')
        self.prefix = info[0x140:0x148][::-1]
        self._cipher = None

    @property
    def is_patch(self):
        return self.encryption == COUNTER_PATCH

    def read(self, offset, size, prefix=None):
        """size bytes at offset of the section, decrypted; prefix replaces the counter's first half."""
        if offset < 0 or offset + size > self.size:
            raise Trouble('damaged', f'{self.archive.name}: read past a section')
        skip = offset % 16
        at = self.start + offset - skip
        raw = self.archive.raw(at, skip + size)
        if self.encryption != PLAIN:
            if self._cipher is None:
                self._cipher = aes.Counter(self.archive.key())
            raw = self._cipher.decrypt(prefix or self.prefix, at, raw)
        return raw[skip:]


def _hashed(read, offset, size, block, hashes, what):
    """Yield the blocks of read's bytes offset..offset+size, each checked against its hash in hashes.

    A last block shorter than block is hashed as it is in a package of files and filled with zeros in game data; both are
    accepted, as the two cannot be confused."""
    for i, at in enumerate(range(0, size, block)):
        data = read(offset + at, min(block, size - at))
        want = hashes[32 * i:32 * i + 32]
        if hashlib.sha256(data).digest() != want and \
                (len(data) == block or hashlib.sha256(data.ljust(block, b'\0')).digest() != want):
            raise Trouble('damaged', what)
        yield data


def code_files(archive):
    """[(name, bytes)] of the archive's code, every block checked."""
    section = archive.code()
    master, block, _, table_at, table_size, body_at, body_size = struct.unpack_from('<32sIIQQQQ', section.info, 8)
    table = section.read(table_at, table_size)
    if hashlib.sha256(table).digest() != master or not block:
        raise Trouble('damaged', f'{archive.name}: code')
    body = b''.join(_hashed(section.read, body_at, body_size, block, table, f'{archive.name}: code'))
    magic, count, names_size = struct.unpack_from('<4sII', body)
    if magic != b'PFS0':
        raise Trouble('damaged', f'{archive.name}: code')
    names_at = 16 + 24 * count
    files_at, files = names_at + names_size, []
    for i in range(count):
        offset, size, name = struct.unpack_from('<QQI', body, 16 + 24 * i)
        name = body[names_at + name:files_at].split(b'\0', 1)[0].decode('ascii')
        files.append((name, body[files_at + offset:files_at + offset + size]))
    return files


class _Table:
    """One of an update's lookup tables: entries sorted by position, for finding the one that covers a position."""

    def __init__(self, section, place, layout):
        offset, size = place
        raw = section.read(offset, size)
        pages, self.end = struct.unpack_from('<4xIQ', raw)
        self.rows = []
        for page in range(1, pages + 1):
            count = struct.unpack_from('<4xI', raw, page * TABLE_NODE)[0]
            first = page * TABLE_NODE + 16
            self.rows += layout.iter_unpack(raw[first:first + count * layout.size])
        self.starts = [row[0] for row in self.rows]
        if not self.rows or self.starts != sorted(self.starts):
            raise Trouble('damaged', 'update table')

    def pieces(self, position, size):
        """(row, position, size) for each row that position..position+size touches."""
        i, end = bisect.bisect_right(self.starts, position) - 1, position + size
        if i < 0 or end > self.end:
            raise Trouble('damaged', 'read past the update table')
        while position < end:
            stop = min(self.starts[i + 1] if i + 1 < len(self.starts) else self.end, end)
            yield self.rows[i], position, stop - position
            position, i = stop, i + 1


class Merged:
    """The game data of the base game with the update applied. With update None, the base game's alone; with base None,
    only what the update itself holds: its index, its checksums and the files that are new in it."""

    def __init__(self, base, update=None):
        self.base = base.data() if base else None
        self.patch = update.data() if update else None
        self.moves = self.counters = None
        if self.patch:
            if not self.patch.is_patch:
                raise Trouble('no_program', 'the update holds no update data')
            moves = struct.unpack_from('<QQ', self.patch.info, 0x100)
            counters = struct.unpack_from('<QQ', self.patch.info, 0x120)
            self.moves = _Table(self.patch, moves, struct.Struct('<QQI'))        # position, source, from the update?
            self.counters = _Table(self.patch, counters, struct.Struct('<QII'))  # position, unused, counter part
        elif not self.base or self.base.is_patch:
            raise Trouble('no_program', 'an update without its base game')
        info = (self.patch or self.base).info
        magic, _, self.master_size, _ = struct.unpack_from('<4sIII', info, 8)
        if magic != b'IVFC':
            raise Trouble('damaged', 'game data header')
        self.levels = [struct.unpack_from('<QQI', info, 0x18 + 24 * i) for i in range(6)]   # position, size, log2 block
        self.master = info[0xC8:0xE8]
        self.size = self.levels[5][1]

    def read(self, position, size):
        if not self.moves:
            return self.base.read(position, size)
        out = []
        for (start, source, from_update), at, length in self.moves.pieces(position, size):
            at += source - start
            if not from_update and not self.base:
                raise Trouble('no_program', 'this part of the game data is in the base game')
            out.append(self._patch_bytes(at, length) if from_update else self.base.read(at, length))
        return b''.join(out)

    def _patch_bytes(self, position, size):
        return b''.join(self.patch.read(at, length, self.patch.prefix[:4] + struct.pack('>I', row[2]))
                        for row, at, length in self.counters.pieces(position, size))

    def _hashes(self):
        """The hashes of the game data. Each level of hashes is checked by the one above it."""
        hashes = self.read(self.levels[0][0], self.levels[0][1])
        if hashlib.sha256(hashes.ljust(self.master_size, b'\0')[:max(self.master_size, len(hashes))]).digest() \
                != self.master:
            raise Trouble('damaged', 'game data hashes')
        for position, size, bits in self.levels[1:5]:
            hashes = b''.join(self._checked(position, size, 1 << bits, hashes))
        return hashes

    def file(self, wanted):
        """(path, bytes) of the first file whose path wanted(path) likes, or None. Checked like the whole, except for the
        blocks it shares with a file of a base game that is not here."""
        start, limit, bits = self.levels[5]
        files = files_of(lambda at, size: self.read(start + at, size), limit)
        path = next((name for name in sorted(files) if wanted(name)), None)
        if path is None:
            return None
        hashes, (at, size), block = self._hashes(), files[path], 1 << bits
        for first in range(at // block * block, at + size, block):
            try:
                data = self.read(start + first, min(block, limit - first))
            except Trouble:
                if self.base:
                    raise
                continue
            if hashlib.sha256(data.ljust(block, b'\0')).digest() != hashes[32 * (first // block):][:32]:
                raise Trouble('damaged', path)
        return path, self.read(start + at, size)

    def data(self, progress=None):
        """Yield the finished game data (romfs.bin) in order, every block checked."""
        hashes = self._hashes()
        position, size, bits = self.levels[5]
        done = 0
        for block in self._checked(position, size, 1 << bits, hashes):
            yield block
            done += len(block)
            if progress:
                progress(done, size)

    def _checked(self, position, size, block, hashes):
        """The level's bytes, BLOCK at a time, every hash block checked."""
        step = max(BLOCK // block, 1) * block
        for at in range(0, size, step):
            data = self.read(position + at, min(step, size - at))
            view, first = memoryview(data), 32 * (at // block)
            for i, start in enumerate(range(0, len(data), block)):
                piece = view[start:start + block]
                digest = hashlib.sha256(piece)
                if len(piece) < block:
                    digest.update(bytes(block - len(piece)))
                if digest.digest() != hashes[first + 32 * i:first + 32 * i + 32]:
                    raise Trouble('damaged', f'game data at {at + start}')
            yield data


def files_of(read, limit):
    """{path: (offset, size)} of a RomFS image, offsets from the image's start. read(offset, size) gives its bytes."""
    head = struct.unpack('<10Q', read(0, 0x50))
    if head[0] != 0x50 or any(at + size > limit for at, size in zip(head[1:9:2], head[2:9:2])):
        raise Trouble('damaged', 'game data index')
    folders, table, body = read(head[3], head[4]), read(head[7], head[8]), head[9]
    none, found = 0xFFFFFFFF, {}
    waiting, seen = [(0, '')], set()        # a damaged index could point back at itself
    try:
        while waiting:
            at, path = waiting.pop()
            if at in seen:
                raise Trouble('damaged', 'game data index')
            seen.add(at)
            _, beside, child, file, _, length = struct.unpack_from('<6I', folders, at)
            if at:
                path += folders[at + 24:at + 24 + length].decode('utf-8') + '/'
                if beside != none:
                    waiting.append((beside, path[:-1].rpartition('/')[0] + '/' if '/' in path[:-1] else ''))
            if child != none:
                waiting.append((child, path))
            while file != none:
                _, after, offset, size, _, length = struct.unpack_from('<IIQQII', table, file)
                name = path + table[file + 32:file + 32 + length].decode('utf-8')
                if name in found or body + offset + size > limit:
                    raise Trouble('damaged', 'game data index')
                found[name] = (body + offset, size)
                file = after
    except (struct.error, UnicodeDecodeError):
        raise Trouble('damaged', 'game data index') from None
    return found


def title_info(package, title, language='AmericanEnglish'):
    """{'version', 'cover'} from a package's control archive: the version as the console shows it and the JPEG cover."""
    for archive in package.archives():
        if archive.content == CONTROL and archive.title in (title, title + 0x800):
            section = archive.data()
            start = struct.unpack_from('<Q', section.info, 0x18 + 24 * 5)[0]
            files = files_of(lambda at, size: section.read(start + at, size), section.size - start)
            get = lambda name: section.read(start + files[name][0], files[name][1])
            covers = [f'icon_{language}.dat', 'icon_AmericanEnglish.dat', *sorted(n for n in files if n.startswith('icon_'))]
            cover = next((get(name) for name in covers if name in files), None)
            version = get('control.nacp')[0x3060:0x3070].split(b'\0')[0].decode('ascii', 'replace') \
                if 'control.nacp' in files else ''
            return {'version': version, 'cover': cover}
    return {'version': '', 'cover': None}
