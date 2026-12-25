// Draws, binds and dispatches of the Vulkan op-stream replay: the strong
// vk_exec_op_draw behind vk_exec.c's weak hook. The bind ops fill the VkExec slots; a draw opens the pass, resolves the
// bound program to translated shaders (the translator's answers come from the bound state), asks vk_pipeline.c for the
// pipeline, pushes (or allocates) set 0 as VkPipeInfo.bindings says and records the dynamic state, vertex and index
// buffers and the draw. A dispatch ends the pass and does the same for the compute shader. UPDATE_UB is a buffer copy
// from transient memory between full barriers.
//
// Per command buffer the replay keeps transient memory (support buffers, copied uniform ranges, generated indices),
// descriptor pools, image views and the storage-buffer ranges the GPU may write; all of it is freed, and the ranges are
// reported with vk_gpu_written, from one completion callback once the submission's fence is done (the write watch
// does not see GPU writes). The memos and per-command-buffer state belong to one recording context (VkExecDraw); the
// tables the contexts of a chunked replay share (stand-ins, depth twins, views) take their own locks.
//
// Provenance: the op semantics (bind ops, program and slot conventions, draw and dispatch flow, vertex streams with a
// zeroed buffer for unbound ones) follow MacNativeGames games/totk/third_party/d2r_gfx/gfx/nvn/nvn_mtl.m:7409-7460,
// 9365-9488, 9489-9921, 10013-10079 @ b75be8cf (MIT, Copyright (c) 2026 jhaizhou); the uniform-buffer spans, texture and
// sampler descriptor lookups and the dispatch flow follow LAS Recomp runtime/nvn/vulkan/exec.c:1851-1908, 2300-2516
// @ da35b83a (MIT, Copyright (c) 2026 Peiikai). The support buffer layout is Ryujinx's SupportBuffer.cs (MIT).
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shader_groups.h"
#include "garments.h"
#include "cfg.h"
#include "host.h"
#include "input.h"
#include "nvn_api.h"
#include "nvn_hmap.h"
#include "vk.h"
#include "vk_exec.h"
#include "coop_core.h"
#include "platform/platform.h"
#include "vk_dlaa.h"
#include "vk_scene.h"
#include "vk_hwrt.h"
#include "vk_rt_mat.h"
#include "vk_rt_shader.h"
#include "vk_msaa.h"
#include "vk_pass.h"
#include "vk_matlayer.h"
#include "vk_uboverlay.h"
#include "vk_transient.h"
#include "vk_views.h"
#include "vk_shader_sel.h"
#include "vk_binds.h"
#include "vk_color_grade.h"
#include "memx.h"

#define MAX_BINDINGS 128
#define MAX_DESC 1024
#define CHUNK_BYTES (4u << 20)
#define SUPPORT_BYTES 1552u   // Ryujinx SupportBuffer (std140): alpha_test, is_bgra[8], viewport_inverse, viewport_size, ...;
                              // 1408 pcss, 1424 shadow_spread, 1440 pcss_depth and 1456 pcss_scale (translator patches 0010,
                              // 0011, 0017), 1472 HDR (support_fill), 1488..1551 colour grading (vk_color_grade.c)
#define SUP_IN 12             // support_in: viewport size, point size, pcss_depth and pcss_scale per cascade, pcss.x
#define ONESHOT_WAIT_MS 30000u   // prepare_draw: how long a one-shot draw waits for its pipeline before it is skipped

enum { W_PROGRAM, W_SHADER, W_PIPELINE, W_NO_VS, W_INDEX, W_UB, W_BIND, W_SSBO_ALIGN, W_SSBO_SLOT, W_RESTART, W_INDIRECT, W_PROGRAM_SET, W_COUNT };

static void warn_once(int key, const char *fmt, ...) {
    static volatile int32_t seen[W_COUNT];
    if (__atomic_exchange_n(&seen[key], 1, __ATOMIC_RELAXED)) return;
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    rt_log("vk: %s (logged once)", msg);
}

// State of the command buffer being recorded that the Vulkan command buffer itself holds.
typedef struct {
    VkPipeline pipe[2];                  // bound per bind point: 0 graphics, 1 compute
    VkPipeState st;                      // the state vk_pipeline_set_dynamic last recorded
    int st_valid;
    int st_pm;                           // st equals PipeMemo.s (set where both were the draw's state, cleared at
                                         // every write of PipeMemo): TOTK_BIND_INC skips the compare of st
    int dyn_valid;                       // vk_pipeline_set_dynamic_delta's record of this command buffer's dynamic state
                                         // holds (TOTK_DYN_DELTA); pipeline binds keep it, the memset clears it
    uint32_t vmask;                      // the vertex bindings st's vertex input reads (valid with st_valid)
    uint32_t vres;                       // the streams whose vb entry was resolved from vin (others: the zero buffer)
    VkBuffer vb[17];                     // vertex buffers last bound
    VkDeviceSize vo[17], vsz[17], vstr[17];
    int vcls[17];                        // their pool class and pool record, for the census
    void *vpool[17];
    NVNbufferRange vin[16];              // the ranges they were resolved from, under vk_mem_gen vgen
    uint64_t vgen;
    int vb_valid;
    uint32_t cloth;
    uint8_t support[SUPPORT_BYTES];      // last support buffer and where it lives
    float sup_in[SUP_IN];                // the support_fill arguments it was filled from
    VkBuffer sup_buf;
    VkDeviceSize sup_off;
    int sup_valid;
    uint8_t c0[3][VK_C0_BYTES];          // last c0 bank per stage (vertex, fragment, compute) and where it lives
    VkBuffer c0_buf[3];
    VkDeviceSize c0_off[3];
    int c0_valid[3];
    struct { p_bind_buf ssbo[16], ubo[16]; uint32_t dim[3], binst; } c0_in[3];   // what vk_c0_fill read for c0[k]
    int last_valid;                      // VkExecDraw.last is a draw of this command buffer
} CbState;

// TOTK_DYN_DELTA (prepare_draw): the mode and, for the perf line, the set_dynamic calls, the commands they recorded
// (a full call counts 1) and the calls that recorded none.
static struct { int mode; uint64_t calls, cmds, empty; } DD = {-1};

// TOTK_PIPE_KEYGEN and TOTK_PIPE_VI (prepare_draw, pk_keygen and pk_vi): the modes (0 off, 1 on, 2 ab, 3 check; -1 not
// read) and, in check mode, a census of the pipeline step logged every 600 frames: draws that reached it, took the memo
// by pipe_gen, could take it by the key generation alone (dyn), had a key field written (key), had another shader,
// primitive or draw field than the memo (fields) or no memo (nomemo); the dyn draws compared with the full path and
// those whose state or pipeline differed, or whose full lookup was still pending; of the dyn draws whose recorded state
// equalled the memo's (the on side's kg_st), those compared at the dynamic state step (st_checked), where the on side's
// two-field compare answered otherwise than the full compare (st_short), and where the recorded state with only the
// two fields patched, as the on side keeps it, differs from the full state (st_patch).
static struct {
    int mode, vi_mode;
    uint64_t frame, frames;
    uint64_t steps, take, dyn, key, fields, nomemo, checked, st_differ, info_differ, pending;
    uint64_t st_checked, st_short, st_patch;
} PK = {-1, -1};

// Uniform updates of the submission being replayed that stay in their pass (op_update_ub, TOTK_UB_OVERLAY): the
// bookkeeping of vk_uboverlay.h, whose submission it is, and the counts of the perf line.
static struct {
    int mode;                  // rt_knob: 0 off, 1 on, 2 ab; -1 unread
    uint64_t fence;            // the submission the bookkeeping belongs to
    UboOverlay u;
    struct { uint64_t updates, kept, kept_out, flushes, copies, binds, merged, reused, mixed, in_pass, out_pass, early; } c;
} OV = {.mode = -1};

// The inline uniform updates of the submission being replayed (upd_note).
#define UPD_N 4096
typedef struct {
    uint64_t fence;                      // the submission the entries belong to
    uint32_t n;                          // updates noted in it
    VkExecUpd u[UPD_N];
} UpdRing;

// The image and the levels [l0, l1) and layers [a0, a1) a texture's view covers.
typedef struct { VkImage image; uint32_t l0, l1, a0, a1; } SubRange;

// The subresource a texture handle samples (feedback_scan).
#define FM_N 8192
typedef struct { uint64_t h, tok; uint32_t gen; SubRange r; } FbMemo;

// Sampled-texture descriptors per (handle, resource type, separate) (tex_info_lookup). One cache line, fetched
// ahead by bind_ahead. The layout is not kept: a hit sets it from image (in_fbl).
// TOTK_TEXCHK_PUSH (tex_info_lookup's td_check): wg is the entry's write generation after its last full storage check
// (vk_texture_push_base); push packs VK_TEXCHK_* (bits 0-1), the number of 2 MiB regions of its storage minus one
// (2-3), the low 7 bits of the submission of its last full check (4-10) and the first region (11-28, address >> 21).
#define TD_N 8192
typedef struct {
    uint64_t h, tok;
    uint32_t gen, epoch, sgen;
    uint16_t type;
    uint8_t separate, valid;
    VkImage image;
    VkSampler sampler;
    VkImageView view;
    uint32_t wg, push;
} TexMemo;
_Static_assert(sizeof(TexMemo) == 64, "TexMemo is one cache line");

// The pipelines found before, by state: vk_pipeline_graphics_async takes the pipeline cache's lock, which the contexts
// of a chunked replay would take on every draw whose state differs from the draw before. Direct-mapped. vi: the vertex
// input vk_pipeline_set_dynamic_delta built for s (TOTK_PIPE_VI), NULL until then; freed when the entry takes another
// state.
#define PC_N 1024
typedef struct { const VkPipeInfo *info; VkPipeState s; VkVtxIn *vi; } PipeCache;
// The previous draw's pipeline and the state it was found for (prepare_draw). gen: VkExec.pipe_gen when s was built
// from VkExec.pipe; kgen: pipe_gen - pipe_dyn then (TOTK_PIPE_KEYGEN). pc: the PC entry whose state equals s in the
// vertex shader, attribute and stream fields (it was set from s or s from it; NULL: none), whose vi the draw uses.
typedef struct { int valid; VkPipeState s; const VkPipeInfo *info; uint64_t gen, kgen; PipeCache *pc; } PipeMemo;

// The last prepared draw of the command buffer, as far as the steps after the shaders ask what changed since.
typedef struct {
    uint64_t pipe_gen;
    uint32_t slots_gen;
    const GfxShader *fs;
    uint8_t fb_ok;                       // VkExec's feedback scan memo (fb_fs ...) holds this draw's scan
    uint32_t vused;                      // the streams its bind_vertex_buffers resolved
} LastDraw;
static int bind_inc_mode(void);
static void keep_wrong(const char *what, uint32_t now, uint32_t kept);

// TOTK_USNAP_BINDS, per stage and uniform slot (ubo_info): the snapshot region the slot's last bind got from the
// submission's list (raddr, rserial: the bound address and vk_usnap_binds' serial it holds for), and the binding ub_bind
// last answered "no overlay" for (addr, size) under the overlay list's generation and submission (ovgen, ovfence).
typedef struct { uint64_t raddr, rserial, addr, size, ovgen, ovfence; int32_t reg; } UbSlot;

#define FK_MAX 32   // TOTK_FB_KEY: texture handles a feedback scan keeps; a shader that samples more scans in full

// feedback_split's per-context 2-way cache (keyed by index and position buffers; kept while write-watch sees no writes).
enum { FB_SPLIT_SETS = 256, FB_SPLIT_WAYS = 2 };
typedef struct {
    uint64_t ibuf, vb_addr, vb_size, vb_lo, vb_len, pool_gen;
    uint32_t count, itype, vattr0, vb_stride, ib_gen, vb_gen, epoch, nbatch, batched;
    int32_t base_vertex;
    uint32_t *ends;
} FbSplitEnt;
typedef struct {
    FbSplitEnt e[FB_SPLIT_SETS][FB_SPLIT_WAYS];
    uint8_t rr[FB_SPLIT_SETS];
} FbSplitCache;

// The memos and command buffer state of one recording context (VkExec.draw). Nothing in it is shared: the context's
// thread reads and writes it without a lock.
typedef struct VkExecDraw {
    VkTransient *cur;                       // resources of the submission being recorded
    uint64_t cur_fence;
    CbState B;
    LastDraw last;
    VkBinds *binds;                      // vk_binds.h
    int short_lived;                     // the descriptor being made reads a copy made for this draw alone
    struct { int ok; uint64_t epoch; VkbStamps s; } stamps;   // read_stamps' last answer
    uint32_t c0_dim[3], c0_binst;        // the dispatch size and base instance of the draw or dispatch being bound
    uint32_t fb_self, fb_wr;             // the draw being prepared: colour attachments it samples in the feedback layout
                                         // and also writes; colour attachments it writes (feedback_split)
    int fb_pos;                          // with fb_self: its vertex shader reads location 0 as 3 or 4 floats
    int twin_dispatch;                   // op_dispatch*: the resources being bound are a dispatch's
    uint64_t wait_frame, wait_left_ns;   // prepare_draw: full-screen pipeline waits left in this frame
    uint64_t usnap_hits;                 // ubo_info's bindings from the uniform snapshot, until vk_exec_draw_flush
    uint64_t dd_calls, dd_cmds, dd_empty;   // prepare_draw's dynamic state calls for DD, until vk_exec_draw_flush
    FbMemo FM[FM_N];
    TexMemo TD[TD_N];
    PipeMemo PM;
    PipeCache PC[PC_N];
    UpdRing UPD;
    struct { uint64_t addr; float key[8], out[8]; int valid; } PCSS;   // pcss_cascades' last camera block and answer
    // TOTK_FB_KEY: the last full feedback scan's handles in the shader's resource order, the attachments each one
    // samples, and the shader, pass and slot generation the scan ran under (feedback_scan)
    struct { const GfxShader *fs; uint32_t gen, pass, n; int ok; uint64_t h[FK_MAX]; uint32_t r[FK_MAX]; } FK;
    // TOTK_USNAP_BINDS (ub_cursor): the submission's bind list and the position of the next OP_BIND_UBO in it (ok 0:
    // none, or out of step), and per stage and uniform slot what ubo_info may take without a lookup (UbSlot).
    struct { uint64_t fence, serial; const uint64_t *addr; const int32_t *reg; uint32_t n, i; int mode, ok; } UC;
    UbSlot US[6][18];
    FbSplitCache *FBS;                   // feedback_split's, allocated at its first split
} VkExecDraw;

static const VkbOps bind_ops;
static VkbCounts bind_counts;            // for the perf line: of the context that records whole submissions

static VkExecDraw *draw_new(VkExec *ex) {
    VkExecDraw *D = calloc(1, sizeof *D);
    if (!D) rt_fatal("vk: out of memory (replay context)");
    D->binds = vkb_new(&bind_ops);
    D->UC.fence = UINT64_MAX;   // no submission's
    return ex->draw = D;
}

// The context's counters into the shared summaries, once per recorded submission or chunk.
void vk_exec_draw_flush(VkExec *ex) {
    if (!ex->draw) return;
    VkExecDraw *D = ex->draw;
    vk_usnap_hits_add(D->usnap_hits);
    D->usnap_hits = 0;
    if (!ex->chunked) {
        VkbCounts c = vkb_take_counts(D->binds);
        uint64_t *to = (uint64_t *)&bind_counts, *from = (uint64_t *)&c;
        for (size_t i = 0; i < sizeof c / sizeof *to; i++) to[i] += from[i];
    }
    if (D->dd_calls) {
        __atomic_fetch_add(&DD.calls, D->dd_calls, __ATOMIC_RELAXED), __atomic_fetch_add(&DD.cmds, D->dd_cmds, __ATOMIC_RELAXED);
        __atomic_fetch_add(&DD.empty, D->dd_empty, __ATOMIC_RELAXED);
        D->dd_calls = D->dd_cmds = D->dd_empty = 0;
    }
}

// Also after the bound state was replaced (a chunk's start).
void vk_exec_draw_new_cb(VkExec *ex) {
    vk_exec_dirty_all(ex);
    if (!ex->draw) return;
    memset(&ex->draw->B, 0, sizeof ex->draw->B);
    vkb_forget(ex->draw->binds);
    ex->draw->FK.ok = 0;   // TOTK_FB_KEY: a new command buffer scans in full once
}

void vk_exec_draw_shaders(const VkExec *ex, const GfxShader **vs, const GfxShader **fs) {
    int valid = ex->draw && ex->draw->B.st_valid;
    *vs = valid ? ex->draw->B.st.vs : NULL;
    *fs = valid ? ex->draw->B.st.fs : NULL;
}

// Marks a dispatch about to be recorded (vk.h vk_pass_mark_begin); the caller ends it after the dispatch.
static VkPassMark *dispatch_mark(VkExec *ex, const GfxShader *cs, uint32_t x, uint32_t y, uint32_t z) {
    VkPassMark *m = vk_pass_mark_begin(ex->cb, VK_MARK_DISPATCH, ex->fence);
    if (!m) return NULL;
    m->step = ex->mark_dispatches++;
    m->w = x, m->h = y, m->d = z, m->draws = 0, m->ncolor = 0;
    m->first[0] = cs, m->first[1] = m->last[0] = m->last[1] = NULL;
    return m;
}

// The transient resources of the command buffer being recorded (vk_transient.h).
static VkTransient *cb_res(VkExec *ex) {
    VkExecDraw *D = ex->draw;
    if (!D->cur || D->cur_fence != ex->fence) {
        D->cur = vkt_open(ex->fence), D->cur_fence = ex->fence;   // the one before may be gone already
        memset(&D->B, 0, sizeof D->B);
        vkb_forget(D->binds);
    }
    return D->cur;
}

static uint8_t *scratch(VkExec *ex, uint64_t size, VkBuffer *buf, VkDeviceSize *off) { return vkt_alloc(cb_res(ex), size, buf, off); }

static int ub_bind(VkExec *ex, uint64_t addr, uint64_t n, uint64_t align, VkDescriptorBufferInfo *out);
static void ub_written(VkExec *ex, uint64_t addr, uint64_t n);

static void twins_release(VkCtx *c);
static void feedback_copies_release(VkCtx *c);

static void forget_pipelines(VkExec *ex) {   // they go with the device
    if (!ex->draw) return;
    vkb_forget_pipelines(ex->draw->binds);
    for (int i = 0; i < PC_N; i++) free(ex->draw->PC[i].vi);
    memset(ex->draw->PC, 0, sizeof ex->draw->PC), ex->draw->PM.valid = 0, ex->draw->PM.pc = NULL;
    if (ex->draw->FBS) {
        for (int s = 0; s < FB_SPLIT_SETS; s++)
            for (int w = 0; w < FB_SPLIT_WAYS; w++) free(ex->draw->FBS->e[s][w].ends);
        free(ex->draw->FBS), ex->draw->FBS = NULL;
    }
}

// The device must be idle; the game path leaves all this to process exit, like the pipelines.
void vk_exec_draw_shutdown(void) {
    VkCtx *c = vk_ctx();
    twins_release(c);
    feedback_copies_release(c);
    vk_exec_contexts(forget_pipelines);
    vkt_shutdown();
    vk_usnap_shutdown();
    vkv_shutdown();
}

// ---- TOTK_DRAWCUT

int vk_drawcut;
int vk_drawrest;

// TOTK_FB_KEY (feedback_scan): its mode is read once (0 off, 1 on, 2 ab, 3 check) and its side for the submission being recorded (0 off, 1 on, 3 check) is set by vk_exec_drawcut_begin, as
// vk_drawcut is. What a side records it keeps in fields of its own (VkExecDraw.FK), so an off side pays
// nothing for them and a memo made on one side stays valid on the other.
static int fk_mode = -1, fk_cur;

static const char *knob_side(int m) { return m == 3 ? "check" : m == 2 ? "on in the B blocks (TOTK_AB)" : "on"; }

// TOTK_TEXCHK_PUSH (0 default, 1, ab, check): the storage check a texture descriptor memo hit makes at a slot's first
// binding in a submission (tex_info_lookup's td_check) runs only where the write-watch stamps say the texture may have
// changed. Today that check looks the slot up (vk_texture_by_id_locked: two cold lines, the slot and its entry) and
// asks the page table under its lock, about 1,300 times a frame on the fort, nearly always to find nothing. With push
// the memo keeps the entry's write generation after its last full check and the 2 MiB regions its storage spans; the
// hit skips the check when each region was snapped in this submission, is write-watched and has no page stamped
// since (vk_memory.c vk_mem_snap_clean), or when the check does nothing for the entry (not mirrored, GPU-owned).
// Everything else takes today's check: a stamped region, a region not snapped yet, an untracked one, an entry never
// uploaded, and every 64 submissions an entry was bound, so its liveness (vk_texture.c dead_candidate) holds. Every
// path that changes a texture's bytes ends in a page stamp (vk_memory.c stamp_page); every path that changes the entry
// moves the slot token and misses the memo, as before. The chunked replay keeps today's check. check: push decides,
// and where it skipped, today's check runs too; an upload it makes is counted as missed (the stamp was there before the
// decision) or late (stamped after it) and the first few are logged. Counts under TOTK_TRACE=perf every 60 frames.
enum { TPW_SKIP_CLEAN, TPW_SKIP_NONE, TPW_PULL, TPW_LIVE, TPW_UNSNAPPED, TPW_UNTRACKED, TPW_WRITTEN, TPW_N };
static struct {
    int mode, cur;   // cur: the side of the submission being recorded (0 off, 1 on, 3 check)
    uint64_t n[TPW_N], cmp, missed, late;   // the replay thread's context only (td_check skips chunks)
} TP = {-1};

static int texchk_mode(void) {
    if (TP.mode < 0) {
        const char *e = cfg_get("TOTK_TEXCHK_PUSH");
        int m = e && !strcmp(e, "check") ? 3 : rt_knob("TEXCHK_PUSH", "1");
        if (m) rt_log("vk_exec: texture storage checks only where the write-watch stamps moved (TOTK_TEXCHK_PUSH) %s", knob_side(m));
        TP.mode = m;
    }
    return TP.mode;
}

// TOTK_TRACE=perf: the counts of the texture checks and the descriptors, every 60 frames.
static uint64_t perf_frame;
static void drawcut_perf_lines(void) {
    if (!(rt_trace & RT_TRACE_PERF)) return;
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (!perf_frame) perf_frame = f;
    if (f / 60 == perf_frame / 60 || f <= perf_frame) return;
    double fr = (double)(f - perf_frame);
    perf_frame = f;
    if (TP.mode > 0) {
        uint64_t *n = TP.n, due = 0;
        for (int i = 0; i < TPW_N; i++) due += n[i];
        rt_log("perf: frame %llu: texchk push: %.1f first bindings a frame with a storage check due, skipped %.1f "
               "(clean %.1f, nothing to check %.1f), checked %.1f (never uploaded %.1f, liveness %.1f, region not "
               "snapped %.1f, untracked %.1f, region written %.1f); check: %.1f compared a frame, %llu missed, %llu late",
               (unsigned long long)f, due / fr, (n[TPW_SKIP_CLEAN] + n[TPW_SKIP_NONE]) / fr, n[TPW_SKIP_CLEAN] / fr,
               n[TPW_SKIP_NONE] / fr, (due - n[TPW_SKIP_CLEAN] - n[TPW_SKIP_NONE]) / fr, n[TPW_PULL] / fr,
               n[TPW_LIVE] / fr, n[TPW_UNSNAPPED] / fr, n[TPW_UNTRACKED] / fr, n[TPW_WRITTEN] / fr, TP.cmp / fr,
               (unsigned long long)TP.missed, (unsigned long long)TP.late);
        memset(TP.n, 0, sizeof TP.n), TP.cmp = 0;
    }
    VkbCounts c = bind_counts;
    memset(&bind_counts, 0, sizeof bind_counts);
    rt_log("perf: frame %llu: descriptors a frame: %.1f draws, %.1f of them left as they were; %.1f read, %.1f made, %.2f "
           "second looks; %.1f pushes, %.1f sets; check: %llu compared, %llu wrong", (unsigned long long)f, c.draws / fr,
           c.unchanged / fr, c.read / fr, c.made / fr, c.again / fr, c.pushes / fr, c.sets / fr,
           (unsigned long long)c.checked, (unsigned long long)c.wrong);
}

void vk_exec_drawcut_begin(void) {
    static int mode = -1, rest = -1;
    if (fk_mode < 0) {
        const char *e = cfg_get("TOTK_FB_KEY");
        fk_mode = e && !strcmp(e, "check") ? 3 : rt_knob("FB_KEY", "0");
        if (fk_mode) rt_log("vk_exec: feedback scan of the changed handles only (TOTK_DRAW_MEMO: feedback key) %s", knob_side(fk_mode));
    }
    __atomic_store_n(&fk_cur, fk_mode == 3 ? 3 : RT_KNOB_ON(fk_mode), __ATOMIC_RELAXED);
    if (mode < 0) {
        mode = rt_knob("DRAWCUT", "1");
        rt_log("vk_exec: per-draw cuts (TOTK_DRAWCUT) %s", mode == 2 ? "in the B blocks" : mode ? "on" : "off");
    }
    if (rest < 0) {
        rest = rt_knob("DRAWREST", "0");
        if (rest)
            rt_log("vk_exec: resolve cache by pool range, paired shader lookups and per-draw memo prefetches "
                   "(TOTK_DRAW_MEMO: draw rest) on%s", rest == 2 ? " in the B blocks (TOTK_AB)" : "");
    }
    __atomic_store_n(&vk_drawrest, RT_KNOB_ON(rest), __ATOMIC_RELAXED);
    int on = RT_KNOB_ON(mode);
    int tp = texchk_mode();
    TP.cur = tp == 3 ? 3 : RT_KNOB_ON(tp);
    drawcut_perf_lines();
    __atomic_store_n(&vk_drawcut, on, __ATOMIC_RELAXED);
    __atomic_store_n(&vk_mem_counting, !on, __ATOMIC_RELAXED);
}

// Chunks of one submission note their scene draws for DLSS's motion one at a time: the list, its memos and the
// last-frame block tables (vk_mvprev.c, vk_mvsurvey.c) are shared; vk_mvobj_execute reads the list once the chunks
// before DLSS's evaluation are recorded (vk_exec.c run_job).
static PlatMutex mo_lock = PLAT_MUTEX_INIT;

// ---- descriptors

static int nvn_stage_of(int gfx_stage) {
    return gfx_stage == GFX_STAGE_VS ? NVN_STAGE_VS : gfx_stage == GFX_STAGE_FS ? NVN_STAGE_FS : NVN_STAGE_CS;
}

static VkDescriptorBufferInfo zero_info(uint64_t max) {
    return (VkDescriptorBufferInfo){vkv_nothing.buf, 0, max < VKV_ZEROS ? max : VKV_ZEROS};
}

// A buffer descriptor for [addr, addr+size) of guest memory: its backing (a pool's VRAM mirror when it has one) when
// aligned, a copy in transient memory when the backing is host memory with an unaligned offset. 0 when neither works.
// written: the shader stores into it (a mirror's range goes back to guest memory at the end of the submission).
static int bind_range(VkExec *ex, uint64_t addr, uint64_t size, uint64_t align, uint64_t max, int use, int written,
                      VkDescriptorBufferInfo *out) {
    VkMemSpan sp;
    if (!addr || !vk_mem_resolve(addr, 1, &sp)) return 0;
    uint64_t n = size && size < sp.avail ? size : sp.avail;
    if (n > max) n = max;
    if (!n) return 0;
    if (!written && (use == VK_MUSE_UBO || use == VK_MUSE_SSBO) && ub_bind(ex, addr, n, align, out)) {
        vk_mem_count(VK_MCLS_SCRATCH, use, n);
        return 1;
    }
    if (sp.offset % align == 0) {
        VK_MEM_USE(sp, n);
        VK_AHEAD_READ(sp, addr, n, use);
        if (written) ub_written(ex, addr, n);
        *out = (VkDescriptorBufferInfo){sp.buffer, sp.offset, n};
        if (written)
            vk_mem_gpu_wrote_shader(&sp, n), vk_usnap_drop_at(addr, n, ex->chunked ? ex->drop_n : 0),
                vk_exec_ub_foreign(ex, addr, n);
        vk_mem_count(sp.cls, use, n);
        VK_MEM_BOUND(sp);
        return 1;
    }
    if (sp.alloc) return 0;
    VkBuffer b;
    VkDeviceSize o;
    ex->draw->short_lived = 1;
    memcpy(scratch(ex, n, &b, &o), (const void *)(uintptr_t)addr, n);
    vk_mem_count(sp.cls, VK_MUSE_CPU_READ, n);
    vk_mem_count(VK_MCLS_SCRATCH, use, n);
    *out = (VkDescriptorBufferInfo){b, o, n};
    return 1;
}

static void c0_table(uint8_t *at, const p_bind_buf b[16]) {
    for (int r = 0; r < 16; r++) {
        uint64_t a = b[r].addr;
        uint32_t n = (uint32_t)b[r].size;
        memcpy(at + 16 * r, &a, 8);
        memcpy(at + 16 * r + 8, &n, 4);
    }
}

// The driver constant bank c0 as GLSLC-compiled shaders read it. Storage-buffer tables {u64 address, u32 size} every
// 16 bytes at 0x110 (vertex), 0x510 (fragment), 0x310 (compute): Ryujinx's GlobalToStorage fallback loads each
// candidate base from here and compares the global pointer against it. Compute: dispatch size at 0x200, the uniform
// buffer table at 0x210 + 16 r. Graphics: the largest point size (Maxwell's limit, GLSLC clamps gl_PointSize to it) at
// 0x610, the base instance at 0x644. Other stages: zeros. Unbound slots read zero, since the replay keeps them zero.
// Layout: nxnative dm/gfx/nvn/nvn_mtl.m (MIT).
void vk_c0_fill(uint8_t bank[VK_C0_BYTES], int stage, const p_bind_buf ssbo[16], const p_bind_buf ubo[16],
                const uint32_t dispatch[3], uint32_t base_instance) {
    memset(bank, 0, VK_C0_BYTES);
    int base = stage == NVN_STAGE_VS ? 0x110 : stage == NVN_STAGE_FS ? 0x510 : stage == NVN_STAGE_CS ? 0x310 : -1;
    if (base < 0) return;
    c0_table(bank + base, ssbo);
    if (stage == NVN_STAGE_CS) {
        memcpy(bank + 0x200, dispatch, 12);
        c0_table(bank + 0x210, ubo);
        return;
    }
    const float max_point = 2047.0f;
    memcpy(bank + 0x610, &max_point, 4);
    memcpy(bank + 0x644, &base_instance, 4);
}

static int c0_on(void) {   // TOTK_FIX_C0=0: c0 reads zeros instead of the driver constants
    static int on = -1;
    if (on < 0) {
        on = cfg_bool("TOTK_FIX_C0");
    }
    return on;
}

// c0 from replay scratch; a bank equal to the stage's previous one reuses its range, so it costs no copy.
static VkDescriptorBufferInfo c0_info(VkExec *ex, int st) {
    VkExecDraw *D = ex->draw;
    int k = st == NVN_STAGE_VS ? 0 : st == NVN_STAGE_FS ? 1 : 2;
    // vk_c0_fill reads the storage slots, and the uniform slots and dispatch size for compute or the base instance for
    // graphics: equal inputs give the same bank, so neither the fill nor the 2 KiB compare is needed.
    if (st == NVN_STAGE_VS || st == NVN_STAGE_FS) {
        if (D->B.c0_valid[k] && D->B.c0_in[k].binst == D->c0_binst &&
            MX_EQ(D->B.c0_in[k].ssbo, ex->ssbo[st], sizeof D->B.c0_in[k].ssbo))
            return (VkDescriptorBufferInfo){D->B.c0_buf[k], D->B.c0_off[k], VK_C0_BYTES};
        MX_CPY(D->B.c0_in[k].ssbo, ex->ssbo[st], sizeof D->B.c0_in[k].ssbo);
        D->B.c0_in[k].binst = D->c0_binst;
    } else {
        typeof(D->B.c0_in[0]) in;
        memset(&in, 0, sizeof in);
        memcpy(in.ssbo, ex->ssbo[st], sizeof in.ssbo);
        memcpy(in.ubo, ex->ubo[st], sizeof in.ubo), memcpy(in.dim, D->c0_dim, sizeof in.dim);
        if (D->B.c0_valid[k] && MX_EQ(&in, &D->B.c0_in[k], sizeof in))
            return (VkDescriptorBufferInfo){D->B.c0_buf[k], D->B.c0_off[k], VK_C0_BYTES};
        D->B.c0_in[k] = in;
    }
    uint8_t tmp[VK_C0_BYTES];
    vk_c0_fill(tmp, st, ex->ssbo[st], ex->ubo[st], D->c0_dim, D->c0_binst);
    if (!D->B.c0_valid[k] || MX_NE(tmp, D->B.c0[k], VK_C0_BYTES)) {
        MX_CPY(scratch(ex, VK_C0_BYTES, &D->B.c0_buf[k], &D->B.c0_off[k]), tmp, VK_C0_BYTES);
        MX_CPY(D->B.c0[k], tmp, VK_C0_BYTES);
        D->B.c0_valid[k] = 1;
    }
    return (VkDescriptorBufferInfo){D->B.c0_buf[k], D->B.c0_off[k], VK_C0_BYTES};
}

// The buffer range limits, read once: the device's properties are a cold cache line on every binding of every draw.
static struct { uint64_t ubo_max, ubo_align, sbo_max, sbo_align; } LIM;

static void limits_init(void) {
    const VkPhysicalDeviceLimits *l = &vk_ctx()->props.limits;
    LIM.ubo_align = l->minUniformBufferOffsetAlignment, LIM.sbo_max = l->maxStorageBufferRange;
    LIM.sbo_align = l->minStorageBufferOffsetAlignment;
    __atomic_store_n(&LIM.ubo_max, l->maxUniformBufferRange, __ATOMIC_RELEASE);
}

// Per-object motion (section at the end): while it records a draw again, these replace the uniform bindings of the
// vertex stage's slots 18-20 (last frame's camera, bones and place) and the fragment stage's slot 3 (its parameters).
// Per thread: the other chunks' draws go on meanwhile and keep their own bindings.
static _Thread_local int mo_ovr_on;
static _Thread_local VkDescriptorBufferInfo mo_ovr[2][32];   // [vertex, fragment][slot]; buffer 0: not replaced

// ---- TOTK_USNAP_BINDS (1 default, 0, ab, check; read per submission by vk_usnap.c, vk.h vk_usnap_binds)
// A uniform build (ubo_info, slots 3..20) without the two lookups that depend only on the bound address and on state
// the submission changes rarely:
// - the snapshot copy: the region of each uniform bind of the submission comes from the snapshot build, which probes
//   the regions' direct index for every bind of the submit's list in one loop (vk_usnap.c binds_build). The replay
//   walks the same list in the same order: at each OP_BIND_UBO the next entry must hold the bind's address, else the
//   list is left for the rest of the submission (ub_cursor). The slot keeps that region (UbSlot.reg), and ubo_info
//   passes it to vk_usnap_find_reg, which is vk_usnap_find without its index probe; the index is built once per
//   submission, so the region is the one the probe would find.
// - the overlay scan: ub_bind's "no overlay touches this binding" holds while the overlay list keeps its generation
//   (OV.u.gen, bumped by every change of the list and with each new submission) and the binding its address and size;
//   the slot keeps the last such answer (UbSlot.ovgen, ovfence) and ub_bind is not called again.
// Neither in a chunk of a chunked replay (the scan's state, per-op drops). check: both lookups as before, compared
// with what the slot keeps; the differences and the counts go to the log (ubx_log).
static struct { uint64_t frame, frames, builds, reg, none, checked, differ, ov_differ, desync, binds; } UBX;

static void ubx_log(void) {
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (f == UBX.frame) return;
    UBX.frame = f;
    if (++UBX.frames % 600) return;
    double k = UBX.builds ? 100.0 / (double)UBX.builds : 0;
    rt_log("usnap binds check: %llu uniform builds, %.1f%% with a kept region, %.1f%% with a kept no-overlay answer; "
           "%llu regions compared, %llu differed, %llu overlays found where the slot kept none; %llu binds walked, "
           "%llu lists out of step", (unsigned long long)UBX.builds, UBX.reg * k, UBX.none * k,
           (unsigned long long)UBX.checked, (unsigned long long)UBX.differ, (unsigned long long)UBX.ov_differ,
           (unsigned long long)UBX.binds, (unsigned long long)UBX.desync);
    UBX.builds = UBX.reg = UBX.none = UBX.binds = 0;
}

