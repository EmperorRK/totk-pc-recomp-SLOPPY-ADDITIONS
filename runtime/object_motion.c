#include "object_motion.h"
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "host.h"
#include "last_block.h"
#include "platform/platform.h"
#include "vk_dlaa.h"
#include "vk_drawstate.h"
#include "vk_mvobj_fs.h"
#include "vk_rec.h"
#include "vk_shader_sel.h"
#include "vk_transient.h"

// Uniform banks by their number in the shader: c3 is the game's first. What the scene's vertex shaders keep where:
enum { FIRST = 3, CAMERA = 4, BONES = 5, OTHER = 6, PLACE = 7, SCALE = 9, WALLS = 11, BANKS = 17 };
enum { LAST = 15 };             // the variant reads last frame's cN as c(N + 15)
#define BIT(bank) (1u << (bank))
#define ALL_BANKS (((1u << BANKS) - 1) & ~(BIT(FIRST) - 1))

enum { SHADERS = 4096, BLOCKS = 4096, OBJECTS = 8192, PIPELINES = 64, MOST = 128, KINDS = 16, EVERY = 600 };

// Chunks of a replay note their draws at the same time. The rest of this file, and last frame's blocks (vk_mvprev.c), are
// behind this lock.
static PlatMutex lock = PLAT_MUTEX_INIT;
static int shut(const VkExec *ex) { return ex->chunked ? plat_mutex_lock(&lock), 1 : 0; }
static void open_again(int was_shut) { if (was_shut) plat_mutex_unlock(&lock); }

// ---- lists that grow

typedef struct { void *at; uint32_t n, room; } Pile;
static void *add(Pile *p, uint32_t n, size_t each) {
    if (p->n + n > p->room) {
        uint32_t room = p->room ? p->room : 256;
        while (room < p->n + n) room *= 2;
        void *at = realloc(p->at, room * each);
        if (!at) rt_fatal("vk: out of memory (motion of objects)");
        p->at = at, p->room = room;
    }
    p->n += n;
    return (char *)p->at + (p->n - n) * each;
}

typedef struct { VkPipeState state; const VkPipeInfo *info; } Drawn;            // how a draw is drawn again
typedef struct { VkDescriptorBufferInfo block[BANKS]; uint32_t have, moved; } Before;     // an object's blocks a frame ago

typedef struct {
    VkPipeline pipeline;
    uint32_t drawn, streams, desc;      // in N's piles
    VkDescriptorSet set[2];             // null: pushed
    VkViewport view;
    VkRect2D area;
    float bias[3];
    VkBuffer index;
    VkDeviceSize index_at;
    VkIndexType index_type;
    VkDrawIndexedIndirectCommand cmd;
    uint64_t camera;
    uint32_t pos;                       // in its submission, for chunks
} Noted;

// The frame's list. serial: moves with every new one; the tables below hold for the list they name.
static struct {
    uint32_t serial;
    uint64_t frame, fence;
    Pile draws, drawn, streams, desc, before;       // Noted, Drawn, VkStreamSet, VkDescSlot, Before
    struct { float in[4]; VkDescriptorBufferInfo at; } size;    // the fragment shader's block
    struct { VkDescriptorSetLayout layout; VkDescriptorSet set; uint32_t desc, n; } set[2];     // the last ones made
    struct { uint32_t banks, moved, n; } kind[KINDS];
} N = {.serial = 1};

static char last_kinds[400];
const char *omv_drawn(void) { return last_kinds; }

static struct {
    uint64_t lists, looked_at, still, noted, waiting, no_camera, other_camera, pipelines, pushes, sets, buffers;
    uint64_t found[BANKS][MVPREV_NEARER + 1], refused[BANKS], compared, differing, ns_noting, ns_drawing;
} count;

static uint64_t frame_now(void) { return __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED); }

static void new_list(uint64_t frame, uint64_t fence) {
    N.serial++, N.frame = frame, N.fence = fence;
    N.draws.n = N.drawn.n = N.streams.n = N.desc.n = N.before.n = 0;
    N.size.at.buffer = VK_NULL_HANDLE;
    memset(N.set, 0, sizeof N.set), memset(N.kind, 0, sizeof N.kind);
}

