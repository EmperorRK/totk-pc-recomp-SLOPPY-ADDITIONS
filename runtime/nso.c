// Reads NSO files and unpacks their segments (nso.h).
#include "nso.h"
#include <string.h>

typedef struct {
    char magic[4];
    uint32_t version, reserved, flags;   // bits 0 to 2: a segment is packed
    struct { uint32_t file_at, at, size, other; } segment[NSO_SEGMENTS];   // other: name offset, name size, size of .bss
    uint8_t build_id[32];
    uint32_t packed_size[NSO_SEGMENTS];
} NsoHeader;
_Static_assert(offsetof(NsoHeader, packed_size) == 0x60, "the header of the file");

const char *nso_open(Nso *nso, const uint8_t *file, size_t length) {
    NsoHeader header;
    if (length < 0x100) return "it is not an NSO";
    memcpy(&header, file, sizeof header);
    if (memcmp(header.magic, "NSO0", 4)) return "it is not an NSO";
    uint64_t end = 0;
    for (int i = 0; i < NSO_SEGMENTS; i++) {
        NsoSegment *s = &nso->segment[i];
        s->at = header.segment[i].at;
        s->size = header.segment[i].size;
        s->packed = header.flags >> i & 1;
        s->stored_size = s->packed ? header.packed_size[i] : s->size;
        if ((uint64_t)header.segment[i].file_at + s->stored_size > length) return "a segment lies outside the file";
        s->stored = file + header.segment[i].file_at;
        if (s->at < end) return "its segments overlap";
        end = (uint64_t)s->at + s->size;
    }
    nso->image_size = (end + header.segment[NSO_DATA].other + 0xfff) & ~0xfffull;
    return NULL;
}

const char *nso_unpack(const NsoSegment *segment, uint8_t *to) {
    if (!segment->packed) memcpy(to, segment->stored, segment->size);
    else if (!lz4_unpack(segment->stored, segment->stored_size, to, segment->size)) return "its packed data is damaged";
    return NULL;
}

// A length of 15 goes on in the bytes that follow, up to the first that is not 255. 0 if the input ends before that.
static int read_length(size_t *length, const uint8_t **in, const uint8_t *end) {
    if (*length < 15) return 1;
    while (*in < end) {
        uint8_t more = *(*in)++;
        *length += more;
        if (more < 255) return 1;
    }
    return 0;
}

// The block format of LZ4: a token with two lengths, new bytes, and the distance back to a match to repeat. The last token has
// no match.
int lz4_unpack(const uint8_t *in, size_t length, uint8_t *to, size_t size) {
    const uint8_t *end = in + length;
    uint8_t *out = to, *out_end = to + size;
    while (in < end) {
        uint8_t token = *in++;
        size_t fresh = token >> 4, repeat = token & 15;
        if (!read_length(&fresh, &in, end) || fresh > (size_t)(end - in) || fresh > (size_t)(out_end - out)) return 0;
        memcpy(out, in, fresh);
        out += fresh, in += fresh;
        if (in == end) break;
        if (end - in < 2) return 0;
        size_t distance = in[0] | in[1] << 8;
        in += 2;
        if (!read_length(&repeat, &in, end)) return 0;
        repeat += 4;
        if (distance == 0 || distance > (size_t)(out - to) || repeat > (size_t)(out_end - out)) return 0;
        if (distance >= 16 && repeat <= 32 && out_end - out >= 32) {   // most of them: copy more than needed
            memcpy(out, out - distance, 16);
            memcpy(out + 16, out + 16 - distance, 16);
            out += repeat;
            continue;
        }
        // A match may reach into what it writes. Then each copy doubles what is there to repeat.
        while (repeat) {
            size_t n = repeat < distance ? repeat : distance;
            memcpy(out, out - distance, n);
            out += n, repeat -= n, distance += n;
        }
    }
    return out == out_end;
}
