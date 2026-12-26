// pipeline-keys.bin: every pipeline that was ever built for a draw, so that the next start can build them ahead. A record
// names the shaders by their input ids (gfx_shader.h), which outlive a new version of the translator. Thread-safe.
#pragma once
#include "vk.h"

typedef struct {
    uint8_t vs[32], fs[32];             // fs: zeros without has_fs
    uint32_t has_fs, zero;
    VkPipeState state;                  // without its shaders
} VkpkRecord;
#define VKPK_VERSION 3                  // to be raised when VkPipeState comes to mean something else at the same size

void vkpk_open(const char *path);       // reads the file, and mends its end if a run broke off in the middle of a record
const VkpkRecord *vkpk_known(size_t *n);        // what the file held, until vkpk_forget
void vkpk_forget(void);

// Takes down a new pipeline. game_fs: the game's own fragment shader if s->fs is one that was made from it.
void vkpk_note(const VkPipeState *s, const GfxShader *game_fs);
void vkpk_write(void);                  // what was noted since, to the end of the file
