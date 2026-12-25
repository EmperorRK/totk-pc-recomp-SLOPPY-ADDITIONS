#include "vk_shader_sel.h"
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_views.h"

enum { SETS = 512, WAYS = 4, VARIANTS = 4, STAGES = 3 };
enum { TEX, IMG };

// All a shader is chosen by, compared as bytes; the types of slots the code does not ask about are 0.
typedef struct {
    uint8_t type[2][32];        // TEX, IMG: GFX_TEX_*
    uint8_t io[16];             // GFX_TYPE_* of the vertex attributes, or of the 8 colour targets
    uint16_t local[3];          // compute: the group size
    uint8_t last_frame, unused;
} Facts;
_Static_assert(sizeof(Facts) == 88, "no padding");

typedef struct { Facts facts; const GfxShader *sh; const GfxShaderRes *tex; int ntex, writes; } Variant;
typedef struct { uint32_t reads, learned; Variant v[VARIANTS]; } Stage;   // v: most recently used first
typedef struct { uint64_t serial, used; Stage stage[STAGES]; } Program;
typedef struct { uint64_t handle, token; uint32_t gen; uint8_t type, valid; } Slot;

struct VksSel {
    uint64_t clock, lookups;
    Slot slot[STAGES][2][32];
    struct {                    // the last vks_pair
        uint64_t serial;
        uint32_t gen, binds;    // binds: VkExec.tex_serial
        uint8_t valid, io[2][16];
        const GfxShaderRes *tex;
        int ntex, writes;
        VksPair p;
    } last;
    Program prog[SETS][WAYS];
};

static int index_of(int st) { return st == NVN_STAGE_VS ? 0 : st == NVN_STAGE_FS ? 1 : 2; }

static int memo_mode(void) {    // 0 off, 1 on, 2 check: every hit is looked up again and compared
    static int mode = -1;
    if (mode < 0) {
        const char *e = cfg_value("TOTK_SHADER_MEMO");
        mode = !strcmp(e, "check") ? 2 : strcmp(e, "0") != 0;
    }
    return mode;
}

static VksSel *sel_of(VkExec *ex) {
    if (!ex->sel && !(ex->sel = calloc(1, sizeof *ex->sel))) rt_fatal("vk: out of memory (shader table)");
    return ex->sel;
}

void vks_free(VkExec *ex) { free(ex->sel), ex->sel = NULL; }

int vks_code(const VkExec *ex, int st, const uint8_t **code, uint32_t *len, uint32_t *c1) {
    const p_prog_stage *s = &ex->prog_st[index_of(st)];
    if (!ex->prog || !s->ctl) return 0;
    *code = s->code, *len = s->len, *c1 = s->c1;
    return 1;
}

// ---- programs known to any context

#define KNOWN_BITS 15
#define KNOWN_WAYS 4
static struct Known { uint64_t key; const GfxShader *sh; } known[1 << KNOWN_BITS][KNOWN_WAYS];   // read without the lock
static PlatMutex known_lock = PLAT_MUTEX_INIT;

static uint64_t known_key(uint64_t serial, int st) { return serial * 4 + (uint64_t)index_of(st) + 1; }

int vks_known(uint64_t serial, int st, const GfxShader **sh) {
    uint64_t key = known_key(serial, st);
    struct Known *set = known[key * 0x9E3779B97F4A7C15ull >> (64 - KNOWN_BITS)];
    for (int w = 0; serial && w < KNOWN_WAYS; w++) {
        if (__atomic_load_n(&set[w].key, __ATOMIC_ACQUIRE) != key) continue;
        *sh = __atomic_load_n(&set[w].sh, __ATOMIC_ACQUIRE);
        return __atomic_load_n(&set[w].key, __ATOMIC_ACQUIRE) == key;   // not replaced meanwhile
    }
    return 0;
}

