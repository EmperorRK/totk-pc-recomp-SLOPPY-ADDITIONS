#include "vk_astc_plan.h"

#include <stdlib.h>
#include <string.h>

#include "host.h"

typedef struct { VkDeviceSize blocks, texels, bc; } Size;
static VkDeviceSize sum(Size s) { return s.blocks + s.texels + s.bc; }
static uint32_t over(uint32_t a, uint32_t b) { return (a + b - 1) / b; }
static VkDeviceSize more(VkDeviceSize a, VkDeviceSize b) { return a > b ? a : b; }
static uint32_t less(uint32_t a, uint32_t b) { return a < b ? a : b; }

static Size size_of(uint32_t w, uint32_t h, uint32_t slices, uint32_t bw, uint32_t bh, int bc) {
    return (Size){(VkDeviceSize)over(w, bw) * over(h, bh) * slices * 16, (VkDeviceSize)w * h * slices * 4,
                  bc ? (VkDeviceSize)over(w, 4) * over(h, 4) * slices * 16 : 0};
}

void astc_plan(AstcPlan *p, const VkAstcRegion *rg, int n, uint32_t bw, uint32_t bh, int bc, int split) {
    memset(p, 0, sizeof *p);
    int room = 0;
    Size step = {0};
    for (const VkAstcRegion *r = rg; r < rg + n; r++) {
        if (!r->w || !r->h || !r->slices) continue;
        uint32_t slices = r->slices, rows = r->h;   // of a part
        const VkDeviceSize one = sum(size_of(r->w, r->h, 1, bw, bh, bc));
        if (split && one * slices > ASTC_STEP_MOST) {
            slices = (uint32_t)(ASTC_STEP_MOST / one);
            if (!slices) {   // not even one: rows of blocks, with bc as many as also fill rows of BC3 blocks
                const uint32_t unit = !bc || bh % 4 == 0 ? bh : bh % 2 ? bh * 4 : bh * 2;
                const uint32_t units = (uint32_t)(ASTC_STEP_MOST / sum(size_of(r->w, unit, 1, bw, bh, bc)));
                slices = 1, rows = unit * (units ? units : 1);
            }
        }
        const uint32_t across = over(r->w, bw), down = over(r->h, bh);
        for (uint32_t z = 0; z < r->slices; z += slices)
            for (uint32_t y = 0; y < r->h; y += rows) {
                if (p->parts == room) {
                    room = room ? room * 2 : n + 16;
                    p->part = realloc(p->part, (size_t)room * sizeof *p->part);
                    if (!p->part) rt_fatal("vk: out of memory (the parts of an ASTC upload)");
                }
                AstcPart *o = &p->part[p->parts++];
                o->r = *r;
                o->r.h = less(rows, r->h - y), o->r.slices = less(slices, r->slices - z);
                o->r.offset.y += (int32_t)y, o->r.offset.z += (int32_t)z;
                o->r.src += ((VkDeviceSize)z * down + y / bh) * across * 16;
                o->across = across, o->down = over(o->r.h, bh);
                const Size s = size_of(o->r.w, o->r.h, o->r.slices, bw, bh, bc);
                if (!p->steps || sum(step) + sum(s) > ASTC_STEP_MOST) p->steps++, step = (Size){0};
                o->step = p->steps - 1;
                o->blocks_at = step.blocks, o->texels_at = step.texels, o->bc_at = step.bc;
                step = (Size){step.blocks + s.blocks, step.texels + s.texels, step.bc + s.bc};
                p->blocks = more(p->blocks, step.blocks), p->texels = more(p->texels, step.texels), p->bc = more(p->bc, step.bc);
                p->all_texels += s.texels / 4;
            }
    }
}

void astc_plan_free(AstcPlan *p) { free(p->part); }
