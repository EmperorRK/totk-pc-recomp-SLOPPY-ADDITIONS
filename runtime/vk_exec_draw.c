// The draws and dispatches of the replay. Most of a draw is made elsewhere: its shaders are vk_shader_sel.c's, the pipeline
// and dynamic state vk_drawstate.c's, the descriptors vk_binds.c's (from vk_bufdesc.c, vk_texdesc.c and support_block.c),
// vertex streams vk_streams.c's, targets it samples feedback.c's, our effects' part in it vk_pass.c's, its motion
// object_motion.c's. This file puts them in order, and decides what becomes of a draw whose shaders or pipeline are not
// there yet.
//
// Nothing here is shared between the threads of a chunked replay unless it says so: each has a VkExecDraw.
//
// Order of the ops, slots and program stages: as MacNativeGames has them (games/totk/third_party/d2r_gfx/gfx/nvn/nvn_mtl.m
// @ b75be8cf, MIT, Copyright (c) 2026 jhaizhou).
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_core.h"
#include "feedback.h"
#include "garments.h"
#include "host.h"
#include "nvn_api.h"
#include "object_motion.h"
#include "shader_groups.h"
#include "support_block.h"
#include "vk.h"
#include "vk_binds.h"
#include "vk_bufdesc.h"
#include "vk_color_grade.h"
#include "vk_dlaa.h"
#include "vk_drawstate.h"
#include "vk_exec_int.h"
#include "vk_hwrt.h"
#include "vk_itempick.h"
#include "vk_matlayer.h"
#include "vk_pass.h"
#include "vk_passreads.h"
#include "vk_rt_mat.h"
#include "vk_rt_shader.h"
#include "vk_scene.h"
#include "vk_shader_sel.h"
#include "vk_skip.h"
#include "vk_streams.h"
#include "vk_texdesc.h"
#include "vk_transient.h"
#include "vk_twin.h"
#include "vk_uboverlay.h"
#include "vk_ubupdate.h"
#include "vk_views.h"

// Each place that says something says it once
#define SAY_ONCE(what, ...) ({ \
    static int said; \
    if (!__atomic_exchange_n(&said, 1, __ATOMIC_RELAXED)) rt_log("vk: " what " (logged once)", ##__VA_ARGS__); \
})

static int bind_inc_mode(void);

// What one recording context keeps from draw to draw.
typedef struct VkExecDraw {
    VkBinds *binds;
    VkDrawState *state;
    VkStreams *streams;
    VktdTable *textures;
    VkbfTable *buffers;
    VkSupport *support;
    VkprReads *reads;
    FbSplits *splits;
    VkTransient *transient;             // of the submission with this fence
    uint64_t fence;
    struct { int ok; uint64_t epoch; VkbStamps s; } stamps;     // read_stamps
    // Of the draw or dispatch being bound
    uint32_t base_instance;
    uint64_t dispatch;                  // its number, 0 for a draw
    FbDraw loop;
    uint64_t wait_frame, wait_left_ns;  // what find_pipeline may still wait in this frame
} VkExecDraw;

static const VkbOps bind_ops;
static VkbCounts bind_counts;           // of the context that records whole submissions

static void draw_new(VkExec *ex) {
    VkExecDraw *D = calloc(1, sizeof *D);
    if (!D) rt_fatal("vk: out of memory (replay context)");
    int keep = bind_inc_mode();
    *D = (VkExecDraw){.binds = vkb_new(&bind_ops), .state = vkd_new(keep), .streams = vst_new(keep), .reads = vkpr_new(keep),
                      .textures = vktd_new(), .buffers = vkbf_new(), .support = sup_new()};
    ex->draw = D;
}

// The command buffer has nothing of what was recorded so far.
static void forget_recorded(VkExecDraw *D) {
    vkb_forget(D->binds), vkd_forget(D->state), vst_forget(D->streams), vkbf_forget(D->buffers), sup_forget(D->support);
}

void vk_exec_draw_new_cb(VkExec *ex) {
    vk_exec_dirty_all(ex);
    if (ex->draw) forget_recorded(ex->draw);
}

VkTransient *vk_exec_transient(VkExec *ex) {
    VkExecDraw *D = ex->draw;
    if (!D->transient || D->fence != ex->fence) {
        D->transient = vkt_open(ex->fence), D->fence = ex->fence;       // the one before may be gone already
        forget_recorded(D);
    }
    return D->transient;
}

void vk_exec_draw_shaders(const VkExec *ex, const GfxShader **vs, const GfxShader **fs) {
    const VkPipeState *s = ex->draw ? vkd_recorded(ex->draw->state) : NULL;
    *vs = s ? s->vs : NULL, *fs = s ? s->fs : NULL;
}

const GfxShader *vk_exec_draw_scan_fs(const VkExec *s) {
    const GfxShader *fs = NULL;
    return s->prog && vks_known(s->prog_serial, NVN_STAGE_FS, &fs) ? fs : NULL;
}

int vk_exec_draw_samples(VkExec *ex, const GfxShader *fs, const VkTexImage *img) {
    const GfxShaderRes *r;
    int found = 0, n = fs && img ? gfx_shader_resources(fs, GFX_RES_TEX, &r) : 0;
    if (!n) return 0;
    vk_texture_lock();
    for (const GfxShaderRes *end = r + n; r < end && !found; r++) {
        int first = r->slot, last = first + (r->count ? r->count : 1);
        if (r->separate || first < 0) continue;
        for (int slot = first; slot < last && slot < 128 && !found; slot++) {
            uint64_t handle = ex->tex[NVN_STAGE_FS][slot];
            found = handle && vk_texture_by_id_locked((int)(handle & 0xfffff), NULL, NULL) == img;
        }
    }
    vk_texture_unlock();
    return found;
}

