// What a translated shader reads and writes: from the text the translator puts beside it (.res.json, tools/xlate/Program.cs)
// the buffers, textures and images and what it asked about; from the module itself what goes in and out, and how large a
// compute group is. A run that broke off, or a disk that lost power, leaves files with holes of zeros: neither of the two
// is taken unless it is whole from the first to the last byte.
#pragma once
#include "gfx.h"
#include "gfx_program.h"

typedef struct {
    int stage;
    GfxUse use;
    GfxShaderRes *res[GFX_RES_KINDS];
    int n[GFX_RES_KINDS];
    GfxShaderIo in[32], out[32];
    uint32_t in_mask, out_mask, local[3], mvprev_banks;
} GfxReflection;

int gfxre_read(GfxReflection *r, const uint32_t *words, uint64_t n, const char *text, uint64_t size);    // text ends with a 0 that size leaves out. 0: not whole, and nothing to free
void gfxre_free(GfxReflection *r);

const char *gfxre_format(int code);      // the translator's name for an image format (GfxShaderAnswers), NULL: no such code
