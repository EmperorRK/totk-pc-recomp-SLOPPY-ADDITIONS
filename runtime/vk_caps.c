// What this GPU and its driver can do, and what the renderer and the translator do differently for it. Three steps: ask
// the driver (Facts), decide (vk_caps and what the translator is told), write both to the log.
//
// The home case is a GPU with 64-bit floats, storage buffers at any 4 bytes and shaders 32 lanes wide; with it the names
// in the shader cache carry nothing extra (gfx_shader.c gfx_shader_set_host). Everything else is a way around something
// a GPU lacks, and each can be forced on a GPU that lacks nothing, to try it there:
//   TOTK_VK_NO_FLOAT64=1     no 64-bit floats: the translator works them out in 32 bits
//   TOTK_VK_SSBO_ALIGN=<n>   storage buffers only at multiples of n: the translator adds the rest of the address in the
//                            shader, and the draw binds the address rounded down (vk_exec_draw.c)
//   TOTK_GPL=0               no pipeline libraries with fast linking: pipelines are built whole
//   TOTK_VK_SUBGROUP_PIN=0   no choice of the shader width: the GPU's own, and the translator is told it
//   TOTK_VK_SUBGROUP=<n>     another width than 32
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "vk.h"

enum { VENDOR_AMD = 0x1002, VENDOR_NVIDIA = 0x10de, VENDOR_INTEL = 0x8086 };
enum { MAXWELL_LANES = 32 };

VkCaps vk_caps = {.float64 = 1, .sg_size = MAXWELL_LANES};

// What the driver says.
static struct {
    VkPhysicalDeviceDriverProperties driver;
    int float64;
    int gpl, gpl_fast;           // pipeline libraries, and linking them fast
    uint32_t storage_align;      // where a storage buffer may start
    VkPhysicalDeviceSubgroupProperties lanes;
    int lanes_choice;            // a shader may ask for a width...
    uint32_t lanes_min, lanes_max;
    VkShaderStageFlags lanes_stages;   // ...in these stages
    uint32_t push_descriptors;
    int provoking_last;
    int blend_dynamic;           // blending switched or set while recording (VK_EXT_extended_dynamic_state3)
} facts;

static uint32_t number(const char *name, uint32_t otherwise) {
    const char *v = cfg_get(name);
    return v && *v ? (uint32_t)strtoul(v, NULL, 0) : otherwise;
}

static int power_of_two(uint32_t n) { return n && !(n & (n - 1)); }

// ---- before the device is made
void vk_caps_driver(VkPhysicalDevice p) {
    facts.driver = (VkPhysicalDeviceDriverProperties){.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 q = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &facts.driver};
    vkGetPhysicalDeviceProperties2(p, &q);
    const VkPhysicalDeviceType type = q.properties.deviceType;
    const VkDriverId id = facts.driver.driverID;
    const int anv = id == VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA;
    vk_caps.amd = q.properties.vendorID == VENDOR_AMD;
    vk_caps.amd_prop = id == VK_DRIVER_ID_AMD_PROPRIETARY;
    // RDNA 1 and 2 have a branch of AMD's driver to themselves. It names its compiler in driverInfo: "26.10.1 (AMD
    // proprietary shader compiler)", where the branch for RDNA 3 and 4 says LLPC.
    vk_caps.amd_sc = vk_caps.amd_prop && strstr(facts.driver.driverInfo, "shader compiler");
    vk_caps.mesa = anv || id == VK_DRIVER_ID_MESA_RADV || id == VK_DRIVER_ID_MESA_NVK;
    vk_caps.anv_discrete = anv && type == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    vk_caps.intel_igpu_win = id == VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS && type == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
}

void vk_caps_features(VkPhysicalDeviceFeatures *f) {
    facts.float64 = f->shaderFloat64 != 0;
    if (number("TOTK_VK_NO_FLOAT64", 0)) f->shaderFloat64 = VK_FALSE;
    vk_caps.float64 = f->shaderFloat64 != 0;
}