// After each submission or chunk
void vk_exec_draw_flush(VkExec *ex) {
    if (!ex->draw) return;
    vkbf_flush_counts(ex->draw->buffers);
    if (ex->chunked) return;
    VkbCounts c = vkb_take_counts(ex->draw->binds);
    uint64_t *to = (uint64_t *)&bind_counts, *from = (uint64_t *)&c;
    for (size_t i = 0; i < sizeof c / sizeof *to; i++) to[i] += from[i];
}

static void forget_pipelines(VkExec *ex) {
    if (!ex->draw) return;
    vkb_forget_pipelines(ex->draw->binds), vkd_forget_pipelines(ex->draw->state);
    feedback_forget_splits(&ex->draw->splits);
}

// The probes end a device with this. The game does not: its process ends.
void vk_exec_draw_shutdown(void) {
    vk_exec_contexts(forget_pipelines);
    omv_forget_pipelines();
    feedback_copies_release(vk_ctx());
    vktw_shutdown(), vkt_shutdown(), vk_usnap_shutdown(), vkv_shutdown();
}

// ---- once a submission

static int fetch_ahead;                 // TOTK_DRAWREST: what the texture table holds of a draw is asked of the memory early

// TOTK_TRACE=perf, every 60 frames: how often textures were looked up and descriptors made
static void perf_lines(void) {
    static uint64_t last;
    uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (!(rt_trace & RT_TRACE_PERF) || (last && frame / 60 <= last / 60)) return;
    double frames = (double)(frame - last);
    int first = !last;
    last = frame;
    if (first) return;
    vktd_perf_line(frame, frames);
    VkbCounts c = bind_counts;
    memset(&bind_counts, 0, sizeof bind_counts);
    rt_log("perf: frame %llu: descriptors a frame: %.1f draws, %.1f of them left as they were; %.1f read, %.1f made, %.2f "
           "second looks; %.1f pushes, %.1f sets; check: %llu compared, %llu wrong", (unsigned long long)frame, (double)c.draws / frames,
           (double)c.unchanged / frames, (double)c.read / frames, (double)c.made / frames, (double)c.again / frames, (double)c.pushes / frames,
           (double)c.sets / frames, (unsigned long long)c.checked, (unsigned long long)c.wrong);
}

// These two can be compared with each other in one run ("ab"), so they are asked anew each time.
static int now_on(int *mode, const char *name, const char *otherwise) {
    if (*mode < 0) *mode = rt_knob(name, otherwise);
    return RT_KNOB_ON(*mode);
}

void vk_exec_draw_begin(void) {
    static int cut = -1, rest = -1;
    perf_lines();
    __atomic_store_n(&vk_mem_counting, !now_on(&cut, "DRAWCUT", "1"), __ATOMIC_RELAXED);
    __atomic_store_n(&fetch_ahead, now_on(&rest, "DRAWREST", "0"), __ATOMIC_RELAXED);
}

// ---- what vk_binds.c asks

// What the bound state makes of one descriptor.
static int bind_make(VkExec *ex, const VkbItem *it, VkDescSlot *out) {
    VkExecDraw *D = ex->draw;
    int st = it->stage;
    int lasting = 1;
    switch (it->kind) {
    case VKB_SUPPORT: out->buffer = sup_block(D->support, ex); break;
    case VKB_STORAGE: out->buffer = vkbf_storage(D->buffers, ex, st, it->res, it->res->flags & 1, &lasting); break;
    case VKB_TEXELS: out->view = vkv_nothing.view; break;   // buffer textures are not replayed yet
    case VKB_TEXTURE: case VKB_IMAGE: {
        int image = it->kind == VKB_IMAGE;
        uint64_t h = it->when == VKB_FIXED || it->slot < 0 || it->slot >= (image ? 32 : 128) ? 0 : image ? ex->img[st][it->slot] : ex->tex[st][it->slot];
        VkDescriptorImageInfo info = {0};
        vktd_make(D->textures, ex, &(VktdAsk){it->res, h, image, st, D->dispatch}, &info);
        if (h && (h & 0xfffff) < VK_MATL_OWN_ID) lasting = !vks_moves(ex, h);   // the next op of a chunk may find another texture there
        out->image.sampler = info.sampler, out->image.imageView = info.imageView, out->image.imageLayout = info.imageLayout;
        break;
    }
    default: out->buffer = vkbf_uniform(D->buffers, ex, st, it->slot, &lasting);
    }
    return lasting;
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
    // Which copies of uniform blocks still hold: in a chunk that depends on the op (VkExec.drop_n), whatever others record
    s->buf[2] = ex->chunked ? ex->drop_n : vkub_gen(), s->buf[3] = ex->fence;
    // The two stand-ins vk_texdesc.c puts in for whole images: the graded scene and DLSS's output
    const VkTexImage *graded = NULL;
    VkImageView graded_view = VK_NULL_HANDLE;
    vk_color_alias_get_active(&graded, &graded_view, NULL);
    int scaled = vk_dlaa_swap_img && ex->in_pass && ex->pass_w > vk_dlaa_swap_img->width + 1;
    s->tex[2] = (uint64_t)(uintptr_t)vk_dlaa_swap_img ^ (uint64_t)(uintptr_t)graded * 0x9e3779b97f4a7c15ull;
    s->tex[3] = (scaled ? (uint64_t)(uintptr_t)vk_dlaa_swap_view | 1 : 0) ^ (uint64_t)(uintptr_t)graded_view << 1;
    *out = *s;
}

static void bind_ahead(VkExec *ex, const VkbItem *it) {
    if (__atomic_load_n(&fetch_ahead, __ATOMIC_RELAXED)) vktd_prefetch(ex->draw->textures, it->res, ex->tex[it->stage][it->slot]);
}

static const VkbOps bind_ops = {bind_make, read_stamps, bind_ahead, vk_exec_transient};

// ---- draws