// ---- test settings

static uint32_t mask_setting(const char *name, uint32_t otherwise) {    // banks, a hexadecimal bit each
    const char *v = cfg_get(name);
    return v && *v ? (uint32_t)strtoul(v, NULL, 16) : otherwise;
}

static const struct Setup { int timed, record, relaxed; uint32_t only, skipped, trusted; } *setup(void) {
    static struct Setup s;
    static int read;
    if (!read) {
        s.timed = rt_knob("MVOBJ_TIMES", "0") != 0;
        s.record = rt_knob("MVOBJ_EXEC", "1") != 0;
        s.relaxed = rt_knob("MVPREV_RELAX", "1");
        s.only = mask_setting("TOTK_MVOBJ_ONLY", ~0u);
        // c9 and c11 of walls, cliffs and arches change every frame though nothing moves, and what is found for them is not
        // their last frame's: under a still camera a third of the picture got motion, three times the camera's own error.
        // With this frame's blocks there these draws are as good as the rest. Why is not known.
        s.skipped = mask_setting("TOTK_MVPREV_SKIP", BIT(SCALE) | BIT(WALLS));
        s.trusted = mask_setting("TOTK_MVPREV_TRUST", 0);
        read = 1;
    }
    return &s;
}

// ---- which shaders

typedef struct {
    const GfxShader *game;      // of the draw
    const GfxShader *vs, *fs;   // to draw it again with; NULL: never
    uint32_t banks;             // the position depends on
} Moving;

// The fragment shader that reads last frame's position from this varying
static const GfxShader *difference_from(int location) {
    static const GfxShader *made[32];
    static const char ABOUT[] = "{\"key\":\"mvobj\",\"stage\":\"ps\",\"notes\":[],\"cbufs\":[{\"binding\":1,\"slot\":3}],\"sbufs\":[],\"textures\":[],\"images\":[]}";
    if (!made[location]) {
        uint32_t code[sizeof mvobj_fs_spv / 4];
        memcpy(code, mvobj_fs_spv, sizeof code);
        code[MVOBJ_FS_LOCATION_WORD] = (uint32_t)location;
        made[location] = gfx_shader_own(code, sizeof code / 4, ABOUT);
        if (!made[location]) rt_log("vk: the shader for the motion of objects cannot be read: they get the camera's motion");
    }
    return made[location];
}

static int reads_own_blocks(const GfxShader *vs) {
    const GfxShaderRes *r;
    int n = gfx_shader_resources(vs, GFX_RES_UBO, &r);
    for (int i = 0; i < n; i++)
        if (r[i].slot >= FIRST && r[i].slot < BANKS && r[i].slot != CAMERA) return 1;
    return 0;
}

// 0: the variant is still being translated, ask again
static int study(VkExec *ex, const GfxShader *game, Moving *m) {
    *m = (Moving){.game = game};
    if (!reads_own_blocks(game)) return 1;
    int present, pending = 0;
    const GfxShader *vs = vks_shader(ex, NVN_STAGE_VS, VKS_LATER, 1, &present, &pending);
    if (!vs || pending) return 0;
    GfxShaderIo io[32];
    const GfxShaderRes *r;
    uint32_t added = gfx_shader_outputs(vs, io) & ~gfx_shader_outputs(game, io);
    uint32_t banks = added ? gfx_shader_mvprev_banks(vs) & ALL_BANKS : 0;
    // Without the scene's camera the draw has a view of its own, in a block that is at another address every frame: last
    // frame's is never found, and its motion was off by 6 pixels where the camera's was by 2.
    if (added && !(banks & BIT(CAMERA))) count.no_camera++;
    // Terrain and grass read c14 to c16 only. Drawn again they came out no better than with the camera's motion, and they
    // were half of all draws noted.
    if (!(banks & BIT(CAMERA)) || !(banks & (BIT(BONES) | BIT(OTHER) | BIT(PLACE)))) return 1;
    if (banks & ~BIT(CAMERA) & ~setup()->only) return 1;
    if (gfx_shader_resources(vs, GFX_RES_IMG, &r)) return 1;
    m->fs = difference_from(31 - __builtin_clz(added));
    m->vs = m->fs ? vs : NULL, m->banks = banks & ~BIT(CAMERA);
    if (m->vs) vk_mvprev_want((m->banks & ~setup()->skipped) >> FIRST);
    return 1;
}

