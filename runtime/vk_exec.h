// The replay: what the game recorded into its command buffers becomes Vulkan commands. A VkExec is one place that records:
// the console's queue state as the ops so far left it, and what its own command buffer has. A submission replayed in one
// stream uses one; in chunks (vk_chunks.c) every thread has its own, and they share nothing but tables with a lock.
//
// Who takes which op: vk_exec.c walks them (ops_next, vk_exec_int.h) and keeps the fixed-function state, vk_bind.c the
// binds, vk_passes.c has targets, passes and barriers, vk_exec_draw.c draws and dispatches, vk_exec_xfer.c copies, clears,
// counters and events. They are declared here by file.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "nvn_api.h"
#include "vk.h"
#include "vk_frame.h"
#include "vk_prof.h"
#include "vk_samples.h"

// ---- what the next draw has to look at

// Dynamic state that changed since it was last recorded. The ops set it, vk_drawstate.c clears what it recorded.
enum {
    VK_EXEC_DIRTY_VIEWPORT = 1 << 0,        // with the depth range
    VK_EXEC_DIRTY_SCISSOR = 1 << 1,
    VK_EXEC_DIRTY_DEPTH_BIAS = 1 << 2,
    VK_EXEC_DIRTY_BLEND_CONST = 1 << 3,
    VK_EXEC_DIRTY_STENCIL = 1 << 4,         // masks and references
    VK_EXEC_DIRTY_ALL = (1 << 5) - 1,
};

// Slots that got other contents, a bit each, by stage. Binding the same again sets none.
typedef struct {
    uint32_t prog;                          // not 0: another program, or for other stages
    uint32_t ubo[6], ssbo[6];
    uint64_t tex[6][2];
    uint32_t img[6];
    uint32_t vbuf;
} VkExecDirty;

// ---- targets

// A render target of the game with the image it is drawn into, good for one command buffer.
typedef struct VkExecTarget {
    const tex_t *tex;                       // the game's; NULL: the slot is empty
    VkImage image;                          // null: empty, or nothing Vulkan can draw into
    VkFormat format;                        // of the view, which may read the image's texels as another format
    VkImageViewType view_type;              // 2D, or an array of them
    VkImageAspectFlags aspect;
    uint32_t level, base_layer, layers;     // the layers of a 3D image are its slices
    uint8_t is3d;
    uint8_t blocks;                         // compressed, drawn into a block at a time (VkTexImage.block_views)
    uint32_t width, height, samples;        // of the level; in blocks where blocks is set
    int32_t nvn_format;
    const VkTexImage *img;
    VkImageView stand_in;                   // not null: image is a stand-in for img (vk_standin.h), and this its view
    uint8_t scale;                          // VkTexImage.scale
} VkExecTarget;

// ---- counts of a frame, for TOTK_TRACE=gfx and the performance lines. Only numbers of 64 bits: they are summed as such

typedef struct {
    uint64_t passes, draws_seen, draws, clears, copies, dispatches, submits;
    uint64_t barrier_bit[8];                // the game's barriers, by the bits of NVN they carry
    uint64_t barrier_merged;                // of them, those the open pass went on through
    uint64_t barrier_undone;                // passes that had to end later after all, for a draw's reads: of
    uint64_t undone_color, undone_depth;    //   a colour target, the depth
    uint64_t pass_end_rt, pass_end_barrier; // why passes ended: other targets, a barrier of the game's
    uint64_t fb_draws, fb_barriers, fb_restarts, fb_layouts, fb_splits;     // draws that sample their own pass (feedback.h):
                                            // how many, barriers inside a pass, passes begun again, layout changes, draws cut
} VkExecFrame;
extern VkExecFrame vk_exec_frame;

// ---- our own work between the game's ops

