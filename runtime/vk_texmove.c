// Texels between memory and images: see vk_texmove.h.
#include "vk_texmove.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_ahead.h"
#include "vk_rec.h"
#include "vk_teximage.h"

void vkt_wait(VkCommandBuffer cb, VkPipelineStageFlags2 from, VkAccessFlags2 made, VkPipelineStageFlags2 to, VkAccessFlags2 need) {
    VkMemoryBarrier2 all = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = from, .srcAccessMask = made,
                            .dstStageMask = to, .dstAccessMask = need};
    vkCmdPipelineBarrier2(cb, &(VkDependencyInfo){.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &all});
}

static void *need_mem(size_t bytes) {
    void *p = malloc(bytes ? bytes : 1);
    if (!p) rt_fatal("vk: out of memory for the texels of a texture");
    return p;
}

// ---- whole textures
// A texture goes to the image in steps of at most STEP bytes (a larger level takes a step alone): the buffers of a
// texture then fit the blocks of the staging and scratch pools. A large ASTC array decoded on the CPU once asked for
// one buffer of 676 MB, and an Intel UHD with 8 GB of shared memory had none. Behind a step that leaves the batch
// holding more than HELD bytes the batch goes to the GPU, so that the buffers come back sooner: a load once grew the
// pools by block after block, hundreds of MB in one batch.
#define STEP (32ull << 20)
#define HELD (48ull << 20)

// The way a fill took; from BY_CPU on, why the CPU had to unpack it.
enum { BY_GPU, BY_COPY, BY_CPU, SET_CPU, LINEAR, LINEAR_KIND, LINEAR_PLACE, THREE, ASTC, BLOCK, PLACE, LAYOUT, LIMITS, SCRATCH, REWRITTEN, WAYS };
static const char *const way_name[WAYS] = {"gpu", "linear from pool", "cpu", "cpu mode", "linear", "linear on cpu: format",
                                           "linear on cpu: not a live aligned pool", "rgb", "astc on cpu", "bytes per block",
                                           "not an imported pool", "layout", "device limits", "scratch", "frame ahead"};
static struct { uint64_t n, bytes, ns; } ways[WAYS], again_all;   // texture lock

static int raw_on(void) {
    static int on = -1;
    if (on < 0) {
        on = cfg_bool("TOTK_TEX_RAW");
        rt_log("vk: linear textures copied on the GPU from the pool: %s (TOTK_TEX_RAW)", on ? "on" : "off");
    }
    return on;
}

// ASTC blocks in buf to the image, by the compute decoder. 0: it took none of them.
static int decode(VkCommandBuffer cb, const VktTex *x, VkBuffer buf, uint64_t bytes, const VkcPart *p, uint32_t n) {
    VkAstcRegion few[16], *g = n <= 16 ? few : need_mem(n * sizeof *g);
    for (uint32_t i = 0; i < n; i++)
        g[i] = (VkAstcRegion){.src = p[i].at, .w = p[i].w, .h = p[i].h, .slices = p[i].slices, .level = p[i].level, .layer = p[i].layer};
    uint64_t t0 = perf_begin();
    int ok = vk_astc_record(cb, buf, bytes, g, (int)n, x->f->astc_bw, x->f->astc_bh, x->f->astc_srgb, x->f->astc_bc, x->img->image,
                            x->img->aspect, VK_NULL_HANDLE);
    perf_end(PERF_ASTC, t0);
    if (g != few) free(g);
    return ok;
}

static void copy_in(VkCommandBuffer cb, const VktTex *x, VkBuffer buf, const VkcPart *p, uint32_t n, VkcBlock b) {
    VkBufferImageCopy few[16], *g = n <= 16 ? few : need_mem(n * sizeof *g);
    for (uint32_t i = 0; i < n; i++) g[i] = vkc_copy(&p[i], b, x->img->aspect);
    vkCmdCopyBufferToImage(cb, buf, x->img->image, VK_IMAGE_LAYOUT_GENERAL, n, g);
    if (g != few) free(g);
}

