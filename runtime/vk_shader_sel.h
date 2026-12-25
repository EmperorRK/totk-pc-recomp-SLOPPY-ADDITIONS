// Which translated shader a program's stage uses. The translator's output depends on facts of the bound state (vertex
// attribute and colour target types, the types of the textures the code asks about), so a program has a shader per
// combination of them it was used with.
#pragma once
#include "gfx.h"
#include "vk.h"
#include "vk_exec.h"

// The stages of the NVN front end (p_prog_stage, VkExec.tex)
#define NVN_STAGE_VS 0
#define NVN_STAGE_FS 1
#define NVN_STAGE_CS 5

typedef struct VksSel VksSel;   // VkExec's own table (VkExec.sel), made at its first use

enum { VKS_NOW, VKS_LATER, VKS_AWAIT };   // a shader not translated yet: translate here; queue it, *pending = 1; wait for the queued one
// The shader of the bound program's stage st (NVN stage), NULL when there is none, it failed or it is pending.
// last_frame: the vertex shader's variant that also writes last frame's position.
const GfxShader *vks_shader(VkExec *ex, int st, int how, int last_frame, int *present, int *pending);

typedef struct { const GfxShader *vs, *fs; int has_vs, has_fs, vs_wait, fs_wait; } VksPair;
int vks_pair(VkExec *ex, VksPair *p);   // both graphics stages, VKS_LATER; 1: the same as the last call's, found without a lookup

// Facts about shaders, at no cost for those the last vks_pair gave.
int vks_textures(const VkExec *ex, const GfxShader *fs, const GfxShaderRes **res);      // gfx_shader_resources GFX_RES_TEX
int vks_writes(const VkExec *ex, const GfxShader *vs, const GfxShader *fs);             // either may write a storage buffer or image

uint32_t vks_reads(const VkExec *ex, int st);   // the texture and image slots whose types select the bound program's shader
int vks_code(const VkExec *ex, int st, const uint8_t **code, uint32_t *len, uint32_t *c1);   // c1: offset of the compiler constants
// The shader any context found for a program's stage last (NULL: none, or it failed), for the state scan of a chunked
// replay: what a stage writes is the same in all its translations. 0: not known.
int vks_known(uint64_t serial, int st, const GfxShader **sh);
uint64_t vks_take_lookups(VkExec *ex);   // texture type lookups under the texture lock since the last call
void vks_free(VkExec *ex);

// What handle h resolves to stays the same while its token does. gen (vk_texture_slots_gen) is read first and the token
// only when gen moved: vk_texture.c publishes a slot's token before the generation that announces it, so a token read
// after gen is at least as new, and *seen may move to gen. Tokens and gen are read before the lookup they stand for.
static inline uint64_t vks_token(uint64_t h) { return h ? vk_texture_slot_token((int)(h & 0xfffff)) : 1; }
static inline int vks_still(uint32_t *seen, uint64_t token, uint64_t h, uint32_t gen) {
    if (*seen == gen) return 1;
    if (!token || vks_token(h) != token) return 0;
    *seen = gen;
    return 1;
}
// In a chunk a handle can resolve otherwise from one op to the next: nothing is kept for it.
static inline int vks_moves(const VkExec *ex, uint64_t h) { return ex->chunked && h && vk_texture_slot_moves((int)(h & 0xfffff)); }
