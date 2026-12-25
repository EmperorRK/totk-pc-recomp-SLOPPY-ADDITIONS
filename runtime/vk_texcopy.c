// Copy geometry of textures: see vk_texcopy.h.
#include "vk_texcopy.h"
#include <string.h>
#include "nvn_api.h"

static uint32_t level_side(uint32_t side, uint32_t level) { return level < 32 && side >> level ? side >> level : 1; }
static uint32_t blocks(uint32_t texels, uint32_t block) { return (texels + block - 1) / block; }
static int flat(const nvn_texdesc *d) { return d->target == NVN_TEXTURE_TARGET_1D || d->target == NVN_TEXTURE_TARGET_1D_ARRAY; }
static int deep(const nvn_texdesc *d) { return d->target == NVN_TEXTURE_TARGET_3D; }

// ---- texels
// "One" in a component of the format: what a texture without a fourth component reads there.
static uint32_t one_of(int format) {
    switch (format) {
    case 0x19: return 0xff;         // RGB8
    case 0x1a: return 0x7f;         // RGB8, signed
    case 0x1d: return 0x3c00;       // RGB16, float
    case 0x1e: return 0xffff;       // RGB16
    case 0x1f: return 0x7fff;       // RGB16, signed
    case 0x22: return 0x3f800000;   // RGB32, float
    default: return 1;   // integers
    }
}

int vkc_form(int format, const TexVkFormat *f, VkcForm *o) {
    int bw, bh, bytes = nvn_fmt_bpb(format, &bw, &bh);
    if (!bytes) return 0;
    *o = (VkcForm){.store = {(uint8_t)bw, (uint8_t)bh, (uint8_t)bytes}};
    o->image = o->store;
    if (f->astc_bw) {
        o->decoded = 1;
        o->image = f->astc_bc ? (VkcBlock){4, 4, 16} : (VkcBlock){1, 1, 4};
    } else if (f->expand_rgb) {
        o->comp = (uint8_t)(bytes / 3);
        o->fourth = one_of(format);
        o->image.bytes = (uint8_t)(4 * o->comp);
    } else {
        o->stands_in = f->vk != f->ideal;
    }
    return 1;
}

size_t vkc_image_bytes(const VkcForm *f, size_t bytes) { return f->comp ? bytes / 3 * 4 : bytes; }

// One row; c is a constant in every call, so each size gets a loop of its own.
static inline void widen(uint8_t *d, const uint8_t *s, const uint8_t *end, size_t c, uint32_t fourth) {
    for (; s < end; s += 3 * c, d += 4 * c) memcpy(d, s, 3 * c), memcpy(d + 3 * c, &fourth, c);
}
static inline void narrow(uint8_t *d, const uint8_t *end, const uint8_t *s, size_t c) {
    for (; d < end; d += 3 * c, s += 4 * c) memcpy(d, s, 3 * c);
}

void vkc_to_image(const VkcForm *f, uint8_t *dst, const uint8_t *src, size_t pitch, size_t bytes, size_t n) {
    size_t out = vkc_image_bytes(f, bytes);
    for (; n--; src += pitch, dst += out) switch (f->comp) {
        case 0: memcpy(dst, src, bytes); break;
        case 1: widen(dst, src, src + bytes, 1, f->fourth); break;
        case 2: widen(dst, src, src + bytes, 2, f->fourth); break;
        default: widen(dst, src, src + bytes, 4, f->fourth);
    }
}

void vkc_from_image(const VkcForm *f, uint8_t *dst, size_t pitch, const uint8_t *src, size_t bytes, size_t n) {
    size_t in = vkc_image_bytes(f, bytes);
    for (; n--; src += in, dst += pitch) switch (f->comp) {
        case 0: memcpy(dst, src, bytes); break;
        case 1: narrow(dst, dst + bytes, src, 1); break;
        case 2: narrow(dst, dst + bytes, src, 2); break;
        default: narrow(dst, dst + bytes, src, 4);
    }
}

// ---- whole levels
VkcShape vkc_shape(const nvn_texdesc *d, uint32_t levels, uint32_t layers) {
    int one = nvn_tex_is_linear(d);
    return (VkcShape){.w = d->width, .h = flat(d) ? 1 : d->height, .d = deep(d) ? d->depth : 1,
                      .levels = one ? 1 : levels, .layers = one || deep(d) ? 1 : layers};
}

