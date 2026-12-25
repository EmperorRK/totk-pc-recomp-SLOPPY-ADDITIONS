// The bytes on the pipe to a Discord client: <opcode u32><length u32><length bytes of JSON>, both numbers little endian.
// Nothing here reads or writes the pipe, so tests/discord_check.c can cut a stream anywhere.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { DISCORD_HELLO, DISCORD_MESSAGE, DISCORD_BYE, DISCORD_PING, DISCORD_PONG };   // the opcodes, 0 to 4

#define DISCORD_TEXT_KEEP 4096         // bytes of a payload kept; what follows is read and dropped
#define DISCORD_FRAME_MAX (1u << 20)   // a length above this means the two sides lost each other

// Puts frames together from pieces of any size. A frame cut in the middle stays here until the rest arrives.
typedef struct {
    uint8_t head[8];
    uint32_t seen;                     // bytes of this frame so far, its header included
    uint32_t op, length;               // valid once the header is complete
    char text[DISCORD_TEXT_KEEP + 1];  // the payload, NUL-terminated when the frame is complete
} DiscordDecoder;

typedef enum { DISCORD_NEED_MORE, DISCORD_FRAME_READY, DISCORD_LOST } DiscordStep;
// Takes bytes from p, at most to the end of one frame; *used says how many. After DISCORD_FRAME_READY op and text hold
// the frame until the next call.
DiscordStep discord_decode(DiscordDecoder *d, const uint8_t *p, size_t n, size_t *used);

// A frame around text into out: its size, or 0 when it does not fit.
size_t discord_encode(uint8_t *out, size_t cap, uint32_t op, const char *text);

// Appends s to the JSON at out[*at], quoted and escaped. 0 when it does not fit (out stays NUL-terminated).
int discord_json_string(char *out, size_t cap, size_t *at, const char *s);