static void ubx_differ(int overlay, uint64_t addr, uint64_t n) {
    uint64_t k = overlay ? UBX.ov_differ++ : UBX.differ++;
    if (k < 8)
        rt_log("usnap binds check: uniform binding %#llx+%#llx: %s", (unsigned long long)addr, (unsigned long long)n,
               overlay ? "an overlay holds it where the slot kept none" : "the kept region gives another copy than the lookup");
}

// check, after the lookup gave found and *bi: what the slot's region gives.
static void ubx_check(const UbSlot *u, int r, int none, int found, const VkDescriptorBufferInfo *bi, uint64_t addr,
                      uint64_t n, uint64_t align) {
    ubx_log();
    UBX.builds++, UBX.none += (uint64_t)none;
    if (!r) return;
    UBX.reg++, UBX.checked++;
    VkDescriptorBufferInfo b2;
    int f2 = vk_usnap_peek_reg(u->reg, addr, n, UINT32_MAX, align, &b2);
    if (f2 != found || (found && (b2.buffer != bi->buffer || b2.offset != bi->offset || b2.range != bi->range)))
        ubx_differ(0, addr, n);
}

// OP_BIND_UBO outside a chunk: the next entry of the submission's bind list, its region kept with the slot.
static void ub_cursor(VkExec *ex, const p_bind_buf *b) {
    VkExecDraw *D = ex->draw;
    if (D->UC.fence != ex->fence) {
        VkUsnapBinds l;
        D->UC.ok = vk_usnap_binds(&l);
        D->UC.fence = ex->fence, D->UC.serial = l.serial, D->UC.addr = l.addr, D->UC.reg = l.reg, D->UC.n = l.n;
        D->UC.i = 0, D->UC.mode = l.mode;
    }
    if (!D->UC.ok) return;
    if (D->UC.mode == 3) UBX.binds++;
    uint32_t i = D->UC.i++;
    if (i >= D->UC.n || D->UC.addr[i] != b->addr) {
        D->UC.ok = 0;
        if (UBX.desync++ < 8)
            rt_log("usnap binds: uniform bind %u of submission %llu (%#llx) is not the list's (%u binds): the list is left "
                   "for the rest of the submission", i, (unsigned long long)ex->fence, (unsigned long long)b->addr, D->UC.n);
        return;
    }
    if (b->stage >= 0 && b->stage < 6 && b->index >= 0 && b->index < 18) {
        UbSlot *u = &D->US[b->stage][b->index];
        u->raddr = b->addr, u->rserial = D->UC.serial, u->reg = D->UC.reg[i];
    }
}

static VkDescriptorBufferInfo ubo_info(VkExec *ex, int st, int slot) {
    if (mo_ovr_on && (st == NVN_STAGE_VS || st == NVN_STAGE_FS) && slot >= 0 && slot < 32 && mo_ovr[st][slot].buffer)
        return mo_ovr[st][slot];
    if (!__atomic_load_n(&LIM.ubo_max, __ATOMIC_ACQUIRE)) limits_init();
    uint64_t max = LIM.ubo_max, align = LIM.ubo_align;
    VkDescriptorBufferInfo bi;
    if (slot == 0 && c0_on()) return c0_info(ex, st);
    if (slot == 1 && ex->prog) {   // compiler constants stored after the shader code
        const uint8_t *code;
        uint32_t len, c1;
        if (vks_code(ex, st, &code, &len, &c1)) {
            if (c1 < len && bind_range(ex, (uint64_t)(uintptr_t)code + c1, len - c1, align, max, VK_MUSE_UBO, 0, &bi))
                return bi;
        }
    } else if (slot >= 3 && slot - 3 < 18) {
        const p_bind_buf *b = &ex->ubo[st][slot - 3];
        VkExecDraw *D = ex->draw;
        // TOTK_USNAP_BINDS (ub_cursor): this submission's side; never in a chunk
        int um = !ex->chunked && D->UC.fence == ex->fence ? D->UC.mode : 0;
        UbSlot *u = um && st < 6 ? &D->US[st][slot - 3] : NULL;
        uint64_t n = b->size < max ? b->size : max;
        if (b->size) {
            // ub_bind answers "no overlay" again while the overlay list (OV.u.gen, OV.fence) and the binding stay
            int none = u && u->ovgen == OV.u.gen && u->ovfence == ex->fence && u->addr == b->addr && u->size == b->size;
            if (!(none && um == 1)) {
                if (ub_bind(ex, b->addr, n, align, &bi)) {   // updated in this pass
                    if (none) ubx_differ(1, b->addr, n);    // check: the memo said none
                    vk_mem_count(VK_MCLS_SCRATCH, VK_MUSE_UBO, bi.range);
                    return bi;
                }
                if (u) u->addr = b->addr, u->size = b->size, u->ovgen = OV.u.gen, u->ovfence = ex->fence;
            }
            // the slot's region only while this submission's list is in step (UC.ok: built, and the walk matched it so
            // far) and the region was taken from it (rserial: vk_usnap_begin bumps the serial for every submission)
            int r = u && D->UC.ok && u->rserial == D->UC.serial && u->raddr == b->addr, found;
            if (r && um == 1) {   // the region the snapshot build gave this bind
                found = vk_usnap_find_reg(u->reg, b->addr, n, UINT32_MAX, align, &bi, &D->usnap_hits);
            } else {
                found = vk_usnap_find(b->addr, n, ex->chunked ? ex->drop_n : UINT32_MAX, align, &bi, &D->usnap_hits);   // as of the submit call
                if (um == 3) ubx_check(u, r, none, found, &bi, b->addr, n, align);
            }
            if (found) {
                vk_mem_count(VK_MCLS_SCRATCH, VK_MUSE_UBO, bi.range);
                return bi;
            }
        }
        if (bind_range(ex, b->addr, b->size, align, max, VK_MUSE_UBO, 0, &bi)) return bi;
    }
    return zero_info(max);
}

// 1 when the shader loads the storage buffer's address from a user uniform block (cbuf_slot 3.., NVN uniform slot
// cbuf_slot - 3, byte offset handle * 4). The Depths terrain reads its vertices through one, about 500 draws a frame;
// with a zero buffer they collapse and the ground is missing. MacNativeGames resolves these the same way (NVN_RB_SBUFU,
// games/totk/third_party/d2r_gfx/gfx/nvn/nvn_mtl.m @ b75be8cf).
static int ubo_ptr_res(const GfxShaderRes *r) {
    return r->cbuf_slot >= 3 && r->cbuf_slot - 3 < 18;
}

// The inline uniform updates of the submission being replayed, newest last (a ring of UPD_N). op_update_ub writes them
// into the buffer's GPU copy; guest memory gets them only from the write-back when the submission ends. The terrain
// rewrites its pointer block this way before every draw, all at one address, so ubo_ptr reads the latest update that
// covers the pointer, else memory. Payloads stay in the recorded command buffer for the whole replay.
static void upd_note(VkExec *ex, const p_update_ub *u) {
    VkExecDraw *D = ex->draw;
    if (ex->chunked) {   // the scan listed it
        ex->upd_n++;
        return;
    }
    if (D->UPD.fence != ex->fence) D->UPD.fence = ex->fence, D->UPD.n = 0;
    D->UPD.u[D->UPD.n++ % UPD_N] = (VkExecUpd){u->dst, u->dst + u->size, u->data};
}

// 1 when an update of this submission supplied [a, a+n).
static int upd_read(const VkExec *ex, uint64_t a, void *out, size_t n);
// coop_core.h: the same for coop_view.c
int vk_exec_upd_read(const VkExec *ex, uint64_t a, void *out, size_t n) { return upd_read(ex, a, out, n); }
static int upd_read(const VkExec *ex, uint64_t a, void *out, size_t n) {
    VkExecDraw *D = ex->draw;
    const VkExecUpd *u = ex->upd;   // a chunk: the scan's list of the submission, of which upd_n precede this op
    uint32_t cnt = ex->upd_n, mask = UINT32_MAX;
    if (!ex->chunked) {
        if (D->UPD.fence != ex->fence) return 0;
        u = D->UPD.u, cnt = D->UPD.n, mask = UPD_N - 1;
    }
    for (uint32_t i = cnt, end = cnt > UPD_N ? cnt - UPD_N : 0; i-- > end;) {
        const VkExecUpd *e = &u[i & mask];
        if (a >= e->hi || a + n <= e->lo) continue;
        if (a < e->lo || a + n > e->hi) return 0;   // partly covered: memory
        MX_CPY(out, e->data + (a - e->lo), n);
        return 1;
    }
    return 0;
}

// Applies the updates of this submission that touch [a, a+n) onto out, oldest first (ub_bind's merged copies).
static void upd_apply(const VkExec *ex, uint64_t a, uint8_t *out, size_t n) {
    const UpdRing *U = &ex->draw->UPD;
    if (U->fence != ex->fence) return;
    for (uint32_t i = U->n > UPD_N ? U->n - UPD_N : 0; i < U->n; i++) {
        const VkExecUpd *e = &U->u[i % UPD_N];
        uint64_t lo = e->lo > a ? e->lo : a, hi = e->hi < a + n ? e->hi : a + n;
        if (lo < hi) MX_CPY(out + (lo - a), e->data + (lo - e->lo), hi - lo);
    }
}

// That address as the bound block holds it at this point of the replay; 0 when the block is unbound or too short. The
// block has no size field.
static uint64_t ubo_ptr(const VkExec *ex, int st, const GfxShaderRes *r) {
    const p_bind_buf *u = &ex->ubo[st][r->cbuf_slot - 3];
    uint64_t off = (uint64_t)r->handle * 4, a = 0;
    VkMemSpan sp;
    if (!u->addr || u->size < off + 8 || upd_read(ex, u->addr + off, &a, 8)) return a;
    if (vk_mem_resolve(u->addr + off, 8, &sp)) memcpy(&a, (const void *)(uintptr_t)(u->addr + off), 8);
    return a;
}

// The binding a storage buffer resource names at this point of the replay, NULL when it names none. *ubo: a compute
// shader's uniform binding; up holds the binding of an address read from a uniform block (size 0: up to the end of
// the backing).
static const p_bind_buf *ssbo_bound(const VkExec *ex, int st, const GfxShaderRes *r, p_bind_buf *up, int *ubo) {
    int slot = vkb_storage_slot(r, st, ubo);
    if (slot >= 0 && slot < 16) return *ubo ? &ex->ubo[st][slot] : &ex->ssbo[st][slot];
    if (!ubo_ptr_res(r)) return NULL;
    up->addr = ubo_ptr(ex, st, r);
    return up;
}

// vk_caps.c: shaders translated for sbuf_align address the buffer from its address rounded down to it.
static uint64_t sbuf_lead(uint64_t addr) { return vk_caps.sbuf_align ? addr & (vk_caps.sbuf_align - 1) : 0; }

static VkDescriptorBufferInfo ssbo_info(VkExec *ex, int st, const GfxShaderRes *r, int written) {
    if (!__atomic_load_n(&LIM.ubo_max, __ATOMIC_ACQUIRE)) limits_init();
    uint64_t max = LIM.sbo_max, align = LIM.sbo_align;
    VkDescriptorBufferInfo bi;
    int ubo;
    p_bind_buf up = {0};
    const p_bind_buf *b = ssbo_bound(ex, st, r, &up, &ubo);
    if (b) {
        uint64_t lead = sbuf_lead(b->addr);
        if (bind_range(ex, b->addr - lead, b->size ? b->size + lead : 0, align, max, ubo ? VK_MUSE_UBO : VK_MUSE_SSBO,
                       written, &bi)) {
            if (written && bi.buffer != VK_NULL_HANDLE) vkt_written(cb_res(ex), b->addr - lead, bi.range);
            return bi;
        }
        if (b->addr) warn_once(W_SSBO_ALIGN, "storage buffer %#llx is not backed or not aligned: a zero buffer is bound",
                               (unsigned long long)b->addr);
    } else {
        warn_once(W_SSBO_SLOT, "a storage buffer whose address is at c%d+%#x (stage %d) is not replayed: a zero buffer is bound",
                  r->cbuf_slot, r->handle * 4, st);
    }
    return zero_info(max);
}

int vk_exec_draw_writes(const VkExec *s, int dispatch, uint64_t (*out)[2], int max) {
    if (!s->prog) return 0;
    static const int gfx[] = {NVN_STAGE_VS, NVN_STAGE_FS}, cs[] = {NVN_STAGE_CS};
    const int *st = dispatch ? cs : gfx, nst = dispatch ? 1 : 2;
    const GfxShader *sh[2];
    for (int i = 0; i < nst; i++)
        if (!vks_known(s->prog_serial, st[i], &sh[i])) return -1;
    if (!__atomic_load_n(&LIM.ubo_max, __ATOMIC_ACQUIRE)) limits_init();
    int n = 0;
    for (int i = 0; i < nst; i++) {
        const GfxShaderRes *r;
        int nr = sh[i] ? gfx_shader_resources(sh[i], GFX_RES_SSBO, &r) : 0;
        for (int j = 0; j < nr; j++) {
            int ubo;
            p_bind_buf up = {0};
            const p_bind_buf *b = (r[j].flags & 1) ? ssbo_bound(s, st[i], &r[j], &up, &ubo) : NULL;
            VkMemSpan sp;
            if (!b || !b->addr) continue;
            uint64_t lead = sbuf_lead(b->addr), addr = b->addr - lead, size = b->size ? b->size + lead : 0;
            if (!vk_mem_resolve(addr, 1, &sp)) continue;
            uint64_t len = size && size < sp.avail ? size : sp.avail;   // as bind_range binds it
            if (len > LIM.sbo_max) len = LIM.sbo_max;
            if (!len) continue;
            if (n == max) return -1;
            out[n][0] = addr, out[n][1] = len, n++;
        }
    }
    return n;
}

// The fragment shader a context has translated for the program the scan's state has bound (vks_known, as
// vk_exec_draw_writes), for the hooks' scan_draw (vk_pass.h); NULL when none has yet.
const GfxShader *vk_exec_draw_scan_fs(const VkExec *s) {
    const GfxShader *fs = NULL;
    return s->prog && vks_known(s->prog_serial, NVN_STAGE_FS, &fs) ? fs : NULL;
}

// ---- feedback loops (maxwell.md 1.9, vk.h VkCtx.feedback)
// TotK's G-buffer and terrain shaders sample targets of the pass that renders them, at their own pixel, after earlier
// draws of the pass wrote them (albedo, normals, R32F linear depth). Maxwell reads see those writes; in Vulkan the read
// is undefined without a barrier, and on the RX 9070 it showed as dark screen-aligned blocks on the island ground
// and hid Tulin's sage spirit. Before a draw whose fragment shader samples an attachment of
// the open pass that a draw or clear of the pass wrote since the pass began or the last barrier:
// - VK_FEEDBACK_LAYOUT: the image is learned (VkTexImage.fb_learned; it has the feedback usage since its creation), the
//   pass restarts once with it in ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT, and from then on its passes attach it in that
//   layout, its descriptors carry that layout, the draws that sample it use a pipeline with the feedback flag
//   (VkPipeState.feedback) and a by-region barrier precedes such a draw.
// - VK_FEEDBACK_RESTART: the pass ends and restarts behind the full barrier (vk_exec_pass_begin).
static int in_fbl(const VkExec *ex, VkImage img) {
    for (int i = 0; i < ex->nfbl; i++)
        if (ex->fbl_img[i] == img) return 1;
    return 0;
}


static SubRange sub_of(const VkTexImage *img, const view_t *v, int hv) {
    SubRange r = {img->image, 0, img->levels, 0, img->layers};
    if (hv && v->set_levels) r.l0 = v->base_level, r.l1 = v->base_level + (v->nlevels ? v->nlevels : img->levels);
    if (hv && v->set_layers) r.a0 = v->min_layer, r.a1 = v->min_layer + (v->nlayers ? v->nlayers : img->layers);
    return r;
}

// Attachment slots of the open pass (bit 8 depth) whose subresource r covers.
static uint32_t attached_as(const VkExec *ex, const SubRange *r) {
    uint32_t m = 0;
    if (!r->image) return 0;
    for (uint32_t i = 0; i < 9; i++) {
        const VkExecTarget *t = i < 8 ? &ex->color[i] : &ex->depth;
        if (i < 8 && i >= ex->pass_ncolor) continue;
        int match = t->image == r->image ||   // the colour grade's stand-in for the scene target it reads (vk_color_grade.c)
                    (vk_color_alias_reading() && t->img && t->img->image == r->image && vk_color_is_alias(t->image));
        if (!match) continue;
        if (t->level < r->l0 || t->level >= r->l1) continue;
        if (!t->is3d && (t->base_layer + t->layers <= r->a0 || t->base_layer >= r->a1)) continue;
        m |= 1u << i;
    }
    return m;
}

// TOTK_TEX_MEMO (tex_info, feedback_scan): 0 off, 1 on, 2 (=check) computes every hit again and stops on a difference.
static int td_mode(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = cfg_value("TOTK_TEX_MEMO");
        on = !strcmp(e, "check") ? 2 : strcmp(e, "0") != 0;
    }
    return on;
}

// The subresource a texture handle samples, per handle, kept while its slot resolves the same (vks_still): a draw's
// texture bindings change the whole-scan memo below, but the handles they bind were mostly looked up before, in this
// pass or an earlier one. Direct-mapped.
static SubRange sampled_sub(uint64_t h) {   // texture lock held
    view_t v;
    int hv;
    const VkTexImage *img = vk_texture_by_id_locked((int)(h & 0xfffff), &v, &hv);
    return img ? sub_of(img, &v, hv) : (SubRange){0};
}

// Attachments of the open pass the fragment shader fs samples; kept while the shader, the texture bindings and the
// pass stay the same.

// The attachments of the open pass handle h samples (0 for no handle): its subresource from the FM memo while its slot
// resolves the same under gen (vks_still), else a lookup, which takes the texture lock into *locked and fills FM.
static uint32_t fb_handle(VkExec *ex, uint64_t h, uint32_t gen, int memo, int *locked) {
    VkExecDraw *D = ex->draw;
    if (!h) return 0;
    typeof(D->FM[0]) *f = &D->FM[(h * 0x9E3779B97F4A7C15ull) >> 51];
    if (memo && f->h == h && !vks_moves(ex, h) && vks_still(&f->gen, f->tok, h, gen)) {
        if (memo == 2) {
            if (!*locked) vk_texture_lock(), *locked = 1;
            SubRange c = sampled_sub(h);
            if (memcmp(&c, &f->r, sizeof c))
                rt_fatal("vk_exec: feedback memo of handle %#llx differs from a lookup", (unsigned long long)h);
        }
        return attached_as(ex, &f->r);
    }
    uint64_t tok = vks_token(h);   // before the lookup
    if (!*locked) vk_texture_lock(), *locked = 1;
    SubRange sr = sampled_sub(h);
    if (tok) *f = (typeof(*f)){.h = h, .tok = tok, .gen = gen, .r = sr};
    else f->h = 0;
    return attached_as(ex, &sr);
}

// TOTK_FB_KEY: delta scans (handles looked up in them), check mode's scans again and the answers that differed
static struct { uint64_t delta, looked, checked, differ; } FKS;

// TOTK_FB_KEY (fk_cur): a scan of the same shader in the same pass under the same slot generation as the last full
// scan (D->FK) looks up only the handles that changed since and takes every other handle's sampled attachments from
// D->FK. What a handle samples depends on nothing else: its subresource under that generation, and attached_as on the
// pass's targets, which stay while the pass does. The tex_serial key above, and TOTK_BIND_INC's keep, scan every handle
// again after a texture bind of a slot the shader reads, though most of its handles stayed. A switch left off records
// nothing. check: decides as on, then scans in full and logs an answer that differs.
static uint32_t feedback_scan(VkExec *ex, const GfxShader *fs) {
    VkExecDraw *D = ex->draw;
    if (ex->fb_fs == fs && ex->fb_serial == ex->fs_tex_serial && ex->fb_pass == ex->pass_serial) return ex->fb_sampled;
    // The memo holds the last prepared draw's scan of this shader in this pass, and since then no op changed a fragment
    // texture slot its pipeline reads and no slot was registered:
    // a texture bind elsewhere (tex_serial) no longer forces the scan.
    int bim = bind_inc_mode(), keep = 0;
    const uint64_t *reads = vkb_fragment_textures(D->binds);
    if (bim && reads && D->B.last_valid && D->last.fb_ok && !ex->chunked && ex->fb_fs == fs && D->last.fs == fs &&
        ex->fb_pass == ex->pass_serial && vk_texture_slots_gen() == D->last.slots_gen) {
        keep = !(ex->dirt.tex[NVN_STAGE_FS][0] & reads[0]) && !(ex->dirt.tex[NVN_STAGE_FS][1] & reads[1]);
        if (keep && bim == 1) {
            ex->fb_serial = ex->fs_tex_serial;
            return ex->fb_sampled;
        }
    }
    uint32_t kept = ex->fb_sampled;
    const GfxShaderRes *res;
    int n = vks_textures(ex, fs, &res);
    int memo = td_mode(), locked = 0;
    // TOTK_FB_KEY. Not where TOTK_BIND_INC=check compares its keep (keep set): that compare needs the full scan.
    int fk = !ex->chunked ? __atomic_load_n(&fk_cur, __ATOMIC_RELAXED) : 0, fk_hit = 0;
    uint32_t fk_m = 0;
    if (fk && !keep && D->FK.ok && D->FK.fs == fs && D->FK.pass == ex->pass_serial && D->FK.gen == vk_texture_slots_gen()) {
        uint32_t j = 0;
        for (int r = 0; r < n; r++)
            for (int k = 0; k < (res[r].count ? res[r].count : 1); k++, j++) {
                int slot = res[r].slot + k;
                uint64_t h = slot >= 0 && slot < 128 ? ex->tex[NVN_STAGE_FS][slot] : 0;
                if (h != D->FK.h[j]) D->FK.h[j] = h, D->FK.r[j] = fb_handle(ex, h, D->FK.gen, memo, &locked), FKS.looked++;
                fk_m |= D->FK.r[j];
            }
        if (locked) vk_texture_unlock(), locked = 0;
        FKS.delta++;
        if (fk == 1) {
            ex->fb_fs = fs, ex->fb_serial = ex->fs_tex_serial, ex->fb_pass = ex->pass_serial, ex->fb_sampled = fk_m;
            return fk_m;
        }
        fk_hit = 1;
    }
    uint32_t m = 0, gen = vk_texture_slots_gen();   // before any lookup
    // The full scan's handles for TOTK_FB_KEY, in the order the delta scan walks them; a shader with more than FK_MAX
    // handles, or a chunk, leaves the record invalid.
    if (fk) D->FK.fs = fs, D->FK.gen = gen, D->FK.pass = ex->pass_serial, D->FK.n = 0, D->FK.ok = 1;
    else D->FK.ok = 0;
    // TOTK_DRAWREST: the handles' memo entries, cold lines, requested side by side before the loop waits for each in turn
    if (memo && vk_drawrest)
        for (int r = 0; r < n; r++)
            for (int k = 0; k < (res[r].count ? res[r].count : 1); k++) {
                int slot = res[r].slot + k;
                uint64_t h = slot >= 0 && slot < 128 ? ex->tex[NVN_STAGE_FS][slot] : 0;
                const char *f = (const char *)&D->FM[(h * 0x9E3779B97F4A7C15ull) >> 51];
                if (h) __builtin_prefetch(f), __builtin_prefetch(f + sizeof D->FM[0] - 1);
            }
    for (int r = 0; r < n; r++)
        for (int k = 0; k < (res[r].count ? res[r].count : 1); k++) {
            int slot = res[r].slot + k;
            uint64_t h = slot >= 0 && slot < 128 ? ex->tex[NVN_STAGE_FS][slot] : 0;
            uint32_t a = fb_handle(ex, h, gen, memo, &locked);
            m |= a;
            if (!fk) continue;
            if (D->FK.n < FK_MAX) D->FK.h[D->FK.n] = h, D->FK.r[D->FK.n++] = a;
            else D->FK.ok = 0;
        }
    if (locked) vk_texture_unlock();
    if (keep) {
        if (m != kept) keep_wrong("sampled attachments", m, kept);
    }
    if (fk_hit) {   // TOTK_FB_KEY=check
        FKS.checked++;
        if (m != fk_m && FKS.differ++ < 16)
            rt_log("feedback delta check: shader %p in pass %u: the delta scan gives %#x, the full scan %#x",
                   (const void *)fs, ex->pass_serial, fk_m, m);
        if (FKS.checked % 200000 == 0)
            rt_log("feedback delta check: %llu delta scans (%llu handles looked up), %llu scanned again, %llu differed",
                   (unsigned long long)FKS.delta, (unsigned long long)FKS.looked, (unsigned long long)FKS.checked,
                   (unsigned long long)FKS.differ);
    }
    ex->fb_fs = fs, ex->fb_serial = ex->fs_tex_serial, ex->fb_pass = ex->pass_serial, ex->fb_sampled = m;
    return m;
}

// R32F linear depth needs a snapshot when the draw also writes it. A barrier orders earlier draws, but cannot order
// samples against writes of other fragments of this draw. On the RTX 3070, captures of the shrine's soft material
// blend point to those new depths selecting an empty G-buffer, producing flickering black blocks. Keep the normal
// blend and sample the depth before this draw instead. This path handles single-level, single-layer 2D colour
// images; other feedback attachments keep the existing layout/barrier handling.
#define FB_COPIES 8
typedef struct { VkTexImage img; VmaAllocation alloc; uint64_t used, gen, view_id; } FeedbackCopy;
static FeedbackCopy feedback_copies[FB_COPIES];
static struct { VkImage source; FeedbackCopy *copy; } feedback_reads[8];
static uint32_t feedback_nreads;
static uint64_t feedback_clock, feedback_gen, feedback_view_id;
static struct {
    uint64_t pairs[8][2], key;
    uint32_t count;
} feedback_bindings;
// Reuse the first hazardous draw's snapshot while the frame and attachment set match. This approximates soft
// materials blending against an earlier opaque scene, avoiding a copy and render pass restart for every mesh.
// Writes by draws that read the snapshot themselves are left out of it; mode 2 copies before every draw. A write by
// any other draw or a clear drops it (feedback_snap_written, TOTK_FEEDBACK_SNAP_WRITES): the scene it holds is then
// out of date. Without that, an eligible draw earlier in the frame could snapshot linear depth before the terrain was
// drawn, and the field geoglyphs (fragment shader a3f389d1ef445d5c), which rebuild their position from that depth
// and discard outside their box, vanished in every frame with such a decal before them.
// Measured: game 1.2.1, Hyrule Field near geoglyph 04, frame dump pass 104.
static struct { uint64_t sig, gen; VkImage image; FeedbackCopy *copy; } feedback_pass_snap;
static nvn_hmap feedback_cutouts;

// Compare the actual source-to-view mapping. Copying new pixels into the same view keeps the binding valid.
// Keep the last nonempty mapping so empty draws can use key zero without invalidating a reusable key.
static void feedback_record_bindings(void) {
    uint64_t pairs[8][2];
    for (uint32_t i = 0; i < feedback_nreads; i++) {
        pairs[i][0] = (uint64_t)(uintptr_t)feedback_reads[i].source;
        pairs[i][1] = feedback_reads[i].copy->view_id;
    }
    size_t bytes = feedback_nreads * sizeof pairs[0];
    if (feedback_bindings.count != feedback_nreads || memcmp(feedback_bindings.pairs, pairs, bytes)) {
        memcpy(feedback_bindings.pairs, pairs, bytes);
        feedback_bindings.count = feedback_nreads;
        feedback_bindings.key++;
    }
}

static uint64_t feedback_binding_key(const VkExec *ex) {
    return !ex->chunked && feedback_nreads ? feedback_bindings.key : 0;
}

// The first shrine capture implicated a cutout material draw. Classify by fragment termination rather than a
// particular game's shader bytecode hash; self-reading and blended materials are checked separately below.
// FEEDBACK_R32_COPY=2 retains the old all-material snapshot path for comparison.
static int feedback_is_cutout(const GfxShader *fs) {
    if (!feedback_cutouts.klen) nvn_hm_init(&feedback_cutouts, sizeof fs);
    uintptr_t cached = (uintptr_t)nvn_hm_get(&feedback_cutouts, &fs);
    if (cached) return (int)cached - 1;
    uint64_t words;
    const uint32_t *w = gfx_shader_spirv(fs, &words);
    int cutout = 0;
    for (uint64_t i = 5; i < words;) {
        uint32_t n = w[i] >> 16, op = w[i] & 0xffff;
        if (!n || i + n > words) { cutout = 1; break; }
        // OpKill, OpTerminateInvocation, OpDemoteToHelperInvocation (SPIR-V).
        if (op == 252 || op == 4416 || op == 5380) { cutout = 1; break; }
        i += n;
    }
    nvn_hm_put(&feedback_cutouts, &fs, (void *)(uintptr_t)(cutout + 1));
    return cutout;
}

// A wrong linear-depth read only shows up when the draw mixes its result with the G-buffer instead of replacing it.
// TotK does that two ways: fixed-function blending on the target, or a shader that samples a colour target it also
// writes and blends in the shader. The second way has blend_en = 0 and no discard, so neither the cutout test nor a
// blend test sees it; a shrine whose floor is drawn that way kept flickering. Both ways write what they sample, which
// is the hazard itself, so such a draw gets a snapshot. The linear-depth attachment is left out of that test: every
// eligible draw samples and writes it, and that alone does not colour the floor.
static int feedback_blended(const VkPipeState *s, uint32_t mask) {
    for (int i = 0; i < 8; i++)
        if (!(mask >> i & 1) && (s->color.blend_en >> i & 1) && vk_pipeline_target_wmask(s, i)) return 1;
    return 0;
}

// The captured self-blending shrine material reads and writes two G-buffer colours as well as linear depth.
// A single self-read colour also occurs in the field and is insufficient to identify this material.
static int feedback_reads_own_colour(const VkExec *ex, uint32_t mask, uint32_t wmask) {
    uint32_t colours = mask & wmask & 0xff;
    if (!(colours & (colours - 1))) return 0;
    uint32_t count = 0;
    for (; colours; colours &= colours - 1) {
        uint32_t i = (uint32_t)__builtin_ctz(colours);
        const VkTexImage *src = ex->color[i].img;
        if (src && src->format != VK_FORMAT_R32_SFLOAT && ++count == 2) return 1;
    }
    return 0;
}

// The present's frame counter and current attachment images. This is a reuse heuristic, not a content version:
// clears and writes to unchanged attachments do not change it. Snapshot-induced pass restarts keep the signature.
static uint64_t feedback_pass_sig(const VkExec *ex) {
    uint64_t h = 0xcbf29ce484222325ull ^ (uint64_t)__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    h = (h ^ ex->pass_ncolor) * 0x100000001b3ull;
    for (uint32_t i = 0; i < 8; i++)
        h = (h ^ (uint64_t)(uintptr_t)(i < ex->pass_ncolor ? ex->color[i].image : VK_NULL_HANDLE)) * 0x100000001b3ull;
    return (h ^ (uint64_t)(uintptr_t)ex->depth.image) * 0x100000001b3ull;
}

// TOTK_FEEDBACK_DEBUG=1: one line per distinct shader/attachment/decision at its first sighting,
// plus a running summary. A player's run then says which feedback draws the snapshot covers and what copying every
// eligible material would cost there.
static struct {
    uint64_t draws, eligible, copied, cutout, blended, own, skipped, stale, last[8];
    struct { const GfxShader *fs; uint32_t mask, wmask, blend_en; uint8_t ncolor, cut, blend, copied; } seen[48];
    int nseen;
} fb_stat;

static int feedback_debug(void) {
    static int on = -1;
    if (on < 0) {
        const char *v = cfg_get("TOTK_FEEDBACK_DEBUG");
        on = v && *v && strcmp(v, "0");
    }
    return on;
}

static uint64_t feedback_spv_hash(const GfxShader *fs) {
    uint64_t words, h = 0xcbf29ce484222325ull;
    const uint32_t *w = gfx_shader_spirv(fs, &words);
    for (uint64_t i = 5; i < words; i++) h = (h ^ w[i]) * 0x100000001b3ull;
    return h;
}

static void feedback_note(const VkPipeState *s, const GfxShader *fs, uint32_t mask, uint32_t wmask,
                          int cut, int blend, int copied) {
    for (int i = 0; i < fb_stat.nseen; i++)
        if (fb_stat.seen[i].fs == fs && fb_stat.seen[i].mask == mask && fb_stat.seen[i].wmask == wmask &&
            fb_stat.seen[i].blend_en == s->color.blend_en && fb_stat.seen[i].copied == copied) return;
    if (fb_stat.nseen >= 48) return;
    uint8_t ncolor = 0;
    for (int i = 0; i < 8; i++) if (s->color_fmt[i]) ncolor = (uint8_t)(i + 1);
    fb_stat.seen[fb_stat.nseen++] = (typeof(fb_stat.seen[0])){fs, mask, wmask, s->color.blend_en, ncolor,
                                                              (uint8_t)cut, (uint8_t)blend, (uint8_t)copied};
    rt_log("vk_exec: feedback draw spv=%016llx ncolor=%u cutout=%d blend=%d mask=%#x wmask=%#x blend_en=%#x "
           "fmt=%d,%d,%d,%d,%d,%d,%d,%d copied=%#x", (unsigned long long)feedback_spv_hash(fs), ncolor, cut, blend,
           mask, wmask, s->color.blend_en, s->color_fmt[0], s->color_fmt[1], s->color_fmt[2], s->color_fmt[3],
           s->color_fmt[4], s->color_fmt[5], s->color_fmt[6], s->color_fmt[7], copied);
}

static void feedback_window(void) {
    static uint64_t calls;
    if (++calls & 4095 || !feedback_debug()) return;
    rt_log("vk_exec: feedback window: %llu feedback draws, %llu eligible attachments, %llu snapshots taken, "
           "%llu skipped (not cutout, blended or self-readable), %llu cutout shaders, %llu blended draws, "
           "%llu draws reading their own colour, %llu reusable snapshots dropped by a later write",
           (unsigned long long)(fb_stat.draws - fb_stat.last[0]), (unsigned long long)(fb_stat.eligible - fb_stat.last[1]),
           (unsigned long long)(fb_stat.copied - fb_stat.last[2]), (unsigned long long)(fb_stat.skipped - fb_stat.last[6]),
           (unsigned long long)(fb_stat.cutout - fb_stat.last[3]),
           (unsigned long long)(fb_stat.blended - fb_stat.last[4]), (unsigned long long)(fb_stat.own - fb_stat.last[5]),
           (unsigned long long)(fb_stat.stale - fb_stat.last[7]));
    fb_stat.last[7] = fb_stat.stale;
    fb_stat.last[0] = fb_stat.draws, fb_stat.last[1] = fb_stat.eligible, fb_stat.last[2] = fb_stat.copied;
    fb_stat.last[3] = fb_stat.cutout, fb_stat.last[4] = fb_stat.blended, fb_stat.last[5] = fb_stat.own;
    fb_stat.last[6] = fb_stat.skipped;
}

// TOTK_FEEDBACK_SNAP_WRITES: 1 (the default) drops the reusable snapshot at a write by another draw or a clear of
// its source; 0 keeps it for the rest of the frame, as before.
static int feedback_snap_writes(void) {
    static int on = -1;
    if (on < 0) on = cfg_int("TOTK_FEEDBACK_SNAP_WRITES");
    return on;
}

// The reusable snapshot (feedback_pass_snap) no longer matches its source: the next eligible draw copies again.
static void feedback_snap_written(void) {
    feedback_pass_snap.copy = NULL;
    if (feedback_debug()) fb_stat.stale++;
}

// A clear of colour attachment slot of the open pass (vk_exec.c clear_attachment) changes what a snapshot of it holds.
void vk_exec_feedback_cleared(const VkExec *ex, uint32_t slot) {
    if (!ex->chunked && feedback_pass_snap.copy && slot < 8 && ex->color[slot].image == feedback_pass_snap.image &&
        feedback_snap_writes())
        feedback_snap_written();
}

typedef struct { VkImage image; VmaAllocation alloc; VkvImage *views; } FeedbackRetired;
static void feedback_retired_free(void *arg) {
    FeedbackRetired *r = arg;
    VkCtx *c = vk_ctx();
    vkv_free(r->views);
    vmaDestroyImage(c->vma, r->image, r->alloc);
    free(r);
}

// Remove cached views now, but keep their handles and the image until the submission being recorded has finished.
static void feedback_copy_release(FeedbackCopy *f, uint64_t fence) {
    if (!f->img.image) return;
    FeedbackRetired *r = malloc(sizeof *r);
    if (!r) rt_fatal("vk: out of memory");
    *r = (FeedbackRetired){f->img.image, f->alloc, NULL};
    vk_texture_lock();
    r->views = vkv_take(r->image);
    vk_texture_unlock();
    if (fence) vk_completion_add(fence, feedback_retired_free, r);
    else feedback_retired_free(r);
    memset(f, 0, sizeof *f);
}

