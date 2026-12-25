// The way to the GPU: the Vulkan instance, the choice among the GPUs there are, the device with everything of it we can
// use, the allocator (compiled in vk_vma.cpp) and the timeline all submissions count on. What a GPU must have is in
// `needed` and lacks(); all else is optional, asked for where the driver offers it, and noted in VkCtx.
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "memx.h"
#include "vk.h"
#include "platform/platform.h"
#include "vk_dlaa.h"
#include "vk_fault.h"
#include "vk_fg.h"
#include "vk_ffx.h"
#include "vk_fsr3.h"

static VkCtx gpu;
static int ready;
static PlatMutex lock = PLAT_MUTEX_INIT;

VkCtx *vk_ctx(void) { return ready ? &gpu : NULL; }

// ---- lists of extensions: what the driver offers, what we ask for
typedef struct { VkExtensionProperties *all; uint32_t n; } Offer;

static Offer offer_of(VkPhysicalDevice p) {   // NULL: of the instance
    Offer o = {0};
    if (p) vkEnumerateDeviceExtensionProperties(p, NULL, &o.n, NULL);
    else vkEnumerateInstanceExtensionProperties(NULL, &o.n, NULL);
    if (!(o.all = calloc(o.n + 1, sizeof *o.all))) o.n = 0;
    else if (p) vkEnumerateDeviceExtensionProperties(p, NULL, &o.n, o.all);
    else vkEnumerateInstanceExtensionProperties(NULL, &o.n, o.all);
    return o;
}

static int offers(const Offer *o, const char *name) {
    for (uint32_t i = 0; i < o->n; i++)
        if (strcmp(o->all[i].extensionName, name) == 0) return 1;
    return 0;
}

enum { NAMES = 80 };
typedef struct { const char *name[NAMES]; uint32_t n; } Names;

static void add(Names *w, const char *name) {
    for (uint32_t i = 0; i < w->n; i++)
        if (strcmp(w->name[i], name) == 0) return;   // a name twice is an error to Vulkan
    if (w->n < NAMES) w->name[w->n++] = name;
}

static int add_offered(Names *w, const Offer *o, const char *name) {
    const int there = offers(o, name);
    if (there) add(w, name);
    return there;
}

// ---- validation, and the driver's reports on addresses (vk_fault.c), which come by the same way
enum { MESSAGES = 500 };          // told in the log; the count goes on
static const char *not_checked;   // why no error may mean nothing
static long errors_before;        // of the devices before this one
static int addresses;             // TOTK_ADDR_REPORT, as long as it can work

static VKAPI_ATTR VkBool32 VKAPI_CALL on_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT type,
                                                 const VkDebugUtilsMessengerCallbackDataEXT *d, void *user) {
    static volatile int32_t told;
    const int error = (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0;
    (void)user;
    if (type & VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT) {
        vk_addr_map_note(d);
        return VK_FALSE;
    }
    if (severity < VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) return VK_FALSE;   // asked for on account of the addresses
    if (error) plat_inc32(&gpu.validation_errors);
    if (plat_inc32(&told) <= MESSAGES) rt_log("vk validation %s: %s", error ? "error" : "warning", d->pMessage);
    return VK_FALSE;
}

static void listen(void) {
    VkDebugUtilsMessengerCreateInfoEXT m = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT, .pfnUserCallback = on_message,
                                            .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT};
    if (gpu.validation)
        m.messageType |= VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                         VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    if (addresses) {
        m.messageType |= VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT;
        m.messageSeverity |= VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT;
    }
    if (!m.messageType) return;
    PFN_vkCreateDebugUtilsMessengerEXT make = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(gpu.instance, "vkCreateDebugUtilsMessengerEXT");
    if (make && make(gpu.instance, &m, NULL, &gpu.messenger) == VK_SUCCESS) return;
    if (gpu.validation) not_checked = "validation callback unavailable";
    gpu.messenger = VK_NULL_HANDLE;
    addresses = 0;
}

long vk_validation_errors_total(void) { return errors_before + (ready ? gpu.validation_errors : 0); }

void vk_validation_summary(char out[64], long errors) {
    if (not_checked && !errors) snprintf(out, 64, "%s", not_checked);
    else snprintf(out, 64, "%ld validation errors", errors);
}

// ---- the instance
static int layer_there(const char *name) {
    uint32_t n = 0;
    int there = 0;
    vkEnumerateInstanceLayerProperties(&n, NULL);
    VkLayerProperties *all = calloc(n + 1, sizeof *all);
    if (all) vkEnumerateInstanceLayerProperties(&n, all);
    for (uint32_t i = 0; all && i < n; i++) there |= strcmp(all[i].layerName, name) == 0;
    free(all);
    return there;
}

