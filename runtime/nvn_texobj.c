// Textures, texture views, samplers and the descriptor pools that number them.
//
// A texture is a description plus an address in a pool; its texels are the pool's bytes. Initialize works out the layout
// (nvn_tex.c) and gives the object a serial, by which records and the back end know it from then on.
#include <stdlib.h>
#include <string.h>

#include "nvn_call.h"
#include "nvn_hmap.h"
#include "nvn_tex.h"
#include "platform/platform.h"

// ---- descriptor pools: the back end keeps one table for all of them
static void init_descriptor_pool(Cpu *c, const char *kind) {   // (descriptors, memory pool, offset, count)
    *ARG_OBJ(dpool_t) = (dpool_t){.pool = arg_p(c, 1), .off = (int64_t)arg_x(c, 2), .n = ARG_I(3)};
    NVN_LOG("%s n=%d", kind, ARG_I(3));
    ret_x(c, 1);
}
NVN_PROC(nvnTexturePoolInitialize) { init_descriptor_pool(c, "TexturePool"); }
NVN_PROC(nvnSamplerPoolInitialize) { init_descriptor_pool(c, "SamplerPool"); }
NVN_NOP(nvnTexturePoolFinalize)
NVN_NOP(nvnSamplerPoolFinalize)
NVN_GETP(nvnTexturePoolGetMemoryPool, dpool_t, pool)
NVN_GETP(nvnSamplerPoolGetMemoryPool, dpool_t, pool)
NVN_GET64(nvnTexturePoolGetMemoryOffset, dpool_t, off)
NVN_GET64(nvnSamplerPoolGetMemoryOffset, dpool_t, off)
NVN_GET(nvnTexturePoolGetSize, dpool_t, n)
NVN_GET(nvnSamplerPoolGetSize, dpool_t, n)
NVN_PROC(nvnTexturePoolRegisterTexture) {        // (pool, index, texture, view or NULL)
    gfx_backend()->texture_register(ARG_I(1), arg_p(c, 2), arg_p(c, 3));
}
NVN_PROC(nvnSamplerPoolRegisterSampler) {        // (pool, index, sampler)
    gfx_backend()->sampler_register(ARG_I(1), &((const samp_t *)arg_p(c, 2))->p);
}

// ---- texture builder
NVN_PROC(nvnTextureBuilderSetDefaults) {         // the device stays, as in every builder
    tex_builder_t *b = ARG_OBJ(tex_builder_t);
    NVNdevice *dev = b->dev;
    memset(b, 0, sizeof *b);
    b->dev = dev;
    b->d.target = NVN_TEXTURE_TARGET_2D;
    b->d.width = b->d.height = b->d.depth = b->d.levels = 1;
    b->d.swizzle_r = NVN_TEXTURE_SWIZZLE_R, b->d.swizzle_g = NVN_TEXTURE_SWIZZLE_G;
    b->d.swizzle_b = NVN_TEXTURE_SWIZZLE_B, b->d.swizzle_a = NVN_TEXTURE_SWIZZLE_A;
}
NVN_SETP(nvnTextureBuilderSetDevice, tex_builder_t, dev)
NVN_SET(nvnTextureBuilderSetFlags, tex_builder_t, d.flags)
NVN_SET(nvnTextureBuilderSetTarget, tex_builder_t, d.target)
NVN_SET(nvnTextureBuilderSetFormat, tex_builder_t, d.format)
NVN_SET(nvnTextureBuilderSetWidth, tex_builder_t, d.width)
NVN_SET(nvnTextureBuilderSetHeight, tex_builder_t, d.height)
NVN_SET(nvnTextureBuilderSetDepth, tex_builder_t, d.depth)
NVN_SET(nvnTextureBuilderSetLevels, tex_builder_t, d.levels)
NVN_SET(nvnTextureBuilderSetSamples, tex_builder_t, d.samples)
NVN_SET(nvnTextureBuilderSetStride, tex_builder_t, d.stride)
static void set_size(nvn_texdesc *d, uint32_t w, uint32_t h, uint32_t z) { d->width = w, d->height = h, d->depth = z; }
NVN_PROC(nvnTextureBuilderSetSize1D) { set_size(&ARG_OBJ(tex_builder_t)->d, ARG_U(1), 1, 1); }
NVN_PROC(nvnTextureBuilderSetSize2D) { set_size(&ARG_OBJ(tex_builder_t)->d, ARG_U(1), ARG_U(2), 1); }
NVN_PROC(nvnTextureBuilderSetSize3D) { set_size(&ARG_OBJ(tex_builder_t)->d, ARG_U(1), ARG_U(2), ARG_U(3)); }

