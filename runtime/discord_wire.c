// The frames of Discord's local protocol (discord_wire.h).
#include "discord_wire.h"

#include <stdio.h>
#include <string.h>

enum { HEAD = 8 };

static uint32_t number(const uint8_t *p) {
    uint32_t v = 0;
    for (int i = 3; i >= 0; i--) v = v << 8 | p[i];
    return v;
}

static void put_number(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++, v >>= 8) p[i] = v & 0xff;
}

DiscordStep discord_decode(DiscordDecoder *d, const uint8_t *p, size_t n, size_t *used) {
    size_t at = 0;
    *used = 0;
    if (d->seen >= HEAD && d->seen - HEAD == d->length) d->seen = 0;   // the frame handed out by the previous call
    while (d->seen < HEAD) {
        if (at == n) return *used = at, DISCORD_NEED_MORE;
        d->head[d->seen++] = p[at++];
        if (d->seen == HEAD) d->op = number(d->head), d->length = number(d->head + 4);
    }
    if (d->length > DISCORD_FRAME_MAX) return *used = at, DISCORD_LOST;
    uint32_t have = d->seen - HEAD, take = d->length - have;
    if (take > n - at) take = (uint32_t)(n - at);
    if (have < DISCORD_TEXT_KEEP) {
        uint32_t keep = DISCORD_TEXT_KEEP - have;
        memcpy(d->text + have, p + at, take < keep ? take : keep);
    }
    d->seen += take;
    *used = at + take;
    if (have + take < d->length) return DISCORD_NEED_MORE;
    d->text[d->length < DISCORD_TEXT_KEEP ? d->length : DISCORD_TEXT_KEEP] = 0;
    return DISCORD_FRAME_READY;
}

size_t discord_encode(uint8_t *out, size_t cap, uint32_t op, const char *text) {
    size_t n = strlen(text);
    if (n > DISCORD_FRAME_MAX || cap < HEAD + n) return 0;
    put_number(out, op);
    put_number(out + 4, (uint32_t)n);
    memcpy(out + HEAD, text, n);
    return HEAD + n;
}

int discord_json_string(char *out, size_t cap, size_t *at, const char *s) {
    size_t o = *at;
    if (o + 3 > cap) return 0;
    out[o++] = '"';
    for (; *s; s++) {
        char piece[8];
        unsigned char c = (unsigned char)*s;
        int n = c == '"' || c == '\\' ? snprintf(piece, sizeof piece, "\\%c", c)
              : c < 0x20              ? snprintf(piece, sizeof piece, "\\u%04x", c)
                                      : snprintf(piece, sizeof piece, "%c", c);
        if (o + (size_t)n + 2 > cap) return out[*at] = 0, 0;
        memcpy(out + o, piece, (size_t)n);
        o += (size_t)n;
    }
    out[o++] = '"';
    out[o] = 0;
    *at = o;
    return 1;
}