// Mesa (Linux, the Steam Deck) has a shader cache of its own next to ours, in ~/.cache if nobody says otherwise: 35 MB in
// a minute of the title screen, up to 1 GB. A Deck has little room there and the game is mostly on the SD card, so the
// cache goes beside the program.
static void place_mesa_cache(void) {
    static const char name[] = "mesa-cache";
    char path[PLAT_PATH_MAX * 2];
    if (plat_getenv("MESA_SHADER_CACHE_DIR", path, sizeof path)) return;   // the player's word goes first
    char *sep = plat_exe_path(path, sizeof path - sizeof name) ? plat_last_sep(path) : NULL;
    if (!sep) return;
    memcpy(sep + 1, name, sizeof name);
    plat_setenv("MESA_SHADER_CACHE_DIR", path);
}

static int make_instance(void) {
    static const char *const layer = "VK_LAYER_KHRONOS_validation";
    Offer offer = offer_of(VK_NULL_HANDLE);
    Names w = {0};
    w.n = (uint32_t)gfx_window_vk_extensions(w.name, 7);
    gpu.validation = cfg_bool("TOTK_VK_VALIDATION");
    not_checked = gpu.validation ? NULL : "validation off (TOTK_VK_VALIDATION=1 to enable)";
    if (gpu.validation && !layer_there(layer)) {
        gpu.validation = 0;
        not_checked = "validation layer unavailable";
        rt_log("vk: TOTK_VK_VALIDATION set but %s is unavailable; continuing without", layer);
    }
    addresses = cfg_bool("TOTK_ADDR_REPORT") && offers(&offer, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) && vk_addr_map_open();
    if (gpu.validation || addresses) add(&w, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);   // the layer brings it if the driver does not
    if (vk_hdr_wanted()) add_offered(&w, &offer, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
    gpu.has_surface_caps2 = add_offered(&w, &offer, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);
    vk_dlaa_instance_exts(w.name, &w.n, NAMES);
    free(offer.all);

    place_mesa_cache();
    rdoc_init();
    const VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "TotK Recomp", .pEngineName = "TotK Recomp",
                                   .apiVersion = VK_API_VERSION_1_3};
    const VkInstanceCreateInfo i = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
                                    .enabledLayerCount = gpu.validation != 0, .ppEnabledLayerNames = &layer,
                                    .enabledExtensionCount = w.n, .ppEnabledExtensionNames = w.name};
    const VkResult r = vkCreateInstance(&i, NULL, &gpu.instance);
    if (r != VK_SUCCESS) {
        gpu.instance = VK_NULL_HANDLE;
        rt_log("vk: vkCreateInstance failed (%d); is a Vulkan 1.3 driver installed?", (int)r);
        return 0;
    }
    listen();
    return 1;
}

// ---- features. The same chain asks the driver what it can and then asks the device for all of that. robustBufferAccess
// is in it on purpose: the game's shaders read past the end of constant buffers, and must get something harmless.
typedef struct {
    VkPhysicalDeviceFeatures2 base;
    VkPhysicalDeviceVulkan11Features v11;
    VkPhysicalDeviceVulkan12Features v12;
    VkPhysicalDeviceVulkan13Features v13;
    VkPhysicalDeviceDepthClipControlFeaturesEXT clip;
    VkPhysicalDeviceCustomBorderColorFeaturesEXT border;
    VkPhysicalDeviceExtendedDynamicStateFeaturesEXT dynamic1;
    VkPhysicalDeviceExtendedDynamicState2FeaturesEXT dynamic2;
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT dynamic3;
    VkPhysicalDeviceVertexInputDynamicStateFeaturesEXT vertex_input;
    VkPhysicalDeviceConditionalRenderingFeaturesEXT conditional;
    VkPhysicalDeviceTransformFeedbackFeaturesEXT feedback;
    VkPhysicalDeviceProvokingVertexFeaturesEXT provoking;
    VkPhysicalDeviceRobustness2FeaturesEXT robust;
    VkPhysicalDeviceFaultFeaturesEXT fault;
    VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT interlock;
    VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT libraries;
    VkPhysicalDeviceAttachmentFeedbackLoopLayoutFeaturesEXT loop_layout;
    VkPhysicalDeviceDynamicRenderingLocalReadFeaturesKHR local_read;
    VkPhysicalDeviceAddressBindingReportFeaturesEXT addresses;
    VkPhysicalDevicePresentIdFeaturesKHR present_id;
    VkPhysicalDeviceAntiLagFeaturesAMD anti_lag;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR accel;
    VkPhysicalDeviceRayQueryFeaturesKHR ray_query;
    VkPhysicalDeviceCooperativeMatrixFeaturesKHR matrix;
#ifdef VK_EXT_SHADER_FLOAT8_EXTENSION_NAME
    VkPhysicalDeviceShaderFloat8FeaturesEXT float8;
#endif
} Features;

static void link_in(Features *f, void *part, VkStructureType type) {
    VkBaseOutStructure *s = part;
    s->sType = type;
    s->pNext = f->base.pNext;
    f->base.pNext = s;
}

