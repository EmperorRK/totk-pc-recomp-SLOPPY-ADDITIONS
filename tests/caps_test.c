// Test of runtime/vk_caps.c on pretended GPUs: known cards by name (the cases), then random facts and settings against
// the rules, written down a second time here.
//   caps_test [random <seed>] [trace]
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "vk.h"
#ifdef CAPS_SRC   // another file in place of runtime/vk_caps.c
#include CAPS_SRC
#endif

#define CHECK(c, ...) do { if (!(c)) { printf("line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n%s", said); exit(1); } } while (0)
static char said[1 << 14];
static size_t said_n;
static uint32_t seed = 1;
static uint32_t rnd(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }
void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f);
    said_n += (size_t)vsnprintf(said + said_n, sizeof said - said_n, f, a);
    va_end(a);
    said[said_n++] = '\n', said[said_n] = 0;
}
enum { NO_F64, SSBO, GPL, PIN, LANES, GATHER, ZERO, EMPTY, SETTINGS };
static const char *const names[SETTINGS] = {"TOTK_VK_NO_FLOAT64", "TOTK_VK_SSBO_ALIGN", "TOTK_GPL", "TOTK_VK_SUBGROUP_PIN", "TOTK_VK_SUBGROUP",
                                            "TOTK_GATHER_BIAS", "TOTK_ZERO_LOCALS", "TOTK_NULL_ATTACH"};
static const char *set[SETTINGS];
const char *cfg_get(const char *n) {
    for (int i = 0; i < SETTINGS; i++) if (!strcmp(n, names[i])) return set[i];
    CHECK(0, "a setting nobody knows: %s", n);
}
int cfg_bool(const char *n) { const char *v = cfg_get(n); return !v || strcmp(v, "0"); }   // the one asked for is on by default

// ---- the GPU
typedef struct {
    uint32_t vendor, api, version;
    VkDriverId driver;
    const char *info;
    VkPhysicalDeviceType type;
    int f64, gpl, fast, choice, last, blend_on, blend_eq, eds3, provoking, exts;   // exts: a mask over ext_names
    uint32_t align, own, min, max, stages, texel_bits, push, depths;
} Gpu;
static Gpu g;
static const char *const ext_names[5] = {"VK_KHR_index_type_uint8", "VK_EXT_index_type_uint8", "VK_EXT_attachment_feedback_loop_layout",
                                         "VK_EXT_attachment_feedback_loop_dynamic_state", "VK_EXT_graphics_pipeline_library"};
#define PHYS ((VkPhysicalDevice)(uintptr_t)7)
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice p, VkPhysicalDeviceProperties2 *o) {
    CHECK(p == PHYS && o->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, "the question");
    o->properties.vendorID = g.vendor, o->properties.deviceType = g.type;
    for (VkBaseOutStructure *s = o->pNext; s; s = s->pNext) switch ((int)s->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES: {
            VkPhysicalDeviceDriverProperties *d = (void *)s;
            d->driverID = g.driver, strcpy(d->driverName, "driver"), strcpy(d->driverInfo, g.info);
            break;
        }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES: {
            VkPhysicalDeviceSubgroupProperties *d = (void *)s;
            d->subgroupSize = g.own, d->supportedStages = 0x3f, d->supportedOperations = 0xff;
            break;
        }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES: {
            VkPhysicalDeviceVulkan13Properties *d = (void *)s;
            d->minSubgroupSize = g.min, d->maxSubgroupSize = g.max, d->requiredSubgroupSizeStages = g.stages;
            break;
        }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR: ((VkPhysicalDevicePushDescriptorPropertiesKHR *)s)->maxPushDescriptors = g.push; break;
        default: CHECK(0, "a structure nobody knows: %d", (int)s->sType);
    }
}
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures2(VkPhysicalDevice p, VkPhysicalDeviceFeatures2 *o) {
    CHECK(p == PHYS && o->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, "the question");
    for (VkBaseOutStructure *s = o->pNext; s; s = s->pNext) switch ((int)s->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES: ((VkPhysicalDeviceVulkan13Features *)s)->subgroupSizeControl = (VkBool32)g.choice; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT:
            CHECK(g.provoking, "asked about provoking vertices without the extension");
            ((VkPhysicalDeviceProvokingVertexFeaturesEXT *)s)->provokingVertexLast = (VkBool32)g.last;
            break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT: {
            CHECK(g.eds3, "asked about dynamic state without the extension");
            VkPhysicalDeviceExtendedDynamicState3FeaturesEXT *d = (void *)s;
            d->extendedDynamicState3ColorBlendEnable = (VkBool32)g.blend_on, d->extendedDynamicState3ColorBlendEquation = (VkBool32)g.blend_eq;
            break;
        }
        default: CHECK(0, "a structure nobody knows: %d", (int)s->sType);
    }
}
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice p, const char *l, uint32_t *n, VkExtensionProperties *o) {
    (void)p, (void)l;
    uint32_t k = 0;
    for (int i = 0; i < 5; i++) if (g.exts >> i & 1) { if (o) strcpy(o[k].extensionName, ext_names[i]); k++; }
    *n = k;
    return VK_SUCCESS;
}
static int depth_index(VkFormat f) {
    return f == VK_FORMAT_D16_UNORM ? 0 : f == VK_FORMAT_D24_UNORM_S8_UINT ? 1 : f == VK_FORMAT_X8_D24_UNORM_PACK32 ? 2 : f == VK_FORMAT_D32_SFLOAT ? 3 : 4;
}
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice p, VkFormat f, VkFormatProperties *o) {
    (void)p;
    o->linearTilingFeatures = o->bufferFeatures = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
    o->optimalTilingFeatures = g.depths >> depth_index(f) & 1 ? VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
}