// A private, submission-lived stream. The skinning shader still consumes
// its original indices, weights, UVs and skeleton, including in shadow draws.
typedef struct { VkExec *ex; VkBuffer buffer; VkDeviceSize offset; } ClothStream;
static uint8_t *cloth_reserve(void *ptr, unsigned size) {
    ClothStream *stream = ptr;
    return vkt_alloc(vk_exec_transient(stream->ex), size, &stream->buffer, &stream->offset);
}

static const uint8_t *cloth_bytes(uint64_t addr, uint64_t size) {
    VkMemSpan span;
    if (!addr || !size || !vk_mem_resolve(addr, size, &span) || !span.pool || !mem_guest_readable(addr, size)) return NULL;
    return (const uint8_t *)(uintptr_t)addr;
}

static void bind_cloth(VkExec *ex) {
    VkExecDraw *D = ex->draw;
    uint32_t used = vkd_streams(D->state) & 0xffffu;
    if (!used) return;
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
    if (!frame_cloth_draw(vkt_serial(D->transient), v, count, bones, (unsigned)(skin->size / 48), normal, stride, cloth_reserve, &stream)) return;
    for (uint32_t m = 1u << b | (normal ? 1u << ns : 0); m; m &= m - 1) {
        int i = __builtin_ctz(m);
        vst_lend(D->streams, ex, i, stream.buffer, stream.offset + ((unsigned)i == b ? 0 : r->size), ex->vbuf[i].size);
    }
}

// ---- draws whose pipeline is not there yet