// Without libraries every new pipeline is built whole while the draw waits: frames of 0.5 to 1.2 s on an RX 6600 (issue
// #381). So they are on wherever linking them is fast. AMD's branch for RDNA 1 and 2 was once an exception for losing the
// device at boot (issue #5); the cause was elsewhere, writes past 3D BC images, and it boots with libraries.
int vk_caps_gpl(const VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT *f,
                const VkPhysicalDeviceGraphicsPipelineLibraryPropertiesEXT *p) {
    const char *v = cfg_get("TOTK_GPL");
    facts.gpl = f->graphicsPipelineLibrary != 0;
    facts.gpl_fast = p->graphicsPipelineLibraryFastLinking != 0;
    vk_caps.gpl = facts.gpl && facts.gpl_fast && !(v && strcmp(v, "0") == 0);
    return vk_caps.gpl;
}

// ---- after it: the rest of the facts
static void ask(const VkCtx *c) {
    VkPhysicalDevicePushDescriptorPropertiesKHR push = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR};
    VkPhysicalDeviceVulkan13Properties p13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES, .pNext = &push};
    facts.lanes = (VkPhysicalDeviceSubgroupProperties){.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES, .pNext = &p13};
    VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &facts.lanes};
    vkGetPhysicalDeviceProperties2(c->phys, &props);
    facts.lanes.pNext = NULL;
    facts.lanes_min = p13.minSubgroupSize, facts.lanes_max = p13.maxSubgroupSize;
    facts.lanes_stages = p13.requiredSubgroupSizeStages;
    facts.push_descriptors = push.maxPushDescriptors;
    facts.storage_align = (uint32_t)c->props.limits.minStorageBufferOffsetAlignment;

    // A structure of an extension the driver does not have must not be in the chain.
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT eds3 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT};
    VkPhysicalDeviceProvokingVertexFeaturesEXT provoking = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT};
    VkPhysicalDeviceVulkan13Features f13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f13};
    if (c->has_eds3) eds3.pNext = f13.pNext, f13.pNext = &eds3;
    if (c->has_provoking_vertex) provoking.pNext = f13.pNext, f13.pNext = &provoking;
    vkGetPhysicalDeviceFeatures2(c->phys, &features);
    facts.lanes_choice = f13.subgroupSizeControl != 0;
    facts.provoking_last = provoking.provokingVertexLast != 0;
    facts.blend_dynamic = eds3.extendedDynamicState3ColorBlendEnable || eds3.extendedDynamicState3ColorBlendEquation;
}

// ---- the decisions
typedef struct { uint32_t vs, fs, cs; } Lanes;

static uint32_t decide_storage(VkCtx *c) {   // the alignment in use
    const uint32_t forced = number("TOTK_VK_SSBO_ALIGN", 0);
    const uint32_t align = power_of_two(forced) && forced > facts.storage_align ? forced : facts.storage_align;
    c->props.limits.minStorageBufferOffsetAlignment = align;   // everybody else goes by the raised one too
    vk_caps.sbuf_align = align > 4 ? align : 0;
    return align;
}

// The game's shaders count on Maxwell's 32 lanes. A stage that cannot be held to a width runs at the GPU's own.
static Lanes decide_lanes(void) {
    const uint32_t want = number("TOTK_VK_SUBGROUP", MAXWELL_LANES), own = facts.lanes.subgroupSize;
    const int can = facts.lanes_choice && power_of_two(want) && want >= facts.lanes_min && want <= facts.lanes_max;
    const VkShaderStageFlags held = can && cfg_bool("TOTK_VK_SUBGROUP_PIN") ? facts.lanes_stages : 0;
    vk_caps.sg_size = want;
    vk_caps.sg_pin_stages = held;
    return (Lanes){held & VK_SHADER_STAGE_VERTEX_BIT ? want : own, held & VK_SHADER_STAGE_FRAGMENT_BIT ? want : own,
                   held & VK_SHADER_STAGE_COMPUTE_BIT ? want : own};
}

