#include <string.h>

#include "cfg.h"
#include "host.h"
#include "vk_allow.h"
#include "vk_pipes.h"

enum { INTEL = 0x8086 };

void vkal_ask(const VkCtx *c, VkalDevice *d) {
    memset(d, 0, sizeof *d);
    VkPhysicalDevicePushDescriptorPropertiesKHR pushed = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR};
    VkPhysicalDeviceProperties2 properties = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &pushed};
    vkGetPhysicalDeviceProperties2(c->phys, &properties);
    // vk_device.c turns on all that these offer
    VkPhysicalDeviceProvokingVertexFeaturesEXT vertex = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT};
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    d->more.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT;
    if (c->has_eds3) features.pNext = &d->more;
    if (c->has_provoking_vertex) vertex.pNext = features.pNext, features.pNext = &vertex;
    vkGetPhysicalDeviceFeatures2(c->phys, &features);
    d->more.pNext = NULL;
    d->core = features.features;
    d->last_vertex = vertex.provokingVertexLast != 0;
    d->inputs = c->has_vertex_input_dynamic_state;
    d->most_pushed = pushed.maxPushDescriptors;
    d->vendor = c->props.vendorID, d->api = c->props.apiVersion;
}

static const char *asked(const char *setting) {         // NULL: the player leaves it to us
    const char *s = cfg_get(setting);
    return s && *s ? s : NULL;
}

// A state that commands could set, but that goes wrong with the driver named by fault. The player can have it either way.
static int trusted(const char *setting, const char *what, const char *fault) {
    const char *s = asked(setting);
    int on = s ? strcmp(s, "0") != 0 : !fault;
    if (!on) rt_log("vk_pipeline: %s is built into the pipelines (%s%s)", what, s ? setting : fault, s ? " = 0" : "");
    return on;
}

VkalRules vkal_rules(const VkalDevice *d) {
    VkalRules r = {.templates = cfg_bool("TOTK_DESC_TEMPLATE") != 0, .pushed_stage = GFX_STAGE_VS, .waiting = VKPS_SHARE};
    const char *s;

    // Pushing is the fastest way, but for Mesa's driver of Intel's cards: it copies the whole set to new memory for every
    // push while the GPU has the last one in use, which on an Arc B580 was half of the recording thread's time (#1226). Its
    // integrated GPUs, whose copies are cheaper, have not been measured.
    s = asked("TOTK_PUSH_STAGE");
    if (s ? strcmp(s, "none") != 0 : !vk_caps.anv_discrete) r.most_pushed = d->most_pushed;
    else rt_log("vk_pipeline: no descriptor sets are pushed");
    if (s && !strcmp(s, "fs")) r.pushed_stage = GFX_STAGE_FS;
    s = asked("TOTK_VS_OUTS");
    r.all_outputs = s && !strcmp(s, "all");

    // Vertex input: nothing is drawn with it by Intel's last Windows driver for its GPUs before Xe, which stayed at Vulkan
    // 1.3.215. The one for later integrated GPUs drew black rectangles over walls, trees and islands (#81, #970, #992); it
    // was not at fault with Mesa on the same GPUs (#989).
    int old = d->vendor == INTEL && d->api <= VK_MAKE_API_VERSION(0, 1, 3, 215);
    r.inputs = d->inputs && trusted("TOTK_VK_DYN_VERTEX", "vertex input",
                                    old ? "Intel's older Windows driver draws nothing otherwise"
                                    : vk_caps.intel_igpu_win ? "Intel's Windows driver for integrated GPUs draws black patches otherwise" : NULL);
    // AMD's own driver keeps compiled shaders on the disk by their SPIR-V and does not tell those for the one kind of vertex
    // input from those for the other: after a change of the setting the first frame is black or the device is lost. A
    // mark in the SPIR-V keeps them apart. The usual kind has none, so that nobody's cache is lost over it.
    if (vk_caps.amd_prop && d->inputs && !r.inputs) r.mark = 0x544b0001;

    const VkPhysicalDeviceExtendedDynamicState3FeaturesEXT *m = &d->more;
    r.clamp = m->extendedDynamicState3DepthClampEnable && d->core.depthClamp;
    r.polygon = m->extendedDynamicState3PolygonMode != 0;
    r.blends = m->extendedDynamicState3ColorBlendEnable != 0;
    r.blend = m->extendedDynamicState3ColorBlendEquation != 0;
    r.writes = m->extendedDynamicState3ColorWriteMask != 0;
    // Alpha to coverage: AMD's Windows driver for RDNA 2 and older applies it although the command says off, and characters
    // are black silhouettes, other surfaces checkerboards (#67). Intel's for integrated GPUs draws coloured noise on leaves
    // and wood (#419, #970, #992).
    r.a2c = m->extendedDynamicState3AlphaToCoverageEnable &&
            trusted("TOTK_VK_DYN_A2C", "alpha to coverage",
                    vk_caps.amd_sc ? "AMD's driver for RDNA 2 and older applies it always otherwise"
                    : vk_caps.intel_igpu_win ? "Intel's Windows driver for integrated GPUs draws coloured noise otherwise" : NULL);

    // Intel's driver has to be kept from building while a save copies the cache (vk_pipecache.c). For others it would only hold
    // draws up, by 55 ms for 120 MB.
    s = asked("TOTK_PIPE_CACHE_LOCK");
    r.hold_back = s && (!strcmp(s, "0") || !strcmp(s, "1")) ? *s == '1' : d->vendor == INTEL;

    // A part takes 0.1 ms from the driver's disk cache and 5-180 ms without it.
    s = asked("TOTK_GPL_DRAW_BUILD");
    if (s && !strcmp(s, "0")) r.waiting = VKPS_LEAVE;
    else if (!strcmp(cfg_value("TOTK_PIPE_WAIT"), "draw")) r.waiting = VKPS_ALONE;
    return r;
}
