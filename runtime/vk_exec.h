// What the bind ops changed in a context's bound slots since its last prepared draw (VkExec.dirt, TOTK_BIND_INC in
// vk_exec_draw.c): a bit per slot, per NVN stage, set only when the bytes an op writes differ from those it replaces.
typedef struct {
    uint32_t prog;                       // the program pointer or its stage mask
    uint32_t ubo[6];                     // uniform slots 0..17 (OP_BIND_UBO index)
    uint32_t ssbo[6];                    // storage slots 0..15
    uint64_t tex[6][2];                  // texture handles 0..127
    uint32_t img[6];                     // image handles 0..31
    uint32_t vbuf;                       // vertex buffer ranges 0..15
} VkExecDirty;

// The op-stream replay of the Vulkan back end. vk_exec.c walks the command
// handles of a submission, keeps render targets, passes, clears and fixed-function state; draws, binds and dispatches
// (vk_exec_draw.c) and copies, counters, events and conditional rendering (vk_exec_xfer.c) plug in through the two
// hooks at the bottom.
// Runs on the submitting thread under vk_sync_submit's lock; a chunked replay (TOTK_REPLAY_WORKERS, vk_exec.c) records
// on several threads, each with a VkExec of its own, and shares only the locked tables named where they are declared.
// The op loop follows MacNativeGames nvn_mtl.m (MIT, Copyright (c) 2026 jhaizhou) and the pass handling LAS Recomp
// (MIT, Copyright (c) 2026 Peiikai); vk_exec.c names the sources.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "nvn_api.h"
#include "vk.h"
#include "vk_frame.h"
#include "vk_prof.h"

// Dynamic state the next draw must record (VkExec.dirty). vk_exec_record sets them all at the start of each command
// buffer; the state ops set theirs; vk_exec_draw.c clears what it recorded.
enum {
    VK_EXEC_DIRTY_VIEWPORT = 1 << 0,     // viewports or depth range
    VK_EXEC_DIRTY_SCISSOR = 1 << 1,
    VK_EXEC_DIRTY_DEPTH_BIAS = 1 << 2,   // polygon offset
    VK_EXEC_DIRTY_BLEND_CONST = 1 << 3,
    VK_EXEC_DIRTY_STENCIL = 1 << 4,      // compare and write masks, references
    VK_EXEC_DIRTY_ALL = (1 << 5) - 1,
};

// One render target of OP_SET_RT, resolved to its vk_texture.c image for the current command buffer.
typedef struct VkExecTarget {
    const tex_t *tex;                    // texture pin of ex->rt (nvn_pins_sweep keeps it); NULL: no target in this slot
    VkImage image;                       // VK_NULL_HANDLE: no target or not renderable (logged once)
    VkFormat format;                     // view format: the view's when it reinterprets a same-size format
    VkImageViewType view_type;           // 2D, or 2D_ARRAY for more than one layer
    VkImageAspectFlags aspect;
    uint32_t level, base_layer, layers;  // subresource of the view; of a 3D image: depth planes
    uint8_t is3d;                        // a 3D image (colour only), viewed through 2D views of its slices
    uint8_t blocks;                      // a BC image viewed as one texel per block (VkTexImage.block_views)
    uint32_t width, height, samples;     // extent of that level; with blocks, in blocks
    int32_t nvn_format;                  // NVNformat of the view (VkPipeState.color_fmt / depth_fmt)
    const VkTexImage *img;               // the image (fb_usage, fb_learned)
    uint8_t scale;                       // VkTexImage.scale
} VkExecTarget;

// TOTK_TRACE=gfx: replay counters of the current frame, logged and reset at each present (vk_exec_frame_log).
typedef struct {
    uint64_t passes, draws_seen, draws, clears, copies, dispatches, submits;
    uint64_t barrier_bit[8];                  // the game's Barrier calls that carry NVN barrier bit 0..7 (TOTK_TRACE=gfx)
    uint64_t barrier_merged;                  // the game's Barrier calls the open pass went on through (barrier_merge)
    uint64_t barrier_undone;                  // passes a draw then ended for a read the merge cannot order (merge_guard)
    uint64_t undone_color, undone_depth;      // of those, for sampling a colour target / the depth target the draw does
                                              // not write itself (vk_exec_draw.c merge_unwritten_reads)
    uint64_t pass_end_rt, pass_end_barrier;   // passes ended by other render targets, by the game's own Barrier (TOTK_TRACE=gfx)
    uint64_t fb_draws, fb_barriers, fb_restarts, fb_layouts;   // feedback loops: draws sampling a written target of
                                                               // their pass, in-pass barriers, pass restarts, layout
                                                               // transitions
    uint64_t fb_splits;                       // draws recorded as runs of connected triangles (vk_exec_draw.c feedback_split)
} VkExecFrame;

