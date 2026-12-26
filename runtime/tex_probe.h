// The two halves of --probe-vkmem: tex_probe_tiles.c needs no GPU, tex_probe.c does.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "nvn_tex.h"

// A level of a texture as its storage has it: size bytes from base
typedef struct { uint32_t row, rows, slices, texel; uint64_t base, size; unsigned high, deep; } ProbeLevel;
int probe_level(const nvn_texdesc *d, unsigned level, unsigned layer, ProbeLevel *out);   // 0: not one of tiles
// Tight rows into tiles, by the hardware's address bits alone; what no texel lies on stays
void probe_tile(const uint8_t *rows, uint8_t *tiles, const ProbeLevel *l);

int probe_tiles(void);                    // the copies between tiles and rows
int probe_astc_cpu(unsigned *blocks);     // the ASTC decoder of the CPU; how many blocks it was given
