// Outfit codes (runtime/outfit_code.c): an outfit as a few dozen bytes, as text a player pastes into a chat, and as a
// strip of light and dark cells along the bottom edge of a picture (an outfit card). Nothing here touches the game.
//
// The bytes: flags (1 dyes, 2 body colors, 4 made with ZGW), the game version (1: 1.2.1, 2: 1.4.3, 0 unknown), the day
// since 1970 in two bytes; head, body and legs as length and actor name; with dyes two bytes, four bits a piece; with
// body colors four bytes (255 none); name, creator and note as length and UTF-8; the CRC32 of all before it.
// Numbers are little-endian.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "armor_dye.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OUTFIT_PREFIX "OUTFIT1:"
#define OUTFIT_NAME 49        // the texts' sizes with their NUL
#define OUTFIT_BY 33
#define OUTFIT_NOTE 121
#define OUTFIT_BYTES_MAX 432
#define OUTFIT_TEXT_MAX 640   // the longest code with its prefix and NUL

typedef struct {
    char actor[ARMOR_PARTS][ARMOR_ACTOR];   // "" nothing worn there
    int dyes, dye[ARMOR_PARTS];             // dyes 1: dye[] holds 0..ARMOR_DYES-1
    int looks, look[ARMOR_LOOKS];           // looks 1: ZGW's skin, hair, eye and nail colors, -1 not known
    int zgw;                                // made with ZGW: its pieces need the mod
    int game;                               // 121, 143, 0 unknown
    int day;                                // days since 1970, 0 unknown
    char name[OUTFIT_NAME], by[OUTFIT_BY], note[OUTFIT_NOTE];
} Outfit;

size_t outfit_text(const Outfit *o, char *out, size_t cap);        // the code as text; its length, 0 when it does not fit
// The first outfit code anywhere in the text (a whole chat message is fine). 1 when one was read.
int outfit_from_text(const char *text, size_t n, Outfit *o);

// The strip: OUTFIT_COLS square cells across the picture, 8 of them a byte, read from the bottom row up. It is found
// by its place alone, so it survives scaling and recompression, but not cropping at its sides or bottom.
#define OUTFIT_COLS 160
int outfit_strip_height(const Outfit *o, int width);               // pixels the strip adds below a picture; 0 on failure
// Draws it into the bottom rows of a picture that already has room for it.
int outfit_strip_draw(const Outfit *o, uint8_t *rgba, int width, int height);
int outfit_from_picture(const uint8_t *rgba, int width, int height, Outfit *o);   // 1 when the picture carries an outfit

#ifdef __cplusplus
}
#endif