static uint8_t swizzle_arg(const Cpu *c, int n, const char *what) {
    uint32_t s = ARG_U(n);
    if (s > NVN_TEXTURE_SWIZZLE_A) rt_fatal("nvn: invalid %s swizzle %u", what, s);
    return (uint8_t)s;
}
NVN_PROC(nvnTextureBuilderSetSwizzle) {
    nvn_texdesc *d = &ARG_OBJ(tex_builder_t)->d;
    d->swizzle_r = swizzle_arg(c, 1, "texture"), d->swizzle_g = swizzle_arg(c, 2, "texture");
    d->swizzle_b = swizzle_arg(c, 3, "texture"), d->swizzle_a = swizzle_arg(c, 4, "texture");
}
NVN_PROC(nvnTextureBuilderSetDepthStencilMode) { // the stencil plane is reached through a view (see below)
    if (ARG_U(1) != NVN_TEXTURE_DEPTH_STENCIL_MODE_DEPTH) rt_fatal("nvn: stencil-plane texture sampling is not implemented");
}
NVN_PROC(nvnTextureBuilderSetStorage) {          // (builder, pool, offset)
    tex_builder_t *b = ARG_OBJ(tex_builder_t);
    b->pool = arg_p(c, 1);
    b->off = (int64_t)arg_x(c, 2);
    // Says when a run first puts a texture past each GiB of a pool: 1.2.1 reaches past 4 GiB only with its patched
    // 64-bit offsets (recomp/patches-v121.txt, set pool64), so the log shows whether a run tried.
    static int64_t furthest;
    int64_t gib = b->off >> 30;
    if (gib <= __atomic_load_n(&furthest, __ATOMIC_RELAXED)) return;
    __atomic_store_n(&furthest, gib, __ATOMIC_RELAXED);
    rt_log("nvn: texture storage at pool offset %#llx (past %lld GiB)", (unsigned long long)b->off, (long long)gib);
}
NVN_PROC(nvnTextureBuilderSetPackagedTextureLayout) {   // (builder, layout or NULL)
    tex_builder_t *b = ARG_OBJ(tex_builder_t);
    const NVNpackagedTextureLayout *l = arg_p(c, 1);
    b->has_layout = l != NULL;
    b->d.pkg_block_h = 0;
    if (!l) return;
    memcpy(b->layout, l->layout, sizeof b->layout);
    b->d.pkg_block_h = l->layout[0] + 1;
}
NVN_SETP(nvnTextureBuilderSetPackagedTextureData, tex_builder_t, pkg_data)

static nvn_texlayout layout_of(const nvn_texdesc *d) {
    nvn_texlayout l;
    nvn_tex_layout(d, &l);
    return l;
}
NVN_PROC(nvnTextureBuilderGetStorageSize) {
    const nvn_texdesc *d = &ARG_OBJ(tex_builder_t)->d;
    nvn_texlayout l = layout_of(d);
    if (!l.bpb) rt_log("nvn: TextureBuilderGetStorageSize: unknown format %#x", d->format);
    ret_x(c, l.size);
}
NVN_PROC(nvnTextureBuilderGetStorageAlignment) { ret_x(c, layout_of(&ARG_OBJ(tex_builder_t)->d).align); }

// ---- textures
// The live texture at each storage address. The game initializes its frame buffers again every frame in the same memory
// and never registers them again: on the console a registered descriptor names the memory, so it stays good. Here it
// names a serial, and the back end finds that serial's successor through this table (nvn_tex_live_at).
static PlatMutex live_lock = PLAT_MUTEX_INIT;
static nvn_hmap live = {.klen = sizeof(uint8_t *)};   // storage address -> tex_t

