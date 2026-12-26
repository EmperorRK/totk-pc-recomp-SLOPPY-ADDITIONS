// What a render target of the game comes to: see vk_target.h.
#include "vk_target.h"

#include <math.h>
#include <string.h>

#include "host.h"
#include "nvn_tex.h"
#include "platform/platform.h"
#include "tex.h"
#include "vk_standin.h"

static uint32_t at_level(uint32_t size, uint32_t level) { return size >> level ? size >> level : 1; }

// Can a texture of one format be drawn into as another? Both must exist in Vulkan as they are, with texels of one size;
// of a compressed texture (blocks) a texel of the view is a block.
static int seen_as(int texture, int view, int blocks, VkFormat *out) {
    TexVkFormat t, v;
    int tw, th, vw, vh, bytes = nvn_fmt_bpb(texture, &tw, &th);
    if (!bytes || bytes != nvn_fmt_bpb(view, &vw, &vh) || vw * vh != 1 || (tw * th != 1 && !blocks)) return 0;
    if (!tex_vk_format(texture, &t) || !tex_vk_format(view, &v) || t.vk != t.ideal || v.vk != v.ideal || v.depth || v.stencil) return 0;
    VkFormatProperties can;
    vkGetPhysicalDeviceFormatProperties(vk_ctx()->phys, v.vk, &can);
    *out = v.vk;
    return (can.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) != 0;
}

int target_of(const tex_t *t, const view_t *v, const VkTexImage *img, int depth, int scan, VkExecTarget *o) {
    memset(o, 0, sizeof *o);
    if (!(o->tex = t)) return 0;
    if (!img && scan) return t->mem != NULL;

    // A compressed texture is drawn into block by block: through a view of its blocks, or a stand-in where the driver
    // cannot do that (vk_standin.h).
    int bw, bh, blocks = img && !depth && img->block_views, stand_in = 0;
    if (img && !depth && !blocks && img->type != VK_IMAGE_TYPE_1D)
        stand_in = nvn_fmt_bpb(t->d.format, &bw, &bh) && bw == 4 && bh == 4;
    if (stand_in && scan) return 1;
    // The slices of a volume are drawn as the layers of an array.
    int volume = img && !depth && !stand_in && img->type == VK_IMAGE_TYPE_3D;
    VkImageUsageFlags use = depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (!img || (!stand_in && (!(img->usage & use) || (img->type != VK_IMAGE_TYPE_2D && !volume)))) {
        SAY_ONCE("a target of format %#x, kind %d, %ux%u cannot be drawn into: left out", t->d.format, t->d.target,
                 t->d.width, t->d.height);
        return 0;
    }

    uint32_t level = v && v->set_levels ? v->base_level : 0;
    if (level >= img->levels) {
        SAY_ONCE("a target is level %u of %u: left out", level, img->levels);
        return 0;
    }
    uint32_t have = img->type == VK_IMAGE_TYPE_3D && !depth ? at_level(img->depth, level) : img->layers, first = 0;
    if (stand_in && !have) have = 1;
    if (v && v->set_layers) first = v->min_layer;
    uint32_t n = first < have ? have - first : 0;
    if (v && v->set_layers && v->nlayers && v->nlayers < n) n = v->nlayers;
    if (!n) {
        SAY_ONCE("a target starts at layer %u of %u: left out", first, have);
        return 0;
    }

    int other = !depth && v && v->set_format;   // the view names a format
    VkFormat format = img->format;
    o->nvn_format = t->d.format;
    if (blocks || stand_in) {
        if (!other || !seen_as(t->d.format, v->format, 1, &format)) {
            SAY_ONCE("a compressed target of format %#x (%ux%u) is seen as %#x, which is no format for its blocks: left out",
                     t->d.format, t->d.width, t->d.height, other ? v->format : 0);
            return 0;
        }
        o->nvn_format = v->format;
        if (blocks && n > 1) {   // Vulkan allows a view of blocks one layer
            SAY_ONCE("a compressed target of format %#x has %u layers: only the first is drawn", t->d.format, n);
            n = 1;
        }
    } else if (other && v->format != t->d.format) {
        if (seen_as(t->d.format, v->format, 0, &format)) {
            o->nvn_format = v->format;
        } else {
            format = img->format;
            SAY_ONCE("a target of format %#x cannot be seen as %#x: drawn as it is", t->d.format, v->format);
        }
    }

    StandIn s = {0};
    if (stand_in && !standin_for(img, level, format, first, n, &s)) return 0;
    o->img = img, o->format = format;
    o->view_type = n > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    o->base_layer = first, o->layers = n;
    if (stand_in) {
        o->image = s.image, o->stand_in = s.view;
        o->aspect = VK_IMAGE_ASPECT_COLOR_BIT;
        o->width = s.width, o->height = s.height, o->samples = o->scale = 1;
        return 0;
    }
    o->aspect = depth ? img->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) : VK_IMAGE_ASPECT_COLOR_BIT;
    o->image = o->aspect ? img->image : VK_NULL_HANDLE;
    o->level = level, o->is3d = (uint8_t)volume, o->blocks = (uint8_t)blocks;
    o->width = at_level(img->width, level), o->height = at_level(img->height, level);
    if (blocks) o->width = (o->width + 3) / 4, o->height = (o->height + 3) / 4;
    o->samples = img->samples ? img->samples : 1;
    o->scale = img->scale ? img->scale : 1;
    return 0;
}