static void feedback_copies_release(VkCtx *c) {
    (void)c;
    for (int i = 0; i < FB_COPIES; i++) feedback_copy_release(&feedback_copies[i], 0);
    feedback_nreads = 0;
    memset(&feedback_pass_snap, 0, sizeof feedback_pass_snap);
    nvn_hm_clear(&feedback_cutouts, NULL);
}

static FeedbackCopy *feedback_copy_get(VkExec *ex, const VkTexImage *src) {
    FeedbackCopy *best = NULL;
    for (int i = 0; i < FB_COPIES; i++) {
        FeedbackCopy *f = &feedback_copies[i];
        if (f->used == feedback_clock) continue;   // another attachment of this draw already uses it
        if (f->img.image && f->img.width == src->width && f->img.height == src->height) { best = f; break; }
        if (!best || f->used < best->used) best = f;
    }
    if (!best) rt_fatal("vk: too many linear-depth feedback attachments");
    if (!best->img.image || best->img.width != src->width || best->img.height != src->height) {
        feedback_copy_release(best, ex->fence);
        VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
            .format = VK_FORMAT_R32_SFLOAT, .extent = {src->width, src->height, 1}, .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateImage(vk_ctx()->vma, &ci, &ai, &best->img.image, &best->alloc, NULL) != VK_SUCCESS)
            rt_fatal("vk: linear-depth feedback snapshot allocation failed");
        rt_log("vk_exec: linear-depth feedback snapshot %ux%u", src->width, src->height);
    }
    // A recreated VkImage can get a recycled handle. A changed swizzle or view type can select a different view
    // even on a reused image, so renew the binding identity independently of the copied contents.
    if (!best->view_id || best->img.view_type != src->view_type || best->img.aspect != src->aspect ||
        best->img.alpha_one != src->alpha_one || memcmp(best->img.chan, src->chan, sizeof src->chan) ||
        memcmp(best->img.swz, src->swz, sizeof src->swz)) best->view_id = ++feedback_view_id;
    VkImage image = best->img.image;
    best->img = *src;   // preserve the texture's swizzle and sampled-view metadata
    best->img.image = image;
    best->img.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    best->used = feedback_clock;
    return best;
}

static int feedback_copy_mode(void) {
    static int on = -1;
    if (on < 0) on = cfg_int("TOTK_FEEDBACK_R32_COPY");
    return on;
}

// Whether feedback_snapshot could act on a draw of the current pass: a cheap test before the texture scan. The debug
// counters cover every pass.
static int feedback_snapshot_possible(const VkExec *ex) {
    if (!feedback_copy_mode()) return 0;
    if (feedback_debug()) return 1;
    for (uint32_t i = 0; i < ex->pass_ncolor; i++)
        if (ex->color[i].img && ex->color[i].img->format == VK_FORMAT_R32_SFLOAT) return 1;
    return 0;
}

static uint32_t feedback_snapshot(VkExec *ex, const GfxShader *fs, uint32_t mask) {
    if (!mask) return 0;
    int on = feedback_copy_mode();
    if (!on) return 0;
    VkPipeState s = ex->pipe;
    s.fs = fs;
    uint32_t wmask = 0, elig = 0;
    for (uint32_t i = 0; i < ex->pass_ncolor; i++) {
        const VkExecTarget *t = &ex->color[i];
        const VkTexImage *src = t->img;
        if (vk_pipeline_target_wmask(&s, (int)i)) wmask |= 1u << i;
        if (!(mask >> i & 1) || !(wmask >> i & 1) || !src || src->format != VK_FORMAT_R32_SFLOAT ||
            src->type != VK_IMAGE_TYPE_2D || src->levels != 1 || src->layers != 1 || src->samples != 1 ||
            src->image != t->image || !(src->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) continue;
        elig |= 1u << i;
    }
    int debug = feedback_debug();
    if (!elig && !debug) return 0;
    int cut = feedback_is_cutout(fs);
    int blend = feedback_blended(&s, mask);
    int own = feedback_reads_own_colour(ex, mask, wmask);
    int skip = on == 1 && !cut && !blend && !own;
    if (debug) {
        uint64_t n = (uint64_t)__builtin_popcount(elig);
        fb_stat.draws++, fb_stat.cutout += (uint64_t)cut, fb_stat.blended += (uint64_t)blend;
        fb_stat.own += (uint64_t)own;
        fb_stat.eligible += n;
        if (skip) fb_stat.skipped += n;
        if (!elig || skip) feedback_note(&s, fs, mask, wmask, cut, blend, 0);
    }
    if (!elig || skip) return 0;
    feedback_clock++;
    uint32_t copied = 0;
    uint64_t sig = on == 1 ? feedback_pass_sig(ex) : 0;
    typeof(feedback_pass_snap) cached = feedback_pass_snap;
    if (on == 1 && cached.copy && cached.sig == sig && cached.copy->gen == cached.gen && cached.copy->img.image)
        for (uint32_t i = 0; i < 8; i++)
            if ((elig >> i & 1) && cached.image == ex->color[i].img->image) {
                // Reserve before allocating any other attachment, including lower-numbered ones.
                cached.copy->used = feedback_clock;
                break;
            }
    for (uint32_t i = 0; i < 8; i++) {
        if (!(elig >> i & 1)) continue;
        const VkTexImage *src = ex->color[i].img;
        copied |= 1u << i;
        // Two attachment slots may name the same image: one snapshot serves both.
        int found = 0;
        for (uint32_t k = 0; k < feedback_nreads; k++) if (feedback_reads[k].source == src->image) found = 1;
        if (found) continue;
        // Bind the cached snapshot without another copy. Reserve it so another attachment cannot overwrite it.
        if (on == 1 && cached.copy && cached.sig == sig && cached.image == src->image &&
            cached.copy->gen == cached.gen && cached.copy->img.image) {
            feedback_reads[feedback_nreads++] = (typeof(feedback_reads[0])){src->image, cached.copy};
            continue;
        }
        FeedbackCopy *f = feedback_copy_get(ex, src);
        f->gen = ++feedback_gen;
        vk_exec_barrier(ex);   // end rendering and put the source in GENERAL before the copy
        VkImageMemoryBarrier2 ib = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = f->img.image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &ib};
        vkCmdPipelineBarrier2(ex->cb, &di);
        VkImageCopy region = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .extent = {src->width, src->height, 1}};
        vkCmdCopyImage(ex->cb, src->image, VK_IMAGE_LAYOUT_GENERAL, f->img.image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
        ex->recorded += 2;
        if (debug) fb_stat.copied++;
        feedback_reads[feedback_nreads++] = (typeof(feedback_reads[0])){src->image, f};
        if (on == 1) feedback_pass_snap = (typeof(feedback_pass_snap)){sig, f->gen, src->image, f};
    }
    if (debug) feedback_note(&s, fs, mask, wmask, cut, blend, (int)copied);
    feedback_record_bindings();
    if (!ex->in_pass) vk_exec_pass_begin(ex);   // the full barrier makes new copies visible to fragment sampling
    return copied;
}

// Before the pipeline lookup: snapshot writable linear depth, then order the remaining feedback attachments.
// Returns attachments still sampled directly in the feedback layout (the pipeline flag and feedback_barrier).
static uint32_t feedback_prepare(VkExec *ex, const GfxShader *fs) {
    // The snapshot tables (feedback_copies, feedback_reads) and their counters are one recording context's. The
    // contexts of a chunked replay (TOTK_REPLAY_WORKERS) record at the same time, and a chunk starts with every image in
    // GENERAL and re-begins the pass it lands in, so a chunk keeps the barrier and layout handling and takes no
    // snapshots; its tex_info must not read another context's bindings either.
    int snap = !ex->chunked;
    if (snap) {
        feedback_window();
        feedback_nreads = 0;
    }
    int mode = vk_ctx()->feedback;
    if (mode == VK_FEEDBACK_OFF || !fs || !ex->in_pass) return 0;
    // No attachment written since the last barrier and none in the feedback layout: the scan can only matter to the
    // snapshot, which a draw that reads and writes its own linear depth needs even as the first writer after a barrier.
    if (!ex->fb_dirty && !ex->fbl_mask && !(snap && feedback_snapshot_possible(ex))) return 0;
    uint32_t m = feedback_scan(ex, fs);
    if (snap) m &= ~feedback_snapshot(ex, fs, m);
    uint32_t d = m & ex->fb_dirty;
    if (d) ex->fr.fb_draws++;
    if (ex->pass_samples > 1) {
        // MSAA companion images are attached instead of 1x targets: no Vulkan feedback loop exists, but if a decal
        // or water draw samples a 1x target that earlier MSAA draws wrote to, flush MSAA -> 1x so it sees fresh data.
        if (d) {
            vk_exec_pass_end(ex);
            vk_msaa_flush(ex);
            vk_exec_pass_begin(ex);
            ex->fr.fb_restarts++;
        }
        return 0;
    }
    if (d & ~(mode == VK_FEEDBACK_LAYOUT ? ex->fbl_mask : 0)) {
        if (mode == VK_FEEDBACK_LAYOUT)
            for (uint32_t i = 0; i < 9; i++) {
                const VkExecTarget *t = i < 8 ? &ex->color[i] : &ex->depth;
                if ((d >> i & 1) && t->img && t->img->fb_usage) ((VkTexImage *)t->img)->fb_learned = 1;
            }
        vk_exec_pass_end(ex);
        vk_exec_pass_begin(ex);   // learned targets now in the feedback layout; the full barrier cleared fb_dirty
        ex->fr.fb_restarts++;
    }
    return mode == VK_FEEDBACK_LAYOUT ? m & ex->fbl_mask : 0;
}

// By-region barrier inside the pass: earlier writes of the attachments m (bit 8 depth/stencil) become visible to this
// draw's fragment shader reads. It waits only for the kind of attachment output m names: with the depth writes waited
// for as well, the barriers feedback_split adds in Hyrule Castle's dining hall cost 2.4 ms of GPU time a frame on an
// RTX 5070 at 3840x2160 instead of 0.9 ms.
static void feedback_barrier(VkExec *ex, uint32_t m) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                           .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                           .dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
    uint32_t covered = 0;
    if (m & 0xff) {
        mb.srcStageMask |= VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        mb.srcAccessMask |= VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        covered |= 0xff;
    }
    if (m & 0x100) {
        mb.srcStageMask |= VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        mb.srcAccessMask |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        covered |= 0x100;
    }
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT,
                           .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(ex->cb, &di);
    ex->recorded++;
    ex->fb_dirty &= ~covered;
    ex->fr.fb_barriers++;
}

// Marks the attachments the draw with state s writes: colour targets with a nonzero effective write mask, depth with
// depth writes or the stencil test on. With fbl, the draw's sampled attachments in the feedback layout, nonzero it
// returns every colour target the draw writes (feedback_split needs them); otherwise it skips the targets already
// marked and returns 0.
static uint32_t feedback_written(VkExec *ex, const VkPipeState *s, uint32_t fbl) {
    if (vk_ctx()->feedback == VK_FEEDBACK_OFF) return 0;
    if (!ex->chunked && feedback_pass_snap.copy && feedback_snap_writes()) {
        // This draw's snapshot bindings are the ones feedback_prepare just recorded (feedback_reads).
        int reads_snap = 0;
        for (uint32_t k = 0; k < feedback_nreads; k++)
            if (feedback_reads[k].copy == feedback_pass_snap.copy) reads_snap = 1;
        if (!reads_snap)
            for (uint32_t i = 0; i < ex->pass_ncolor; i++)
                if (ex->color[i].image == feedback_pass_snap.image && vk_pipeline_target_wmask(s, (int)i)) {
                    feedback_snap_written();
                    break;
                }
    }
    if (ex->depth.image && !(ex->fb_dirty & 0x100) && ((s->ds.dt && s->ds.dw) || s->ds.st)) ex->fb_dirty |= 0x100;
    uint32_t w = 0;
    for (uint32_t i = 0; i < ex->pass_ncolor; i++)
        if (ex->color[i].image && (fbl || !(ex->fb_dirty >> i & 1)) && vk_pipeline_target_wmask(s, (int)i))
            w |= 1u << i;
    ex->fb_dirty |= w;
    return fbl ? w : 0;
}

// ---- feedback within one draw
// TotK's G-buffer decals (Hyrule Castle's floors: fragment shaders eca3008f8dd6b919, 9227b162aca00d33,
// adcdc043c21ff486) blend in the shader: each fragment samples the albedo and normal targets at its own pixel and
// writes them back with blending off, depth test LEQUAL and no depth writes. A decal mesh is several pieces in one
// indexed draw, and pieces overlap: where they do, the later piece has to read what the earlier one wrote, as with
// blending. Vulkan orders such a read only behind a barrier, so on an RTX 5070 the later piece read the earlier one's
// result in some 16x16 pixel tiles and the floor under it in others: tile and dirt swapping in screen-aligned squares
// that changed from frame to frame. Depth-writing draws (such as cave/terrain meshes, shader 7952156a8ff8a724, which
// otherwise split into 6,000-7,200 barriers a frame) are not decals and are recorded whole.
//
// feedback_split records such a draw as runs of pieces in draw order, a piece being the triangles joined through
// shared vertex indices, with a feedback_barrier between runs. With the depth test on and LESS, LEQUAL or EQUAL a
// fragment survives only at the surface already in the depth buffer, so two pieces meet at a pixel only where they
// meet in 3D: the runs are then grouped into batches, and a barrier goes in only before a run whose position bounds
// meet those of an earlier run of another piece in its batch (boxes_meet). Pieces that share positions but not
// indices, such as dirt laid over a tile with the same corners, stay different pieces and get their barrier. Without
// that depth test, or when the positions cannot be read, every run gets a barrier. The result is cached per recording
// context (VkExecDraw.FBS) while write-watch sees no writes to the index or position buffers.
//
// The bounds tolerance eps is the draw's largest extent over FB_SPLIT_EPS_DIV, so it means the same for positions in
// floats and in 16-bit integers. In Hyrule Castle's dining hall (3840x2160, RTX 5070) the largest decal draw has 23,924
// triangles in 12,298 runs, mostly two-triangle quads, which batch into 1,545 with this eps (1,427 with none, 8,255
// with an eps of a 64th); the frame records 282 feedback barriers on average, 3,102 at most.
//
// Limits keep the CPU work of a draw bounded: a batch holds at most FB_SPLIT_SCAN runs, so the bounds test of each run
// looks at no more than that many before it; a draw of more than FB_SPLIT_TRIS triangles or FB_SPLIT_MAX batches is
// recorded whole, as is one of more than FB_SPLIT_UNWATCHED_TRIS triangles whose indices are not write-watched (it
// would be split again at every draw); positions that are not write-watched over that size give a barrier per run.
enum {
    FB_SPLIT_MAX = 4096, FB_SPLIT_SCAN = 256, FB_SPLIT_TRIS = 1 << 16, FB_SPLIT_UNWATCHED_TRIS = 1 << 12,
    FB_SPLIT_EPS_DIV = 4096
};

static uint32_t find_root(uint32_t *par, uint32_t a) {
    while (par[a] != a) a = par[a] = par[par[a]];
    return a;
}

// The slot of key v among 2^(64 - shift) open-addressing slots: the top bits of a 64-bit multiplicative hash, which
// every bit of the key reaches.
static inline uint32_t hash_slot(uint32_t v, int shift) {
    return (uint32_t)((uint64_t)v * 0x9E3779B97F4A7C15ull >> shift);
}

static inline uint32_t read_index(const void *ib, int itype, uint32_t i) {
    return itype == NVN_INDEX_TYPE_UNSIGNED_BYTE    ? ((const uint8_t *)ib)[i]
           : itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? ((const uint16_t *)ib)[i]
                                                    : ((const uint32_t *)ib)[i];
}

// The pieces of the triangle list whose 3 * ntri indices of type itype are at ib, as runs of one piece in draw order:
// the triangle after each run into end[] and its piece into comp[], each with room for ntri. Returns the number of
// runs, 0 when memory runs out.
static uint32_t piece_runs(const void *ib, int itype, uint32_t ntri, uint32_t *end, uint32_t *comp) {
    uint32_t n = 3 * ntri, hn = 1;
    while (hn < 2 * n) hn <<= 1;
    int shift = 64 - __builtin_ctz(hn);
    uint32_t *key = malloc(sizeof *key * hn), *node = malloc(sizeof *node * hn), *par = malloc(sizeof *par * n),
             *tri = malloc(sizeof *tri * n);
    uint32_t runs = 0;
    if (key && node && par && tri) {
        memset(node, 0xff, sizeof *node * hn);
        uint32_t nodes = 0;
        for (uint32_t i = 0; i < n; i++) {   // vertex index -> union-find node, by open addressing
            uint32_t v = read_index(ib, itype, i), h = hash_slot(v, shift);
            while (node[h] != UINT32_MAX && key[h] != v) h = (h + 1) & (hn - 1);
            if (node[h] == UINT32_MAX) key[h] = v, node[h] = nodes, par[nodes] = nodes, nodes++;
            tri[i] = node[h];
        }
        for (uint32_t t = 0; t < ntri; t++)
            for (int k = 1; k < 3; k++) {
                uint32_t a = find_root(par, tri[3 * t]), b = find_root(par, tri[3 * t + k]);
                if (a != b) par[b] = a;
            }
        for (uint32_t t = 1; t <= ntri; t++) {
            uint32_t c = find_root(par, tri[3 * t - 3]);
            if (t < ntri && find_root(par, tri[3 * t]) == c) continue;
            comp[runs] = c, end[runs++] = t;
        }
    }
    free(key), free(node), free(par), free(tri);
    return runs;
}

static float half_to_float(uint16_t h) {
    uint32_t s = (uint32_t)(h >> 15) << 31, e = (h >> 10) & 31, m = h & 1023;
    if (e == 0) return m ? (s ? -1.0f : 1.0f) * (float)m * (1.0f / 16777216.0f) : 0.0f;
    uint32_t u = e == 31 ? (s | (255u << 23) | (m << 13)) : (s | ((e + 112) << 23) | (m << 13));
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

static uint32_t pos_attr_bytes(uint32_t fmt) {
    switch (fmt) {
    case 0x22: case 0x2e: return 12;
    case 0x1d: case 0x29: case 0x1e: case 0x2a: case 0x20: case 0x2c: case 0x1f: case 0x2b: case 0x21: case 0x2d:
        return 6;
    default: return 0;
    }
}

static int decode_pos3(const uint8_t *p, uint32_t fmt, float out[3]) {
    switch (fmt) {
    case 0x22: case 0x2e:
        memcpy(out, p, 12);
        break;
    case 0x1d: case 0x29: {
        uint16_t h[3];
        memcpy(h, p, 6);
        out[0] = half_to_float(h[0]), out[1] = half_to_float(h[1]), out[2] = half_to_float(h[2]);
        break;
    }
    case 0x1e: case 0x2a: case 0x20: case 0x2c: {
        uint16_t u[3];
        memcpy(u, p, 6);
        out[0] = (float)u[0], out[1] = (float)u[1], out[2] = (float)u[2];
        break;
    }
    case 0x1f: case 0x2b: case 0x21: case 0x2d: {
        int16_t s[3];
        memcpy(s, p, 6);
        out[0] = (float)s[0], out[1] = (float)s[1], out[2] = (float)s[2];
        break;
    }
    default:
        return 0;
    }
    for (int c = 0; c < 3; c++)
        if (!(out[c] == out[c]) || out[c] > 1e30f || out[c] < -1e30f) return 0;
    return 1;
}

// The position bounds of each of the draw's nruns runs (they end at end[]) from vertex attribute 0, which the vertex
// shader reads as a position (VkExecDraw.fb_pos): min x, y, z then max x, y, z in box[], and the largest extent of the
// whole draw in *ext. Returns 0 when the attribute cannot be read on the host, or is not write-watched and the draw
// has more than FB_SPLIT_UNWATCHED_TRIS triangles; else the range read goes to *vb_lo and *vb_len and its write-watch
// generation to *vb_gen (*vb_tracked 0: not write-watched).
static int run_boxes(const VkExec *ex, const p_draw_idx *d, uint32_t nruns, const uint32_t *end, float (*box)[6],
                     float *ext, uint32_t ep, uint64_t *vb_lo, uint64_t *vb_len, uint32_t *vb_gen, int *vb_tracked) {
    va_st va;
    memcpy(&va, &ex->pipe.vattr[0], sizeof va);
    uint32_t need = pos_attr_bytes(va.fmt);
    if (!need || va.stream >= 16) return 0;
    uint32_t stride = ex->pipe.vstream[va.stream].stride;
    if (!stride || ex->pipe.vstream[va.stream].divisor) return 0;
    const NVNbufferRange *r = &ex->vbuf[va.stream];
    if (!r->address) return 0;
    const void *ib = (const void *)(uintptr_t)d->ibuf;
    uint32_t n = 3 * end[nruns - 1];
    int64_t min_v = INT64_MAX, max_v = INT64_MIN;
    for (uint32_t i = 0; i < n; i++) {
        int64_t vi = (int64_t)read_index(ib, d->itype, i) + d->base_vertex;
        if (vi < min_v) min_v = vi;
        if (vi > max_v) max_v = vi;
    }
    if (min_v < 0) return 0;
    uint64_t off_lo = (uint64_t)min_v * stride + va.offset, off_hi = (uint64_t)max_v * stride + va.offset + need;
    if (off_hi > r->size || off_hi < off_lo) return 0;
    uint64_t lo = r->address + off_lo, len = off_hi - off_lo;
    VkMemSpan sp;
    if (!vk_mem_resolve(lo, len, &sp) || sp.alloc) return 0;
    uint32_t gen = 0;
    int tracked = vk_mem_changed_snap(lo, len, 0, ep, &gen) >= 0;
    if (!tracked && n / 3 > FB_SPLIT_UNWATCHED_TRIS) return 0;
    float all[6] = {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
    for (uint32_t rr = 0, i = 0; rr < nruns; rr++) {
        float *b = box[rr];
        b[0] = b[1] = b[2] = 1e30f, b[3] = b[4] = b[5] = -1e30f;
        for (; i < 3 * end[rr]; i++) {
            int64_t vi = (int64_t)read_index(ib, d->itype, i) + d->base_vertex;
            float p[3];
            if (!decode_pos3((const uint8_t *)(uintptr_t)(r->address + (uint64_t)vi * stride + va.offset), va.fmt, p))
                return 0;
            for (int c = 0; c < 3; c++) {
                if (p[c] < b[c]) b[c] = p[c];
                if (p[c] > b[3 + c]) b[3 + c] = p[c];
            }
        }
        for (int c = 0; c < 3; c++) {
            if (b[c] < all[c]) all[c] = b[c];
            if (b[3 + c] > all[3 + c]) all[3 + c] = b[3 + c];
        }
    }
    *ext = fmaxf(all[3] - all[0], fmaxf(all[4] - all[1], all[5] - all[2]));
    *vb_lo = lo, *vb_len = len, *vb_gen = gen, *vb_tracked = tracked;
    return 1;
}

// Whether the boxes a and b (min x, y, z then max x, y, z) may hold a point of both pieces: on an axis along which
// either piece is flat (its extent at most eps) their ranges come within eps; on any other axis their ranges overlap
// by more than a point, since two pieces whose ranges only touch there meet at most on the plane between them, along
// an edge that the rasterizer gives to one of them.
static int boxes_meet(const float *a, const float *b, float eps) {
    for (int c = 0; c < 3; c++) {
        if (a[3 + c] - a[c] <= eps || b[3 + c] - b[c] <= eps) {
            if (a[c] > b[3 + c] + eps || b[c] > a[3 + c] + eps) return 0;
        } else if (a[c] >= b[3 + c] || b[c] >= a[3 + c]) {
            return 0;
        }
    }
    return 1;
}

// Groups the nruns runs that end at end[] into batches in draw order: a run starts a new batch when its box comes
// within eps of the box of an earlier run of another piece in the batch, or when the batch holds FB_SPLIT_SCAN runs.
// Writes the triangle after each batch over end[] and returns their number.
static uint32_t batch_runs(uint32_t nruns, uint32_t *end, const uint32_t *comp, float (*box)[6], float eps) {
    uint32_t nbatch = 0, bstart = 0;
    for (uint32_t rr = 1; rr < nruns; rr++) {
        if (rr - bstart == FB_SPLIT_SCAN) {
            end[nbatch++] = end[rr - 1], bstart = rr;
            continue;
        }
        for (uint32_t q = bstart; q < rr; q++) {
            if (comp[q] != comp[rr] && boxes_meet(box[rr], box[q], eps)) {
                end[nbatch++] = end[rr - 1], bstart = rr;
                break;
            }
        }
    }
    end[nbatch++] = end[nruns - 1];
    return nbatch;
}

// TOTK_FEEDBACK_SPLIT (feedback_split = auto|0|1): how many barriers a frame the split may add. 0 splits nothing, 1
// splits every eligible draw. auto splits every eligible draw except on AMD, where it stops at FB_SPLIT_AMD_BUDGET
// barriers a frame and records the frame's later decal draws whole. On AMD an in-pass barrier waits for the whole GPU
// to drain: the Lightning Temple entrance (game 1.2.1, scene 2496x1404) records 3,844 barriers a frame, and its
// G-buffer pass took 44.1 ms with them and 30.3 ms without on the Radeon iGPU of a Ryzen 7000 (Vulkan 1.4.315); an
// RTX 4090 spends 0.12 ms on 650 of them outside Nachoyah Shrine. On a Radeon RX 6600 at
// 2496x1404 a frame with the same draws took 14 ms of GPU time on 1.4.1, before the split, and 40-48 ms with it (issue
// #195, the Zonai walls by Nachoyah Shrine). Hyrule Castle's dining hall, the scene the split was made for, records
// 282 barriers a frame on average.
enum { FB_SPLIT_AMD_BUDGET = 256 };

static uint32_t feedback_split_cap(void) {   // barriers a frame; UINT32_MAX without a limit, 0 off
    static int64_t cap = -1;
    if (cap < 0) {
        const char *e = cfg_get("TOTK_FEEDBACK_SPLIT");
        cap = e && !strcmp(e, "0") ? 0
              : (e && !strcmp(e, "1")) || !vk_caps.amd ? UINT32_MAX : FB_SPLIT_AMD_BUDGET;
        rt_log("vk_exec: decal draws split for feedback: %s (feedback_split = %s)",
               !cap ? "off" : cap == UINT32_MAX ? "every one" : "up to 256 barriers a frame (AMD)", e && *e ? e : "auto");
    }
    return (uint32_t)cap;
}

// Takes need barriers of the frame's budget; 0 when they do not fit, and the draw is recorded whole. The contexts of a
// chunked replay record on several threads, so the count is atomic; the frame is gfx_counters.frames.
static int feedback_split_budget(uint32_t need) {
    static uint64_t frame;
    static uint32_t used;
    uint32_t cap = feedback_split_cap();
    if (cap == UINT32_MAX) return 1;
    if (need > cap) return 0;
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), was = __atomic_load_n(&frame, __ATOMIC_RELAXED);
    if (was != f && __atomic_compare_exchange_n(&frame, &was, f, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
        __atomic_store_n(&used, 0, __ATOMIC_RELAXED);
    if (__atomic_add_fetch(&used, need, __ATOMIC_RELAXED) <= cap) return 1;
    __atomic_sub_fetch(&used, need, __ATOMIC_RELAXED);
    return 0;
}

// The indexed draw being recorded (op_draw_idx), its indices bound: when its fragment shader samples a colour target
// it writes (D->fb_self), depth writes are off (decal draws), and it is a list of triangles whose indices the CPU can
// read, records it as runs of pieces with a feedback_barrier between them, as the comment above says. Returns 0 when
// it does not, and the caller records the draw whole.
static int feedback_split(VkExec *ex, const p_draw_idx *d, int host_readable) {
    VkExecDraw *D = ex->draw;
    if (!D->fb_self || !feedback_split_cap() || (D->B.st.ds.dt && D->B.st.ds.dw) || d->prim != NVN_DRAW_PRIMITIVE_TRIANGLES ||
        d->instances > 1 || !host_readable || d->count < 6 || (uint32_t)d->count / 3 > FB_SPLIT_TRIS)
        return 0;
    if (!D->FBS && !(D->FBS = calloc(1, sizeof *D->FBS))) return 0;
    static const uint32_t isize[3] = {1, 2, 4};
    uint32_t ntri = (uint32_t)d->count / 3;
    uint64_t ib_bytes = (uint64_t)d->count * isize[d->itype];
    int df = D->B.st.ds.df;
    uint32_t batched = D->fb_pos && ex->depth.image && D->B.st.ds.dt &&
                       (df == NVN_DEPTH_FUNC_LESS || df == NVN_DEPTH_FUNC_EQUAL || df == NVN_DEPTH_FUNC_LEQUAL);
    va_st va;
    memcpy(&va, &ex->pipe.vattr[0], sizeof va);
    uint32_t vb_stride = va.stream < 16 && !ex->pipe.vstream[va.stream].divisor ? ex->pipe.vstream[va.stream].stride : 0;
    uint64_t vb_addr = va.fmt && va.stream < 16 && vb_stride ? ex->vbuf[va.stream].address : 0;
    uint64_t vb_size = vb_addr ? ex->vbuf[va.stream].size : 0;
    uint32_t ep = vk_texture_epoch();
    uint64_t pgen = vk_mem_pool_gen();
    uint64_t kh = d->ibuf * 0x9E3779B97F4A7C15ull ^ vb_addr * 0xBF58476D1CE4E5B9ull ^
                  ((uint64_t)(uint32_t)d->count << 32) ^ ((uint64_t)ex->pipe.vattr[0] << 16) ^
                  ((uint64_t)vb_stride << 8) ^ (uint64_t)(uint32_t)d->base_vertex ^ (uint64_t)d->itype ^ batched << 4;
    uint32_t set = (uint32_t)((kh ^ (kh >> 32)) & (FB_SPLIT_SETS - 1));
    FbSplitEnt *e = NULL;
    int hit = 0;
    for (int w = 0; w < FB_SPLIT_WAYS; w++) {
        FbSplitEnt *cand = &D->FBS->e[set][w];
        if (cand->ibuf == d->ibuf && cand->vb_addr == vb_addr && cand->vb_size == vb_size &&
            cand->count == (uint32_t)d->count && cand->itype == (uint32_t)d->itype &&
            cand->base_vertex == d->base_vertex && cand->vattr0 == ex->pipe.vattr[0] &&
            cand->vb_stride == vb_stride && cand->pool_gen == pgen && cand->batched == batched) {
            e = cand, hit = 1;
            break;
        }
    }
    if (hit && e->epoch != ep) {
        uint32_t ib_now = 0, vb_now = 0;
        int ok = vk_mem_changed_snap(e->ibuf, ib_bytes, e->ib_gen, ep, &ib_now) == 0;
        if (ok && e->vb_len) ok = vk_mem_changed_snap(e->vb_lo, e->vb_len, e->vb_gen, ep, &vb_now) == 0;
        if (ok) e->ib_gen = ib_now, e->vb_gen = vb_now, e->epoch = ep;
        else hit = 0;
    }
    const uint32_t *ends = NULL;
    uint32_t nbatch = 0;
    uint32_t *tmp_end = NULL;
    if (hit) {
        nbatch = e->nbatch, ends = e->ends;
    } else {
        uint32_t ib_gen = 0;
        int ib_tracked = vk_mem_changed_snap(d->ibuf, ib_bytes, 0, ep, &ib_gen) >= 0;
        if (!ib_tracked && ntri > FB_SPLIT_UNWATCHED_TRIS) return 0;
        tmp_end = malloc(sizeof *tmp_end * ntri);
        uint32_t *comp = malloc(sizeof *comp * ntri);
        if (!tmp_end || !comp) return free(tmp_end), free(comp), 0;
        nbatch = piece_runs((const void *)(uintptr_t)d->ibuf, d->itype, ntri, tmp_end, comp);
        uint64_t vb_lo = 0, vb_len = 0;
        uint32_t vb_gen = 0;
        int vb_tracked = 1;
        if (nbatch >= 2 && batched) {
            float (*box)[6] = malloc(sizeof *box * nbatch);
            float ext = 0;
            if (box && run_boxes(ex, d, nbatch, tmp_end, box, &ext, ep, &vb_lo, &vb_len, &vb_gen, &vb_tracked))
                nbatch = batch_runs(nbatch, tmp_end, comp, box, ext / FB_SPLIT_EPS_DIV);
            else
                vb_lo = 0, vb_len = 0, vb_gen = 0, vb_tracked = 1;
            free(box);
        }
        free(comp);
        if (ib_tracked && vb_tracked) {
            if (!e) {
                int w = D->FBS->rr[set]++ & (FB_SPLIT_WAYS - 1);
                for (int k = 0; k < FB_SPLIT_WAYS; k++)
                    if (!D->FBS->e[set][k].ibuf) { w = k; break; }
                e = &D->FBS->e[set][w];
            }
            free(e->ends);
            e->ends = nbatch >= 2 && nbatch <= FB_SPLIT_MAX ? malloc(sizeof *e->ends * nbatch) : NULL;
            if (e->ends) memcpy(e->ends, tmp_end, sizeof *e->ends * nbatch);
            e->ibuf = d->ibuf, e->vb_addr = vb_addr, e->vb_size = vb_size, e->vb_lo = vb_lo, e->vb_len = vb_len;
            e->pool_gen = pgen, e->count = (uint32_t)d->count, e->itype = (uint32_t)d->itype;
            e->base_vertex = d->base_vertex, e->vattr0 = ex->pipe.vattr[0], e->vb_stride = vb_stride;
            e->ib_gen = ib_gen, e->vb_gen = vb_gen, e->epoch = ep, e->nbatch = nbatch, e->batched = batched;
            ends = e->ends;
            free(tmp_end), tmp_end = NULL;
        } else {
            ends = tmp_end;
        }
    }
    if (nbatch < 2 || nbatch > FB_SPLIT_MAX || !ends || !feedback_split_budget(nbatch - 1)) return free(tmp_end), 0;
    for (uint32_t r = 0, start = 0; r < nbatch; start = ends[r++]) {
        if (r) feedback_barrier(ex, D->fb_self);
        vkCmdDrawIndexed(ex->cb, 3 * (ends[r] - start), 1, 3 * start, d->base_vertex, (uint32_t)d->base_instance);
        ex->recorded++;
    }
    free(tmp_end);
    ex->fb_dirty |= D->fb_wr;   // the last batch wrote them after the barrier before it
    ex->fr.fb_splits++;
    return 1;
}

static void tex_info_full(VkExec *ex, const GfxShaderRes *r, uint64_t h, int storage, int separate,
                          VkDescriptorImageInfo *out, VkImage *image, const VkTexImage **ti);

// Sampled-texture descriptors per (handle, resource type, separate), kept while nothing they derive from changed: the
// slot's resolution and texture entry (vks_still) and the samplers (vk_sampler_gen); the layout is set again on every
// hit from the images in the feedback layout (in_fbl of the image kept with it). The first binding of a slot in a submission (vk_texture_epoch) still makes the slot lookup
// for its storage check; a re-upload writes the same image, so the descriptor stays. Draws bind the same textures
// thousands of times a frame (15,000 lookups a frame in the monsters fight); a hit skips the slot lookup, the view key
// with its hash probe and the sampler lookup. Storage images, which note their binding per submission, are
// not kept. Direct-mapped; the texture lock only for the lookups (tex_lock). TOTK_TEX_MEMO=0 turns it off; =check computes every hit again and stops
// on a difference.
// The texture lock, taken on the first lookup that needs it (*locked): a memo hit needs none, and the contexts of a
// chunked replay take it from several threads.
static void tex_lock(int *locked) {
    if (!*locked) vk_texture_lock(), *locked = 1;
}

static TexMemo *td_entry(VkExecDraw *D, uint64_t h, uint16_t type, int separate) {
    return &D->TD[(h * 0x9E3779B97F4A7C15ull ^ (uint64_t)type << 7 ^ (uint64_t)separate) >> 51];
}

// The memo entry of a texture whose descriptor is about to be made, a cold line: several are fetched side by side.
static void bind_ahead(VkExec *ex, const VkbItem *it) {
    uint64_t h = ex->tex[it->stage][it->slot];
    if (!h || !vk_drawrest || !td_mode()) return;
    const char *e = (const char *)td_entry(ex->draw, h, it->res->type, it->res->separate);
    __builtin_prefetch(e), __builtin_prefetch(e + sizeof(TexMemo) - 1);
}

// TOTK_TEXCHK_PUSH: the memo's push fields from the entry img that a full storage check of submission ep just saw
// (texture lock held). No image, an entry never uploaded, a storage past the address limit or over 4 regions: pull.
static void tp_fill(TexMemo *m, const VkTexImage *img, uint32_t ep) {
    uint32_t wg = 0, st = VK_TEXCHK_PULL, r0 = 0, nr = 1;
    uint64_t a, sz;
    if (img) st = (uint32_t)vk_texture_push_base(img, &wg, &a, &sz);
    if (st == VK_TEXCHK_REGIONS && !sz) st = VK_TEXCHK_NONE;   // vk_mem_changed_snap: an empty range never changed
    if (st == VK_TEXCHK_REGIONS) {
        uint64_t lo = a & ~0xfffull, hi = (a + sz + 0xfff) & ~0xfffull;   // the pages make_fresh_snap asks about
        uint64_t q0 = lo >> 21, q1 = (hi - 1) >> 21;
        if (hi > RT_ADDRESS_LIMIT || q1 - q0 > 3) st = VK_TEXCHK_PULL;
        else r0 = (uint32_t)q0, nr = (uint32_t)(q1 - q0 + 1);
    }
    m->wg = wg;
    m->push = st | (nr - 1) << 2 | (ep & 127) << 4 | r0 << 11;
}

// TOTK_TEXCHK_PUSH: whether the memo hit m, bound first in submission ep, may skip its storage check (TPW_SKIP_*), or
// why it may not. m->epoch is still the submission it was bound last in. The liveness rule: a full check when the entry
// was not bound for 64 submissions or its last full check is 64 old; as each skipped binding follows the last by under
// 64, the distance to the last full check stays under 64, and its low 7 bits tell it exactly.
static int tp_decide(const TexMemo *m, uint32_t ep) {
    uint32_t p = m->push, st = p & 3;
    if (st == VK_TEXCHK_PULL) return TPW_PULL;
    if (ep - m->epoch >= 64 || ((ep - (p >> 4)) & 127) >= 64) return TPW_LIVE;
    if (st == VK_TEXCHK_NONE) return TPW_SKIP_NONE;
    int c = vk_mem_snap_clean(p >> 11, ((p >> 2) & 3) + 1, m->wg, ep);
    return c == VK_SNAP_CLEAN ? TPW_SKIP_CLEAN : c == VK_SNAP_UNSNAPPED ? TPW_UNSNAPPED
                                              : c == VK_SNAP_UNTRACKED  ? TPW_UNTRACKED : TPW_WRITTEN;
}

// TOTK_TEXCHK_PUSH=check: push skipped the check of handle h (why) with gdec the newest page generation before the
// decision; today's check runs as tex_info_lookup always ran it. An upload it makes is a push miss when the newest stamp
// on the storage is not newer than gdec, else late: stamped after the decision, which a check at that moment misses too.
static void tp_verify(TexMemo *m, uint64_t h, int why, uint32_t gdec, int *locked) {
    static volatile int32_t logged_miss, logged_late;
    int id = (int)(h & 0xfffff);
    TP.cmp++;
    if (vk_texture_slot_checked(id)) return;
    tex_lock(locked);
    uint32_t u0 = vk_texture_uploads_here();
    const VkTexImage *img = vk_texture_by_id_locked(id, NULL, NULL);
    if (!img || vk_texture_uploads_here() == u0) return;
    uint32_t wg;
    uint64_t a, sz;
    int st = vk_texture_push_base(img, &wg, &a, &sz);
    uint32_t newest = vk_mem_newest(a, sz);
    int late = newest > gdec;
    late ? TP.late++ : TP.missed++;
    if (__atomic_fetch_add(late ? &logged_late : &logged_miss, 1, __ATOMIC_RELAXED) >= (late ? 4 : 8)) return;
    rt_log("texchk check: frame %llu: %s: slot %d texture %#llx (%llu bytes, %ux%u) skipped as %s, today's check "
           "uploaded it; memo generation %u, entry now %u (state %d), newest stamp %u, generation at the decision %u, "
           "regions %u+%u",
           (unsigned long long)__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), late ? "late" : "MISSED", id,
           (unsigned long long)a, (unsigned long long)sz, img->width, img->height,
           why == TPW_SKIP_NONE ? "nothing to check" : "clean", m->wg, wg, st, newest, gdec, m->push >> 11,
           ((m->push >> 2) & 3) + 1);
}

// The storage check of a memo hit at the slot's first binding in submission ep (tex_info_lookup): today's
// vk_texture_by_id_locked, which checks the slot's entry once per submission; with TOTK_TEXCHK_PUSH on, only where
// tp_decide finds a reason.
static void td_check(VkExec *ex, TexMemo *m, uint64_t h, uint32_t ep, int *locked) {
    int tp = ex->chunked ? 0 : TP.cur, id = (int)(h & 0xfffff);
    if (tp) {
        uint32_t gdec = tp == 3 ? vk_mem_gen_now() : 0;   // before the decision reads the regions
        int why = tp_decide(m, ep);
        TP.n[why]++;
        if (why <= TPW_SKIP_NONE) {
            if (tp == 3) tp_verify(m, h, why, gdec, locked);
            return;
        }
    }
    // The push fields are kept on push's side only: the off side (A blocks under ab) does exactly today's work, and the
    // first binding on push's side after it finds them stale (liveness) and takes the full check.
    if (!vk_texture_slot_checked(id)) {   // another context may have made it
        tex_lock(locked);
        const VkTexImage *img = vk_texture_by_id_locked(id, NULL, NULL);
        if (tp) tp_fill(m, img, ep);
    } else if (tp) {   // the entry was checked in this submission already: only the liveness moves
        m->push = (m->push & ~(127u << 4)) | (ep & 127) << 4;
    }
}

static void tex_info_lookup(VkExec *ex, const GfxShaderRes *r, uint64_t h, int storage, int separate,
                            VkDescriptorImageInfo *out, int *locked) {
    VkExecDraw *D = ex->draw;
    int td_on = td_mode();
    VkImage image;
    if (h && (h & 0xfffff) >= VK_MATL_OWN_ID)   // a material map (vk_matlayer.c): no pool slot to memo
        return tex_lock(locked), tex_info_full(ex, r, h, storage, separate, out, &image, NULL);
    if (!h || storage || !td_on || vks_moves(ex, h))
        return tex_lock(locked), tex_info_full(ex, r, h, storage, separate, out, &image, NULL);
    uint32_t gen = vk_texture_slots_gen(), ep = vk_texture_epoch(), sg = vk_sampler_gen();   // before any lookup
    typeof(D->TD[0]) *m = td_entry(D, h, r->type, separate);
    if (m->valid && m->h == h && m->type == r->type && m->separate == separate && m->sgen == sg &&
        vks_still(&m->gen, m->tok, h, gen)) {
        if (m->epoch != ep) {   // the slot's first binding in this submission: only its storage check is due
            td_check(ex, m, h, ep, locked);
            m->epoch = ep;
        }
        *out = (VkDescriptorImageInfo){m->sampler, m->view,
                                       m->image && ex->nfbl && in_fbl(ex, m->image) ? VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT
                                                                                     : VK_IMAGE_LAYOUT_GENERAL};
        if (td_on == 2) {
            VkDescriptorImageInfo full;
            tex_lock(locked);
            tex_info_full(ex, r, h, storage, separate, &full, &image, NULL);
            if (full.sampler != out->sampler || full.imageView != out->imageView || full.imageLayout != out->imageLayout)
                rt_fatal("vk_exec: texture descriptor memo of handle %#llx type %#x differs from a lookup",
                         (unsigned long long)h, r->type);
        }
        return;
    }
    uint64_t tok = vks_token(h);   // before the lookup
    const VkTexImage *ti = NULL;
    tex_lock(locked);
    tex_info_full(ex, r, h, storage, separate, out, &image, &ti);
    *m = (typeof(*m)){.h = h, .tok = tok, .gen = gen, .epoch = ep, .sgen = sg, .type = r->type,
                      .separate = (uint8_t)separate, .valid = 1, .image = image, .sampler = out->sampler,
                      .view = out->imageView};
    if (TP.cur && !ex->chunked) tp_fill(m, ti, ep);   // else push stays 0: VK_TEXCHK_PULL
}

static void tex_info_full(VkExec *ex, const GfxShaderRes *r, uint64_t h, int storage, int separate,
                          VkDescriptorImageInfo *out, VkImage *image, const VkTexImage **ti) {
    *image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler samp = VK_NULL_HANDLE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL;
    if (h && (h & 0xfffff) >= VK_MATL_OWN_ID) {   // one of the material layer's own maps, sampled like the texture beside it
        if (ti) *ti = NULL;
        if (!storage && vk_matlayer_own_view((int)(h & 0xfffff), &view, image) && !separate)
            samp = vk_sampler_by_id_locked((int)(h >> 20 & 0xfff));
    } else if (h) {
        view_t v;
        int hv;
        const VkTexImage *img = vk_texture_by_id_locked((int)(h & 0xfffff), &v, &hv);
        if (ti) *ti = img;
        if (img) view = vkv_shader(img, &v, hv, r->type, storage), *image = img->image;
        if (img && storage) vk_texture_storage_bound_locked(img);
        if (img && !storage && ex->nfbl && in_fbl(ex, img->image)) layout = VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT;
        if (!storage && !separate) {
            // A depth texture sampled without a compare reads one texel on the Switch, whatever the sampler's filter:
            // blending neighbouring depths puts reconstructed positions in mid-air at object edges (shadow masks).
            int sid = (int)(h >> 20 & 0xfff);
            int point = img && (img->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) && !(r->type & 0x400) &&
                        vk_exec_view_aspect(img, &v, hv) != VK_IMAGE_ASPECT_STENCIL_BIT;
            samp = point ? vk_sampler_point_by_id_locked(sid) : vk_sampler_by_id_locked(sid);
        }
    }
    if (!view) view = vkv_no_image(r->type, storage, r->format);
    if (!samp) samp = r->type & 0x400 ? vkv_nothing.compare : vkv_nothing.sampler;
    *out = (VkDescriptorImageInfo){separate || storage ? VK_NULL_HANDLE : samp, view, layout};
}

// ---- depth twins: colour images under a compare sampler in a compute shader
// TotK's compute passes sample an R32_SFLOAT texture through a shadow sampler. Maxwell compares any single-channel
// float or unorm texel; Vulkan only formats with SAMPLED_IMAGE_DEPTH_COMPARISON (VUID-vkCmdDispatch-None-06479), which
// AMD's drivers do not give R32_SFLOAT, so the result there is undefined. Such an image gets a depth twin of the same
// size and bits (R32_SFLOAT -> D32_SFLOAT, R16_UNORM -> D16_UNORM), copied through a buffer right before each dispatch
// that samples it (a dispatch is outside any render pass), and the dispatch samples the twin. Draws keep the colour
// image: a copy cannot go inside their pass. Design: Savage Wind Recomp runtime/nvn/vulkan/exec.c depth_twin_update
// (https://github.com/Revivedx/SavageWindRecomp, MIT); the code is ours. TOTK_DEPTH_TWIN=0: off.
#define TWINS 8
typedef struct { VkImage src, img; VmaAllocation mem; VkImageView view[2]; uint32_t w, h, layers; VkFormat fmt; } Twin;
static PlatMutex twin_lock = PLAT_MUTEX_INIT;   // the table and the copy buffer: contexts recording chunks share them
static Twin twins[TWINS];
static unsigned twin_next;
static VkBuffer twin_buf;
static VmaAllocation twin_buf_mem;
static VkDeviceSize twin_buf_cap;

static void twin_free(void *arg) {   // completion thread, after the last submission that may sample it
    Twin *t = arg;
    VkCtx *c = vk_ctx();
    for (int k = 0; k < 2; k++)
        if (t->view[k]) vkDestroyImageView(c->device, t->view[k], NULL);
    vmaDestroyImage(c->vma, t->img, t->mem);
    free(t);
}

typedef struct { VkBuffer buf; VmaAllocation mem; } TwinBuf;
static void twin_buf_free(void *arg) {   // completion thread, after the last submission that may copy through it
    TwinBuf *b = arg;
    vmaDestroyBuffer(vk_ctx()->vma, b->buf, b->mem);
    free(b);
}

static VkFormat twin_format(const VkTexImage *img) {
    static int on = -1;
    if (on < 0) on = rt_knob("DEPTH_TWIN", "1");
    if (!on || (img->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) || img->samples > 1 || img->depth > 1) return VK_FORMAT_UNDEFINED;
    VkFormat df = img->format == VK_FORMAT_R32_SFLOAT ? VK_FORMAT_D32_SFLOAT
                : img->format == VK_FORMAT_R16_UNORM  ? VK_FORMAT_D16_UNORM : VK_FORMAT_UNDEFINED;
    if (!df) return df;
    static int compares[2] = {-1, -1};   // per source format: the driver compares it as it is
    int i = df == VK_FORMAT_D16_UNORM;
    if (compares[i] < 0) {
        VkFormatProperties3 p3 = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
        VkFormatProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, .pNext = &p3};
        vkGetPhysicalDeviceFormatProperties2(vk_ctx()->phys, img->format, &p2);
        compares[i] = (p3.optimalTilingFeatures & VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT) != 0;
        rt_log("vk_exec: %s under a compare sampler: %s", i ? "R16_UNORM" : "R32_SFLOAT",
               compares[i] ? "compared by the driver" : "sampled through a depth twin in compute passes");
    }
    return compares[i] ? VK_FORMAT_UNDEFINED : df;
}

static void twins_release(VkCtx *c) {
    for (int i = 0; i < TWINS; i++) {
        for (int k = 0; k < 2; k++)
            if (twins[i].view[k]) vkDestroyImageView(c->device, twins[i].view[k], NULL);
        if (twins[i].img) vmaDestroyImage(c->vma, twins[i].img, twins[i].mem);
    }
    memset(twins, 0, sizeof twins);
    if (twin_buf) vmaDestroyBuffer(c->vma, twin_buf, twin_buf_mem);
    twin_buf = VK_NULL_HANDLE, twin_buf_mem = NULL, twin_buf_cap = 0;
}

// The twin of img holding img's current texels, the copies recorded into ex->cb; NULL when img needs none or it cannot
// be made.
static Twin *twin_update(VkExec *ex, const VkTexImage *img) {
    VkFormat df = twin_format(img);
    if (!df) return NULL;
    VkCtx *c = vk_ctx();
    uint32_t bpp = df == VK_FORMAT_D32_SFLOAT ? 4 : 2, layers = img->layers ? img->layers : 1;
    VkDeviceSize bytes = (VkDeviceSize)img->width * img->height * layers * bpp;
    if (bytes > (64u << 20)) return NULL;
    if (bytes > twin_buf_cap) {   // one copy buffer, grown; the old one goes after the submission being recorded
        VkDeviceSize want = twin_buf_cap ? twin_buf_cap * 2 : 1u << 16;
        while (want < bytes) want *= 2;
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = want,
                                 .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        VkBuffer nb;
        VmaAllocation nm;
        if (vmaCreateBuffer(c->vma, &bi, &ai, &nb, &nm, NULL) != VK_SUCCESS) return NULL;
        if (twin_buf) {
            TwinBuf *old = malloc(sizeof *old);
            if (!old) rt_fatal("vk: out of memory (depth twin)");
            *old = (TwinBuf){twin_buf, twin_buf_mem};
            vk_completion_add_free(vk_sync_issued() + 1, twin_buf_free, old);
        }
        twin_buf = nb, twin_buf_mem = nm, twin_buf_cap = want;
    }
    Twin *t = NULL;
    for (int i = 0; i < TWINS && !t; i++)
        if (twins[i].img && twins[i].src == img->image && twins[i].w == img->width && twins[i].h == img->height &&
            twins[i].layers == layers && twins[i].fmt == df)
            t = &twins[i];
    if (!t) {
        t = &twins[twin_next++ % TWINS];
        if (t->img) {   // the submission being recorded may still sample the replaced twin
            Twin *old = malloc(sizeof *old);
            if (!old) rt_fatal("vk: out of memory (depth twin)");
            *old = *t;
            vk_completion_add_free(vk_sync_issued() + 1, twin_free, old);
        }
        *t = (Twin){.src = img->image, .w = img->width, .h = img->height, .layers = layers, .fmt = df};
        VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = df,
                                .extent = {img->width, img->height, 1}, .mipLevels = 1, .arrayLayers = layers,
                                .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateImage(c->vma, &ci, &ai, &t->img, &t->mem, NULL) != VK_SUCCESS) {
            *t = (Twin){0};
            return NULL;
        }
        for (int k = 0; k < 2; k++) {
            VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = t->img,
                                        .viewType = k ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D, .format = df,
                                        .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, k ? layers : 1}};
            if (vkCreateImageView(c->device, &vi, NULL, &t->view[k]) != VK_SUCCESS) t->view[k] = VK_NULL_HANDLE;
        }
        static int nlog;
        if (nlog++ < 8)
            rt_log("vk_exec: depth twin %ux%ux%u %s for a compute pass's compare sampler", img->width, img->height,
                   layers, df == VK_FORMAT_D32_SFLOAT ? "D32_SFLOAT" : "D16_UNORM");
    }
    // The source's earlier writes and the twin's earlier readers before the copies; the twin's old texels are dropped.
    VkMemoryBarrier2 m0 = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT};
    VkImageMemoryBarrier2 ib = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .image = t->img, .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, layers}};
    VkDependencyInfo d0 = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &m0,
                           .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &ib};
    vkCmdPipelineBarrier2(ex->cb, &d0);
    VkBufferImageCopy src = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, layers},
                             .imageExtent = {img->width, img->height, 1}};
    vkCmdCopyImageToBuffer(ex->cb, img->image, VK_IMAGE_LAYOUT_GENERAL, twin_buf, 1, &src);
    VkMemoryBarrier2 m1 = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT};
    VkDependencyInfo d1 = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &m1};
    vkCmdPipelineBarrier2(ex->cb, &d1);
    VkBufferImageCopy dst = {.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, layers},
                             .imageExtent = {img->width, img->height, 1}};
    vkCmdCopyBufferToImage(ex->cb, twin_buf, t->img, VK_IMAGE_LAYOUT_GENERAL, 1, &dst);
    // The twin's texels before the dispatch; the source's next writers and the buffer's next copy after these copies.
    VkMemoryBarrier2 m2 = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                           .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    VkDependencyInfo d2 = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &m2};
    vkCmdPipelineBarrier2(ex->cb, &d2);
    ex->recorded += 5;
    return t;
}