int nvn_tex_live_at(const void *mem, tex_t *out) {
    if (!mem) return 0;
    plat_mutex_lock_shared(&live_lock);
    const tex_t *t = nvn_hm_get(&live, &mem);
    if (t) *out = *t;
    plat_mutex_unlock_shared(&live_lock);
    return t != NULL;
}

static void texture_begins(const tex_t *t) {
    if (!t->mem) return;
    tex_t *copy = malloc(sizeof *copy);
    if (!copy) rt_fatal("nvn: out of memory for the live texture table");
    *copy = *t;
    plat_mutex_lock(&live_lock);
    void *before = nvn_hm_put(&live, &t->mem, copy);
    plat_mutex_unlock(&live_lock);
    free(before);
}

static void texture_ends(const tex_t *t) {
    tex_t *copy = NULL;
    if (t->mem) {
        plat_mutex_lock(&live_lock);
        copy = nvn_hm_get(&live, &t->mem);
        if (copy && copy->serial == t->serial) nvn_hm_del(&live, &t->mem);
        else copy = NULL;                        // another texture took the memory over since
        plat_mutex_unlock(&live_lock);
    }
    free(copy);
    gfx_backend()->texture_release(t);
}

static int texture_is_live(const tex_t *t) { return t->magic == NVN_TEX_MAGIC && t->serial; }

// Packaged texels are already in the texture's layout. A game that streams them straight into the storage passes the
// storage itself, and then there is nothing to copy. The log shows both kinds at each power of two.
static void take_packaged_data(const tex_t *t, const void *data) {
    static uint64_t taken, in_place;
    if (!t->mem || nvn_gpu_only((uintptr_t)t->mem)) rt_fatal("nvn: packaged texture data without CPU-visible storage");
    if (data == t->mem) __atomic_add_fetch(&in_place, 1, __ATOMIC_RELAXED);
    else memcpy(t->mem, data, (size_t)t->L.size);
    uint64_t n = __atomic_add_fetch(&taken, 1, __ATOMIC_RELAXED);
    if (!(n & (n - 1)))
        rt_log("nvn: packaged texture data: %llu initializations, %llu onto their own storage (copy skipped)",
               (unsigned long long)n, (unsigned long long)__atomic_load_n(&in_place, __ATOMIC_RELAXED));
    nvn_guest_written((uintptr_t)t->mem, t->L.size);
}

NVN_PROC(nvnTextureInitialize) {                 // (texture, builder)
    tex_t *t = ARG_OBJ(tex_t);
    const tex_builder_t *b = arg_p(c, 1);
    if (texture_is_live(t)) {
        NVN_LOG("texture %p initialized again without Finalize (serial %llu released)", (void *)t, (unsigned long long)t->serial);
        texture_ends(t);
    }
    memset(t, 0, sizeof *t);
    t->magic = NVN_TEX_MAGIC;
    t->d = b->d;
    t->L = layout_of(&b->d);
    t->has_layout = b->has_layout;
    memcpy(t->layout, b->layout, sizeof t->layout);
    t->pool = b->pool;
    t->off = b->off;
    if (b->pool) {
        t->pool_flags = (uint16_t)b->pool->flags;
        if (b->pool->mem) t->mem = b->pool->mem + b->off;
    }
    if (b->pkg_data) take_packaged_data(t, b->pkg_data);
    t->serial = nvn_new_serial();
    texture_begins(t);
    NVN_LOG("Texture %p %ux%ux%u lv%u fmt=%#x tgt=%d flags=%#x size=%#llx", (void *)t, t->d.width, t->d.height, t->d.depth,
            t->d.levels, t->d.format, t->d.target, t->d.flags, (unsigned long long)t->L.size);
    ret_x(c, 1);
}
NVN_PROC(nvnTextureFinalize) {
    tex_t *t = ARG_OBJ(tex_t);
    if (texture_is_live(t)) texture_ends(t);
    t->magic = 0;
}
NVN_PROC(nvnTextureCompare) {                    // the same description at the same place
    const tex_t *a = arg_p(c, 0), *b = arg_p(c, 1);
    ret_x(c, a->mem == b->mem && !memcmp(&a->d, &b->d, sizeof a->d));
}

