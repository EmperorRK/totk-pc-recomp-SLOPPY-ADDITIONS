"""Small files in the game's formats, written and read here without the tools' code, for tests that need a RomFS and no game.

Every write_* has a read_* that gives back what went in. The readers also work on what a tool made of the file, and note
in a string of the bytes they do not explain, so a test sees a change anywhere."""
import io
import struct
import zlib

from fontTools.fontBuilder import FontBuilder
from fontTools.pens.recordingPen import RecordingPen
from fontTools.pens.t2CharStringPen import T2CharStringPen
from fontTools.ttLib import TTFont


def get(data, at, form):
    values = struct.unpack_from('<' + form, data, at)
    return values if len(values) > 1 else values[0]


class Out(bytearray):
    """Bytes under construction."""
    def add(self, form, *values):
        self.extend(struct.pack('<' + form, *values))
        return self

    def put(self, at, form, *values):
        struct.pack_into('<' + form, self, at, *values)

    def __add__(self, more):
        return Out(super().__add__(more))

    def even(self, step):
        self.extend(bytes(-len(self) % step))
        return len(self)


def c_text(data, at):
    return bytes(data[at:data.index(0, at)]).decode()


def utf16(data, at):
    end = at
    while data[end:end + 2] != b'\0\0':
        end += 2
    return bytes(data[at:end]).decode('utf-16-le')


# ---- SARC: an archive. Nodes stand in the order of the names' hashes, the members in their own.
SARC_STEP = 0x80   # members start at multiples of this


def name_hash(name):
    h = 0
    for c in name.encode():
        h = (h * 0x65 + c) & 0xffffffff
    return h


def write_sarc(members):
    names, name_at, body, span = Out(), {}, Out(), {}
    for name, data in members.items():
        span[name] = body.even(SARC_STEP), len(body) + len(data)
        body += data
    order = sorted(members, key=name_hash)
    for name in order:
        name_at[name] = names.even(4) // 4
        names += name.encode() + b'\0'
    names.even(4)
    out = Out(b'SARC').add('HHIIHH', 0x14, 0xFEFF, 0, 0, 0x100, 0)
    out += b'SFAT'
    out.add('HHI', 12, len(order), 0x65)
    for name in order:
        out.add('4I', name_hash(name), 0x01000000 | name_at[name], *span[name])
    out += b'SFNT'
    out.add('HH', 8, 0)
    out += names
    start = out.even(SARC_STEP)
    out += body
    out.put(8, 'II', len(out), start)
    return bytes(out)


def read_sarc(data):
    count, size, start = get(data, 0x1a, 'H'), *get(data, 8, 'II')
    assert data[:4] == b'SARC' and data[0x14:0x18] == b'SFAT' and size == len(data)
    names, out = 0x20 + 16 * count + 8, []
    for i in range(count):
        attribute, first, end = get(data, 0x24 + 16 * i, '3I')
        assert first % SARC_STEP == 0, 'a member lost its alignment'
        out.append((first, c_text(data, names + 4 * (attribute & 0xffffff)), data[start + first:start + end]))
    return {name: body for _, name, body in sorted(out)}


# ---- FLAN: which frame shows a pane. Each pane here has two keys, hidden at one frame and shown at a later one.
def write_flan(panes):
    head = Out(b'pai1').add('IHBxHHI', 0, 0, 0, 0, len(panes), 0x14)
    head += bytes(4 * len(panes))
    for i, (name, keys) in enumerate(panes.items()):
        head.put(0x14 + 4 * i, 'I', len(head))
        head += name.encode().ljust(28, b'\0')
        head.add('BBHI', 1, 0, 0, 36)
        head += b'FLVI'
        head.add('BBHI', 1, 0, 0, 12).add('BBBBHHI', 0, 0, 1, 0, len(keys), 0, 12)
        for frame, value in keys:
            head.add('fHH', frame, value, 0)
    head.put(4, 'I', len(head))
    return bytes(Out(b'FLAN').add('HHIIHH', 0xFEFF, 0x14, 0x08000000, 0x14 + len(head), 1, 0) + head)


