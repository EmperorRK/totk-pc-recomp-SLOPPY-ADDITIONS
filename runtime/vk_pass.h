// The pass layer between the replay and the effects added to TotK's frame.
//
// Recognition: what one of the game's render passes is, from its targets alone (formats, sizes, slots). Every effect
// asks these functions instead of keeping its own copy of the rules, so a fix to a rule reaches them all. What an
// effect remembers across passes (this frame's scene colour, its lighting target) stays the effect's own: the rules
// take it as an argument.
//
// Hooks: every effect that records work at a pass start or at a flush point (a dispatch, a copy, a clear), or that acts
// on one of the game's draws (skips it, swaps its fragment shader, changes its targets, or works at the end of its
// pass), is a row of vk_fx_hooks. The sequential replay (vk_fx_pass_begin, vk_fx_flush, vk_fx_draw), the chunked
// replay's scan (vk_chunks.c scan_effects) and the job runner (chunks_run_planned) walk that table, so a new effect is one row
// and its functions, and every path takes the rows in the same order.
#pragma once
#include <stdint.h>
#include "vk.h"

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;
typedef struct VkExecTarget VkExecTarget;

// ---- Recognition

// The targets of a G-buffer pass of TotK: full size, mip 0, at least 640 wide, a D32F depth. Any of them may be
// missing; each caller decides which it needs (vk_scene.c wants six slots and either the linear depth or albedo and
// normal; vk_contact.c the linear depth and a storage-capable scene colour).
typedef struct VkPassGbuf {
    const VkExecTarget *scene;    // the first B10G11R11 target: the scene colour the lighting composites into
    const VkExecTarget *lin_depth;// the first R32F target: linear depth (eight-slot passes)
    const VkExecTarget *albedo;   // slot 1, RGBA8 sRGB
    const VkExecTarget *normal;   // slot 3, RGBA8: packed normal and smoothness
    const VkExecTarget *obj_id;   // slot 0, RGBA8: object class ids
} VkPassGbuf;

// 1 when the pass has the G-buffer's depth and size (g filled with the targets found); 0 with g cleared.
int vk_pass_gbuffer(const VkExec *ex, VkPassGbuf *g);
// The half-resolution lighting pass after the G-buffer: eight targets at half scene's size, the first RGBA8.
int vk_pass_is_lighting(const VkExec *ex, const VkExecTarget *scene);
// A quarter-size pass of the game's own lights (lamps, torches, glowing things) before the lighting pass: three or
// more targets at a quarter of scene's size, the first RGBA8 and the second, B10G11R11 on layer 0, their diffuse light.
// Several a frame, all into the same image.
int vk_pass_is_lamp_light(const VkExec *ex, const VkExecTarget *scene);
// A pass of the game's light volumes, after the lighting pass: lanterns and fires near the camera blended straight into
// both layers of the lighting pass's third target amb (three targets and a depth; two such passes a frame at Lookout
// Landing by night, 28 and 69 draws).
int vk_pass_is_light_volumes(const VkExec *ex, const VkExecTarget *amb);
// The pass that writes the mask of the places the game lights as an interior, which its lighting pass reads: one
// RGBA8 target at an eighth of scene's size and no depth, one a frame between the G-buffer and the lighting pass.
// Green is 1 inside a house and 0 in the open, with soft edges (seen in frame dumps, 2026-12-18: all of a room in
// Hateno but the view out of its windows; 0 in the village streets, a cave and the Depths). The Lightning Temple's
// lighting reads a mask of a sixteenth instead, all 0 in its hall, which other passes of that shape hide: not found.
int vk_pass_is_interior_mask(const VkExec *ex, const VkExecTarget *scene);
// The lighting composite: scene as the first target, with a D16 depth of its size.
int vk_pass_is_composite(const VkExec *ex, const VkExecTarget *scene);
// A full-size R32F pass with no depth into a target of scene's size: the linearised depth after a six-slot G-buffer.
int vk_pass_is_linear_depth(const VkExec *ex, const VkExecTarget *scene);
// A shadow cascade: depth only, D16, square, at least 256.
int vk_pass_is_shadow_cascade(const VkExec *ex);
// The live sky cube: one target, a face of a six-layer 16..128 square B10G11R11 or RGBA16F image.
int vk_pass_is_sky_cube(const VkExec *ex);
// A face of that cube at any of its levels, and the game's sky lookup: one 256x256 RGBA16F target of one level, drawn
// once a frame before the passes that read the sky's colours from it.
int vk_pass_is_env_cube_level(const VkExec *ex);
int vk_pass_is_sky_lookup(const VkExec *ex);
// The game's enclosure cube: one 16x16 R16F target, a layer of a six-layer image.
int vk_pass_is_enclosure(const VkExec *ex);

// A scene colour format: B10G11R11 or RGBA16F (the light target, the effects' targets, the bloom chain).
int vk_pass_scene_color(VkFormat f);
// A target of the scene's shape (resolution.c's scene size, within 5 %), and one more than half that size on each side.
int vk_pass_scene_shaped(const VkExecTarget *c);
int vk_pass_scene_large(const VkExecTarget *c);
// The bloom chain's first pass, which ends the scene: at most a quarter of scene_w wide, of the scene's shape, into
// level 0 of a scene colour target, no depth.
int vk_pass_is_bloom_start(const VkExec *ex, uint32_t scene_w);
// A geometry pass into a G-buffer: three or more colour targets and a D32F depth at least min_w wide.
int vk_pass_is_geometry(const VkExec *ex, uint32_t min_w);