static void make_known(uint64_t serial, int st, const GfxShader *sh) {
    static int chunks = -1;     // only a chunked replay asks
    const GfxShader *have;
    if (chunks < 0) chunks = cfg_int("TOTK_REPLAY_WORKERS") > 0;
    if (!chunks || !serial || (vks_known(serial, st, &have) && (have || !sh))) return;   // one that works replaces none
    uint64_t key = known_key(serial, st);
    struct Known *set = known[key * 0x9E3779B97F4A7C15ull >> (64 - KNOWN_BITS)], *e = set;
    plat_mutex_lock(&known_lock);
    for (int w = 0; w < KNOWN_WAYS; w++) {
        if (set[w].key == key) {
            e = &set[w];
            break;
        }
        if (set[w].key < e->key) e = &set[w];   // a free one, else the oldest program
    }
    __atomic_store_n(&e->key, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&e->sh, sh, __ATOMIC_SEQ_CST);
    __atomic_store_n(&e->key, key, __ATOMIC_SEQ_CST);
    plat_mutex_unlock(&known_lock);
}

// ---- facts

static const uint8_t *io_types(VkExec *ex, int fs) {   // VkExec.ans_ok: until a write to what they come from
    uint8_t *out = fs ? ex->ans_frag : ex->ans_attr;
    if (!(ex->ans_ok >> fs & 1)) {
        GfxShaderAnswers a;
        vk_pipeline_answers(&ex->pipe, fs ? NULL : &a, fs ? &a : NULL);
        if (fs) memcpy(out, a.frag_out_type, sizeof ex->ans_frag);
        else memcpy(out, a.attr_type, sizeof ex->ans_attr);
        ex->ans_ok |= (uint8_t)(1 << fs);
    }
    return out;
}

static uint8_t resolve_type(uint64_t h) {   // texture lock held
    view_t v;
    int hv;
    const VkTexImage *img = h ? vk_texture_by_id_locked((int)(h & 0xfffff), &v, &hv) : NULL;
    return img ? (uint8_t)vkv_gfx_type(img, &v, hv) : 0;
}

static void facts_of(VkExec *ex, VksSel *S, int st, uint32_t reads, int last_frame, Facts *f) {
    int i = index_of(st), locked = 0;
    memset(f, 0, sizeof *f);
    if (st == NVN_STAGE_VS) memcpy(f->io, io_types(ex, 0), sizeof ex->ans_attr);
    else if (st == NVN_STAGE_FS) memcpy(f->io, io_types(ex, 1), sizeof ex->ans_frag);
    else
        for (int k = 0; k < 3; k++) {
            uint32_t n;
            memcpy(&n, ex->prog_st[i].ctl + 0x748 + 4 * k, 4);
            f->local[k] = (uint16_t)(n ? n : 1);
        }
    f->last_frame = (uint8_t)last_frame;
    uint32_t gen = vk_texture_slots_gen();
    for (uint32_t m = reads; m; m &= m - 1) {
        int n = __builtin_ctz(m);
        for (int k = TEX; k <= IMG; k++) {
            Slot *s = &S->slot[i][k][n];
            uint64_t h = k == TEX ? ex->tex[st][n] : ex->img[st][n];
            if (!s->valid || s->handle != h || vks_moves(ex, h) || !vks_still(&s->gen, s->token, h, gen)) {
                uint64_t token = vks_token(h);
                if (!locked) vk_texture_lock(), locked = 1, S->lookups++;
                *s = (Slot){h, token, gen, resolve_type(h), token != 0};
            }
            f->type[k][n] = s->type;
        }
    }
    if (locked) vk_texture_unlock();
}

static const GfxShader *look_up(const VkExec *ex, int st, const Facts *f, int how, int *pending) {
    const p_prog_stage *s = &ex->prog_st[index_of(st)];
    int gs = st == NVN_STAGE_VS ? GFX_STAGE_VS : st == NVN_STAGE_FS ? GFX_STAGE_FS : GFX_STAGE_CS;
    GfxShaderAnswers a;
    memset(&a, 0, sizeof a);
    memcpy(a.tex_type, f->type[TEX], sizeof f->type[TEX]), memcpy(a.img_type, f->type[IMG], sizeof f->type[IMG]);
    if (st == NVN_STAGE_VS) memcpy(a.attr_type, f->io, sizeof ex->ans_attr);
    if (st == NVN_STAGE_FS) memcpy(a.frag_out_type, f->io, sizeof ex->ans_frag);
    memcpy(a.local, f->local, sizeof a.local);
    a.mvprev = f->last_frame;
    if (how == VKS_AWAIT) return gfx_shader_await(gs, s->ctl, s->code, s->len, &a);
    if (how == VKS_LATER && (f->last_frame || vk_pipeline_async_on())) return gfx_shader_get_async(gs, s->ctl, s->code, s->len, &a, pending);
    return gfx_shader_get(gs, s->ctl, s->code, s->len, NULL, &a);
}