// Such a draw waits, or is left out until the pipeline is made. Left out it is missing for some frames; so it must be one
// that comes back every frame, not one that fills a shadow map or an item's picture for good. TOTK_PIPE_SKIP says how that
// is told (vk_exec_targets_recent), 0: last frame drew into all targets of the pass; 1: into one of them, as in a fight,
// where the depth stays and small effect targets come and go. 2 also leaves out draws over the whole picture, which
// otherwise wait 50 ms a frame at most (find_pipeline). That is the normal way: with the graphics driver's own cache empty
// one of them took 86 ms on average on an RX 9070, up to 194, and after three frames that all waited their 50 ms it was
// missing all the same.
static int pipe_skip_mode(void) {
    static int mode = -1;
    if (mode >= 0) return mode;
    static const struct { const char *name, *digit, *what; } MODE[] = {
        {"any", "1", "in passes with a target the last frame drew"},        // also for a value that is none of these
        {"strict", "0", "in passes whose targets the last frame all drew"},
        {"fullscreen", "2", "in passes with a target the last frame drew, full-screen ones too"},
    };
    const char *v = cfg_value("TOTK_PIPE_SKIP");
    int i = 2;
    while (i && strcmp(v, MODE[i].name) && strcmp(v, MODE[i].digit)) i--;
    rt_log("vk_exec: draws left out while their pipeline is made (TOTK_PIPE_SKIP): those %s", MODE[i].what);
    return mode = MODE[i].digit[0] - '0';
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

// Intel's graphics on Linux (Mesa's ANV): inside a pass a vertex shader reads old data from a storage buffer until the
// texture cache is emptied. The particles, drawn at half size, came out as white and dark blobs for smoke and clouds, and
// single frames had a white sky (issue #927): 57 of 779 frames, and none of 1460 with a barrier before every such draw.
// On that Iris Xe it costs 2 of 40 frames a second. Nobody tried other GPUs, so TOTK_ANV_VS_BARRIER=1 has to ask for it.
static int anv_vs_barrier(void) {
    static int wanted = -1;
    if (wanted < 0) {
        wanted = rt_knob("ANV_VS_BARRIER", "0") != 0;
        if (wanted) rt_log("vk: a barrier before each draw whose vertex shader reads a storage buffer (TOTK_ANV_VS_BARRIER)");
    }
    return wanted;
}

// The replacement shader's texture participates in feedback checks, descriptor reuse and dirt tracking just
// like a game bind. It is installed only after translation, so the game's shader key never sees an extra input.
static void draw_texture(VkExec *ex, int slot, uint64_t handle) {
    p_bind_handles b = {.stage = NVN_STAGE_FS, .first = slot, .n = 1};
    b.h[0] = handle;
    vk_exec_bind(ex, OP_BIND_TEX, &b);
}

// 1 when the Shader manager page has the draw's or dispatch's group of the game's shaders off (shader_groups.c). Costs a
// load and a branch until that page is used.
static int group_off(const GfxShader *vs, const GfxShader *fs) {
    return __builtin_expect(__atomic_load_n(&shader_groups_on, __ATOMIC_RELAXED), 0) &&
           shader_groups_skip(gfx_shader_code_id(vs), gfx_shader_code_id(fs));
}

// ---- preparing a draw

static void open_pass(VkExec *ex) {
    if (ex->pass_noatt) {       // the area of a pass that draws into nothing is what its draws need
        uint32_t w, h;
        vk_exec_noatt_dims(ex, &w, &h);
        if (ex->in_pass && w <= ex->pass_w && h <= ex->pass_h) return;
        vk_exec_pass_end(ex);
        ex->rt_resolved = 0;
    }
    if (ex->in_pass) return;
    ex->dirty |= VK_EXEC_DIRTY_VIEWPORT | VK_EXEC_DIRTY_SCISSOR;
    vk_exec_pass_begin(ex);
}

// What a merged Barrier left out has to happen after all
static void reopen_pass(VkExec *ex) {
    vk_exec_pass_end(ex);
    vk_exec_pass_begin(ex);
    ex->fr.barrier_undone++;
}

// A draw whose shaders or pipeline are still being made is left out if the pass draws the same targets every frame: it
// is back in the next one. Something drawn once and only read afterwards would stay empty, so that draw waits.
static int drawn_once(VkExec *ex) { return !vk_exec_targets_recent(ex, pipe_skip_mode() >= 1); }

typedef struct {
    const GfxShader *vs, *fs;
    int has_fs;
    int once;       // drawn_once, -1: nobody asked yet
} DrawShaders;

static int find_shaders(VkExec *ex, DrawShaders *o) {
    VksPair p;
    vks_pair(ex, &p);
    *o = (DrawShaders){p.vs, p.fs, p.has_fs, -1};
    if (!p.has_vs) return SAY_ONCE("a draw with a program that has no vertex stage is skipped"), 0;
    if (p.vs_wait || p.fs_wait) {
        o->once = drawn_once(ex);
        perf_count(o->once ? PERF_CNT_ONESHOT_WAIT : PERF_CNT_SHADER_SKIP);
        if (!o->once) return 0;
        int has;
        if (p.vs_wait) o->vs = vks_shader(ex, NVN_STAGE_VS, VKS_AWAIT, 0, &has, NULL);
        if (p.fs_wait) o->fs = vks_shader(ex, NVN_STAGE_FS, VKS_AWAIT, 0, &o->has_fs, NULL);
    }
    if (!o->vs || (o->has_fs && !o->fs)) return 0;
    if (vksk_draw(o->vs, o->fs)) return perf_count(PERF_CNT_SHADER_SKIP), 0;
    return !group_off(o->vs, o->has_fs ? o->fs : NULL);
}

// The game's fragment shader a replacement stands for: the pipelines of a run are remembered by it.
static const GfxShader *recorded_as(const GfxShader *game, const GfxShader *fs) {
    if (!game || fs == game || vk_cel_enabled()) return fs;
    const GfxShader *cel = gfx_shader_cel_off(game);
    return cel && (fs == cel || fs == vk_cel_with_marks(cel)) ? game : fs;
}

// Textures an effect gives a replacement shader. They are bound like the game's own, after the shaders were found (their
// key must not see them), and the game's come back when the draw is done.
enum { BORROWED = 4 };
typedef struct { int slot; uint64_t game; } Borrowed;
static void borrow(VkExec *ex, const VkFxDraw *fd, Borrowed *b) {
    const struct { uint64_t handle; int64_t slot; } want[BORROWED] = {
        {fd->texture, fd->texture_slot}, {fd->texture2, fd->texture_slot2}, {fd->texture3, fd->texture_slot3},
        {fd->texture4, fd->texture_slot4}};
    for (int i = 0; i < BORROWED; i++) {
        if (!want[i].handle || want[i].slot < 0 || want[i].slot >= 32) continue;
        uint64_t game = ex->tex[NVN_STAGE_FS][want[i].slot];
        if (game == want[i].handle) continue;
        b[i] = (Borrowed){(int)want[i].slot, game};
        draw_texture(ex, b[i].slot, want[i].handle);
    }
}
static void give_back(VkExec *ex, const Borrowed *b) {
    for (int i = BORROWED; i-- > 0;)
        if (b[i].slot >= 0) draw_texture(ex, b[i].slot, b[i].game);
}

// A pipeline for a state met for the first time; NULL: the draw is left out. wide: few vertices over much of the pass, a
// full-screen effect or a tile that would show as a black area; such draws may wait for 50 ms of every frame.
static const VkPipeInfo *find_pipeline(VkExec *ex, const VkPipeState *s, const GfxShader *key_fs, int once, int wide, int32_t count) {
    enum { WIDE_NS = 50000000, ONCE_MS = 30000 };
    VkExecDraw *D = ex->draw;
    const VkPipeInfo *info = NULL;
    const char *why = NULL;
    uint32_t ms = 0;
    int pending = 0;
    if (once > 0) {
        ms = ONCE_MS, why = "one-shot, shader";
    } else if (wide && pipe_skip_mode() < 2) {
        uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        if (D->wait_frame != frame) D->wait_frame = frame, D->wait_left_ns = WIDE_NS;
        ms = (uint32_t)(D->wait_left_ns / 1000000), why = ms ? "full-screen" : NULL;
    }
    uint64_t t0 = ms ? kern_now_ns() : 0;
    VkPipeline p = vk_pipeline_graphics_async(s, key_fs, &info, &pending, ms);
    if (ms && once <= 0) {
        uint64_t spent = kern_now_ns() - t0;
        D->wait_left_ns -= spent < D->wait_left_ns ? spent : D->wait_left_ns;
    }
    if (pending && once < 0 && drawn_once(ex)) {
        perf_count(PERF_CNT_ONESHOT_WAIT);
        why = "one-shot";
        if (!t0) t0 = kern_now_ns();
        p = vk_pipeline_graphics_async(s, key_fs, &info, &pending, ONCE_MS);
    }
    double waited = t0 ? (double)(kern_now_ns() - t0) / 1e6 : 0;
    static int logged;
    if (why && waited >= 2 && logged < 200) {
        char targets[512];
        logged++;
        vk_exec_targets_describe(ex, targets, sizeof targets);
        rt_log("vk_exec: frame %llu: a draw waited %.1f ms for its pipeline (%s%s): %d vertices, pass %ux%u, %s",
               (unsigned long long)__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1, waited, why,
               pending ? ", skipped after all" : "", count, ex->pass_w, ex->pass_h, targets);
    }
    if (pending) return NULL;
    if (!p || !info) return SAY_ONCE("a graphics pipeline could not be created: draws with it are skipped"), NULL;
    return info;
}

// What follows every recorded state: notes of the effects, descriptors, barriers, vertex streams.
static void record_resources(VkExec *ex, const VkPipeState *s, const VkPipeInfo *info, uint32_t fbl) {
    VkExecDraw *D = ex->draw;
    vk_dlaa_draw(ex);
    omv_note_blocks(ex);
    vkd_record_rest(D->state, ex);
    vkb_draw(D->binds, ex, info, D->base_instance, feedback_binding_key(ex));
    const GfxShaderRes *res;
    if (fbl & ex->fb_dirty) {
        vkpr_order(ex, fbl & ex->fb_dirty);
    } else if (ex->in_pass && anv_vs_barrier() && gfx_shader_resources(s->vs, GFX_RES_SSBO, &res)) {
        uint32_t written = ex->fb_dirty;    // feedback_prepare still wants to know
        vkpr_order(ex, 0x1ff);
        ex->fb_dirty = written;
    }
    D->loop.written = feedback_written(ex, s, fbl), D->loop.self = fbl & D->loop.written;
    if (D->loop.self) {
        GfxShaderIo in[32];
        D->loop.position = (gfx_shader_inputs(s->vs, in) & 1) && in[0].type == GFX_TYPE_FLOAT && in[0].comps >= 3;
    }
    vst_bind(D->streams, ex, vkd_streams(D->state));
    bind_cloth(ex);
}

static int prepare_with(VkExec *ex, int prim, int32_t count, int restart, Borrowed *borrowed) {
    VkExecDraw *D = ex->draw;
    vk_exec_transient(ex);
    vkv_open();
    open_pass(ex);
    coop_view_draw(ex);
    if (vk_dlaa_fg_on) vk_dlaa_hud(ex);     // before the HUD's first draw
    VkRect2D area = vk_exec_scissor(ex);
    if (!area.extent.width || !area.extent.height) return 0;
    if (!ex->prog) return SAY_ONCE("a draw without a bound program is skipped"), 0;

    DrawShaders sh;
    if (!find_shaders(ex, &sh)) return 0;
    VkFxDraw fd = {.fs = sh.fs, .has_fs = sh.has_fs, .count = count, .scissor = area};
    if (vk_fx_draw(ex, &fd)) return 0;      // an effect of ours took its place, or the HUD is hidden (vk_pass.c)
    const GfxShader *key_fs = recorded_as(sh.has_fs ? sh.fs : NULL, fd.fs);
    borrow(ex, &fd, borrowed);

    if (ex->pass_merged && vkpr_unordered(D->reads, ex, sh.vs, fd.fs)) reopen_pass(ex);
    uint32_t fbl = feedback_prepare(ex, D->reads, fd.fs);
    // The colour grade's stand-in has an alpha the game's own target has not: only the grade may write it
    int hold = ex->pass_ncolor && vk_color_is_alias(ex->color[0].image) && !vk_fx_end_due(ex, VK_FX_HOOK_COLOR_GRADE);
    VkdDraw draw = {.vs = sh.vs, .fs = fd.fs, .prim = (uint8_t)prim, .restart = restart != 0, .minus_w = nvn_depth_minus_w() != 0,
                    .feedback = (uint8_t)((fbl & 0xff ? 1 : 0) | (fbl & 0x100 ? 2 : 0)), .hold_alpha = (uint8_t)hold};
    const VkPipeState *s = vkd_state(D->state, ex, &draw);
    uint32_t unwritten = ex->pass_merged && fbl & ex->fb_dirty ? vkpr_kept(ex, s, fbl) : 0;
    if (unwritten) {    // nothing of the draw is recorded yet, and the pass comes back with the same targets
        reopen_pass(ex);
        if (unwritten & 0xff) ex->fr.undone_color++;
        else ex->fr.undone_depth++;
    }
    const VkPipeInfo *info = vkd_known(D->state);
    if (!info && fd.fs_meanwhile) {     // the surface as it was, until the changed shader's pipeline is there
        int pending = 0;
        vk_pipeline_graphics_async(s, key_fs, &info, &pending, 0);
        if (pending) {
            draw.fs = fd.fs = key_fs = fd.fs_meanwhile;
            s = vkd_state(D->state, ex, &draw);
            info = vkd_known(D->state);
        } else if (info) {
            vkd_found(D->state, info);
        }
    }
    if (!info) {
        int wide = count <= 6 && 2ull * area.extent.width * area.extent.height >= (uint64_t)ex->pass_w * ex->pass_h;
        if (!(info = find_pipeline(ex, s, key_fs, sh.once, wide, count))) return 0;
        vkd_found(D->state, info);
    }
    if (!vkd_record(D->state, ex)) return 0;
    s = vkd_recorded(D->state);
    if (ex->mark && ex->fr.draws == ex->mark_draws0) ex->mark->first[0] = s->vs, ex->mark->first[1] = s->fs;
    record_resources(ex, s, info, fbl);

    if (vk_dump_armed) vk_dump_draw(ex, s, info->pipeline, info);
    if (vk_hdr_track) vk_hdr_draw(ex, info);
    vk_exec_oq_draw(ex);
    memset(&ex->dirt, 0, sizeof ex->dirt);      // what changes from here on is the next draw's
    // last, for the pass the draw is in: a storage buffer may have opened another
    if (ex->bmerge && !ex->pass_storage && vks_writes(ex, sh.vs, fd.fs)) ex->pass_storage = 1;
    return 1;
}

// Everything of a draw but its indices and the draw command. 0: it is left out.
static int prepare_draw(VkExec *ex, int prim, int32_t count, int restart) {
    if (ex->render_disabled) return 0;
    Borrowed b[BORROWED] = {{-1, 0}, {-1, 0}, {-1, 0}, {-1, 0}};
    int ready = prepare_with(ex, prim, count, restart, b);
    give_back(ex, b);
    return ready;
}

// ---- indices

static VkIndexType index_type(int bytes) { return bytes == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32; }

static void bind_index(VkExec *ex, VkBuffer b, VkDeviceSize offset, int bytes) {
    vkCmdBindIndexBuffer(ex->cb, b, offset, index_type(bytes));
    ex->recorded++;
}

// Room for n indices of our own, bound already
static void *own_indices(VkExec *ex, uint32_t n, int bytes) {
    VkBuffer b;
    VkDeviceSize at;
    void *to = vkt_alloc(vk_exec_transient(ex), (uint64_t)n * (uint32_t)bytes, &b, &at);
    bind_index(ex, b, at, bytes);
    return to;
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
    const VkPipeState *st = vkd_recorded(ex->draw->state);
    const GfxShader *vs = st->vs, *fs = st->fs;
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
            VkDescriptorImageInfo o;
            // Stage -1: the RT alpha test reads the texture outside the draw, not the copy made for the draw.
            vktd_make(ex->draw->textures, ex, &(VktdAsk){&r[i], h, 0, -1, 0}, &o);
            av = o.imageView;
            break;
        }
    }
    // NVN's own alpha test state (nvn_state.c ColorStateSetAlphaTest): ALWAYS means none.
    int alpha_state = st->color.alpha_func != NVN_ALPHA_FUNC_ALWAYS;
    // A draw that does not both test and write depth is no surface of its own: the sky dome around the camera, a
    // decal's box, a blended overlay. Captured, it stands between every pixel and the sun.
    // Nor is a cave seen from outside (rt.hole): the game draws the whole cave and lets it through only where the ground
    // is open. Captured, the hidden walls and the roof that sticks out of the hill shade the ground above. With the
    // camera inside, the game draws the cave with other shaders, and those are captured.
    int solid = st->ds.dt && st->ds.dw && !rt.hole;
    vk_hwrt_draw_begin(ex, prim, count, inst, hwrt_vs_ubo_mask(vs), &rt, av, alpha_state, solid,
                       st->poly.cull == NVN_FACE_NONE, ex->hwrt_pass_cap == 1 && vk_matlayer_drew_gear());
}