static void link_needed(Features *f) {
    f->base.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    link_in(f, &f->v11, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
    link_in(f, &f->v12, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
    link_in(f, &f->v13, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
    link_in(f, &f->clip, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT);
}

// ---- the choice of the GPU
static const char *const needed[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME, VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME};
enum { NEEDED = sizeof needed / sizeof *needed };

static const char *extension_lacks(VkPhysicalDevice p) {
    Offer o = offer_of(p);
    const char *first = NULL;
    for (int i = 0; i < NEEDED && !first; i++)
        if (!offers(&o, needed[i])) first = needed[i];
    free(o.all);
    return first;
}

static const char *feature_lacks(VkPhysicalDevice p) {
    Features f = {0};
    link_needed(&f);
    vkGetPhysicalDeviceFeatures2(p, &f.base);
    const VkPhysicalDeviceFeatures *b = &f.base.features;
    const struct { VkBool32 there; const char *name; } all[] = {
        {f.v12.timelineSemaphore, "timelineSemaphore"}, {f.v13.dynamicRendering, "dynamicRendering"},
        {f.v13.synchronization2, "synchronization2"}, {b->shaderStorageImageWriteWithoutFormat, "shaderStorageImageWriteWithoutFormat"},
        {f.clip.depthClipControl, "depthClipControl"}, {b->shaderInt64, "shaderInt64"}, {b->samplerAnisotropy, "samplerAnisotropy"},
        {b->independentBlend, "independentBlend"}, {b->geometryShader, "geometryShader"}, {b->textureCompressionBC, "textureCompressionBC"}};
    for (size_t i = 0; i < sizeof all / sizeof *all; i++)
        if (!all[i].there) return all[i].name;
    return NULL;
}

enum { NO_FAMILY = UINT32_MAX };
typedef struct { uint32_t main, copies; } Families;   // draws, computes and shows; copies only, else the same

static Families families_of(VkPhysicalDevice p) {
    const VkQueueFlags both = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    Families f = {NO_FAMILY, NO_FAMILY};
    uint32_t n = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(p, &n, NULL);
    VkQueueFamilyProperties *q = calloc(n + 1, sizeof *q);
    if (q) vkGetPhysicalDeviceQueueFamilyProperties(p, &n, q);
    for (uint32_t i = 0; q && i < n; i++) {
        const VkQueueFlags can = q[i].queueFlags;
        if (f.main == NO_FAMILY && (can & both) == both && gfx_window_vk_presentable(gpu.instance, p, i)) f.main = i;
        if (f.copies == NO_FAMILY && (can & VK_QUEUE_TRANSFER_BIT) && !(can & both)) f.copies = i;
    }
    if (f.copies == NO_FAMILY) f.copies = f.main;
    free(q);
    return f;
}

static int usable(VkPhysicalDevice p, uint32_t i, const VkPhysicalDeviceProperties *props, Families *f) {   // 0: the log says why not
    const char *lacks;
    if (props->apiVersion < VK_API_VERSION_1_3) rt_log("vk: gpu %u skipped: Vulkan below 1.3", i);
    else if ((lacks = extension_lacks(p))) rt_log("vk: gpu %u skipped: missing extension %s", i, lacks);
    else if ((*f = families_of(p)).main == NO_FAMILY) rt_log("vk: gpu %u skipped: no graphics+compute+present queue family", i);
    else if ((lacks = feature_lacks(p))) rt_log("vk: gpu %u skipped: required feature missing on %s: %s", i, props->deviceName, lacks);
    else return 1;
    return 0;
}

static int contains(const char *text, const char *part) {   // whatever the case
    const size_t n = strlen(part);
    for (; *text; text++)
        if (strncasecmp(text, part, n) == 0) return 1;
    return n == 0;
}

static int rank(VkPhysicalDeviceType t) {
    return t == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 : t == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
}

// The first of the best kind, a card of its own before one in the processor. TOTK_GPU_INDEX and TOTK_GPU_NAME (a part of
// the name) leave only what they name.
static int choose_gpu(void) {
    const char *index = cfg_get("TOTK_GPU_INDEX"), *name = cfg_get("TOTK_GPU_NAME");
    const int only = index && *index ? atoi(index) : -1;
    uint32_t n = 0;
    int best = 0;
    vkEnumeratePhysicalDevices(gpu.instance, &n, NULL);
    VkPhysicalDevice *all = calloc(n + 1, sizeof *all);
    if (all && n) vkEnumeratePhysicalDevices(gpu.instance, &n, all);
    if (!all || !n) {
        free(all);
        rt_log("vk: no Vulkan device");
        return 0;
    }
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        Families f;
        vkGetPhysicalDeviceProperties(all[i], &p);
        rt_log("vk: gpu %u: %s (type %d, api %u.%u.%u)", i, p.deviceName, (int)p.deviceType, VK_API_VERSION_MAJOR(p.apiVersion),
               VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion));
        if ((only >= 0 && i != (uint32_t)only) || (name && !contains(p.deviceName, name)) || !usable(all[i], i, &p, &f) || rank(p.deviceType) <= best) continue;
        best = rank(p.deviceType);
        gpu.phys = all[i];
        gpu.props = p;
        gpu.device_index = (int)i;
        gpu.gfx_family = f.main;
        gpu.xfer_family = f.copies;
    }
    free(all);
    if (!best) {
        if (only >= 0) rt_log("vk: TOTK_GPU_INDEX=%d is not usable (see above)", only);
        else if (name && *name) rt_log("vk: no usable gpu matches TOTK_GPU_NAME=%s (see above)", name);
        else rt_log("vk: no usable Vulkan 1.3 device (see above)");
        return 0;
    }
    vkGetPhysicalDeviceMemoryProperties(gpu.phys, &gpu.mem_props);
    rt_log("vk: using gpu %d: %s", gpu.device_index, gpu.props.deviceName);
    if (gpu.props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU)
        rt_log("vk: warning: %s renders on the CPU. Expect very low frame rates.", gpu.props.deviceName);
    return 1;
}

// ---- what the device is asked for
typedef struct {
    Offer offer;
    Names names;
    Features f;
    int loops, rays, addresses, reflex, anti_lag;   // groups whose structures are in the chain
} Request;

// An extension with one structure of features and one mark in VkCtx.
static const struct { const char *name; size_t mark, part; VkStructureType type; } simple[] = {
#define SIMPLE(name, mark, part, type) {name, offsetof(VkCtx, mark), offsetof(Features, part), VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_##type}
    SIMPLE(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME, has_custom_border_color, border, CUSTOM_BORDER_COLOR_FEATURES_EXT),
    SIMPLE(VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME, has_eds, dynamic1, EXTENDED_DYNAMIC_STATE_FEATURES_EXT),
    SIMPLE(VK_EXT_EXTENDED_DYNAMIC_STATE_2_EXTENSION_NAME, has_eds2, dynamic2, EXTENDED_DYNAMIC_STATE_2_FEATURES_EXT),
    SIMPLE(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME, has_eds3, dynamic3, EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT),
    SIMPLE(VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME, has_vertex_input_dynamic_state, vertex_input, VERTEX_INPUT_DYNAMIC_STATE_FEATURES_EXT),
    SIMPLE(VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME, has_conditional_rendering, conditional, CONDITIONAL_RENDERING_FEATURES_EXT),
    SIMPLE(VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME, has_transform_feedback, feedback, TRANSFORM_FEEDBACK_FEATURES_EXT),
    SIMPLE(VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME, has_provoking_vertex, provoking, PROVOKING_VERTEX_FEATURES_EXT),
    SIMPLE(VK_EXT_ROBUSTNESS_2_EXTENSION_NAME, has_robustness2, robust, ROBUSTNESS_2_FEATURES_EXT),
    SIMPLE(VK_EXT_DEVICE_FAULT_EXTENSION_NAME, has_device_fault, fault, FAULT_FEATURES_EXT),
    // the translator uses it in shaders wherever a driver has it (vk_pipeline.c spirv_fixup)
    SIMPLE(VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME, has_fragment_shader_interlock, interlock, FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT),
#undef SIMPLE
};

static void want_simple(Request *q) {
    for (size_t i = 0; i < sizeof simple / sizeof *simple; i++) {
        if (!add_offered(&q->names, &q->offer, simple[i].name)) continue;
        *(int *)((char *)&gpu + simple[i].mark) = 1;
        link_in(&q->f, (char *)&q->f + simple[i].part, simple[i].type);
    }
}

// Extensions that need no feature.
static void want_plain(Request *q) {
    Names *w = &q->names;
    const Offer *o = &q->offer;
    gpu.has_memory_budget = add_offered(w, o, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    // the GPU's time on the CPU's clock (vk_gputime.c); 2: the newer name, with functions of its own
    gpu.has_calibrated = add_offered(w, o, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME) ? 2 : add_offered(w, o, VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
    gpu.has_hdr_metadata = vk_hdr_wanted() && add_offered(w, o, VK_EXT_HDR_METADATA_EXTENSION_NAME);
    gpu.has_fs_exclusive = gpu.has_surface_caps2 && add_offered(w, o, "VK_EXT_full_screen_exclusive");
    // marks for a lost device (vk_crumbs.c): AMD's and Mesa's way, and NVIDIA's, which costs something
    gpu.has_buffer_marker = add_offered(w, o, VK_AMD_BUFFER_MARKER_EXTENSION_NAME);
    gpu.has_nv_checkpoints = vk_pass_marks_want_nv() && add_offered(w, o, VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME);
}

// Memory of our own given to the GPU. Without it (Wine) the pools the CPU sees have a copy (vk_memory.c memory_mode);
// TOTK_VK_NO_HOST_IMPORT=1 tries that anywhere.
static void want_import(Request *q) {
    const char *v = cfg_get("TOTK_VK_NO_HOST_IMPORT");
    const int no = v && *v && strcmp(v, "0");
    gpu.has_external_memory_host = !no && add_offered(&q->names, &q->offer, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
}

static void want_addresses(Request *q) {
    if (!addresses || !add_offered(&q->names, &q->offer, VK_EXT_DEVICE_ADDRESS_BINDING_REPORT_EXTENSION_NAME)) return;
    q->addresses = 1;
    link_in(&q->f, &q->f.addresses, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ADDRESS_BINDING_REPORT_FEATURES_EXT);
}

// Reading a target while drawing to it (VkCtx.feedback) takes a layout for it and barriers inside a pass: both or none.
static void want_loops(Request *q) {
    static const char layout[] = VK_EXT_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_EXTENSION_NAME, inside[] = VK_KHR_DYNAMIC_RENDERING_LOCAL_READ_EXTENSION_NAME;
    if (!offers(&q->offer, layout) || !offers(&q->offer, inside)) return;
    q->loops = 1;
    add(&q->names, layout);
    add(&q->names, inside);
    link_in(&q->f, &q->f.loop_layout, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_FEATURES_EXT);
    link_in(&q->f, &q->f.local_read, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_LOCAL_READ_FEATURES_KHR);
}

static void want_rays(Request *q) {
    static const char *const all[3] = {VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME};
    for (int i = 0; i < 3; i++)
        if (!offers(&q->offer, all[i])) return;
    for (int i = 0; i < 3; i++) add(&q->names, all[i]);
    q->rays = 1;
    link_in(&q->f, &q->f.accel, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR);
    link_in(&q->f, &q->f.ray_query, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR);
}

// TOTK_REFLEX: off, on and boost (NVIDIA Reflex or nothing), auto (Reflex, else AMD Anti-Lag 2). Never both.
static void want_low_latency(Request *q) {
    static const char reflex[] = "VK_NV_low_latency2";
    const char *v = cfg_value("TOTK_REFLEX");
    const int either = strcmp(v, "auto") == 0;
    if (strcmp(v, "off") == 0 || strcmp(v, "0") == 0) return;
    if (offers(&q->offer, reflex) && offers(&q->offer, VK_KHR_PRESENT_ID_EXTENSION_NAME)) {   // it goes by the numbers of pictures
        q->reflex = 1;
        add(&q->names, VK_KHR_PRESENT_ID_EXTENSION_NAME);
        add(&q->names, reflex);
        link_in(&q->f, &q->f.present_id, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR);
    } else if (either && add_offered(&q->names, &q->offer, VK_AMD_ANTI_LAG_EXTENSION_NAME)) {
        q->anti_lag = 1;
        link_in(&q->f, &q->f.anti_lag, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ANTI_LAG_FEATURES_AMD);
    } else
        rt_log("%s", either ? "Low latency: neither VK_NV_low_latency2 nor VK_AMD_anti_lag is available" : "Reflex: VK_NV_low_latency2 not available");
}

// Pipeline libraries only if vk_caps_gpl, which knows the driver and the setting, says so.
static void want_libraries(Request *q) {
    if (!offers(&q->offer, VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME) || !offers(&q->offer, VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME)) return;
    VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT can = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT};
    VkPhysicalDeviceGraphicsPipelineLibraryPropertiesEXT how = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_PROPERTIES_EXT};
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &can};
    VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &how};
    vkGetPhysicalDeviceFeatures2(gpu.phys, &features);
    vkGetPhysicalDeviceProperties2(gpu.phys, &props);
    if (!vk_caps_gpl(&can, &how)) return;
    add(&q->names, VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME);
    add(&q->names, VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME);
    link_in(&q->f, &q->f.libraries, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT);
}