static const Moving *moving(VkExec *ex, const GfxShader *game) {
    static Moving known[SHADERS];
    Moving *m = &known[(uint64_t)(uintptr_t)game * 0x9E3779B97F4A7C15ull >> 52];
    if (m->game != game && !study(ex, game, m)) {
        m->game = NULL, count.waiting++;
        return NULL;
    }
    return m->vs ? m : NULL;
}

// ---- last frame's blocks

// The block's bytes a frame ago: 0 when nobody knows, and this frame's do.
static int look_back(int bank, const p_bind_buf *b, VkDescriptorBufferInfo *out, int *moved) {
    const struct Setup *how = setup();
    const VkbfLimits *l = vkbf_limits();
    uint64_t bytes = b->size < l->uniform_max ? b->size : l->uniform_max, from;
    const uint8_t *then, *now;
    int by;
    *moved = 0;
    if (how->skipped & BIT(bank) || !b->addr || !bytes) return 0;
    int found = vk_mvprev_find(bank - FIRST, b->addr, b->size, &from, &by);
    count.found[bank][found ? by : MVPREV_NONE]++;
    if (!found) return 0;
    if (by == MVPREV_SELF) return vk_usnap_find(from, bytes, UINT32_MAX, l->uniform_align, out, NULL);     // not written again
    if (!vk_usnap_prev(from, bytes, l->uniform_align, out, &then)) return 0;
    if (vk_mvprev_checking()) {     // the game's memory still has the other copy: the same?
        const uint8_t *copy = vk_usnap_bytes(from, bytes);
        if (copy) count.compared++, count.differing += memcmp(copy, then, bytes) != 0;
    }
    if (!(now = vk_usnap_bytes(b->addr, bytes))) return 0;
    if (how->trusted & BIT(bank)) return *moved = memcmp(now, then, bytes) != 0, 1;
    LbkRule rule = LBK_WORDS;
    if (RT_KNOB_ON(how->relaxed) && (bank == BONES || bank == PLACE)) {
        rule = by == MVPREV_SIDE ? LBK_PLACED : LBK_TURNED;
        // Behind the matrix of a place are other values; one of them flickers between 1 and 100
        if (bank == PLACE && bytes > 48) bytes = 48;
    }
    LbkAnswer a = lbk_compare(now, then, bytes, rule);
    count.refused[bank] += a == LBK_OTHER;
    return *moved = a == LBK_MOVED, a != LBK_OTHER;
}

// The draws of a list share many blocks: a model's parts its place, all of them the world's.
static int block_before(int bank, const p_bind_buf *b, VkDescriptorBufferInfo *out, int *moved) {
    static struct Known { uint64_t addr, size; uint32_t list; uint8_t bank, found, moved; VkDescriptorBufferInfo at; } known[BLOCKS];
    struct Known *k = &known[vk_mv_slot(b->addr) % BLOCKS];
    if (k->list != N.serial || k->addr != b->addr || k->size != b->size || k->bank != bank) {
        int m;
        *k = (struct Known){.addr = b->addr, .size = b->size, .list = N.serial, .bank = (uint8_t)bank};
        k->found = (uint8_t)look_back(bank, b, &k->at, &m), k->moved = (uint8_t)m;
    }
    *out = k->at, *moved = k->moved;
    return k->found;
}