int vk_exec_draw_samples(VkExec *ex, const GfxShader *fs, const VkTexImage *img) {
    const GfxShaderRes *res;
    int n = fs && img ? gfx_shader_resources(fs, GFX_RES_TEX, &res) : 0, hit = 0;
    if (!n) return 0;
    vk_texture_lock();
    for (int i = 0; i < n && !hit; i++) {
        if (res[i].separate || res[i].slot < 0) continue;
        for (int k = 0; k < (res[i].count ? res[i].count : 1) && !hit; k++) {
            int slot = res[i].slot + k;
            uint64_t h = slot < 128 ? ex->tex[NVN_STAGE_FS][slot] : 0;
            hit = h && vk_texture_by_id_locked((int)(h & 0xfffff), NULL, NULL) == img;
        }
    }
    vk_texture_unlock();
    return hit;
}

// The image descriptor of slot h; in a dispatch, a compare-sampled colour image the driver cannot compare is swapped
// for its depth twin; in a pass larger than it, the scene's light target, once DLSS scaled it this frame, for DLSS's
// output (vk_dlaa.c).
static void tex_info(VkExec *ex, const GfxShaderRes *r, uint64_t h, int storage, int separate, int stage,
                     VkDescriptorImageInfo *out, int *locked) {
    VkExecDraw *D = ex->draw;
    tex_info_lookup(ex, r, h, storage, separate, out, locked);
    if (h && !storage) {   // a sample of the scene the colour grade replaced reads its stand-in (vk_color_grade.c)
        const VkTexImage *cg_src = NULL;
        VkImageView cg_view = VK_NULL_HANDLE;
        VkImage cg_img = VK_NULL_HANDLE;
        vk_color_alias_get_active(&cg_src, &cg_view, &cg_img);
        if (cg_src && cg_view) {
            tex_lock(locked);
            view_t v;
            int hv = 0;
            const VkTexImage *img = vk_texture_by_id_locked((int)(h & 0xfffff), &v, &hv);
            if (img == cg_src) {
                uint8_t sw[4];
                vkv_swizzle(img, &v, hv, sw);
                VkImageView sv = vk_color_alias_sample_view(vkv_type(r->type), sw);
                out->imageView = sv ? sv : cg_view;
                out->imageLayout = (cg_img && ex->nfbl && in_fbl(ex, cg_img))
                                       ? VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT
                                       : VK_IMAGE_LAYOUT_GENERAL;
            }
        }
    }
    if (h && !storage && vk_dlaa_swap_img && ex->in_pass && ex->pass_w > vk_dlaa_swap_img->width + 1) {
        tex_lock(locked);
        if (vk_texture_by_id_locked((int)(h & 0xfffff), NULL, NULL) == vk_dlaa_swap_img)
            out->imageView = vk_dlaa_swap_view, out->imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    }
    if (!ex->chunked && stage == NVN_STAGE_FS && !storage && h && feedback_nreads) {
        tex_lock(locked);
        view_t v;
        int hv;
        const VkTexImage *src = vk_texture_by_id_locked((int)(h & 0xfffff), &v, &hv);
        for (uint32_t i = 0; src && i < feedback_nreads; i++)
            if (feedback_reads[i].source == src->image) {
                VkImageView view = vkv_shader(&feedback_reads[i].copy->img, &v, hv, r->type, 0);
                if (view) out->imageView = view, out->imageLayout = VK_IMAGE_LAYOUT_GENERAL;
                break;
            }
    }
    if (!D->twin_dispatch || storage || separate || !h || !(r->type & 0x400)) return;
    VkImageViewType vt = vkv_type(r->type);
    if (vt != VK_IMAGE_VIEW_TYPE_2D && vt != VK_IMAGE_VIEW_TYPE_2D_ARRAY) return;
    tex_lock(locked);
    const VkTexImage *img = vk_texture_by_id_locked((int)(h & 0xfffff), NULL, NULL);
    plat_mutex_lock(&twin_lock);
    Twin *t = img ? twin_update(ex, img) : NULL;
    VkImageView v = t ? t->view[vt == VK_IMAGE_VIEW_TYPE_2D_ARRAY] : VK_NULL_HANDLE;
    plat_mutex_unlock(&twin_lock);
    if (v) out->imageView = v, out->imageLayout = VK_IMAGE_LAYOUT_GENERAL;
}

static float pcss_factor(void);
static void pcss_cascades(const VkExec *ex, float factor, float out[8]);

// What support_fill reads: viewport size, point size, the soft shadows' per-cascade factors (pcss_cascades) and their
// strength (pcss_factor).
static void support_in(const VkExec *ex, float in[SUP_IN]) {
    float k = ex->pass_scale > 1 ? (float)ex->pass_scale : 1.0f;
    in[0] = ex->in_pass && ex->has_vp ? ex->vp[0][2] * k : (float)ex->pass_w;
    in[1] = ex->in_pass && ex->has_vp ? ex->vp[0][3] * k : (float)ex->pass_h;
    in[2] = ex->point_size > 0 ? ex->point_size : 1.0f;
    in[11] = pcss_factor();
    pcss_cascades(ex, in[11], in + 3);
}

// TOTK_PCSS (percent, 0 = off): the pcss field of the support buffer, which translator patch 0010 reads in every
// explicit-LOD compare on a 2D array texture (the sun cascades). x: penumbra width in UV per unit of light-space depth
// between receiver and blocker (0 keeps the game's single compare), y and z: the narrowest and widest disc radius,
// w: the blocker search radius, all in UV of the second cascade's map (pcss_cascades scales them for the others).
// Radii are in UV, so they hold at any TOTK_SHADOW_SCALE.
// TOTK_PCSS_K overrides the depth-to-penumbra factor at 100 percent, for tuning.
//
// pcss_factor is x, read again when a setting changed. It is one of support_in's values, so a bound support buffer is
// filled again when it moves; the radii are fixed.
static float pcss_factor(void) {
    static unsigned seen = ~0u;
    static uint32_t bits;   // the factor's float bits
    unsigned v = cfg_version();
    uint32_t b;
    float f;
    if (__atomic_load_n(&seen, __ATOMIC_ACQUIRE) != v) {
        int pct = cfg_int("TOTK_PCSS");
        pct = pct < 0 ? 0 : pct > 200 ? 200 : pct;
        const char *k = cfg_get("TOTK_PCSS_K");
        // 0.025 at 100 percent: in play on 1.4.3 the penumbra reaches the widest radius (pcss.z) at a factor of about
        // 0.05, so 200 percent is the softest the radius allows and the slider spreads below it. With 0.5 every setting
        // from about 20 percent up hit that radius and looked the same.
        float k100 = k && *k ? (float)atof(k) : 0.025f;
        f = k100 * (float)pct / 100.0f;
        memcpy(&b, &f, 4);
        if (__atomic_exchange_n(&bits, b, __ATOMIC_RELAXED) != b)
            rt_log("vk: soft shadows (PCSS) at %d%% (depth factor %g)", pct, f);
        __atomic_store_n(&seen, v, __ATOMIC_RELEASE);
    }
    b = __atomic_load_n(&bits, __ATOMIC_RELAXED);
    memcpy(&f, &b, 4);
    return f;
}