// The gloss key's frame (vk_itempick.h): a noted draw is recorded once more in front of itself, cut down to the pixel in
// the middle of its view, inside an occlusion query. pick_open: 1 when the caller is to record that draw now and
// call pick_close.
static int pick_open(VkExec *ex) {
    if (!ex->pick_note || ex->counted.running) {   // a query of the game's is open: Vulkan allows one of a type at a time
        ex->pick_note = 0;
        return 0;
    }
    VkViewport v = vkd_viewport(ex);
    VkRect2D r = {{(int32_t)(v.x + v.width / 2), (int32_t)(v.y + v.height / 2)}, {1, 1}};
    if (r.offset.x < 0 || r.offset.y < 0) return ex->pick_note = 0;
    vkCmdSetScissorWithCount(ex->cb, 1, &r);
    vk_itempick_begin(ex->cb, ex->pick_note);
    ex->recorded += 2;
    return 1;
}

static void pick_close(VkExec *ex) {
    vk_itempick_end(ex->cb, ex->pick_note);
    VkRect2D r = vk_exec_scissor(ex);
    vkCmdSetScissorWithCount(ex->cb, 1, &r);
    ex->recorded += 3;
    ex->pick_note = 0;
}

// Vulkan has neither quads nor line loops. A quad is two triangles, a loop a strip that ends at its first vertex.
static uint32_t stand_in_indices(VkExec *ex, int prim, uint32_t first, uint32_t n) {
    if (prim == NVN_DRAW_PRIMITIVE_QUADS && n >= 4) {
        uint32_t m = n / 4 * 6, *to = own_indices(ex, m, 4);
        for (uint32_t v = first, i = 0; i < m; i += 6, v += 4)
            to[i] = v, to[i + 1] = v + 1, to[i + 2] = v + 2, to[i + 3] = v, to[i + 4] = v + 2, to[i + 5] = v + 3;
        return m;
    }
    if (prim == NVN_DRAW_PRIMITIVE_LINE_LOOP && n >= 2) {
        uint32_t *to = own_indices(ex, n + 1, 4);
        for (uint32_t i = 0; i < n; i++) to[i] = first + i;
        to[n] = first;
        return n + 1;
    }
    return 0;
}

