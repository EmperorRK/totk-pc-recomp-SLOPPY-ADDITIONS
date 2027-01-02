// The replay's copies and clears of memory and textures, and the ops around its counters, events and conditions
// (vk_report.c, vk_samples.c). vk_exec.c calls vk_exec_op_xfer for them.
//
// A buffer of the game is a range of its memory: vk_mem_resolve finds the Vulkan buffer behind an address. A texture is an
// image of vk_texture.c. So a copy is one Vulkan command, outside of a pass and behind a barrier for all that was
// recorded before it. What it wrote is told to whoever keeps copies: an image counts as drawn into, a range of memory the
// CPU can see goes to vk_gpu_written once the GPU is done, for the write watch does not see the GPU.
//
// What cannot be carried out is left out and logged once.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "nvn_api.h"
#include "tex.h"
#include "vk.h"
#include "vk_color_grade.h"
#include "vk_exec_int.h"
#include "vk_pass.h"
#include "vk_report.h"
#include "vk_samples.h"
#include "vk_texcopy.h"

// Logs the first of each kind of thing left out.
enum { FORMAT, REGION, MEMORY, OVERLAP, KIND, CLEAR, KINDS };
static __attribute__((format(printf, 2, 3))) void left_out(int kind, const char *fmt, ...) {
    static volatile int32_t told[KINDS];
    if (__atomic_exchange_n(&told[kind], 1, __ATOMIC_RELAXED)) return;
    char why[240];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(why, sizeof why, fmt, ap);
    va_end(ap);
    rt_log("vk: left out: %s (logged once)", why);
}

static void begin_transfer(VkExec *ex) {
    vk_exec_pass_end(ex);
    vk_exec_barrier(ex);
}

// ---- memory
typedef struct { uint64_t addr, size; } Written;
static void tell_written(void *arg) {
    Written *w = arg;
    vk_gpu_written(w->addr, w->size);
    free(w);
}

static void memory_written(VkExec *ex, uint64_t addr, uint64_t size) {
    if (!ex->chunked) vk_usnap_drop(addr, size);   // for a chunk the scan did it, at this op's place
    vk_exec_ub_foreign(ex, addr, size);
    if (nvn_gpu_only(addr)) return;
    Written *w = malloc(sizeof *w);
    if (!w) rt_fatal("vk: out of memory");
    *w = (Written){addr, size};
    vk_mem_gpu_pending(addr, size);
    vk_completion_add(ex->fence, tell_written, w);
}

// The transfer uses the first n bytes of the picked span m, which lie at addr.
static void use(const VkMemSpan *m, uint64_t addr, uint64_t n, int how) {
    VK_AHEAD_READ(*m, addr, n, how);
    vk_mem_count(m->cls, how, n);
}

// Fills size bytes at dst, or copies them from src, in pieces that lie in one buffer each: a pool's neighbour in address
// is another buffer.
static void write_memory(VkExec *ex, uint64_t dst, uint64_t size, const uint64_t *src, uint32_t value) {
    uint64_t done = 0, n;
    for (; done < size; done += n) {
        VkMemSpan d, s;
        if (!vk_mem_resolve(dst + done, 1, &d) || (src && !vk_mem_resolve(*src + done, 1, &s))) {
            left_out(MEMORY, "the rest of a %s of %llu bytes to %#llx, which leaves the game's memory", src ? "copy" : "fill",
                     (unsigned long long)size, (unsigned long long)dst);
            break;
        }
        n = size - done;
        if (n > d.avail) n = d.avail;
        if (src && n > s.avail) n = s.avail;
        if (src) VK_MEM_PICK(s, n);
        VK_MEM_PICK(d, n);
        if (src && s.buffer == d.buffer && s.offset < d.offset + n && d.offset < s.offset + n) {
            left_out(OVERLAP, "a copy from %#llx to %#llx onto itself", (unsigned long long)*src, (unsigned long long)dst);
            break;
        }
        if (src) use(&s, *src + done, n, VK_MUSE_COPY_SRC);
        use(&d, dst + done, n, VK_MUSE_GPU_WRITE);
        if (!done) begin_transfer(ex);
        if (src) vkCmdCopyBuffer(ex->cb, s.buffer, d.buffer, 1, &(VkBufferCopy){s.offset, d.offset, n});
        else vkCmdFillBuffer(ex->cb, d.buffer, d.offset, n, value);
        ex->recorded++;
        vk_mem_gpu_wrote(&d, n);
    }
    if (done) memory_written(ex, dst, done);
}