// The pcss_depth and pcss_scale fields (translator patch 0017): per sun cascade, what turns the pcss values into that
// cascade's. The pcss radii are in UV of whichever cascade map a pixel reads, and the game's cascades differ a lot in
// how much ground a UV spans: the measured cascades (1.4.3, Gerudo and Hyrule Field) end at about 4 to 8, 27 to 31, 120
// and 450 m, and each map spans 3.5 to 5 times the ground of the one before. With the same UV radius everywhere a shadow
// turned that much softer at every cascade step, a step that moves with the camera (issue #1291). The pcss values keep
// their meaning in the second cascade, which holds most of the shadows on screen (from a few metres in front of Link
// to about 30 m) and so is the softness players chose with pcss; the other cascades are measured against it.
//
// The lighting shaders read the cascades from the camera block c4 (fragment stage, 0x940 bytes, the block
// runtime/vk_contact.c reads): rows 42 + 4c to 45 + 4c take a view-space position to cascade c's map as a projective
// matrix (u, v, depth, w; the first cascade's w row is 0 0 0 1, the others' are not: the far maps are warped to give
// more texels near the camera), and row 58 holds the distances where the cascades end. For each cascade the
// derivatives of its u, v and depth along the ground are taken at the view axis (view space looks along -z) where the
// cascade begins and where it ends, and averaged geometrically over those two points:
//   scale = s_c / s_1, with s the geometric mean of |du/dp| and |dv/dp| (UV per metre): the search and widest radius
//           cover the same ground as in the second cascade;
//   depth = (s_c / d_c) / (s_1 / d_1), with d = |d depth/dp| (depth per metre): the same penumbra per metre between
//           blocker and receiver.
// The narrowest radius stays in texels (the shader keeps it), so the far cascades come back to about the game's own
// filter. A draw without that block, or with values that do not make a cascade, gets 1 everywhere: the same UV values in
// every cascade, as before this field.
static int pcss_measure(const float *u, int c, float dist, float *s, float *d) {
    const float *m = u + 4 * (42 + 4 * c);   // rows u, v, depth, w
    float p[3] = {0, 0, -dist}, h[4];
    for (int r = 0; r < 4; r++) h[r] = m[4 * r] * p[0] + m[4 * r + 1] * p[1] + m[4 * r + 2] * p[2] + m[4 * r + 3];
    if (!(h[3] > 1e-6f)) return 0;
    float len[3];
    for (int r = 0; r < 3; r++) {   // d(h_r / h_3)/dp = (row_r - (h_r / h_3) row_w) / h_3
        float q = h[r] / h[3], g[3];
        for (int k = 0; k < 3; k++) g[k] = (m[4 * r + k] - q * m[12 + k]) / h[3];
        len[r] = sqrtf(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
    }
    *s = sqrtf(len[0] * len[1]), *d = len[2];
    return *s > 1e-7f && *s < 1e4f && *d > 1e-7f && *d < 1e4f;
}

static void pcss_measure_all(const float *u, float out[8]) {
    const float *end = u + 4 * 58;
    float s[4], d[4];
    for (int c = 0; c < 4; c++) {
        float near = c ? end[c - 1] : 0.0f, far = end[c];
        if (!(far > near) || !(far < 1e5f)) return;
        float s0, d0, s1, d1;
        if (!pcss_measure(u, c, c ? near : 0.5f * far, &s0, &d0) || !pcss_measure(u, c, far, &s1, &d1)) return;
        s[c] = sqrtf(s0 * s1), d[c] = sqrtf(d0 * d1);
    }
    float r[8];
    for (int c = 0; c < 4; c++) {
        float sc = s[c] / s[1], dc = (s[c] / d[c]) / (s[1] / d[1]);
        if (!(sc > 1e-4f && sc < 1e2f) || !(dc > 1e-3f && dc < 1e3f)) return;
        r[c] = dc, r[4 + c] = sc;
    }
    memcpy(out, r, sizeof r);
    static volatile int32_t logged;
    if (!__atomic_exchange_n(&logged, 1, __ATOMIC_RELAXED))
        rt_log("vk: soft shadows per cascade (cascades end at %.1f, %.1f, %.1f and %.1f m): ground scale %.3f, 1, %.3f, "
               "%.3f; penumbra factor %.3f, 1, %.3f, %.3f", end[0], end[1], end[2], end[3], out[4], out[6], out[7], out[0],
               out[2], out[3]);
}

// support_in asks for every draw that binds the support buffer, and the camera
// block changes once a frame: the answer is kept with the block's address and its first cascade's u row and cascade
// ends, which move whenever the camera or the sun does.
static void pcss_cascades(const VkExec *ex, float factor, float out[8]) {
    for (int i = 0; i < 8; i++) out[i] = 1.0f;
    if (!(factor > 0)) return;
    const p_bind_buf *b = &ex->ubo[NVN_STAGE_FS][1];
    if (!b->addr || b->size != 0x940) return;
    const float *u = (const float *)(uintptr_t)b->addr;
    float key[8];
    memcpy(key, u + 4 * 42, 16), memcpy(key + 4, u + 4 * 58, 16);
    VkExecDraw *D = ex->draw;
    if (D && D->PCSS.valid && D->PCSS.addr == b->addr && !memcmp(key, D->PCSS.key, sizeof key)) {
        memcpy(out, D->PCSS.out, sizeof D->PCSS.out);
        return;
    }
    pcss_measure_all(u, out);
    if (D) D->PCSS.addr = b->addr, memcpy(D->PCSS.key, key, sizeof key), memcpy(D->PCSS.out, out, sizeof D->PCSS.out), D->PCSS.valid = 1;
}

// The shadow_spread field of the support buffer: the factor translator patch 0011 applies to the lighting shaders' sun
// shadow filter offset (element 56 .xy of their lighting block), 1 / TOTK_SHADOW_SCALE. The game spaces its four
// compares for its own shadow map texels; with maps TOTK_SHADOW_SCALE times larger, the same offset in UV spans that
// many more texels and the near cascade shows four separate copies of each edge. Dividing by the scale keeps the game's
// spacing in texels. The offset is in UV of the shadow map, so the output resolution plays no part. The scale is read
// once, as vk_texture.c shadow_scale reads it: the maps keep the size they were made with.
static const float *shadow_spread_params(void) {
    static float p[4] = {0, 0, 0, 0};
    if (p[0] == 0) {
        int scale = cfg_int("TOTK_SHADOW_SCALE");
        scale = scale < 1 ? 1 : scale > 4 ? 4 : scale;
        p[0] = 1.0f / (float)scale;
    }
    return p;
}

static void support_fill(uint8_t *b, const float in[SUP_IN]) {
    float w = in[0], h = in[1], point_size = in[2];
    memset(b, 0, SUPPORT_BYTES);
    float inv[4] = {w > 0 ? 2.0f / w : 0, h > 0 ? 2.0f / h : 0, 0, 0}, size[4] = {w, h, 0, 0};
    memcpy(b + 144, inv, 16);
    memcpy(b + 160, size, 16);
    const float one = 1.0f;
    memcpy(b + 1392, &point_size, 4);   // point_size (translator patch 0008): vertex shaders that write none output it
    const float pcss[4] = {in[11], 0.35f / 960.0f, 5.0f / 960.0f, 4.0f / 960.0f};
    memcpy(b + 1408, pcss, 16);   // pcss (translator patch 0010): soft sun shadows in the cascade compares
    memcpy(b + 1424, shadow_spread_params(), 16);    // shadow_spread (translator patch 0011): sun shadow filter width
    memcpy(b + 1440, in + 3, 32);   // pcss_depth and pcss_scale (translator patch 0017): soft shadows per cascade
    for (int i = 0; i < 73; i++) memcpy(b + 192 + 16 * i, &one, 4);   // render scale 1: the host renders at guest size
    if (vk_hdr_wanted()) {   // read by the HDR tonemap only (shaders/hdr_tonemap.frag), which declares it past the translator's
        float hdr[4];
        vk_hdr_support(hdr);
        memcpy(b + 1472, hdr, 16);
    }
    {   // the colour grade's parameters, read by the graded SDR tonemap (vk_color_grade.c vk_color_support)
        float cg[16];
        vk_color_support(cg);
        memcpy(b + 1488, cg, 64);
    }
}

// ---- what vk_binds.c asks

// The support buffer, a new one only when its contents changed: support_fill reads nothing but in.
static VkDescriptorBufferInfo support_info(VkExec *ex) {
    CbState *B = &ex->draw->B;
    float in[SUP_IN];
    support_in(ex, in);
    if (!B->sup_valid || MX_NE(in, B->sup_in, sizeof in)) {
        uint8_t bytes[SUPPORT_BYTES];
        support_fill(bytes, in);
        if (!B->sup_valid || MX_NE(bytes, B->support, SUPPORT_BYTES)) {
            MX_CPY(scratch(ex, SUPPORT_BYTES, &B->sup_buf, &B->sup_off), bytes, SUPPORT_BYTES);
            MX_CPY(B->support, bytes, SUPPORT_BYTES);
        }
        MX_CPY(B->sup_in, in, sizeof in), B->sup_valid = 1;
    }
    return (VkDescriptorBufferInfo){B->sup_buf, B->sup_off, SUPPORT_BYTES};
}

// What the bound state makes of one descriptor.
static int bind_make(VkExec *ex, const VkbItem *it, VkDescSlot *out) {
    VkExecDraw *D = ex->draw;
    int st = it->stage;
    D->short_lived = 0;
    switch (it->kind) {
    case VKB_SUPPORT: out->buffer = support_info(ex); break;
    case VKB_STORAGE: out->buffer = ssbo_info(ex, st, it->res, it->res->flags & 1); break;
    case VKB_TEXELS: out->view = vkv_nothing.view; break;   // buffer textures are not replayed yet
    case VKB_TEXTURE: case VKB_IMAGE: {
        int image = it->kind == VKB_IMAGE, locked = 0;
        uint64_t h = it->when == VKB_FIXED || it->slot < 0 || it->slot >= (image ? 32 : 128) ? 0 : image ? ex->img[st][it->slot] : ex->tex[st][it->slot];
        VkDescriptorImageInfo info = {0};
        tex_info(ex, it->res, h, image, it->res->separate, st, &info, &locked);
        if (locked) vk_texture_unlock();
        out->image.sampler = info.sampler, out->image.imageView = info.imageView, out->image.imageLayout = info.imageLayout;
        break;
    }
    default: out->buffer = ubo_info(ex, st, it->slot);
    }
    return !D->short_lived;
}

// Moves after any generation of another module that read_stamps reads has moved; 0 is never a value of it.
VkBindEpoch vk_bind_epoch = {.v = 1};

// While the epoch stands, only what belongs to this context is read again.
static void read_stamps(VkExec *ex, VkbStamps *out) {
    VkExecDraw *D = ex->draw;
    uint64_t epoch = __atomic_load_n(&vk_bind_epoch.v, __ATOMIC_ACQUIRE);
    VkbStamps *s = &D->stamps.s;
    if (!D->stamps.ok || D->stamps.epoch != epoch) {
        s->tex[0] = (uint64_t)vk_texture_slots_gen() << 32 | vk_sampler_gen(), s->tex[1] = (uint64_t)vk_texture_epoch() << 32;
        s->buf[0] = vk_mem_gen(), s->buf[1] = vk_usnap_gen();
        D->stamps.epoch = epoch, D->stamps.ok = 1;
    }
    s->tex[1] = (s->tex[1] & ~0xffffffffull) | ex->fbl_serial;
    s->buf[2] = OV.u.gen, s->buf[3] = ex->fence;
    // The two stand-ins tex_info puts in for whole images: the graded scene and DLSS's output
    const VkTexImage *graded = NULL;
    VkImageView graded_view = VK_NULL_HANDLE;
    vk_color_alias_get_active(&graded, &graded_view, NULL);
    int scaled = vk_dlaa_swap_img && ex->in_pass && ex->pass_w > vk_dlaa_swap_img->width + 1;
    s->tex[2] = (uint64_t)(uintptr_t)vk_dlaa_swap_img ^ (uint64_t)(uintptr_t)graded * 0x9e3779b97f4a7c15ull;
    s->tex[3] = (scaled ? (uint64_t)(uintptr_t)vk_dlaa_swap_view | 1 : 0) ^ (uint64_t)(uintptr_t)graded_view << 1;
    *out = *s;
}

static const VkbOps bind_ops = {bind_make, read_stamps, bind_ahead, cb_res};

// TOTK_DRAWPLAN_CHECK=1: vk_usnap_find and the resolve cache compare their quick answers with the slow ones; the counts at
// exit.
void vk_drawplan_check_log(void) {
    static int32_t done;
    if (!rt_knob("DRAWPLAN_CHECK", "0") || plat_xchg32(&done, 1)) return;
    uint64_t found, wrong, looked, hits, bad, moved[5];
    vk_usnap_check_counts(&found, &wrong);
    vk_mem_resolve_check_counts(&looked, &hits, &bad, moved);
    rt_log("drawplan check: uniform snapshot: %llu lookups compared, %llu wrong; resolve cache: %llu lookups, %llu hits, %llu "
           "wrong; pool changes: add %llu, finalize %llu, dying %llu, map %llu, shutdown %llu", (unsigned long long)found,
           (unsigned long long)wrong, (unsigned long long)looked, (unsigned long long)hits, (unsigned long long)bad,
           (unsigned long long)moved[0], (unsigned long long)moved[1], (unsigned long long)moved[2],
           (unsigned long long)moved[3], (unsigned long long)moved[4]);
}

// ---- draws

static void bind_pipeline(VkExec *ex, VkPipelineBindPoint bp, VkPipeline p) {
    VkExecDraw *D = ex->draw;
    int k = bp == VK_PIPELINE_BIND_POINT_COMPUTE;
    if (D->B.pipe[k] == p) return;
    vkCmdBindPipeline(ex->cb, bp, p);
    ex->recorded++;
    D->B.pipe[k] = p;
    if (!k) D->B.st_valid = 0;
}

static VkViewport draw_viewport(VkExec *ex) {
    float x = 0, y = 0, w = (float)ex->pass_w, h = (float)ex->pass_h;
    if (ex->has_vp) {
        float k = ex->pass_scale > 1 ? (float)ex->pass_scale : 1.0f;
        x = ex->vp[0][0] * k, y = ex->vp[0][1] * k, w = ex->vp[0][2] * k, h = ex->vp[0][3] * k;
    }
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    VkViewport v = {x, y + h, w, -h, ex->depth_range[0], ex->depth_range[1]};   // the y flip: negative height
    vk_dlaa_viewport(ex, &v);   // the scene's draws move by the DLAA jitter
    return v;
}

// A volume mask draw records its own depth bias in place of the game's: ex->volume_bias, which prepare_draw sets from
// vk_pipeline_volume_bias where the draw's dynamic state changes.
static void record_fixed(VkExec *ex) {
    VkCommandBuffer cb = ex->cb;
    int vb = ex->volume_bias;
    if (ex->dirty & VK_EXEC_DIRTY_VIEWPORT) {
        VkViewport v = draw_viewport(ex);
        vkCmdSetViewportWithCount(cb, 1, &v);
        ex->recorded++;
    }
    if (ex->dirty & VK_EXEC_DIRTY_SCISSOR) {
        VkRect2D r = vk_exec_scissor(ex);
        vkCmdSetScissorWithCount(cb, 1, &r);
        ex->recorded++;
    }
    if (ex->dirty & VK_EXEC_DIRTY_DEPTH_BIAS) {
        if (vb) vkCmdSetDepthBias(cb, VOLUME_BIAS_UNITS * (float)vb, 0.0f, VOLUME_BIAS_SLOPE * (float)vb);
        else vkCmdSetDepthBias(cb, ex->poly_offset.units, ex->poly_offset.clamp, ex->poly_offset.factor);
        ex->recorded++;
    }
    if (ex->dirty & VK_EXEC_DIRTY_BLEND_CONST) {
        vkCmdSetBlendConstants(cb, ex->blend_color);
        ex->recorded++;
    }
    if (ex->dirty & VK_EXEC_DIRTY_STENCIL) {
        for (int f = 0; f < 2; f++) {
            VkStencilFaceFlags face = f ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT;
            vkCmdSetStencilCompareMask(cb, face, ex->st_vmask[f]);
            vkCmdSetStencilWriteMask(cb, face, ex->st_wmask[f]);
            vkCmdSetStencilReference(cb, face, ex->st_ref[f]);
            ex->recorded += 3;
        }
    }
    ex->dirty = 0;
}

// TOTK_VB_USED=0: every bound stream is resolved and bound, also those the draw's vertex input does not read.
static int vb_used_on(void) {
    static int on = -1;
    if (on < 0) on = cfg_bool("TOTK_VB_USED");
    return on;
}

// A private, submission-lived stream. The skinning shader still consumes
// its original indices, weights, UVs and skeleton, including in shadow draws.
typedef struct { VkExec *ex; VkBuffer buffer; VkDeviceSize offset; } ClothStream;
static uint8_t *cloth_reserve(void *ptr, unsigned size) {
    ClothStream *stream = ptr;
    return scratch(stream->ex, size, &stream->buffer, &stream->offset);
}

static const uint8_t *cloth_bytes(uint64_t addr, uint64_t size) {
    VkMemSpan span;
    if (!addr || !size || !vk_mem_resolve(addr, size, &span) || !span.pool || !mem_guest_readable(addr, size)) return NULL;
    return (const uint8_t *)(uintptr_t)addr;
}

static void bind_cloth(VkExec *ex) {
    VkExecDraw *D = ex->draw;
    D->B.cloth = 0;
    uint32_t used = D->B.vmask & 0xffffu;
    if (!D->B.st_valid || !used) return;
    unsigned b = __builtin_ctz(used);
    if (ex->pipe.vstream[b].stride != 14 || ex->pipe.vstream[b].divisor) return;
    const NVNbufferRange *r = ex->vbuf + b;
    const p_bind_buf *skin = &ex->ubo[NVN_STAGE_VS][2];
    if (!skin->addr || skin->size < 48 || skin->size > 65536 || r->size < 32 * 14 ||
        r->size > 4096 * 14 || r->size % 14 || (r->size & 3) || !frame_cloth_ready()) return;
    unsigned valid = 0, ns = 16;
    for (unsigned i = 0; i < 16; i++) {
        va_st a;
        memcpy(&a, &ex->pipe.vattr[i], sizeof a);
        if (a.stream == b) {
            if (!a.offset && a.fmt == NVN_FORMAT_RGB16F) valid |= 1;
            if (a.offset == 6 && a.fmt == NVN_FORMAT_RGBA8UI) valid |= 2;
            if (a.offset == 10 && a.fmt == NVN_FORMAT_RGBA8) valid |= 4;
        } else if (a.stream < 16 && (used >> a.stream & 1) && !a.offset && a.fmt == NVN_FORMAT_RGB10A2SN)
            ns = a.stream;
    }
    if (valid != 7) return;
    const uint8_t *v = cloth_bytes(r->address, r->size);
    if (!v) return;
    const uint8_t *bones = vk_usnap_bytes(skin->addr, skin->size);
    if (!bones) bones = cloth_bytes(skin->addr, skin->size);
    if (!bones) return;
    unsigned count = (unsigned)(r->size / 14), stride = 0;
    const uint8_t *normal = NULL;
    if (ns < 16) {
        stride = ex->pipe.vstream[ns].stride;
        if (stride < 4 || stride > 32 || ex->vbuf[ns].size != count * stride || ex->pipe.vstream[ns].divisor) return;
        normal = cloth_bytes(ex->vbuf[ns].address, count * stride);
        if (!normal) return;
    }
    ClothStream stream = {.ex = ex};
    if (!frame_cloth_draw(vkt_serial(D->cur), v, count, bones, (unsigned)(skin->size / 48), normal, stride, cloth_reserve, &stream)) return;
    D->B.cloth = (1u << b) | (normal ? 1u << ns : 0u);
    for (uint32_t m = D->B.cloth; m; m &= m - 1) {
        unsigned i = __builtin_ctz(m);
        D->B.vb[i] = stream.buffer;
        D->B.vo[i] = stream.offset + (i == b ? 0 : r->size);
        D->B.vsz[i] = ex->vbuf[i].size;
        D->B.vcls[i] = VK_MCLS_SCRATCH;
        D->B.vpool[i] = NULL;
        vkCmdBindVertexBuffers2(ex->cb, i, 1, D->B.vb + i, D->B.vo + i, D->B.vsz + i,
                                vk_pipeline_vertex_input_dynamic() ? NULL : D->B.vstr + i);
        ex->recorded++;
    }
    // A following instance can reuse the same input ranges with a new pose.
    D->B.vres &= ~D->B.cloth;
}

static void bind_vertex_buffers(VkExec *ex) {
    VkExecDraw *D = ex->draw;
    int dyn = vk_pipeline_vertex_input_dynamic();
    // Only the streams the draw's vertex input reads (D->B.vmask, from vk_pipeline_set_dynamic): the game keeps about ten
    // bound and a draw reads a few. The streams it does not read keep what is bound. Giving them the zero buffer made
    // nearly every draw rebind all 17 slots, since draws in a row read different streams; the NVIDIA driver's cost
    // for those binds took more than the resolves saved (issue #974: RTX 5060 Laptop, 16 % fps back with vb_used=0).
    // A buffer left bound was bound earlier in this command buffer, so the deferred frees keep it alive until the
    // submission is done.
    uint32_t used = vb_used_on() && D->B.st_valid ? D->B.vmask : VK_PIPE_ALL_BINDINGS;
    uint32_t chg = 0;
    // TOTK_BIND_INC: the last prepared draw resolved and bound these streams, and since then no op changed one of their
    // ranges, the pools and mirrors stayed (vk_mem_gen) and, with static vertex input, the strides (pipe_gen): every
    // stream would resolve to what is bound, so the loop is skipped.
    int bim = bind_inc_mode(), keep = 0;
    if (bim && D->B.last_valid && D->B.vb_valid && !D->B.cloth && !ex->chunked && used == D->last.vused && !(ex->dirt.vbuf & used) &&
        D->B.vgen == vk_mem_gen() && (dyn || ex->pipe_gen == D->last.pipe_gen)) {
        if (bim == 1) return;
        keep = 1;
    }
    if (!D->B.vb_valid) {   // the command buffer's first bind sets all 17 slots, the zero buffer where nothing resolves
        for (int b = 0; b < 17; b++)
            D->B.vb[b] = vkv_nothing.buf, D->B.vo[b] = 0, D->B.vsz[b] = VKV_ZEROS, D->B.vstr[b] = b < 16 ? ex->pipe.vstream[b].stride : 0,
            D->B.vcls[b] = 0, D->B.vpool[b] = NULL;
        D->B.vres = 0, chg = VK_PIPE_ALL_BINDINGS;
    }
    // A stream whose range is the one its bound buffer was resolved from, with no pool or mirror change since
    // (vk_mem_gen, read before any resolve), resolves to that buffer again: most draws change one stream or none. A
    // change of vk_mem_gen voids the resolutions of every slot, read by this draw or not.
    uint64_t gen = vk_mem_gen();
    if (D->B.vgen != gen) D->B.vres = 0;
    D->B.vgen = gen;
    for (int b = 0; b < 17; b++) {
        if (!(used >> b & 1)) continue;
        VkBuffer nb = vkv_nothing.buf;
        VkDeviceSize no = 0, nsz = VKV_ZEROS, nstr = b < 16 ? ex->pipe.vstream[b].stride : 0;
        int ncls = 0;
        void *npool = NULL;
        if (b != VK_PIPE_ZERO_BINDING) {
            const NVNbufferRange *r = &ex->vbuf[b];
            if ((D->B.vres >> b & 1) && D->B.vin[b].address == r->address && D->B.vin[b].size == r->size) {
                nb = D->B.vb[b], no = D->B.vo[b], nsz = D->B.vsz[b], ncls = D->B.vcls[b], npool = D->B.vpool[b];
            } else {
                VkMemSpan sp;
                if (r->address && vk_mem_resolve(r->address, 1, &sp)) {
                    nsz = r->size && r->size < sp.avail ? r->size : sp.avail;
                    VK_MEM_USE(sp, nsz);
                    nb = sp.buffer, no = sp.offset;
                    VK_AHEAD_READ(sp, r->address, nsz, VK_MUSE_VB);
                    ncls = sp.cls, npool = sp.pool;
                }
                D->B.vin[b] = *r, D->B.vres |= 1u << b;
            }
        }
        if (nb != D->B.vb[b] || no != D->B.vo[b] || nsz != D->B.vsz[b] || (!dyn && nstr != D->B.vstr[b])) chg |= 1u << b;
        D->B.vb[b] = nb, D->B.vo[b] = no, D->B.vsz[b] = nsz, D->B.vstr[b] = nstr, D->B.vcls[b] = ncls, D->B.vpool[b] = npool;
    }
    if (keep) {
        if (chg) keep_wrong("vertex streams", chg, 0);
    }
    if (!chg) return;
    // One bind over the changed slots; the slots between them get what they hold again.
    int lo = __builtin_ctz(chg), hi = 31 - __builtin_clz(chg);
    vkCmdBindVertexBuffers2(ex->cb, (uint32_t)lo, (uint32_t)(hi - lo + 1), &D->B.vb[lo], &D->B.vo[lo], &D->B.vsz[lo],
                            dyn ? NULL : &D->B.vstr[lo]);
    ex->recorded++;
    for (int b = lo; b <= hi; b++) {
        if (D->B.vcls[b]) vk_mem_count(D->B.vcls[b], VK_MUSE_VB, D->B.vsz[b]);
        if (vk_mem_census_on && D->B.vpool[b]) vk_mem_bound_note(D->B.vpool[b]);
    }
    D->B.vb_valid = 1;
}

// TOTK_PIPE_SKIP: which draws are skipped, rather than waited for, while their shaders or pipeline build.
// strict (0): only draws whose pass targets were all rendered in the previous presented frame; a pass with a target
//   that was not counts as one-shot and waits.
// any (1): also draws in a pass with at least one target rendered in the previous frame (a per-frame depth
//   buffer or g-buffer with a colour target the frame before did not use: half-resolution effect buffers in fights).
//   Passes with none (volumes, LUTs, shadow layers seen for the first time) still wait. A recent depth buffer
//   alone does not qualify new colour targets or, with pipe_icon_wait, square D32 passes with two or more
//   colour targets (including item captures, see vk_exec.c vk_exec_targets_recent).
// fullscreen (2, default): as any, and full-screen draws into such passes are skipped instead of waiting from their
//   budget. A full-screen pass whose stage libraries are cold in the driver cache took 86 ms on average (up to 194 ms)
//   in a fight on an RX 9070: three frames in a row each spent the 50 ms budget, and some of the draws were skipped
//   after all. Skipping costs the pass for the frames until the pipeline is ready.
static int pipe_skip_mode(void) {
    static int mode = -1;
    if (mode < 0) {
        const char *e = cfg_value("TOTK_PIPE_SKIP");
        mode = !strcmp(e, "strict") || !strcmp(e, "0") ? 0 : !strcmp(e, "fullscreen") || !strcmp(e, "2") ? 2 : 1;
        static const char *const what[3] = {"only draws into per-frame passes (TOTK_PIPE_SKIP=strict)",
                                            "draws into passes with a target the previous frame rendered",
                                            "those and full-screen draws (TOTK_PIPE_SKIP=fullscreen)"};
        rt_log("vk_exec: draws skipped while their pipeline builds: %s", what[mode]);
    }
    return mode;
}

// ---- inline compares and copies (memx.h, TOTK_MEMX)
int vk_memx_mode = -1;

void vk_memx_init(void) {
    if (vk_memx_mode >= 0) return;
    const char *e = cfg_value("TOTK_MEMX");
    int m = !strcmp(e, "check") ? 2 : strcmp(e, "0") && strcmp(e, "off") ? 1 : 0;
    rt_log("vk: inline compares and copies (TOTK_MEMX) %s", m == 2 ? "check" : m ? "on" : "off");
    __atomic_store_n(&vk_memx_mode, m, __ATOMIC_RELAXED);
}

void vk_memx_bad(const char *file, int line, size_t n) {
    static int logged;
    static long total;
    long t = __atomic_add_fetch(&total, 1, __ATOMIC_RELAXED);
    if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 20 || t % 100000 == 0)
        rt_log("vk: TOTK_MEMX check: the inline compare of %zu bytes at %s:%d differs from memcmp (%ld so far)", n, file,
               line, t);
}

static int pipe_memo_on(void) {
    static int on = -1;
    if (on < 0) on = cfg_bool("TOTK_PIPE_MEMO");
    return on;
}

// barrier_merge: a draw in a pass that went on through a game Barrier whose reads the in-pass by-region barrier
// (feedback_barrier: fragment shader sampling only, found by feedback_scan) would not order. Those are a storage image
// of either stage (an imageLoad of a target) and a vertex shader texture that is an attachment of the pass. Such a draw
// ends the pass, and the next one begins behind the full barrier, as the game's Barrier would have done. The vertex
// scan is kept while the shader, the texture bindings and the pass stay the same, as feedback_scan's.
static int merge_guard(VkExec *ex, const GfxShader *vs, const GfxShader *fs) {
    const GfxShaderRes *res;
    if (gfx_shader_resources(vs, GFX_RES_IMG, &res) || (fs && gfx_shader_resources(fs, GFX_RES_IMG, &res))) return 1;
    int n = gfx_shader_resources(vs, GFX_RES_TEX, &res);
    if (!n) return 0;
    if (ex->bm_vs == vs && ex->bm_serial == ex->tex_serial && ex->bm_pass == ex->pass_serial) return (int)ex->bm_hit;
    uint32_t m = 0;
    vk_texture_lock();
    for (int r = 0; r < n && !m; r++)
        for (int k = 0; k < (res[r].count ? res[r].count : 1) && !m; k++) {
            int slot = res[r].slot + k;
            uint64_t h = slot >= 0 && slot < 128 ? ex->tex[NVN_STAGE_VS][slot] : 0;
            if (!h) continue;
            SubRange sr = sampled_sub(h);
            m = attached_as(ex, &sr);
        }
    vk_texture_unlock();
    ex->bm_vs = vs, ex->bm_serial = ex->tex_serial, ex->bm_pass = ex->pass_serial, ex->bm_hit = m != 0;
    return m != 0;
}

// barrier_merge: the attachments of fbl (sampled in the feedback layout) that a draw with state s reads after other
// draws of the pass wrote them, without writing them itself. A read of a target the draw also writes (G-buffer bits
// ORed in, blending in the shader) is a read of its own pixel, which the by-region barrier orders. A read of a target
// the draw leaves alone is a read of what earlier draws left there, often at neighbouring pixels (blur, ambient
// occlusion, light composites over the G-buffer, depth-based effects), which only the game's Barrier, a full one,
// orders on every driver; the caller ends the pass for it. The rule is Savage Wind's (runtime/nvn/vulkan/exec.c, the
// sampled-texture loop of the draw: a colour target the draw does not write ends the pass when it was written in the
// pass, a read-only depth target when depth was), which that port runs on every GPU. A colour target counts as
// written when the pipeline's write mask for it is not zero, depth as feedback_written counts it.
static uint32_t merge_unwritten_reads(const VkExec *ex, const VkPipeState *s, uint32_t fbl) {
    uint32_t r = fbl & ex->fb_dirty;
    for (uint32_t i = 0; r & 0xff && i < ex->pass_ncolor && i < 8; i++)
        if ((r >> i & 1) && vk_pipeline_target_wmask(s, (int)i)) r &= ~(1u << i);
    if ((r & 0x100) && ((s->ds.dt && s->ds.dw) || s->ds.st)) r &= ~0x100u;
    return r;
}

// ---- steps kept from the draw before (TOTK_BIND_INC)
// The bind ops mark what they change (VkExec.dirt), and a write to the pipeline state moves VkExec.pipe_gen. The pipeline
// state, the feedback scan and the vertex buffers of a draw are those of the last prepared draw while nothing they read
// moved; vk_exec_draw_new_cb ends that, and a chunk keeps nothing. The descriptors have vk_binds.c. 0 off, 1 on, 2 check:
// takes every step in full and logs where the kept answer would have been another.
static int bind_inc_mode(void) {
    static int mode = -1;
    if (mode < 0) {
        const char *e = cfg_value("TOTK_BIND_INC");
        mode = !strcmp(e, "check") ? 2 : strcmp(e, "0") && strcmp(e, "off");
        if (mode != 1) rt_log("vk_exec: steps kept from the draw before (TOTK_BIND_INC) %s", mode ? "check" : "off");
    }
    return mode;
}

static void keep_wrong(const char *what, uint32_t now, uint32_t kept) {
    static uint32_t n;
    uint32_t k = __atomic_fetch_add(&n, 1, __ATOMIC_RELAXED);
    if (k < 16) rt_log("vk_exec: bind_inc check: %s: %#x, kept %#x", what, now, kept);
}

// slots_gen: the slot generation from before this draw's shader lookup, so that a slot registered since makes the next
// draw look again.
static void draw_done(VkExec *ex, const GfxShader *fs, uint32_t slots_gen) {
    VkExecDraw *D = ex->draw;
    D->last = (LastDraw){.pipe_gen = ex->pipe_gen, .slots_gen = slots_gen, .fs = fs,
                         .fb_ok = fs && ex->fb_fs == fs && ex->fb_serial == ex->fs_tex_serial && ex->fb_pass == ex->pass_serial,
                         .vused = vb_used_on() && D->B.st_valid ? D->B.vmask : VK_PIPE_ALL_BINDINGS};
    memset(&ex->dirt, 0, sizeof ex->dirt);
    D->B.last_valid = 1;
}

// Mesa ANV (Intel iGPU, Linux): a draw whose vertex shader reads a storage buffer reads stale data inside a pass unless
// the sampler cache is invalidated first: the half-resolution particle pass drew campfire smoke and clouds as white or
// dark blobs and turned the sky white for single frames (#927). A by-region barrier before such a draw removes it
// (0 of 1460 frames broken against 57 of 779, about 2 fps of 40 on an Iris Xe); a stall alone or the attachment flush
// alone does not. The barrier costs about 5% of the frame rate on an Iris Xe and was only tested there, so it is off
// on every GPU by default; TOTK_ANV_VS_BARRIER=1 (ini: anv_vs_barrier = 1) turns it on, 0 keeps it off.
static int anv_vs_barrier(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = cfg_get("TOTK_ANV_VS_BARRIER");
        on = e && *e && strcmp(e, "0") != 0;
        rt_log("vk_exec: barrier before vertex-stage storage reads in a pass %s", on ? "on" : "off");
    }
    return on;
}

// TOTK_PIPE_KEYGEN (1 default, 0, ab, check): the pipeline memo (PM) answers a draw whose bound state changed since
// the memo only in fields the pipeline key leaves out, the depth and stencil state and the cull mode, front face and
// polygon offset enables (VkExec.pipe_dyn counts those writes; vk_pipeline.c gkey_fill reads none of them), when its
// shaders and draw fields equal the memo's: the cache lookup of that state finds the memo's pipeline, since equal keys
// are one cache entry (vk_pipeline.c pipe_find). The memo's state takes the two fields from pipe, which makes it the
// state a full build gives (nothing else of pipe changed: the key generation would have moved), so the 360-byte copy,
// the compare with the memo, the hash and the per-context cache probe are skipped; and the recorded dynamic state,
// equal to the memo's before, is compared and patched in those two fields alone. check: takes the full path, compares
// the state and pipeline the memo would have given with it, and counts the census in PK (how many draws the memo
// would answer this way).
static int pk_keygen(void) {
    if (PK.mode < 0) {
        const char *e = cfg_get("TOTK_PIPE_KEYGEN");
        PK.mode = e && !strcmp(e, "check") ? 3 : rt_knob("PIPE_KEYGEN", "0");
        if (PK.mode) rt_log("vk_exec: pipeline memo across dynamic-state-only changes (TOTK_PIPE_KEEP: pipeline keygen) %s", knob_side(PK.mode));
    }
    return PK.mode == 3 ? 3 : RT_KNOB_ON(PK.mode);
}

// TOTK_PIPE_VI (1 default, 0, ab, check): the vertex input description a draw records comes from the pipeline instance
// it uses (PipeCache.vi, built the first time that entry's state needed one) instead of being built from the vertex
// shader's inputs and the attribute and stream states, which the entry's state holds (vk_pipeline_set_dynamic_delta).
// check: built every time and compared with the kept one (vk_pipeline_vi_log).
static int pk_vi(void) {
    if (PK.vi_mode < 0) {
        const char *e = cfg_get("TOTK_PIPE_VI");
        PK.vi_mode = e && !strcmp(e, "check") ? 3 : rt_knob("PIPE_VI", "0");
        if (PK.vi_mode) rt_log("vk_exec: vertex input kept with the pipeline instance (TOTK_PIPE_KEEP: vertex input) %s", knob_side(PK.vi_mode));
    }
    return PK.vi_mode == 3 ? 3 : RT_KNOB_ON(PK.vi_mode);
}

static void pk_census(void) {
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (f == PK.frame) return;
    PK.frame = f;
    if (++PK.frames % 600) return;
    double s = PK.steps ? (double)PK.steps : 1.0;
    rt_log("pipe keygen check: %llu draws at the pipeline step: memo by pipe_gen %.1f%%, dynamic fields only %.1f%%, a key "
           "field written %.1f%%, other shaders or draw fields %.1f%%, no memo %.1f%%; %llu compared with the full path, "
           "%llu states and %llu pipelines differed, %llu pending there; recorded state: %llu compared, %llu where the "
           "two-field compare differed from the full one, %llu where the two-field patch left another state",
           (unsigned long long)PK.steps, 100.0 * PK.take / s, 100.0 * PK.dyn / s, 100.0 * PK.key / s,
           100.0 * PK.fields / s, 100.0 * PK.nomemo / s, (unsigned long long)PK.checked,
           (unsigned long long)PK.st_differ, (unsigned long long)PK.info_differ, (unsigned long long)PK.pending,
           (unsigned long long)PK.st_checked, (unsigned long long)PK.st_short, (unsigned long long)PK.st_patch);
    if (PK.vi_mode == 3) vk_pipeline_vi_log();
    PK.steps = PK.take = PK.dyn = PK.key = PK.fields = PK.nomemo = 0;
}

// TOTK_PIPE_KEYGEN=check, at the dynamic state step of a draw the on side would take with kg_st set: its two-field
// compare against the memo's patched state m (kck) and, when that says "changed", the recorded state with only those two
// fields patched (what the on side keeps in B.st), each against the full path's state sp and full compare (full).
static void pk_st_check(const VkExec *ex, const VkPipeState *m, const VkPipeState *sp, int full) {
    const VkExecDraw *D = ex->draw;
    int sh = D->B.st_valid && !memcmp(&D->B.st.poly, &m->poly, sizeof m->poly) && !memcmp(&D->B.st.ds, &m->ds, sizeof m->ds);
    int pd = 0;
    if (!sh) {
        VkPipeState t = D->B.st;
        memcpy(&t.poly, &m->poly, sizeof m->poly), memcpy(&t.ds, &m->ds, sizeof m->ds);
        pd = memcmp(&t, sp, sizeof t) != 0;
    }
    PK.st_checked++;
    if ((sh != full || pd) && PK.st_short + PK.st_patch < 16)
        rt_log("pipe keygen check: program %llu: %s%s%s", (unsigned long long)ex->prog_serial,
               sh != full ? "the two-field compare of the recorded state differs from the full compare" : "",
               sh != full && pd ? "; " : "", pd ? "the recorded state patched in two fields is not the full state" : "");
    PK.st_short += (uint64_t)(sh != full), PK.st_patch += (uint64_t)pd;
}

static int draw_skipped(const GfxShader *vs, const GfxShader *fs);   // TOTK_SKIP_VS, TOTK_SKIP_FS: defined beside cs_skipped

// The replacement shader's texture participates in feedback checks, descriptor reuse and dirt tracking just
// like a game bind. It is installed only after translation, so the game's shader key never sees an extra input.
static void draw_texture(VkExec *ex, int slot, uint64_t handle) {
    p_bind_handles b = {.stage = NVN_STAGE_FS, .first = slot, .n = 1};
    b.h[0] = handle;
    vk_exec_bind(ex, OP_BIND_TEX, &b);
}

typedef struct { uint64_t handle[3]; int slot[3]; } SavedTexture;

// 1 when the Shader manager page has the draw's or dispatch's group of the game's shaders off (shader_groups.c). Costs a
// load and a branch until that page is used.
static int group_off(const GfxShader *vs, const GfxShader *fs) {
    return __builtin_expect(__atomic_load_n(&shader_groups_on, __ATOMIC_RELAXED), 0) &&
           shader_groups_skip(gfx_shader_code_id(vs), gfx_shader_code_id(fs));
}