uint64_t vkc_parts(const VkcShape *s, VkcBlock b, uint32_t align, VkcPart *out) {
    uint64_t end = 0;
    for (uint32_t level = 0; level < s->levels; level++) {
        VkcPart p = {.level = level, .w = level_side(s->w, level), .h = level_side(s->h, level), .slices = level_side(s->d, level)};
        p.row = blocks(p.w, b.bw) * b.bytes;
        p.rows = blocks(p.h, b.bh);
        p.pitch = blocks(p.row, align) * align;
        p.bytes = (uint64_t)p.pitch * p.rows * p.slices;
        for (; p.layer < s->layers; p.layer++) {
            p.at = end;
            *out++ = p;
            end += (p.bytes + 15) & ~15ull;
        }
    }
    return end;
}

uint32_t vkc_cut(VkcPart *p, uint32_t from, uint32_t n, uint64_t max, uint64_t *bytes) {
    uint64_t end = 0;
    uint32_t i = from;
    do {
        p[i].at = end;
        end += (p[i].bytes + 15) & ~15ull;
    } while (++i < n && end + ((p[i].bytes + 15) & ~15ull) <= max);
    *bytes = end;
    return i;
}

VkBufferImageCopy vkc_copy(const VkcPart *p, VkcBlock b, VkImageAspectFlags aspect) {
    return (VkBufferImageCopy){.bufferOffset = p->at, .bufferRowLength = p->pitch / b.bytes * b.bw, .bufferImageHeight = p->rows * b.bh,
                               .imageSubresource = {aspect, p->level, p->layer, 1}, .imageExtent = {p->w, p->h, p->slices}};
}

int vkc_deswz(const nvn_texdesc *d, uint64_t size, const VkcPart *p, VkDeswzRegion *o) {
    uint32_t row, rows, slices, bytes;
    uint64_t base;
    unsigned high, thick;   // log2 of the tiles in a block, down and in depth
    if (p->pitch % 16 || nvn_deswizzle_geom(d, p->level, p->layer, &row, &rows, &slices, &base, &high, &thick, &bytes) ||
        row != p->row || rows != p->rows || slices != p->slices || base >= size)
        return 0;
    uint64_t across = blocks(row, 64), down = blocks(rows, 8u << high), in = blocks(slices, 1u << thick);
    uint64_t held = across * down * in * (512ull << (high + thick));
    if (held > size - base) held = size - base;   // the last level may end inside its block
    if (across * down > UINT32_MAX || held / 16 > UINT32_MAX) return 0;
    *o = (VkDeswzRegion){.src = base, .dst = p->at, .segs = (uint32_t)(held / 16), .pitch16 = p->pitch / 16, .rows = rows,
                         .slices = slices, .th = high, .td = thick, .gobs_x = (uint32_t)across, .blocks_y = (uint32_t)down};
    return 1;
}

int vkc_linear(const nvn_texdesc *d, uint64_t size, VkcPart *o) {
    int bw, bh, bytes = nvn_fmt_bpb(d->format, &bw, &bh);
    if (!bytes || d->samples > 1 ||
        (d->target != NVN_TEXTURE_TARGET_1D && d->target != NVN_TEXTURE_TARGET_2D && d->target != NVN_TEXTURE_TARGET_RECTANGLE))
        return 0;
    VkcShape s = vkc_shape(d, 1, 1);
    uint32_t stride = nvn_tex_linear_stride(d);
    vkc_parts(&s, (VkcBlock){(uint8_t)bw, (uint8_t)bh, (uint8_t)bytes}, 1, o);
    if (!o->row || stride < o->row || stride % (uint32_t)bytes) return 0;
    o->pitch = stride;
    o->bytes = (uint64_t)stride * (o->rows - 1) + o->row;
    return o->bytes <= size;
}

// ---- boxes
int vkc_box(const nvn_texdesc *d, const view_t *v, const NVNcopyRegion *r, uint64_t row, uint64_t img, VkcBox *o) {
    int bw, bh, bytes = nvn_fmt_bpb(d->format, &bw, &bh);
    if (!bytes || r->width < 1 || r->height < 1 || (r->xoffset | r->yoffset | r->zoffset | r->depth) < 0 || r->xoffset % bw || r->yoffset % bh)
        return 0;
    uint32_t z = (uint32_t)r->zoffset, first = v && v->set_layers ? v->min_layer : 0;
    *o = (VkcBox){.level = v && v->set_levels ? v->base_level : 0, .n = r->depth ? (uint32_t)r->depth : 1, .deep = deep(d),
                  .x = (uint32_t)r->xoffset, .y = (uint32_t)r->yoffset, .w = (uint32_t)r->width, .h = (uint32_t)r->height};
    if (o->deep) o->slice = z; else o->layer = first + z;
    o->xb = o->x / (uint32_t)bw * (uint32_t)bytes, o->wb = blocks(o->w, (uint32_t)bw) * (uint32_t)bytes;
    o->yb = o->y / (uint32_t)bh, o->hb = blocks(o->h, (uint32_t)bh);
    o->row = row ? row : o->wb;
    o->img = img ? img : o->row * o->hb;
    return 1;
}

