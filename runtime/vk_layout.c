#include "vk_layout.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"

typedef struct Kept {
    VklLayout l;                    // first: the callers' pointer
    struct Kept *next;
    VkPipelineLayout alone[2];
    uint32_t hash, first1, n;       // bindings from first1 on are of set 1
    VkDescriptorSetLayoutBinding b[];
} Kept;

static VklRules R;
static Kept *kept;
static uint64_t n_kept, n_push;

void vkl_open(const VklRules *r) { R = *r; }
void vkl_counts(uint64_t *layouts, uint64_t *with_push) { *layouts = n_kept, *with_push = n_push; }

// ---- what the shaders ask for

static VkDescriptorType type_of(int kind, const GfxShaderRes *r) {
    enum { BUFFER = 2 };            // GfxShaderRes.type: a texture or image that is a buffer
    int texels = (r->type & 0xff) == BUFFER;
    switch (kind) {
    case GFX_RES_UBO: return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    case GFX_RES_SSBO: return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    case GFX_RES_IMG: return texels ? VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    }
    return texels ? VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER : r->separate ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
}

// Into its place among the bindings from `first` on; 0 when that is taken.
static int insert(VklBindings *l, uint32_t first, VkPipeBinding b) {
    uint32_t i = l->n;
    while (i > first && l->b[i - 1].binding > b.binding) i--;
    if (i > first && l->b[i - 1].binding == b.binding) return 0;
    memmove(l->b + i + 1, l->b + i, (l->n++ - i) * sizeof *l->b);
    l->b[i] = b;
    return 1;
}

// Adds what a shader takes to the set that begins at `first`, its bindings raised by `raise`.
static int take(VklBindings *l, uint32_t first, int set, const GfxShader *s, uint32_t raise, char *why) {
    int stage = gfx_shader_stage(s);
    VkShaderStageFlags bit = stage == GFX_STAGE_VS ? VK_SHADER_STAGE_VERTEX_BIT : stage == GFX_STAGE_FS ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_COMPUTE_BIT;
    VkPipeBinding b = {.stage = (uint8_t)stage, .kind = VK_PIPE_SUPPORT, .type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .count = 1, .stages = bit, .set = (uint8_t)set};
    if (l->n == VKL_MOST) return snprintf(why, VKL_WHY, "too many bindings"), 0;
    if (l->n > first) l->b[first].stages |= bit;
    else insert(l, first, b);
    for (int kind = 0; kind < GFX_RES_KINDS; kind++) {
        const GfxShaderRes *r;
        for (int i = 0, n = gfx_shader_resources(s, kind, &r); i < n; i++) {
            if (l->n == VKL_MOST) return snprintf(why, VKL_WHY, "too many bindings"), 0;
            b.binding = (uint16_t)(r[i].binding + raise), b.kind = (uint8_t)kind, b.type = type_of(kind, &r[i]), b.count = r[i].count ? r[i].count : 1, b.res = &r[i];
            if (!r[i].binding || !insert(l, first, b)) return snprintf(why, VKL_WHY, "two resources at binding %u", r[i].binding), 0;
        }
    }
    return 1;
}

// A binding the shader's code has and its reflection does not: with such a layout the driver may do anything.
static int complete(const VklBindings *l, uint32_t first, const GfxShader *s, uint32_t raise, char *why) {
    enum { OP_FUNCTION = 54, OP_DECORATE = 71, BINDING = 33 };
    uint64_t n = 0;
    const uint32_t *w = gfx_shader_spirv(s, &n);
    for (uint64_t i = 5; w && i < n && w[i] >> 16 && (w[i] & 0xffff) != OP_FUNCTION; i += w[i] >> 16) {
        if ((w[i] & 0xffff) != OP_DECORATE || w[i] >> 16 < 4 || w[i + 2] != BINDING) continue;
        uint32_t want = w[i + 3] ? w[i + 3] + raise : 0, k = first;
        while (k < l->n && l->b[k].binding != want) k++;
        if (k == l->n) return snprintf(why, VKL_WHY, "the %s shader uses binding %u, which its reflection and layout lack", gfx_shader_stage(s) == GFX_STAGE_VS ? "vertex" : "fragment", w[i + 3]), 0;
    }
    return 1;
}

// ---- layouts

static VkDescriptorUpdateTemplate fill_template(const Kept *k, int set, const VkDescriptorSetLayoutBinding *b, uint32_t n) {
    int push = k->l.set[set].push;
    if (!R.create_template || !n || (push && !R.push_templates)) return VK_NULL_HANDLE;
    VkDescriptorUpdateTemplateEntry e[VKL_MOST];
    size_t at = 0;
    for (uint32_t i = 0; i < n; i++) {
        e[i] = (VkDescriptorUpdateTemplateEntry){b[i].binding, 0, b[i].descriptorCount, b[i].descriptorType, at, sizeof(VkDescSlot)};
        at += b[i].descriptorCount * sizeof(VkDescSlot);
    }
    VkDescriptorUpdateTemplateCreateInfo c = {
        VK_STRUCTURE_TYPE_DESCRIPTOR_UPDATE_TEMPLATE_CREATE_INFO, .descriptorUpdateEntryCount = n, .pDescriptorUpdateEntries = e,
        .templateType = push ? VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS_KHR : VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET,
        .descriptorSetLayout = k->l.set[set].layout, .pipelineLayout = k->l.all, .set = (uint32_t)set,
        .pipelineBindPoint = b[0].stageFlags & VK_SHADER_STAGE_COMPUTE_BIT ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS};
    VkDescriptorUpdateTemplate t;
    return R.create_template(R.device, &c, NULL, &t) == VK_SUCCESS ? t : VK_NULL_HANDLE;    // without one the set is written piece by piece
}