static int prepare_draw_inner(VkExec *ex, int prim, int32_t count, int restart, SavedTexture *saved) {
    VkExecDraw *D = ex->draw;
    if (ex->render_disabled) return 0;
    cb_res(ex);
    vkv_open();
    if (ex->pass_noatt) {   // no attachment: the pass covers this draw's viewport or scissor, reopened when it needs more
        uint32_t w, h;
        vk_exec_noatt_dims(ex, &w, &h);
        if (ex->in_pass && (w > ex->pass_w || h > ex->pass_h)) vk_exec_pass_end(ex);
        if (!ex->in_pass) ex->rt_resolved = 0;
    }
    if (!ex->in_pass) {
        ex->dirty |= VK_EXEC_DIRTY_VIEWPORT | VK_EXEC_DIRTY_SCISSOR;
        vk_exec_pass_begin(ex);
    }
    coop_view_draw(ex);   // co-op: the game's camera of the frame (coop_view.c)
    if (vk_dlaa_fg_on) vk_dlaa_hud(ex);   // frame generation: the picture before the HUD's first draw (vk_dlaa.c)
    VkRect2D sc = vk_exec_scissor(ex);
    if (!sc.extent.width || !sc.extent.height) return 0;
    if (!ex->prog) return warn_once(W_PROGRAM, "a draw without a bound program is skipped"), 0;
    int bim = bind_inc_mode();
    uint32_t slots_gen = vk_texture_slots_gen();   // before the shader lookup
    VksPair pair;
    vks_pair(ex, &pair);
    int has_vs = pair.has_vs, has_fs = pair.has_fs, vs_wait = pair.vs_wait, fs_wait = pair.fs_wait;
    const GfxShader *vs = pair.vs, *fs = pair.fs;
    if (!has_vs) return warn_once(W_NO_VS, "a draw with a program that has no vertex stage is skipped"), 0;
    // A draw into a target the previous frame did not render (or into none) waits for a pending shader or pipeline:
    // one-shot draws (volumes and LUTs generated once, later only sampled) would leave their target empty for the
    // session. A draw into per-frame targets is skipped until they are ready and comes back next frame.
    int oneshot = -1, skip = pipe_skip_mode();   // -1: not looked up
    if (vs_wait || fs_wait) {
        if (!(oneshot = !vk_exec_targets_recent(ex, skip >= 1))) return perf_count(PERF_CNT_SHADER_SKIP), 0;   // skipped until ready
        perf_count(PERF_CNT_ONESHOT_WAIT);
        if (vs_wait) vs = vks_shader(ex, NVN_STAGE_VS, VKS_AWAIT, 0, &has_vs, NULL);
        if (fs_wait) fs = vks_shader(ex, NVN_STAGE_FS, VKS_AWAIT, 0, &has_fs, NULL);
    }
    if (!vs || (has_fs && !fs)) return 0;
    if (draw_skipped(vs, fs)) return perf_count(PERF_CNT_SHADER_SKIP), 0;   // TOTK_SKIP_VS, TOTK_SKIP_FS
    if (group_off(vs, has_fs ? fs : NULL)) return 0;                        // the Shader manager page
    // The draw hooks (vk_pass.c): DLSS leaves out the game's FXAA or scaling draw, cel shading swaps the fragment
    // shader, the scene notes the tonemap, in SDR the colour grade swaps the tonemap's target for a stand-in, and the HUD
    // hide leaves out the HUD's draws.
    const GfxShader *orig_fs = has_fs ? fs : NULL;
    VkFxDraw fd = {.fs = fs, .has_fs = has_fs, .count = count, .scissor = sc};
    if (vk_fx_draw(ex, &fd)) return 0;
    fs = fd.fs;
    const GfxShader *key_fs = fs;
    if (orig_fs && fs != orig_fs && !vk_cel_enabled()) {
        const GfxShader *cel = gfx_shader_cel_off(orig_fs);
        if (cel && (fs == cel || fs == vk_cel_with_marks(cel))) key_fs = orig_fs;
    }
    if (fd.texture && fd.texture_slot < 32 && ex->tex[NVN_STAGE_FS][fd.texture_slot] != fd.texture) {
        saved->slot[0] = fd.texture_slot;
        saved->handle[0] = ex->tex[NVN_STAGE_FS][fd.texture_slot];
        draw_texture(ex, fd.texture_slot, fd.texture);
    }
    if (fd.texture2 && fd.texture_slot2 < 32 && ex->tex[NVN_STAGE_FS][fd.texture_slot2] != fd.texture2) {
        saved->slot[1] = fd.texture_slot2;
        saved->handle[1] = ex->tex[NVN_STAGE_FS][fd.texture_slot2];
        draw_texture(ex, fd.texture_slot2, fd.texture2);
    }
    if (fd.texture3 && fd.texture_slot3 < 32 && ex->tex[NVN_STAGE_FS][fd.texture_slot3] != fd.texture3) {
        saved->slot[2] = fd.texture_slot3;
        saved->handle[2] = ex->tex[NVN_STAGE_FS][fd.texture_slot3];
        draw_texture(ex, fd.texture_slot3, fd.texture3);
    }
    if (ex->pass_merged && merge_guard(ex, vs, fs)) {   // barrier_merge: the full barrier the merged Barrier skipped
        vk_exec_pass_end(ex);
        vk_exec_pass_begin(ex);
        ex->fr.barrier_undone++;
    }
    uint32_t fbl = feedback_prepare(ex, fs);
    uint8_t fb = (uint8_t)((fbl & 0xff ? 1 : 0) | (fbl & 0x100 ? 2 : 0)), dmw = (uint8_t)(nvn_depth_minus_w() != 0);
    // TOTK_BIND_INC: the pipeline memo's state is this draw's when pipe was not written since the memo's state was built
    // from it and the fields a draw sets are the same (y_flip is always 1): its pipeline is taken without building the
    // state and comparing it with the memo's and the recorded one (3 x 360 bytes). check builds and compares as before.
    int pg = pipe_memo_on() && !ex->chunked ? bim : 0;
    int pm_same = D->PM.valid && D->PM.s.vs == vs && D->PM.s.fs == fs && D->PM.s.feedback == fb &&
                  D->PM.s.prim == (uint8_t)prim && D->PM.s.depth_minus_w == dmw &&
                  D->PM.s.prim_restart == (uint8_t)(restart != 0);
    // A draw into the colour grade's stand-in, outside the grade itself, keeps the stand-in's alpha at 1 (the scene
    // target it replaces is B10G11R11, which has no alpha): no memo hit, and the alpha write is masked below.
    int alias_no_a = ex->pass_ncolor >= 1 && vk_color_is_alias(ex->color[0].image) &&
                     !vk_fx_end_due(ex, VK_FX_HOOK_COLOR_GRADE);
    int pg_hit = !alias_no_a && pg && pm_same && D->PM.gen == ex->pipe_gen;
    VkPipeState s;   // built from pipe unless the generation hit
    const VkPipeState *sp = &s;
    uint64_t pgen = alias_no_a ? ~0ull : ex->pipe_gen, pkgen = ex->pipe_gen - ex->pipe_dyn;
    // TOTK_PIPE_KEYGEN (pk_keygen): the memo's pipeline when only dynamic fields were written since it was found
    int kg = !alias_no_a && !(pg_hit && pg == 1) && pipe_memo_on() && !ex->chunked ? pk_keygen() : 0;
    int kg_hit = kg && pm_same && D->PM.kgen == pkgen && D->PM.gen != pgen;
    int kg_take = kg_hit && kg == 1, kg_st = 0, kck_st = 0;
    VkPipeState kck;   // check: the state and pipeline the memo would have given; kck_st: kg_st as the on side sets it
    const VkPipeInfo *kck_info = NULL;
    if (kg == 3) {
        pk_census();
        PK.steps++;
        if (!D->PM.valid) PK.nomemo++;
        else if (!pm_same) PK.fields++;
        else if (D->PM.gen == pgen) PK.take++;
        else if (kg_hit) PK.dyn++;
        else PK.key++;
    }
    if (pg_hit && pg == 1) {
        sp = &D->PM.s;
    } else if (kg_take) {
        // The recorded state equals the memo's before the patch (st_pm): after it, they can differ in these fields only.
        kg_st = D->B.st_pm && D->B.st_valid;
        memcpy(&D->PM.s.poly, &ex->pipe.poly, sizeof ex->pipe.poly), memcpy(&D->PM.s.ds, &ex->pipe.ds, sizeof ex->pipe.ds);
        D->PM.gen = pgen, D->B.st_pm = 0;
        sp = &D->PM.s;
    } else {
        MX_CPY(&s, &ex->pipe, sizeof s);
        if (alias_no_a) s.chmask.mask &= ~0x8u;   // keep the stand-in's alpha (see alias_no_a)
        s.vs = vs, s.fs = fs;
        s.feedback = fb;
        s.prim = (uint8_t)prim;
        s.depth_minus_w = dmw;
        s.y_flip = 1;
        s.prim_restart = (uint8_t)(restart != 0);
        if (pg_hit) {   // check
            if (memcmp(&s, &D->PM.s, sizeof s)) keep_wrong("another pipeline state", 1, 0);
        }
        if (kg_hit) {   // TOTK_PIPE_KEYGEN=check
            kck_st = D->B.st_pm && D->B.st_valid;
            kck = D->PM.s;
            memcpy(&kck.poly, &ex->pipe.poly, sizeof kck.poly), memcpy(&kck.ds, &ex->pipe.ds, sizeof kck.ds);
            kck_info = D->PM.info;
        }
    }
    // barrier_merge: a read of a target this draw does not write, made after a merged Barrier, ends the pass; nothing of
    // the draw is recorded yet, and the new pass keeps the targets and their feedback layout, so fbl and the state hold.
    if (ex->pass_merged && fbl & ex->fb_dirty) {
        uint32_t r = merge_unwritten_reads(ex, sp, fbl);
        if (r) {
            vk_exec_pass_end(ex);
            vk_exec_pass_begin(ex);
            ex->fr.barrier_undone++;
            if (r & 0xff) ex->fr.undone_color++;
            else ex->fr.undone_depth++;
        }
    }
    const VkPipeInfo *info = NULL;
    int pending;
    // A draw of at most 6 vertices over half the render area or more (a full-screen triangle or quad, a tile) waits for
    // its pipeline: skipping it can leave a black tile. The waits share 50 ms per presented frame
    // (TOTK_PIPE_SKIP=fullscreen skips them instead). A one-shot draw waits without that budget. Everything else is
    // skipped while its pipeline is built.
    uint32_t wait_ms = 0;
    uint64_t t0 = 0;
    if (oneshot > 0) {
        wait_ms = ONESHOT_WAIT_MS;
    } else if (skip < 2 && count <= 6 && (uint64_t)sc.extent.width * sc.extent.height * 2 >= (uint64_t)ex->pass_w * ex->pass_h) {
        uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        if (f != D->wait_frame) D->wait_frame = f, D->wait_left_ns = 50000000;
        wait_ms = (uint32_t)(D->wait_left_ns / 1000000);
        if (wait_ms) t0 = kern_now_ns();
    }
    // The previous draw's pipeline while its state repeats (PM, TOTK_PIPE_MEMO=0 turns it off): the cache key is made
    // from the state alone, and a pipeline once found only changes from its fast link to its optimised build, read
    // from the info the cache entry keeps.
    VkPipeline p;
    const char *why = NULL;
    uint64_t w0 = 0;
    PipeCache *pc = NULL;
    int pg_take = (pg_hit && pg == 1) || kg_take;   // the memo's pipeline without building or comparing the state
    if (!pg_take && pipe_memo_on() && !(D->PM.valid && MX_EQ(&D->PM.s, &s, sizeof s)))
        pc = &D->PC[nvn_hm_hash(&s, sizeof s) & (PC_N - 1)];
    if (pg_take) {
        info = D->PM.info, pending = 0;
        p = __atomic_load_n(&info->pipeline, __ATOMIC_ACQUIRE);
    } else if (pipe_memo_on() && (!pc || (pc->info && MX_EQ(&pc->s, &s, sizeof s)))) {
        info = pc ? pc->info : D->PM.info, pending = 0;
        p = __atomic_load_n(&info->pipeline, __ATOMIC_ACQUIRE);
        if (pc) D->PM.valid = 1, MX_CPY(&D->PM.s, &s, sizeof s), D->PM.info = info, D->PM.pc = pc, D->B.st_pm = 0;
        D->PM.gen = pgen, D->PM.kgen = pkgen;   // s equals PM.s: built from pipe as it is now
    } else {
        w0 = t0 ? t0 : wait_ms ? kern_now_ns() : 0;   // the clock is read only for draws that may wait
        p = vk_pipeline_graphics_async(&s, key_fs, &info, &pending, wait_ms);
        if (t0) {
            uint64_t spent = kern_now_ns() - t0;
            D->wait_left_ns = spent < D->wait_left_ns ? D->wait_left_ns - spent : 0;
        }
        why = oneshot > 0 ? "one-shot, shader" : wait_ms ? "full-screen" : NULL;
        if (pending && oneshot < 0 && !vk_exec_targets_recent(ex, skip >= 1)) {
            perf_count(PERF_CNT_ONESHOT_WAIT);
            why = "one-shot";
            if (!w0) w0 = kern_now_ns();
            p = vk_pipeline_graphics_async(&s, key_fs, &info, &pending, ONESHOT_WAIT_MS);
        }
        D->PM.valid = !pending && p && info, D->B.st_pm = 0;
        if (D->PM.valid) MX_CPY(&D->PM.s, &s, sizeof s), D->PM.info = info, D->PM.gen = pgen, D->PM.kgen = pkgen, D->PM.pc = pc;
        if (D->PM.valid && pc) MX_CPY(&pc->s, &s, sizeof s), pc->info = info, free(pc->vi), pc->vi = NULL;
    }
    if (kck_info) {   // TOTK_PIPE_KEYGEN=check: the full path's answer against the memo's
        PK.checked++;
        if (pending || !info) {
            PK.pending++;
        } else {
            int sd = memcmp(&kck, &s, sizeof s) != 0, id = info != kck_info;
            if ((sd || id) && PK.st_differ + PK.info_differ < 16)
                rt_log("pipe keygen check: program %llu: the memo across dynamic fields gives %s%s%s than the full path",
                       (unsigned long long)ex->prog_serial, sd ? "another state" : "", sd && id ? " and " : "",
                       id ? "another pipeline" : "");
            PK.st_differ += (uint64_t)sd, PK.info_differ += (uint64_t)id;
        }
    }
    uint64_t waited = w0 ? kern_now_ns() - w0 : 0;
    static int wait_logs;
    if (why && waited >= 2000000 && wait_logs < 200) {
        char tg[512];
        wait_logs++;
        vk_exec_targets_describe(ex, tg, sizeof tg);
        rt_log("vk_exec: frame %llu: a draw waited %.1f ms for its pipeline (%s%s): %u vertices, pass %ux%u, %s",
               (unsigned long long)__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1, waited / 1e6, why,
               pending ? ", skipped after all" : "", count, ex->pass_w, ex->pass_h, tg);
    }
    if (pending) return 0;   // a background worker is building it: the draw is skipped until it is ready
    if (!p || !info) return warn_once(W_PIPELINE, "a graphics pipeline could not be created: draws with it are skipped"), 0;
    bind_pipeline(ex, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    // On a generation hit the state recorded last is the memo's when st_pm says so (both were the last draw's).
    // TOTK_PIPE_KEYGEN: st equalled the memo's state before its patch (kg_st), so only the patched fields can differ.
    int st_same = kg_st ? D->B.st_valid && !memcmp(&D->B.st.poly, &sp->poly, sizeof sp->poly) &&
                              !memcmp(&D->B.st.ds, &sp->ds, sizeof sp->ds)
                        : D->B.st_valid && (pg_take && D->B.st_pm ? 1 : MX_EQ(&D->B.st, sp, sizeof *sp));
    if (pg_hit && pg == 2 && D->B.st_valid && D->B.st_pm && !st_same)
        keep_wrong("another dynamic state", 1, 0);
    if (kck_st) pk_st_check(ex, &kck, sp, st_same);   // TOTK_PIPE_KEYGEN=check: the on side's two-field shortcuts
    if (!st_same) {
        // TOTK_DYN_DELTA: only the dynamic states whose values changed since the last call in this command buffer. A
        // pipeline bind clears st_valid but not dyn_valid: every pipeline here declares the same dynamic states, which
        // the bind leaves as they were (the viewport, scissor and stencil values of record_fixed rely on that too).
        // dyn_valid is per context and cleared with D->B for every new command buffer (vk_exec_draw_new_cb).
        if (DD.mode < 0) DD.mode = rt_knob("DYN_DELTA", "1");
        uint32_t cmds = 1;
        if (RT_KNOB_ON(DD.mode)) {
            // TOTK_PIPE_VI: PM holds this draw's state after the lookup whenever it is valid, and PM.pc an entry whose
            // vertex shader, attribute and stream states equal it
            int vm = !ex->chunked ? pk_vi() : 0;
            VkVtxIn **vip = vm && D->PM.valid && D->PM.pc ? &D->PM.pc->vi : NULL;
            D->B.vmask = vk_pipeline_set_dynamic_delta(ex->cb, sp, D->B.dyn_valid, vip, vm == 3, &cmds);
            D->B.dyn_valid = 1;
        } else {
            D->B.vmask = vk_pipeline_set_dynamic(ex->cb, sp);
            D->B.dyn_valid = 0;   // the delta's record is stale from here on
        }
        if (vk_drawrest) {   // TOTK_DRAWREST: into DD at vk_exec_draw_flush, no atomic per draw
            D->dd_calls++, D->dd_cmds += cmds, D->dd_empty += !cmds;
        } else {
            __atomic_fetch_add(&DD.calls, 1, __ATOMIC_RELAXED), __atomic_fetch_add(&DD.cmds, cmds, __ATOMIC_RELAXED);
            if (!cmds) __atomic_fetch_add(&DD.empty, 1, __ATOMIC_RELAXED);
        }
        ex->recorded += cmds != 0;
        // The volume bias follows the state alone, so it is decided here, once per state change, and a draw with the
        // state recorded last keeps it. A new command buffer or a pipeline bind clears st_valid and comes here.
        int vb = vk_pipeline_volume_bias(sp);
        if (vb != ex->volume_bias) ex->dirty |= VK_EXEC_DIRTY_DEPTH_BIAS, ex->volume_bias = (int8_t)vb;
        if (kg_st) memcpy(&D->B.st.poly, &sp->poly, sizeof sp->poly), memcpy(&D->B.st.ds, &sp->ds, sizeof sp->ds);   // the rest equals sp
        else MX_CPY(&D->B.st, sp, sizeof *sp);
        D->B.st_valid = 1;
        if (ex->mark && ex->fr.draws == ex->mark_draws0) ex->mark->first[0] = vs, ex->mark->first[1] = fs;
    }
    D->B.st_pm = D->PM.valid;   // st is this draw's state, which PM holds while valid
    vk_dlaa_draw(ex);
    int mo = ex->chunked && vk_objmv_wanted();
    if (mo) plat_mutex_lock(&mo_lock);
    vk_mvsurvey_draw(ex);
    vk_mvprev_draw(ex);
    if (mo) plat_mutex_unlock(&mo_lock);
    record_fixed(ex);
    vkb_draw(D->binds, ex, info, D->c0_binst, feedback_binding_key(ex));
    if (fbl & ex->fb_dirty) feedback_barrier(ex, fbl & ex->fb_dirty);
    else if (ex->in_pass && anv_vs_barrier() && gfx_shader_resources(vs, GFX_RES_SSBO, &(const GfxShaderRes *){0}))
        { uint32_t keep = ex->fb_dirty; feedback_barrier(ex, 0x1ff); ex->fb_dirty = keep; }   // keep fb_dirty: feedback_prepare learns from it
    D->fb_wr = feedback_written(ex, sp, fbl);
    D->fb_self = fbl & D->fb_wr;
    if (D->fb_self) {
        GfxShaderIo io[32];
        D->fb_pos = (gfx_shader_inputs(vs, io) & 1) && io[0].type == GFX_TYPE_FLOAT && io[0].comps >= 3;
    }
    bind_vertex_buffers(ex);
    bind_cloth(ex);
    if (vk_dump_armed) vk_dump_draw(ex, sp, p, info);
    if (vk_hdr_track) vk_hdr_draw(ex, info);
    vk_exec_oq_draw(ex);
    draw_done(ex, sp->fs, slots_gen);
    // barrier_merge: noted last, in the pass the draw is recorded in (a storage binding may have restarted the pass, ub_written)
    if (ex->bmerge && !ex->pass_storage && vks_writes(ex, vs, fs)) ex->pass_storage = 1;
    return 1;
}

// Restore the guest slot even when a pending pipeline or a missing resource skipped the draw.
static int prepare_draw(VkExec *ex, int prim, int32_t count, int restart) {
    SavedTexture saved = {.slot = {-1, -1, -1}};
    int ready = prepare_draw_inner(ex, prim, count, restart, &saved);
    if (saved.slot[2] >= 0) draw_texture(ex, saved.slot[2], saved.handle[2]);
    if (saved.slot[1] >= 0) draw_texture(ex, saved.slot[1], saved.handle[1]);
    if (saved.slot[0] >= 0) draw_texture(ex, saved.slot[0], saved.handle[0]);
    return ready;
}

// ---- per-object motion
// The camera pass (vk_dlaa.c mv_pass) gives everything the camera's motion, so a character that moves with the camera,
// or on its own, gets the wrong one and DLSS throws its history away there. Each solid scene draw whose position reads
// an object's own uniform blocks (bones c5, place c7, c6; mvobj_draw_ says which are left out and why) is therefore
// drawn a second time (listed during the replay, MQ, and recorded by mv_pass) with its vertex shader's last-frame
// variant (translator patch 0015: the position again from last frame's blocks, bound at slot bank + 15, and last
// frame's camera, written to a spare output) and the fragment shader of vk_mvobj_fs.h, which writes last frame's window
// position minus this frame's. The draw keeps everything else of the original: vertex and index buffers, the other
// uniform blocks, the jittered viewport and the scene depth, tested with the game's own test and its equal case
// (LEQUAL, GEQUAL) without writes, so only the visible surface writes its vector. Last frame's blocks:
// vk_mvprev_find and mo_prev_block; the camera: vk_dlaa_prev_camera. A draw whose variant or pipeline is still
// building, or whose last-frame blocks are not in the snapshot, keeps the camera's motion. TOTK_DLAA_OBJMV=0 turns it
// off (vk_mvprev.c).
#include "vk_mvobj_fs.h"
static const char MO_FS_RES[] = "{\"key\":\"mvobj\",\"stage\":\"ps\",\"notes\":[],\"cbufs\":[{\"binding\":1,\"slot\":3}],"
                                "\"sbufs\":[],\"textures\":[],\"images\":[]}";
static struct {
    const GfxShader *fs[16];     // per input Location
    int failed;
    uint64_t cand, still, draws, nodata, building, ran, dropped;
    uint64_t ns_check, ns_rec, n_rec, ns_emit, ns_still;
    uint64_t ns_part[3], n_part[3], misses, cyc[3], ncyc, big;   // checks: filter, data and stillness (memo misses), variant and pipeline   // time spent: checks and lookups of every candidate; recording the draws again   // cand: draws whose vertex shader reads c5 or c7
    uint64_t why[5];             // nodata by cause: camera, bones, place, bones copy, place copy
    uint64_t no_out, storage, no_fs;   // variant without the extra output, with storage resources; no fs
    uint64_t other_cam;          // listed draws left out: their camera block is not the scene camera
    uint64_t lk[14][5];          // last-frame lookups per binding index: none, self, side, nearer, refused (another object)
    uint64_t pv_cmp, pv_diff;    // TOTK_MVPREV_CHECK: last-frame copies compared with this snapshot's neighbour, differing
    uint64_t e_draws, e_pipe, e_dyn, e_push, e_pushw, e_sets, e_vb, e_setw, e_setreuse;   // emitted commands (summary)
} MO;

// The motion draws of the frame, kept as a list while the scene replays and recorded into the replay's own command
// buffer by vk_mvobj_execute, through the recorder thread (vk_rec.h) like every other draw: recording them straight
// into a secondary command buffer made the driver's work for each one on the replay thread. What a draw shares with
// the one before it (pipeline, dynamic state, viewport, buffers, descriptors) is recorded once; a push descriptor set
// is pushed again only where a binding changed (pushes update the set in place while its layout stays bound).
typedef struct {
    VkPipeline pipe;
    const VkPipeInfo *info;
    uint32_t st, desc, vb;       // indices into MQ.st, MQ.desc (the draw's packed descriptors) and MQ.vb
    VkDescriptorSet set[2];      // allocated sets; VK_NULL_HANDLE for a pushed one
    VkViewport v;
    VkRect2D sc;
    float bias[3];
    VkBuffer ib;
    VkDeviceSize ib_off;
    VkIndexType it;
    uint32_t count, instances, base_instance;
    int32_t base_vertex;
    uint64_t cam;                // the draw's camera block (c4), this frame's
} MoDraw;
typedef struct { VkBuffer b[17]; VkDeviceSize o[17], sz[17], str[17]; } MoVb;
static struct {
    uint64_t frame, fence;       // the frame and submission the list belongs to
    VkFormat depth_fmt;
    MoDraw *d;
    VkPipeState *st;
    VkDescSlot *desc;
    MoVb *vb;
    int n, cap, nst, cst, nvb, cvb;
    uint32_t ndesc, cdesc;
    NVNbufferRange vin[17];      // the vertex ranges MQ.vb[nvb - 1] was resolved from, under vk_mem_gen vgen
    uint64_t vgen;
    float sup_in[SUP_IN];        // the support buffer last filled for the list and its inputs
    VkDescriptorBufferInfo sup;
    float par_in[4];             // the fragment shader's parameters last written and their inputs
    VkDescriptorBufferInfo par;
    VkDescriptorSetLayout aset_layout[2];   // the last allocated set per set number, with its descriptors
    VkDescriptorSet aset[2];
    uint32_t aset_n[2];
    VkDescSlot aset_d[2][MAX_DESC];
} MQ;

static void *mo_grow(void *p, int *cap, int need, size_t elem) {
    if (need <= *cap) return p;
    int c = *cap ? *cap : 256;
    while (c < need) c *= 2;
    if (!(p = realloc(p, elem * (size_t)c))) rt_fatal("vk_exec: out of memory");
    *cap = c;
    return p;
}

// The position bank masks of the draws considered (gfx_shader_mvprev_banks), with counts, for the summary.
static struct { uint32_t mask; uint64_t n; int ubo, ssbo, tex; } MM[32];   // ubo, ssbo, tex: the first vertex shader's
static void mo_mask_note(uint32_t banks, const GfxShader *vs) {
    for (int i = 0; i < 32; i++)
        if (MM[i].mask == banks || !MM[i].n) {
            if (!MM[i].n) {
                const GfxShaderRes *r;
                MM[i].ubo = gfx_shader_resources(vs, GFX_RES_UBO, &r), MM[i].ssbo = gfx_shader_resources(vs, GFX_RES_SSBO, &r);
                MM[i].tex = gfx_shader_resources(vs, GFX_RES_TEX, &r);
            }
            MM[i].mask = banks, MM[i].n++;
            return;
        }
}

static void mo_drop(void) {
    if (MQ.n) MO.dropped++;
    MQ.n = MQ.nst = MQ.nvb = 0, MQ.ndesc = 0, MQ.frame = 0;
}

static uint64_t mo_gen = 1;   // the list's snapshot (mo_prev_cached), bumped by mo_begin
static struct { uint32_t mask, chg, n; } MF[16];   // this list's draws per position banks and changed banks
static char fm_last[400];                          // the last executed list's, formatted (vk_mvobj_frame_masks)

// Starts this frame's list (the old one, never executed, is dropped).
static void mo_begin(VkExec *ex, uint64_t frame) {
    mo_drop();
    mo_gen++;
    memset(MF, 0, sizeof MF);
    MQ.frame = frame, MQ.fence = ex->fence, MQ.depth_fmt = ex->depth.format;
    memset(MQ.vin, 0, sizeof MQ.vin);
    MQ.vgen = 0, MQ.sup.buffer = MQ.par.buffer = VK_NULL_HANDLE;
    memset(MQ.aset, 0, sizeof MQ.aset);
}

static const GfxShader *mo_fs(int loc) {
    if (loc < 0 || loc >= 16) return NULL;
    if (!MO.fs[loc]) {
        uint32_t w[sizeof mvobj_fs_spv / 4];
        memcpy(w, mvobj_fs_spv, sizeof w);
        w[MVOBJ_FS_LOCATION_WORD] = (uint32_t)loc;
        MO.fs[loc] = gfx_shader_own(w, sizeof w / 4, MO_FS_RES);
        if (!MO.fs[loc]) MO.failed = 1, rt_log("vk_exec: the per-object motion fragment shader is malformed: off");
    }
    return MO.fs[loc];
}

// The write of binding b from its packed descriptors.
static VkWriteDescriptorSet mo_write(const VkPipeBinding *b, const VkDescSlot *d) {
    VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = b->binding,
                              .descriptorCount = b->count ? b->count : 1, .descriptorType = b->type};
    if (b->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER || b->type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE ||
        b->type == VK_DESCRIPTOR_TYPE_SAMPLER)
        w.pImageInfo = &d->image;
    else
        w.pBufferInfo = &d->buffer;   // VkDescSlot is 24 bytes, as VkDescriptorBufferInfo: arrays line up
    return w;
}

// The descriptors of a motion draw, packed into MQ.desc at q->desc without the binding caches of the command buffer
// being replayed (B, DS, RS), which then stay true for its next draw: uniform buffers (through ubo_info, so with
// mo_ovr), the support buffer and sampled textures. An allocated set is written here (or the last one reused when it
// would hold the same); a pushed set is pushed by mo_emit. 0 for a pipeline with storage buffers, images or texel
// buffers (not drawn again).
static int mo_desc(VkExec *ex, const VkPipeInfo *info, MoDraw *q) {
    if (info->n_bindings > MAX_BINDINGS) return 0;
    uint32_t total = 0;
    for (uint32_t i = 0; i < info->n_bindings; i++) total += info->bindings[i].count ? info->bindings[i].count : 1;
    if (total > MAX_DESC) return 0;
    int cdesc = (int)MQ.cdesc;
    MQ.desc = mo_grow(MQ.desc, &cdesc, (int)(MQ.ndesc + total), sizeof *MQ.desc);
    MQ.cdesc = (uint32_t)cdesc;
    VkDescSlot *d = MQ.desc + MQ.ndesc;
    memset(d, 0, total * sizeof *d);   // unused bytes zero: equal descriptors compare equal
    for (uint32_t i = 0, nd = 0; i < info->n_bindings; i++) {
        const VkPipeBinding *b = &info->bindings[i];
        const GfxShaderRes *r = b->res;
        uint32_t cnt = b->count ? b->count : 1;
        VkDescSlot *o = &d[nd];
        int st = nvn_stage_of(b->stage);
        if (b->kind == VK_PIPE_SUPPORT) {
            float in[SUP_IN];
            support_in(ex, in);
            if (!MQ.sup.buffer || memcmp(in, MQ.sup_in, sizeof in)) {
                VkBuffer sb;
                VkDeviceSize so;
                support_fill(scratch(ex, SUPPORT_BYTES, &sb, &so), in);
                MQ.sup = (VkDescriptorBufferInfo){sb, so, SUPPORT_BYTES};
                memcpy(MQ.sup_in, in, sizeof in);
            }
            o->buffer = MQ.sup;
        } else if (b->kind == GFX_RES_UBO) {
            for (uint32_t k = 0; k < cnt; k++) o[k].buffer = ubo_info(ex, st, r->slot + (int)k);
        } else if (b->kind == GFX_RES_SSBO && !(r->flags & 1)) {   // read only: instance data of foliage and such
            for (uint32_t k = 0; k < cnt; k++) o[k].buffer = ssbo_info(ex, st, r, 0);
        } else if (b->kind == GFX_RES_TEX && b->type != VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER) {
            int locked = 0;   // tex_info takes the texture lock for the lookups that need it
            for (uint32_t k = 0; k < cnt; k++) {
                int slot = r->slot + (int)k;
                tex_info(ex, r, slot >= 0 && slot < 128 ? ex->tex[st][slot] : 0, 0, r->separate, st, &o[k].image, &locked);
            }
            if (locked) vk_texture_unlock();
        } else {
            return 0;
        }
        nd += cnt;
    }
    uint32_t n_sets = info->n_sets ? info->n_sets : 1;
    q->set[0] = q->set[1] = VK_NULL_HANDLE;
    for (uint32_t s = 0, i0 = 0, k0 = 0; s < n_sets && s < 2; s++) {
        uint32_t i1 = i0, k1 = k0;
        while (i1 < info->n_bindings && (n_sets == 1 || info->bindings[i1].set == s))
            k1 += info->bindings[i1].count ? info->bindings[i1].count : 1, i1++;
        if (i1 > i0 && !(s ? info->push1 : info->push)) {
            VkDescriptorSetLayout sl = s ? info->set_layout1 : info->set_layout;
            if (MQ.aset[s] && MQ.aset_layout[s] == sl && MQ.aset_n[s] == k1 - k0 &&
                !memcmp(MQ.aset_d[s], d + k0, (k1 - k0) * sizeof *d)) {
                q->set[s] = MQ.aset[s];
                MO.e_setreuse++;
            } else {
                static VkWriteDescriptorSet w[MAX_BINDINGS];
                VkDescriptorSet set = vkt_set(cb_res(ex), sl, 0, NULL);
                for (uint32_t i = i0, k = k0; i < i1; k += info->bindings[i].count ? info->bindings[i].count : 1, i++)
                    w[i - i0] = mo_write(&info->bindings[i], d + k), w[i - i0].dstSet = set;
                vkUpdateDescriptorSets(vk_ctx()->device, i1 - i0, w, 0, NULL);
                q->set[s] = MQ.aset[s] = set, MQ.aset_layout[s] = sl, MQ.aset_n[s] = k1 - k0;
                memcpy(MQ.aset_d[s], d + k0, (k1 - k0) * sizeof *d);
                MO.e_setw++;
            }
        }
        i0 = i1, k0 = k1;
    }
    q->desc = MQ.ndesc;
    MQ.ndesc += total;
    return 1;
}

// The draw's vertex buffers as bind_vertex_buffers resolves them, into MQ.vb; the previous entry again while the
// ranges and vk_mem_gen are the same (most motion draws in a row are one model's parts).
static uint32_t mo_vertex_buffers(VkExec *ex) {
    uint64_t gen = vk_mem_gen();
    if (!ex->draw->B.cloth && MQ.nvb && MQ.vgen == gen && !memcmp(MQ.vin, ex->vbuf, sizeof MQ.vin)) {
        const MoVb *l = &MQ.vb[MQ.nvb - 1];
        int same = 1;
        if (!vk_pipeline_vertex_input_dynamic())
            for (int b = 0; b < 16 && same; b++) same = l->str[b] == ex->pipe.vstream[b].stride;
        if (same) return (uint32_t)MQ.nvb - 1;
    }
    MQ.vb = mo_grow(MQ.vb, &MQ.cvb, MQ.nvb + 1, sizeof *MQ.vb);
    MoVb *v = &MQ.vb[MQ.nvb];
    for (int b = 0; b < 17; b++) {
        v->b[b] = vkv_nothing.buf, v->o[b] = 0, v->sz[b] = VKV_ZEROS, v->str[b] = b < 16 ? ex->pipe.vstream[b].stride : 0;
        if (b == VK_PIPE_ZERO_BINDING) continue;
        if (ex->draw->B.cloth >> b & 1) {
            v->b[b] = ex->draw->B.vb[b];
            v->o[b] = ex->draw->B.vo[b];
            v->sz[b] = ex->draw->B.vsz[b];
            continue;
        }
        const NVNbufferRange *r = &ex->vbuf[b];
        VkMemSpan sp;
        if (!r->address || !vk_mem_resolve(r->address, 1, &sp)) continue;
        v->sz[b] = r->size && r->size < sp.avail ? r->size : sp.avail;
        VK_MEM_USE(sp, v->sz[b]);
        v->b[b] = sp.buffer, v->o[b] = sp.offset;
        VK_AHEAD_READ(sp, r->address, v->sz[b], VK_MUSE_VB);
    }
    memcpy(MQ.vin, ex->vbuf, sizeof MQ.vin);
    MQ.vgen = ex->draw->B.cloth ? ~gen : gen;
    return (uint32_t)MQ.nvb++;
}

// Records the list into cb (the replay's command buffer, inside the motion pass's rendering), skipping what the draw
// before already set.
static void mo_emit(VkCommandBuffer cb) {
    int dyn_vi = vk_pipeline_vertex_input_dynamic();
    VkPipeline pipe = VK_NULL_HANDLE;
    uint32_t st = UINT32_MAX, vb = UINT32_MAX;
    VkPipelineLayout lay[2] = {0};
    const VkPipeInfo *pinfo[2] = {0};
    int pdesc[2] = {-1, -1};      // the pushed set's descriptors (MQ.desc index) under lay/pinfo, -1 none
    VkDescriptorSet bound[2] = {0};
    const MoDraw *p = NULL;
    for (int n = 0; n < MQ.n; p = &MQ.d[n++]) {
        const MoDraw *q = &MQ.d[n];
        const VkPipeInfo *info = q->info;
        if (q->pipe != pipe) vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, q->pipe), pipe = q->pipe, MO.e_pipe++;
        if (q->st != st) vk_pipeline_set_dynamic(cb, &MQ.st[q->st]), st = q->st, MO.e_dyn++;
        if (!p || memcmp(&q->v, &p->v, sizeof q->v)) vkCmdSetViewportWithCount(cb, 1, &q->v);
        if (!p || memcmp(&q->sc, &p->sc, sizeof q->sc)) vkCmdSetScissorWithCount(cb, 1, &q->sc);
        if (!p || memcmp(q->bias, p->bias, sizeof q->bias)) vkCmdSetDepthBias(cb, q->bias[0], q->bias[1], q->bias[2]);
        uint32_t n_sets = info->n_sets ? info->n_sets : 1;
        const VkDescSlot *d = MQ.desc + q->desc;
        // Under the validation layer, a new layout binds set 1 before set 0 is pushed, as the replay's draws do
        // (bind_descriptors, the comment at set1_first): the layer (SDK 1.4.363) keeps the push set it made for an
        // earlier INDEPENDENT_SETS layout and drops writes to bindings that layout lacks, then reports the motion draw's
        // last-frame banks as missing (VUID-vkCmdDrawIndexed-None-08114, "vp_c20") and faults inside the layer. The bind
        // at set 1 disturbs set 0, so the push below gets a new push set.
        if (n_sets == 2 && lay[0] != info->layout && info->push && !info->push1 && q->set[1] && vk_ctx()->validation) {
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, info->layout, 1, 1, &q->set[1], 0, NULL);
            bound[1] = q->set[1], lay[1] = info->layout, pinfo[1] = info, pdesc[1] = -1, MO.e_sets++;
        }
        for (uint32_t s = 0, i0 = 0, k0 = 0; s < n_sets && s < 2; s++) {
            uint32_t i1 = i0, k1 = k0;
            while (i1 < info->n_bindings && (n_sets == 1 || info->bindings[i1].set == s))
                k1 += info->bindings[i1].count ? info->bindings[i1].count : 1, i1++;
            if (i1 > i0) {
                if (s ? info->push1 : info->push) {
                    // the bindings that differ from the last push of this layout and pipeline (all after another)
                    int same = lay[s] == info->layout && pinfo[s] == info && pdesc[s] >= 0;
                    const VkDescSlot *pd = same ? MQ.desc + pdesc[s] : NULL;
                    VkWriteDescriptorSet w[MAX_BINDINGS];
                    uint32_t nw = 0;
                    for (uint32_t i = i0, k = k0; i < i1; i++) {
                        uint32_t cnt = info->bindings[i].count ? info->bindings[i].count : 1;
                        if (!same || memcmp(d + k, pd + k, cnt * sizeof *d)) w[nw++] = mo_write(&info->bindings[i], d + k);
                        k += cnt;
                    }
                    if (nw) rec_push(vk_pipeline_push_fn(), cb, VK_PIPELINE_BIND_POINT_GRAPHICS, info->layout, s, nw, w);
                    MO.e_push += nw != 0, MO.e_pushw += nw;
                    lay[s] = info->layout, pinfo[s] = info, pdesc[s] = (int)q->desc, bound[s] = VK_NULL_HANDLE;
                } else if (q->set[s] != bound[s] || lay[s] != info->layout) {
                    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, info->layout, s, 1, &q->set[s], 0, NULL);
                    bound[s] = q->set[s], lay[s] = info->layout, pinfo[s] = info, pdesc[s] = -1, MO.e_sets++;
                }
            }
            i0 = i1, k0 = k1;
        }
        if (q->vb != vb) {
            const MoVb *v = &MQ.vb[q->vb];
            vkCmdBindVertexBuffers2(cb, 0, 17, v->b, v->o, v->sz, dyn_vi ? NULL : v->str);
            vb = q->vb, MO.e_vb++;
        }
        if (!p || q->ib != p->ib || q->ib_off != p->ib_off || q->it != p->it) vkCmdBindIndexBuffer(cb, q->ib, q->ib_off, q->it);
        vkCmdDrawIndexed(cb, q->count, q->instances, 0, q->base_vertex, q->base_instance);
        MO.e_draws++;
    }
}

static void mvobj_draw_(VkExec *ex, const p_draw_idx *d, VkBuffer ib, VkDeviceSize ib_off, uint64_t t0);
static void mvobj_draw(VkExec *ex, const p_draw_idx *d, VkBuffer ib, VkDeviceSize ib_off) {
    VkExecDraw *D = ex->draw;
    if (MO.failed || !vk_mvprev_on() || !D->B.st_valid) return;
    static int timed = -1;
    if (timed < 0) timed = rt_knob("MVOBJ_TIMES", "0");   // TOTK_MVOBJ_TIMES=1: the summary's times (the clock reads cost)
    if (ex->chunked) plat_mutex_lock(&mo_lock);
    uint64_t t0 = timed ? kern_now_ns() : 0;
    mvobj_draw_(ex, d, ib, ib_off, t0);
    if (timed) MO.ns_check += kern_now_ns() - t0;
    if (ex->chunked) plat_mutex_unlock(&mo_lock);
}

// TOTK_MVOBJ_BANKS=1 (test): for scene draws, the words of each other uniform bank (c3, c6, c8-c16) that changed
// since the same shader's draw last frame, logged at frame 3000: where the time that moves wind and water lives
static void mvobj_banks(VkExec *ex) {
    VkExecDraw *D = ex->draw;
    static int on = -1;
    if (on < 0) on = rt_knob("MVOBJ_BANKS", "0");
    if (!on || !D->B.st_valid) return;
    uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (frame < 2999 || frame > 3000) return;
    static struct { const GfxShader *vs; int bank; uint64_t frame; float w[64]; int n; } tab[4096];
    static int logged;
    const GfxShaderRes *ur;
    int nu = gfx_shader_resources(D->B.st.vs, GFX_RES_UBO, &ur);
    for (int i = 0; i < nu; i++) {
        int bank = ur[i].slot;
        if (bank < 3 || bank == 4 || bank == 5 || bank == 7 || bank > 16) continue;
        const p_bind_buf *u = &ex->ubo[NVN_STAGE_VS][bank - 3];
        uint32_t n = u->size < 256 ? (uint32_t)u->size / 4 : 64;
        const float *now = n ? (const float *)vk_usnap_bytes(u->addr, n * 4) : NULL;
        if (!now) continue;
        uint32_t k = (uint32_t)(((uintptr_t)D->B.st.vs ^ (uint64_t)bank * 0x9E3779B97F4A7C15ull) * 0xff51afd7ed558ccdull >> 52);
        if (frame == 2999) {
            tab[k].vs = D->B.st.vs, tab[k].bank = bank, tab[k].frame = frame, tab[k].n = (int)n;
            memcpy(tab[k].w, now, n * 4);
        } else if (tab[k].vs == D->B.st.vs && tab[k].bank == bank && tab[k].frame == 2999 && logged < 80) {
            char line[700];
            int o = 0, nd = 0;
            for (int j = 0; j < tab[k].n && j < (int)n && o < 600; j++)
                if (memcmp(&tab[k].w[j], &now[j], 4)) nd++, o += snprintf(line + o, sizeof line - o, " [%d] %g>%g", j, tab[k].w[j], now[j]);
            if (nd) logged++, rt_log("mvbanks: vs %p c%d size %#llx: %d words%s", (const void *)D->B.st.vs, bank,
                                     (unsigned long long)u->size, nd, line);
            tab[k].frame = 0;
        }
    }
}