// The effects are planned in the order of the ops, by whoever goes through them first (the scan, when a submission is
// recorded in chunks), and recorded where they were planned for. A job carries what the planning saw.
enum {
    VK_JOB_CONTACT,         // contact shadows (vk_contact.c)
    VK_JOB_SCENE_DEPTH,     // the scene's depth is kept, for the upscaler and frame generation (vk_dlaa.c)
    VK_JOB_DLSS,            // the upscaler runs (vk_dlaa.c)
    VK_JOB_FG_HUD,          // the picture before the HUD is kept, for frame generation (vk_dlaa.c)
    VK_JOB_SCENE_FX,        // effects on the lit scene (vk_scene.c)
    VK_JOB_COLOR_GRADE,     // vk_color_grade.c
    VK_JOB_COLOR_ALIAS_RESET, // the colour grade's stand-in for the scene ends with the frame (vk_scene.c)
    VK_JOB_SCENE_LATE,      // effects on the finished scene, before the glow is taken from it (vk_scene.c)
    VK_JOB_SCENE_SUN,       // ray-traced sun shadows into the sunlight, before it is applied (vk_scene.c)
    VK_JOB_ENV_COLOR,       // the block with the sky's colours is changed, and put back (vk_skycolor.c)
    VK_JOB_WATER,           // water in the G-buffer before it is lit (vk_water.c)
    VK_JOB_WET_KEEP,        // the normals are kept, for wet surfaces (vk_wet.c)
    VK_JOB_GAME_AO,         // the game's own ambient occlusion is made weaker or stronger (vk_game_ao.c)
    VK_JOB_SCENE_LAMPS,     // the ambient target is copied before the game's light volumes add to it (vk_scene.c)
};

// Targets the plan did not meet have no img. "Lighting pass" is the game's deferred one, with its eight targets.
typedef struct VkExecJob {
    const void *op;                         // it comes before this one,
    uint32_t pos;                           // which has this number (VkExec.pos): one address can come more than once
    int kind;                               // VK_JOB_*
    uint8_t hook;                           // the effect that planned it: its row in vk_fx_hooks (vk_pass.c)
    int chunk;                              // the one that records it

    VkExecTarget scene, depth;              // the scene's colour and linear depth. DLSS: the target of the game's own scaling,
                                            // tex NULL: scaled in place. Frame generation: the picture
    VkExecTarget sun;                       // the lighting at half size: alpha is the sun's visibility, blue the game's
                                            // ambient occlusion
    VkExecTarget amb, lamps;                // the lighting pass's third target, first layer (ambient light and the lamps'
                                            // diffuse), and the quarter-size image of the lamps (vk_pass_is_lamp_light).
                                            // Water: the lit scene and linear depth at half size, both without the water
    VkExecTarget fog_in, fog_t, half_depth; // its second, fifth and eighth: the light that fog adds, how much of the
                                            // surface's it lets through (alpha), linear depth at half size. The game then
                                            // has surface * fog_t + fog_in
    VkExecTarget interior;                  // green is 1 where the game lights an interior (vk_pass_is_interior_mask)
    VkExecTarget albedo, normal;            // of the G-buffer: slots 1 and 3
    VkExecTarget obj_id, hw_depth;          // slot 0, the class of what is drawn, and the depth buffer
    VkExecTarget sky_cube;                  // the game's cube of the surroundings
    VkExecTarget shadow;                    // the sun's cascades: four layers of D16, with their matrices in fr
    VkExecTarget encl;                      // contact shadows: the game's cube of what is enclosed (vk_pass_is_enclosure)
    VkFrame fr;                             // the game's camera and light blocks, by name
    float view[12];                         // world to view, three rows
    float pc[16];                           // contact shadows: the push constants
    float reproj[16];                       // from this view to the last scene's clip space, by rows,
    uint8_t reproj_ok;                      // if there was a last scene
    uint64_t at;                            // ENV_COLOR: the block's address,
    uint8_t phase;                          // and 1 to change it, 2 to put it back
    uint8_t gamelights;                     // SCENE_LATE: the list of the game's lamps to use (vk_gamelights.c)
    uint8_t part;                           // SCENE_LATE and DLSS: the particles to draw (vk_particles.c), 0: none
} VkExecJob;

