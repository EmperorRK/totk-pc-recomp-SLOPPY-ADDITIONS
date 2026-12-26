"""AES for the game file reader, through the OpenSSL library Python itself ships for its ssl module.

Windows' Python has it as libcrypto-3.dll beside python.exe. Elsewhere the library may be linked into Python or belong to
the system. Without either, Linux itself decrypts (its AF_ALG sockets). Unavailable says that nothing was found. Decryption only: the reader never writes an encrypted file.
"""
import ctypes
import ctypes.util
import socket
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
        self.ctx = None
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


class _Kernel:
    """The same through the Linux kernel, for a Python that hides its OpenSSL on a system without one."""
    STEP = 1 << 16       # a socket takes about this much in one message

    def __init__(self, kind, key):
        self.kind, self.socket = kind, None
        try:
            self.socket = socket.socket(socket.AF_ALG, socket.SOCK_SEQPACKET)
            self.socket.bind(('skcipher', f'{kind}(aes)'))
            self.socket.setsockopt(socket.SOL_ALG, socket.ALG_SET_KEY, key)
        except (AttributeError, OSError) as error:
            self.close()
            raise Unavailable('no OpenSSL library and no kernel ciphers') from error

    def run(self, data, iv=None):
        out = []
        for at in range(0, len(data), self.STEP):
            piece = data[at:at + self.STEP]
            start = iv
            if self.kind == 'ctr':
                start = ((int.from_bytes(iv, 'big') + at // 16) % (1 << 128)).to_bytes(16, 'big')
            elif at and self.kind == 'xts':
                raise ValueError('sector too large')
            stream, _ = self.socket.accept()
            with stream:
                more = {'iv': start} if start else {}
                stream.sendmsg_afalg([piece], op=socket.ALG_OP_DECRYPT, **more)
                left = len(piece)
                while left:
                    got = stream.recv(left)
                    if not got:
                        raise ValueError('the kernel could not decrypt')
                    out.append(got)
                    left -= len(got)
        return b''.join(out)

    def close(self):
        if self.socket:
            self.socket.close()
            self.socket = None

    __del__ = close


def _cipher(kind, key):
    try:
        return _Cipher(kind, key)
    except Unavailable:
        return _Kernel(kind, key)


def ecb(key, data):
    return _cipher('ecb', key).run(data)


def xts(key, data, first_sector, sector_size):
    """Sectors numbered as Nintendo does: the sector number is a big-endian 16-byte tweak."""
    cipher = _cipher('xts', key)
    return b''.join(cipher.run(data[at:at + sector_size], (first_sector + at // sector_size).to_bytes(16, 'big'))
                    for at in range(0, len(data), sector_size))


class Counter:
    """AES-CTR at any position of a file whose counter is an 8-byte prefix and the 16-byte block number."""

    def __init__(self, key):
        self.cipher = _cipher('ctr', key)

    def decrypt(self, prefix, position, data):
        """data, read at position (a multiple of 16)."""
        if position % 16:
            raise ValueError('position inside a block')
        return self.cipher.run(data, prefix + (position // 16).to_bytes(8, 'big')) if data else b''