// What the upscalers' libraries ask for: NVIDIA's NGX, AMD's FSR 4. The latter's shader extensions have features.
static void want_upscalers(Request *q) {
    vk_dlaa_device_exts(q->offer.all, q->offer.n, q->names.name, &q->names.n, NAMES);
    for (uint32_t i = 0; i < q->names.n; i++) {
        if (strcmp(q->names.name[i], VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME) == 0)
            link_in(&q->f, &q->f.matrix, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR);
#ifdef VK_EXT_SHADER_FLOAT8_EXTENSION_NAME
        if (strcmp(q->names.name[i], VK_EXT_SHADER_FLOAT8_EXTENSION_NAME) == 0)
            link_in(&q->f, &q->f.float8, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT);
#endif
    }
}

// ---- what came of it: an extension can be there without its feature
static void note_loops(const Request *q) {
    const int layout = q->loops && q->f.loop_layout.attachmentFeedbackLoopLayout, inside = q->loops && q->f.local_read.dynamicRenderingLocalRead;
    const char *v = cfg_get("TOTK_FEEDBACK");
    static const char *const words[] = {[VK_FEEDBACK_OFF] = "off (TOTK_FEEDBACK=0)", [VK_FEEDBACK_RESTART] = "pass restart + full barrier",
                                        [VK_FEEDBACK_LAYOUT] = "feedback layout + by-region barrier"};
    gpu.feedback = v && strcmp(v, "0") == 0 ? VK_FEEDBACK_OFF
                 : layout && inside && !(v && strcmp(v, "restart") == 0) ? VK_FEEDBACK_LAYOUT : VK_FEEDBACK_RESTART;
    rt_log("vk: feedback loops: %s (attachmentFeedbackLoopLayout %d, dynamicRenderingLocalRead %d)", words[gpu.feedback], layout, inside);
}