// One level unpacked by the CPU, in the form its buffer holds.
static void unpack(const VktTex *x, const VkcForm *f, const VkcPart *p, int as_stored, uint8_t *dst) {
    static volatile int32_t n_bad;
    const nvn_texdesc *d = &x->t->d;
    uint32_t row = (p->w + f->store.bw - 1) / f->store.bw * f->store.bytes, rows = (p->h + f->store.bh - 1) / f->store.bh;
    size_t slice = (size_t)row * rows;
    uint8_t *own = as_stored ? NULL : need_mem(slice * p->slices), *to = own ? own : dst;
    if (nvn_deswizzle(d, p->level, p->layer, x->t->mem, to, own ? row : p->pitch)) {
        vkx_log(&n_bad, "texture %#llx fmt %#x target %d: level %u layer %u has no CPU layout; uploaded as zeros",
                (unsigned long long)x->img->addr, d->format, d->target, p->level, p->layer);
        memset(to, 0, own ? slice * p->slices : p->bytes);
    }
    if (!own) return;
    if (f->decoded) {
        uint64_t t0 = perf_begin();
        for (uint32_t z = 0; z < p->slices; z++)
            astc_decode_ldr_mt(own + z * slice, p->w, p->h, x->f->astc_bw, x->f->astc_bh, x->f->astc_srgb, dst + (size_t)z * p->pitch * p->rows);
        perf_end(PERF_ASTC, t0);
    } else {
        vkc_to_image(f, dst, own, row, row, (size_t)rows * p->slices);
    }
    free(own);
}