// A record the scan of a chunked replay planned before an op: a contact shadow march (vk_contact.c: vk_contact_plan
// decides it in replay order, vk_contact_exec records it), or DLSS's copy of the lit scene or its evaluation
    // (vk_dlaa.c: vk_dlaa_plan, vk_dlaa_exec), frame generation's copy of the picture before the HUD (vk_dlaa.c:
    // vk_dlaa_hud_plan, vk_dlaa_exec), or this fork's scene effects (vk_scene_fx.c: G-buffer albedo/normal, object ids,
    // hardware depth, the sky cubemap) and colour grade, or the effects that wait for the finished scene
    // (VK_JOB_SCENE_LATE, vk_scene.c: the sun shafts at the bloom chain's first pass), or the ray-traced sun shadows
    // that go into the sunlight term before the lighting composite (VK_JOB_SCENE_SUN, vk_scene.c), or the
    // water in the G-buffer before it is lit (VK_JOB_WATER, vk_water.c), the normals kept for the wet surfaces
    // (VK_JOB_WET_KEEP, vk_wet.c), the game's own occlusion scaled in its lighting target (VK_JOB_GAME_AO,
    // vk_game_ao.c), or the copy of the ambient target before the game's light volumes (VK_JOB_SCENE_LAMPS,
    // vk_scene.c). The chunk that holds the op records it.
    enum { VK_JOB_CONTACT, VK_JOB_DLSS_MASK, VK_JOB_DLSS, VK_JOB_FG_HUD, VK_JOB_SCENE_FX, VK_JOB_COLOR_GRADE,
           VK_JOB_SCENE_LATE, VK_JOB_SCENE_SUN, VK_JOB_ENV_COLOR, VK_JOB_WATER, VK_JOB_WET_KEEP,
           VK_JOB_GAME_AO, VK_JOB_SCENE_LAMPS, VK_JOB_COLOR_ALIAS_RESET };
typedef struct VkExecJob {
    const void *op;                      // vk_exec.c: the op it precedes in a scanned submission
    uint32_t pos;                        // vk_exec.c: that op's position (VkExec.pos before it), what run_job matches:
                                         // a called recording replayed twice has the same op addresses twice
    int kind;                            // VK_JOB_*
    uint8_t hook;                        // vk_exec.c scan_job: the row of vk_fx_hooks that planned it (vk_pass.c)
    int chunk;                           // vk_exec.c: the chunk that holds the op
    VkExecTarget scene, depth;           // contact: the scene colour and the linear depth; DLSS: the light target to copy
                                         // (mask) or the scaling pass's target (evaluation; no tex: in place);
                                         // frame generation: the picture to copy; scene_fx: scene colour & linear depth
    VkExecTarget sun;                    // contact: the half-resolution lighting target whose alpha is sun visibility
                                         // (no img: none in this frame); scene_fx: the same target; game_ao: the
                                         // same target, whose blue is the game's own occlusion
    VkExecTarget amb, lamps;             // scene_fx: the lighting pass's third target, layer 0 (the game's ambient
                                         // light plus its own lights' diffuse light), and the quarter-size image
                                         // those lights were rendered into (vk_pass.c vk_pass_is_lamp_light); no
                                         // img: none in this frame; water: the first lighting pass's lit scene and
                                         // linear depth, half size, both without the water
    VkExecTarget fog_in, fog_t, half_depth; // scene_fx: the lighting pass's second target (R11G11B10F, the light its
                                         // fog adds), its fifth (RGBA8, alpha: the share of the surface's light the
                                         // fog lets through) and its eighth (R32F, the linear depth at half size).
                                         // The composite writes surface * fog_t + fog_in (vk_scene.c vk_scene_plan);
                                         // no img: none in this frame
    VkExecTarget interior;               // scene_fx: the game's mask of the places it lights as an interior, green 1
                                         // inside (vk_pass.c vk_pass_is_interior_mask); no img: none in this frame
    VkExecTarget albedo, normal;         // scene_fx: G-buffer albedo (slot 1) & packed normal/smoothness (slot 3)
    VkExecTarget obj_id, hw_depth;       // scene_fx: G-buffer object class IDs (slot 0) & hardware D32F depth
    VkExecTarget sky_cube;               // scene_fx: the game's environment cube of this frame (vk_scene.c
                                         // vk_scene_plan; no img: none)
    float view[12];                      // scene_fx: the scene's world to view rows (c4 rows 0..2)
    VkExecTarget shadow;                 // scene_late, and scene_fx when drawn this frame (vk_scene.c fill_job): the
                                         // game's shadow cascades of this frame, a D16 array of four
                                         // layers (vk_scene.c vk_scene_plan; no img: none); matrices in fr
    VkFrame fr;                          // scene_fx, scene_late: the game's camera and light blocks of the scene under
                                         // names (vk_frame.h): projection, sun, shadow cascade matrices
    VkExecTarget encl;                   // contact: the game's enclosure cube (vk_pass.c vk_pass_is_enclosure; no img: none)
    float pc[16];                        // the march's push constants
    float reproj[16];                    // scene_fx: this frame's view space to the previous scene's clip space, row
    uint8_t reproj_ok;                   // major (vk_scene.c vk_scene_plan); reproj_ok 0: no previous scene yet
    uint64_t at;                         // env_color: the environment block's address (vk_skycolor.c), sky_cube the cube;
    uint8_t phase;                       // phase: they are changed (1) or put back (2)
    uint8_t gamelights;                  // scene_late: the game's lamps of this frame (vk_gamelights.c vk_gamelights_plan)
    uint8_t part;                        // scene_late, DLSS: the slot of this frame's particles (vk_particles.c), 0: none
} VkExecJob;