static uint32_t instances_of(int32_t n) { return n > 0 ? (uint32_t)n : 1; }

static int begin_draw(VkExec *ex, int prim, int count, int restart, uint32_t base) {
    ex->pick_note = 0;
    ex->draw->base_instance = base;
    vkbf_call(ex->draw->buffers, NULL, base);
    if (count <= 0 || !prepare_draw(ex, prim, count, restart)) return 0;
    ex->fr.draws++;
    return 1;
}

static void op_draw(VkExec *ex, const p_draw *d) {
    uint32_t base = (uint32_t)d->base_instance, inst = instances_of(d->instances);
    if (!begin_draw(ex, d->prim, d->count, 0, base)) return;
    uint32_t n = (uint32_t)d->count, m = stand_in_indices(ex, d->prim, (uint32_t)d->first, n);
    int surface = !m || d->prim == NVN_DRAW_PRIMITIVE_QUADS;
    if (!m && pick_open(ex)) {
        vkCmdDraw(ex->cb, n, inst, (uint32_t)d->first, base);
        pick_close(ex);
    }
    if (surface) hwrt_begin(ex, d->prim, n, inst);
    if (m) vkCmdDrawIndexed(ex->cb, m, inst, 0, 0, base);
    else vkCmdDraw(ex->cb, n, inst, (uint32_t)d->first, base);
    if (surface) vk_hwrt_draw_end(ex);
    ex->recorded++;
}

static int index_bytes(int itype) {
    return itype == NVN_INDEX_TYPE_UNSIGNED_BYTE ? 1 : itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? 2
           : itype == NVN_INDEX_TYPE_UNSIGNED_INT ? 4 : 0;
}