// The game's inline update of a uniform block: [lo, hi) becomes data (vk_ubupdate.h)
typedef struct { uint64_t lo, hi; const uint8_t *data; } VkExecUpd;

// ---- the recording context

struct VkExecDraw;
struct VksSel;
struct VkTransient;

// From rt up to fr is the console's queue state, which goes from one submission, or chunk, to the next as a whole
// (VK_EXEC_STATE_BEGIN, _END). The rest belongs to the place that records.
typedef struct VkExec {
    // ---- this command buffer
    VkCommandBuffer cb;
    uint64_t fence;                         // what the timeline will say when the submission is done
    int recorded;                           // commands in it so far: whoever records adds his own
    int in_pass;                            // rendering has begun
    uint32_t fx_end;                        // effects waiting for the end of the open pass, rows of vk_fx_hooks
    uint8_t hwrt_pass_cap, hwrt_xfb_active; // ray tracing takes this pass's triangles; and is doing so now (vk_hwrt.c)
    uint32_t dirty;                         // VK_EXEC_DIRTY_*
    VkPassMark *mark;                       // of the open pass, for the report after a lost device (vk_crumbs.c), or NULL
    uint64_t mark_draws0;                   // draws there were when it began
    uint32_t mark_passes, mark_dispatches;  // marked in this submission
    VkProfSpan prof_span;                   // the open pass in the GPU profile,
    uint64_t prof_draws0;                   // and the draws there were

    // ---- targets and the pass
    p_set_rt rt;                            // as the game set them
    int rt_resolved;                        // 1: color and depth are what rt says
    VkExecTarget color[8], depth;
    uint32_t pass_w, pass_h, pass_layers;   // of the open pass, or the next
    uint32_t pass_scale;                    // times this are the game's viewports and scissors
    int pass_noatt;                         // no attachments: as large as the draws need (vk_exec_noatt_dims)
    VkFormat pass_color[8], pass_depth, pass_stencil;
    uint32_t pass_ncolor, pass_samples;

    // ---- fixed-function state
    float vp[16][6];                        // x, y, width, height, near, far
    int has_vp;                             // 0: never set, the whole target
    p_scissor scissor;
    int has_scissor;                        // 0: never set, no limit
    float depth_range[2];                   // in place of the viewports' near and far
    uint32_t st_vmask[2], st_wmask[2], st_ref[2];       // stencil, front and back: compare mask, write mask, reference
    float point_size;                       // 0: never set, which is 1
    p_poly_offset poly_offset;
    p_prim_restart prim_restart;
    float blend_color[4];
    int64_t copy_stride;                    // bytes a row, of copies between buffers and textures
    // All a pipeline depends on. Whoever changes it moves pipe_gen: vk_bind.c, vk_exec.c for the depth clamp and raster
    // discard, vk_passes.c for the formats and samples of a pass.
    VkPipeState pipe;
    uint8_t ans_ok, ans_attr[16], ans_frag[8];  // what the translator is told of pipe: types of the vertex attributes (ans_ok
                                            // bit 0) and of the fragment outputs (bit 1). A cleared bit: not looked up yet
    // Some effects need to know what the ops before did. As state, the scan hands a chunk the answer, and no thread needs to
    // wait for another's draws.
    uint64_t hud_frame;                     // the frame, plus one, whose tone mapping of the world has passed: the HUD
    uint32_t hud_w, hud_h;                  // begins. And its size (vk_hud_hide.c)
    uint64_t matl_frame;                    // the last G-buffer with marked surfaces: the frame,
    VkImage matl_classes, matl_normal;      // and two of its images (vk_matlayer.c)

    // ---- what is bound
    const prog_t *prog;
    int32_t prog_stages;
    uint64_t prog_serial;                   // of the program when it was bound: the game may change it afterwards
    p_prog_stage prog_st[3];
    NVNbufferRange vbuf[16];
    p_bind_buf ubo[6][18], ssbo[6][16];     // by stage (NVN_STAGE_*)
    uint64_t tex[6][128], samp[6][128], img[6][32];     // handles

    int render_disabled;                    // the game switched rendering off, or its condition was not met
    VkSamplesMode samples;                  // whether draws count what passes the depth test (vk_samples.h)

    // ---- of this place alone
    VkExecFrame fr;                         // added to vk_exec_frame at the end
    int split_draws, part_start;            // the part being recorded, of a submission sent in parts (vk_exec.c): draws in
    uint64_t part_t0;                       // it, commands before it, and when it began
    int barrier_at;                         // recorded after the last full barrier; -1: there was none

    // Images in the layout for sampling what is drawn into (feedback.h). They stay in it from pass to pass, until a full
    // barrier outside of one.
    VkImage fbl_img[9];
    VkImageAspectFlags fbl_aspect[9];
    int nfbl;
    uint32_t fbl_mask;                      // of the open pass's attachments: bit i colour i, bit 8 the depth
    uint32_t fb_dirty;                      // the same bits: written since the pass began or its last barrier inside
    uint8_t bmerge;                         // a pass may go on through a barrier of the game's (TOTK_BARRIER_MERGE)
    uint8_t pass_storage, pass_merged;      // of the open pass: a draw may have written a buffer or image; it went on so

    // Numbers that move with a change, to tell that nothing did.
    uint32_t tex_serial, fs_tex_serial, pass_serial;    // texture and image binds, those of the fragment stage, passes
    uint64_t pipe_gen;                      // pipe
    uint32_t fbl_serial;                    // fbl_img
    VkExecDirty dirt;                       // since the last draw here

    VkSamplesRun counted;                   // samples since the last report or reset
    struct VksSel *sel;                     // vk_shader_sel.c's, made when first needed, as is
    struct VkExecDraw *draw;                // vk_exec_draw.c's

    // ---- a chunk: what the scan found out, for the ops it holds
    int chunked;                            // 0: one stream, and none of this
    const VkExecUpd *upd;                   // the submission's inline updates; before the current op are upd_n
    const uint8_t *cond;                    // how its conditions came out, 1: render; cond_i
    const VkExecJob *jobs;                  // our own work in it, njobs in all; job_i
    uint32_t njobs;
    uint32_t upd_n, cond_i, job_i;
    uint32_t drop_n;                        // ops before that may write uniform blocks on the GPU (vk_usnap_drop_at)
    const uint32_t *wpos;                   // the numbers of the draws and dispatches among those; the next one, and where
    uint32_t wpos_i, wpos_end;              // the chunk's end
    uint32_t pos;                           // the number of the current op in the submission, from 1. The scan has it too
    uint32_t pick_note;                     // the draw being looked at while the gloss key searches (vk_itempick.h), or 0
} VkExec;

