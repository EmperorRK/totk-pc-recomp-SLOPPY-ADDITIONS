// The descriptor of a texture or storage image a shader binds, from the handle the game bound.
#pragma once
#include "gfx.h"
#include "vk.h"
#include "vk_exec.h"

// The descriptors one recording context made, kept while the handle resolves the same. Used by its thread alone.
typedef struct VktdTable VktdTable;
VktdTable *vktd_new(void);

typedef struct {
    const GfxShaderRes *res;
    uint64_t handle;        // 0: the game bound nothing
    int storage;            // a storage image
    int stage;              // NVN_STAGE_*, or -1 for a reader outside the draw
    uint64_t dispatch;      // vktw_dispatch() of the dispatch it is bound for, 0: a draw
} VktdAsk;

// Never without a view (nor a sampler, if it has one). Takes the texture lock itself, seldom.
void vktd_make(VktdTable *t, VkExec *ex, const VktdAsk *a, VkDescriptorImageInfo *out);
void vktd_prefetch(const VktdTable *t, const GfxShaderRes *res, uint64_t handle);

int vktd_keeps(void);       // TOTK_TEX_MEMO: 0 nothing is kept, 1, 2 what is kept is compared with a lookup every time
void vktd_perf_line(uint64_t frame, double frames);     // since the last one; for the context that records submissions