// An OP_UPDATE_UB of the submission: [lo, hi) of guest memory takes data (vk_exec_draw.c ubo_ptr reads them).
typedef struct { uint64_t lo, hi; const uint8_t *data; } VkExecUpd;

struct VkExecDraw;   // vk_exec_draw.c: the memos and command buffer state of one recording context

// The replay state and one recording context. NVN state is queue state and carries over from one submission to the
// next, as in MacNativeGames' and LAS Recomp's replays. The "per command buffer" fields are reset by vk_exec_record.
// The fields from rt up to views are that queue state (VK_EXEC_STATE_BEGIN/END); the rest belongs to the context that
// records with it.
typedef struct VkExec {
    // ---- per command buffer
    VkCommandBuffer cb;                  // being recorded
    uint64_t fence;                      // timeline value the submission signals (vk_completion_add)
    int recorded;                        // Vulkan commands recorded so far; every handler adds the ones it records
    int in_pass;                         // inside vkCmdBeginRendering
    uint32_t fx_end;                     // rows of vk_fx_hooks whose pass_end runs when the open pass ends (vk_pass.c)
    uint8_t hwrt_pass_cap;               // current pass captures G-buffer triangles via XFB (vk_hwrt.c)
    uint8_t hwrt_xfb_active;             // vkCmdBeginTransformFeedbackEXT is active inside current pass
    uint32_t dirty;                      // VK_EXEC_DIRTY_*
    // Pass marks (vk.h vk_pass_mark_begin): the open pass's record (NULL: none or marks off), vk_exec_frame.draws when
    // it began, and the passes and dispatches this submission marked so far.
    VkPassMark *mark;
    uint64_t mark_draws0;
    uint32_t mark_passes, mark_dispatches;
    VkProfSpan prof_span;
    uint64_t prof_draws0;

    // ---- render targets (OP_SET_RT) and the current pass
    p_set_rt rt;                         // last OP_SET_RT payload (a change ends the open pass); rt.n 0, no depth: none
    int rt_resolved;                   // color[] and depth hold this command buffer's images for rt
    VkExecTarget color[8], depth;        // resolved targets
    uint32_t pass_w, pass_h, pass_layers;            // render area and layer count of the open (or next) pass
    uint32_t pass_scale;                             // its targets' VkTexImage.scale: game viewports and scissors
                                                     // are multiplied by it
    int pass_noatt;                                   // the pass has no attachment: its size follows the draws (vk_exec_noatt_dims)
    VkFormat pass_color[8], pass_depth, pass_stencil; // attachment formats of the pass (VkPipelineRenderingCreateInfo);
                                                      // VK_FORMAT_UNDEFINED: none
    uint32_t pass_ncolor, pass_samples;               // colorAttachmentCount and rasterization samples of the pass

    // ---- fixed-function state (vk_exec.c keeps it; vk_exec_draw.c records it before draws)
    float vp[16][6];                     // OP_VIEWPORTS: x, y, w, h, near, far
    int has_vp;                          // a viewport was set; else the render area
    p_scissor scissor;                   // OP_SCISSOR (scissor 0)
    int has_scissor;                     // a scissor was set; else unbounded
    float depth_range[2];                // OP_DEPTH_RANGE: overrides the viewports' near and far
    uint32_t st_vmask[2], st_wmask[2], st_ref[2];   // OP_STENCIL per face (0 front, 1 back): compare mask, write mask, ref
    float point_size;                    // OP_BIND_STATE kind 6: NVN point size for the support buffer; 0 = never set = 1
    p_poly_offset poly_offset;           // OP_POLY_OFFSET: depth bias factor, units, clamp
    int8_t volume_bias;                  // the sign of the volume bias recorded in place of poly_offset: set by prepare_draw, used by record_fixed
    p_prim_restart prim_restart;         // OP_PRIM_RESTART: applied to indexed strip and fan draws (op_draw_idx)
    float blend_color[4];                // OP_BLEND_COLOR
    int64_t copy_stride;                 // OP_COPY_STRIDE: row stride of buffer <-> texture copies (vk_exec_xfer.c)
    const dpool_t *tex_pool, *samp_pool; // OP_SET_TEX_POOL, OP_SET_SAMP_POOL
    // Pipeline inputs. vk_exec.c writes depth_clamp (OP_DEPTH_CLAMP), raster_discard (OP_RASTER_DISCARD) and, at pass
    // begin, color_fmt, depth_fmt and samples; vk_exec_draw.c owns every other field (shaders, prim, y_flip, state
    // objects, vertex input). Every write that changes it bumps pipe_gen.
    VkPipeState pipe;
    // TOTK_DRAWCUT: the shader answers pipe gives (vk_pipeline_answers), vertex attribute types valid with bit 0 of
    // ans_ok, fragment output types with bit 1. A write that changes pipe.vattr or pipe.color_fmt clears its bit.
    uint8_t ans_ok, ans_attr[16], ans_frag[8];
    // The HUD hide (vk_hud_hide.c): the frame (gfx_counters.frames + 1) whose world tonemap the ops
    // so far passed, and that tonemap's size. Queue state, so a chunk of a chunked replay starts with the scan's answer
    // (vk_hud_hide_scan_draw) and no recording thread reads another's: the scene's own draws in a chunk recorded at the
    // same time as the tonemap's stay drawn, and the HUD in a chunk recorded before it is still hidden.
    uint64_t hud_frame;
    uint32_t hud_w, hud_h;
    // Last G-buffer in op order. Workers recording the composite can run before the draws that write its marks.
    uint64_t matl_frame;
    VkImage matl_classes, matl_normal;

    // ---- vk_exec_draw.c slots (draws, binds, dispatch): left empty by vk_exec.c
    const prog_t *prog;                  // OP_BIND_PROGRAM
    int32_t prog_stages;
    uint64_t prog_serial;                // the program's serial and stages at the bind (p_bind_program)
    p_prog_stage prog_st[3];
    NVNbufferRange vbuf[16];             // OP_BIND_VBUF
    p_bind_buf ubo[6][18], ssbo[6][16];  // OP_BIND_UBO / OP_BIND_SSBO per stage and index
    uint64_t tex[6][128], samp[6][128], img[6][32];   // OP_BIND_TEX / OP_BIND_SAMP / OP_BIND_IMG handles per stage

    // ---- vk_exec_xfer.c slots (render enable, conditional rendering): left empty by vk_exec.c
    int render_disabled;                 // OP_RENDER_ENABLE false or a failed OP_RENDER_COND: clears and draws skip
    p_render_cond render_cond;           // last OP_RENDER_COND
    int has_render_cond;
    // samples-passed counting (vk_exec_xfer.c): a reset since the last report, a report since the last reset, the game
    // reported twice without a reset (every draw counts from then on)
    int oq_counting, oq_reported, oq_keep;

    // ---- internal to vk_exec.c
    VkExecFrame fr;                      // counters of this context, added to vk_exec_frame at the end of a submission
    int split_draws, part_start;         // draws and dispatches since the last part; recorded at its start
    uint64_t part_t0;                    // replay time at its start
    void *views;                         // image views created for this command buffer (freed at its fence)
    int nviews, cap_views;
    int barrier_at;                      // recorded right after the last full barrier (-1: none yet)

    // Feedback loops (vk.h VkCtx.feedback, vk_exec_draw.c feedback_prepare). Learned targets are attached in
    // ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT; they stay in it across consecutive passes and go back to GENERAL at the next
    // full barrier that is not a pass begin.
    VkImage fbl_img[9];                  // images in the feedback layout now
    VkImageAspectFlags fbl_aspect[9];
    int nfbl;
    uint32_t fbl_mask;                   // attachments of the open pass in that layout: bit i colour i, bit 8 depth
    uint32_t fb_dirty;                   // attachments of the open pass written by a draw or clear since the pass began
                                         // or the last in-pass barrier
    const void *fb_fs;                   // feedback_scan's memo: fragment shader, texture bind serial, pass serial
    uint32_t fb_serial, fb_pass, fb_sampled;
    // barrier_merge (vk_exec.c barrier_merges): bmerge is TOTK_BARRIER_MERGE, read once when the context is reset;
    // pass_storage: a draw of the open pass may write a storage buffer or image; pass_merged: the open pass went on
    // through a game Barrier. Both are cleared by the full barrier of every pass begin (barrier_to).
    uint8_t bmerge, pass_storage, pass_merged;
    const void *bm_vs;                   // merge_guard's memo: vertex shader, texture bind serial, pass serial, answer
    uint32_t bm_serial, bm_pass, bm_hit;
    uint32_t tex_serial, fs_tex_serial, pass_serial;    // bumped by texture/image binds, FS texture binds and pass begin
    // TOTK_BIND_INC (vk_exec_draw.c): the slots the bind ops changed since this context's last prepared draw, cleared
    // by that draw; vk_exec_draw_new_cb and copy_state set every bit. pipe_gen: bumped by every write that changes
    // pipe (the state object and vertex input binds, OP_DEPTH_CLAMP, OP_RASTER_DISCARD, the target formats of
    // resolve_rt, copy_state); an equal value says pipe holds what it held then. fbl_serial: bumped whenever the images
    // in the feedback layout (fbl_img, nfbl) may have changed. Outside the copied state: each context counts its own.
    // pipe_dyn: the part of pipe_gen's bumps that changed only fields the pipeline key leaves out (pipe.ds, and pipe.poly
    // with its polygon mode unchanged: vk_pipeline.c gkey_fill reads neither), so pipe_gen - pipe_dyn moves with every
    // write a pipeline may depend on (TOTK_PIPE_KEYGEN, vk_exec_draw.c prepare_draw).
    VkExecDirty dirt;
    uint64_t pipe_gen, pipe_dyn;
    uint32_t fbl_serial;

    // ---- vk_exec_xfer.c: the occlusion query of the open pass and the queries closed since the last report or reset
    int oq_open;                         // slot of the active query, -1 none
    uint32_t *oq_seg, oq_nseg, oq_capseg;
    int oq_lost;                         // the segment missed a draw (ring full)

    struct VkExecDraw *draw;             // vk_exec_draw.c, made on the context's first draw op

    // ---- a chunk of a scanned submission (vk_exec.c): the scan's answers, taken in op order
    int chunked;                         // records a chunk: what depends on earlier chunks comes from the scan
    int plan_pass_start;                 // the plan hook is at a pass start; scan/sequential only, not queue state
    const VkExecUpd *upd;                // the submission's inline uniform updates
    const uint8_t *cond;                 // its RENDER_COND results (1 renders)
    const VkExecJob *jobs;               // its planned records (contact shadows, DLSS, frame generation)
    uint32_t njobs;
    uint32_t upd_n, cond_i, job_i;       // updates, results and records before the op being recorded
    uint32_t drop_n;                     // ops before it that may write uniform ranges (vk_usnap_drop_at)
    const uint32_t *wpos;                // the positions of the draws and dispatches among those ops (vk_exec_draw_writes)
    uint32_t wpos_i, wpos_end;           // the next of them, and the end of the chunk's
    uint32_t pos;                        // ops of the submission up to and with it (the scan's too)
    uint32_t pick_note;                  // the draw's number while the gloss key looks for its surface (vk_itempick.h), else 0
} VkExec;

