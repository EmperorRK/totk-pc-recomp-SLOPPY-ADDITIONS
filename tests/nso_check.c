// runtime/nso.c: unpacking against a decoder that copies byte by byte, with whole, cut and damaged input, and reading a file's
// header. What lies behind the input must not matter, and nothing behind the output may change.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nso.h"

static uint64_t seed = 88172645463325252ull;
static uint32_t below(uint32_t n) {
    seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
    return (uint32_t)((seed >> 20) % n);
}

enum { ROOM = 70000, GUARD = 64 };
static uint8_t in[4 * ROOM], out[ROOM + GUARD], again[ROOM + GUARD], model[ROOM];
static size_t in_length, out_length;

static void put_length(size_t n) {
    if (n < 15) return;
    for (n -= 15; n >= 255; n -= 255) in[in_length++] = 255;
    in[in_length++] = (uint8_t)n;
}

// Packs random tokens and keeps what they unpack to in the model
static void make_block(size_t wanted) {
    in_length = out_length = 0;
    for (;;) {
        size_t fresh = below(8) ? below(14) : below(600), repeat = 4 + (below(6) ? below(40) : below(900));
        int last = out_length + fresh + repeat > wanted;
        if (last) fresh = wanted - out_length;
        if (!last && !out_length && !fresh) fresh = 1;
        size_t distance = 1 + (below(3) ? below(20) : below(65535));
        if (distance > out_length + fresh) distance = 1 + below((uint32_t)(out_length + fresh + !(out_length + fresh)));
        in[in_length++] = (uint8_t)((fresh < 15 ? fresh : 15) << 4 | (last ? 0 : repeat - 4 < 15 ? repeat - 4 : 15));
        put_length(fresh);
        while (fresh--) in[in_length++] = model[out_length++] = (uint8_t)below(256);
        if (last) return;
        in[in_length++] = (uint8_t)distance, in[in_length++] = (uint8_t)(distance >> 8);
        put_length(repeat - 4);
        for (; repeat; repeat--, out_length++) model[out_length] = model[out_length - distance];
    }
}

// The model of the format: 1 if the block gives exactly size bytes
static int slow_unpack(const uint8_t *p, size_t length, uint8_t *to, size_t size) {
    size_t at = 0, n = 0;
#define NEXT (at < length ? p[at++] : (cut = 1, 0))
    for (int cut = 0; at < length;) {
        uint8_t token = NEXT, more;
        size_t fresh = token >> 4, repeat = token & 15;
        if (fresh == 15) do fresh += more = NEXT; while (more == 255);
        while (fresh--) {
            uint8_t b = NEXT;
            if (cut || n == size) return 0;
            to[n++] = b;
        }
        if (at == length && !cut) break;
        size_t distance = NEXT;
        distance |= (size_t)NEXT << 8;
        if (repeat == 15) do repeat += more = NEXT; while (more == 255);
        if (cut || !distance || distance > n) return 0;
        for (repeat += 4; repeat; repeat--, n++) {
            if (n == size) return 0;
            to[n] = to[n - distance];
        }
    }
    return n == size;
}

static int failed;
static void expect(int holds, const char *what) {
    if (!holds && failed++ < 10) printf("  wrong: %s\n", what);
}

static int guarded(const uint8_t *to, size_t size) {
    for (int i = 0; i < GUARD; i++) if (to[size + i] != 0xa5) return 0;
    return 1;
}

static void compare(size_t length, size_t size, const char *what) {
    static uint8_t behind[GUARD];
    memset(out + size, 0xa5, GUARD), memset(again + size, 0xa5, GUARD);
    int right = slow_unpack(in, length, model, size);
    memcpy(behind, in + length, GUARD);
    memset(in + length, 0, GUARD);
    int a = lz4_unpack(in, length, out, size);
    memset(in + length, 0xff, GUARD);
    int b = lz4_unpack(in, length, again, size);
    memcpy(in + length, behind, GUARD);
    expect(a == right && b == right && (!right || (!memcmp(out, model, size) && !memcmp(again, model, size))), what);
    expect(guarded(out, size) && guarded(again, size), "bytes behind the output changed");
}

