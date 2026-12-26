// The game's zstd decoder, answered by the host's libzstd (guest_zstd.c). ov_zstd.c puts it in place of the game's.
#pragma once
#include <stdint.h>

#include "cpu.h"

// Answers a call of the game's decoder with the arguments in c->x: x0 the context, x1 and x2 the output and its room, x3
// and x4 the input and its size, then the dictionary, in one of two forms. original: the game's own function for that
// form, for the calls that stay with it.
enum { ZSTD_ARGS_DDICT = 6,      // x5 a ZSTD_DDict (ZSTD_decompress_usingDDict)
       ZSTD_ARGS_ALL = 8 };      // x5 and x6 a plain dictionary and its size, x7 a ZSTD_DDict (ZSTD_decompressMultiFrame)
void guest_zstd_call(Cpu *c, uint64_t original, int args);