static void note_features(const Request *q) {
    const Features *f = &q->f;
    gpu.has_device_fault = gpu.has_device_fault && f->fault.deviceFault;
    gpu.has_transform_feedback = gpu.has_transform_feedback && f->feedback.transformFeedback;
    gpu.has_buffer_device_address = f->v12.bufferDeviceAddress != 0;
    gpu.has_host_query_reset = f->v12.hostQueryReset != 0;
    gpu.has_sample_shading = f->base.features.sampleRateShading != 0;
    gpu.has_astc_ldr = f->base.features.textureCompressionASTC_LDR != 0;
    gpu.has_accel_struct = q->rays && gpu.has_buffer_device_address && f->accel.accelerationStructure;
    gpu.has_ray_query = gpu.has_accel_struct && f->ray_query.rayQuery;
    gpu.has_nv_reflex = q->reflex && f->present_id.presentId;
    gpu.has_amd_antilag = q->anti_lag && f->anti_lag.antiLag;
    vk_caps.demote = f->v13.shaderDemoteToHelperInvocation != 0;   // shaders may use it then (vk_pipeline.c spirv_demote)
    rt_log("vk: GPU address map for device faults: %s",
           q->addresses && f->addresses.reportAddressBinding ? "on (VK_EXT_device_address_binding_report, TOTK_ADDR_REPORT=1)"
           : addresses ? "unavailable (no VK_EXT_device_address_binding_report)"
                       : "off (TOTK_ADDR_REPORT=1 turns it on; it slows recording on some drivers)");
    if (q->reflex && !gpu.has_nv_reflex) rt_log("Reflex: VK_NV_low_latency2 not available (no presentId feature)");
    if (q->anti_lag) rt_log("Anti-Lag: %s", gpu.has_amd_antilag ? "AMD Anti-Lag 2 on (VK_AMD_anti_lag)" : "VK_AMD_anti_lag not available (no antiLag feature)");
    note_loops(q);
}

