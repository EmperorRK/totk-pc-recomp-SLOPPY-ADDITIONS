// What the pipelines may use (runtime/vk_allow.c), for every kind of driver and every setting: a table of what has been
// seen on real GPUs, and that a setting always wins over it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "vk_allow.h"
#include "vk_pipes.h"

#define CHECK(x) ((x) ? (void)0 : (printf("line %d: %s\n", __LINE__, #x), exit(1)))
static int lines;
void rt_log(const char *f, ...) { (void)f, lines++; }
VkCaps vk_caps;

static struct { const char *name, *value; } set[4];
const char *cfg_get(const char *k) {
    for (int i = 0; i < 4; i++) if (set[i].name && !strcmp(set[i].name, k)) return set[i].value;
    return NULL;
}
const char *cfg_value(const char *k) {
    const char *v = cfg_get(k);
    CHECK(!strcmp(k, "TOTK_PIPE_WAIT") || !strcmp(k, "TOTK_DESC_TEMPLATE"));
    return v && *v ? v : k[5] == 'P' ? "default" : "1";
}
int cfg_bool(const char *k) { return strcmp(cfg_value(k), "0") != 0; }
static void with(const char *name, const char *value) { memset(set, 0, sizeof set), set[0].name = name, set[0].value = value; }

// ---- the driver
static VkPhysicalDeviceExtendedDynamicState3FeaturesEXT offers;
static int asked_more, asked_vertex;
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice p, VkPhysicalDeviceProperties2 *o) {
    CHECK(p == (VkPhysicalDevice)7);
    VkPhysicalDevicePushDescriptorPropertiesKHR *d = o->pNext;
    CHECK(d->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR), d->maxPushDescriptors = 32;
}
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures2(VkPhysicalDevice p, VkPhysicalDeviceFeatures2 *o) {
    CHECK(p == (VkPhysicalDevice)7 && o->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
    o->features.depthClamp = o->features.logicOp = 1;
    asked_more = asked_vertex = 0;
    for (VkBaseOutStructure *n = o->pNext; n; n = n->pNext)
        if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT) ((VkPhysicalDeviceProvokingVertexFeaturesEXT *)n)->provokingVertexLast = 1, asked_vertex++;
        else CHECK(n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT), ((VkPhysicalDeviceExtendedDynamicState3FeaturesEXT *)n)->extendedDynamicState3PolygonMode = 1, asked_more++;
}

enum { AMD = 0x1002, NVIDIA = 0x10de, INTEL = 0x8086 };
static VkalDevice good(uint32_t vendor) {
    VkalDevice d = {.vendor = vendor, .api = VK_MAKE_API_VERSION(0, 1, 4, 300), .most_pushed = 32, .inputs = 1, .last_vertex = 1, .more = offers};
    d.core.depthClamp = 1;
    memset(&vk_caps, 0, sizeof vk_caps), memset(set, 0, sizeof set), lines = 0;
    return d;
}
static int all_on(const VkalRules *r) { return r->inputs && r->clamp && r->polygon && r->blends && r->blend && r->writes && r->a2c; }