def read_flan(data):
    out = {}
    for i in range(get(data, 0x14 + 0x0e, 'H')):
        at = 0x14 + get(data, 0x14 + 0x14 + 4 * i, 'I')
        out[c_text(data, at)] = [get(data, at + 60 + 8 * k, 'fH') for k in range(get(data, at + 52, 'H'))]
    return out


# ---- FLYT: a layout. A pane is a dict of what the tools look at: kind, origin, xy, z, turn, scale, and for a text pane
# text and align, for a picture its texture. Each picture has a material of its own.
PLACE = {'origin': (0x09, 'B'), 'xy': (0x2c, '2f'), 'z': (0x34, 'f'), 'turn': (0x38, '3f'), 'scale': (0x44, '2f')}
FIRST_TEXTURE = 0x2c   # of a material


def write_flyt(panes):
    pictures = {name: p['texture'] for name, p in panes.items() if p['kind'] == 'pic1'}
    textures = sorted(set(pictures.values()))
    sections = []
    for name, p in panes.items():
        s = Out(p['kind'].encode()) + bytes(0x7c)
        s[0x0c:0x0c + len(name)] = name.encode()
        for field, (at, form) in PLACE.items():
            v = p[field]
            s.put(at, form, *(v if isinstance(v, tuple) else (v,)))
        if 'text' in p:
            s[0x5c] = p['align']
            s.put(0x56, 'H', 2 * len(p['text']) + 2)
            s.put(0x64, 'I', len(s))
            s += p['text'].encode('utf-16-le') + b'\0\0'
        elif name in pictures:
            s.put(0x64, 'H', list(pictures).index(name))
        sections.append(s)
    if pictures:
        materials, names = Out(b'mat1').add('IHH', 0, len(pictures), 0) + bytes(4 * len(pictures)), Out(b'txl1').add('IHH', 0, len(textures), 0) + bytes(4 * len(textures))
        for i, texture in enumerate(pictures.values()):
            materials.put(12 + 4 * i, 'I', len(materials))
            materials += f'Material{i}'.encode().ljust(FIRST_TEXTURE, b'\0')
            materials.add('HH', textures.index(texture), 0)
        for i, texture in enumerate(textures):
            names.put(12 + 4 * i, 'I', len(names) - 12)
            names += texture.encode() + b'\0'
        sections += [materials, names]
    body = Out()
    for s in sections:
        s.even(4)
        s.put(4, 'I', len(s))
        body += s
    return bytes(Out(b'FLYT').add('HHIIHH', 0xFEFF, 0x14, 0x08000000, 0x14 + len(body), len(sections), 0) + body)


def read_flyt(data):
    """(the panes, the file with a 0 for every byte they come from)"""
    rest, at, panes, first, textures = Out(data), 0x14, {}, [], []

    def take(where, form):
        value = get(data, where, form)
        rest.put(where, f'{struct.calcsize("<" + form)}x')
        return value
    while at < len(data):
        kind, size = data[at:at + 4].decode(), get(data, at + 4, 'I')
        if kind == 'mat1':
            first = [take(at + get(data, at + 12 + 4 * i, 'I') + FIRST_TEXTURE, 'H') for i in range(get(data, at + 8, 'H'))]
        elif kind == 'txl1':
            textures = [c_text(data, at + 12 + get(data, at + 12 + 4 * i, 'I')) for i in range(get(data, at + 8, 'H'))]
        else:
            p = panes[c_text(data, at + 0x0c)] = {'kind': kind, **{field: take(at + where, form) for field, (where, form) in PLACE.items()}}
            if kind == 'txt1':
                p['align'], p['text'] = take(at + 0x5c, 'B'), utf16(data, at + get(data, at + 0x64, 'I'))
                assert get(data, at + 0x56, 'H') == 2 * len(p['text']) + 2
                take(at + get(data, at + 0x64, 'I'), f'{2 * len(p["text"])}s')
            elif kind == 'pic1':
                p['texture'] = get(data, at + 0x64, 'H')
        at += size
    for p in panes.values():
        if 'texture' in p:
            p['texture'] = textures[first[p['texture']]]
    return panes, bytes(rest)