#define VK_EXEC_STATE_BEGIN offsetof(VkExec, rt)
#define VK_EXEC_STATE_END offsetof(VkExec, fr)

// Begins dynamic rendering with the current targets unless a pass is open (a full memory barrier precedes it). Call
// before a draw or an attachment clear.
void vk_exec_pass_begin(VkExec *ex);
// Ends the open pass (no-op without one) and marks its targets GPU-written. Call before copies and dispatches.
void vk_exec_pass_end(VkExec *ex);
// Full memory barrier (all commands, all memory); ends the open pass first. Copies and dispatches order themselves with
// it. Skipped when nothing was recorded since the last one.
void vk_exec_barrier(VkExec *ex);
void vk_exec_feedback_cleared(const VkExec *ex, uint32_t slot);   // vk_exec_draw.c: drops a stale depth snapshot
int vk_exec_barrier_merge_on(void);   // TOTK_BARRIER_MERGE, read once (vk_exec.c barrier_merges)
// UpdateUniformBuffer overlays (vk_exec_draw.c): the copies into the real buffers that updates inside a pass left for
// the next barrier (barrier_to records them first), and a GPU write of another kind into [addr, addr+n) of this
// submission (a copy, a fill, a storage write), which retires the overlays it touches.
void vk_exec_ub_flush(VkExec *ex);
int vk_exec_ub_pending(const VkExec *ex);   // overlaid updates of ex's submission wait for their copies
void vk_exec_ub_foreign(VkExec *ex, uint64_t addr, uint64_t n);
void vk_exec_ub_perf(void);
// vk_texture.c (TOTK_TEX_ALIAS): commands that must run at the replay's current position. vk_exec_inline_begin returns
// the command buffer being recorded after a full barrier (an open pass is ended; *reopen says so), or VK_NULL_HANDLE
// when this thread is not recording a replay. vk_exec_inline_end begins the pass again when it was open.
// vk_exec_inline_buffer: a device buffer for transfers, destroyed when the submission completes.
VkCommandBuffer vk_exec_inline_begin(int *reopen);
void vk_exec_inline_end(int reopen);
// vk_exec_draw.c: forget what the command buffer being recorded has bound (pipeline, sets, dynamic state, vertex
// buffers): the replay continues in a new one (vk_sync_split).
void vk_exec_draw_new_cb(VkExec *ex);
// TOTK_DRAWCUT (0, 1 default, ab): per-draw work the replay can do without; vk_exec_drawcut_begin reads the switch at
// the start of each submission (vk_exec_record) into vk_drawcut, which the other threads only read.
extern int vk_drawcut;
void vk_exec_drawcut_begin(void);
void vk_exec_draw_flush(VkExec *ex);   // after a submission's or a chunk's recording: per-context counters into the summaries
// Everything a context's next draw reads may differ from its last prepared draw's (VkExec.dirt, pipe_gen, fbl_serial):
// its bound state was replaced or its command buffer state lost.
static inline void vk_exec_dirty_all(VkExec *ex) {
    __builtin_memset(&ex->dirt, 0xff, sizeof ex->dirt);
    ex->pipe_gen++, ex->fbl_serial++;
}
// vk_exec_draw.c: the fragment stage of the draw being recorded samples img through one of its bound combined
// textures (OP_BIND_TEX, the handles tex_info swaps; vk_dlaa.c vk_dlaa_skip_draw). Takes the texture lock.
int vk_exec_draw_samples(VkExec *ex, const GfxShader *fs, const VkTexImage *img);
// The recording threads of the chunked replay as this run read TOTK_REPLAY_WORKERS (0 off), -1 before the first
// submission read it (the settings menu shows it).
int vk_exec_replay_workers(void);
// vk_exec_draw.c, for the state scan of a chunked replay: the storage ranges the shaders of a draw (dispatch 0) or a
// dispatch at state s write, as {address, size} into out; their count, or -1 when there are more than max or a stage's
// shader is not known yet (no context has translated it). Reads uniform blocks through s->upd like a chunk.
int vk_exec_draw_writes(const VkExec *s, int dispatch, uint64_t (*out)[2], int max);
const GfxShader *vk_exec_draw_scan_fs(const VkExec *s);   // a chunked replay's scan: the bound program's fragment shader
// vk_exec_draw.c: the vertex and fragment shader of the last draw recorded into this command buffer (NULL: none yet).
void vk_exec_draw_shaders(const VkExec *ex, const GfxShader **vs, const GfxShader **fs);
VkBuffer vk_exec_inline_buffer(VkDeviceSize size);
// vk_exec.c: the stand-in a 3D BC render target is drawn through goes with its image (vk_exec_image_gone).
void vk_exec_bc_gone(VkImage image);
// vk_hdr.c: with TOTK_HDR=1, notes a draw into a presented window texture (vk_hdr_track: set by the first present).
extern int vk_hdr_track;
void vk_hdr_draw(VkExec *ex, const VkPipeInfo *info);
// Scissor 0 clipped to the render area of the open pass; extent 0: nothing to draw.
VkRect2D vk_exec_scissor(const VkExec *ex);
void vk_exec_noatt_dims(const VkExec *ex, uint32_t *w, uint32_t *h);   // pass size when no attachment is set
// Normally every target must have been rendered last frame to skip a pending draw. With any, one suffices.
// A recent depth alone cannot qualify new colour targets or, with pipe_icon_wait, square D32 passes
// with two or more colour targets.
int vk_exec_targets_recent(VkExec *ex, int any);
// The current pass's targets with their formats, extents and the frames they were last rendered in (diagnostics).
void vk_exec_targets_describe(VkExec *ex, char *buf, size_t cap);
int vk_exec_tfr_check(void);   // --probe-vkexec: a new target replaces a way of its own set; 1 when it does