static struct { int calls, f64, zero; uint32_t align, lanes[3], gather; } told;
void gfx_shader_set_host(int f64, uint32_t align, const uint32_t lanes[3], uint32_t gather, int zero) {
    told.calls++, told.f64 = f64, told.align = align, told.gather = gather, told.zero = zero;
    memcpy(told.lanes, lanes, sizeof told.lanes);
}

static VkCtx c;
static void boot(void) {
    memset(&c, 0, sizeof c), memset(&told, 0, sizeof told);
    vk_caps = (VkCaps){.float64 = 1, .sg_size = 32};
    said_n = 0, said[0] = 0;
    c.phys = PHYS, c.has_eds3 = g.eds3, c.has_provoking_vertex = g.provoking;
    strcpy(c.props.deviceName, "card");
    c.props.vendorID = g.vendor, c.props.deviceID = 0x1234, c.props.driverVersion = g.version, c.props.apiVersion = g.api;
    c.props.limits.minStorageBufferOffsetAlignment = g.align, c.props.limits.minUniformBufferOffsetAlignment = 64;
    c.props.limits.subTexelPrecisionBits = g.texel_bits;
    VkPhysicalDeviceFeatures f = {.shaderFloat64 = (VkBool32)g.f64};
    const VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT lf = {.graphicsPipelineLibrary = (VkBool32)g.gpl};
    const VkPhysicalDeviceGraphicsPipelineLibraryPropertiesEXT lp = {.graphicsPipelineLibraryFastLinking = (VkBool32)g.fast};
    vk_caps_driver(PHYS);
    vk_caps_features(&f);
    CHECK((int)f.shaderFloat64 == vk_caps.float64, "the feature asked for");
    CHECK(vk_caps_gpl(&lf, &lp) == vk_caps.gpl, "the libraries asked for");
    vk_caps_init(&c);
    CHECK(told.calls == 1, "the translator is told once");
}

#define HAS(...) do { char w[512]; snprintf(w, sizeof w, __VA_ARGS__); CHECK(strstr(said, w), "not in the log: %s", w); } while (0)
static const Gpu rx9070 = {.vendor = 0x1002, .api = VK_MAKE_API_VERSION(0, 1, 4, 315), .version = VK_MAKE_API_VERSION(0, 2, 0, 377), .driver = VK_DRIVER_ID_AMD_PROPRIETARY,
                           .info = "26.10.1 (LLPC)", .type = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, .f64 = 1, .gpl = 1, .fast = 1, .choice = 1, .last = 1, .blend_on = 1,
                           .blend_eq = 1, .eds3 = 1, .provoking = 1, .exts = 31, .align = 4, .own = 64, .min = 32, .max = 64, .stages = 0x3f, .texel_bits = 8, .push = 32, .depths = 1 | 8 | 16};
