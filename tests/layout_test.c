// Runs runtime/vk_layout.c on a pretend device: random shaders, layouts asked for again and again, calls that fail. What
// the pipeline gets must have a place for every resource of its shaders, equal lists must share a layout, and nothing
// may be left when it closes.
// Compile with a runtime file's flags: clang <flags> tests/layout_test.c runtime/vk_layout.c -o t && ./t
#include "vk_layout.h"
#include "host.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d, step %d: %s\n", __LINE__, step, #c); fflush(stdout); _Exit(1); } } while (0)
enum { STEPS = 60000, SHADERS = 60, THINGS = 400000 };
static int step, push_templates = 1;
static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }

// ---- the device
typedef struct { int kind, live, sets, push; uint32_t n; VkDescriptorSetLayoutBinding *b; uint64_t of[2], set; VkPipelineLayoutCreateFlags flags; VkDescriptorUpdateTemplateEntry *e; VkPipelineBindPoint bind; } Thing;
static Thing th[THINGS];
static int n_things = 1, live, fail_in;
static char poor[THINGS];         // layouts made while a call failed: they may lack a template
static uint64_t new_thing(Thing t) { CHECK(n_things < THINGS); t.live = 1, live++, th[n_things] = t; return (uint64_t)n_things++; }
static void end(uint64_t i, int kind) { CHECK(th[i].live && th[i].kind == kind); th[i].live = 0, live--, free(th[i].b), free(th[i].e); }
static int fails(void) { return fail_in > 0 && !--fail_in; }
VkResult vkCreateDescriptorSetLayout(VkDevice d, const VkDescriptorSetLayoutCreateInfo *c, const VkAllocationCallbacks *a, VkDescriptorSetLayout *o) {
    (void)d, (void)a;
    if (fails()) return VK_ERROR_OUT_OF_HOST_MEMORY;
    CHECK(c->sType == VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    Thing t = {.kind = 1, .n = c->bindingCount, .push = !!(c->flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR), .b = malloc(c->bindingCount * sizeof *c->pBindings + 1)};
    memcpy(t.b, c->pBindings, c->bindingCount * sizeof *c->pBindings);
    for (uint32_t i = 0; i < t.n; i++) CHECK((!i || t.b[i].binding > t.b[i - 1].binding) && t.b[i].descriptorCount && !t.b[i].pImmutableSamplers);
    *o = (VkDescriptorSetLayout)new_thing(t);
    return VK_SUCCESS;
}
VkResult vkCreatePipelineLayout(VkDevice d, const VkPipelineLayoutCreateInfo *c, const VkAllocationCallbacks *a, VkPipelineLayout *o) {
    (void)d, (void)a;
    if (fails()) return VK_ERROR_OUT_OF_HOST_MEMORY;
    CHECK(c->sType == VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO && !c->pushConstantRangeCount && c->setLayoutCount >= 1 && c->setLayoutCount <= 2);
    Thing t = {.kind = 2, .sets = (int)c->setLayoutCount, .flags = c->flags};
    int pushed = 0;
    for (uint32_t i = 0; i < c->setLayoutCount; i++) {
        t.of[i] = (uint64_t)c->pSetLayouts[i];
        CHECK(t.of[i] ? th[t.of[i]].live && th[t.of[i]].kind == 1 : c->flags & VK_PIPELINE_LAYOUT_CREATE_INDEPENDENT_SETS_BIT_EXT);
        pushed += t.of[i] && th[t.of[i]].push;
    }
    CHECK(pushed <= 1);
    *o = (VkPipelineLayout)new_thing(t);
    return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL create_template(VkDevice d, const VkDescriptorUpdateTemplateCreateInfo *c, const VkAllocationCallbacks *a, VkDescriptorUpdateTemplate *o) {
    (void)d, (void)a;
    if (fails()) return VK_ERROR_OUT_OF_HOST_MEMORY;
    const Thing *s = &th[(uint64_t)c->descriptorSetLayout], *p = &th[(uint64_t)c->pipelineLayout];
    CHECK(s->live && p->live && p->of[c->set] == (uint64_t)c->descriptorSetLayout && c->descriptorUpdateEntryCount == s->n && s->n);
    CHECK((c->templateType == VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS_KHR) == s->push && (!s->push || push_templates));
    size_t at = 0;
    for (uint32_t i = 0; i < s->n; i++) {
        const VkDescriptorUpdateTemplateEntry *e = &c->pDescriptorUpdateEntries[i];
        CHECK(e->dstBinding == s->b[i].binding && e->descriptorType == s->b[i].descriptorType && e->descriptorCount == s->b[i].descriptorCount && !e->dstArrayElement && e->offset == at && e->stride == sizeof(VkDescSlot));
        at += e->stride * e->descriptorCount;
    }
    *o = (VkDescriptorUpdateTemplate)new_thing((Thing){.kind = 3, .set = c->set, .bind = c->pipelineBindPoint, .of = {(uint64_t)c->pipelineLayout}});
    return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL destroy_template(VkDevice d, VkDescriptorUpdateTemplate t, const VkAllocationCallbacks *a) { (void)d, (void)a; end((uint64_t)t, 3); }
void vkDestroyDescriptorSetLayout(VkDevice d, VkDescriptorSetLayout l, const VkAllocationCallbacks *a) { (void)d, (void)a; end((uint64_t)l, 1); }
void vkDestroyPipelineLayout(VkDevice d, VkPipelineLayout l, const VkAllocationCallbacks *a) { (void)d, (void)a; end((uint64_t)l, 2); }

// ---- shaders
typedef struct { int stage, n[GFX_RES_KINDS], twice, hidden; GfxShaderRes r[GFX_RES_KINDS][40]; uint32_t code[1200]; uint64_t words; } Sh;
static Sh sh[SHADERS];
int gfx_shader_stage(const GfxShader *s) { return ((const Sh *)s)->stage; }
int gfx_shader_resources(const GfxShader *s, int k, const GfxShaderRes **r) { *r = ((const Sh *)s)->r[k]; return ((const Sh *)s)->n[k]; }
const uint32_t *gfx_shader_spirv(const GfxShader *s, uint64_t *n) { *n = ((const Sh *)s)->words; return *n ? ((const Sh *)s)->code : NULL; }

static void make(Sh *s, int nth) {
    memset(s, 0, sizeof *s);
    s->stage = nth % 5 == 4 ? GFX_STAGE_CS : nth % 2 ? GFX_STAGE_FS : GFX_STAGE_VS;
    uint32_t places[200], n = 0, total = rnd(12), at = 5;
    if (nth % 11 == 10) total = 30 + rnd(100);
    for (uint32_t b = 1; n < total; n++) b += rnd(8) == 0, places[n] = b, b++;
    for (uint32_t i = n; i > 1; i--) { uint32_t j = rnd(i), t = places[j]; places[j] = places[i - 1], places[i - 1] = t; }
    for (uint32_t i = 0; i < n; i++) {
        int k = (int)rnd(GFX_RES_KINDS);
        if (s->n[k] == 40) continue;
        GfxShaderRes *r = &s->r[k][s->n[k]++];
        r->binding = (uint16_t)places[i], r->count = (uint16_t)(rnd(9) ? rnd(2) : 2 + rnd(5)), r->type = (uint16_t)rnd(4), r->separate = rnd(5) == 0;
        s->code[at++] = 4u << 16 | 71, s->code[at++] = 9, s->code[at++] = 33, s->code[at++] = places[i];
    }
    s->code[at++] = 4u << 16 | 71, s->code[at++] = 9, s->code[at++] = 33, s->code[at++] = 0;
    if (nth % 13 == 12) s->code[at++] = 4u << 16 | 71, s->code[at++] = 9, s->code[at++] = 33, s->code[at++] = 199, s->hidden = 199;
    if (nth % 17 == 16) {
        GfxShaderRes *first = NULL;
        for (int k = 0; k < GFX_RES_KINDS; k++)
            for (int i = 0; i < s->n[k]; i++)
                if (!first) first = &s->r[k][i];
                else if (!s->twice) s->r[k][i].binding = first->binding, s->twice = 1;
    }
    if (nth % 7 != 6 && !s->twice) s->words = at;
}
static int total(const Sh *s) { int n = 1; for (int k = 0; k < GFX_RES_KINDS; k++) n += s->n[k]; return n; }

static VkDescriptorType type(int k, const GfxShaderRes *r) {
    static const VkDescriptorType T[GFX_RES_KINDS][2] = {
        [GFX_RES_UBO] = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER}, [GFX_RES_SSBO] = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
        [GFX_RES_TEX] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER}, [GFX_RES_IMG] = {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER}};
    return k == GFX_RES_TEX && r->type != 2 && r->separate ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : T[k][r->type == 2];
}
static VkShaderStageFlags bit(const Sh *s) { return s->stage == GFX_STAGE_VS ? VK_SHADER_STAGE_VERTEX_BIT : s->stage == GFX_STAGE_FS ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_COMPUTE_BIT; }

static void has_all(const VklLayout *l, const VklBindings *b, const Sh *s, int set, uint32_t raise) {
    const Thing *t = &th[(uint64_t)l->set[set].layout];
    int found = 0;
    for (int k = 0; k < GFX_RES_KINDS; k++)
        for (int i = 0; i < s->n[k]; i++, found++) {
            const GfxShaderRes *r = &s->r[k][i];
            uint32_t j = 0, m = 0;
            while (j < b->n && b->b[j].res != r) j++;
            CHECK(j < b->n && b->b[j].binding == r->binding + raise && b->b[j].set == set && b->b[j].kind == k && b->b[j].stage == s->stage && b->b[j].stages == bit(s) && b->b[j].type == type(k, r) && b->b[j].count == (r->count ? r->count : 1));
            while (m < t->n && t->b[m].binding != r->binding + raise) m++;
            CHECK(m < t->n && t->b[m].descriptorType == type(k, r) && t->b[m].descriptorCount == b->b[j].count && t->b[m].stageFlags == bit(s));
        }
    CHECK(t->b[0].binding == 0 && t->b[0].descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER && t->b[0].stageFlags & bit(s));
}

int main(void) {
    VklRules R = {.create_template = create_template, .destroy_template = destroy_template, .push_templates = 1, .most_pushed = 32, .pushed_stage = GFX_STAGE_VS};
    uint64_t failed = 0, refused = 0, again = 0;
    for (int i = 0; i < SHADERS; i++) make(&sh[i], i);
    vkl_open(&R);
    static struct { const VklLayout *l; VklBindings b; } seen[SHADERS + 1][SHADERS + 1][2];
    for (step = 0; step < STEPS; step++) {
        if (step % 10000 == 5000) {         // another device: other rules
            vkl_close();
            CHECK(!live);
            memset(seen, 0, sizeof seen), memset(poor, 0, sizeof poor), n_things = 1;
            R.most_pushed = rnd(3) ? 1 + rnd(40) : 0, R.pushed_stage = rnd(2) ? GFX_STAGE_FS : GFX_STAGE_VS, R.push_templates = push_templates = (int)rnd(2), R.create_template = rnd(4) ? create_template : NULL;
            vkl_open(&R);
        }
        int a = (int)rnd(SHADERS), c = (int)rnd(SHADERS), apart = (int)rnd(2);
        const Sh *v = &sh[a], *f = &sh[c];
        VklBindings b;
        char why[VKL_WHY] = "";
        uint32_t raised = 77;
        const VklLayout *l;
        fail_in = rnd(6) ? 0 : 1 + (int)rnd(5);
        int before = live, asked = fail_in, ok;
        if (v->stage == GFX_STAGE_CS) {
            l = vkl_compute((const GfxShader *)v, &b, why), f = NULL, raised = 0, c = SHADERS, apart = 0, ok = !v->twice && total(v) <= VKL_MOST;
        } else {
            if (v->stage != GFX_STAGE_VS || (apart && rnd(9) == 0)) v = NULL;
            if (f->stage != GFX_STAGE_FS || rnd(9) == 0) f = NULL;
            if (!v && (!apart || !f)) continue;
            l = vkl_graphics((const GfxShader *)v, (const GfxShader *)f, apart, &b, &raised, why);
            int n = (v ? total(v) : 0) + (f ? total(f) - (v && !apart) : 0);
            ok = n <= VKL_MOST && !(v && (v->twice || (v->hidden && v->words))) && !(f && (f->twice || (f->hidden && f->words)));
            if (!v) a = SHADERS;
            if (!f) c = SHADERS;
        }
        CHECK(ok || !l);
        if (!l) {
            CHECK(*why && (!ok || (asked && !fail_in)) && live == before);
            refused += !ok, failed += ok;
            continue;
        }
        CHECK(l->sets == 1 + apart && !*why);
        if (live != before && asked) poor[(uint64_t)l->all] = 1;
        const Thing *all = &th[(uint64_t)l->all];
        CHECK(all->live && all->sets == l->sets && all->of[0] == (uint64_t)l->set[0].layout && all->of[1] == (uint64_t)l->set[1].layout && !!(all->flags & VK_PIPELINE_LAYOUT_CREATE_INDEPENDENT_SETS_BIT_EXT) == apart);
        if (v) has_all(l, &b, v, 0, 0);
        if (f) has_all(l, &b, f, apart, raised);
        CHECK((int)b.n == (v ? total(v) : 0) + (f ? total(f) - (v && !apart) : 0));
        CHECK(th[(uint64_t)l->set[0].layout].n + (apart ? th[(uint64_t)l->set[1].layout].n : 0) == b.n);
        uint32_t top = 0;
        for (uint32_t i = 0; v && f && !apart && i < b.n; i++)
            if (b.b[i].stage == GFX_STAGE_VS && b.b[i].binding + b.b[i].count - 1u > top) top = b.b[i].binding + b.b[i].count - 1u;
        CHECK(raised == top || !f);
        for (int s = 0; s < l->sets; s++) {
            const Thing *t = &th[(uint64_t)l->set[s].layout];
            uint32_t many = 0;
            for (uint32_t i = 0; i < t->n; i++) many += t->b[i].descriptorCount;
            CHECK(t->push == l->set[s].push && t->push == (many && many <= R.most_pushed && (!apart || R.pushed_stage == (s ? GFX_STAGE_FS : GFX_STAGE_VS))));
            uint64_t fill = (uint64_t)l->set[s].fill;
            if (fill) CHECK(th[fill].live && th[fill].set == (uint64_t)s && th[fill].of[0] == (uint64_t)l->all && th[fill].bind == (v && v->stage == GFX_STAGE_CS ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS));
            else CHECK(!t->n || !R.create_template || (t->push && !R.push_templates) || poor[(uint64_t)l->all]);
            for (uint32_t i = 0, from = s ? b.n - t->n : 0; i < t->n; i++) CHECK(b.b[from + i].binding == t->b[i].binding && b.b[from + i].stages == t->b[i].stageFlags && b.b[from + i].set == s);
        }
        if (seen[a][c][apart].l) { CHECK(seen[a][c][apart].l == l && live == before); again++; }
        seen[a][c][apart].l = l, seen[a][c][apart].b = b;
        if (apart && rnd(3) == 0) {
            fail_in = 0;
            int s = (int)rnd(2);
            VkPipelineLayout one = vkl_alone(l, s);
            CHECK(one && one == vkl_alone(l, s) && th[(uint64_t)one].of[s] == (uint64_t)l->set[s].layout && !th[(uint64_t)one].of[!s]);
        }
    }
    uint64_t layouts, push;
    vkl_counts(&layouts, &push);
    CHECK(layouts > 100 && push <= layouts);
    // Equal lists of other shaders share
    Sh twin = sh[0];
    VklBindings b;
    char why[VKL_WHY];
    uint32_t raised;
    fail_in = 0;
    CHECK(vkl_graphics((const GfxShader *)&twin, NULL, 0, &b, &raised, why) == vkl_graphics((const GfxShader *)&sh[0], NULL, 0, &b, &raised, why));
    // A vertex shader that fills the list leaves no place for the fragment shader's support buffer
    static Sh full = {.stage = GFX_STAGE_VS};
    for (int i = 0; i < VKL_MOST - 1; i++) full.r[i % GFX_RES_KINDS][i / GFX_RES_KINDS] = (GfxShaderRes){.binding = (uint16_t)(i + 1), .count = 1}, full.n[i % GFX_RES_KINDS]++;
    Sh small = {.stage = GFX_STAGE_FS};
    struct { VklBindings b; uint8_t guard[64]; } room = {0};
    CHECK(vkl_graphics((const GfxShader *)&full, NULL, 1, &room.b, &raised, why) && room.b.n == VKL_MOST);
    CHECK(!vkl_graphics((const GfxShader *)&full, (const GfxShader *)&small, 1, &room.b, &raised, why));
    for (int i = 0; i < 64; i++) CHECK(!room.guard[i]);
    vkl_close();
    CHECK(!live);
    printf("ok: %d steps, %llu the same again, %llu refused, %llu failed, %llu layouts\n", STEPS, (unsigned long long)again, (unsigned long long)refused, (unsigned long long)failed, (unsigned long long)layouts);
    return 0;
}