int main(void) {
    offers.extendedDynamicState3DepthClampEnable = offers.extendedDynamicState3PolygonMode = offers.extendedDynamicState3ColorBlendEnable = 1;
    offers.extendedDynamicState3ColorBlendEquation = offers.extendedDynamicState3ColorWriteMask = offers.extendedDynamicState3AlphaToCoverageEnable = 1;

    // what is asked of the driver: only what it knows
    for (int k = 0; k < 8; k++) {
        VkCtx c = {.phys = (VkPhysicalDevice)7, .has_eds3 = k & 1, .has_provoking_vertex = k >> 1 & 1, .has_vertex_input_dynamic_state = k >> 2};
        c.props.vendorID = 5, c.props.apiVersion = 6;
        VkalDevice d;
        memset(&d, 0xff, sizeof d), vkal_ask(&c, &d);
        CHECK(asked_more == (k & 1) && asked_vertex == (k >> 1 & 1) && d.last_vertex == (k >> 1 & 1) && d.inputs == k >> 2);
        CHECK((int)d.more.extendedDynamicState3PolygonMode == (k & 1) && !d.more.extendedDynamicState3ColorWriteMask && !d.more.pNext);
        CHECK(d.most_pushed == 32 && d.vendor == 5 && d.api == 6 && d.core.depthClamp && d.core.logicOp && !d.core.geometryShader);
    }

    // a driver without faults: all it has, and nothing to say
    VkalDevice d = good(NVIDIA);
    VkalRules r = vkal_rules(&d);
    CHECK(all_on(&r) && r.templates && !r.all_outputs && !r.hold_back && r.most_pushed == 32 && r.pushed_stage == GFX_STAGE_VS && r.waiting == VKPS_SHARE && !r.mark && !lines);
    d = good(AMD), vk_caps.amd = vk_caps.amd_prop = 1, r = vkal_rules(&d), CHECK(all_on(&r) && !r.mark && !r.hold_back && !lines);
    d = good(INTEL), r = vkal_rules(&d), CHECK(all_on(&r) && r.hold_back && r.most_pushed == 32 && !lines);

    // each state by itself, and depth clamp only where there is one
    for (int k = 0; k < 7; k++) {
        d = good(NVIDIA), d.inputs = k == 6, memset(&d.more, 0, sizeof d.more);
        VkBool32 *one[] = {&d.more.extendedDynamicState3DepthClampEnable, &d.more.extendedDynamicState3PolygonMode, &d.more.extendedDynamicState3ColorBlendEnable,
                           &d.more.extendedDynamicState3ColorBlendEquation, &d.more.extendedDynamicState3ColorWriteMask, &d.more.extendedDynamicState3AlphaToCoverageEnable};
        if (k < 6) *one[k] = 1;
        r = vkal_rules(&d);
        CHECK(r.clamp == (k == 0) && r.polygon == (k == 1) && r.blends == (k == 2) && r.blend == (k == 3) && r.writes == (k == 4) && r.a2c == (k == 5) && r.inputs == (k == 6) && !lines);
        d.core.depthClamp = 0, r = vkal_rules(&d), CHECK(!r.clamp);
    }

    // the drivers with faults, as they are, with the setting on, and off, and empty
    static const char *const say[] = {NULL, "1", "0", ""};
    for (int who = 0; who < 7; who++)
        for (int k = 0; k < 4; k++) {
            uint32_t vendor = who < 2 ? AMD : who < 6 ? INTEL : NVIDIA;
            d = good(vendor);
            if (who == 0) vk_caps.amd_prop = vk_caps.amd_sc = 1;                // RDNA 2 and older
            if (who == 1) vk_caps.amd_prop = 1;                                 // later ones
            if (who == 2) d.api = VK_MAKE_API_VERSION(0, 1, 3, 215);            // Intel before Xe
            if (who == 3) d.api = VK_MAKE_API_VERSION(0, 1, 3, 216);
            if (who == 4) vk_caps.intel_igpu_win = 1;
            if (who == 5) vk_caps.anv_discrete = 1;
            if (who == 6) d.api = VK_MAKE_API_VERSION(0, 1, 3, 200);            // old, but not Intel's
            int faulty = who == 2 || who == 4, off = k == 2 || (k != 1 && faulty);
            with("TOTK_VK_DYN_VERTEX", say[k]), lines = 0, r = vkal_rules(&d);
            CHECK(r.inputs == !off && r.mark == (off && who < 2 ? 0x544b0001 : 0));
            CHECK(r.a2c == !(who == 0 || who == 4) && lines == off + !r.a2c + (who == 5));
            faulty = who == 0 || who == 4, off = k == 2 || (k != 1 && faulty);
            with("TOTK_VK_DYN_A2C", say[k]), lines = 0, r = vkal_rules(&d);
            CHECK(r.a2c == !off && r.inputs == !(who == 2 || who == 4) && !r.mark && lines == off + !r.inputs + (who == 5));
            CHECK(r.most_pushed == (who == 5 ? 0 : 32) && r.hold_back == (vendor == INTEL));
        }
    // what is not there cannot be turned on, and is not spoken of; and no mark for it
    d = good(AMD), vk_caps.amd_prop = 1, d.inputs = 0, d.more.extendedDynamicState3AlphaToCoverageEnable = 0;
    with("TOTK_VK_DYN_VERTEX", "1"), set[1].name = "TOTK_VK_DYN_A2C", set[1].value = "1", r = vkal_rules(&d), CHECK(!r.inputs && !r.a2c && !r.mark && !lines);

    // pushed sets
    static const struct { const char *say; int most[2], stage; } push[] = {
        {NULL, {32, 0}, GFX_STAGE_VS}, {"", {32, 0}, GFX_STAGE_VS}, {"none", {0, 0}, GFX_STAGE_VS}, {"vs", {32, 32}, GFX_STAGE_VS}, {"fs", {32, 32}, GFX_STAGE_FS}};
    for (int k = 0; k < 10; k++) {
        d = good(INTEL), vk_caps.anv_discrete = k & 1, with("TOTK_PUSH_STAGE", push[k / 2].say), r = vkal_rules(&d);
        CHECK((int)r.most_pushed == push[k / 2].most[k & 1] && r.pushed_stage == push[k / 2].stage && lines == !r.most_pushed);
    }

    // the rest of the settings
    static const struct { const char *name, *say; int outputs, templates, hold[2], waiting; } rest[] = {
        {"TOTK_VS_OUTS", "all", 1, 1, {0, 1}, VKPS_SHARE}, {"TOTK_VS_OUTS", "union", 0, 1, {0, 1}, VKPS_SHARE},
        {"TOTK_DESC_TEMPLATE", "0", 0, 0, {0, 1}, VKPS_SHARE}, {"TOTK_DESC_TEMPLATE", "1", 0, 1, {0, 1}, VKPS_SHARE},
        {"TOTK_PIPE_CACHE_LOCK", "0", 0, 1, {0, 0}, VKPS_SHARE}, {"TOTK_PIPE_CACHE_LOCK", "1", 0, 1, {1, 1}, VKPS_SHARE},
        {"TOTK_PIPE_CACHE_LOCK", "auto", 0, 1, {0, 1}, VKPS_SHARE}, {"TOTK_PIPE_CACHE_LOCK", "10", 0, 1, {0, 1}, VKPS_SHARE},
        {"TOTK_GPL_DRAW_BUILD", "0", 0, 1, {0, 1}, VKPS_LEAVE}, {"TOTK_GPL_DRAW_BUILD", "1", 0, 1, {0, 1}, VKPS_SHARE},
        {"TOTK_PIPE_WAIT", "draw", 0, 1, {0, 1}, VKPS_ALONE}, {"TOTK_PIPE_WAIT", "default", 0, 1, {0, 1}, VKPS_SHARE}};
    for (size_t k = 0; k < 2 * sizeof rest / sizeof *rest; k++) {
        d = good(k & 1 ? INTEL : NVIDIA), with(rest[k / 2].name, rest[k / 2].say), r = vkal_rules(&d);
        CHECK(r.all_outputs == rest[k / 2].outputs && r.templates == rest[k / 2].templates && r.hold_back == rest[k / 2].hold[k & 1] && r.waiting == rest[k / 2].waiting && all_on(&r));
    }
    d = good(NVIDIA), with("TOTK_GPL_DRAW_BUILD", "0"), set[1].name = "TOTK_PIPE_WAIT", set[1].value = "draw", r = vkal_rules(&d), CHECK(r.waiting == VKPS_LEAVE);
    printf("ok\n");
    return 0;
}