// NULL: nothing of it moved, so the camera's motion is right. That is what most of the scene is, so the answer is kept in
// few bytes, in the order of the blocks in memory (vk_mv_slot).
static const Before *object_before(const VkExec *ex, uint32_t banks) {
    enum { STILL = -1 };
    static struct Object { uint64_t key; uint32_t list; int32_t before; } known[OBJECTS];
    const p_bind_buf *b = ex->ubo[NVN_STAGE_VS];
    int own = banks & BIT(PLACE) ? PLACE : banks & BIT(BONES) ? BONES : OTHER;
    uint64_t key = banks;
    for (uint32_t m = banks; m; m &= m - 1) {
        const p_bind_buf *x = &b[__builtin_ctz(m) - FIRST];
        key = (key ^ x->addr ^ x->size << 48) * 0x100000001b3ull;
    }
    struct Object *o = &known[vk_mv_slot(b[own - FIRST].addr) % OBJECTS];
    if (o->list != N.serial || o->key != key) {
        Before now = {0};
        for (uint32_t m = banks; m; m &= m - 1) {
            int bank = __builtin_ctz(m), moved;
            if (block_before(bank, &b[bank - FIRST], &now.block[bank], &moved)) now.have |= BIT(bank), now.moved |= moved ? BIT(bank) : 0;
        }
        *o = (struct Object){key, N.serial, STILL};
        if (now.moved) o->before = (int32_t)N.before.n, *(Before *)add(&N.before, 1, sizeof now) = now;
    }
    return o->before == STILL ? NULL : (const Before *)N.before.at + o->before;
}

// ---- how it is drawn again

// Everything as the game has it, but only the surface it left in the depth may pass: its own test, with equality.
static void drawn_again(const VkPipeState *game, const Moving *m, VkPipeState *s) {
    memcpy(s, game, sizeof *s);
    s->vs = m->vs, s->fs = m->fs, s->feedback = 0;
    memset(s->color_fmt, 0, sizeof s->color_fmt);
    s->color_fmt[0] = NVN_FORMAT_RG16F;
    s->color.blend_en = 0, s->color.logic_op = 0, s->chmask.mask = 3, s->ms.a2c = 0;
    s->ds.dw = 0, s->ds.st = 0;
    switch (game->ds.df) {
    case NVN_DEPTH_FUNC_LESS: case NVN_DEPTH_FUNC_LEQUAL: s->ds.df = NVN_DEPTH_FUNC_LEQUAL; break;
    case NVN_DEPTH_FUNC_GREATER: case NVN_DEPTH_FUNC_GEQUAL: s->ds.df = NVN_DEPTH_FUNC_GEQUAL; break;
    default: s->ds.df = NVN_DEPTH_FUNC_EQUAL;
    }
}

static struct { Drawn known[PIPELINES]; } P;
void omv_forget_pipelines(void) { memset(&P, 0, sizeof P), new_list(0, 0); }

// NULL: the pipeline is still being made. A model's parts in a row have the same state, so the last one is tried first.
static const Drawn *pipeline_for(const VkPipeState *game, const Moving *m) {
    VkPipeState s;
    drawn_again(game, m, &s);
    const Drawn *last = N.drawn.n ? (const Drawn *)N.drawn.at + N.drawn.n - 1 : NULL;
    if (last && !memcmp(&last->state, &s, sizeof s)) return last;
    uint64_t h = 0, word;
    for (size_t i = 0; i + 8 <= sizeof s; i += 8) memcpy(&word, (const char *)&s + i, 8), h = (h ^ word) * 0x9E3779B97F4A7C15ull, h ^= h >> 32;
    Drawn *k = &P.known[h % PIPELINES];
    if (!k->info || memcmp(&k->state, &s, sizeof s)) {
        const VkPipeInfo *info = NULL;
        int pending = 0;
        VkPipeline p = vk_pipeline_graphics_async(&s, NULL, &info, &pending, 0);
        count.waiting += pending != 0;
        if (pending || !p || !info) return NULL;
        memcpy(&k->state, &s, sizeof s), k->info = info;
    }
    Drawn *d = add(&N.drawn, 1, sizeof *d);
    memcpy(d, k, sizeof *d);
    return d;
}

// ---- its descriptors

// Set s of a pipeline: its bindings and descriptors
typedef struct { uint32_t from, to, desc; } Part;
static uint32_t many(const VkPipeBinding *b) { return b->count ? b->count : 1; }
static uint32_t set_count(const VkPipeInfo *info) { return info->n_sets == 2 ? 2 : 1; }
static uint32_t parts_of(const VkPipeInfo *info, Part part[2]) {       // gives all descriptors
    uint32_t i = 0, n = 0;
    for (uint32_t s = 0; s < 2; s++) {
        part[s] = (Part){i, i, n};
        while (i < info->n_bindings && (s || set_count(info) == 1 || info->bindings[i].set == s)) n += many(&info->bindings[i++]);
        part[s].to = i;
    }
    return n;
}