// ---- the device
static int make_queues_and_device(const Request *q) {
    const float first = 1.0f;
    const VkDeviceQueueCreateInfo queues[2] = {
        {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = gpu.gfx_family, .queueCount = 1, .pQueuePriorities = &first},
        {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = gpu.xfer_family, .queueCount = 1, .pQueuePriorities = &first}};
    gpu.xfer_shared = gpu.xfer_family == gpu.gfx_family;
    const VkDeviceCreateInfo d = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &q->f.base, .queueCreateInfoCount = gpu.xfer_shared ? 1 : 2,
                                  .pQueueCreateInfos = queues, .enabledExtensionCount = q->names.n, .ppEnabledExtensionNames = q->names.name};
    const VkResult r = vkCreateDevice(gpu.phys, &d, NULL, &gpu.device);
    if (r != VK_SUCCESS) {
        gpu.device = VK_NULL_HANDLE;
        rt_log("vk: vkCreateDevice failed (%d)", (int)r);
        return 0;
    }
    vkGetDeviceQueue(gpu.device, gpu.gfx_family, 0, &gpu.gfx_queue);
    if (gpu.xfer_shared) gpu.xfer_queue = gpu.gfx_queue;
    else vkGetDeviceQueue(gpu.device, gpu.xfer_family, 0, &gpu.xfer_queue);
    return 1;
}

static int ask_and_make_device(void) {
    Request *q = calloc(1, sizeof *q);
    if (!q) return 0;
    q->offer = offer_of(gpu.phys);
    link_needed(&q->f);
    for (int i = 0; i < NEEDED; i++) add(&q->names, needed[i]);
    want_import(q);
    vk_mem_class_log(&gpu.props, &gpu.mem_props, gpu.has_external_memory_host);
    vk_caps_driver(gpu.phys);
    want_simple(q);
    want_plain(q);
    want_addresses(q);
    want_loops(q);
    want_low_latency(q);
    want_rays(q);
    want_libraries(q);
    want_upscalers(q);
    vkGetPhysicalDeviceFeatures2(gpu.phys, &q->f.base);
    vk_caps_features(&q->f.base.features);
    note_features(q);
    const int made = make_queues_and_device(q);
    free(q->offer.all);
    free(q);
    return made;
}