// ReportValue arrives as a fill of 4 bytes too: in the order of the GPU's work, as a semaphore of the hardware.
static void clear_buf(VkExec *ex, const p_clear_buf *p) {
    if ((p->addr | p->size) & 3) left_out(MEMORY, "a fill of %llu bytes at %#llx, not whole words", (unsigned long long)p->size, (unsigned long long)p->addr);
    else write_memory(ex, p->addr, p->size, NULL, p->value);
}

// ---- textures
typedef struct {
    const tex_t *t;
    const VkTexImage *img;
    VkcBox box;              // in the game's texels
    VkcShape shape;          // likewise
    VkcBlock block;
    uint32_t scale;          // image texels for one of the game's: a shadow map may be larger (TOTK_SHADOW_SCALE)
    VkImage image;           // to copy with: img's, or the one the colour grade put in its place
    VkFormat format;
} Side;

// 0: the copy or clear cannot name this texture's texels.
static int side_of(const tex_t *t, const view_t *v, const NVNcopyRegion *r, int64_t row, Side *o) {
    TexVkFormat f;
    VkcForm form;
    if (!t) return 0;
    if (!tex_vk_format(t->d.format, &f) || !vkc_form(t->d.format, &f, &form) || form.decoded || form.comp || form.stands_in) {
        left_out(FORMAT, "a copy or clear of format %#x, which the image holds in another form", t->d.format);
        return 0;
    }
    const VkTexImage *i = vk_texture_get(t);
    if (!i || (i->aspect != VK_IMAGE_ASPECT_DEPTH_BIT && !(i->aspect & VK_IMAGE_ASPECT_COLOR_BIT))) {
        left_out(FORMAT, "a copy or clear of format %#x, %s", t->d.format, i ? "with stencil" : "which has no image");
        return 0;
    }
    uint32_t k = i->scale > 1 ? i->scale : 1;
    *o = (Side){.t = t, .img = i, .block = form.store, .scale = k, .image = i->image, .format = i->format,
                .shape = {i->width / k, i->height / k, i->depth, i->levels, i->layers}};
    if (!vkc_region(&t->d, v, r, row, &o->box) || !vkc_inside(&o->box, &o->shape)) {
        left_out(REGION, "a copy or clear of %d,%d,%d %dx%dx%d, level %u, outside of a %ux%u texture", r->xoffset, r->yoffset, r->zoffset, r->width,
                 r->height, r->depth, v && v->set_levels ? v->base_level : 0, o->shape.w, o->shape.h);
        return 0;
    }
    return 1;
}

static VkImageAspectFlags aspect_of(const Side *s) { return s->img->aspect & VK_IMAGE_ASPECT_COLOR_BIT ? VK_IMAGE_ASPECT_COLOR_BIT : VK_IMAGE_ASPECT_DEPTH_BIT; }

// Where the box lies in the image.
static VkBufferImageCopy in_image(const Side *s) {
    VkBufferImageCopy c = vkc_box_copy(&s->box, aspect_of(s));
    c.imageOffset.x *= (int32_t)s->scale, c.imageOffset.y *= (int32_t)s->scale;
    c.imageExtent.width *= s->scale, c.imageExtent.height *= s->scale;
    return c;
}

static void image_written(const Side *s) {
    vk_exec_bc_gone(s->image);
    vk_texture_gpu_written(s->t);
}