static VkWriteDescriptorSet write_of(const VkPipeBinding *b, const VkDescSlot *d, VkDescriptorSet to) {
    int image = b->kind == GFX_RES_TEX;
    return (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = to, .dstBinding = b->binding,
        .descriptorCount = many(b), .descriptorType = b->type, .pImageInfo = image ? &d->image : NULL, .pBufferInfo = image ? NULL : &d->buffer};
}

// The size of the picture and what the camera is shifted by this frame, which is no motion
static VkDescriptorBufferInfo size_block(VkExec *ex, const float shift[2]) {
    float in[4] = {(float)ex->depth.width, (float)ex->depth.height, shift[0], shift[1]};
    if (!N.size.at.buffer || memcmp(in, N.size.in, sizeof in)) {
        memcpy(vkt_alloc(vk_exec_transient(ex), sizeof in, &N.size.at.buffer, &N.size.at.offset), in, sizeof in);
        N.size.at.range = sizeof in, memcpy(N.size.in, in, sizeof in);
    }
    return N.size.at;
}

typedef struct { const Before *before; VkDescriptorBufferInfo camera; float shift[2]; } Past;

static VkDescriptorBufferInfo uniform(VkExec *ex, const OmvDraw *d, const Past *past, int stage, int slot) {
    if (stage == NVN_STAGE_FS && slot == FIRST) return size_block(ex, past->shift);
    if (stage == NVN_STAGE_VS && slot >= FIRST + LAST && slot < BANKS + LAST) {
        int bank = slot - LAST;
        if (bank == CAMERA) return past->camera;
        if (past->before->have & BIT(bank)) return past->before->block[bank];
        slot = bank;
    }
    return vkbf_uniform(d->buffers, ex, stage, slot, &(int){0});
}

// 0: it binds what is not made here (buffers it writes, buffer textures)
static int describe(VkExec *ex, const OmvDraw *d, const Past *past, const VkPipeBinding *b, VkDescSlot *out) {
    int stage = b->stage == GFX_STAGE_VS ? NVN_STAGE_VS : NVN_STAGE_FS;
    for (uint32_t k = 0; k < many(b); k++) {
        int slot = b->res ? b->res->slot + (int)k : 0;
        if (b->kind == VK_PIPE_SUPPORT) out[k].buffer = sup_block(d->support, ex);
        else if (b->kind == GFX_RES_UBO) out[k].buffer = uniform(ex, d, past, stage, slot);
        else if (b->kind == GFX_RES_SSBO && !(b->res->flags & 1)) out[k].buffer = vkbf_storage(d->buffers, ex, stage, b->res, 0, &(int){0});
        else if (b->kind == GFX_RES_TEX && b->type != VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER)
            vktd_make(d->textures, ex, &(VktdAsk){b->res, slot >= 0 && slot < 128 ? ex->tex[stage][slot] : 0, 0, stage, 0}, &out[k].image);
        else return 0;
    }
    return 1;
}

// Set s with these descriptors: the last one made, if it is the same
static VkDescriptorSet filled_set(VkExec *ex, const VkPipeInfo *info, uint32_t s, const Part *p, uint32_t desc, uint32_t n) {
    const VkDescSlot *all = N.desc.at;
    VkDescriptorSetLayout layout = s ? info->set_layout1 : info->set_layout;
    if (N.set[s].set && N.set[s].layout == layout && N.set[s].n == n && !memcmp(all + N.set[s].desc, all + desc, n * sizeof *all)) return N.set[s].set;
    VkWriteDescriptorSet w[MOST];
    VkDescriptorSet set = vkt_set(vk_exec_transient(ex), layout, 0, NULL);
    for (uint32_t i = p->from, at = desc; i < p->to; at += many(&info->bindings[i++])) w[i - p->from] = write_of(&info->bindings[i], all + at, set);
    vkUpdateDescriptorSets(vk_ctx()->device, p->to - p->from, w, 0, NULL);
    N.set[s].set = set, N.set[s].layout = layout, N.set[s].desc = desc, N.set[s].n = n;
    return set;
}