// ---- the table

static int may_write(const GfxShader *sh) {
    const GfxShaderRes *r;
    if (!sh) return 0;
    if (gfx_shader_resources(sh, GFX_RES_IMG, &r)) return 1;
    for (int n = gfx_shader_resources(sh, GFX_RES_SSBO, &r); n-- > 0;)
        if (r[n].flags & 1) return 1;
    return 0;
}

static Program *program(VksSel *S, uint64_t serial) {
    Program *set = S->prog[serial * 0x9E3779B97F4A7C15ull >> 55], *p = set;
    for (int w = 0; w < WAYS; w++) {
        if (set[w].serial == serial) {
            set[w].used = ++S->clock;
            return &set[w];
        }
        if (set[w].used < p->used) p = &set[w];
    }
    memset(p, 0, sizeof *p);
    p->serial = serial, p->used = ++S->clock;
    return p;
}

static uint32_t reads_of(const Stage *g) { return g->learned ? g->reads : ~0u; }

uint32_t vks_reads(const VkExec *ex, int st) {
    const Program *set = ex->sel ? ex->sel->prog[ex->prog_serial * 0x9E3779B97F4A7C15ull >> 55] : NULL;
    for (int w = 0; set && w < WAYS; w++)
        if (ex->prog_serial && set[w].serial == ex->prog_serial) return reads_of(&set[w].stage[index_of(st)]);
    return ~0u;
}

// The variant of the bound program's stage, made when it is new. NULL: *failed or *pending, or the program has no serial
// to keep it under (*sh).
static const Variant *variant(VkExec *ex, int st, int how, int last_frame, const GfxShader **sh, int *pending) {
    VksSel *S = sel_of(ex);
    uint64_t serial = ex->prog_serial;
    Stage *g = serial ? &program(S, serial)->stage[index_of(st)] : NULL;
    Facts f;
    facts_of(ex, S, st, g ? reads_of(g) : ~0u, last_frame, &f);
    for (int i = 0; g && i < VARIANTS && g->v[i].sh; i++) {
        if (memcmp(&g->v[i].facts, &f, sizeof f)) continue;
        if (i) {
            Variant hit = g->v[i];
            memmove(&g->v[1], &g->v[0], (size_t)i * sizeof hit);
            g->v[0] = hit;
        }
        *sh = g->v[0].sh;
        if (memo_mode() == 2 && look_up(ex, st, &f, VKS_NOW, NULL) != *sh)
            rt_fatal("vk: the kept shader of program %llu stage %d differs from a lookup", (unsigned long long)serial, st);
        make_known(serial, st, *sh);
        return &g->v[0];
    }
    *sh = look_up(ex, st, &f, how, pending);
    if (*pending) return NULL;
    make_known(serial, st, *sh);
    if (!*sh) {
        static int told;
        if (!__atomic_exchange_n(&told, 1, __ATOMIC_RELAXED))
            rt_log("vk: a stage %d shader of program %llu failed to translate: draws with it are skipped (logged once)", st,
                   (unsigned long long)serial);
        return NULL;
    }
    if (!g) return NULL;
    if (!g->learned) {          // from now on only the slots its translation asked about matter
        g->reads = gfx_shader_slot_mask(*sh), g->learned = 1;
        for (int n = 0; n < 32; n++)
            if (!(g->reads >> n & 1)) f.type[TEX][n] = f.type[IMG][n] = 0;
    }
    memmove(&g->v[1], &g->v[0], (VARIANTS - 1) * sizeof g->v[0]);
    g->v[0] = (Variant){.facts = f, .sh = *sh, .writes = may_write(*sh)};
    g->v[0].ntex = gfx_shader_resources(*sh, GFX_RES_TEX, &g->v[0].tex);
    return &g->v[0];
}