extern VkExecFrame vk_exec_frame;
void vk_exec_frame_written(const tex_t *t);                    // vk_texture_gpu_written: t rendered or copied into
uint64_t vk_exec_recording_fence(void);                        // fence of the submission this thread records, else 0
uint32_t vk_exec_replay_pos(void);                             // the op this thread records in a chunk, else UINT32_MAX
// The part this thread records of a one-stream replay (maybe_split), as the commands recorded before it: 0 for the
// first part and outside a replay, growing with each part. Above 0 the upload batch runs after the parts already on
// the queue, not ahead of the whole submission; a write noted with a smaller mark is in one of them.
int vk_exec_part_mark(void);
// A chunk that is about to make a texture entry whose content depends on the textures at its storage (vk_texture.c
// entry_of): whether a chunk before it is still being recorded, and the wait until none is. The caller holds no lock
// but the texture lock, which it releases for the wait.
int vk_exec_chunk_behind(void);
void vk_exec_chunk_settle(void);
// Chunked colour-grade transitions: the scan only marks holds; recording settles them.
void vk_exec_color_grade_scan(const VkExec *ex);
void vk_exec_color_alias_live_set(const VkExec *ex);
int  vk_exec_color_alias_reset_plan(const VkExec *ex);   // 1: emit VK_JOB_COLOR_ALIAS_RESET
void vk_exec_frame_log(const tex_t *presented, uint64_t frame);