static int descriptors(VkExec *ex, const OmvDraw *d, const Past *past, const VkPipeInfo *info, Noted *q) {
    Part part[2];
    uint32_t n = parts_of(info, part), at = N.desc.n, i = 0;
    if (info->n_bindings > MOST) return 0;
    VkDescSlot *out = add(&N.desc, n, sizeof *out);
    memset(out, 0, n * sizeof *out);        // compared as bytes
    for (; i < info->n_bindings && describe(ex, d, past, &info->bindings[i], out); i++) out += many(&info->bindings[i]);
    if (i < info->n_bindings) return N.desc.n = at, 0;
    q->desc = at;
    for (uint32_t s = 0; s < 2; s++)
        if (part[s].to > part[s].from && !(s ? info->push1 : info->push))
            q->set[s] = filled_set(ex, info, s, &part[s], at + part[s].desc, (s ? n : part[1].desc) - part[s].desc);
    return 1;
}

// ---- noting

static uint32_t streams_now(const OmvDraw *d) {
    const VkStreamSet *now = vst_bound(d->streams);
    const VkStreamSet *last = N.streams.n ? (const VkStreamSet *)N.streams.at + N.streams.n - 1 : NULL;
    if (!last || memcmp(last, now, sizeof *now)) memcpy(add(&N.streams, 1, sizeof *now), now, sizeof *now);
    return N.streams.n - 1;
}

static void note_kind(uint32_t banks, uint32_t moved) {
    int i = 0;
    while (i < KINDS && N.kind[i].n && (N.kind[i].banks != banks || N.kind[i].moved != moved)) i++;
    if (i < KINDS) N.kind[i].banks = banks, N.kind[i].moved = moved, N.kind[i].n++;
}

// Solid things of the scene. What does not write the depth (particles, whatever fills the screen) would put its motion on
// the surface behind it.
static int solid(const VkExec *ex, const VkPipeState *s) {
    const VkExecTarget *z = &ex->depth;
    return z->image && z->width >= DLAA_SCENE_MIN_W && z->format == VK_FORMAT_D32_SFLOAT && s->samples <= 1 && !s->raster_discard &&
           s->ds.dt && s->ds.dw;
}

static void note(VkExec *ex, const OmvDraw *d, Noted q) {
    Past past;
    const Moving *m = moving(ex, d->state->vs);
    if (!m) return;
    count.looked_at++;
    uint64_t frame = frame_now();
    if (N.frame != frame || N.fence != ex->fence) new_list(frame, ex->fence);
    if (!vk_dlaa_prev_camera(&past.camera, past.shift)) return;
    if (!(past.before = object_before(ex, m->banks))) return (void)count.still++;
    const Drawn *how = pipeline_for(d->state, m);
    if (!how) return;
    q.drawn = (uint32_t)(how - (const Drawn *)N.drawn.at);
    q.pipeline = __atomic_load_n(&how->info->pipeline, __ATOMIC_ACQUIRE);       // a better one may have come in its place
    if (!q.pipeline || !descriptors(ex, d, &past, how->info, &q)) return;
    q.streams = streams_now(d);
    q.view = vkd_viewport(ex), q.area = vk_exec_scissor(ex);
    q.bias[0] = ex->poly_offset.units, q.bias[1] = ex->poly_offset.clamp, q.bias[2] = ex->poly_offset.factor;
    q.camera = ex->ubo[NVN_STAGE_VS][CAMERA - FIRST].addr, q.pos = ex->pos;
    note_kind(m->banks | BIT(CAMERA), past.before->moved);
    *(Noted *)add(&N.draws, 1, sizeof q) = q;
    count.noted++;
}