#define VK_EXEC_STATE_BEGIN offsetof(VkExec, rt)
#define VK_EXEC_STATE_END offsetof(VkExec, fr)

// Nothing the last draw here found can be relied on: the state came from elsewhere, or the command buffer is another.
static inline void vk_exec_dirty_all(VkExec *ex) {
    __builtin_memset(&ex->dirt, 0xff, sizeof ex->dirt);
    ex->pipe_gen++, ex->fbl_serial++;
}

// ---- vk_exec.c

void vk_exec_contexts(void (*fn)(VkExec *ex));      // every place that records; the device is idle
void vk_exec_frame_log(const tex_t *presented, uint64_t frame);
void vk_exec_frame_written(const tex_t *t);         // drawn or copied into in this frame

// What this thread is recording: for the memory and texture code, which has no VkExec.
uint64_t vk_exec_recording_fence(void);             // 0: nothing
uint32_t vk_exec_replay_pos(void);                  // the op, in a chunk; UINT32_MAX elsewhere
// Of a submission sent in parts, the commands before the current part. Uploads run between the parts: after those already
// sent, so after every write noted with a smaller number. 0: the first part, or nothing.
int vk_exec_part_mark(void);

// Commands from the texture code in the middle of the replay (vk_texfirst.c). Begin gives the command buffer behind a full
// barrier, outside of any pass; null: this thread records nothing. End begins the pass again that was open.
VkCommandBuffer vk_exec_inline_begin(int *reopen);
void vk_exec_inline_end(int reopen);
VkBuffer vk_exec_inline_buffer(VkDeviceSize size);  // for copies, gone when the submission is done