const GfxShader *vks_shader(VkExec *ex, int st, int how, int last_frame, int *present, int *pending) {
    const GfxShader *sh = NULL;
    int none = 0;
    if (!pending) pending = &none;
    *pending = 0;
    *present = ex->prog && ex->prog_st[index_of(st)].ctl;
    if (*present) variant(ex, st, how, last_frame, &sh, pending);
    else if (ex->prog) make_known(ex->prog_serial, st, NULL);
    return *pending ? NULL : sh;
}

int vks_pair(VkExec *ex, VksPair *p) {
    VksSel *S = sel_of(ex);
    typeof(S->last) *L = &S->last;
    // Read before the lookups it stands for. In a chunk the pass too: a slot may resolve otherwise from there on.
    uint32_t gen = vk_texture_slots_gen() + (ex->chunked ? ex->pass_serial : 0);
    int memo = memo_mode();
    int same = memo && L->valid && L->serial == ex->prog_serial && ex->prog && L->gen == gen && L->binds == ex->tex_serial &&
               !memcmp(L->io[0], io_types(ex, 0), sizeof ex->ans_attr) && !memcmp(L->io[1], io_types(ex, 1), sizeof ex->ans_frag);
    if (same && memo == 1) {
        *p = L->p;
        return 1;
    }
    VksPair was = L->p;
    const Variant *v = NULL, *f = NULL;
    L->valid = 0;
    memset(p, 0, sizeof *p);
    p->has_vs = ex->prog && ex->prog_st[0].ctl, p->has_fs = ex->prog && ex->prog_st[1].ctl;
    if (p->has_vs) v = variant(ex, NVN_STAGE_VS, VKS_LATER, 0, &p->vs, &p->vs_wait);
    else if (ex->prog) make_known(ex->prog_serial, NVN_STAGE_VS, NULL);
    if (p->has_fs) f = variant(ex, NVN_STAGE_FS, VKS_LATER, 0, &p->fs, &p->fs_wait);
    else if (ex->prog) make_known(ex->prog_serial, NVN_STAGE_FS, NULL);
    if (p->vs_wait) p->vs = NULL;
    if (p->fs_wait) p->fs = NULL;
    if (same && (was.vs != p->vs || was.fs != p->fs || was.has_fs != p->has_fs))
        rt_fatal("vk: the shaders kept from the last draw of program %llu differ from a lookup", (unsigned long long)ex->prog_serial);
    if (!v || (p->has_fs && !f)) return 0;
    L->valid = 1, L->serial = ex->prog_serial, L->gen = gen, L->binds = ex->tex_serial, L->p = *p;
    memcpy(L->io[0], ex->ans_attr, sizeof ex->ans_attr);
    memcpy(L->io[1], io_types(ex, 1), sizeof ex->ans_frag);
    L->tex = f ? f->tex : NULL, L->ntex = f ? f->ntex : 0;
    L->writes = v->writes || (f && f->writes);
    return 0;
}

int vks_textures(const VkExec *ex, const GfxShader *fs, const GfxShaderRes **res) {
    const VksSel *S = ex->sel;
    if (!S || !S->last.valid || S->last.p.fs != fs) return gfx_shader_resources(fs, GFX_RES_TEX, res);
    *res = S->last.tex;
    return S->last.ntex;
}

int vks_writes(const VkExec *ex, const GfxShader *vs, const GfxShader *fs) {
    const VksSel *S = ex->sel;
    if (S && S->last.valid && S->last.p.vs == vs && S->last.p.fs == fs) return S->last.writes;
    return may_write(vs) || may_write(fs);
}

uint64_t vks_take_lookups(VkExec *ex) {
    uint64_t n = ex->sel ? ex->sel->lookups : 0;
    if (n) ex->sel->lookups = 0;
    return n;
}