// 1: old is cur a little changed or the same (every float within 10 %, at least 1.0 and at most 4.0); *changed: not
// the same. The cap: TotK's world positions are in the thousands, and 10 % of them let another object's block a few
// units away pass as this one moved; nothing moves 4 units in a frame.
// relax (mo_relax, for the matrix banks c5 and c7), by how the address rule found the copy. 1, the nearer of two
// neighbours (MVPREV_NEARER): words 0-2 of each row of four (a 3x4 matrix's rotation and scale) may change by up to
// 2.5, as a bone turns by up to 180 degrees between two drawn frames, and word 3 (its translation) keeps the rule above
// with a cap of 16. A galloping horse's legs and a hoverbike rider's head turned 60-120 degrees between frames at 30
// drawn fps (bone entries 0.85 -> -0.16, -0.91 -> 0.99), and the 1.0 floor refused 14 % of the bone lookups: those
// parts kept the camera's motion and frame generation drew them twice. 2, the only neighbour bound last frame
// (MVPREV_SIDE): rotation and scale are not compared and the translation may change by up to 1000, which refuses a
// teleport or another object's block after a spawn. With the nearer rule on these copies too, 12 833 bone and about
// 9 000 place copies were refused in a horse, hoverbike, grass and dive run and every double image came back: bones of
// scaled skeletons pass 2.5 as they turn, and place translations went 30-300 between frames on copies that, taken
// (mvprev_trust), drew nothing wrong.
static int mo_similar(const uint8_t *cur, const uint8_t *old, uint64_t n, int *changed, int relax) {
    *changed = 0;
    if (!memcmp(cur, old, n)) return 1;
    // word by word as integers; float arithmetic only on two normal floats (the blocks hold integers too, and
    // denormal arithmetic took this loop 1.9 million cycles a block)
    const uint32_t *x = (const uint32_t *)cur, *y = (const uint32_t *)old;
    for (uint64_t w = 0; w < n / 4; w++) {
        if (x[w] == y[w]) continue;
        uint32_t ex = x[w] >> 23 & 0xff, ey = y[w] >> 23 & 0xff;
        if (!ex || ex == 0xff || !ey || ey == 0xff) continue;   // not both normal floats: an integer or a tiny value
        float fx, fy;
        memcpy(&fx, &x[w], 4), memcpy(&fy, &y[w], 4);
        float dd = fabsf(fx - fy), tol = 0.1f * fabsf(fy);
        if (relax == 2) {
            if ((w & 3) == 3 && dd > 1000.0f) return 0;
        } else if (relax && (w & 3) != 3) {
            if (dd > 2.5f) return 0;
        } else if (dd > (tol < 1.0f ? 1.0f : tol > (relax ? 16.0f : 4.0f) ? (relax ? 16.0f : 4.0f) : tol)) {
            return 0;
        }
    }
    *changed = 1;
    return 1;
}

// TOTK_MVPREV_RELAX (default 1, read once): how mo_prev_block checks the last-frame copies of the matrix banks, bones
// (c5) and place (c7). A place block is compared on its 3x4 matrix alone (its first 48 bytes): the rest of the 0x100
// block holds other values, one of which went 1 -> 100 -> 1 every frame on many objects and refused their copies as
// another object's, so they kept the camera's motion. The copy is then checked with mo_similar's relaxed rules: the
// only neighbour bound last frame (MVPREV_SIDE) on its translation alone, with a cap that refuses a teleport or
// another object's block after a spawn; the nearer of two (MVPREV_NEARER) on rotation and translation. With frame generation, refused copies were the double image of Link, his
// horse and a hoverbike at 10-20 m/s and Link in tall grass; with every c5 and c7 copy taken (mvprev_trust = a0) they
// were gone, a crowded camp (Lookout Landing) included. 0: the strict check on the whole block, as before; "ab"
// alternates (test with RT_KNOB_ON).
static int mo_relax(void) {
    static int on = -1;
    if (on < 0) on = rt_knob("MVPREV_RELAX", "1");
    return on;
}

// The banks mo_prev_block leaves at this frame's block (TOTK_MVPREV_SKIP, bit n: cn; default c9 and c11, see there).
static uint32_t mo_skip(void) {
    static long skip = -2;
    if (skip == -2) {
        const char *e = cfg_get("TOTK_MVPREV_SKIP");
        skip = e && *e ? strtol(e, NULL, 16) : 1L << 9 | 1L << 11;
    }
    return (uint32_t)skip;
}

// Last frame's copy of a block, accepted when it is this frame's block a little changed (mo_similar,
// which see): a block of another object the address rule found would make motion up. 1 and *out: found (the block itself
// when it is unchanged, *changed 0); 0: none, the draw keeps this frame's block there.
static int mo_prev_block(int index, const p_bind_buf *u, VkDescriptorBufferInfo *out, int *changed) {
    uint64_t max = LIM.ubo_max, n = u->size < max ? u->size : max, pa;
    int how;
    *changed = 0;
    // c9 and c11 keep this frame's block. With the copies the address rule finds for c11 and last frame's c9, the
    // c4 c7 c9 c11 draws (walls, cliffs, arches) got several pixels of motion under a still camera (TOTK_MV_CHECK,
    // those draws alone: 34 % of the picture moving; with c11 kept, 0.8 %). With c11 kept, their c9 still changes every
    // frame while nothing moves (the check's per-draw line: about 120 such draws a frame changed in c9 alone), the
    // object scale the picture shows is 0.6-0.8 of theirs, and with Link stopped against a cliff 40-77 % of the picture
    // got 1-3 px of motion that flipped direction, three times the warp error of the camera's vectors. With c9 kept too,
    // the turning run is as good (object warp error 0.46 of the camera's). Why their copies are wrong is not known.
    // TOTK_MVPREV_SKIP=<hex bank mask> (test) replaces the default a00 (bit n: cn).
    if (mo_skip() >> (index + 3) & 1) return 0;
    uint64_t c0 = __builtin_ia32_rdtsc();
    int found = vk_mvprev_find(index, u->addr, u->size, &pa, &how);
    uint64_t c1 = __builtin_ia32_rdtsc();
    MO.cyc[0] += c1 - c0, MO.ncyc++, MO.big += n;
    if (index >= 0 && index < 14) MO.lk[index][found ? how : MVPREV_NONE]++;
    if (!found) return 0;
    // bound at the same address last frame: not written again, this frame's copy
    if (how == MVPREV_SELF) return vk_usnap_find(pa, n, UINT32_MAX, LIM.ubo_align, out, NULL);
    const uint8_t *old, *cur;   // last frame's from last frame's snapshot (vk_usnap_prev), this frame's
    if (!vk_usnap_prev(pa, n, LIM.ubo_align, out, &old)) return 0;
    if (vk_mvprev_checking()) {   // the neighbour copy the snapshot took before last frame's was kept: the same bytes?
        const uint8_t *nb = vk_usnap_bytes(pa, n);
        if (nb) MO.pv_cmp++, MO.pv_diff += memcmp(nb, old, n) != 0;
    }
    cur = vk_usnap_bytes(u->addr, n);
    uint64_t c2 = __builtin_ia32_rdtsc();
    MO.cyc[1] += c2 - c1;
    if (!cur) return 0;
    static long trust = -2;   // TOTK_MVPREV_TRUST=<hex bank mask> (test): the copy found is taken without the check
    if (trust == -2) {
        const char *e = cfg_get("TOTK_MVPREV_TRUST");
        trust = e && *e ? strtol(e, NULL, 16) : 0;
    }
    if (trust >> (index + 3) & 1) {
        *changed = memcmp(cur, old, n) != 0;
        return 1;
    }
    int matrix = RT_KNOB_ON(mo_relax()) && (index == 2 || index == 4);   // c5 bones, c7 place
    uint64_t cn = matrix && index == 4 && n > 48 ? 48 : n;               // the place: its 3x4 matrix alone
    int r = mo_similar(cur, old, cn, changed, matrix ? (how == MVPREV_SIDE ? 2 : 1) : 0);
    MO.cyc[2] += __builtin_ia32_rdtsc() - c2;
    if (!r && index >= 0 && index < 14) MO.lk[index][4]++;
    return r;
}

// mo_prev_block once per block and list: many draws share their blocks (the scene's c14, a model's c7 and c9 across
// its parts), and the lookup with its comparison was most of the checks' time.
static int mo_prev_cached(int index, const p_bind_buf *u, VkDescriptorBufferInfo *out, int *changed) {
    static struct { uint64_t gen, addr, size; int index, r, changed; VkDescriptorBufferInfo out; } bc[4096];
    static int addr_slot = -1;
    if (addr_slot < 0) addr_slot = vk_mv_addr_slot();
    uint32_t i = addr_slot ? vk_mv_slot(u->addr) & 4095
                           : (uint32_t)((u->addr ^ (uint64_t)index << 56 ^ u->size << 40) * 0x9E3779B97F4A7C15ull >> 52);
    if (bc[i].gen == mo_gen && bc[i].addr == u->addr && bc[i].size == u->size && bc[i].index == index) {
        *out = bc[i].out, *changed = bc[i].changed;
        return bc[i].r;
    }
    int r = mo_prev_block(index, u, out, changed);
    bc[i].gen = mo_gen, bc[i].addr = u->addr, bc[i].size = u->size, bc[i].index = index;
    bc[i].r = r, bc[i].changed = *changed, bc[i].out = *out;
    return r;
}

static void mvobj_draw_(VkExec *ex, const p_draw_idx *d, VkBuffer ib, VkDeviceSize ib_off, uint64_t t0) {
    VkExecDraw *D = ex->draw;
    mvobj_banks(ex);
    const VkExecTarget *z = &ex->depth;
    if (!z->image || z->width < DLAA_SCENE_MIN_W || z->format != VK_FORMAT_D32_SFLOAT || D->B.st.samples > 1 || D->B.st.raster_discard)
        return;
    // solid geometry only, which tests and writes the scene depth: effects, particles and screen quads write none, and
    // drawn again they would put their motion on the surfaces behind them (DLSS takes those from the surface)
    if (!D->B.st.ds.dt || !D->B.st.ds.dw) return;
    // per vertex shader, kept: whether it reads a user bank besides the camera's (c4), so may move on its own; its
    // variant (the translation of the same code and answers) with the banks the position depends on; whether the
    // filters below take it (pass); and the binding indices whose last-frame blocks it looks up (look, bit n: index n =
    // bank n + 3). The memo comes first: most scene draws are not candidates, and the shader's resource list was read for
    // each of them.
    static struct { const GfxShader *of, *vs; uint32_t banks, look; uint8_t reads, pass; } vmemo[4096];
    const GfxShader *of = D->B.st.vs;
    uint32_t vi = (uint32_t)((uintptr_t)of * 0x9E3779B97F4A7C15ull >> 52);
    if (vmemo[vi].of == of && !vmemo[vi].reads) return;
    if (vmemo[vi].of != of) {
        const GfxShaderRes *ur;
        int nu = gfx_shader_resources(of, GFX_RES_UBO, &ur), reads = 0;
        for (int i = 0; i < nu; i++) reads |= ur[i].slot >= 3 && ur[i].slot <= 16 && ur[i].slot != 4;
        if (!reads) {
            vmemo[vi].of = of, vmemo[vi].vs = NULL, vmemo[vi].banks = vmemo[vi].look = 0, vmemo[vi].reads = 0;
            return;
        }
    }
    MO.cand++;
    uint64_t tp = t0 ? kern_now_ns() : 0;
    if (t0) MO.ns_part[0] += tp - t0, MO.n_part[0]++;
    uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (MQ.frame != frame || MQ.fence != ex->fence || MQ.depth_fmt != z->format) mo_begin(ex, frame);
    if (!__atomic_load_n(&LIM.ubo_max, __ATOMIC_ACQUIRE)) limits_init();
    if (vmemo[vi].of != of) {
        int has, pending = 0;
        const GfxShader *v = vks_shader(ex, NVN_STAGE_VS, VKS_LATER, 1, &has, &pending);
        if (!v || pending) {
            MO.building++;
            return;
        }
        GfxShaderIo io[32];
        uint32_t extra = gfx_shader_outputs(v, io) & ~gfx_shader_outputs(of, io);
        uint32_t banks = extra ? gfx_shader_mvprev_banks(v) & 0x1fff8u : 0;
        // a position without the scene camera (c4) has a view of its own (c8 c9 c10 [c13]: its c8 is at a new address
        // every frame, last frame's is never found): drawn again it would get this frame's view and no camera motion
        // (TOTK_MV_CHECK while turning: 6.2 px end-point error against the camera vectors' 1.7)
        static int noc4 = -1;
        if (noc4 < 0) noc4 = rt_knob("MVOBJ_NOC4", "0");   // TOTK_MVOBJ_NOC4=1 (test): drawn again all the same
        // only positions that read an object's own blocks: bones (c5), place (c7) or c6. The rest (terrain and grass:
        // c14 c15 c16, with or without c9) measured no better than the camera's motion (TOTK_MV_CHECK, turning, those
        // draws alone: object warp error 0.112 against the camera's 0.113, the object part 0.4 of what the picture
        // shows) and were half the draws checked and listed. TOTK_MVOBJ_ALL=1 (test) takes them again.
        static int all = -1;
        if (all < 0) all = rt_knob("MVOBJ_ALL", "0");
        int pass = banks & ~(1u << 4) && (banks >> 4 & 1 || noc4) && (all || banks & (1u << 5 | 1u << 6 | 1u << 7));
        uint32_t look = pass ? (banks & ~(1u << 4) & ~mo_skip()) >> 3 : 0;   // binding index = bank - 3
        vmemo[vi].of = of, vmemo[vi].vs = v, vmemo[vi].banks = banks, vmemo[vi].look = look;
        vmemo[vi].reads = 1, vmemo[vi].pass = (uint8_t)pass;
        vk_mvprev_want(look);
    }
    if (!vmemo[vi].pass) {
        MO.no_out++;
        return;
    }
    const GfxShader *vs = vmemo[vi].vs;
    uint32_t banks = vmemo[vi].banks;
    // TOTK_MVOBJ_ONLY=<hex bank mask> (test): only draws whose position reads no bank outside the mask (bit n: cn)
    static long only = -2;
    if (only == -2) {
        const char *e = cfg_get("TOTK_MVOBJ_ONLY");
        only = e && *e ? strtol(e, NULL, 16) : -1;
    }
    if (only >= 0 && banks & ~(uint32_t)only & ~(1u << 4)) return;
    static long exact = -2;   // TOTK_MVOBJ_EXACT=<hex bank mask> (test): only draws with exactly these position banks
    if (exact == -2) {
        const char *e = cfg_get("TOTK_MVOBJ_EXACT");
        exact = e && *e ? strtol(e, NULL, 16) : -1;
    }
    if (exact >= 0 && banks != (uint32_t)exact) return;
    mo_mask_note(banks, D->B.st.vs);
    // last frame's camera and blocks; held still when none of the position's blocks changed (most of the scenery)
    VkDescriptorBufferInfo cam, prevb[17];
    float jit[2];
    if (!vk_dlaa_prev_camera(&cam, jit)) {
        MO.nodata++, MO.why[0]++;
        return;
    }
    // 16 bytes an entry, read for every candidate; the blocks of a moving one are kept apart (memo_b)
    static struct { uint64_t key; uint32_t frame, moving; } memo[8192];
    static struct { VkDescriptorBufferInfo b[17]; uint32_t have; } memo_b[8192];
    uint64_t key = banks;
    for (int b = 3; b <= 16; b++)
        if (banks >> b & 1 && b != 4) key = (key ^ ex->ubo[NVN_STAGE_VS][b - 3].addr) * 0x100000001b3ull;
    // the slot from the address of the object's own block (place, else bones, else c6): vk_mv_slot
    static int addr_slot = -1;
    if (addr_slot < 0) addr_slot = vk_mv_addr_slot();
    const p_bind_buf *vu = ex->ubo[NVN_STAGE_VS];
    uint64_t own = !addr_slot ? 0 : banks >> 7 & 1 ? vu[4].addr : banks >> 5 & 1 ? vu[2].addr : banks >> 6 & 1 ? vu[3].addr : 0;
    uint32_t mi = own ? vk_mv_slot(own) & 8191 : (uint32_t)(key * 0xff51afd7ed558ccdull >> 51);
    uint32_t have = 0;
    if (memo[mi].frame == (uint32_t)frame && memo[mi].key == key) {
        if (!memo[mi].moving) {
            if (t0) MO.ns_still += kern_now_ns() - tp;
            return (void)MO.still++;
        }
        memcpy(prevb, memo_b[mi].b, sizeof prevb), have = memo_b[mi].have;
    } else {
        MO.misses++;
        int moving = 0;
        for (int b = 3; b <= 16; b++) {
            if (!(banks >> b & 1) || b == 4) continue;
            const p_bind_buf *u = &ex->ubo[NVN_STAGE_VS][b - 3];
            int changed;
            if (u->addr && u->size && mo_prev_cached(b - 3, u, &prevb[b], &changed))
                have |= 1u << b, moving |= changed << b;   // the banks whose block changed
        }
        memo[mi].frame = (uint32_t)frame, memo[mi].key = key, memo[mi].moving = (uint32_t)moving;
        if (moving) memcpy(memo_b[mi].b, prevb, sizeof prevb), memo_b[mi].have = have;
        if (!moving) {
            if (t0) MO.ns_still += kern_now_ns() - tp;
            return (void)MO.still++;
        }
    }
    if (t0) MO.ns_part[1] += kern_now_ns() - tp, MO.n_part[1]++, tp = kern_now_ns();
    GfxShaderIo io[32];
    uint32_t extra = gfx_shader_outputs(vs, io) & ~gfx_shader_outputs(D->B.st.vs, io);
    const GfxShaderRes *r;
    if (gfx_shader_resources(vs, GFX_RES_IMG, &r)) {
        MO.storage++;
        return;
    }
    const GfxShader *fs = mo_fs(31 - __builtin_clz(extra));
    if (!fs) {
        MO.no_fs++;
        return;
    }
    VkPipeState ms = D->B.st;
    ms.vs = vs, ms.fs = fs, ms.feedback = 0;
    memset(ms.color_fmt, 0, sizeof ms.color_fmt);
    ms.color_fmt[0] = NVN_FORMAT_RG16F;
    // blending off (blend_en below); the factors stay the game's, valid NVN values
    ms.color.blend_en = 0, ms.color.logic_op = 0;
    ms.chmask.mask = 0x3;   // r and g of target 0
    ms.ms.a2c = 0;
    // the game's own test with its equal case (LESS -> LEQUAL, GREATER -> GEQUAL): the surface the draw left in the
    // scene depth passes, anything nearer hides it (TOTK_MVOBJ_EQUAL=1: EQUAL, for comparison)
    static int eq = -1;
    if (eq < 0) eq = rt_knob("MVOBJ_EQUAL", "0");
    int df = D->B.st.ds.df;
    df = eq ? NVN_DEPTH_FUNC_EQUAL : df == NVN_DEPTH_FUNC_LESS ? NVN_DEPTH_FUNC_LEQUAL
       : df == NVN_DEPTH_FUNC_GREATER ? NVN_DEPTH_FUNC_GEQUAL : df == NVN_DEPTH_FUNC_LEQUAL || df == NVN_DEPTH_FUNC_GEQUAL ? df
       : NVN_DEPTH_FUNC_EQUAL;
    ms.ds.dt = 1, ms.ds.dw = 0, ms.ds.df = (uint64_t)df, ms.ds.st = 0;
    // the pipeline per state, kept: the lookup hashes and locks the whole state
    static struct { VkPipeState st; VkPipeline p; const VkPipeInfo *info; int used; } pmemo[64];
    static int plast = -1;   // the entry of the last draw: a model's parts in a row share the state, no hash then
    uint32_t pi;
    if (plast >= 0 && pmemo[plast].used && !memcmp(&pmemo[plast].st, &ms, sizeof ms)) {
        pi = (uint32_t)plast;
    } else {
        uint64_t ph = 0xcbf29ce484222325ull;
        for (size_t i = 0; i < sizeof ms; i += 8) {
            uint64_t w8;
            memcpy(&w8, (const uint8_t *)&ms + i, sizeof ms - i < 8 ? sizeof ms - i : 8);
            ph = (ph ^ w8) * 0x100000001b3ull;
        }
        pi = (uint32_t)(ph >> 58);
    }
    const VkPipeInfo *info = NULL;
    VkPipeline pipe;
    int pending = 0;
    if (pmemo[pi].used && !memcmp(&pmemo[pi].st, &ms, sizeof ms)) {
        info = pmemo[pi].info;
        pipe = __atomic_load_n(&info->pipeline, __ATOMIC_ACQUIRE);   // its optimised build once swapped in
        if (!pipe) return;
    } else {
        pipe = vk_pipeline_graphics_async(&ms, NULL, &info, &pending, 0);
        if (pending || !pipe || !info) {
            MO.building += pending != 0;
            return;
        }
        pmemo[pi].st = ms, pmemo[pi].p = pipe, pmemo[pi].info = info, pmemo[pi].used = 1;
    }
    plast = (int)pi;
    uint64_t t1 = kern_now_ns();
    if (t0) MO.ns_part[2] += t1 - tp, MO.n_part[2]++;
    if (t0) MO.ns_check -= t1 - t0;   // counted as recording below
    // into the frame's list, past the primary's binding caches (mo_desc); mo_emit records it
    MQ.d = mo_grow(MQ.d, &MQ.cap, MQ.n + 1, sizeof *MQ.d);
    MoDraw *q = &MQ.d[MQ.n];
    float par_in[4] = {(float)z->width, (float)z->height, jit[0], jit[1]};
    if (!MQ.par.buffer || memcmp(par_in, MQ.par_in, sizeof par_in)) {
        VkBuffer pbuf;
        VkDeviceSize poff;
        memcpy(scratch(ex, 16, &pbuf, &poff), par_in, sizeof par_in);
        MQ.par = (VkDescriptorBufferInfo){pbuf, poff, 16};
        memcpy(MQ.par_in, par_in, sizeof par_in);
    }
    memset(mo_ovr, 0, sizeof mo_ovr);
    for (int bk = 3; bk <= 16; bk++)   // last frame's block, or this frame's where none was found
        mo_ovr[NVN_STAGE_VS][bk + 15] = bk == 4 ? cam : have >> bk & 1 ? prevb[bk] : ubo_info(ex, NVN_STAGE_VS, bk);
    mo_ovr[NVN_STAGE_FS][3] = MQ.par;
    mo_ovr_on = 1;
    int bound = mo_desc(ex, info, q);
    mo_ovr_on = 0;
    if (!bound) {
        MO.storage++;
        return;
    }
    q->pipe = pipe, q->info = info;
    if (!MQ.nst || memcmp(&MQ.st[MQ.nst - 1], &ms, sizeof ms)) {
        MQ.st = mo_grow(MQ.st, &MQ.cst, MQ.nst + 1, sizeof *MQ.st);
        MQ.st[MQ.nst++] = ms;
    }
    q->st = (uint32_t)MQ.nst - 1;
    q->v = draw_viewport(ex), q->sc = vk_exec_scissor(ex);
    q->bias[0] = ex->poly_offset.units, q->bias[1] = ex->poly_offset.clamp, q->bias[2] = ex->poly_offset.factor;
    q->vb = mo_vertex_buffers(ex);
    q->ib = ib, q->ib_off = ib_off;
    q->it = d->itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    q->count = (uint32_t)d->count, q->instances = d->instances > 0 ? (uint32_t)d->instances : 1;
    q->base_vertex = d->base_vertex, q->base_instance = (uint32_t)d->base_instance;
    q->cam = ex->ubo[NVN_STAGE_VS][1].addr;
    MQ.n++;
    MO.draws++;
    for (int i = 0; i < 16; i++)   // the frame's draws per position banks and changed banks (vk_mvobj_frame_masks)
        if (!MF[i].n || (MF[i].mask == banks && MF[i].chg == (uint32_t)memo[mi].moving)) {
            MF[i].mask = banks, MF[i].chg = (uint32_t)memo[mi].moving, MF[i].n++;
            break;
        }
    if (t0) MO.ns_rec += kern_now_ns() - t1, MO.n_rec++;
}

int vk_mvobj_execute(VkExec *ex, uint64_t cam, VkImageView mv, VkImageView depth, VkFormat depth_fmt, uint32_t w,
                     uint32_t h) {
    static uint64_t frames;
    if (++frames % 60 == 0)
        rt_log("vk_exec: per-object motion: %.2f ms a frame checking, %.2f ms listing (%.1f us a draw), %.2f ms recording",
               MO.ns_check / 1e6 / (frames ? frames : 1), MO.ns_rec / 1e6 / (frames ? frames : 1),
               MO.n_rec ? MO.ns_rec / 1e3 / MO.n_rec : 0.0, MO.ns_emit / 1e6 / (frames ? frames : 1));
    if (frames % 600 == 0) {
        char l[1400];
        int o = 0;
        for (int i = 0; i < 32 && MM[i].n && o < 1300; i++)
            o += snprintf(l + o, sizeof l - o, " %#x:%llu (u%d s%d t%d)", MM[i].mask, (unsigned long long)MM[i].n, MM[i].ubo,
                          MM[i].ssbo, MM[i].tex);
        if (o) rt_log("vk_exec: per-object motion position banks (bit n: cn) and draws:%s", l);
        o = 0;
        for (int i = 0; i < 14 && o < 1300; i++)
            if (MO.lk[i][0] + MO.lk[i][1] + MO.lk[i][2] + MO.lk[i][3])
                o += snprintf(l + o, sizeof l - o, " c%d %llu/%llu/%llu/%llu/%llu", i + 3, (unsigned long long)MO.lk[i][0],
                              (unsigned long long)MO.lk[i][1], (unsigned long long)MO.lk[i][2],
                              (unsigned long long)MO.lk[i][3], (unsigned long long)MO.lk[i][4]);
        if (o) rt_log("vk_exec: per-object motion last-frame lookups (none/self/side/nearer/refused):%s", l);
        if (MO.pv_cmp)
            rt_log("vk_exec: per-object motion last-frame copies against the neighbour copies: %llu compared, %llu differ",
                   (unsigned long long)MO.pv_cmp, (unsigned long long)MO.pv_diff);
    }
    if (frames % 60 == 0 && MO.ran)
        rt_log("vk_exec: per-object motion recorded a frame: %.0f draws, %.0f pipeline binds, %.0f dynamic states, %.0f "
               "pushes of %.1f bindings, %.0f set binds, %.0f vertex buffer binds; sets written %.0f, reused %.0f",
               (double)MO.e_draws / MO.ran, (double)MO.e_pipe / MO.ran, (double)MO.e_dyn / MO.ran, (double)MO.e_push / MO.ran,
               MO.e_push ? (double)MO.e_pushw / MO.e_push : 0.0, (double)MO.e_sets / MO.ran, (double)MO.e_vb / MO.ran,
               (double)MO.e_setw / MO.ran, (double)MO.e_setreuse / MO.ran);
    if (frames % 60 == 0)
        rt_log("vk_exec: per-object motion checks: filter %.2f ms (%.0f a frame), data %.2f ms (%.0f), variant and "
               "pipeline %.2f ms (%.0f); %.0f objects looked up; still draws %.2f ms", MO.ns_part[0] / 1e6 / frames,
               (double)MO.n_part[0] / frames,
               MO.ns_part[1] / 1e6 / frames, (double)MO.n_part[1] / frames, MO.ns_part[2] / 1e6 / frames,
               (double)MO.n_part[2] / frames, (double)MO.misses / frames, MO.ns_still / 1e6 / frames);
    if (frames % 60 == 0 && MO.ncyc)
        rt_log("vk_exec: per-object motion lookups: %llu cycles finding last frame's, %llu the copies, %llu comparing, "
               "a lookup; %llu bytes a lookup", (unsigned long long)(MO.cyc[0] / MO.ncyc),
               (unsigned long long)(MO.cyc[1] / MO.ncyc), (unsigned long long)(MO.cyc[2] / MO.ncyc),
               (unsigned long long)(MO.big / MO.ncyc));
    if (frames % 60 == 0)
        rt_log("vk_exec: per-object motion: %llu draws read place or bones, %llu of them still, %llu drawn again, %llu without last frame's data, %llu "
               "waiting for a shader or pipeline; %llu frames ran, %llu dropped (no data: camera %llu, bones %llu, place %llu, "
               "bones copy %llu, place copy %llu; uniform alignment %llu; variant without its output %llu, with storage %llu, "
               "no fragment shader %llu; another camera %llu)",
               (unsigned long long)MO.cand, (unsigned long long)MO.still, (unsigned long long)MO.draws, (unsigned long long)MO.nodata,
               (unsigned long long)MO.building,
               (unsigned long long)MO.ran, (unsigned long long)MO.dropped, (unsigned long long)MO.why[0],
               (unsigned long long)MO.why[1], (unsigned long long)MO.why[2], (unsigned long long)MO.why[3],
               (unsigned long long)MO.why[4], (unsigned long long)LIM.ubo_align, (unsigned long long)MO.no_out,
               (unsigned long long)MO.storage, (unsigned long long)MO.no_fs, (unsigned long long)MO.other_cam);
    if (!MQ.n) return 0;
    static int exec = -1;
    if (exec < 0) exec = rt_knob("MVOBJ_EXEC", "1");   // TOTK_MVOBJ_EXEC=0: listed, never recorded (test)
    if (!exec) {
        mo_drop();
        return 0;
    }
    uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (MQ.frame != frame || MQ.fence != ex->fence || MQ.depth_fmt != depth_fmt) {
        mo_drop();
        return 0;
    }
    int fo = 0;
    for (int i = 0; i < 16 && MF[i].n && fo < (int)sizeof fm_last - 40; i++)
        fo += snprintf(fm_last + fo, sizeof fm_last - fo, " %#x/%#x:%u", MF[i].mask, MF[i].chg, MF[i].n);
    if (!fo) fm_last[0] = 0;
    // only draws with the scene camera block (vk_dlaa.c mv_pass's): last frame's camera they get is that block's, and
    // a draw of another view would move by the difference between the two views
    int kept = 0;
    for (int i = 0; i < MQ.n; i++)
        if (MQ.d[i].cam == cam) MQ.d[kept++] = MQ.d[i];
        else MO.other_cam++;
    MQ.n = kept;
    if (!MQ.n) {
        mo_drop();
        return 0;
    }
    uint64_t t0 = kern_now_ns();
    VkCommandBuffer cb = ex->cb;
    VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = mv,
                                    .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                                    .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingAttachmentInfo da = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = depth,
                                    .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                                    .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {w, h}}, .layerCount = 1,
                          .colorAttachmentCount = 1, .pColorAttachments = &ca, .pDepthAttachment = &da};
    vkCmdBeginRendering(cb, &ri);   // through the recorder (vk_rec.h), in order with the draws and the end
    mo_emit(cb);
    vkCmdEndRendering(cb);
    // the draws left their pipeline, descriptors, buffers and dynamic state bound: the next game draw sets everything
    vk_exec_draw_new_cb(ex);
    ex->dirty = VK_EXEC_DIRTY_ALL;
    ex->recorded += MQ.n;
    MQ.n = MQ.nst = MQ.nvb = 0, MQ.ndesc = 0, MQ.frame = 0;
    MO.ran++;
    MO.ns_emit += kern_now_ns() - t0;
    return 1;
}

static void bind_index(VkExec *ex, const void *data, uint64_t bytes, VkIndexType type) {
    VkBuffer b;
    VkDeviceSize o;
    MX_CPY(scratch(ex, bytes, &b, &o), data, bytes);
    vkCmdBindIndexBuffer(ex->cb, b, o, type);
    ex->recorded++;
}

// Hardware ray tracing (vk_hwrt.c) captures the geometry of each draw recorded while its pass is capturing: the
// vertex stage's uniform slots, read once per shader.
static uint32_t hwrt_vs_ubo_mask(const GfxShader *vs) {
    if (!vs) return 0;
    static _Thread_local struct { const GfxShader *vs; uint32_t mask; } memo[1024];
    uint32_t idx = (uint32_t)(((uintptr_t)vs * 0x9E3779B97F4A7C15ull) >> 54) & 1023u;
    if (memo[idx].vs == vs) return memo[idx].mask;
    const GfxShaderRes *ur;
    int nu = gfx_shader_resources(vs, GFX_RES_UBO, &ur);
    uint32_t m = 0;
    for (int i = 0; i < nu; i++)
        if (ur[i].slot >= 0 && ur[i].slot < 32) m |= 1u << ur[i].slot;
    memo[idx].vs = vs;
    memo[idx].mask = m;
    return m;
}

// Phase 10B: the alpha cutout's inputs for the draw about to be recorded: what the pipeline's stages said (vk_rt_shader)
// and the game's sampled view of the fragment stage's material texture. VK_NULL_HANDLE when either is unknown, which
// leaves the draw solid. Called once per draw, only while the HWRT pass is capturing.
static void hwrt_begin(VkExec *ex, int prim, uint32_t count, uint32_t inst) {
    // Outside a capturing pass (every pass with hardware RT off) vk_hwrt_draw_begin ignores the draw, so skip the
    // shader lookup (a mutex and a hash probe, a SPIR-V scan the first time) and the texture lookup that only feed it.
    if (!ex->hwrt_pass_cap) return;
    const GfxShader *vs = ex->draw->B.st.vs, *fs = ex->draw->B.st.fs;
    VkRtPipeInfo rt;
    vk_rt_shader_info(vs, fs, &rt);
    VkImageView av = VK_NULL_HANDLE;
    if (rt.alpha && rt.has_tex && fs) {
        const GfxShaderRes *r;
        int n = gfx_shader_resources(fs, GFX_RES_TEX, &r);
        for (int i = 0; i < n; i++) {
            if (r[i].binding != rt.tex_binding || r[i].slot < 0 || r[i].slot >= 128) continue;
            uint64_t h = ex->tex[NVN_STAGE_FS][r[i].slot];
            if (!h) break;
            int locked = 0;
            VkDescriptorImageInfo o;
            memset(&o, 0, sizeof o);
            // Stage -1: the RT alpha test reads the texture outside the draw, so a fragment-read feedback snapshot
            // (tex_info's NVN_STAGE_FS path) must not redirect or copy it.
            tex_info(ex, &r[i], h, 0, r[i].separate, -1, &o, &locked);
            if (locked) vk_texture_unlock();
            av = o.imageView;
            break;
        }
    }
    // NVN's own alpha test state (nvn_ext.c ColorStateSetAlphaTest): ALWAYS means none.
    int alpha_state = ex->draw->B.st_valid && ex->draw->B.st.color.alpha_func != NVN_ALPHA_FUNC_ALWAYS;
    // A draw that does not both test and write depth is no surface of its own: the sky dome around the camera, a
    // decal's box, a blended overlay. Captured, it stands between every pixel and the sun.
    int solid = ex->draw->B.st.ds.dt && ex->draw->B.st.ds.dw;
    vk_hwrt_draw_begin(ex, prim, count, inst, hwrt_vs_ubo_mask(vs), &rt, av, alpha_state, solid);
}