// ---- what builder and texture both answer
// Texel storage is plain bytes in a pool and read by its description, so there is one storage class, and 0 for buffers.
static uint64_t storage_class(const nvn_texdesc *d) { return d->target != NVN_TEXTURE_TARGET_BUFFER; }
static void out_swizzle(const Cpu *c, const nvn_texdesc *d) {
    OUT_I(1, d->swizzle_r), OUT_I(2, d->swizzle_g), OUT_I(3, d->swizzle_b), OUT_I(4, d->swizzle_a);
}
#define TEXTURE_QUERIES(Prefix, T)                                                                                    \
    NVN_GET(Prefix##GetFlags, T, d.flags)                                                                             \
    NVN_GET(Prefix##GetTarget, T, d.target)                                                                           \
    NVN_GET(Prefix##GetFormat, T, d.format)                                                                           \
    NVN_GET(Prefix##GetWidth, T, d.width)                                                                             \
    NVN_GET(Prefix##GetHeight, T, d.height)                                                                           \
    NVN_GET(Prefix##GetDepth, T, d.depth)                                                                             \
    NVN_GET(Prefix##GetLevels, T, d.levels)                                                                           \
    NVN_GET(Prefix##GetSamples, T, d.samples)                                                                         \
    NVN_GET(Prefix##GetStride, T, d.stride)                                                                           \
    NVN_GETP(Prefix##GetMemoryPool, T, pool)                                                                          \
    NVN_GET64(Prefix##GetMemoryOffset, T, off)                                                                        \
    NVN_ZERO(Prefix##GetDepthStencilMode)              /* DEPTH, the only one a texture itself can have */            \
    NVN_ZERO(Prefix##GetZCullStorageSize)              /* no depth cull cache, no storage for one */                  \
    NVN_PROC(Prefix##GetStorageClass) { ret_x(c, storage_class(&ARG_OBJ(T)->d)); }                                    \
    NVN_PROC(Prefix##GetSwizzle) { out_swizzle(c, &ARG_OBJ(T)->d); }
TEXTURE_QUERIES(nvnTextureBuilder, tex_builder_t)
TEXTURE_QUERIES(nvnTexture, tex_t)
NVN_GETP(nvnTextureBuilderGetDevice, tex_builder_t, dev)
NVN_GETP(nvnTextureBuilderGetPackagedTextureData, tex_builder_t, pkg_data)
NVN_GET(nvnTextureGetStorageSize, tex_t, L.size)
NVN_GETP(nvnTextureGetTextureAddress, tex_t, mem)
NVN_GET64(nvnTextureGetDebugID, tex_t, serial)
NVN_YES(nvnTextureGetRawStorageClass)            // the game's call sites expect 1 and mark the texture otherwise

// ---- views
NVN_CLEAR(nvnTextureViewSetDefaults, view_t)
static uint32_t view_arg(const Cpu *c, int n, uint32_t most, const char *what) {
    uint32_t v = ARG_U(n);
    if (v > most) rt_fatal("nvn: texture view %s %d", what, (int)v);
    return v;
}
NVN_PROC(nvnTextureViewSetLevels) {              // (view, first, count)
    view_t *v = ARG_OBJ(view_t);
    v->base_level = view_arg(c, 1, UINT8_MAX, "level"), v->nlevels = view_arg(c, 2, UINT8_MAX, "levels");
    v->set_levels = 1;
}
NVN_PROC(nvnTextureViewSetLayers) {              // (view, first, count)
    view_t *v = ARG_OBJ(view_t);
    v->min_layer = view_arg(c, 1, UINT16_MAX, "layer"), v->nlayers = view_arg(c, 2, UINT16_MAX, "layers");
    v->set_layers = 1;
}
NVN_PROC(nvnTextureViewSetFormat) {
    view_t *v = ARG_OBJ(view_t);
    v->format = view_arg(c, 1, UINT16_MAX, "format");
    v->set_format = 1;
}
NVN_PROC(nvnTextureViewSetTarget) {
    view_t *v = ARG_OBJ(view_t);
    v->target = view_arg(c, 1, UINT8_MAX, "target");
    v->set_target = 1;
}
NVN_PROC(nvnTextureViewSetSwizzle) {
    view_t *v = ARG_OBJ(view_t);
    for (int i = 0; i < 4; i++) v->swz[i] = swizzle_arg(c, 1 + i, "texture view");
    v->set_swizzle = 1;
}
// STENCIL: the back end samples the stencil plane of a depth-stencil texture through this view.
NVN_PROC(nvnTextureViewSetDepthStencilMode) {
    view_t *v = ARG_OBJ(view_t);
    v->dsmode = view_arg(c, 1, NVN_TEXTURE_DEPTH_STENCIL_MODE_STENCIL, "depth-stencil mode");
    v->set_dsmode = 1;
}
// Queries answer whether the property was set, and its value.
NVN_PROC(nvnTextureViewGetLevels) {
    const view_t v = *ARG_OBJ(view_t);
    OUT_I(1, v.base_level), OUT_I(2, v.nlevels);
    ret_x(c, v.set_levels);
}
NVN_PROC(nvnTextureViewGetLayers) {
    const view_t v = *ARG_OBJ(view_t);
    OUT_I(1, v.min_layer), OUT_I(2, v.nlayers);
    ret_x(c, v.set_layers);
}
NVN_PROC(nvnTextureViewGetFormat) {
    const view_t v = *ARG_OBJ(view_t);
    OUT_I(1, v.format);
    ret_x(c, v.set_format);
}
NVN_PROC(nvnTextureViewGetTarget) {
    const view_t v = *ARG_OBJ(view_t);
    OUT_I(1, v.target);
    ret_x(c, v.set_target);
}
NVN_PROC(nvnTextureViewGetSwizzle) {
    const view_t v = *ARG_OBJ(view_t);
    for (int i = 0; i < 4; i++) OUT_I(1 + i, v.swz[i]);
    ret_x(c, v.set_swizzle);
}
NVN_PROC(nvnTextureViewGetDepthStencilMode) {
    const view_t v = *ARG_OBJ(view_t);
    OUT_I(1, v.dsmode);
    ret_x(c, v.set_dsmode);
}
// Two views are the same when they set the same properties to the same values; what an unset one holds is no difference.
static view_t only_set(view_t v) {
    if (!v.set_levels) v.base_level = v.nlevels = 0;
    if (!v.set_layers) v.min_layer = v.nlayers = 0;
    if (!v.set_format) v.format = 0;
    if (!v.set_target) v.target = 0;
    if (!v.set_swizzle) memset(v.swz, 0, sizeof v.swz);
    if (!v.set_dsmode) v.dsmode = 0;
    memset(v.pad1, 0, sizeof v.pad1);
    return v;
}
NVN_PROC(nvnTextureViewCompare) {
    view_t a = only_set(*(const view_t *)arg_p(c, 0)), b = only_set(*(const view_t *)arg_p(c, 1));
    ret_x(c, !memcmp(&a, &b, sizeof a));
}

static uint64_t view_offset(const nvn_texdesc *d, uint64_t layer_size, const view_t *v) {
    uint64_t at = 0;
    if (v && v->set_levels) at += nvn_tex_level_offset(d, v->base_level);
    if (v && v->set_layers) at += v->min_layer * layer_size;
    return at;
}
uint64_t nvn_tex_view_offset(const tex_t *t, const view_t *v) { return view_offset(&t->d, t->L.layer_size, v); }
NVN_PROC(nvnTextureGetViewOffset) { ret_x(c, nvn_tex_view_offset(arg_p(c, 0), arg_p(c, 1))); }
NVN_PROC(nvnTextureBuilderGetViewOffset) {
    const nvn_texdesc *d = &ARG_OBJ(tex_builder_t)->d;
    ret_x(c, view_offset(d, layout_of(d).layer_size, arg_p(c, 1)));
}

// ---- texels read and written by the CPU
// (texture, view or NULL, region, memory[, bytes per row, bytes per slice]): a stride of 0 means without gaps.
typedef struct { const tex_t *tex; const view_t *view; const NVNcopyRegion *region; void *memory; uint64_t row, slice; } TexelCopy;
static TexelCopy texel_copy(const Cpu *c, int strided, const char *what) {
    TexelCopy t = {arg_p(c, 0), arg_p(c, 1), arg_p(c, 2), arg_p(c, 3), 0, 0};
    if (strided) t.row = arg_x(c, 4), t.slice = arg_x(c, 5);
    int w, h, bytes = nvn_fmt_bpb(t.tex->d.format, &w, &h);
    if (!bytes) rt_fatal("nvn: %s: unknown format %#x", what, t.tex->d.format);
    uint64_t packed = (uint64_t)(((uint32_t)t.region->width + (uint32_t)w - 1) / (uint32_t)w) * (uint32_t)bytes;
    uint64_t rows = ((uint32_t)t.region->height + (uint32_t)h - 1) / (uint32_t)h;
    if (!t.row) t.row = packed;
    if (!t.slice) t.slice = t.row * rows;
    if (t.row < packed || t.slice < t.row * rows) rt_fatal("nvn: %s: stride smaller than the region", what);
    return t;
}
static void read_texels(Cpu *c, int strided) {
    TexelCopy t = texel_copy(c, strided, "ReadTexels");
    NVN_BLOCKING();
    gfx_backend()->read_texels(t.tex, t.view, t.region, t.memory, t.row, t.slice);
}
static void write_texels(Cpu *c, int strided) {
    TexelCopy t = texel_copy(c, strided, "WriteTexels");
    if (t.view && t.view->set_format && t.view->format != t.tex->d.format)
        rt_fatal("nvn: WriteTexels: format-reinterpreting view not supported");
    NVN_BLOCKING();
    gfx_backend()->write_texels(t.tex, t.view, t.region, t.memory, t.row, t.slice);
}
NVN_PROC(nvnTextureReadTexels) { read_texels(c, 0); }
NVN_PROC(nvnTextureReadTexelsStrided) { read_texels(c, 1); }
NVN_PROC(nvnTextureWriteTexels) { write_texels(c, 0); }
NVN_PROC(nvnTextureWriteTexelsStrided) { write_texels(c, 1); }
NVN_PROC(nvnTextureFlushTexels) {                // the game wrote the storage itself: the back end reads it again
    const tex_t *t = ARG_OBJ(tex_t);
    if (t && t->mem && !nvn_gpu_only((uintptr_t)t->mem)) nvn_guest_written((uintptr_t)t->mem, t->L.size);
}
NVN_NOP(nvnTextureInvalidateTexels)              // ReadTexels brings the newest texels in any case

// ---- samplers
NVN_PROC(nvnSamplerBuilderSetDefaults) {
    samp_builder_t *b = ARG_OBJ(samp_builder_t);
    NVNdevice *dev = b->dev;
    memset(b, 0, sizeof *b);                     // the padding too: builders live on the game's stack, over old values
    b->dev = dev;
    b->p = (samp_par){.minf = NVN_MIN_FILTER_NEAREST_MIPMAP_LINEAR, .magf = NVN_MAG_FILTER_LINEAR,
                      .ws = NVN_WRAP_MODE_REPEAT, .wt = NVN_WRAP_MODE_REPEAT, .wr = NVN_WRAP_MODE_REPEAT,
                      .cmp_func = NVN_COMPARE_FUNC_LESS, .lod_min = -1000, .lod_max = 1000, .aniso = 1};
}
NVN_SETP(nvnSamplerBuilderSetDevice, samp_builder_t, dev)
NVN_GETP(nvnSamplerBuilderGetDevice, samp_builder_t, dev)
NVN_PROC(nvnSamplerBuilderSetMinMagFilter) {
    samp_par *p = &ARG_OBJ(samp_builder_t)->p;
    p->minf = ARG_U(1), p->magf = ARG_U(2);
}
NVN_PROC(nvnSamplerBuilderSetWrapMode) {
    samp_par *p = &ARG_OBJ(samp_builder_t)->p;
    p->ws = ARG_U(1), p->wt = ARG_U(2), p->wr = ARG_U(3);
}
NVN_PROC(nvnSamplerBuilderSetCompare) {
    samp_par *p = &ARG_OBJ(samp_builder_t)->p;
    p->cmp_mode = ARG_U(1), p->cmp_func = ARG_U(2);
}
NVN_PROC(nvnSamplerBuilderSetLodClamp) {
    samp_par *p = &ARG_OBJ(samp_builder_t)->p;
    p->lod_min = arg_s(c, 0), p->lod_max = arg_s(c, 1);
}
NVN_SETF(nvnSamplerBuilderSetLodBias, samp_builder_t, p.lod_bias)
NVN_SETF(nvnSamplerBuilderSetLodSnap, samp_builder_t, p.lod_snap)
NVN_SETF(nvnSamplerBuilderSetMaxAnisotropy, samp_builder_t, p.aniso)
NVN_PROC(nvnSamplerBuilderSetReductionFilter) {
    if (ARG_U(1) > NVN_SAMPLER_REDUCTION_MAX) rt_fatal("nvn: invalid sampler reduction %u", ARG_U(1));
    ARG_OBJ(samp_builder_t)->p.reduction = ARG_U(1);
}
// Border colours come as floats, signed or unsigned integers and are kept as floats.
NVN_PROC(nvnSamplerBuilderSetBorderColor) { memcpy(ARG_OBJ(samp_builder_t)->p.border, arg_p(c, 1), sizeof(float[4])); }
NVN_PROC(nvnSamplerBuilderSetBorderColori) {
    for (int i = 0; i < 4; i++) ARG_OBJ(samp_builder_t)->p.border[i] = (float)((const int32_t *)arg_p(c, 1))[i];
}
NVN_PROC(nvnSamplerBuilderSetBorderColorui) {
    for (int i = 0; i < 4; i++) ARG_OBJ(samp_builder_t)->p.border[i] = (float)((const uint32_t *)arg_p(c, 1))[i];
}

NVN_PROC(nvnSamplerInitialize) {
    *ARG_OBJ(samp_t) = (samp_t){NVN_SAMP_MAGIC, ((const samp_builder_t *)arg_p(c, 1))->p};
    ret_x(c, 1);
}
NVN_PROC(nvnSamplerFinalize) { ARG_OBJ(samp_t)->magic = 0; }
NVN_PROC(nvnSamplerCompare) {
    ret_x(c, !memcmp(&ARG_OBJ(samp_t)->p, &((const samp_t *)arg_p(c, 1))->p, sizeof(samp_par)));
}
NVN_PROC(nvnSamplerGetDebugID) { ret_x(c, arg_x(c, 0)); }

#define SAMPLER_QUERIES(Prefix, T)                                                                                    \
    NVN_PROC(Prefix##GetMinMagFilter) { const samp_par *p = &ARG_OBJ(T)->p; OUT_I(1, p->minf), OUT_I(2, p->magf); }   \
    NVN_PROC(Prefix##GetWrapMode) { const samp_par *p = &ARG_OBJ(T)->p; OUT_I(1, p->ws), OUT_I(2, p->wt), OUT_I(3, p->wr); } \
    NVN_PROC(Prefix##GetCompare) { const samp_par *p = &ARG_OBJ(T)->p; OUT_I(1, p->cmp_mode), OUT_I(2, p->cmp_func); } \
    NVN_PROC(Prefix##GetLodClamp) { const samp_par *p = &ARG_OBJ(T)->p; OUT_F(1, p->lod_min), OUT_F(2, p->lod_max); } \
    NVN_GETF(Prefix##GetLodBias, T, p.lod_bias)                                                                       \
    NVN_GETF(Prefix##GetMaxAnisotropy, T, p.aniso)                                                                    \
    NVN_GET(Prefix##GetReductionFilter, T, p.reduction)                                                               \
    NVN_PROC(Prefix##GetBorderColor) { memcpy(arg_p(c, 1), ARG_OBJ(T)->p.border, sizeof(float[4])); }                 \
    NVN_PROC(Prefix##GetBorderColori) {                                                                               \
        for (int i = 0; i < 4; i++) ((int32_t *)arg_p(c, 1))[i] = (int32_t)ARG_OBJ(T)->p.border[i];                   \
    }                                                                                                                 \
    NVN_PROC(Prefix##GetBorderColorui) {                                                                              \
        for (int i = 0; i < 4; i++) ((uint32_t *)arg_p(c, 1))[i] = (uint32_t)ARG_OBJ(T)->p.border[i];                 \
    }
SAMPLER_QUERIES(nvnSamplerBuilder, samp_builder_t)
SAMPLER_QUERIES(nvnSampler, samp_t)
NVN_GETF(nvnSamplerBuilderGetLodSnap, samp_builder_t, p.lod_snap)
