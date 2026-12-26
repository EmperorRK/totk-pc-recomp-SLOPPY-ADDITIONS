"""Compressed content archives (.ncz, in .nsz and .xcz files), read as if they had never been compressed.

Such a file holds the archive's first 0x4000 bytes as they were, a table of its sections with the key and counter of each,
and the rest decrypted and compressed with zstd: in blocks that can be read one by one, or as one long stream. A stream only
reads forwards, so what was unpacked of it goes to a temporary file that ends with the program.

Reading encrypts the bytes again. They are then those of the plain archive, and everything that reads one works unchanged.
"""
import collections
import struct
import tempfile

from . import aes

PLAIN_START = 0x4000
STEP = 1 << 20
KEPT = 8                # unpacked blocks held for the next read
ENCRYPTED = (3, 4)      # a section's kind when it is encrypted with a counter


class Damaged(Exception):
    """The compressed data is not whole."""


class Packed:
    def __init__(self, read, size, folder=None):
        """read(position, size) gives the file's bytes. folder: where a temporary file may go, else the system's place."""
        self._raw, self._size, self._folder = read, size, folder
        magic, count = struct.unpack('<8sQ', read(PLAIN_START, 16))
        if magic != b'NCZSECTN' or not 0 < count < 0x10000:
            raise Damaged('section table')
        table = read(PLAIN_START + 16, count * 64)
        self._sections, self._ciphers = [], {}
        for start, length, kind, _, key, counter in struct.iter_unpack('<QQQQ16s16s', table):
            if kind in ENCRYPTED:
                self._sections.append((start, start + length, key, counter[:8]))
        self.size = max(start + length for start, length, *_ in struct.iter_unpack('<QQQQ32x', table))
        body = PLAIN_START + 16 + len(table)
        head = read(body, min(24, size - body))
        self.stream = head[:8] != b'NCZBLOCK'
        if self.stream:
            self._next, self._have, self._spool, self._unpacker = body, 0, None, None
            return
        bits, blocks, total = struct.unpack_from('<BIQ', head, 11)
        sizes = struct.unpack(f'<{blocks}I', read(body + 24, 4 * blocks))
        if not 14 <= bits <= 32 or (total + (1 << bits) - 1) >> bits != blocks:
            raise Damaged('block table')
        self._bits, self._total, self._blocks, at = bits, total, [], body + 24 + 4 * blocks
        for length in sizes:
            self._blocks.append((at, length))
            at += length
        self._kept = collections.OrderedDict()

    def read(self, position, size):
        """The plain archive's bytes."""
        front = self._raw(position, min(size, PLAIN_START - position)) if position < PLAIN_START else b''
        position, size = position + len(front), size - len(front)
        if not size:
            return front
        unpacked = self._stream if self.stream else self._in_blocks
        data = bytearray(unpacked(position - PLAIN_START, size))
        if len(data) != size:
            raise Damaged('ends early')
        for start, end, key, counter in self._sections:
            first, last = max(start, position), min(end, position + size)
            if first < last:
                skip = first % 16           # the counter steps every 16 bytes
                cipher = self._ciphers.setdefault(key, None) or aes.Counter(key)
                self._ciphers[key] = cipher
                piece = bytes(skip) + data[first - position:last - position]
                data[first - position:last - position] = cipher.decrypt(counter, first - skip, piece)[skip:]
        return front + bytes(data)

    def _in_blocks(self, position, size):
        out, last = [], (position + size - 1) >> self._bits
        for number in range(position >> self._bits, last + 1):
            start = number << self._bits
            out.append(self._block(number)[max(position - start, 0):position + size - start])
        return b''.join(out)

    def _block(self, number):
        if number in self._kept:
            self._kept.move_to_end(number)
            return self._kept[number]
        if number >= len(self._blocks):
            raise Damaged('ends early')
        from compression import zstd
        place, length = self._blocks[number]
        want = min(1 << self._bits, self._total - (number << self._bits))
        data = self._raw(place, length)
        if length < want:               # a block that would not get smaller is stored as it is
            try:
                data = zstd.decompress(data)
            except zstd.ZstdError as error:
                raise Damaged(f'block {number}') from error
        if len(data) != want:
            raise Damaged(f'block {number}')
        self._kept[number] = data
        if len(self._kept) > KEPT:
            self._kept.popitem(last=False)
        return data

    def _stream(self, position, size):
        from compression import zstd
        if self._spool is None:
            self._spool = tempfile.TemporaryFile(dir=self._folder)
            self._unpacker = zstd.ZstdDecompressor(options={zstd.DecompressionParameter.window_log_max: 31})
        while self._have < position + size:
            if self._unpacker.eof:
                raise Damaged('ends early')
            data = b''
            if self._unpacker.needs_input:
                if self._next >= self._size:
                    raise Damaged('ends early')
                data = self._raw(self._next, min(STEP, self._size - self._next))
                self._next += len(data)
            try:
                plain = self._unpacker.decompress(data, STEP * 4)
            except zstd.ZstdError as error:
                raise Damaged('stream') from error
            self._spool.seek(self._have)
            self._spool.write(plain)
            self._have += len(plain)
        self._spool.seek(position)
        return self._spool.read(size)

    def close(self):
        if self.stream and self._spool:
            self._spool.close()