// ---- Hooks

// A draw as the draw hooks see it: its fragment shader (has_fs 0: the program has no fragment stage, fs may still be
// set), its vertex or index count and its scissor. A hook may replace fs; the draw is recorded with the shader the
// last row left.
typedef struct VkFxDraw {
    const GfxShader *fs;
    const GfxShader *fs_meanwhile;   // not NULL: draw with this one while fs's pipeline is still being built
    int has_fs;
    int32_t count;
    VkRect2D scissor;
    // Optional combined textures for a replacement fragment shader, scoped to this draw. Zero handle keeps the game binding.
    uint64_t texture;
    uint8_t texture_slot;
    uint64_t texture2;
    uint8_t texture_slot2;
    uint64_t texture3;
    uint8_t texture_slot3;
    uint64_t texture4;
    uint8_t texture_slot4;
} VkFxDraw;
enum { VK_FX_DRAW_SKIP = 1, VK_FX_DRAW_PASS_END = 2 };   // what a draw hook returns, or 0

typedef struct VkFxHook {
    const char *name;
    // Optional. Replay order, on the replay thread or the scan: pass 1 at a pass start, 0 at a flush point. 1 with work
    // due (j). Asked again for the same point it gives the same answer.
    int (*plan)(const VkExec *ex, int pass, VkExecJob *j);
    void (*exec)(VkExec *ex, const VkExecJob *j);   // records the work j describes, outside a render pass
    // Optional. At each of the game's draws once its shaders are known, before its pipeline is chosen, on the context
    // that records the draw (vk_exec_draw.c prepare_draw). It may replace d->fs, or end and begin the pass to change
    // its targets. VK_FX_DRAW_SKIP: the draw is left out and the rows after it are not asked; VK_FX_DRAW_PASS_END:
    // pass_end runs when this draw's pass ends (VkExec.fx_end).
    int (*draw)(VkExec *ex, VkFxDraw *d);
    void (*pass_end)(VkExec *ex);   // after vkCmdEndRendering of a pass a draw asked it for (vk_exec_pass_end)
    // Optional. A chunked replay's scan at each draw, in op order (vk_chunks.c scan_draw): what the row keeps in the
    // queue state (VkExec) the chunks start from. fs: the fragment shader a context has translated for the bound
    // program, NULL when none has yet (the scan looks up no shader itself).
    void (*scan_draw)(VkExec *s, const GfxShader *fs);
    void (*pass_prep)(VkExec *ex);    // optional: at every pass start of the replay before the plan, chunked or not
    void (*flush_prep)(VkExec *ex);   // optional: likewise at every flush point
    uint8_t at_flush;                 // asked at flush points too, not only at pass starts
    uint8_t revive;                   // chunks_run_planned resolves j's targets from their texture records (vk_fx_revive)
} VkFxHook;

extern const VkFxHook vk_fx_hooks[];
// The rows a caller names: DLSS's also takes frame generation's HUD copy, which the scan plans at each draw
// (vk_dlaa_hud_plan) and its exec records.
enum { VK_FX_HOOK_WATER, VK_FX_HOOK_WET, VK_FX_HOOK_GAME_AO, VK_FX_HOOK_CONTACT, VK_FX_HOOK_SCENE, VK_FX_HOOK_DLSS, VK_FX_HOOK_CEL,
       VK_FX_HOOK_MATL, VK_FX_HOOK_ITEMTYPE, VK_FX_HOOK_CHAR_SUN,
       VK_FX_HOOK_TONEMAP,
       VK_FX_HOOK_COLOR_GRADE, VK_FX_HOOK_POST, VK_FX_HOOK_RAIN_LENS, VK_FX_HOOK_PAD_PHOTO, VK_FX_HOOK_HUD_HIDE, VK_FX_HOOK_SKYCOLOR,
       VK_FX_HOOK_ENVCOLOR, VK_FX_HOOK_GAMELIGHTS, VK_FX_HOOKS };
extern const int vk_fx_nhooks;

// The sequential replay's calls: every hook in order at a pass start (vk_exec_pass_begin), the at_flush ones at a
// flush point (vk_exec_op_xfer, op_dispatch) and before a whole-target clear outside a pass (vk_passes.c
// passes_clear_color, passes_clear_depth).
void vk_fx_pass_begin(VkExec *ex);
void vk_fx_flush(VkExec *ex);
void vk_fx_before_clear(VkExec *ex);
// A draw's turn for the draw hooks (vk_exec_draw.c prepare_draw): 1 when a row skips it. Then the pass_end of those
// that asked for it (vk_exec_pass_end). vk_fx_end_due: 1 while the given row waits for the end of the open pass.
int vk_fx_draw(VkExec *ex, VkFxDraw *d);
void vk_fx_scan_draw(VkExec *s, const GfxShader *fs);   // the scan's turn at a draw: every row's scan_draw
void vk_fx_pass_end(VkExec *ex);
int vk_fx_end_due(const VkExec *ex, int hook);
// A planned job's targets as of now: the scan resolved them without creating entries (vk_texture_revive), so the
// images come from the texture records. 0 when the scene colour or the depth has none: the job is dropped.
int vk_fx_revive(VkExecJob *j);