static void op_draw(VkExec *ex, const p_draw *d) {
    VkExecDraw *D = ex->draw;
    D->c0_binst = (uint32_t)d->base_instance;
    if (d->count <= 0 || !prepare_draw(ex, d->prim, d->count, 0)) return;
    ex->fr.draws++;
    uint32_t inst = d->instances > 0 ? (uint32_t)d->instances : 1, first = (uint32_t)d->first, n = (uint32_t)d->count;
    if (d->prim == NVN_DRAW_PRIMITIVE_QUADS && n >= 4) {   // quads become two triangles each
        uint32_t q = n / 4;
        uint32_t *ix = malloc(sizeof *ix * 6 * q);
        if (!ix) rt_fatal("vk: out of memory");
        for (uint32_t i = 0; i < q; i++) {
            uint32_t v = first + 4 * i, k[6] = {0, 1, 2, 0, 2, 3};
            for (int j = 0; j < 6; j++) ix[6 * i + j] = v + k[j];
        }
        bind_index(ex, ix, sizeof *ix * 6 * q, VK_INDEX_TYPE_UINT32);
        free(ix);
        hwrt_begin(ex, NVN_DRAW_PRIMITIVE_QUADS, n, inst);
        vkCmdDrawIndexed(ex->cb, 6 * q, inst, 0, 0, (uint32_t)d->base_instance);
        vk_hwrt_draw_end(ex);
    } else if (d->prim == NVN_DRAW_PRIMITIVE_LINE_LOOP && n >= 2) {   // a strip that returns to its first vertex
        uint32_t *ix = malloc(sizeof *ix * (n + 1));
        if (!ix) rt_fatal("vk: out of memory");
        for (uint32_t i = 0; i < n; i++) ix[i] = first + i;
        ix[n] = first;
        bind_index(ex, ix, sizeof *ix * (n + 1), VK_INDEX_TYPE_UINT32);
        free(ix);
        vkCmdDrawIndexed(ex->cb, n + 1, inst, 0, 0, (uint32_t)d->base_instance);
    } else {
        hwrt_begin(ex, d->prim, n, inst);
        vkCmdDraw(ex->cb, n, inst, first, (uint32_t)d->base_instance);
        vk_hwrt_draw_end(ex);
    }
    ex->recorded++;
}

// Primitive restart of an indexed draw. NVN restarts strips wherever an index equals the SetPrimitiveRestart value;
// Vulkan restarts only at the all-ones value of the bound index type, and only strips and fans without
// primitiveTopologyListRestart. Byte indices are widened to 16 bits, so their restart value becomes 0xffff
// (op_draw_idx). Without restart the 0xffff entries of TOTK's terrain and cliff strips fetch vertex 65535 + base and
// the triangles around them drop out.
static int restart_for(const VkExec *ex, int prim, int itype) {
    if (!ex->prim_restart.enable) return 0;
    switch (vk_pipeline_topology(prim)) {
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP: case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP: case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN:
    case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY: case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY: break;
    default: return 0;   // lists: a restart index only drops the unfinished primitive
    }
    static const uint32_t all_ones[3] = {0xffu, 0xffffu, 0xffffffffu};
    if (ex->prim_restart.index == all_ones[itype]) return 1;
    warn_once(W_RESTART, "primitive restart index %#x with %d-byte indices is not replayed: strips drawn without restart",
              ex->prim_restart.index, 1 << itype);
    return 0;
}

static void op_draw_idx(VkExec *ex, const p_draw_idx *d) {
    VkExecDraw *D = ex->draw;
    D->c0_binst = (uint32_t)d->base_instance;
    static const uint32_t isize[3] = {1, 2, 4};
    if (d->itype < 0 || d->itype > 2) return warn_once(W_INDEX, "index type %d is unknown: draw skipped", d->itype);
    int restart = restart_for(ex, d->prim, d->itype);
    if (d->count <= 0 || !prepare_draw(ex, d->prim, d->count, restart)) return;
    ex->fr.draws++;
    uint64_t bytes = (uint64_t)d->count * isize[d->itype];
    VkMemSpan sp;
    if (!vk_mem_resolve(d->ibuf, bytes, &sp)) return warn_once(W_INDEX, "index buffer %#llx is not backed: draws with it are skipped", (unsigned long long)d->ibuf);
    if (d->itype == NVN_INDEX_TYPE_UNSIGNED_BYTE) {   // no uint8 index type here: widen (host-readable backing only)
        if (sp.alloc) return warn_once(W_INDEX, "byte indices in device-local memory: draw skipped");
        vk_mem_count(sp.cls, VK_MUSE_CPU_READ, bytes);
        vk_mem_count(VK_MCLS_SCRATCH, VK_MUSE_IB, 2 * bytes);
        uint16_t *ix = malloc(sizeof *ix * (size_t)d->count);
        if (!ix) rt_fatal("vk: out of memory");
        for (int i = 0; i < d->count; i++) {
            uint8_t v = ((const uint8_t *)(uintptr_t)d->ibuf)[i];
            ix[i] = restart && v == 0xff ? 0xffff : v;
        }
        bind_index(ex, ix, sizeof *ix * (size_t)d->count, VK_INDEX_TYPE_UINT16);
        free(ix);
    } else if (sp.offset % isize[d->itype]) {
        return warn_once(W_INDEX, "index buffer %#llx is not aligned to its index size: draw skipped", (unsigned long long)d->ibuf);
    } else {
        VK_MEM_USE(sp, bytes);
        VK_AHEAD_READ(sp, d->ibuf, bytes, VK_MUSE_IB);
        vkCmdBindIndexBuffer(ex->cb, sp.buffer, sp.offset, d->itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
        ex->recorded++;
        vk_mem_count(sp.cls, VK_MUSE_IB, bytes);
        VK_MEM_BOUND(sp);
    }
    uint32_t inst = d->instances > 0 ? (uint32_t)d->instances : 1;
    hwrt_begin(ex, d->prim, (uint32_t)d->count, inst);
    // feedback_split records the draw as ordered runs with barriers between them. With HWRT on, the scene capture's
    // transform feedback is active around the draw, so the draw stays whole there.
    if (vk_hwrt_xfb_enabled() || !feedback_split(ex, d, !sp.alloc)) {
        vkCmdDrawIndexed(ex->cb, (uint32_t)d->count, inst, 0, d->base_vertex, (uint32_t)d->base_instance);
        ex->recorded++;
    }
    vk_hwrt_draw_end(ex);
    if (d->itype != NVN_INDEX_TYPE_UNSIGNED_BYTE) mvobj_draw(ex, d, sp.buffer, sp.offset);
}

// DrawElementsIndirect: the arguments are read by the GPU from the pool buffer (they are often written by an earlier
// dispatch), as nxnative nvn_mtl.m does. The base instance stays out of c0 (0x644): c0 cannot be patched by a transfer
// inside a pass; gl_BaseInstance of the Vulkan draw is the argument's. Byte indices need the count to be widened: skipped.
static void op_draw_idx_ind(VkExec *ex, const p_draw_idx_ind *d) {
    VkExecDraw *D = ex->draw;
    D->c0_binst = 0;
    if (d->itype != NVN_INDEX_TYPE_UNSIGNED_SHORT && d->itype != NVN_INDEX_TYPE_UNSIGNED_INT)
        return warn_once(W_INDEX, "indirect draw with index type %d: skipped", d->itype);
    VkMemSpan ib, ip;
    if (!vk_mem_resolve(d->ind, sizeof(VkDrawIndexedIndirectCommand), &ip) || ip.offset % 4)
        return warn_once(W_INDIRECT, "indirect draw arguments at %#llx are not backed or not aligned: draws skipped", (unsigned long long)d->ind);
    if (!vk_mem_resolve(d->ibuf, 1, &ib) || ib.offset % (d->itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? 2 : 4))
        return warn_once(W_INDEX, "index buffer %#llx is not backed or not aligned: indirect draws skipped", (unsigned long long)d->ibuf);
    if (!prepare_draw(ex, d->prim, 0x7fffffff, restart_for(ex, d->prim, d->itype))) return;
    ex->fr.draws++;
    VK_MEM_USE(ip, sizeof(VkDrawIndexedIndirectCommand));
    VK_MEM_USE(ib, ib.avail);   // the index count is the GPU's: the rest of the pool
    VK_AHEAD_READ(ip, d->ind, sizeof(VkDrawIndexedIndirectCommand), VK_MUSE_IND);
    VK_AHEAD_READ(ib, d->ibuf, ib.avail < 0x10000 ? ib.avail : 0x10000, VK_MUSE_IB);   // the count is the GPU's: 64 KiB
    vkCmdBindIndexBuffer(ex->cb, ib.buffer, ib.offset, d->itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
    hwrt_begin(ex, d->prim, 49152u, 1u);   // the count is the GPU's: the capture's upper bound
    vkCmdDrawIndexedIndirect(ex->cb, ip.buffer, ip.offset, 1, sizeof(VkDrawIndexedIndirectCommand));
    vk_hwrt_draw_end(ex);
    ex->recorded += 2;
    vk_mem_count(ip.cls, VK_MUSE_IND, sizeof(VkDrawIndexedIndirectCommand));
    VK_MEM_BOUND(ip);
    VK_MEM_BOUND(ib);
}

// ---- dispatch and uniform buffer updates

// TOTK_SKIP_CS, TOTK_SKIP_VS, TOTK_SKIP_FS: shaders whose dispatches or draws are left out, named by the id the pass
// marks print ("cs 75be3722f62cb67e", "first vs ... fs ...": the first 8 bytes of the shader's input id, vk_crumbs.c
// shader_id). Each takes up to SKIP_MAX ids of 1 to 16 hex digits, separated by commas or spaces; an id shorter than 16
// digits matches every shader whose id starts with it. When the pass marks put a GPU hang in one dispatch or pass, as
// on Intel GPUs on game 1.2.1 after the startup logo (#1402), this takes that shader's work out: the device survives
// if the shader was the cause, at the cost of whatever the shader would have written. A bisecting tool and a stopgap,
// not a fix. Each list is read once; an unset one costs a dispatch or draw one load and a branch.
#define SKIP_MAX 16
typedef struct {
    struct { unsigned long long id, mask; } e[SKIP_MAX];
    int n;
    uint32_t logged;   // bit i: entry i's first skip was logged
    const char *key, *stage, *what;
} SkipList;
enum { SKIP_CS, SKIP_VS, SKIP_FS, SKIP_N };
static SkipList skips[SKIP_N] = {{.key = "TOTK_SKIP_CS", .stage = "cs", .what = "dispatches of compute shaders"},
                                 {.key = "TOTK_SKIP_VS", .stage = "vs", .what = "draws of vertex shaders"},
                                 {.key = "TOTK_SKIP_FS", .stage = "fs", .what = "draws of fragment shaders"}};
static int skip_draws = -1;   // TOTK_SKIP_VS or TOTK_SKIP_FS names an id; -1: not read yet
static PlatOnce skip_once = PLAT_ONCE_INIT;

static void skip_list_read(SkipList *l) {
    const char *v = cfg_get(l->key);
    if (!v) return;
    for (const char *p = v; *p;) {
        while (*p == ',' || *p == ' ' || *p == '\t') p++;
        if (!*p) break;
        unsigned long long id = 0;
        int digits = 0;
        const char *entry = p;
        for (; *p && *p != ',' && *p != ' ' && *p != '\t'; p++) {
            int c = (unsigned char)*p, h = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                                                                              : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (h < 0 || digits == 16) {   // not an id: skip the rest of this entry
                digits = -1;
                while (*p && *p != ',' && *p != ' ' && *p != '\t') p++;
                break;
            }
            id = id << 4 | (unsigned)h, digits++;
        }
        if (digits <= 0) {
            int len = 0;
            while (entry[len] && entry[len] != ',' && entry[len] != ' ' && entry[len] != '\t') len++;
            rt_log("vk: skip_%s: \"%.*s\" is not 1 to 16 hex digits; ignored", l->stage, len, entry);
            continue;
        }
        if (l->n == SKIP_MAX) {
            rt_log("vk: skip_%s: more than %d ids; the rest are ignored", l->stage, SKIP_MAX);
            break;
        }
        int shift = 4 * (16 - digits);   // 0..60: digits is 1..16
        l->e[l->n].id = id << shift;
        l->e[l->n].mask = ~0ull << shift;
        l->n++;
    }
    for (int i = 0; i < l->n; i++)
        rt_log("vk: skip_%s: %s whose id starts with %0*llx are skipped (%s)", l->stage, l->what,
               16 - __builtin_ctzll(l->e[i].mask) / 4, l->e[i].id >> __builtin_ctzll(l->e[i].mask), l->key);
}

static void skips_read(void *arg) {
    (void)arg;
    for (int i = 0; i < SKIP_N; i++) skip_list_read(&skips[i]);
    __atomic_store_n(&skip_draws, skips[SKIP_VS].n || skips[SKIP_FS].n, __ATOMIC_RELEASE);
}

// 1 when list k names s; logs the first skip of each listed id.
static int skip_match(int k, const GfxShader *s) {
    SkipList *l = &skips[k];
    if (!l->n || !s) return 0;
    const uint8_t *iid = gfx_shader_input_id(s);
    unsigned long long v = 0;
    for (int i = 0; i < 8; i++) v = v << 8 | iid[i];
    for (int i = 0; i < l->n; i++) {
        if ((v & l->e[i].mask) != l->e[i].id) continue;
        if (!(__atomic_fetch_or(&l->logged, 1u << i, __ATOMIC_RELAXED) & 1u << i))
            rt_log("vk: skip_%s: skipped a %s of %s %016llx (%s); later ones are not logged", l->stage,
                   k == SKIP_CS ? "dispatch" : "draw", l->stage, v, l->key);
        return 1;
    }
    return 0;
}

static int cs_skipped(const GfxShader *cs) {
    plat_once(&skip_once, skips_read, NULL);
    return skip_match(SKIP_CS, cs);
}

// prepare_draw: 1 when TOTK_SKIP_VS or TOTK_SKIP_FS names the draw's vertex or fragment shader.
static int draw_skipped(const GfxShader *vs, const GfxShader *fs) {
    int on = __atomic_load_n(&skip_draws, __ATOMIC_ACQUIRE);
    if (__builtin_expect(!on, 1)) return 0;
    if (on < 0) {
        plat_once(&skip_once, skips_read, NULL);
        if (!__atomic_load_n(&skip_draws, __ATOMIC_ACQUIRE)) return 0;
    }
    return skip_match(SKIP_VS, vs) || skip_match(SKIP_FS, fs);
}

static void op_dispatch(VkExec *ex, const p_dispatch *d) {
    VkExecDraw *D = ex->draw;
    if (d->x <= 0 || d->y <= 0 || d->z <= 0) return;
    if (!ex->prog) return warn_once(W_PROGRAM, "a dispatch without a bound program is skipped");
    vk_fx_flush(ex);   // effects planned before this dispatch run first (vk_pass.c)
    cb_res(ex);
    vkv_open();
    int present;
    const GfxShader *cs = vks_shader(ex, NVN_STAGE_CS, VKS_NOW, 0, &present, NULL);   // synchronous: a skipped dispatch changes results
    if (!cs || cs_skipped(cs) || group_off(NULL, cs)) return;
    const VkPipeInfo *info = NULL;
    VkPipeline p = vk_pipeline_compute(cs, &info);
    if (!p || !info) return warn_once(W_PIPELINE, "a compute pipeline could not be created: dispatches with it are skipped");
    vk_exec_barrier(ex);   // ends the pass; earlier writes are visible to the shader
    bind_pipeline(ex, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    D->c0_dim[0] = (uint32_t)d->x, D->c0_dim[1] = (uint32_t)d->y, D->c0_dim[2] = (uint32_t)d->z;
    D->twin_dispatch = 1;
    vkb_dispatch(D->binds, ex, info);
    D->twin_dispatch = 0;
    VkPassMark *m = dispatch_mark(ex, cs, (uint32_t)d->x, (uint32_t)d->y, (uint32_t)d->z);
    vkCmdDispatch(ex->cb, (uint32_t)d->x, (uint32_t)d->y, (uint32_t)d->z);
    vk_pass_mark_end(ex->cb, m);
    ex->recorded++;
    if (vk_dump_armed) vk_dump_dispatch(ex, cs, p, info, d);
}

// DispatchComputeIndirect: vkCmdDispatchIndirect from the pool buffer. The shader reads the group counts from c0 0x200,
// so they are copied there on the GPU, into a c0 range no other dispatch uses, before the dispatch.
static void op_dispatch_ind(VkExec *ex, const p_dispatch_ind *d) {
    VkExecDraw *D = ex->draw;
    if (!ex->prog) return warn_once(W_PROGRAM, "a dispatch without a bound program is skipped");
    VkMemSpan ip;
    if (!vk_mem_resolve(d->ind, sizeof(VkDispatchIndirectCommand), &ip) || ip.offset % 4)
        return warn_once(W_INDIRECT, "indirect dispatch arguments at %#llx are not backed or not aligned: skipped", (unsigned long long)d->ind);
    cb_res(ex);
    vkv_open();
    int present;
    const GfxShader *cs = vks_shader(ex, NVN_STAGE_CS, VKS_NOW, 0, &present, NULL);
    if (!cs || cs_skipped(cs) || group_off(NULL, cs)) return;
    const VkPipeInfo *info = NULL;
    VkPipeline p = vk_pipeline_compute(cs, &info);
    if (!p || !info) return warn_once(W_PIPELINE, "a compute pipeline could not be created: dispatches with it are skipped");
    vk_exec_barrier(ex);
    VK_MEM_USE(ip, sizeof(VkDispatchIndirectCommand));
    VK_AHEAD_READ(ip, d->ind, sizeof(VkDispatchIndirectCommand), VK_MUSE_IND);
    bind_pipeline(ex, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    D->c0_dim[0] = D->c0_dim[1] = D->c0_dim[2] = 0;
    D->B.c0_valid[2] = 0;   // a fresh c0 range: the copy below must not change one an earlier dispatch reads
    D->twin_dispatch = 1;
    vkb_dispatch(D->binds, ex, info);
    D->twin_dispatch = 0;
    if (D->B.c0_valid[2]) {   // the shader binds c0
        VkBufferCopy cp = {ip.offset, D->B.c0_off[2] + 0x200, sizeof(VkDispatchIndirectCommand)};
        vkCmdCopyBuffer(ex->cb, ip.buffer, D->B.c0_buf[2], 1, &cp);
        ex->recorded++;
        vk_exec_barrier(ex);
        D->B.c0_valid[2] = 0;   // the range no longer holds B.c0[2]
    }
    VkPassMark *m = dispatch_mark(ex, cs, 0, 0, 0);
    vkCmdDispatchIndirect(ex->cb, ip.buffer, ip.offset);
    vk_pass_mark_end(ex->cb, m);
    ex->recorded++;
    vk_mem_count(ip.cls, VK_MUSE_IND, sizeof(VkDispatchIndirectCommand));
    VK_MEM_BOUND(ip);
    if (vk_dump_armed) vk_dump_dispatch(ex, cs, p, info, &(p_dispatch){0, 0, 0, d->caller});
}

// ---- uniform updates that stay in their pass (TOTK_UB_OVERLAY)
// The game rewrites small uniform blocks between draws. A buffer copy at that point needs a barrier, and a barrier ends
// the pass, some 200 times in a field submission. So the new bytes go into scratch memory only: draws recorded later
// bind them there (ub_bind), draws recorded earlier still read the old ones, and the copies into the real buffers are
// recorded together in front of the next full barrier (vk_exec_ub_flush, from vk_exec.c barrier_to). Every GPU reader of
// the real buffer comes behind such a barrier. With TOTK_UB_OVERLAY_OUT, updates between passes go the same way.
//
// Other GPU writes to the same bytes are only in order with command buffer copies, so an update over them is copied at
// once (ubo_fits), and a shader that writes a range with copies pending gets those first (ub_written).
static int ub_overlay_on(void) {
    if (OV.mode < 0) OV.mode = rt_knob("UB_OVERLAY", "1");
    return RT_KNOB_ON(OV.mode);
}

static int ub_overlay_out(void) {
    static int mode = -1;
    if (mode < 0) mode = rt_knob("UB_OVERLAY_OUT", "1");
    return RT_KNOB_ON(mode);
}

static void ub_submission(const VkExec *ex) {
    if (OV.fence == ex->fence) return;
    if (OV.u.npending)   // cannot happen: a submission ends with a full barrier
        rt_log("vk: submission %llu ended with %u uniform updates not copied", (unsigned long long)OV.fence, OV.u.npending);
    OV.fence = ex->fence;
    ubo_reset(&OV.u);
}

// A GPU write of another kind into [addr, addr+n): a transfer (vk_exec_xfer.c) or a storage binding.
void vk_exec_ub_foreign(VkExec *ex, uint64_t addr, uint64_t n) {
    if (OV.mode <= 0 || !n || ex->chunked) return;
    ub_submission(ex);
    ubo_foreign(&OV.u, addr, addr + n);
}

int vk_exec_ub_pending(const VkExec *ex) { return OV.fence == ex->fence && OV.u.npending; }

static void ub_barrier(VkExec *ex, VkPipelineStageFlags2 from, VkAccessFlags2 access) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = from, .srcAccessMask = access,
                           .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(ex->cb, &di);
    ex->recorded++;
}

static void ub_copy(void *ctx, void *src, uint64_t src_off, void *dst, uint64_t dst_off, uint64_t size) {
    VkExec *ex = ctx;
    VkBufferCopy cp = {src_off, dst_off, size};
    vkCmdCopyBuffer(ex->cb, (VkBuffer)src, (VkBuffer)dst, 1, &cp);
    ex->recorded++;
}

// The pending copies, behind a barrier against the draws that read the old bytes. They never overlap, so they need none
// between them. The caller's full barrier follows and makes the bytes visible.
void vk_exec_ub_flush(VkExec *ex) {
    if (!vk_exec_ub_pending(ex)) return;
    ub_barrier(ex, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    OV.c.copies += ubo_flush(&OV.u, ub_copy, ex);
    OV.c.flushes++;
}

// Merged copies already made, to bind again (TOTK_UB_REUSE). The translator declares every block as 64 KiB, so a binding
// around a small update needs a copy that large, and most repeat the one before: the other stage of a draw, or the
// next draws. A copy holds the same bytes as long as these stay: its scratch memory (cbres), the newest update in the
// range, where the rest came from (from, the snapshot's and the memory map's generation), and the list of updates.
#define UB_MERGED 256   // by the top 8 bits of a hash
static struct { uint64_t cbres, addr, n, serial, snap, map; int from; VkBuffer buf; VkDeviceSize off; } ub_merged[UB_MERGED];

static int ub_reuse_on(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = cfg_get("TOTK_UB_REUSE");
        on = !e || strcmp(e, "0") != 0;
    }
    return on;
}

// Where a binding of [addr, addr+n) finds its bytes if this submission has newer ones than the real buffer: 1 and *out
// set, else 0.
static int ub_bind(VkExec *ex, uint64_t addr, uint64_t n, uint64_t align, VkDescriptorBufferInfo *out) {
    if (OV.mode <= 0 || OV.fence != ex->fence) return 0;
    uint64_t serial, at;
    void *src;
    UboHit hit = ubo_lookup(&OV.u, addr, addr + n, align, &serial, &src, &at);
    if (hit == UBO_MISS) return 0;
    OV.c.binds++;
    if (hit == UBO_DIRECT) {
        *out = (VkDescriptorBufferInfo){(VkBuffer)src, at, n};
        return 1;
    }
    // The bytes as of the submit call, then this submission's updates in order. What a copy or a shader of this
    // submission wrote is in neither (mixed).
    VkExecDraw *D = ex->draw;
    OV.c.merged++;
    if (ubo_foreign_hits(&OV.u, addr, addr + n)) OV.c.mixed++;
    VkMemSpan sp;
    const uint8_t *snap = vk_usnap_bytes(addr, n);
    int from = snap ? 0 : vk_mem_resolve(addr, n, &sp) ? 1 : 2;
    int keep = ub_reuse_on() && D->UPD.fence == ex->fence && D->UPD.n <= UPD_N;   // more updates than UPD holds: never again
    typeof(ub_merged[0]) want = {vkt_serial(cb_res(ex)), addr, n, serial, vk_usnap_gen(), vk_mem_gen(), from, 0, 0};
    typeof(ub_merged[0]) *m = &ub_merged[(uint32_t)((addr >> 4) + n) * 0x9E3779B1u >> 24];
    if (keep && m->cbres == want.cbres && m->addr == addr && m->n == n && m->serial == serial && m->snap == want.snap &&
        m->map == want.map && m->from == from) {
        OV.c.reused++;
        *out = (VkDescriptorBufferInfo){m->buf, m->off, n};
        return 1;
    }
    uint8_t *to = scratch(ex, n, &want.buf, &want.off);
    if (from == 2) memset(to, 0, n);
    else MX_CPY(to, snap ? snap : (const void *)(uintptr_t)addr, n);
    upd_apply(ex, addr, to, n);
    if (keep) *m = want;
    else D->short_lived = 1;
    *out = (VkDescriptorBufferInfo){want.buf, want.off, n};
    return 1;
}

// In front of a binding the shader writes: its writes have to land behind the updates that came before it.
static void ub_written(VkExec *ex, uint64_t addr, uint64_t n) {
    if (OV.mode <= 0 || OV.fence != ex->fence || !ubo_pending_hits(&OV.u, addr, addr + n)) return;
    int in_pass = ex->in_pass;
    vk_exec_barrier(ex);   // ends the pass and records the pending copies first (vk_exec_ub_flush)
    if (in_pass) vk_exec_pass_begin(ex);
    OV.c.early++;
}

static void op_update_ub(VkExec *ex, const p_update_ub *u) {
    if (!u->size) return;
    uint64_t lo = u->dst, hi = lo + u->size;
    VkMemSpan sp;
    if (!vk_mem_resolve(lo, u->size, &sp)) return warn_once(W_UB, "UpdateUniformBuffer to %#llx is not backed: dropped", (unsigned long long)lo);
    cb_res(ex);
    int overlay = 0;
    if (!ex->chunked && ub_overlay_on()) {
        ub_submission(ex);
        OV.c.updates++;
        overlay = (ex->in_pass || ub_overlay_out()) && ubo_fits(&OV.u, lo, hi);
        if (overlay) OV.c.kept++, OV.c.kept_out += !ex->in_pass;
        else {
            if (ex->in_pass) OV.c.in_pass++;
            else OV.c.out_pass++;
            ubo_retire(&OV.u, lo, hi);
        }
    }
    if (!overlay) vk_exec_barrier(ex);   // the draws before are done with the old bytes, pending copies are recorded
    VkBuffer b;
    VkDeviceSize o;
    uint8_t *bytes = scratch(ex, u->size, &b, &o);
    MX_CPY(bytes, u->data, u->size);
    VK_MEM_PICK(sp, u->size);
    VK_AHEAD_READ(sp, lo, u->size, VK_MUSE_GPU_WRITE);
    if (overlay) ubo_put(&OV.u, lo, hi, (void *)b, o, (void *)sp.buffer, sp.offset);
    else ub_copy(ex, (void *)b, o, (void *)sp.buffer, sp.offset, u->size);
    vk_mem_gpu_wrote(&sp, u->size);
    if (!ex->chunked) vk_usnap_drop(lo, u->size);   // in a chunk the scan has dropped it already
    vk_mem_count(sp.cls, VK_MUSE_GPU_WRITE, u->size);
    vkt_written(cb_res(ex), lo, u->size);
    upd_note(ex, u);
}

// TOTK_TRACE=perf, every 600 submissions: what one submission did on average.
void vk_exec_ub_perf(void) {
    static unsigned subs, dsubs;
    if (DD.mode >= 0 && ++dsubs % 600 == 0 && DD.calls) {
        rt_log("perf: dynamic state per submission: %.1f calls, %.1f commands (a full set counts 1), %.1f calls with "
               "nothing changed%s", DD.calls / 600.0, DD.cmds / 600.0, DD.empty / 600.0,
               DD.mode == 2 ? " (TOTK_DYN_DELTA=ab)" : DD.mode ? "" : " (TOTK_DYN_DELTA=0)");
        DD.calls = DD.cmds = DD.empty = 0;
    }
    if (OV.mode <= 0 || ++subs % 600) return;
    const double k = 1 / 600.0;
    rt_log("perf: uniform updates per submission %.1f: %.1f kept out of the way (%.1f of them between passes), %.1f copied "
           "at once in a pass, %.1f outside one; %.1f copies in %.2f flushes, %.2f flushes early for a storage write; "
           "bindings of updated bytes %.1f, %.1f of them merged (%.1f an earlier copy again, %.1f over other GPU writes)",
           OV.c.updates * k, OV.c.kept * k, OV.c.kept_out * k, OV.c.in_pass * k, OV.c.out_pass * k, OV.c.copies * k,
           OV.c.flushes * k, OV.c.early * k, OV.c.binds * k, OV.c.merged * k, OV.c.reused * k, OV.c.mixed * k);
    memset(&OV.c, 0, sizeof OV.c);
}

// ---- bind ops

// Writes the handles of b into dst; returns the slots whose handle changed (bit i: slot b->first + i).
static uint32_t bind_handles(uint64_t *dst, int cap, const p_bind_handles *b) {
    if (b->stage < 0 || b->stage >= 6 || b->first < 0 || b->n < 0 || b->n > 32 || b->first + b->n > cap) {
        warn_once(W_BIND, "a bind of %d handles at %d of stage %d is out of range: ignored", b->n, b->first, b->stage);
        return 0;
    }
    uint32_t chg = 0;
    for (int i = 0; i < b->n; i++)
        if (dst[b->first + i] != b->h[i]) dst[b->first + i] = b->h[i], chg |= 1u << i;
    return chg;
}

// Writes n bytes at dst; 1 when they differ from what they replace.
static int put_changed(void *dst, const void *src, size_t n) {
    if (!memcmp(dst, src, n)) return 0;
    memcpy(dst, src, n);
    return 1;
}

// A write of n bytes of ex->pipe; one that changes them bumps ex->pipe_gen, so a state object bound again with the same
// values leaves the draws after it on the generation's fast path.
static void pipe_put(VkExec *ex, void *dst, const void *src, size_t n) {
    if (put_changed(dst, src, n)) ex->pipe_gen++;
}

// pipe_put of a field the pipeline key may leave out: dyn 1 says this write changes nothing gkey_fill reads
// (VkExec.pipe_dyn).
static void pipe_put_dyn(VkExec *ex, void *dst, const void *src, size_t n, int dyn) {
    if (put_changed(dst, src, n)) ex->pipe_gen++, ex->pipe_dyn += (uint64_t)dyn;
}

// The changed handle slots chg of a bind at first into a 128-bit dirty mask.
static void dirty_slots(uint64_t m[2], int first, uint32_t chg) {
    if (!chg) return;
    uint64_t c = (uint64_t)chg;
    if (first < 64) m[0] |= c << first, m[1] |= first ? c >> (64 - first) : 0;
    else m[1] |= c << (first - 64);
}

// The bind ops: writes into ex alone, so the state scan (vk_exec.c) applies them too. Each op marks in ex->dirt the slots whose bytes it changed and bumps ex->pipe_gen when it changed pipe
// (TOTK_BIND_INC); a rebind of the same values marks nothing.
void vk_exec_bind(VkExec *ex, uint32_t op, const void *payload) {
    switch (op) {
    case OP_BIND_PROGRAM: {
        const p_bind_program *b = payload;
        if (ex->prog != b->prog || ex->prog_stages != b->stages || ex->prog_serial != b->serial)
            ex->dirt.prog = 1;
        ex->prog = b->prog, ex->prog_stages = b->stages, ex->prog_serial = b->serial;
        memcpy(ex->prog_st, b->st, sizeof ex->prog_st);
        break;
    }
    case OP_BIND_STATE: {
        const p_bind_state *b = payload;
        blend_st bs;
        switch (b->kind) {
        case 0:
            memcpy(&bs, b->bytes, sizeof bs);
            if (bs.target < 8) pipe_put(ex, &ex->pipe.blend[bs.target], &bs, sizeof bs);
            break;
        case 1: pipe_put(ex, &ex->pipe.color, b->bytes, sizeof ex->pipe.color); break;
        case 2: pipe_put(ex, &ex->pipe.chmask, b->bytes, sizeof ex->pipe.chmask); break;
        case 3: pipe_put(ex, &ex->pipe.ms, b->bytes, sizeof ex->pipe.ms); break;
        case 4: {
            poly_st p;
            memcpy(&p, b->bytes, sizeof p);
            pipe_put_dyn(ex, &ex->pipe.poly, &p, sizeof p, p.mode == ex->pipe.poly.mode);
            break;
        }
        case 5: pipe_put_dyn(ex, &ex->pipe.ds, b->bytes, sizeof ex->pipe.ds, 1); break;
        case 6: memcpy(&ex->point_size, b->bytes, sizeof ex->point_size); break;   // a support input: compared per draw
        }
        break;
    }
    case OP_BIND_VATTR: {
        const p_bind_vattr *b = payload;
        if (b->first < 0 || b->n < 0 || b->first + b->n > 16) break;
        uint32_t v[16] = {0};   // MNG: the new list replaces the old one
        MX_CPY(&v[b->first], b->st, sizeof(uint32_t) * (size_t)b->n);
        if (put_changed(ex->pipe.vattr, v, sizeof v)) ex->pipe_gen++, ex->ans_ok &= (uint8_t)~1u;
        break;
    }
    case OP_BIND_VSTREAM: {
        const p_bind_vstream *b = payload;
        if (b->first < 0 || b->n < 0 || b->first + b->n > 16) break;
        vs_st v[16];
        memset(v, 0, sizeof v);
        MX_CPY(&v[b->first], b->st, sizeof(vs_st) * (size_t)b->n);
        pipe_put(ex, ex->pipe.vstream, v, sizeof v);
        break;
    }
    case OP_BIND_VBUF: {
        const p_bind_vbuf *b = payload;
        if (b->first < 0 || b->n < 0 || b->first + b->n > 16) break;
        for (int i = 0; i < b->n; i++)
            if (put_changed(&ex->vbuf[b->first + i], &b->r[i], sizeof(NVNbufferRange))) ex->dirt.vbuf |= 1u << (b->first + i);
        break;
    }
    case OP_BIND_UBO: {
        const p_bind_buf *b = payload;
        if (b->stage >= 0 && b->stage < 6 && b->index >= 0 && b->index < 18 &&
            put_changed(&ex->ubo[b->stage][b->index], b, sizeof *b))
            ex->dirt.ubo[b->stage] |= 1u << b->index;
        break;
    }
    case OP_BIND_SSBO: {
        const p_bind_buf *b = payload;
        if (b->stage >= 0 && b->stage < 6 && b->index >= 0 && b->index < 16 &&
            put_changed(&ex->ssbo[b->stage][b->index], b, sizeof *b))
            ex->dirt.ssbo[b->stage] |= 1u << b->index;
        break;
    }
    case OP_BIND_TEX: {
        const p_bind_handles *b = payload;
        uint32_t chg = bind_handles(b->stage >= 0 && b->stage < 6 ? ex->tex[b->stage] : NULL, 128, b);
        if (chg) {
            dirty_slots(ex->dirt.tex[b->stage], b->first, chg);
            ex->tex_serial++;
            if (b->stage == NVN_STAGE_FS) ex->fs_tex_serial++;
        }
        break;
    }
    case OP_BIND_SAMP: {   // not read by the bind path: a texture handle carries its sampler id (h >> 20)
        const p_bind_handles *b = payload;
        bind_handles(b->stage >= 0 && b->stage < 6 ? ex->samp[b->stage] : NULL, 128, b);
        break;
    }
    case OP_BIND_IMG: {
        const p_bind_handles *b = payload;
        uint32_t chg = bind_handles(b->stage >= 0 && b->stage < 6 ? ex->img[b->stage] : NULL, 32, b);
        if (chg) ex->dirt.img[b->stage] |= chg << b->first, ex->tex_serial++;
        break;
    }
    default: rt_fatal("vk: op %s is not a bind op", nvn_op_name(op));
    }
}

void vk_exec_op_draw(VkExec *ex, uint32_t op, const void *payload) {
    if (!ex->draw) draw_new(ex);
    switch (op) {
    case OP_BIND_PROGRAM: case OP_BIND_STATE: case OP_BIND_VATTR: case OP_BIND_VSTREAM: case OP_BIND_VBUF:
    case OP_BIND_UBO: case OP_BIND_SSBO: case OP_BIND_TEX: case OP_BIND_SAMP: case OP_BIND_IMG:
        if (op == OP_BIND_UBO && !ex->chunked) ub_cursor(ex, payload);   // TOTK_USNAP_BINDS
        vk_exec_bind(ex, op, payload);
        break;
    case OP_UPDATE_UB: op_update_ub(ex, payload); break;
    case OP_DRAW: op_draw(ex, payload); break;
    case OP_DRAW_IDX: op_draw_idx(ex, payload); break;
    case OP_DISPATCH: op_dispatch(ex, payload); break;
    case OP_DRAW_IDX_IND: op_draw_idx_ind(ex, payload); break;
    case OP_DISPATCH_IND: op_dispatch_ind(ex, payload); break;
    default: rt_fatal("vk: op %s is not a draw op", nvn_op_name(op));
    }
}

// The last executed list's draws as " <position banks>/<changed banks>:<draws>" (bit n: cn), for TOTK_MV_CHECK's lines.
const char *vk_mvobj_frame_masks(void) { return fm_last; }
