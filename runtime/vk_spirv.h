// From the translator's SPIR-V of one shader to the module a pipeline takes.
#pragma once
#include <stdint.h>

#include "gfx.h"

typedef struct {
    // Vertex: outputs to add (bit per location, types in io), for a fragment shader that reads what this one never wrote.
    // They hold (0, 0, 0, 1), what Maxwell reads there.
    uint32_t outputs;
    const GfxShaderIo *io;          // of 32 locations
    int stream, uv;                 // 1: write the position for ray tracing (vk_hwrt.h); uv: also this location, -1 none
    // Fragment: colour output 1 is the second source of blending. Resources go to `set`, or up by `bindings` in set 0,
    // past the vertex stage's.
    int second_source;
    uint32_t set, bindings;
    // Of the device
    int demote;                     // discards go on as helpers, where a derivative after them needs their quad whole
    uint32_t distances;             // most clip and cull distances together, 0: no limit
    uint32_t mark;                  // unless 0: one more constant with this value, for a driver that has to tell modules apart
} VkspAsk;

enum { VKSP_NO_OUTPUTS = 1, VKSP_NO_SECOND_SOURCE = 2, VKSP_DISCARDS = 4, VKSP_DEMOTED = 8 };

// The changed copy, to free(); *words: its length, in words like n. *told: what could not be done, and what was found.
uint32_t *vksp_module(const uint32_t *w, uint64_t n, const VkspAsk *ask, uint64_t *words, int *told);

int vksp_uses_subgroups(const uint32_t *w, uint64_t n);     // group operations, whose masks take 32 lanes for granted