void omv_note_draw(VkExec *ex, const OmvDraw *d, const VkDrawIndexedIndirectCommand *cmd, VkBuffer index, VkDeviceSize at, VkIndexType type) {
    if (!vk_mvprev_on() || !d->state || !solid(ex, d->state)) return;
    int s = shut(ex), timed = setup()->timed;
    uint64_t t0 = timed ? kern_now_ns() : 0;
    note(ex, d, (Noted){.cmd = *cmd, .index = index, .index_at = at, .index_type = type});
    if (timed) count.ns_noting += kern_now_ns() - t0;
    open_again(s);
}

void omv_note_blocks(VkExec *ex) {
    if (!vk_mvprev_on()) return;
    int s = shut(ex);
    vk_mvprev_draw(ex);
    open_again(s);
}

// ---- drawing

// What the command buffer has by now
typedef struct {
    const Noted *q;             // the draw before, or NULL
    VkPipelineLayout layout;    // the sets below stand for this one only
    const VkPipeInfo *pushed[2];
    uint32_t desc[2];           // of the pushed set
    VkDescriptorSet set[2];
    int commands;
} Bound;

static void bind_part(VkCommandBuffer cb, Bound *b, const Noted *q, const VkPipeInfo *info, uint32_t s, const Part *p) {
    if (p->to == p->from) return;
    if (q->set[s]) {
        if (b->set[s] == q->set[s]) return;
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, info->layout, s, 1, &q->set[s], 0, NULL);
        b->set[s] = q->set[s], b->pushed[s] = NULL, b->commands++, count.sets++;
        return;
    }
    // Of a set pushed before only what is new
    const VkDescSlot *all = N.desc.at, *now = all + q->desc + p->desc, *was = b->pushed[s] == info ? all + b->desc[s] : NULL;
    VkWriteDescriptorSet w[MOST];
    uint32_t n = 0;
    for (uint32_t i = p->from, k = 0; i < p->to; k += many(&info->bindings[i++]))
        if (!was || memcmp(now + k, was + k, many(&info->bindings[i]) * sizeof *now)) w[n++] = write_of(&info->bindings[i], now + k, VK_NULL_HANDLE);
    if (n) rec_push(vk_pipeline_push_fn(), cb, VK_PIPELINE_BIND_POINT_GRAPHICS, info->layout, s, n, w), b->commands++, count.pushes++;
    b->pushed[s] = info, b->desc[s] = q->desc + p->desc, b->set[s] = VK_NULL_HANDLE;
}

static void draw(VkCommandBuffer cb, Bound *b, const Noted *q) {
    const Noted *p = b->q;
    const Drawn *how = (const Drawn *)N.drawn.at + q->drawn;
    Part part[2];
#define NEW(field) (!p || memcmp(&p->field, &q->field, sizeof p->field))
    if (NEW(pipeline)) vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, q->pipeline), b->commands++, count.pipelines++;
    if (NEW(drawn)) vk_pipeline_set_dynamic(cb, &how->state), b->commands++;
    if (NEW(view)) vkCmdSetViewportWithCount(cb, 1, &q->view), b->commands++;
    if (NEW(area)) vkCmdSetScissorWithCount(cb, 1, &q->area), b->commands++;
    if (NEW(bias)) vkCmdSetDepthBias(cb, q->bias[0], q->bias[1], q->bias[2]), b->commands++;
    // Set 1 first: with a new layout the validation layer otherwise goes on with the pushed set of the one before
    // (vk_binds.c settle_all).
    parts_of(how->info, part);
    if (b->layout != how->info->layout) b->layout = how->info->layout, memset(b->pushed, 0, sizeof b->pushed), memset(b->set, 0, sizeof b->set);
    for (uint32_t s = 2; s--;) bind_part(cb, b, q, how->info, s, &part[s]);
    if (NEW(streams)) {
        const VkStreamSet *v = (const VkStreamSet *)N.streams.at + q->streams;
        vkCmdBindVertexBuffers2(cb, 0, VST_N, v->buffer, v->offset, v->size, vk_pipeline_vertex_input_dynamic() ? NULL : v->stride);
        b->commands++, count.buffers++;
    }
    if (NEW(index) || NEW(index_at) || NEW(index_type)) vkCmdBindIndexBuffer(cb, q->index, q->index_at, q->index_type), b->commands++;