# ---- BNTX: textures, name -> (format, size, the image as it lies in memory). Square, without smaller mips.
R8_UNORM, BC1 = 0x201, 0x1a01
IMAGE = 16384   # bytes of an R8 square of up to 128 lines: two GOBs wide and one block of 16 GOBs high


def write_bntx(textures):
    out = Out(b'BNTX') + bytes(0x1c) + b'NX  '
    out.add('IQI', len(textures), 0x38, 0)
    out += bytes(8 * len(textures))
    for i, (name, (form, size, image)) in enumerate(textures.items()):
        info = out.even(8)
        out.put(0x38 + 8 * i, 'Q', info)
        out += b'BRTI' + bytes(0x7c)
        out.put(info + 0x16, 'H', 1)
        out.put(info + 0x1c, 'I', form)
        out.put(info + 0x24, 'II', size, size)
        out.put(info + 0x34, 'I', 4)   # blocks of 1 << 4 GOBs
        out.put(info + 0x50, 'I', len(image))
        out.put(info + 0x60, 'Q', len(out))
        out.add('H', len(name))
        out += name.encode() + b'\0'
        out.put(info + 0x70, 'Q', out.even(8))
        out.add('Q', len(out) + 8 + -(len(out) + 8) % 0x200)
        out.even(0x200)
        out += image
    return bytes(out)


def read_bntx(data):
    """(the textures, the file with a 0 for every byte of an image)"""
    rest, out = Out(data), {}
    count, table = get(data, 0x24, 'IQ')
    for i in range(count):
        info = get(data, table + 8 * i, 'Q')
        name, image, size = get(data, info + 0x60, 'Q'), get(data, get(data, info + 0x70, 'Q'), 'Q'), get(data, info + 0x50, 'I')
        out[c_text(data, name + 2)] = get(data, info + 0x1c, 'I'), get(data, info + 0x24, 'I'), data[image:image + size]
        rest[image:image + size] = bytes(size)
    return out, bytes(rest)