// TOTK_DUMP=<frame> (vk_dump.c): between presents frame-1 and frame, every pass's targets and every dispatch's storage
// images are copied out and written as PNGs to TOTK_DUMP_DIR (default "dump"), with passes.txt (targets, pipelines,
// textures, samplers) and images.txt (per image value statistics). The hooks run only when vk_dump_armed is set.
extern int vk_dump_armed;
void vk_dump_init(void);                 // reads the environment; vk_exec_record's first call
void vk_dump_pass_end(VkExec *ex);       // after vkCmdEndRendering
void vk_dump_draw(VkExec *ex, const VkPipeState *s, VkPipeline p, const VkPipeInfo *info);   // after a draw's binds
void vk_dump_dispatch(VkExec *ex, const GfxShader *cs, VkPipeline p, const VkPipeInfo *info, const p_dispatch *d);
void vk_dump_copy(VkExec *ex, uint32_t op, const void *payload);   // before a copy or texture clear is replayed
void vk_dump_present(uint64_t frame);    // vk_be_present: waits for the dump frame's copies and closes the logs

// c0, the NVN driver constant bank of one stage (vk_exec_draw.c; TOTK_FIX_C0=0 binds zeros instead): bank is
// VK_C0_BYTES, stage an NVN stage (0 vertex, 1 fragment, 5 compute), ssbo and ubo the 16 bound slots of that stage.
#define VK_C0_BYTES 0x800u
void vk_c0_fill(uint8_t bank[VK_C0_BYTES], int stage, const p_bind_buf ssbo[16], const p_bind_buf ubo[16],
                const uint32_t dispatch[3], uint32_t base_instance);

