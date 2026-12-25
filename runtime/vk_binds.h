// The descriptors of draws and dispatches. A context keeps the last descriptor made for every slot the game can bind; a
// draw makes again only those of its slots that went stale, and records a set only where its contents changed.
//
// A slot goes stale when a bind op changes it (VkExec.dirt), or with its whole group when the group's stamps move. What
// goes into a descriptor stays the caller's business (VkbOps.make).
#pragma once
#include "vk.h"
#include "vk_exec.h"
#include "vk_transient.h"

typedef enum {
    VKB_UBO,        // a uniform block; the first of the game's own is slot 3
    VKB_C0,         // the driver's constants: the storage slots of the stage and the base instance
    VKB_C1,         // the compiler's constants, stored with the program
    VKB_ZEROS,      // a uniform slot nothing is ever bound to
    VKB_STORAGE, VKB_TEXTURE, VKB_IMAGE,
    VKB_TEXELS,     // a buffer texture
    VKB_SUPPORT,
} VkbKind;

typedef enum {
    VKB_KEPT,       // while its slot is fresh
    VKB_EACH,       // made for every draw: nothing says when it changes
    VKB_FIRST,      // the same, before all others: the shader writes it, and noting that may move the stamps
    VKB_FIXED,      // never changes
} VkbWhen;

typedef struct {
    const GfxShaderRes *res;    // NULL for the support buffer
    uint64_t as;                // textures and images: what the shader takes it for
    int16_t slot;
    uint16_t at;                // its place in its set
    uint8_t set, kind, when, stage, cell;   // stage: NVN_STAGE_*
} VkbItem;

// What descriptors depend on beside their slot.
typedef struct { uint64_t tex[4], buf[4]; } VkbStamps;

typedef struct {
    int (*make)(VkExec *ex, const VkbItem *it, VkDescSlot *out);    // *out is zeroed; 0: good for this draw only
    void (*stamps)(VkExec *ex, VkbStamps *out);
    void (*ahead)(VkExec *ex, const VkbItem *it);                   // a texture about to be made
    VkTransient *(*transient)(VkExec *ex);
} VkbOps;

typedef struct { uint64_t draws, unchanged, read, made, again, pushes, sets, checked, wrong; } VkbCounts;

typedef struct VkBinds VkBinds;
VkBinds *vkb_new(const VkbOps *ops);
void vkb_forget(VkBinds *b);            // a new command buffer, or the bound state was replaced
void vkb_forget_pipelines(VkBinds *b);  // the VkPipeInfos are about to go

// Leaves the descriptors of info in ex->cb. base_instance: what c0 is made with. alias: names the stand-ins this draw's
// fragment textures are sampled through, 0 for none.
void vkb_draw(VkBinds *b, VkExec *ex, const VkPipeInfo *info, uint32_t base_instance, uint64_t alias);
void vkb_dispatch(VkBinds *b, VkExec *ex, const VkPipeInfo *info);

// The fragment texture slots the pipeline of the last vkb_draw reads; NULL after vkb_forget.
const uint64_t *vkb_fragment_textures(const VkBinds *b);
VkbCounts vkb_take_counts(VkBinds *b);

// The slot whose address c0 of the stage holds where the shader looks for this buffer, -1 for none. *uniform: one of the
// uniform slots of a compute shader.
int vkb_storage_slot(const GfxShaderRes *r, int stage, int *uniform);