// The rest of a side from an offset on.
static int rest(uint32_t side, int from) { return from >= 0 && (uint32_t)from < side ? (int)(side - (uint32_t)from) : 0; }

int vkc_region(const nvn_texdesc *d, const view_t *v, const NVNcopyRegion *r, int64_t row, VkcBox *o) {
    VkcShape s = vkc_shape(d, 1, 1);
    uint32_t level = v && v->set_levels ? v->base_level : 0;
    NVNcopyRegion all = *r;
    if (r->width < 1) all.width = rest(level_side(s.w, level), r->xoffset);
    if (r->height < 1) all.height = rest(level_side(s.h, level), r->yoffset);
    if (r->depth < 1) all.depth = 1;
    return vkc_box(d, v, &all, row > 0 ? (uint64_t)row : 0, 0, o);
}

int vkc_inside(const VkcBox *b, const VkcShape *s) {
    return b->level < s->levels && (uint64_t)b->x + b->w <= level_side(s->w, b->level) && (uint64_t)b->y + b->h <= level_side(s->h, b->level) &&
           (b->deep ? (uint64_t)b->slice + b->n <= level_side(s->d, b->level) : (uint64_t)b->layer + b->n <= s->layers);
}

int vkc_is_level(const VkcBox *b, const VkcShape *s) {
    return !b->x && !b->y && b->w == level_side(s->w, b->level) && b->h == level_side(s->h, b->level) &&
           (!b->deep || (!b->slice && b->n == level_side(s->d, b->level)));
}

uint64_t vkc_box_bytes(const VkcBox *b) { return (uint64_t)(b->n - 1) * b->img + (uint64_t)(b->hb - 1) * b->row + b->wb; }

int vkc_rows(const VkcBox *b, VkcBlock k, VkBufferImageCopy *io) {
    if (b->row % k.bytes || b->row < b->wb || b->img % b->row) return 0;
    io->bufferRowLength = (uint32_t)(b->row / k.bytes) * k.bw;
    io->bufferImageHeight = (uint32_t)(b->img / b->row) * k.bh;
    return 1;
}

void vkc_box_whole(const nvn_texdesc *d, uint32_t level, uint32_t layer, VkcBox *o) {
    view_t v = {.set_levels = 1, .set_layers = 1, .base_level = (uint8_t)level, .min_layer = (uint16_t)layer};
    VkcShape s = vkc_shape(d, 1, 1);
    NVNcopyRegion r = {.width = (int)level_side(s.w, level), .height = (int)level_side(s.h, level), .depth = (int)level_side(s.d, level)};
    vkc_box(d, &v, &r, 0, 0, o);
}

VkBufferImageCopy vkc_box_copy(const VkcBox *b, VkImageAspectFlags aspect) {
    return (VkBufferImageCopy){.imageSubresource = {aspect, b->level, b->layer, b->deep ? 1 : b->n},
                               .imageOffset = {(int32_t)b->x, (int32_t)b->y, (int32_t)b->slice},
                               .imageExtent = {b->w, b->h, b->deep ? b->n : 1}};
}

int vkc_box_store(const tex_t *t, const VkcBox *b, uint8_t *rows, size_t row, size_t img, int write, int whole_gobs) {
    for (uint32_t i = 0; i < b->n; i++, rows += img)
        if (nvn_texels_box(&t->d, b->level, b->deep ? 0 : b->layer + i, b->xb, b->yb, b->deep ? b->slice + i : 0, b->wb, b->hb,
                           t->mem, rows, row, !write, whole_gobs))
            return 0;
    return 1;
}

void vkc_box_zero(const VkcBox *b, uint8_t *rows) {
    for (uint32_t i = 0; i < b->n; i++)
        for (uint32_t y = 0; y < b->hb; y++) memset(rows + i * b->img + y * b->row, 0, b->wb);
}