static void copy_buffer_texture(VkExec *ex, const p_copy_b2t *p, int to_texture) {
    Side s;
    if (!side_of(p->tex, p->has_view ? &p->view : NULL, &p->r, ex->copy_stride, &s)) return;
    if (s.scale > 1) {
        left_out(KIND, "a copy between memory and a shadow map made larger");
        return;
    }
    VkBufferImageCopy c = in_image(&s);
    VkMemSpan m;
    uint64_t n = vkc_box_bytes(&s.box);
    if (!vkc_rows(&s.box, s.block, &c)) {
        left_out(REGION, "a copy with rows of %zu bytes for %u bytes of texels", s.box.row, s.box.wb);
        return;
    }
    if (!p->src || !vk_mem_resolve(p->src, n, &m) || m.avail < n) {
        left_out(MEMORY, "a texture copy with %llu bytes at %#llx, not one piece of memory", (unsigned long long)n, (unsigned long long)p->src);
        return;
    }
    VK_MEM_PICK(m, n);
    use(&m, p->src, n, to_texture ? VK_MUSE_COPY_SRC : VK_MUSE_GPU_WRITE);
    c.bufferOffset = m.offset;
    begin_transfer(ex);
    ex->recorded++;
    if (to_texture) {
        vkCmdCopyBufferToImage(ex->cb, m.buffer, s.image, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
        image_written(&s);
    } else {
        vkCmdCopyImageToBuffer(ex->cb, s.image, VK_IMAGE_LAYOUT_GENERAL, m.buffer, 1, &c);
        vk_mem_gpu_wrote(&m, n);
        memory_written(ex, p->src, n);
    }
}

static VkOffset3D far_corner(const VkBufferImageCopy *c) {
    return (VkOffset3D){c->imageOffset.x + (int32_t)c->imageExtent.width, c->imageOffset.y + (int32_t)c->imageExtent.height,
                        c->imageOffset.z + (int32_t)c->imageExtent.depth};
}

static void copy_textures(VkExec *ex, const p_copy_t2t *p) {
    Side s, d;
    NVNcopyRegion to = p->dr;
    to.depth = p->sr.depth;   // as many slices as are read
    if (!side_of(p->src, p->has_sv ? &p->sv : NULL, &p->sr, 0, &s) || !side_of(p->dst, p->has_dv ? &p->dv : NULL, &to, 0, &d)) return;
    // the colour grade keeps one picture of the frame in an image of its own, in a finer format
    if (!s.box.level) vk_color_alias_sample(s.img, NULL, &s.image, &s.format);
    if (!d.box.level) vk_color_alias_write_target(d.img, &d.image, &d.format);
    VkBufferImageCopy a = in_image(&s), b = in_image(&d);
    int colour = aspect_of(&s) == VK_IMAGE_ASPECT_COLOR_BIT;
    int alike = s.format == d.format && a.imageExtent.width == b.imageExtent.width && a.imageExtent.height == b.imageExtent.height;
    int resolve = s.img->samples > 1 && d.img->samples == 1;
    if (aspect_of(&s) != aspect_of(&d) || (!colour && s.format != d.format) || (s.img->samples != d.img->samples && !(resolve && alike))) {
        left_out(KIND, "a copy from format %#x with %u samples to %#x with %u", p->src->d.format, s.img->samples, p->dst->d.format, d.img->samples);
        return;
    }
    begin_transfer(ex);
    ex->recorded++;
    if (resolve) {
        VkImageResolve r = {a.imageSubresource, a.imageOffset, b.imageSubresource, b.imageOffset, a.imageExtent};
        vkCmdResolveImage(ex->cb, s.image, VK_IMAGE_LAYOUT_GENERAL, d.image, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    } else if (alike) {
        VkImageCopy c = {a.imageSubresource, a.imageOffset, b.imageSubresource, b.imageOffset, a.imageExtent};
        if (d.box.deep) c.extent.depth = d.box.n;   // from layers to slices the depth counts both
        vkCmdCopyImage(ex->cb, s.image, VK_IMAGE_LAYOUT_GENERAL, d.image, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    } else {
        VkImageBlit c = {a.imageSubresource, {a.imageOffset, far_corner(&a)}, b.imageSubresource, {b.imageOffset, far_corner(&b)}};
        int smooth = colour && (p->flags & NVN_COPY_FLAGS_LINEAR_FILTER_BIT);
        vkCmdBlitImage(ex->cb, s.image, VK_IMAGE_LAYOUT_GENERAL, d.image, VK_IMAGE_LAYOUT_GENERAL, 1, &c, smooth ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    }
    image_written(&d);
}

// Vulkan numbers the kinds of a component layout one after the other (UNORM, SNORM, USCALED, SSCALED, UINT, SINT, then SRGB
// for 8 bits or SFLOAT for 16), and the 32 and 64 bit ones as UINT, SINT, SFLOAT.
static int holds_integers(VkFormat f) {
    int n = (int)f;
    if (n >= VK_FORMAT_R8_UNORM && n <= VK_FORMAT_A8B8G8R8_SRGB_PACK32) return (n - VK_FORMAT_R8_UNORM) % 7 / 2 == 2;
    if (n >= VK_FORMAT_A2R10G10B10_UNORM_PACK32 && n <= VK_FORMAT_A2B10G10R10_SINT_PACK32) return (n - VK_FORMAT_A2R10G10B10_UNORM_PACK32) % 6 / 2 == 2;
    if (n >= VK_FORMAT_R16_UNORM && n <= VK_FORMAT_R16G16B16A16_SFLOAT) return (n - VK_FORMAT_R16_UNORM) % 7 / 2 == 2;
    return n >= VK_FORMAT_R32_UINT && n <= VK_FORMAT_R64G64B64A64_SFLOAT && (n - VK_FORMAT_R32_UINT) % 3 < 2;
}

// Whole levels with all channels, which is what vkCmdClear*Image does. The game asks for nothing else.
static void clear_texture(VkExec *ex, const p_clear_tex *p) {
    Side s;
    const view_t *v = p->has_view ? &p->view : NULL;
    if (!side_of(p->tex, v, &p->r, 0, &s)) return;
    if (!vkc_is_level(&s.box, &s.shape) || (p->mask & 15) != 15 || (v && v->set_format && v->format != s.t->d.format)) {
        left_out(CLEAR, "a clear of %u,%u %ux%u of a %ux%u level, channels %#x", s.box.x, s.box.y, s.box.w, s.box.h, s.shape.w >> s.box.level,
                 s.shape.h >> s.box.level, p->mask);
        return;
    }
    VkImageSubresourceLayers at = in_image(&s).imageSubresource;
    VkImageSubresourceRange all = {at.aspectMask, at.mipLevel, 1, at.baseArrayLayer, at.layerCount};
    if (at.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT) {
        begin_transfer(ex);
        vkCmdClearDepthStencilImage(ex->cb, s.image, VK_IMAGE_LAYOUT_GENERAL, &(VkClearDepthStencilValue){.depth = p->c.f[0]}, 1, &all);
    } else {
        VkClearColorValue c;
        _Static_assert(sizeof c == sizeof p->c, "both hold four words");
        memcpy(&c, &p->c, sizeof c);
        if (!s.box.level && vk_color_alias_write_target(s.img, &s.image, &s.format)) c.float32[3] = 1;   // the format it stands for has no alpha
        if (holds_integers(s.format) != (p->is_uint != 0)) {
            left_out(CLEAR, "a clear of format %d with %s", (int)s.format, p->is_uint ? "integers" : "fractions");
            return;
        }
        begin_transfer(ex);
        vkCmdClearColorImage(ex->cb, s.image, VK_IMAGE_LAYOUT_GENERAL, &c, 1, &all);
    }
    ex->recorded++;
    vk_texture_gpu_written(s.t);
}

// ---- counters
void vk_exec_oq_draw(VkExec *ex) {
    if (ex->samples.on && !ex->counted.running) ex->recorded += vkq_begin(&ex->counted, ex->cb);
}
void vk_exec_oq_pass_end(VkExec *ex) { ex->recorded += vkq_end(&ex->counted, ex->cb); }

static void hand_over(VkExec *ex, int what, uint64_t addr) {
    vk_exec_oq_pass_end(ex);   // a query may run on when the op itself needed no end of the pass
    vkq_hand_over(&ex->counted, ex->fence, what, addr);
}
void vk_exec_oq_flush(VkExec *ex) { hand_over(ex, VKQ_ADD, 0); }

static void forget(VkExec *ex) { ex->samples = (VkSamplesMode){0}, ex->counted = (VkSamplesRun){0}; }
void vk_exec_xfer_shutdown(void) {
    vkq_shutdown();
    vk_exec_contexts(forget);
}

static int counts_samples(uint64_t type) { return type == NVN_COUNTER_TYPE_SAMPLES_PASSED && vkq_ready(); }

// What a counter op changes for the ops behind it. A chunked replay has the reports to come from its scan.
static void counter_state(VkExec *ex, uint32_t op, const void *payload) {
    const p_report_counter *p = payload;   // a reset has the type at the same place
    _Static_assert(offsetof(p_report_counter, type) == offsetof(p_reset_counter, type), "read as one");
    int samples = counts_samples(p->type);
    if (op == OP_RESET_COUNTER) {
        if (samples) vkq_mode_reset(&ex->samples);
        return;
    }
    if (samples) vkq_mode_report(&ex->samples);
    if (!ex->chunked && !nvn_gpu_only(p->addr)) vkr_expect(p->addr, ex->fence, samples);
}

static void reset_counter(VkExec *ex, const p_reset_counter *p) {
    if (counts_samples(p->type)) hand_over(ex, VKQ_RESET, 0);
    counter_state(ex, OP_RESET_COUNTER, p);
}

static void report_counter(VkExec *ex, const p_report_counter *p) {
    int samples = counts_samples(p->type), seen = !nvn_gpu_only(p->addr);   // else no CPU can read it
    if (seen) {
        VkMemSpan m;
        if (!vk_mem_resolve(p->addr, sizeof(NVNcounterData), &m)) rt_fatal("vk: a counter report goes to %#llx, no memory of the game", (unsigned long long)p->addr);
        vk_mem_count(m.cls, VK_MUSE_GPU_WRITE, sizeof(NVNcounterData));
        if (vk_ahead_on) vk_ahead_gpu_write(p->addr, sizeof(NVNcounterData), samples ? AHW_SAMPLES : AHW_COUNTER, ex->fence);
        if (samples && vk_ahead_g.queries) vk_ahead_query(ex->fence);   // a late frame wait waits for it
    }
    if (samples) hand_over(ex, VKQ_REPORT, seen ? p->addr : 0);
    else if (seen) vkr_time(ex->fence, p->addr);
    counter_state(ex, OP_REPORT_COUNTER, p);
}

static void signal_event(VkExec *ex, const p_signal_event *p) {
    if (vk_ahead_on) vk_ahead_gpu_write((uintptr_t)p->val, sizeof *p->val, AHW_EVENT, ex->fence);
    vkr_event(ex->fence, p);
}

// ---- the ops
// Copies and clears of textures are not subject to conditions; clears of targets, draws and dispatches are (VkExec.render_disabled).
// The scan evaluates the condition once. A chunk replays that decision in command order.
static int render_enabled(VkExec *ex, uint32_t op, const void *payload, int replay) {
    int enabled;
    if (op == OP_RENDER_ENABLE) enabled = ((const p_flag *)payload)->value;
    else if (replay && ex->chunked) enabled = ex->cond[ex->cond_i++];
    else enabled = vkr_condition(payload);
    ex->render_disabled = !enabled;
    return !ex->render_disabled;
}

void vk_exec_op_xfer(VkExec *ex, uint32_t op, const void *payload) {
    if (op_kinds[op] & OPK_FLUSH) vk_fx_flush(ex);
    switch (op) {
    case OP_COPY_B2B: {
        const p_copy_b2b *p = payload;
        write_memory(ex, p->dst, p->size, &p->src, 0);
        break;
    }
    case OP_CLEAR_BUF: clear_buf(ex, payload); break;
    case OP_COPY_B2T: case OP_COPY_T2B: copy_buffer_texture(ex, payload, op == OP_COPY_B2T); break;
    case OP_COPY_T2T: copy_textures(ex, payload); break;
    case OP_CLEAR_TEX: clear_texture(ex, payload); break;
    case OP_SIGNAL_EVENT: signal_event(ex, payload); break;
    case OP_REPORT_COUNTER: report_counter(ex, payload); break;
    case OP_RESET_COUNTER: reset_counter(ex, payload); break;
    case OP_RENDER_ENABLE: case OP_RENDER_COND: render_enabled(ex, op, payload, 1); break;
    default: rt_fatal("vk: %s is not an op of vk_exec_xfer.c", nvn_op_name(op));
    }
}

int vk_exec_xfer_scan(VkExec *ex, uint32_t op, const void *payload) {
    switch (op) {
    case OP_RENDER_ENABLE: case OP_RENDER_COND:
        return render_enabled(ex, op, payload, 0) || op == OP_RENDER_ENABLE;
    case OP_REPORT_COUNTER: case OP_RESET_COUNTER: counter_state(ex, op, payload); break;
    default: break;
    }
    return 1;
}

int vk_exec_xfer_revive(uint32_t op, const void *payload, uint32_t pos) {
    const tex_t *t[2] = {0};
    switch (op) {
    case OP_COPY_B2T: case OP_COPY_T2B: t[0] = ((const p_copy_b2t *)payload)->tex; break;
    case OP_COPY_T2T: t[0] = ((const p_copy_t2t *)payload)->src, t[1] = ((const p_copy_t2t *)payload)->dst; break;
    case OP_CLEAR_TEX: t[0] = ((const p_clear_tex *)payload)->tex; break;
    default: break;
    }
    int fresh = 0;
    for (int i = 0; i < 2; i++)
        if (t[i] && t[i]->mem && !vk_texture_revive(t[i], pos)) fresh = 1;
    return fresh;
}

// At least what the replay will write: whether the op can be carried out shows only there.
uint64_t vk_exec_xfer_written(const VkExec *ex, uint32_t op, const void *payload, uint64_t *addr) {
    VkMemSpan m;
    if (op == OP_COPY_B2B) {
        const p_copy_b2b *p = payload;
        *addr = p->dst;
        return vk_mem_resolve(p->dst, 1, &m) ? p->size : 0;
    }
    if (op == OP_CLEAR_BUF) {
        const p_clear_buf *p = payload;
        *addr = p->addr;
        return vk_mem_resolve(p->addr, 1, &m) ? p->size : 0;
    }
    const p_copy_b2t *p = payload;
    VkcBox b;
    *addr = p->src;
    return p->tex && vkc_region(&p->tex->d, p->has_view ? &p->view : NULL, &p->r, ex->copy_stride, &b) ? vkc_box_bytes(&b) : 0;
}