// Handler hooks. vk_exec.c defines both WEAK: they stop with rt_fatal naming the op.
// vk_exec_draw.c: OP_DRAW, OP_DRAW_IDX, OP_DISPATCH, OP_BIND_* (program, state, vattr, vstream, vbuf, ubo, ssbo, tex,
// samp, img), OP_UPDATE_UB, OP_DRAW_IDX_IND, OP_DISPATCH_IND. payload: nvn_op_payload of the record.
void vk_exec_op_draw(VkExec *ex, uint32_t op, const void *payload);
int vk_exec_bind(VkExec *ex, uint32_t op, const void *payload);   // a bind op's writes into ex; 1: VkExecDraw.bind_gen
// The aspect a sampled view of img reads (vk_exec_draw.c get_view): stencil for a view in STENCIL depth-stencil mode.
VkImageAspectFlags vk_exec_view_aspect(const VkTexImage *img, const view_t *v, int hv);
VkImageView vk_exec_target_view(const VkTexImage *img, VkFormat format, VkImageViewType type, uint32_t aspect,
                                uint32_t level, uint32_t base, uint32_t layers, int blocks);   // kept for the image's life
// vk_exec_xfer.c: OP_COPY_B2B, OP_COPY_B2T, OP_COPY_T2B, OP_COPY_T2T, OP_CLEAR_TEX, OP_SIGNAL_EVENT, OP_REPORT_COUNTER,
// OP_RESET_COUNTER, OP_RENDER_ENABLE, OP_RENDER_COND, OP_CLEAR_BUF.
void vk_exec_op_xfer(VkExec *ex, uint32_t op, const void *payload);
// vk_dlaa.c: once DLSS has scaled the scene this frame, passes larger than the scene's light target vk_dlaa_swap_img
// sample DLSS's output vk_dlaa_swap_view in its place, so the game's scaling draw scales DLSS's picture.
extern const VkTexImage *vk_dlaa_swap_img;
extern VkImageView vk_dlaa_swap_view;
// The state scan's part of the transfer ops: render enable, conditional rendering (returns the condition: 1 renders),
// samples-passed counting state and the pending reports conditions read. Returns 1 for every other op.
// The state scan of a chunked replay (vk_exec.c): the textures op uses go live in replay order (vk_texture_revive); pos:
// the op's place in the submission. 1 when one of them has no entry yet.
int vk_exec_xfer_revive(uint32_t op, const void *payload, uint32_t pos);
int vk_exec_xfer_scan(VkExec *ex, uint32_t op, const void *payload);
// The guest memory a COPY_B2B, COPY_T2B or CLEAR_BUF op makes the GPU write, as far as the scan can tell without the
// texture's image: [*addr, *addr + return value).
uint64_t vk_exec_xfer_written(const VkExec *ex, uint32_t op, const void *payload, uint64_t *addr);
// vk_contact.c, a row of vk_fx_hooks (vk_pass.c): in replay order at a pass about to begin (pass 1: its targets
// resolved, no pass open) or a dispatch or copy about to be recorded (pass 0); 1: a march is due (j).
int vk_contact_plan(const VkExec *ex, int pass, VkExecJob *j);
void vk_contact_exec(VkExec *ex, const VkExecJob *j);
// vk_exec_xfer.c, samples-passed counting: a draw about to be recorded in the open pass (begins an occlusion query
// when counting and none is active), and the open pass about to end (ends the active query).
void vk_exec_oq_draw(VkExec *ex);
void vk_exec_oq_pass_end(VkExec *ex);
void vk_exec_oq_forget(VkExec *ex);
void vk_exec_oq_flush(VkExec *ex);    // the end of a chunk: its closed queries counted as a segment without a report   // vk_exec_xfer_shutdown: the context's queries belonged to the old pool
// vk_exec.c: fn on every recording context (teardown, the device idle).
void vk_exec_contexts(void (*fn)(VkExec *ex));