// NVN starts a strip again at whatever index the game names, Vulkan at the highest one only. TotK names that one: its
// terrain and cliffs are strips cut by 0xffff. In lists a restart would only drop an unfinished primitive.
static int restart_for(const VkExec *ex, int prim, int bytes) {
    if (!ex->prim_restart.enable) return 0;
    switch (vk_pipeline_topology(prim)) {
    case VK_PRIMITIVE_TOPOLOGY_POINT_LIST: case VK_PRIMITIVE_TOPOLOGY_PATCH_LIST:
    case VK_PRIMITIVE_TOPOLOGY_LINE_LIST: case VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY:
    case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST: case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY: return 0;
    default: break;
    }
    if (ex->prim_restart.index == 0xffffffffu >> (32 - 8 * bytes)) return 1;
    SAY_ONCE("primitive restart index %#x with %d-byte indices is not replayed: strips drawn without restart",
              ex->prim_restart.index, bytes);
    return 0;
}

// Byte indices as 16-bit ones, which every GPU takes. Read by the CPU, so only from memory it can see.
static int widen_indices(VkExec *ex, uint64_t from, const VkMemSpan *sp, uint32_t n, int restart) {
    if (sp->alloc) return SAY_ONCE("byte indices in device-local memory: draw skipped"), 0;
    vk_mem_count(sp->cls, VK_MUSE_CPU_READ, n);
    vk_mem_count(VK_MCLS_SCRATCH, VK_MUSE_IB, 2ull * n);
    const uint8_t *in = (const uint8_t *)(uintptr_t)from;
    uint16_t *to = own_indices(ex, n, 2);
    for (uint32_t i = 0; i < n; i++) to[i] = restart && in[i] == 0xff ? 0xffff : in[i];
    return 1;
}

static void op_draw_idx(VkExec *ex, const p_draw_idx *d) {
    VkExecDraw *D = ex->draw;
    int bytes = index_bytes(d->itype);
    if (!bytes) return SAY_ONCE("index type %d is unknown: draw skipped", d->itype);
    uint32_t base = (uint32_t)d->base_instance, inst = instances_of(d->instances);
    int restart = restart_for(ex, d->prim, bytes);
    if (!begin_draw(ex, d->prim, d->count, restart, base)) return;
    uint32_t n = (uint32_t)d->count;
    uint64_t size = (uint64_t)n * (uint32_t)bytes;
    VkMemSpan sp;
    if (!vk_mem_resolve(d->ibuf, size, &sp))
        return SAY_ONCE("index buffer %#llx is not backed: draws with it are skipped", (unsigned long long)d->ibuf);
    if (bytes == 1) {
        if (!widen_indices(ex, d->ibuf, &sp, n, restart)) return;
    } else {
        if (sp.offset % (uint32_t)bytes)
            return SAY_ONCE("index buffer %#llx is not aligned to its index size: draw skipped", (unsigned long long)d->ibuf);
        VK_MEM_USE(sp, size);
        VK_AHEAD_READ(sp, d->ibuf, size, VK_MUSE_IB);
        bind_index(ex, sp.buffer, sp.offset, bytes);
        vk_mem_count(sp.cls, VK_MUSE_IB, size);
    }
    if (pick_open(ex)) {
        vkCmdDrawIndexed(ex->cb, n, inst, 0, d->base_vertex, base);
        pick_close(ex);
    }
    hwrt_begin(ex, d->prim, n, inst);
    // Its runs append their triangles to a scene capture in the order the whole draw would
    if (!feedback_split(ex, &D->splits, &D->loop, vkd_recorded(D->state), d, !sp.alloc)) {
        vkCmdDrawIndexed(ex->cb, n, inst, 0, d->base_vertex, base);
        ex->recorded++;
    }
    vk_hwrt_draw_end(ex);
    if (bytes == 1) return;
    omv_note_draw(ex, &(OmvDraw){vkd_recorded(D->state), D->streams, D->textures, D->buffers, D->support},
                  &(VkDrawIndexedIndirectCommand){n, inst, 0, d->base_vertex, base}, sp.buffer, sp.offset, index_type(bytes));
}

// The GPU reads the count from the arguments, often written by a dispatch just before. So byte indices cannot be
// widened, and c0 has no base instance: the shader's gl_BaseInstance has it.
static void op_draw_idx_ind(VkExec *ex, const p_draw_idx_ind *d) {
    enum { MOST_COUNTED = 49152, AHEAD = 0x10000 };     // for those who want a number all the same
    const uint64_t args = sizeof(VkDrawIndexedIndirectCommand);
    int bytes = index_bytes(d->itype);
    ex->pick_note = 0;
    vkbf_call(ex->draw->buffers, NULL, ex->draw->base_instance = 0);
    if (bytes < 2) return SAY_ONCE("indirect draw with index type %d: skipped", d->itype);
    VkMemSpan ib, ip;
    if (!vk_mem_resolve(d->ind, args, &ip) || ip.offset % 4)
        return SAY_ONCE("indirect draw arguments at %#llx are not backed or not aligned: draws skipped", (unsigned long long)d->ind);
    if (!vk_mem_resolve(d->ibuf, 1, &ib) || ib.offset % (uint32_t)bytes)
        return SAY_ONCE("index buffer %#llx is not backed or not aligned: indirect draws skipped", (unsigned long long)d->ibuf);
    if (!prepare_draw(ex, d->prim, INT32_MAX, restart_for(ex, d->prim, bytes))) return;
    ex->fr.draws++;
    VK_MEM_USE(ip, args);
    VK_MEM_USE(ib, ib.avail);
    VK_AHEAD_READ(ip, d->ind, args, VK_MUSE_IND);
    VK_AHEAD_READ(ib, d->ibuf, ib.avail < AHEAD ? ib.avail : AHEAD, VK_MUSE_IB);
    bind_index(ex, ib.buffer, ib.offset, bytes);
    if (pick_open(ex)) {
        vkCmdDrawIndexedIndirect(ex->cb, ip.buffer, ip.offset, 1, (uint32_t)args);
        pick_close(ex);
    }
    hwrt_begin(ex, d->prim, MOST_COUNTED, 1);
    vkCmdDrawIndexedIndirect(ex->cb, ip.buffer, ip.offset, 1, (uint32_t)args);
    vk_hwrt_draw_end(ex);
    ex->recorded++;
    vk_mem_count(ip.cls, VK_MUSE_IND, args);
}