// A gather whose coordinate lies on the line between two texels: Maxwell and NVIDIA's later GPUs round it one way, AMD's
// and Intel's the other, and filtered shadows get dark lines along edges (docs/maxwell.md 2.10). The translator moves the
// coordinate by a part of the smallest step the GPU tells apart. The answer is that step in bits, 0: no move.
static uint32_t decide_gather(const VkCtx *c) {
    const uint32_t bits = number("TOTK_GATHER_BIAS", c->props.vendorID == VENDOR_NVIDIA ? 0 : c->props.limits.subTexelPrecisionBits);
    if (bits) rt_log("vk caps: gather coordinates biased for %u sub-texel bits (TOTK_GATHER_BIAS)", bits);
    return bits;
}

// Colour slots without a target below the last one with a target: with a dummy target there or empty. AMD's LLPC
// compiler, in Windows' driver for RDNA 3 and 4 and in AMDVLK, drops what a fragment shader writes to slot 1 when slot 0
// has no format and blending is dynamic. The pass that notes which object is where writes there, so Ultrahand, Fuse and
// Ascend find nothing (issue #1971). Decided before the first pipeline, whose key has the formats (vk_pipeline.c
// gkey_fill; the dummy: vk_standin.c standin_empty).
static void decide_empty_slots(void) {
    const char *v = cfg_get("TOTK_NULL_ATTACH");
    const int llpc = (vk_caps.amd_prop && !vk_caps.amd_sc) || facts.driver.driverID == VK_DRIVER_ID_AMD_OPEN_SOURCE;
    const int needed = llpc && facts.blend_dynamic;
    const int off = v && strcmp(v, "0") == 0, on = v && strcmp(v, "1") == 0;
    if (v && *v && !off && !on && strcmp(v, "auto")) rt_log("vk caps: TOTK_NULL_ATTACH=%s is not auto, 0 or 1: auto", v);
    vk_caps.null_attach = on || (needed && !off);
    if (vk_caps.null_attach)
        rt_log("vk caps: empty colour slots get a dummy attachment (%s)",
               on ? "TOTK_NULL_ATTACH=1" : "TOTK_NULL_ATTACH=auto: AMD LLPC with dynamic colour blend");
    else if (needed)
        rt_log("vk caps: empty colour slots stay empty (TOTK_NULL_ATTACH=0, overriding AMD LLPC workaround)");
}

// ---- the log: what a problem report shows of the GPU
static const char *yes(int on) { return on ? "yes" : "no"; }

static void log_gpu(const VkCtx *c) {
    const VkPhysicalDeviceProperties *p = &c->props;
    const uint32_t v = p->driverVersion, api = p->apiVersion;
    char version[48];   // each vendor packs it in its own way
    if (p->vendorID == VENDOR_NVIDIA) snprintf(version, sizeof version, "%u.%u.%u.%u", v >> 22, v >> 14 & 0xff, v >> 6 & 0xff, v & 0x3f);
    else if (p->vendorID == VENDOR_INTEL) snprintf(version, sizeof version, "%u.%u", v >> 14, v & 0x3fff);
    else snprintf(version, sizeof version, "%u.%u.%u", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v));
    rt_log("vk caps: %s, vendor %#06x device %#06x, driver %s \"%s\" (id %d, version %s, raw %#x), api %u.%u.%u", p->deviceName,
           p->vendorID, p->deviceID, facts.driver.driverName, facts.driver.driverInfo, (int)facts.driver.driverID, version, v,
           VK_API_VERSION_MAJOR(api), VK_API_VERSION_MINOR(api), VK_API_VERSION_PATCH(api));
}