// ---- vk_chunks.c

int vk_exec_replay_workers(void);                   // threads; 0: none, -1: not decided before the first submission
// For a texture that depends on what others at the same memory hold: is a chunk before this one still being recorded, and the
// wait until none is. With no lock held but the textures', which is given up meanwhile.
int vk_exec_chunk_behind(void);
void vk_exec_chunk_settle(void);
// The colour grade's stand-in for the scene (vk_color_grade.c vk_color_alias_*). scanned: the scan met the draw it starts
// at. due, asked by a plan at a G-buffer pass: it may still be in use, and VK_JOB_COLOR_ALIAS_RESET is to end it.
void vk_exec_alias_scanned(const VkExec *s);
int vk_exec_alias_due(const VkExec *ex);

// ---- vk_passes.c, vk_target.c, vk_views.c

void vk_exec_pass_begin(VkExec *ex);                // with the targets set, behind a full barrier; unless one is open
void vk_exec_pass_end(VkExec *ex);                  // if one is open. Its targets count as written by the GPU
// Everything before is done and visible to everything after. Ends the pass; nothing if there was no command since the last.
void vk_exec_barrier(VkExec *ex);
int vk_exec_barrier_merge_on(void);                 // TOTK_BARRIER_MERGE
VkRect2D vk_exec_scissor(const VkExec *ex);         // the game's, inside the pass; no extent: nothing would be drawn
void vk_exec_noatt_dims(const VkExec *ex, uint32_t *w, uint32_t *h);
// Were the targets drawn into last frame too? If so a draw that must wait for its pipeline is better left out than waited
// for. any: one of them is enough. The depth alone never is for colour targets that are new.
int vk_exec_targets_recent(VkExec *ex, int any);
void vk_exec_targets_describe(VkExec *ex, char *buf, size_t cap);       // for the log
// The view of a level and layers of an image, made once and kept as long as the image. blocks: VkExecTarget.blocks
VkImageView vk_exec_target_view(const VkTexImage *img, VkFormat format, VkImageViewType type, uint32_t aspect,
                                uint32_t level, uint32_t base, uint32_t layers, int blocks);
VkImageAspectFlags vk_exec_view_aspect(const VkTexImage *img, const view_t *v, int hv);     // what a shader reads through v
void vk_exec_bc_gone(VkImage image);                // vk_standin.c: its stand-ins go too

// ---- vk_exec_draw.c, vk_bind.c, vk_bufdesc.c

void vk_exec_op_draw(VkExec *ex, uint32_t op, const void *payload);     // draws, dispatches, binds and uniform updates
void vk_exec_bind(VkExec *ex, uint32_t op, const void *payload);
void vk_exec_draw_new_cb(VkExec *ex);               // nothing is bound any more: another command buffer, or we bound our own
struct VkTransient *vk_exec_transient(VkExec *ex);  // memory and sets for this command buffer (vk_transient.h)
void vk_exec_draw_begin(void);                      // a submission begins
void vk_exec_draw_flush(VkExec *ex);                // a submission or chunk is recorded: its counts go to the others'
void vk_exec_draw_shaders(const VkExec *ex, const GfxShader **vs, const GfxShader **fs);    // of the last draw, or NULL
int vk_exec_draw_samples(VkExec *ex, const GfxShader *fs, const VkTexImage *img);   // fs reads img through what is bound