static void cases(void) {
    g = rx9070, boot();
    CHECK(vk_caps.amd && vk_caps.amd_prop && !vk_caps.amd_sc && !vk_caps.mesa && vk_caps.null_attach && vk_caps.gpl && vk_caps.sg_pin_stages == 0x3f, "RX 9070");
    CHECK(told.f64 && !told.align && told.lanes[0] == 32 && told.lanes[1] == 32 && told.lanes[2] == 32 && told.gather == 8 && !told.zero, "RX 9070: the translator");
    HAS("version 2.0.377, raw 0x800179), api 1.4.315"); HAS("D16 y D24S8 n X8D24 n D32 y D32S8 y"); HAS("gpl yes fast-link yes (graphicsPipelineLibrary 1)");
    g.info = "26.10.1 (AMD proprietary shader compiler)", boot();
    CHECK(vk_caps.amd_sc && vk_caps.amd_prop && !vk_caps.null_attach && vk_caps.gpl, "RX 6600");
    g = rx9070, g.driver = VK_DRIVER_ID_MESA_RADV, g.info = "Mesa 26.1 shader compiler", boot();
    CHECK(vk_caps.amd && vk_caps.mesa && !vk_caps.amd_prop && !vk_caps.amd_sc && !vk_caps.anv_discrete && !vk_caps.null_attach && told.zero, "RADV");
    g = rx9070, g.vendor = 0x10de, g.driver = VK_DRIVER_ID_NVIDIA_PROPRIETARY, g.info = "581.29", g.version = 581u << 22 | 29u << 14, g.align = 16, g.own = g.min = g.max = 32, boot();
    CHECK(!vk_caps.amd && !vk_caps.mesa && !told.gather && told.align == 16 && vk_caps.sbuf_align == 16, "NVIDIA");
    HAS("version 581.29.0.0"); HAS("storage buffers rounded down to 16");
    g = rx9070, g.vendor = 0x8086, g.driver = VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA, g.info = "Mesa", g.f64 = 0, g.min = 8, g.max = 32, g.stages = VK_SHADER_STAGE_COMPUTE_BIT, g.own = 16, boot();
    CHECK(vk_caps.anv_discrete && vk_caps.mesa && !vk_caps.intel_igpu_win && !told.f64 && told.lanes[0] == 16 && told.lanes[1] == 16 && told.lanes[2] == 32, "Arc on Linux");
    HAS("softfloat64");
    g.driver = VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS, g.type = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, g.version = 101u << 14 | 6987, boot();
    CHECK(vk_caps.intel_igpu_win && !vk_caps.anv_discrete && !vk_caps.mesa, "Iris Xe"); HAS("version 101.6987,");
    // settings that name no width a GPU can run, and no alignment
    g = rx9070, g.min = 32, g.max = 64;
#ifndef CAPS_SRC
    set[LANES] = "48", boot();
    CHECK(!vk_caps.sg_pin_stages && told.lanes[0] == 64, "48 lanes");
#endif
    set[LANES] = "64", set[SSBO] = "48", boot();
    CHECK(vk_caps.sg_pin_stages && vk_caps.sg_size == 64 && told.lanes[1] == 64 && !told.align, "64 lanes");
    set[LANES] = NULL, set[SSBO] = "0x40", boot();
    CHECK(told.align == 64 && c.props.limits.minStorageBufferOffsetAlignment == 64, "64 bytes apart");
    HAS("alignment 64 (device 4)");
    set[SSBO] = NULL;
}

static const char *pick(const char *const *of, int n) { return of[rnd((uint32_t)n)]; }
#define PICK(...) pick((const char *const[]){__VA_ARGS__}, (int)(sizeof((const char *const[]){__VA_ARGS__}) / sizeof(char *)))