static void log_extensions(VkPhysicalDevice p) {
    static const char *const names[5] = {"VK_KHR_index_type_uint8", "VK_EXT_index_type_uint8", "VK_EXT_attachment_feedback_loop_layout",
                                         "VK_EXT_attachment_feedback_loop_dynamic_state", "VK_EXT_graphics_pipeline_library"};
    static const VkFormat depths[5] = {VK_FORMAT_D16_UNORM, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_X8_D24_UNORM_PACK32,
                                       VK_FORMAT_D32_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT};
    int has[5] = {0};
    char can[5];
    uint32_t n = 0;
    vkEnumerateDeviceExtensionProperties(p, NULL, &n, NULL);
    VkExtensionProperties *all = calloc(n + 1, sizeof *all);
    if (!all || vkEnumerateDeviceExtensionProperties(p, NULL, &n, all) < 0) n = 0;
    for (uint32_t i = 0; i < n; i++)
        for (int k = 0; k < 5; k++) has[k] |= strcmp(all[i].extensionName, names[k]) == 0;
    free(all);
    for (int k = 0; k < 5; k++) {
        VkFormatProperties f = {0};
        vkGetPhysicalDeviceFormatProperties(p, depths[k], &f);
        can[k] = *yes(f.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT);
    }
    rt_log("vk caps: ext index_type_uint8 khr %d ext %d, attachment_feedback_loop_layout %d dynamic_state %d, "
           "graphics_pipeline_library %d; depth attachment D16 %c D24S8 %c X8D24 %c D32 %c D32S8 %c",
           has[0], has[1], has[2], has[3], has[4], can[0], can[1], can[2], can[3], can[4]);
}

void vk_caps_init(VkCtx *c) {
    ask(c);
    const uint32_t align = decide_storage(c);
    const Lanes told = decide_lanes();
    const uint32_t gather = decide_gather(c);
    // A register read before it is written has no value in SPIR-V, and Mesa's compilers make of that what suits them; there
    // the translator's variables start at 0 (docs/maxwell.md 3.12).
    const int zero = number("TOTK_ZERO_LOCALS", (uint32_t)vk_caps.mesa) != 0;
    gfx_shader_set_host(vk_caps.float64, vk_caps.sbuf_align, (const uint32_t[3]){told.vs, told.fs, told.cs}, gather, zero);
    decide_empty_slots();

    log_gpu(c);
    rt_log("vk caps: subgroup size %u, stages %#x, ops %#x; size control %d (%u-%u, required stages %#x)", facts.lanes.subgroupSize,
           (unsigned)facts.lanes.supportedStages, (unsigned)facts.lanes.supportedOperations, facts.lanes_choice, facts.lanes_min,
           facts.lanes_max, (unsigned)facts.lanes_stages);
    rt_log("vk caps: shaderFloat64 %d (enabled %d), storage buffer offset alignment %u (device %u), uniform %llu, "
           "maxPushDescriptors %u, provoking vertex ext %d last %d",
           facts.float64, vk_caps.float64, align, facts.storage_align,
           (unsigned long long)c->props.limits.minUniformBufferOffsetAlignment, facts.push_descriptors, c->has_provoking_vertex,
           facts.provoking_last);
    log_extensions(c->phys);
    rt_log("vk caps: gpl %s fast-link %s (graphicsPipelineLibrary %d%s)", yes(vk_caps.gpl), yes(facts.gpl_fast), facts.gpl,
           facts.gpl && facts.gpl_fast && !vk_caps.gpl ? ", off by TOTK_GPL=0" : "");
    rt_log("vk caps: fallbacks: float64 %s, storage buffers %s %u, subgroup pin %u on stages %#x, translator subgroup vs/fs/cs %u/%u/%u",
           vk_caps.float64 ? "native" : "softfloat64", vk_caps.sbuf_align ? "rounded down to" : "exact, alignment", align,
           vk_caps.sg_size, (unsigned)vk_caps.sg_pin_stages, told.vs, told.fs, told.cs);
}