// Pitch storage in a pool the GPU reads in place: one copy, no pass over the texels.
static int copy_linear(const VktTex *x, const VkcForm *f) {
    VkcPart p;
    VkMemSpan sp;
    if (f->comp || f->decoded || !vkc_linear(&x->t->d, x->t->L.size, &p)) return LINEAR_KIND;
    if (!vk_mem_resolve(x->img->addr, p.bytes, &sp) || !vk_mem_span_live(&sp) || sp.avail < p.bytes || sp.offset % 4 || sp.offset % f->store.bytes)
        return LINEAR_PLACE;
    p.at = sp.offset;
    VkCommandBuffer cb = vk_upload_begin();
    vkt_wait(cb, VKT_ANY, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    copy_in(cb, x, sp.buffer, &p, 1, f->store);
    vkt_wait(cb, VKT_COPY_WRITE, VKT_ANY);
    vk_upload_end();
    if (vk_ahead_on) vk_ahead_read(x->img->addr, p.bytes, AH_DESWZ, 0);
    return BY_COPY;
}

// Whether the GPU unpacks the storage where it lies: its passes in g, one a part, then. Else the reason.
static int gpu_takes(const VktTex *x, const VkcForm *f, VkcPart *p, uint32_t n, VkMemSpan *sp, VkDeswzRegion *g) {
    uint64_t most = STEP, size = x->t->L.size;
    if (f->comp) return THREE;
    if (f->decoded && !vk_astc_gpu()) return ASTC;
    if (16 % f->store.bytes) return BLOCK;   // its rows are of 16 byte units
    if (!vk_mem_resolve(x->img->addr, size, sp) || !vk_mem_span_live(sp)) return PLACE;
    for (uint32_t i = 0; i < n; i++) {
        if (!vkc_deswz(&x->t->d, size, &p[i], &g[i])) return LAYOUT;
        if (p[i].bytes > most) most = p[i].bytes;
    }
    return vk_deswz_fits(sp->offset, size, g, (int)n, most) ? BY_GPU : LIMITS;
}

// The step's texels in a buffer, by the GPU: the buffer is gone once the batch is done. 0: nothing recorded.
static VkBuffer gpu_step(VkCommandBuffer cb, const VktTex *x, const VkMemSpan *sp, const VkcPart *p, VkDeswzRegion *g, uint32_t n, uint64_t bytes) {
    static volatile int32_t n_none;
    VkBuffer buf;
    VmaAllocation mem;
    if (vk_scratch_buffer(bytes, &buf, &mem) != VK_SUCCESS) {
        vkx_log(&n_none, "texture %#llx: deswizzle scratch of %llu bytes failed; deswizzled on the CPU", (unsigned long long)x->img->addr,
                (unsigned long long)bytes);
        return VK_NULL_HANDLE;
    }
    vk_defer_buffer(buf, mem);
    for (uint32_t i = 0; i < n; i++) g[i].dst = p[i].at;
    vkt_wait(cb, VKT_ANY, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);   // GPU writes into the pool
    if (!vk_deswz_record(cb, sp->buffer, sp->offset, x->t->L.size, buf, bytes, g, (int)n)) return VK_NULL_HANDLE;
    vkt_wait(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
             VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    return buf;
}

// Returns the way it took.
static int fill(const VktTex *x, int again) {
    static volatile int32_t n_left, n_steps, n_ms;
    const nvn_texdesc *d = &x->t->d;
    VkcForm f;
    if (!vkc_form(d->format, x->f, &f)) return LAYOUT;
    if (x->img->samples > 1) {   // no copy reaches such an image, and the storage's layout is not known
        vkx_log(&n_ms, "texture %#llx fmt %#x: its %u samples are not uploaded", (unsigned long long)x->img->addr, d->format, x->img->samples);
        return LAYOUT;
    }
    // Frame ahead: the game is told that a frame is done before the GPU ran this batch, and may then write the storage
    // for the next one. A texture written since its last fill is one the game writes as it runs: its bytes are taken
    // now.
    int linear = nvn_tex_is_linear(d), live = again && vk_ahead_g.deswz, way;
    int by_cpu = vk_deswz_mode() == VK_DESWZ_CPU ? SET_CPU : linear ? LINEAR : live ? REWRITTEN : 0;
    if (by_cpu == LINEAR && !live && raw_on()) {
        if ((way = copy_linear(x, &f)) == BY_COPY) return way;
        by_cpu = way;
    }
    int as_stored = !f.comp && (!f.decoded || vk_astc_gpu());   // else the CPU also puts them into the image's form
    VkcBlock b = as_stored ? f.store : f.image;
    VkcShape s = vkc_shape(d, x->img->levels, x->img->layers);
    uint32_t n = s.levels * s.layers;
    VkcPart *p = need_mem(n * sizeof *p);
    VkDeswzRegion *g = NULL;
    VkMemSpan sp;
    uint64_t total = 0, bytes;
    if (!by_cpu) {
        g = need_mem(n * sizeof *g);
        total = vkc_parts(&s, f.store, 16, p);
        by_cpu = gpu_takes(x, &f, p, n, &sp, g);
    }
    if (by_cpu) total = vkc_parts(&s, b, 1, p);
    way = by_cpu;
    uint32_t steps = 0;
    for (uint32_t i = 0, to; i < n; i = to, steps++) {
        to = vkc_cut(p, i, n, STEP, &bytes);
        VkCommandBuffer cb = vk_upload_begin();
        VkBuffer buf = VK_NULL_HANDLE;
        if (!by_cpu && !(buf = gpu_step(cb, x, &sp, p + i, g + i, to - i, bytes))) way = by_cpu = SCRATCH;   // and all behind it
        if (!buf) {
            uint8_t *map = vk_staging(bytes, &buf, NULL);
            for (uint32_t k = i; k < to; k++) unpack(x, &f, &p[k], as_stored, map + p[k].at);
        }
        vkt_wait(cb, VKT_ANY, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);   // earlier uses of the image
        if (!f.decoded || !as_stored) copy_in(cb, x, buf, p + i, to - i, b);
        else if (!decode(cb, x, buf, bytes, p + i, to - i))
            vkx_log(&n_left, "ASTC texture %#llx (fmt %#x %ux%u) not decoded on the GPU: left as it was", (unsigned long long)x->img->addr,
                    d->format, d->width, d->height);
        vkt_wait(cb, VKT_COPY_WRITE, VKT_ANY);
        vk_upload_end();
        if (vk_upload_held() > HELD) vk_upload_flush(0);
    }
    if (steps > 1 && by_cpu)
        vkx_log(&n_steps, "texture %#llx fmt %#x %ux%u, %u levels, %u layers: %.1f MiB staged in %u parts", (unsigned long long)x->img->addr,
                d->format, d->width, d->height, s.levels, s.layers, total / 1048576.0, steps);
    if (g && vk_ahead_on && (way == BY_GPU || way == SCRATCH)) vk_ahead_read(x->img->addr, x->t->L.size, AH_DESWZ, 0);
    free(g), free(p);
    return way;
}

void vkt_fill(const VktTex *x, int again) {
    uint64_t t0 = kern_now_ns(), size = x->t->L.size;
    int way = fill(x, again);
    uint64_t ns = kern_now_ns() - t0;
    ways[way].n++, ways[way].bytes += size, ways[way].ns += ns;
    if (again) again_all.n++, again_all.bytes += size, again_all.ns += ns;
}

void vkt_fill_log(uint64_t frame) {
    char s[640];
    int k = 0;
    rt_log("perf: frame %llu: texture re-uploads %llu (%.1f MiB, %.2f ms)", (unsigned long long)frame, (unsigned long long)again_all.n,
           again_all.bytes / 1048576.0, again_all.ns / 1e6);
    for (int i = 0; i < WAYS && k < (int)sizeof s; i++)
        if (ways[i].n)
            k += snprintf(s + k, sizeof s - (size_t)k, "%s %s %llu (%.1f MiB, %.2f ms)", k ? "," : "", way_name[i], (unsigned long long)ways[i].n,
                          ways[i].bytes / 1048576.0, ways[i].ns / 1e6);
    if (k) rt_log("perf: frame %llu: texture uploads by path:%s", (unsigned long long)frame, s);
    memset(ways, 0, sizeof ways), memset(&again_all, 0, sizeof again_all);
}

// ---- boxes
// The aspect a buffer copy of the texture's format can name. Depth and stencil packed into one word have none: a copy
// takes one aspect at a time, in a layout of its own.
static VkImageAspectFlags copy_aspect(const VktTex *x) {
    static volatile int32_t n_packed;
    if (!x->f->depth && !x->f->stencil) return VK_IMAGE_ASPECT_COLOR_BIT;
    switch (x->t->d.format) {
    case 0x31: return VK_IMAGE_ASPECT_STENCIL_BIT;            // S8
    case 0x32: case 0x34: return VK_IMAGE_ASPECT_DEPTH_BIT;   // Z16, Z32F
    }
    vkx_log(&n_packed, "texels of packed depth-stencil format %#x are not copied", x->t->d.format);
    return 0;
}

int vkt_read_plan(const VktTex *x, const VkcBox *b, VktRead *r) {
    static volatile int32_t n_decoded;
    *r = (VktRead){.box = *b};
    if (!vkc_form(x->t->d.format, x->f, &r->form)) return 0;
    if (r->form.decoded) {
        vkx_log(&n_decoded, "ReadTexels of ASTC texture %#llx: the image holds decoded RGBA8; zeros returned", (unsigned long long)x->img->addr);
        return 0;
    }
    if (!(r->aspect = copy_aspect(x)) || b->level >= x->img->levels) return 0;
    r->row = vkc_image_bytes(&r->form, b->wb);
    r->slice = r->row * b->hb;
    r->bytes = r->slice * b->n;
    return 1;
}

void vkt_read_stage(VktRead *r) { r->map = vk_staging(r->bytes, &r->buf, &r->mem); }

void vkt_read_copy(VkCommandBuffer cb, VkImage img, const VktRead *r) {
    VkBufferImageCopy g = vkc_box_copy(&r->box, r->aspect);
    vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_GENERAL, r->buf, 1, &g);
}

int vkt_read_record(const VktTex *x, const VkcBox *b, VktRead *r) {
    if (!vkt_read_plan(x, b, r)) return 0;
    vkt_read_stage(r);
    VkCommandBuffer cb = vk_upload_begin();
    vkt_wait(cb, VKT_ANY, VKT_COPY_READ);
    vkt_read_copy(cb, x->img->image, r);
    vkt_wait(cb, VKT_COPY_WRITE, VKT_HOST_READ);
    vk_upload_end();
    return 1;
}

const uint8_t *vkt_read_done(const VktRead *r) {
    vmaInvalidateAllocation(vk_ctx()->vma, r->mem, 0, VK_WHOLE_SIZE);
    return r->map;
}

void vkt_read_rows(const VktRead *r, uint8_t *mem) {
    const uint8_t *s = vkt_read_done(r);
    for (uint32_t i = 0; i < r->box.n; i++) vkc_from_image(&r->form, mem + i * r->box.img, r->box.row, s + i * r->slice, r->box.wb, r->box.hb);
}

void vkt_read_free(VktRead *r) {
    vmaDestroyBuffer(vk_ctx()->vma, r->buf, r->mem);
    r->buf = VK_NULL_HANDLE;
}

int vkt_write_plan(const VktTex *x, const VkcBox *b, VkTexWrite *w) {
    *w = (VkTexWrite){.t = *x->t, .box = *b, .aw = x->f->astc_bw, .ah = x->f->astc_bh, .srgb = x->f->astc_srgb, .bc = x->f->astc_bc};
    if (!vkc_form(x->t->d.format, x->f, &w->form) || !(w->aspect = copy_aspect(x)) || b->level >= x->img->levels) return 0;
    w->gpu = w->form.decoded && vk_astc_gpu();
    w->slice = w->form.decoded && !w->gpu ? (size_t)b->w * b->h * 4 : vkc_image_bytes(&w->form, b->wb) * b->hb;
    w->bytes = w->slice * b->n;
    // A BC3 image takes whole 4x4 blocks, or what is left of one at the level's edge. ASTC blocks of 5x5 or 6x6 texels
    // may end elsewhere.
    VkcShape s = vkc_shape(&x->t->d, 1, 1);
    uint32_t mw = s.w >> b->level, mh = s.h >> b->level;
    w->cut = w->bc && ((b->w % 4 && b->x + b->w != (mw ? mw : 1)) || (b->h % 4 && b->y + b->h != (mh ? mh : 1)));
    return 1;
}

void vkt_write_stage(VkTexWrite *w, const uint8_t *rows) {
    const VkcBox *b = &w->box;
    uint8_t *map = vk_staging(w->bytes, &w->buf, &w->mem);
    uint8_t *tight = w->form.decoded && !w->gpu ? need_mem((size_t)b->wb * b->hb) : NULL;
    for (uint32_t i = 0; i < b->n; i++, rows += b->img, map += w->slice) {
        vkc_to_image(&w->form, tight ? tight : map, rows, b->row, b->wb, b->hb);
        if (!tight) continue;
        uint64_t t0 = perf_begin();
        astc_decode_ldr_mt(tight, b->w, b->h, w->aw, w->ah, w->srgb, map);
        perf_end(PERF_ASTC, t0);
    }
    free(tight);
    vmaFlushAllocation(vk_ctx()->vma, w->mem, 0, VK_WHOLE_SIZE);
}

// The box's slices for the decoder, which takes them one by one. 0: it took none.
static int decode_box(VkCommandBuffer cb, const VkTexImage *img, const VkTexWrite *w) {
    const VkcBox *b = &w->box;
    VkAstcRegion *g = need_mem(b->n * sizeof *g);
    for (uint32_t i = 0; i < b->n; i++)
        g[i] = (VkAstcRegion){.src = w->slice * i, .w = b->w, .h = b->h, .slices = 1, .level = b->level, .layer = b->deep ? 0 : b->layer + i,
                              .offset = {(int32_t)b->x, (int32_t)b->y, b->deep ? (int32_t)(b->slice + i) : 0}};
    uint64_t t0 = perf_begin();
    int ok = vk_astc_record(cb, w->buf, w->bytes, g, (int)b->n, w->aw, w->ah, w->srgb, w->bc, img->image, w->aspect, VK_NULL_HANDLE);
    perf_end(PERF_ASTC, t0);
    free(g);
    return ok;
}

void vkt_write_record(const VkTexImage *img, const VkTexWrite *w) {
    static volatile int32_t n_left;
    VkCommandBuffer cb = vk_upload_begin();
    vkt_wait(cb, VKT_ANY, VKT_COPY_WRITE);
    if (!w->gpu) {
        VkBufferImageCopy g = vkc_box_copy(&w->box, w->aspect);
        vkCmdCopyBufferToImage(cb, w->buf, img->image, VK_IMAGE_LAYOUT_GENERAL, 1, &g);
    } else if (w->cut || !decode_box(cb, img, w)) {
        vkx_log(&n_left, "WriteTexels of ASTC texture %#llx not decoded on the GPU: left as it was", (unsigned long long)img->addr);
    }
    vkt_wait(cb, VKT_COPY_WRITE, VKT_ANY);
    vk_upload_end();
}