int main(int argc, char **argv) {
    const int trace = !strcmp(argv[argc - 1], "trace");
    if (argc > 2) seed = (uint32_t)atoi(argv[2]) * 7919u;
    if (!trace) cases();
    for (int round = 0; round < 300; round++) {
        static const uint32_t vendors[] = {0x1002, 0x10de, 0x8086, 0x1414};
        static const VkDriverId drivers[] = {VK_DRIVER_ID_AMD_PROPRIETARY, VK_DRIVER_ID_AMD_OPEN_SOURCE, VK_DRIVER_ID_MESA_RADV, VK_DRIVER_ID_NVIDIA_PROPRIETARY, VK_DRIVER_ID_MESA_NVK,
                                             VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS, VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA, VK_DRIVER_ID_MESA_LLVMPIPE};
        g = (Gpu){.vendor = vendors[rnd(4)], .api = rnd(1u << 23), .version = rnd(1u << 24) << 8 | rnd(256), .driver = drivers[rnd(8)],
                  .info = PICK("x (LLPC)", "x (AMD proprietary shader compiler)"), .type = (VkPhysicalDeviceType)(1 + rnd(3)), .f64 = (int)rnd(2), .gpl = rnd(4) > 0,
                  .fast = rnd(4) > 0, .choice = rnd(4) > 0, .last = (int)rnd(2), .blend_on = (int)rnd(2), .blend_eq = (int)rnd(2), .eds3 = (int)rnd(2), .provoking = (int)rnd(2),
                  .exts = (int)rnd(32), .align = 1u << rnd(9), .own = 8u << rnd(4), .min = 4u << rnd(5), .stages = rnd(64), .texel_bits = 4 + rnd(5), .push = 32 + rnd(3), .depths = rnd(32)};
        g.max = g.min << rnd(3);
        set[NO_F64] = PICK(NULL, NULL, "", "0", "1"), set[SSBO] = PICK(NULL, NULL, "", "16", "48", "0x100"), set[GPL] = PICK(NULL, "", "0", "1"), set[PIN] = PICK(NULL, "0", "1");
        set[LANES] = PICK(NULL, NULL, "", "16", "64", "0"), set[GATHER] = PICK(NULL, NULL, "0", "6"), set[ZERO] = PICK(NULL, NULL, "0", "1"), set[EMPTY] = PICK(NULL, "", "auto", "0", "1", "2");
        boot();
        if (trace) {
            fputs(said, stdout);
            printf("told %d %u %u/%u/%u %u %d; caps %d %u %u %#x %d %d %d %d %d %d %d %d\n", told.f64, told.align, told.lanes[0], told.lanes[1], told.lanes[2], told.gather, told.zero, vk_caps.float64,
                   vk_caps.sbuf_align, vk_caps.sg_size, (unsigned)vk_caps.sg_pin_stages, vk_caps.gpl, vk_caps.amd, vk_caps.amd_sc, vk_caps.amd_prop, vk_caps.mesa, vk_caps.anv_discrete, vk_caps.intel_igpu_win, vk_caps.null_attach);
            continue;
        }
#define SET(k) (set[k] && *set[k])
#define NUM(k, d) (SET(k) ? (uint32_t)strtoul(set[k], NULL, 0) : (d))
        const int mesa = g.driver == VK_DRIVER_ID_MESA_RADV || g.driver == VK_DRIVER_ID_MESA_NVK || g.driver == VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA;
        CHECK(vk_caps.float64 == (g.f64 && !NUM(NO_F64, 0)) && told.f64 == vk_caps.float64, "64-bit floats");
        CHECK(vk_caps.anv_discrete == (g.driver == VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA && g.type == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU), "Arc on Linux");
        CHECK(vk_caps.intel_igpu_win == (g.driver == VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS && g.type == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU), "Intel's integrated GPUs");
        const uint32_t forced = SET(SSBO) && strcmp(set[SSBO], "48") ? NUM(SSBO, 0) : 0, align = forced > g.align ? forced : g.align;
        CHECK(vk_caps.sbuf_align == (align > 4 ? align : 0) && told.align == vk_caps.sbuf_align && c.props.limits.minStorageBufferOffsetAlignment == align, "storage buffers");
        const uint32_t lanes = NUM(LANES, 32);
        const uint32_t held = g.choice && (!set[PIN] || strcmp(set[PIN], "0")) && lanes && lanes >= g.min && lanes <= g.max ? g.stages : 0;
        CHECK(vk_caps.sg_size == lanes && vk_caps.sg_pin_stages == held, "lanes %u on stages %#x, not %#x", lanes, (unsigned)vk_caps.sg_pin_stages, held);
        CHECK(told.lanes[0] == (held & 1 ? lanes : g.own) && told.lanes[1] == (held & 16 ? lanes : g.own) && told.lanes[2] == (held & 32 ? lanes : g.own), "lanes as the translator hears it");
        CHECK(vk_caps.gpl == (g.gpl && g.fast && !(SET(GPL) && *set[GPL] == '0')), "libraries");
        CHECK(told.gather == NUM(GATHER, g.vendor == 0x10de ? 0 : g.texel_bits), "gathers");
        CHECK(told.zero == (int)NUM(ZERO, (uint32_t)mesa) && vk_caps.mesa == mesa, "variables from 0");
        const int llpc = g.driver == VK_DRIVER_ID_AMD_OPEN_SOURCE || (g.driver == VK_DRIVER_ID_AMD_PROPRIETARY && !strcmp(g.info, "x (LLPC)"));
        const int needed = llpc && g.eds3 && (g.blend_on || g.blend_eq), mode = SET(EMPTY) ? *set[EMPTY] : 'a';
        CHECK(vk_caps.null_attach == (mode == '1' || (needed && mode != '0')), "empty colour slots");
        CHECK(!strstr(said, "is not auto") == (mode != '2'), "a wrong setting is named");
        CHECK(!strstr(said, "stay empty") == !(needed && mode == '0'), "a needed help turned off is named");
    }
    if (!trace) printf("ok\n");
    return 0;
}
