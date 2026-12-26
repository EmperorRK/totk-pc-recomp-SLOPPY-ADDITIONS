// What the ASTC format says with formulas and lists, worked out once for the decoder on the GPU
// (shaders/astc_decode.comp Tables, the same layout).
#pragma once
#include <stdint.h>

enum { ASTC_LEVELS = 21, ASTC_WEIGHT_LEVELS = 12, ASTC_COLOUR_LEVELS = 17, ASTC_COARSEST_COLOUR = 4, ASTC_NO_LEVEL = 255 };

typedef struct {
    // By the low 11 bits of a block: grid width | height << 4 | planes << 8 | level << 10 | bits of all weights << 14; 0:
    // the format forbids it for every size of block. The void extents (low 9 bits 0x1FC) are 0 too.
    uint32_t mode[2048];
    uint32_t shape[ASTC_LEVELS];       // numbers from 0 to one of 2 3 4 5 6 8 10 ... 256: their bits | 16 a trit | 32 a quint
    uint16_t trits[256];               // the five trits in 8 bits, 2 bits each
    uint16_t quints[128];              // the three quints in 7 bits, 3 bits each
    uint8_t level[9][128];             // [pairs of colour numbers - 1][bits there are]: the finest level that fits
    uint8_t weight[ASTC_WEIGHT_LEVELS][32];       // a packed number as a weight, 0 to 64
    uint8_t colour[ASTC_COLOUR_LEVELS][256];      // from level 4: as a colour, 0 to 255
} AstcTables;

void astc_tables(AstcTables *t);