// ---- dispatches

// The compute pipeline of the bound program, behind a full barrier; NULL: the dispatch is left out. The shader is waited
// for, whatever that takes: later work depends on what a dispatch writes.
static VkPipeline open_dispatch(VkExec *ex, const GfxShader **cs, const VkPipeInfo **info) {
    int has;
    if (!ex->prog) return SAY_ONCE("a dispatch without a bound program is skipped"), VK_NULL_HANDLE;
    vk_exec_transient(ex);
    vkv_open();
    *cs = vks_shader(ex, NVN_STAGE_CS, VKS_NOW, 0, &has, NULL);
    if (!*cs || vksk_dispatch(*cs) || group_off(NULL, *cs)) return VK_NULL_HANDLE;
    VkPipeline p = vk_pipeline_compute(*cs, info);
    if (!p || !*info) return SAY_ONCE("a compute pipeline could not be created: dispatches with it are skipped"), VK_NULL_HANDLE;
    vk_exec_barrier(ex);
    return p;
}

static void bind_dispatch(VkExec *ex, VkPipeline p, const VkPipeInfo *info, uint32_t x, uint32_t y, uint32_t z) {
    VkExecDraw *D = ex->draw;
    vkd_record_compute(D->state, ex, p);
    vkbf_call(D->buffers, (uint32_t[]){x, y, z}, 0);
    D->dispatch = vktw_dispatch();
    vkb_dispatch(D->binds, ex, info);
    D->dispatch = 0;
}

// For the report after a lost device (vk_crumbs.c): which dispatch the GPU was in
static VkPassMark *dispatch_mark(VkExec *ex, const GfxShader *cs, uint32_t x, uint32_t y, uint32_t z) {
    VkPassMark *m = vk_pass_mark_begin(ex->cb, VK_MARK_DISPATCH, ex->fence);
    if (!m) return NULL;
    m->step = ex->mark_dispatches++;
    m->w = x, m->h = y, m->d = z;
    m->draws = 0, m->ncolor = 0;
    m->first[0] = cs, m->first[1] = m->last[0] = m->last[1] = NULL;
    return m;
}

// Indirect group counts live on the GPU. Binding with zero counts reserves a private c0
// when the shader needs them. Discard any previous reservation before looking for this one.
static void bind_indirect(VkExec *ex, VkPipeline pipeline, const VkPipeInfo *info, VkMemSpan *args, uint64_t address) {
    const VkDeviceSize size = sizeof(VkDispatchIndirectCommand);
    VK_MEM_USE(*args, size);
    VK_AHEAD_READ(*args, address, size, VK_MUSE_IND);
    VkbfTable *buffers = ex->draw->buffers;
    VkBuffer groups;
    VkDeviceSize offset;
    vkbf_take_groups(buffers, &groups, &offset);
    bind_dispatch(ex, pipeline, info, 0, 0, 0);
    if (!vkbf_take_groups(buffers, &groups, &offset)) return;
    VkBufferCopy copy = {.srcOffset = args->offset, .dstOffset = offset, .size = size};
    vkCmdCopyBuffer(ex->cb, args->buffer, groups, 1, &copy);
    ex->recorded++;
    vk_exec_barrier(ex);
}

static void dispatch(VkExec *ex, const p_dispatch *groups, const p_dispatch_ind *indirect) {
    VkMemSpan args;
    p_dispatch unknown;
    if (indirect) {
        if (ex->prog && (!vk_mem_resolve(indirect->ind, sizeof(VkDispatchIndirectCommand), &args) || args.offset % 4))
            return SAY_ONCE("indirect dispatch arguments at %#llx are not backed or not aligned: skipped", (unsigned long long)indirect->ind);
        unknown = (p_dispatch){.caller = indirect->caller};
        groups = &unknown;
    } else {
        if (groups->x <= 0 || groups->y <= 0 || groups->z <= 0) return;
        if (ex->prog) vk_fx_flush(ex);
    }

    const GfxShader *shader;
    const VkPipeInfo *info = NULL;
    VkPipeline pipeline = open_dispatch(ex, &shader, &info);
    if (!pipeline) return;
    uint32_t x = groups->x, y = groups->y, z = groups->z;
    if (indirect) bind_indirect(ex, pipeline, info, &args, indirect->ind);
    else bind_dispatch(ex, pipeline, info, x, y, z);

    VkPassMark *mark = dispatch_mark(ex, shader, x, y, z);
    if (indirect) vkCmdDispatchIndirect(ex->cb, args.buffer, args.offset);
    else vkCmdDispatch(ex->cb, x, y, z);
    vk_pass_mark_end(ex->cb, mark);
    ex->recorded++;
    if (indirect) vk_mem_count(args.cls, VK_MUSE_IND, sizeof(VkDispatchIndirectCommand));
    if (vk_dump_armed) vk_dump_dispatch(ex, shader, pipeline, info, groups);
}

void vk_exec_op_draw(VkExec *ex, uint32_t op, const void *payload) {
    if (!ex->draw) draw_new(ex);
    if (op_kinds[op] & OPK_BIND) return vk_exec_bind(ex, op, payload);
    switch (op) {
    case OP_UPDATE_UB: vkub_update(ex, payload); break;
    case OP_DRAW: op_draw(ex, payload); break;
    case OP_DRAW_IDX: op_draw_idx(ex, payload); break;
    case OP_DISPATCH: dispatch(ex, payload, NULL); break;
    case OP_DRAW_IDX_IND: op_draw_idx_ind(ex, payload); break;
    case OP_DISPATCH_IND: dispatch(ex, NULL, payload); break;
    default: rt_fatal("vk: op %s is not a draw op", nvn_op_name(op));
    }
}