// Blocks that end too early, at places the random ones seldom hit
static void compare_short(void) {
    static const struct { uint8_t bytes[4], length, size; } block[] = {
        {{0x1f, 'a', 1, 0}, 4, 20},   // the length of the match is missing
        {{0x10, 'a', 1}, 3, 5},       // half of the distance
        {{0x50, 'a', 'b', 'c'}, 4, 5},   // two of the new bytes
    };
    for (int i = 0; i < 3; i++) {
        memcpy(in, block[i].bytes, 4);
        memset(out, 0xa5, ROOM);
        compare(block[i].length, block[i].size, "a short block");
    }
    expect(out[3] == 0xa5 && out[4] == 0xa5, "bytes behind the input were taken");
}

static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

// An NSO with a packed, an unpacked and a packed segment; which: the header field to spoil
static const char *check_file(int which) {
    static uint8_t file[4 * ROOM], text[3000], data[5000], rodata[2000], got[ROOM];
    memset(file, 0, 0x100);
    memcpy(file, which == 1 ? "NSO1" : "NSO0", 4);
    put32(file + 12, 1 | 4);
    size_t end = 0x100;
    const struct { uint32_t at; uint8_t *bytes; uint32_t size; } part[3] = {{0, text, sizeof text}, {0x1000, rodata, sizeof rodata}, {0x2000, data, sizeof data}};
    for (int i = 0; i < 3; i++) {
        uint32_t stored = part[i].size;
        if (i == 1) {
            for (uint32_t k = 0; k < stored; k++) part[i].bytes[k] = (uint8_t)below(256);
            memcpy(file + end, part[i].bytes, stored);
        } else {
            make_block(part[i].size);
            memcpy(part[i].bytes, model, part[i].size);
            memcpy(file + end, in, stored = (uint32_t)in_length);
        }
        put32(file + 16 + 16 * i, (uint32_t)end);
        put32(file + 20 + 16 * i, part[i].at);
        put32(file + 24 + 16 * i, part[i].size);
        put32(file + 28 + 16 * i, i == 2 ? 0x12345 : 7);
        put32(file + 0x60 + 4 * i, i == 1 ? 0xfffffff0 : stored);
        end += stored;
    }
    if (which == 2) end -= 1;
    if (which == 3) put32(file + 20 + 16, 0x800);
    if (which == 4) put32(file + 0x68, 0xfffffff0);
    if (which == 5) end = 0xff;
    Nso nso;
    const char *wrong = nso_open(&nso, file, end);
    if (wrong) return wrong;
    if (nso.image_size != ((0x2000 + sizeof data + 0x12345 + 0xfff) & ~0xfffull)) return "image size";
    for (int i = 0; i < 3; i++) {
        if (which == 6 && i == 2) nso.segment[i].stored_size -= 3;
        if (nso.segment[i].at != part[i].at || nso.segment[i].size != part[i].size) return "segment";
        if ((wrong = nso_unpack(&nso.segment[i], got))) return wrong;
        if (memcmp(got, part[i].bytes, part[i].size)) return "contents";
    }
    return NULL;
}

int main(void) {
    for (int round = 0; round < 1000; round++) {
        size_t size = round < 200 ? (size_t)round : round % 50 ? below(3000) : below(ROOM - 1000);
        make_block(size);
        size_t whole = in_length;
        expect(lz4_unpack(in, whole, out, size) && !memcmp(out, model, size), "a block does not unpack to what was packed");
        compare(whole, size, "a whole block");
        compare(whole, size + 1, "a block shorter than expected");
        if (size) compare(whole, size - 1, "a block longer than expected");
        for (int i = 0; i < 6; i++) compare(below((uint32_t)whole + 1), size, "a cut block");
        for (int i = 0; i < 20; i++) {
            size_t at = below((uint32_t)whole);
            uint8_t was = in[at];
            in[at] = below(3) ? (uint8_t)below(256) : below(2) ? 255 : 0;
            compare(whole, size, "a damaged block");
            in[at] = was;
        }
    }
    compare_short();
    static const char *const answer[] = {NULL, "it is not an NSO", "a segment lies outside the file", "its segments overlap",
                                         "a segment lies outside the file", "it is not an NSO", "its packed data is damaged"};
    for (int i = 0; i < 7; i++) {
        const char *got = check_file(i);
        expect(answer[i] ? got && !strcmp(got, answer[i]) : !got, got ? got : "a spoiled file was accepted");
    }
    printf("nso: %d failed\n", failed);
    return failed != 0;
}