// ---- the pass

static uint32_t pass_side(double end) { return end < 1 ? 1 : end > 16384 ? 16384 : (uint32_t)end; }

// Without a target a pass reaches to the far corner of the viewport, or else of the scissor. The game draws a shader that
// only fills a storage buffer into a viewport of 1x1 texels away from the origin: a pass as wide as that viewport alone
// would not hold it, and the rock of the caves loses the light around it.
void vk_exec_noatt_dims(const VkExec *ex, uint32_t *w, uint32_t *h) {
    double x = 0, y = 0;
    if (ex->has_vp) {   // a side may be negative: the picture is upside down then
        const float *vp = ex->vp[0];
        x = ceil(fmax(vp[0], vp[0] + vp[2])), y = ceil(fmax(vp[1], vp[1] + vp[3]));
    }
    if (ex->has_scissor && fmin(x, y) < 1) x = (double)ex->scissor.x + ex->scissor.w, y = (double)ex->scissor.y + ex->scissor.h;
    *w = pass_side(x), *h = pass_side(y);
}

static void least(uint32_t *a, uint32_t b) { if (!*a || b < *a) *a = b; }

void target_pass(VkExec *ex, uint32_t slots) {
    VkPipeState *p = &ex->pipe;
    int32_t color[8], depth = 0;
    ex->pass_w = ex->pass_h = ex->pass_layers = ex->pass_samples = 0, ex->pass_scale = 1;
    ex->pass_depth = ex->pass_stencil = VK_FORMAT_UNDEFINED;
    for (int i = 0; i < 9; i++) {
        const VkExecTarget *t = i < 8 ? &ex->color[i] : &ex->depth;
        if (i < 8) ex->pass_color[i] = t->image ? t->format : VK_FORMAT_UNDEFINED, color[i] = t->image ? t->nvn_format : 0;
        if (!t->image) continue;
        if (i == 8) {
            depth = t->nvn_format;
            if (t->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ex->pass_depth = t->format;
            if (t->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ex->pass_stencil = t->format;
        }
        // What every target has; all have the same samples.
        least(&ex->pass_w, t->width), least(&ex->pass_h, t->height), least(&ex->pass_layers, t->layers);
        if (!ex->pass_samples) ex->pass_samples = t->samples;
        if (t->scale > ex->pass_scale) ex->pass_scale = t->scale;
    }
    ex->pass_noatt = !ex->pass_w;
    if (ex->pass_noatt) vk_exec_noatt_dims(ex, &ex->pass_w, &ex->pass_h), ex->pass_layers = 1;
    if (!ex->pass_samples) ex->pass_samples = 1;
    ex->pass_ncolor = slots;

    int colors = memcmp(color, p->color_fmt, sizeof color) != 0;
    if (colors || depth != p->depth_fmt || ex->pass_samples != p->samples) ex->pipe_gen++;
    if (colors) ex->ans_ok &= (uint8_t)~2u;   // the types the fragment shader writes
    memcpy(p->color_fmt, color, sizeof color);
    p->depth_fmt = depth, p->samples = (uint8_t)ex->pass_samples;
    p->sample_shading = 0;   // MSAA sets it for each draw (vk_msaa.c)
}