// Limits of the device beyond VkPhysicalDeviceProperties.
static void note_limits(void) {
    VkPhysicalDeviceExternalMemoryHostPropertiesEXT import = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
    VkPhysicalDeviceAccelerationStructurePropertiesKHR accel = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
    VkPhysicalDeviceDepthStencilResolveProperties resolve = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES};
    VkPhysicalDeviceProperties2 p = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &resolve};
    if (gpu.has_external_memory_host) import.pNext = p.pNext, p.pNext = &import;
    if (gpu.has_accel_struct) accel.pNext = p.pNext, p.pNext = &accel;
    vkGetPhysicalDeviceProperties2(gpu.phys, &p);
    gpu.min_imported_host_alignment = (uint32_t)import.minImportedHostPointerAlignment;
    gpu.rt_scratch_align = accel.minAccelerationStructureScratchOffsetAlignment;
    gpu.has_depth_resolve_min = (resolve.supportedDepthResolveModes & VK_RESOLVE_MODE_MIN_BIT) != 0;
    gpu.msaa_mask = gpu.props.limits.framebufferColorSampleCounts & gpu.props.limits.framebufferDepthSampleCounts;
    rt_log("vk: msaa: mask=0x%x (2x=%d 4x=%d 8x=%d), sample_shading=%d, depth_resolve_min=%d", gpu.msaa_mask,
           !!(gpu.msaa_mask & VK_SAMPLE_COUNT_2_BIT), !!(gpu.msaa_mask & VK_SAMPLE_COUNT_4_BIT), !!(gpu.msaa_mask & VK_SAMPLE_COUNT_8_BIT),
           gpu.has_sample_shading, gpu.has_depth_resolve_min);
}

static void find_ray_functions(void) {
    if (gpu.has_accel_struct) {
#define FIND(name) (gpu.name = (PFN_##name)vkGetDeviceProcAddr(gpu.device, #name)) != NULL
        const int all = FIND(vkCreateAccelerationStructureKHR) && FIND(vkDestroyAccelerationStructureKHR) &&
                        FIND(vkGetAccelerationStructureBuildSizesKHR) && FIND(vkCmdBuildAccelerationStructuresKHR) &&
                        FIND(vkGetAccelerationStructureDeviceAddressKHR);
#undef FIND
        if (!all) gpu.has_accel_struct = gpu.has_ray_query = 0;
    }
    rt_log("vk: ray query: %s (accel_struct %d, scratch_align %u, xfb %d, bda %d)", gpu.has_ray_query ? "available" : "unavailable",
           gpu.has_accel_struct, gpu.rt_scratch_align, gpu.has_transform_feedback, gpu.has_buffer_device_address);
}

// Memory comes in blocks of TOTK_VMA_BLOCK_MIB, 64 where the allocator would take 256. Textures have pools of their own
// (vk_blocks.c vk_texture_image), so few things are left for these blocks: on an RX 9070, ten minutes into the field,
// one of 256 MiB had 53 in it, and half a block of each kind is kept ready besides (vk_headroom.c). What is larger than
// half a block gets memory to itself.
static int make_allocator(void) {
    const int mib = cfg_int("TOTK_VMA_BLOCK_MIB");
    gpu.vma_block = (VkDeviceSize)(mib ? mib : 256) << 20;
    const VmaAllocatorCreateInfo a = {.instance = gpu.instance, .physicalDevice = gpu.phys, .device = gpu.device, .vulkanApiVersion = VK_API_VERSION_1_3,
                                      .preferredLargeHeapBlockSize = gpu.vma_block, .pDeviceMemoryCallbacks = vk_headroom_callbacks(),
                                      .flags = (gpu.has_buffer_device_address ? VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT : 0) |
                                               (gpu.has_memory_budget ? VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT : 0)};
    const VkResult r = vmaCreateAllocator(&a, &gpu.vma);
    if (r == VK_SUCCESS) return 1;
    gpu.vma = NULL;
    rt_log("vk: vmaCreateAllocator failed (%d)", (int)r);
    return 0;
}

static int make_timeline(void) {
    const VkSemaphoreTypeCreateInfo t = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
    const VkSemaphoreCreateInfo s = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &t};
    const VkResult r = vkCreateSemaphore(gpu.device, &s, NULL, &gpu.timeline);
    if (r == VK_SUCCESS) return 1;
    gpu.timeline = VK_NULL_HANDLE;
    rt_log("vk: timeline semaphore creation failed (%d)", (int)r);
    return 0;
}

static int make_device(void) {
    if (!ask_and_make_device()) return 0;
    note_limits();
    find_ray_functions();
    vk_caps_init(&gpu);
    if (!make_allocator() || !make_timeline()) return 0;
    vk_crumbs_init(&gpu);
    return 1;
}