// For the scan, which translates nothing: the bound fragment shader, and the storage a draw (or dispatch) may write, as
// address and size. -1: more than max, or a shader nobody has yet.
const GfxShader *vk_exec_draw_scan_fs(const VkExec *s);
int vk_exec_draw_writes(const VkExec *s, int dispatch, uint64_t (*out)[2], int max);

// The constants the console's driver gives every stage, as c0: where the bound buffers are, and the size of a dispatch.
#define VK_C0_BYTES 0x800u
void vk_c0_fill(uint8_t bank[VK_C0_BYTES], int stage, const p_bind_buf ssbo[16], const p_bind_buf ubo[16],
                const uint32_t dispatch[3], uint32_t base_instance);

// ---- feedback.c

const VkTexImage *vk_exec_snapshot_of(const VkExec *ex, VkImage image);     // the copy this draw samples in its place, or NULL
void vk_exec_feedback_cleared(const VkExec *ex, uint32_t slot);     // attachment slot was cleared: its copy is out of date

// ---- vk_ubupdate.c

// Updates inside a pass wait for its end; draws in between read them from elsewhere.
void vk_exec_ub_flush(VkExec *ex);                  // the pass is over: they are written
int vk_exec_ub_pending(const VkExec *ex);
void vk_exec_ub_foreign(VkExec *ex, uint64_t addr, uint64_t n);     // the GPU writes there itself: they no longer count
void vk_exec_ub_perf(void);

// ---- vk_exec_xfer.c

void vk_exec_op_xfer(VkExec *ex, uint32_t op, const void *payload);
// For the scan. xfer_scan: 1 unless the op is a condition that says not to render. xfer_revive: the textures of a copy come
// back into use at op pos; 1 when one of them has yet to be made. xfer_written: the memory a copy writes, its size.
int vk_exec_xfer_scan(VkExec *ex, uint32_t op, const void *payload);
int vk_exec_xfer_revive(uint32_t op, const void *payload, uint32_t pos);
uint64_t vk_exec_xfer_written(const VkExec *ex, uint32_t op, const void *payload, uint64_t *addr);
// Counting samples: before a draw, before the pass ends, at the end of a chunk
void vk_exec_oq_draw(VkExec *ex);
void vk_exec_oq_pass_end(VkExec *ex);
void vk_exec_oq_flush(VkExec *ex);

// ---- effects the replay asks directly

int vk_contact_plan(const VkExec *ex, int pass, VkExecJob *j);      // vk_contact.c, a row of vk_fx_hooks (vk_pass.h)
void vk_contact_exec(VkExec *ex, const VkExecJob *j);
extern int vk_hdr_track;                            // vk_hdr.c: draws into the window's picture are to be told
void vk_hdr_draw(VkExec *ex, const VkPipeInfo *info);
// vk_dlaa.c: the upscaler has run. Passes larger than the scene that sample this image get that view, so the game's own
// scaling is given the finished picture.
extern const VkTexImage *vk_dlaa_swap_img;
extern VkImageView vk_dlaa_swap_view;

// A picture of every step of a frame (vk_dump.c, TOTK_DUMP). To be called only while armed.
extern int vk_dump_armed;
void vk_dump_init(void);
void vk_dump_pass_end(VkExec *ex);                  // rendering has ended
void vk_dump_draw(VkExec *ex, const VkPipeState *s, VkPipeline p, const VkPipeInfo *info);
void vk_dump_dispatch(VkExec *ex, const GfxShader *cs, VkPipeline p, const VkPipeInfo *info, const p_dispatch *d);
void vk_dump_copy(VkExec *ex, uint32_t op, const void *payload);    // before it is recorded
void vk_dump_present(uint64_t frame);