static VkPipelineLayout pipeline_layout(const Kept *k, VkDescriptorSetLayout a, VkDescriptorSetLayout b) {
    VkPipelineLayoutCreateInfo c = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = (uint32_t)k->l.sets, .pSetLayouts = (VkDescriptorSetLayout[]){a, b},
                                    .flags = k->l.sets == 2 ? VK_PIPELINE_LAYOUT_CREATE_INDEPENDENT_SETS_BIT_EXT : 0};
    VkPipelineLayout l;
    return vkCreatePipelineLayout(R.device, &c, NULL, &l) == VK_SUCCESS ? l : VK_NULL_HANDLE;
}

static void drop(Kept *k) {
    for (int s = 0; s < 2; s++) {
        if (k->l.set[s].fill) R.destroy_template(R.device, k->l.set[s].fill, NULL);
        if (k->alone[s]) vkDestroyPipelineLayout(R.device, k->alone[s], NULL);
        if (k->l.set[s].layout) vkDestroyDescriptorSetLayout(R.device, k->l.set[s].layout, NULL);
    }
    if (k->l.all) vkDestroyPipelineLayout(R.device, k->l.all, NULL);
    free(k);
}

void vkl_close(void) {
    for (Kept *k = kept, *next; k; k = next) next = k->next, drop(k);
    kept = NULL, n_kept = n_push = 0;
}

static const VklLayout *layout_for(const VklBindings *l, uint32_t first1, int sets, char *why) {
    VkDescriptorSetLayoutBinding b[VKL_MOST];
    uint32_t hash = first1 * 31u + (uint32_t)sets, pushed[2] = {0};
    for (uint32_t i = 0; i < l->n; i++) {
        const VkPipeBinding *p = &l->b[i];
        b[i] = (VkDescriptorSetLayoutBinding){p->binding, p->type, p->count, p->stages, NULL};
        hash = (hash ^ p->binding ^ (uint32_t)p->type << 10 ^ (uint32_t)p->count << 16 ^ (uint32_t)p->stages << 24) * 0x9e3779b1u;
        pushed[i >= first1] += p->count;
    }
    for (Kept *k = kept; k; k = k->next)
        if (k->hash == hash && k->n == l->n && k->first1 == first1 && k->l.sets == sets && !memcmp(k->b, b, l->n * sizeof *b)) return &k->l;

    Kept *k = calloc(1, sizeof *k + l->n * sizeof *b);
    if (!k) rt_fatal("vk: out of memory (descriptor layouts)");
    k->hash = hash, k->n = l->n, k->first1 = first1, k->l.sets = sets;
    memcpy(k->b, b, l->n * sizeof *b);
    int ok = 1;
    for (int s = 0; s < sets && ok; s++) {
        int may = sets == 1 || R.pushed_stage == (s ? GFX_STAGE_FS : GFX_STAGE_VS);
        k->l.set[s].push = may && pushed[s] && pushed[s] <= R.most_pushed;
        VkDescriptorSetLayoutCreateInfo c = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = s ? l->n - first1 : first1, .pBindings = k->b + (s ? first1 : 0),
                                             .flags = k->l.set[s].push ? VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR : 0};
        VkDescriptorSetLayout made;
        ok = vkCreateDescriptorSetLayout(R.device, &c, NULL, &made) == VK_SUCCESS;
        k->l.set[s].layout = ok ? made : VK_NULL_HANDLE;
    }
    if (!ok || !(k->l.all = pipeline_layout(k, k->l.set[0].layout, k->l.set[1].layout))) {
        drop(k), snprintf(why, VKL_WHY, "descriptor layout creation failed");
        return NULL;
    }
    for (int s = 0; s < sets; s++) k->l.set[s].fill = fill_template(k, s, k->b + (s ? first1 : 0), s ? l->n - first1 : first1);
    k->next = kept, kept = k;
    n_kept++, n_push += k->l.set[0].push || k->l.set[1].push;
    return &k->l;
}

const VklLayout *vkl_graphics(const GfxShader *vs, const GfxShader *fs, int apart, VklBindings *b, uint32_t *raised, char why[VKL_WHY]) {
    b->n = 0;
    if (vs && (!take(b, 0, 0, vs, 0, why) || !complete(b, 0, vs, 0, why))) return NULL;
    uint32_t first1 = apart ? b->n : 0, raise = 0;
    for (uint32_t i = 0; !apart && i < b->n; i++)
        if (b->b[i].binding + b->b[i].count - 1u > raise) raise = b->b[i].binding + b->b[i].count - 1u;
    if (fs && (!take(b, first1, apart != 0, fs, raise, why) || !complete(b, first1, fs, raise, why))) return NULL;
    *raised = raise;
    return layout_for(b, apart ? first1 : b->n, 1 + !!apart, why);
}

const VklLayout *vkl_compute(const GfxShader *cs, VklBindings *b, char why[VKL_WHY]) {
    b->n = 0;
    return take(b, 0, 0, cs, 0, why) ? layout_for(b, b->n, 1, why) : NULL;
}

VkPipelineLayout vkl_alone(const VklLayout *l, int set) {
    Kept *k = (Kept *)l;
    if (!k->alone[set]) k->alone[set] = pipeline_layout(k, set ? VK_NULL_HANDLE : l->set[0].layout, set ? l->set[1].layout : VK_NULL_HANDLE);
    return k->alone[set];
}