// ---- start and end
static void destroy_all(void) {   // also what a start that failed has left
    gfx_window_release_vk();
    if (gpu.device) {
        vkDeviceWaitIdle(gpu.device);
        vk_fg_release();
        fsr3_release();
        vk_ffx_release();
        vk_astc_release();
        vk_deswz_release();
        vk_crumbs_release();
        vk_exec_null_attach_release();
        if (gpu.timeline) vkDestroySemaphore(gpu.device, gpu.timeline, NULL);
    }
    vk_headroom_stop();
    if (gpu.vma) vmaDestroyAllocator(gpu.vma);
    if (gpu.device) vkDestroyDevice(gpu.device, NULL);
    if (gpu.messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(gpu.instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(gpu.instance, gpu.messenger, NULL);
    }
    if (gpu.instance) vkDestroyInstance(gpu.instance, NULL);
    errors_before += gpu.validation_errors;
    memset(&gpu, 0, sizeof gpu);
}

int vk_init(void) {
    plat_mutex_lock(&lock);
    vk_memx_init();
    if (!ready) {
        memset(&gpu, 0, sizeof gpu);
        ready = make_instance() && choose_gpu() && make_device();
        if (ready) {   // these take the device from vk_ctx
            vk_mem_host_probe();
            vk_upload_pools_init();
            vk_headroom_start();
            vk_dlaa_init();
            vk_fg_init();
        } else destroy_all();
    }
    const int ok = ready;
    plat_mutex_unlock(&lock);
    return ok;
}

void vk_shutdown(void) {
    plat_mutex_lock(&lock);
    if (ready) destroy_all();
    ready = 0;
    plat_mutex_unlock(&lock);
}

// ---- --probe-vkdevice (host.h): a start, a buffer, a count on the timeline and an end
int vk_selftest(void) {
    if (!vk_init()) return 1;
    const VkBufferCreateInfo b = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 1 << 16,
                                  .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
    const VmaAllocationCreateInfo a = {.usage = VMA_MEMORY_USAGE_AUTO, .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT};
    VkBuffer buffer;
    VmaAllocation memory;
    VkResult r = vmaCreateBuffer(gpu.vma, &b, &a, &buffer, &memory, NULL);
    if (r != VK_SUCCESS) {
        rt_log("vk selftest: vmaCreateBuffer failed (%d)", (int)r);
        return 2;
    }
    vmaDestroyBuffer(gpu.vma, buffer, memory);

    const uint64_t to = 1;
    uint64_t now = 0;
    const VkSemaphoreSignalInfo count = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, .semaphore = gpu.timeline, .value = to};
    const VkSemaphoreWaitInfo wait = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &gpu.timeline, .pValues = &to};
    if ((r = vkSignalSemaphore(gpu.device, &count)) != VK_SUCCESS) {
        rt_log("vk selftest: vkSignalSemaphore failed (%d)", (int)r);
        return 3;
    }
    if ((r = vkWaitSemaphores(gpu.device, &wait, 1000000000)) != VK_SUCCESS) {
        rt_log("vk selftest: vkWaitSemaphores failed (%d)", (int)r);
        return 4;
    }
    vkGetSemaphoreCounterValue(gpu.device, gpu.timeline, &now);
    if (now == to) return 0;
    rt_log("vk selftest: timeline value %llu, expected 1", (unsigned long long)now);
    return 5;
}

int probe_vkdevice(void) {
    const int failed = vk_selftest();
    char checked[64];
    if (failed) printf("probe-vkdevice: FAILED (selftest %d)\n", failed);
    else {
        const uint32_t v = gpu.props.apiVersion;
        printf("probe-vkdevice: device %d \"%s\" api %u.%u.%u, gfx queue family %u, transfer family %u%s, host import alignment %#x\n",
               gpu.device_index, gpu.props.deviceName, VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v),
               gpu.gfx_family, gpu.xfer_family, gpu.xfer_shared ? " (shared queue)" : "", gpu.min_imported_host_alignment);
        printf("probe-vkdevice: optional: custom_border=%d eds=%d eds2=%d eds3=%d vertex_input=%d cond_render=%d xfb=%d provoking=%d "
               "robustness2=%d fault=%d budget=%d bda=%d interlock=%d buffer_marker=%d nv_checkpoints=%d validation=%d\n",
               gpu.has_custom_border_color, gpu.has_eds, gpu.has_eds2, gpu.has_eds3, gpu.has_vertex_input_dynamic_state,
               gpu.has_conditional_rendering, gpu.has_transform_feedback, gpu.has_provoking_vertex, gpu.has_robustness2,
               gpu.has_device_fault, gpu.has_memory_budget, gpu.has_buffer_device_address, gpu.has_fragment_shader_interlock,
               gpu.has_buffer_marker, gpu.has_nv_checkpoints, gpu.validation);
    }
    vk_mem_shutdown();   // the pools vk_init made go before the allocator
    vk_shutdown();
    if (failed) return 1;
    const long errors = vk_validation_errors_total();
    vk_validation_summary(checked, errors);
    printf("probe-vkdevice: %s (%s)\n", errors ? "FAILED" : "passed", checked);
    return errors != 0;
}
