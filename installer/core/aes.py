"""AES for the game file reader, through the OpenSSL library Python itself ships for its ssl module.

Windows' Python has it as libcrypto-3.dll beside python.exe. Elsewhere the library may be linked into Python or belong to
the system; Unavailable says that none was found. Decryption only: the reader never writes an encrypted file.
"""
import ctypes
import ctypes.util
import sys
from pathlib import Path


class Unavailable(Exception):
    """No usable OpenSSL library."""


_lib = None
_NEEDED = ('EVP_CIPHER_CTX_new', 'EVP_CIPHER_CTX_free', 'EVP_CIPHER_CTX_set_padding', 'EVP_DecryptInit_ex',
           'EVP_DecryptUpdate', 'EVP_aes_128_ecb', 'EVP_aes_128_ctr', 'EVP_aes_128_xts')


def _candidates():
    for base in {Path(sys.executable).resolve().parent, Path(sys.base_prefix)}:
        for folder in (base, base / 'DLLs'):
            yield from sorted(folder.glob('libcrypto-3*.dll'))
    yield None   # the symbols of the running program
    found = ctypes.util.find_library('crypto')
    if found:
        yield found


def _library():
    global _lib
    if _lib is not None:
        return _lib
    for name in _candidates():
        try:
            lib = ctypes.CDLL(str(name) if name else None)
            for symbol in _NEEDED:
                getattr(lib, symbol)
        except (OSError, AttributeError, TypeError):
            continue
        pointer, number, data = ctypes.c_void_p, ctypes.c_int, ctypes.c_char_p
        for symbol in ('EVP_CIPHER_CTX_new', 'EVP_aes_128_ecb', 'EVP_aes_128_ctr', 'EVP_aes_128_xts'):
            getattr(lib, symbol).restype = pointer
            getattr(lib, symbol).argtypes = ()
        lib.EVP_CIPHER_CTX_free.argtypes = (pointer,)
        lib.EVP_CIPHER_CTX_free.restype = None
        lib.EVP_CIPHER_CTX_set_padding.argtypes = (pointer, number)
        lib.EVP_DecryptInit_ex.argtypes = (pointer, pointer, pointer, data, data)
        lib.EVP_DecryptUpdate.argtypes = (pointer, data, ctypes.POINTER(number), data, number)
        _lib = lib
        return lib
    raise Unavailable('no OpenSSL library found')


class _Cipher:
    def __init__(self, kind, key):
        self.lib = _library()
        self.ctx = self.lib.EVP_CIPHER_CTX_new()
        self.kind = getattr(self.lib, 'EVP_aes_128_' + kind)()
        self.key = key
        if not self.ctx:
            raise MemoryError('OpenSSL gave no cipher')

    def run(self, data, iv=None):
        # The key goes in again with each start value: OpenSSL allows a new one only at an init
        if self.lib.EVP_DecryptInit_ex(self.ctx, self.kind, None, self.key, iv) != 1:
            raise ValueError('OpenSSL refused the key')
        self.lib.EVP_CIPHER_CTX_set_padding(self.ctx, 0)
        out, size = ctypes.create_string_buffer(len(data) + 16), ctypes.c_int()
        if self.lib.EVP_DecryptUpdate(self.ctx, out, ctypes.byref(size), data, len(data)) != 1 or size.value != len(data):
            raise ValueError('OpenSSL could not decrypt')
        return ctypes.string_at(out, len(data))

    def __del__(self):
        if getattr(self, 'ctx', None):
            self.lib.EVP_CIPHER_CTX_free(self.ctx)
            self.ctx = None


def ecb(key, data):
    return _Cipher('ecb', key).run(data)


def xts(key, data, first_sector, sector_size):
    """Sectors numbered as Nintendo does: the sector number is a big-endian 16-byte tweak."""
    cipher = _Cipher('xts', key)
    return b''.join(cipher.run(data[at:at + sector_size], (first_sector + at // sector_size).to_bytes(16, 'big'))
                    for at in range(0, len(data), sector_size))


class Counter:
    """AES-CTR at any position of a file whose counter is an 8-byte prefix and the 16-byte block number."""

    def __init__(self, key):
        self.cipher = _Cipher('ctr', key)

    def decrypt(self, prefix, position, data):
        """data, read at position (a multiple of 16)."""
        if position % 16:
            raise ValueError('position inside a block')
        return self.cipher.run(data, prefix + (position // 16).to_bytes(8, 'big')) if data else b''