def pixels(image, size):
    """An R8 image row by row. The Switch keeps it in GOBs of 64 by 8 pixels, here in blocks of 16 GOBs above each other."""
    across, out = (size + 63) // 64, bytearray()
    for y in range(size):
        for x in range(size):
            gob = (y // 128 * across + x // 64) * 16 + y // 8 % 16
            out.append(image[512 * gob + x % 64 // 32 * 256 + y % 8 // 2 * 64 + x % 32 // 16 * 32 + y % 2 * 16 + x % 16])
    return bytes(out)


# ---- MSBT: texts by label. The labels lie in groups, whichever way.
def write_msbt(texts):
    groups = [[(i, label) for i, label in enumerate(texts) if i % 3 == g] for g in range(3)]
    labels, body = Out().add('I', len(groups)) + bytes(8 * len(groups)), Out().add('I', len(texts)) + bytes(4 * len(texts))
    for g, group in enumerate(groups):
        labels.put(4 + 8 * g, 'II', len(group), len(labels))
        for i, label in group:
            labels.add('B', len(label))
            labels += label.encode()
            labels.add('I', i)
    for i, text in enumerate(texts.values()):
        body.put(4 + 4 * i, 'I', len(body))
        body += text.encode('utf-16-le') + b'\0\0'
    out = Out(b'MsgStdBn').add('HHBBHHI', 0xFEFF, 0, 1, 3, 2, 0, 0) + bytes(10)
    for magic, section in (b'LBL1', labels), (b'TXT2', body):
        out += magic
        out.add('IQ', len(section), 0)
        out += section
        out.even(16)
    out.put(0x12, 'I', len(out))
    return bytes(out)


def read_msbt(data):
    at, where, out = 0x20, {}, {}
    while at < len(data):
        where[data[at:at + 4]] = at + 16
        at = at + 16 + get(data, at + 4, 'I')
        at += -at % 16
    labels, texts = where[b'LBL1'], where[b'TXT2']
    for g in range(get(data, labels, 'I')):
        count, at = get(data, labels + 4 + 8 * g, 'II')
        at += labels
        for _ in range(count):
            end = at + 1 + data[at]
            out[get(data, end, 'I')] = data[at + 1:end].decode()
            at = end + 4
    return {out[i]: utf16(data, texts + get(data, texts + 4 + 4 * i, 'I')) for i in sorted(out)}


# ---- RESTBL: how much memory each file of the RomFS takes, by the CRC32 of its path without .zs
def write_restbl(sizes):
    rows = sorted((zlib.crc32(path.removesuffix('.zs').encode()), size) for path, size in sizes.items())
    out = Out(b'RESTBL').add('4I', 1, 160, len(rows), 0)
    for row in rows:
        out.add('II', *row)
    return bytes(out)


def read_restbl(data):
    return dict(get(data, 22 + 8 * i, 'II') for i in range(get(data, 14, 'I')))


# ---- bfotf: an OpenType font whose words are XORed with a key, which the first word gives away
FIRST_WORD = 0x18029a7f


def with_key(data, key):
    n = len(data)
    return (int.from_bytes(data) ^ int.from_bytes((key.to_bytes(4, 'little') * (n // 4 + 1))[:n])).to_bytes(n)


def write_bfotf(font, key):
    return with_key(FIRST_WORD.to_bytes(4, 'little') + len(font).to_bytes(4, 'big') + font, key)


def read_bfotf(data):
    """(the font, its key)"""
    key = get(data, 0, 'I') ^ FIRST_WORD
    plain = with_key(data, key)
    assert int.from_bytes(plain[4:8], 'big') == len(data) - 8
    return plain[8:], key


def write_font(name, glyphs):
    """An OpenType font of 1000 units: code point -> (advance, boxes). A box is x0, y0, x1, y1; all after the first are holes."""
    def outline(advance, boxes):
        pen = T2CharStringPen(advance, None)
        for i, (x0, y0, x1, y1) in enumerate(boxes):
            corners = [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]
            first, *others = corners[::-1] if i else corners
            pen.moveTo(first)
            for corner in others:
                pen.lineTo(corner)
            pen.closePath()
        return pen.getCharString()
    called = {'.notdef': (500, [(50, 0, 450, 700)]), **{f'uni{cp:04X}': g for cp, g in glyphs.items()}}
    build = FontBuilder(1000, isTTF=False)
    build.setupGlyphOrder(list(called))
    build.setupCharacterMap({cp: f'uni{cp:04X}' for cp in glyphs})
    build.setupCFF(name, {'FullName': name}, {n: outline(*g) for n, g in called.items()}, {})
    build.setupHorizontalMetrics({n: (g[0], 0) for n, g in called.items()})
    build.setupHorizontalHeader(ascent=800, descent=-200)
    build.setupNameTable({'familyName': name, 'styleName': 'Regular'})
    build.setupOS2(sTypoAscender=800, usWinAscent=800, usWinDescent=200)
    build.setupPost()
    file = io.BytesIO()
    build.save(file)
    return file.getvalue()


def read_font(data):
    """code point -> (advance, outline)"""
    font, out = TTFont(io.BytesIO(data)), {}
    for cp, name in font.getBestCmap().items():
        pen = RecordingPen()
        font.getGlyphSet()[name].draw(pen)
        out[cp] = font['hmtx'][name][0], pen.value
    return out


def contours(glyph):
    return sum(step == 'moveTo' for step, _ in glyph[1])