#undef NEW
    vkCmdDrawIndexed(cb, q->cmd.indexCount, q->cmd.instanceCount, q->cmd.firstIndex, q->cmd.vertexOffset, q->cmd.firstInstance);
    b->commands++, b->q = q;
}

static void say_counts(void) {
    if (++count.lists % EVERY) return;
    double f = EVERY;
    rt_log("vk: motion of objects, a frame: %.0f draws looked at, %.0f of them still, %.0f noted, %.1f through another camera, %.1f waited "
           "for a shader or pipeline; %.0f pipelines, %.0f pushes, %.0f sets, %.0f vertex buffers bound; %llu shaders without the scene's camera",
           (double)count.looked_at / f, (double)count.still / f, (double)count.noted / f, (double)count.other_camera / f, (double)count.waiting / f,
           (double)count.pipelines / f, (double)count.pushes / f, (double)count.sets / f, (double)count.buffers / f, (unsigned long long)count.no_camera);
    char line[600] = "";
    for (int b = FIRST, n = 0; b < BANKS && n < 500; b++) {
        const uint64_t *w = count.found[b];
        if (w[0] + w[1] + w[2] + w[3])
            n += snprintf(line + n, sizeof line - (size_t)n, "; c%d: %.0f the same, %.0f beside, %.0f nearer, %.0f none, %.1f refused", b,
                          (double)w[MVPREV_SELF] / f, (double)w[MVPREV_SIDE] / f, (double)w[MVPREV_NEARER] / f, (double)w[MVPREV_NONE] / f,
                          (double)count.refused[b] / f);
    }
    rt_log("vk: motion of objects, last frame's blocks a frame%s", line);
    if (count.compared) rt_log("vk: motion of objects: %llu blocks compared with the game's other copy, %llu differ", (unsigned long long)count.compared, (unsigned long long)count.differing);
    if (setup()->timed) rt_log("vk: motion of objects: %.3f ms a frame noting, %.3f ms drawing", (double)count.ns_noting / f / 1e6, (double)count.ns_drawing / f / 1e6);
    uint64_t lists = count.lists, shaders = count.no_camera;
    memset(&count, 0, sizeof count), count.lists = lists, count.no_camera = shaders;
}

static int draw_list(VkExec *ex, uint64_t camera, VkImageView motion, VkImageView depth, uint32_t w, uint32_t h) {
    say_counts();
    if (N.frame != frame_now() || N.fence != ex->fence || !setup()->record) return new_list(0, 0), 0;
    last_kinds[0] = 0;
    for (int i = 0, n = 0; i < KINDS && N.kind[i].n && n < (int)sizeof last_kinds - 40; i++)
        n += snprintf(last_kinds + n, sizeof last_kinds - (size_t)n, " %#x/%#x:%u", N.kind[i].banks, N.kind[i].moved, N.kind[i].n);
    Bound b = {0};
    const VkRenderingAttachmentInfo to[2] = {
        {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = motion, .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
         .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE},
        {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = depth, .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
         .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE}};
    for (const Noted *q = N.draws.at, *end = q + N.draws.n; q < end; q++) {
        if (ex->chunked && q->pos > ex->pos) continue;      // of a later chunk, which was quicker
        if (q->camera != camera) { count.other_camera++; continue; }
        if (!b.q) vkCmdBeginRendering(ex->cb, &(VkRenderingInfo){.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea.extent = {w, h},
            .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &to[0], .pDepthAttachment = &to[1]});
        draw(ex->cb, &b, q);
    }
    new_list(0, 0);
    if (!b.q) return 0;
    vkCmdEndRendering(ex->cb);
    ex->recorded += b.commands + 2;
    vk_exec_draw_new_cb(ex), ex->dirty = VK_EXEC_DIRTY_ALL;
    return 1;
}

int omv_draw_noted(VkExec *ex, uint64_t camera, VkImageView motion, VkImageView depth, uint32_t w, uint32_t h) {
    int s = shut(ex), timed = setup()->timed;
    uint64_t t0 = timed ? kern_now_ns() : 0;
    int drew = draw_list(ex, camera, motion, depth, w, h);
    if (timed) count.ns_drawing += kern_now_ns() - t0;
    open_again(s);
    return drew;
}
