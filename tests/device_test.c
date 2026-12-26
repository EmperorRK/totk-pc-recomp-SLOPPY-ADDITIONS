// Test of runtime/vk_device.c on pretended computers: up to four GPUs with random extensions, features, queues and
// settings, and starts that fail at any step. Checked: which GPU it takes, that it asks a device for nothing it does not
// offer and for all of the features it has, the marks in VkCtx, and that an end leaves nothing behind.
//   device_test [random <seed>] [trace]
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "memx.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_dlaa.h"
#include "vk_fault.h"
#include "vk_fg.h"
#include "vk_ffx.h"
#include "vk_fsr3.h"
#ifdef DEVICE_SRC   // another file in place of runtime/vk_device.c
#include DEVICE_SRC
void vk_crumbs_report(void) {}
void vk_pass_marks_report(void) {}
void vk_sync_stall_log(void) {}
void vk_present_fault_log(void) {}
void vk_mem_fault_log(void) {}
void vkt_report(void) {}
uint64_t vk_sync_issued(void) { return 0; }
uint64_t vk_sync_fence_done(void) { return 0; }
#endif

#define CHECK(c, ...) do { if (!(c)) { printf("line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n%s", said); exit(1); } } while (0)
static char said[1 << 16];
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

// ---- settings
enum { VALIDATION, REPORT, INDEX, NAME, IMPORT, FEEDBACK, REFLEX, BLOCK, SETTINGS };
static const char *const setting[SETTINGS] = {"TOTK_VK_VALIDATION", "TOTK_ADDR_REPORT", "TOTK_GPU_INDEX", "TOTK_GPU_NAME", "TOTK_VK_NO_HOST_IMPORT", "TOTK_FEEDBACK", "TOTK_REFLEX", "TOTK_VMA_BLOCK_MIB"};
static const char *const normal[SETTINGS] = {"0", "0", NULL, NULL, NULL, NULL, "off", "64"};
static const char *set[SETTINGS];
const char *cfg_get(const char *n) {
    for (int i = 0; i < SETTINGS; i++) if (!strcmp(n, setting[i])) return set[i];
    CHECK(0, "a setting nobody knows: %s", n);
}
const char *cfg_value(const char *n) {
    for (int i = 0; i < SETTINGS; i++) if (!strcmp(n, setting[i])) return set[i] ? set[i] : normal[i];
    CHECK(0, "a setting nobody knows: %s", n);
}
int cfg_int(const char *n) { return atoi(cfg_value(n)); }
int cfg_bool(const char *n) { return strcmp(cfg_value(n), "0") != 0; }
static int hdr, checkpoints;
int vk_hdr_wanted(void) { return hdr; }
int vk_pass_marks_want_nv(void) { return checkpoints; }

// ---- the platform
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
static char mesa[4096];
static int mesa_given;
size_t plat_getenv(const char *n, char *o, size_t size) { CHECK(!strcmp(n, "MESA_SHADER_CACHE_DIR"), "asked for %s", n); if (!mesa_given) return 0; snprintf(o, size, "%s", mesa); return strlen(o); }
int plat_setenv(const char *n, const char *v) { CHECK(!mesa_given && !strcmp(n, "MESA_SHADER_CACHE_DIR"), "set %s", n); snprintf(mesa, sizeof mesa, "%s", v); return 1; }
int plat_exe_path(char *o, size_t size) { return snprintf(o, size, "/games/totk/totk.exe"); }

// ---- the GPUs
enum { SWAPCHAIN, PUSH, CLIP, HOST_MEM, BORDER, EDS1, EDS2, EDS3, VERTEX, COND, XFB, PROVOKING, ROBUST, FAULT, INTERLOCK, ADDR, LOOP, LOCAL, BUDGET, CAL_KHR, CAL_EXT, HDR_META, FULLSCREEN,
       MARKER, CHECKPOINT, PRESENT_ID, LOW_LATENCY, ANTI_LAG, DEFERRED, ACCEL, RAYS, LIBRARY, GPL, MATRIX, FLOAT8, NVX, EXTS };
static const char *const ext[EXTS] = {"VK_KHR_swapchain", "VK_KHR_push_descriptor", "VK_EXT_depth_clip_control", "VK_EXT_external_memory_host", "VK_EXT_custom_border_color", "VK_EXT_extended_dynamic_state",
    "VK_EXT_extended_dynamic_state2", "VK_EXT_extended_dynamic_state3", "VK_EXT_vertex_input_dynamic_state", "VK_EXT_conditional_rendering", "VK_EXT_transform_feedback", "VK_EXT_provoking_vertex",
    "VK_EXT_robustness2", "VK_EXT_device_fault", "VK_EXT_fragment_shader_interlock", "VK_EXT_device_address_binding_report", "VK_EXT_attachment_feedback_loop_layout", "VK_KHR_dynamic_rendering_local_read",
    "VK_EXT_memory_budget", "VK_KHR_calibrated_timestamps", "VK_EXT_calibrated_timestamps", "VK_EXT_hdr_metadata", "VK_EXT_full_screen_exclusive", "VK_AMD_buffer_marker",
    "VK_NV_device_diagnostic_checkpoints", "VK_KHR_present_id", "VK_NV_low_latency2", "VK_AMD_anti_lag", "VK_KHR_deferred_host_operations", "VK_KHR_acceleration_structure", "VK_KHR_ray_query",
    "VK_KHR_pipeline_library", "VK_EXT_graphics_pipeline_library", "VK_KHR_cooperative_matrix", "VK_EXT_shader_float8", "VK_NVX_binary_import"};
typedef struct { uint64_t ext; uint32_t features, api, families, flags[4], shows; VkPhysicalDeviceType type; int lacks, no_ray_fn; } Gpu;
static Gpu g[4];
static int gpus, gpl_ok, ngx;
#define GPU(p) (&g[(uintptr_t)(p) - 1])
#define HAS(k, e) ((k)->ext >> (e) & 1)

// Structures of features: which extension each belongs to (-1: Vulkan itself), and how many yes/no it has.
static const struct { VkStructureType type; int ext; size_t size; } parts[] = {
#define PART(type, ext, name) {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_##type, ext, sizeof(VkPhysicalDevice##name)}
    PART(VULKAN_1_1_FEATURES, -1, Vulkan11Features), PART(VULKAN_1_2_FEATURES, -1, Vulkan12Features), PART(VULKAN_1_3_FEATURES, -1, Vulkan13Features),
    PART(DEPTH_CLIP_CONTROL_FEATURES_EXT, CLIP, DepthClipControlFeaturesEXT), PART(CUSTOM_BORDER_COLOR_FEATURES_EXT, BORDER, CustomBorderColorFeaturesEXT),
    PART(EXTENDED_DYNAMIC_STATE_FEATURES_EXT, EDS1, ExtendedDynamicStateFeaturesEXT), PART(EXTENDED_DYNAMIC_STATE_2_FEATURES_EXT, EDS2, ExtendedDynamicState2FeaturesEXT),
    PART(EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT, EDS3, ExtendedDynamicState3FeaturesEXT), PART(VERTEX_INPUT_DYNAMIC_STATE_FEATURES_EXT, VERTEX, VertexInputDynamicStateFeaturesEXT),
    PART(CONDITIONAL_RENDERING_FEATURES_EXT, COND, ConditionalRenderingFeaturesEXT), PART(TRANSFORM_FEEDBACK_FEATURES_EXT, XFB, TransformFeedbackFeaturesEXT),
    PART(PROVOKING_VERTEX_FEATURES_EXT, PROVOKING, ProvokingVertexFeaturesEXT), PART(ROBUSTNESS_2_FEATURES_EXT, ROBUST, Robustness2FeaturesEXT), PART(FAULT_FEATURES_EXT, FAULT, FaultFeaturesEXT),
    PART(FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT, INTERLOCK, FragmentShaderInterlockFeaturesEXT), PART(GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT, GPL, GraphicsPipelineLibraryFeaturesEXT),
    PART(ATTACHMENT_FEEDBACK_LOOP_LAYOUT_FEATURES_EXT, LOOP, AttachmentFeedbackLoopLayoutFeaturesEXT), PART(DYNAMIC_RENDERING_LOCAL_READ_FEATURES_KHR, LOCAL, DynamicRenderingLocalReadFeaturesKHR),
    PART(ADDRESS_BINDING_REPORT_FEATURES_EXT, ADDR, AddressBindingReportFeaturesEXT), PART(PRESENT_ID_FEATURES_KHR, PRESENT_ID, PresentIdFeaturesKHR), PART(ANTI_LAG_FEATURES_AMD, ANTI_LAG, AntiLagFeaturesAMD),
    PART(ACCELERATION_STRUCTURE_FEATURES_KHR, ACCEL, AccelerationStructureFeaturesKHR), PART(RAY_QUERY_FEATURES_KHR, RAYS, RayQueryFeaturesKHR),
    PART(COOPERATIVE_MATRIX_FEATURES_KHR, MATRIX, CooperativeMatrixFeaturesKHR), PART(SHADER_FLOAT8_FEATURES_EXT, FLOAT8, ShaderFloat8FeaturesEXT)};
enum { PARTS = sizeof parts / sizeof *parts };
static int part_of(VkStructureType t) { for (int i = 0; i < PARTS; i++) if (parts[i].type == t) return i; return -1; }
// The driver's answer for number `at` of structure `type`: yes for three of four.
static VkBool32 answer(const Gpu *k, uint32_t type, size_t at) { uint32_t h = (k->features + type * 31 + (uint32_t)at) * 2654435761u; return (h >> 13 & 3) != 0; }

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures2(VkPhysicalDevice p, VkPhysicalDeviceFeatures2 *o) {
    const Gpu *k = GPU(p);
    VkBool32 *b = (VkBool32 *)&o->features;
    CHECK(o->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, "sType");
    for (size_t i = 0; i < sizeof o->features / 4; i++) b[i] = answer(k, 0, i);
    o->features.shaderStorageImageWriteWithoutFormat = k->lacks != 3, o->features.shaderInt64 = k->lacks != 5, o->features.samplerAnisotropy = k->lacks != 6;
    o->features.independentBlend = k->lacks != 7, o->features.geometryShader = k->lacks != 8, o->features.textureCompressionBC = k->lacks != 9;
    for (VkBaseOutStructure *s = o->pNext; s; s = s->pNext) {
        const int i = part_of(s->sType);
        CHECK(i >= 0, "a structure nobody knows: %d", (int)s->sType);
        CHECK(parts[i].ext < 0 || HAS(k, parts[i].ext) || parts[i].ext == CLIP, "asked about %s, which it does not have", ext[parts[i].ext]);
        VkBool32 *v = (VkBool32 *)(s + 1);
        for (size_t n = 0; n < (parts[i].size - sizeof *s) / 4; n++) v[n] = answer(k, s->sType, n);
        if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) ((VkPhysicalDeviceVulkan12Features *)s)->timelineSemaphore = k->lacks != 0;
        if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES) ((VkPhysicalDeviceVulkan13Features *)s)->dynamicRendering = k->lacks != 1, ((VkPhysicalDeviceVulkan13Features *)s)->synchronization2 = k->lacks != 2;
        if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT) ((VkPhysicalDeviceDepthClipControlFeaturesEXT *)s)->depthClipControl = k->lacks != 4;
    }
}
#define ASK(k, Type, type, field) ({ VkPhysicalDevice##Type a_ = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_##type}; VkPhysicalDeviceFeatures2 f_ = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &a_}; \
    vkGetPhysicalDeviceFeatures2((VkPhysicalDevice)((k) - g + 1), &f_); a_.field != 0; })

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice p, const char *l, uint32_t *n, VkExtensionProperties *o) {
    uint32_t k = 0;
    (void)l;
    for (int i = 0; i < EXTS; i++) if (HAS(GPU(p), i)) { if (o && k < *n) strcpy(o[k].extensionName, ext[i]); k++; }
    *n = k;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(VkPhysicalDevice p, VkPhysicalDeviceProperties *o) {
    memset(o, 0, sizeof *o);
    o->apiVersion = GPU(p)->api, o->deviceType = GPU(p)->type, o->limits.framebufferColorSampleCounts = 15, o->limits.framebufferDepthSampleCounts = 1 | GPU(p)->features % 15;
    sprintf(o->deviceName, "%s Card %d", (uintptr_t)p & 1 ? "Radeon" : "GeForce", (int)(uintptr_t)p);
}
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice p, VkPhysicalDeviceProperties2 *o) {
    const Gpu *k = GPU(p);
    for (VkBaseOutStructure *s = o->pNext; s; s = s->pNext) switch ((int)s->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT: CHECK(HAS(k, HOST_MEM), "host memory"); ((VkPhysicalDeviceExternalMemoryHostPropertiesEXT *)s)->minImportedHostPointerAlignment = 4096; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR: CHECK(HAS(k, ACCEL), "rays"); ((VkPhysicalDeviceAccelerationStructurePropertiesKHR *)s)->minAccelerationStructureScratchOffsetAlignment = 128; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES: ((VkPhysicalDeviceDepthStencilResolveProperties *)s)->supportedDepthResolveModes = k->features & 1 ? VK_RESOLVE_MODE_MIN_BIT : VK_RESOLVE_MODE_SAMPLE_ZERO_BIT; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_PROPERTIES_EXT: CHECK(HAS(k, GPL), "libraries"); ((VkPhysicalDeviceGraphicsPipelineLibraryPropertiesEXT *)s)->graphicsPipelineLibraryFastLinking = 1; break;
        default: CHECK(0, "a structure nobody knows: %d", (int)s->sType);
    }
}
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice p, VkPhysicalDeviceMemoryProperties *o) { memset(o, 0, sizeof *o), o->memoryHeapCount = (uint32_t)(uintptr_t)p; }
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice p, uint32_t *n, VkQueueFamilyProperties *o) {
    for (uint32_t i = 0; o && i < *n; i++) o[i] = (VkQueueFamilyProperties){.queueFlags = GPU(p)->flags[i], .queueCount = 1};
    *n = GPU(p)->families;
}
VKAPI_ATTR VkResult VKAPI_CALL vkEnumeratePhysicalDevices(VkInstance i, uint32_t *n, VkPhysicalDevice *o) {
    (void)i;
    for (int k = 0; o && k < (int)*n; k++) o[k] = (VkPhysicalDevice)(uintptr_t)(k + 1);
    *n = (uint32_t)gpus;
    return VK_SUCCESS;
}
int gfx_window_vk_presentable(VkInstance i, VkPhysicalDevice p, uint32_t f) { CHECK(i, "no instance"); return GPU(p)->shows >> f & 1; }

// ---- the instance
static int instance_ext, layer, messenger_fails, fail;   // fail: the step that fails, 0 none
enum { F_INSTANCE = 1, F_DEVICE, F_VMA, F_TIMELINE, FAILS };
static int instances, devices, allocators, timelines, messengers, crumbs, released, headroom, last_ok;
static const char *const instance_exts[3] = {"VK_EXT_debug_utils", "VK_EXT_swapchain_colorspace", "VK_KHR_get_surface_capabilities2"};
static PFN_vkDebugUtilsMessengerCallbackEXT listener;
static VkDebugUtilsMessageTypeFlagsEXT listens;
static int noted, map_room;
int vk_addr_map_open(void) { return map_room; }
void vk_addr_map_note(const VkDebugUtilsMessengerCallbackDataEXT *d) { (void)d, noted++; }
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(const char *l, uint32_t *n, VkExtensionProperties *o) {
    uint32_t k = 0;
    (void)l;
    for (int i = 0; i < 3; i++) if (instance_ext >> i & 1) { if (o && k < *n) strcpy(o[k].extensionName, instance_exts[i]); k++; }
    *n = k;
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(uint32_t *n, VkLayerProperties *o) {
    if (o && *n) strcpy(o[0].layerName, "VK_LAYER_KHRONOS_validation");
    *n = (uint32_t)layer;
    return VK_SUCCESS;
}
static int by_name(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }
static void say_names(const char *what, const char *const *n, uint32_t count) {
    const char *o[90];
    CHECK(count <= 90, "%u names", count);
    memcpy(o, n, count * sizeof *o), qsort(o, count, sizeof *o, by_name);
    char line[4000] = "";
    for (uint32_t i = 0; i < count; i++) CHECK(!i || strcmp(o[i], o[i - 1]), "%s twice", o[i]);
    for (uint32_t i = 0; i < count; i++) strcat(strcat(line, " "), o[i]);
    rt_log("%s%s", what, line);
}
#define CHECKED(c, ...) ({ CHECK(c, __VA_ARGS__); })
static int listed_in(const char *const *n, uint32_t count, const char *name) { for (uint32_t i = 0; i < count; i++) if (!strcmp(n[i], name)) return 1; return 0; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo *c, const VkAllocationCallbacks *a, VkInstance *o) {
    (void)a;
    say_names("instance:", c->ppEnabledExtensionNames, c->enabledExtensionCount);
    const int check = strcmp(cfg_value("TOTK_VK_VALIDATION"), "0") && layer, report = strcmp(cfg_value("TOTK_ADDR_REPORT"), "0") && instance_ext & 1 && map_room;
    CHECK((int)c->enabledLayerCount == check && (!check || !strcmp(c->ppEnabledLayerNames[0], "VK_LAYER_KHRONOS_validation")), "the layer");
    CHECK(listed_in(c->ppEnabledExtensionNames, c->enabledExtensionCount, "VK_EXT_debug_utils") == (check || report), "debug utils");
    CHECK(listed_in(c->ppEnabledExtensionNames, c->enabledExtensionCount, "VK_EXT_swapchain_colorspace") == (hdr && instance_ext >> 1 & 1), "the colour spaces");
    CHECK(listed_in(c->ppEnabledExtensionNames, c->enabledExtensionCount, "VK_KHR_get_surface_capabilities2") == (instance_ext >> 2 & 1), "the second question about surfaces");
    CHECK(listed_in(c->ppEnabledExtensionNames, c->enabledExtensionCount, "VK_KHR_surface") && c->pApplicationInfo->apiVersion == VK_API_VERSION_1_3, "the instance");
    if (fail == F_INSTANCE) return VK_ERROR_INCOMPATIBLE_DRIVER;
    instances++, *o = (VkInstance)(uintptr_t)5;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance i, const VkAllocationCallbacks *a) { (void)i, (void)a; CHECK(!devices && !messengers, "the instance goes before the device"); instances--; }
static VKAPI_ATTR VkResult VKAPI_CALL make_messenger(VkInstance i, const VkDebugUtilsMessengerCreateInfoEXT *c, const VkAllocationCallbacks *a, VkDebugUtilsMessengerEXT *o) {
    (void)i, (void)a;
    if (messenger_fails == 1) return VK_ERROR_OUT_OF_HOST_MEMORY;
    const int report = (c->messageType & VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT) != 0;
    CHECK(!report == !(c->messageSeverity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT), "how much it listens to");
    listener = c->pfnUserCallback, listens = c->messageType, messengers++, *o = (VkDebugUtilsMessengerEXT)(uintptr_t)6;
    return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL drop_messenger(VkInstance i, VkDebugUtilsMessengerEXT m, const VkAllocationCallbacks *a) { (void)i, (void)m, (void)a; messengers--; }
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance i, const char *n) {
    (void)i;
    if (!strcmp(n, "vkCreateDebugUtilsMessengerEXT")) return messenger_fails == 2 ? NULL : (PFN_vkVoidFunction)make_messenger;
    return !strcmp(n, "vkDestroyDebugUtilsMessengerEXT") ? (PFN_vkVoidFunction)drop_messenger : NULL;
}

// ---- the device
#ifdef DEVICE_SRC
#define WRONG NULL
#else
#define WRONG ((VkDevice)(uintptr_t)99)   // a call that fails may leave anything in its answer
#endif
static uint64_t asked;   // extensions
static uint32_t asked_families[2], asked_queues;
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice p, const VkDeviceCreateInfo *c, const VkAllocationCallbacks *a, VkDevice *o) {
    const Gpu *k = GPU(p);
    int seen = 0;
    (void)a;
    say_names("device:", c->ppEnabledExtensionNames, c->enabledExtensionCount);
    asked = 0;
    for (uint32_t i = 0; i < c->enabledExtensionCount; i++) {
        int e = 0;
        while (e < EXTS && strcmp(ext[e], c->ppEnabledExtensionNames[i])) e++;
        CHECK(e < EXTS && HAS(k, e), "%s is not there", c->ppEnabledExtensionNames[i]);
        asked |= 1ull << e;
    }
    CHECK((asked & 7) == 7, "without what the renderer needs");
    const VkBaseInStructure *base = c->pNext;
    CHECK(base && base->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 && !c->pEnabledFeatures, "no features");
    VkPhysicalDeviceFeatures2 plain = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    vkGetPhysicalDeviceFeatures2(p, &plain);
    plain.features.shaderFloat64 = 0;   // vk_caps_features takes it away here
    CHECK(!memcmp(&plain.features, &((const VkPhysicalDeviceFeatures2 *)base)->features, sizeof plain.features), "not the features there are");
    for (const VkBaseInStructure *s = base->pNext; s; s = s->pNext) {
        const int i = part_of(s->sType);
        CHECK(i >= 0 && !(seen >> i & 1) && (parts[i].ext < 0 || asked >> parts[i].ext & 1), "a structure too many");
        seen |= 1 << i;
        char want[512] = {0};
        ((VkBaseOutStructure *)want)->sType = s->sType;
        plain.pNext = want, vkGetPhysicalDeviceFeatures2(p, &plain);
        CHECK(!memcmp(want + sizeof(VkBaseInStructure), s + 1, parts[i].size - sizeof *s), "not the features of structure %d", i);
    }
    for (int i = 0; i < PARTS; i++) CHECK(parts[i].ext == FLOAT8 || (seen >> i & 1) == (parts[i].ext < 0 || (asked >> parts[i].ext & 1)), "the features of structure %d are not asked for", i);
    asked_queues = c->queueCreateInfoCount;
    for (uint32_t i = 0; i < asked_queues; i++) asked_families[i] = c->pQueueCreateInfos[i].queueFamilyIndex, CHECKED(c->pQueueCreateInfos[i].queueCount == 1 && c->pQueueCreateInfos[i].pQueuePriorities[0] == 1, "a queue");
    CHECK(asked_queues == 1 || (asked_queues == 2 && asked_families[0] != asked_families[1]), "a family twice");
    if (fail == F_DEVICE) *o = WRONG; else *o = (VkDevice)(uintptr_t)7;
    if (fail == F_DEVICE) return VK_ERROR_INITIALIZATION_FAILED;
    devices++;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice d, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK(!allocators && !timelines && !crumbs, "the device goes before its things"); devices--; }
VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice d) { (void)d; CHECK(devices, "no device"); released = 1; return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue(VkDevice d, uint32_t f, uint32_t i, VkQueue *o) { (void)d, (void)i; *o = (VkQueue)(uintptr_t)(100 + f); }
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice d, const char *n) {
    static const char *const fn[5] = {"vkCreateAccelerationStructureKHR", "vkDestroyAccelerationStructureKHR", "vkGetAccelerationStructureBuildSizesKHR", "vkCmdBuildAccelerationStructuresKHR", "vkGetAccelerationStructureDeviceAddressKHR"};
    (void)d;
    for (int i = 0; i < 5; i++) if (!strcmp(n, fn[i])) return g[last_ok].no_ray_fn == i + 1 ? NULL : (PFN_vkVoidFunction)(uintptr_t)(1000 + i);
    CHECK(0, "a function nobody knows: %s", n);
}
static VmaAllocatorCreateInfo vma;
VkResult vmaCreateAllocator(const VmaAllocatorCreateInfo *c, VmaAllocator *o) { vma = *c; if (fail == F_VMA) return VK_ERROR_OUT_OF_HOST_MEMORY; allocators++, *o = (VmaAllocator)(uintptr_t)8; return VK_SUCCESS; }
void vmaDestroyAllocator(VmaAllocator a) { (void)a; CHECK(devices && !crumbs && !headroom, "the allocator goes too early or too late"); allocators--; }
static uint64_t counted;
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSemaphore(VkDevice d, const VkSemaphoreCreateInfo *c, const VkAllocationCallbacks *a, VkSemaphore *o) {
    const VkSemaphoreTypeCreateInfo *t = c->pNext;
    (void)d, (void)a;
    CHECK(t && t->semaphoreType == VK_SEMAPHORE_TYPE_TIMELINE && !t->initialValue, "the timeline");
    if (fail == F_TIMELINE) return VK_ERROR_OUT_OF_HOST_MEMORY;
    timelines++, counted = 0, *o = (VkSemaphore)(uintptr_t)9;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(VkDevice d, VkSemaphore s, const VkAllocationCallbacks *a) { (void)d, (void)s, (void)a; timelines--; }
static int self_fails;   // the step of the self test that fails
VKAPI_ATTR VkResult VKAPI_CALL vkSignalSemaphore(VkDevice d, const VkSemaphoreSignalInfo *i) { (void)d; if (self_fails == 3) return VK_ERROR_DEVICE_LOST; counted = i->value; return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphores(VkDevice d, const VkSemaphoreWaitInfo *i, uint64_t t) { (void)d, (void)t; return self_fails == 4 || counted < *i->pValues ? VK_TIMEOUT : VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkGetSemaphoreCounterValue(VkDevice d, VkSemaphore s, uint64_t *v) { (void)d, (void)s; *v = counted + (self_fails == 5); return VK_SUCCESS; }
static int buffers;
VkResult vmaCreateBuffer(VmaAllocator v, const VkBufferCreateInfo *b, const VmaAllocationCreateInfo *a, VkBuffer *o, VmaAllocation *m, VmaAllocationInfo *i) {
    (void)v, (void)b, (void)a, (void)i;
    if (self_fails == 2) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    buffers++, *o = (VkBuffer)(uintptr_t)10, *m = NULL;
    return VK_SUCCESS;
}
void vmaDestroyBuffer(VmaAllocator v, VkBuffer b, VmaAllocation m) { (void)v, (void)b, (void)m; buffers--; }

// ---- the rest of the renderer
VkCaps vk_caps;
int vk_memx_mode;
static int caps_order, mem_open;
void vk_memx_init(void) {}
void rdoc_init(void) { CHECK(!instances, "RenderDoc comes before the instance"); }
int gfx_window_vk_extensions(const char **o, int max) { CHECK(max >= 2, "room"); o[0] = "VK_KHR_surface", o[1] = "VK_KHR_win32_surface"; return 2; }
void vk_mem_class_log(const VkPhysicalDeviceProperties *p, const VkPhysicalDeviceMemoryProperties *m, int import) { rt_log("class %s %u %d", p->deviceName, m->memoryHeapCount, import); }
void vk_caps_driver(VkPhysicalDevice p) { (void)p, caps_order = 1; }
void vk_caps_features(VkPhysicalDeviceFeatures *f) { CHECK(caps_order == 1, "the driver comes first"); f->shaderFloat64 = 0, caps_order = 2; }
int vk_caps_gpl(const VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT *f, const VkPhysicalDeviceGraphicsPipelineLibraryPropertiesEXT *p) {
    CHECK(p->graphicsPipelineLibraryFastLinking && f->graphicsPipelineLibrary == answer(&g[last_ok], f->sType, 0), "what the libraries can do");
    return gpl_ok;
}
void vk_caps_init(VkCtx *c) { CHECK(devices && caps_order == 2 && c->gfx_queue, "caps before the device"); }
void vk_dlaa_instance_exts(const char **o, uint32_t *n, uint32_t max) {
    if (ngx & 1 && *n < max) o[(*n)++] = "VK_KHR_get_physical_device_properties2";
#ifndef DEVICE_SRC
    if (ngx & 2) while (*n < max) o[(*n)++] = strdup((char[]){'x', (char)('0' + *n), 0});   // as many as fit
#endif
}
void vk_dlaa_device_exts(const VkExtensionProperties *have, uint32_t nhave, const char **o, uint32_t *n, uint32_t max) {
    static const int asks[] = {PUSH, MATRIX, FLOAT8, NVX, BUDGET};
    for (int i = 0; i < 5; i++) {
#ifdef DEVICE_SRC
        if (asks[i] == BUDGET) continue;   // it would be there twice
#endif
        int there = 0;
        for (uint32_t k = 0; k < nhave; k++) there |= !strcmp(have[k].extensionName, ext[asks[i]]);
        for (uint32_t k = 0; k < *n; k++) if (!strcmp(o[k], ext[asks[i]])) there = 0;
        if (there && ngx >> (i + 2) & 1 && *n < max) o[(*n)++] = ext[asks[i]];
    }
}
const VmaDeviceMemoryCallbacks *vk_headroom_callbacks(void) { static VmaDeviceMemoryCallbacks c; return &c; }
void vk_mem_host_probe(void) { CHECK(vk_ctx(), "no context yet"); mem_open = 1; }
void vk_upload_pools_init(void) { CHECK(vk_ctx(), "no context yet"); }
void vk_headroom_start(void) { headroom = 1; }
void vk_headroom_stop(void) { headroom = 0; }
void vk_dlaa_init(void) { CHECK(vk_ctx(), "no context yet"); }
void vk_fg_init(void) { CHECK(vk_ctx(), "no context yet"); }
void vk_crumbs_init(VkCtx *c) { CHECK(c->vma && c->timeline, "crumbs too early"); crumbs = 1; }
#define RELEASE(f) void f(void) { CHECK(devices && allocators >= 0 && released, #f " without the device"); }
RELEASE(vk_fg_release) RELEASE(fsr3_release) RELEASE(vk_ffx_release) RELEASE(vk_astc_release) RELEASE(vk_deswz_release) RELEASE(vk_exec_null_attach_release)
void vk_crumbs_release(void) { crumbs = 0; }
void gfx_window_release_vk(void) { released = 0; }
void vk_mem_shutdown(void) { mem_open = 0; }

// ---- one computer
static const char *pick(const char *const *of, int n) { return of[rnd((uint32_t)n)]; }
#define PICK(...) pick((const char *const[]){__VA_ARGS__}, (int)(sizeof((const char *const[]){__VA_ARGS__}) / sizeof(char *)))

static void computer(int trace) {
    static const VkPhysicalDeviceType types[] = {VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, VK_PHYSICAL_DEVICE_TYPE_CPU, VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU};
    gpus = rnd(20) ? 1 + (int)rnd(4) : 0;
    for (int i = 0; i < 4; i++) {
        Gpu *k = &g[i];
        *k = (Gpu){.features = rnd(1u << 20), .api = VK_MAKE_API_VERSION(0, 1, rnd(12) ? 3 + rnd(2) : 2, rnd(300)), .families = 1 + rnd(4), .shows = rnd(8) ? 15 : rnd(16), .type = types[rnd(5)],
                   .lacks = rnd(8) ? -1 : (int)rnd(10), .no_ray_fn = rnd(8) ? 0 : 1 + (int)rnd(5)};
        const uint32_t rare = rnd(4) ? 10 : 2;
        for (int e = 0; e < EXTS; e++) if (rnd(e < 3 ? 40 : rare)) k->ext |= 1ull << e;
        for (int q = 0; q < 4; q++) k->flags[q] = rnd(5) ? (uint32_t[]){7, 6, 4, 12}[(q + rnd(2)) & 3] : rnd(16);
        if (rnd(8)) k->flags[0] = 7;
    }
    for (int i = 0; i < SETTINGS; i++) set[i] = NULL;
    set[VALIDATION] = PICK(NULL, NULL, "0", "1"), set[REPORT] = PICK(NULL, NULL, "1"), set[INDEX] = PICK(NULL, NULL, NULL, "", "0", "1", "3", "9"), set[NAME] = PICK(NULL, NULL, NULL, "", "radeon", "GEFORCE", "card 2", "voodoo");
    set[IMPORT] = PICK(NULL, "", "0", "1"), set[FEEDBACK] = PICK(NULL, NULL, "0", "restart", "1"), set[REFLEX] = PICK(NULL, "off", "0", "on", "boost", "auto", "auto"), set[BLOCK] = PICK(NULL, "0", "128");
    hdr = (int)rnd(2), checkpoints = (int)rnd(2), instance_ext = (int)rnd(8), layer = rnd(3) > 0, messenger_fails = rnd(5) ? 0 : 1 + (int)rnd(2), fail = rnd(10) ? 0 : 1 + (int)rnd(FAILS - 1);
    gpl_ok = (int)rnd(2), ngx = (int)rnd(128), map_room = rnd(6) > 0, mesa_given = !rnd(4);
    if (trace) map_room = 1;
    if (mesa_given) strcpy(mesa, "/mine");
}

static int icontains(const char *t, const char *p) { for (size_t n = strlen(p); *t; t++) if (!strncasecmp(t, p, n)) return 1; return 0; }

// The GPU to take, by the rules once more; -1: none.
static int expected(void) {
    int best = -1, score = 0;
    for (int i = 0; i < gpus; i++) {
        const Gpu *k = &g[i];
        char name[40];
        int queue = 0;
        sprintf(name, "%s Card %d", i & 1 ? "GeForce" : "Radeon", i + 1);
        for (uint32_t q = 0; q < k->families; q++) queue |= (k->flags[q] & 3) == 3 && k->shows >> q & 1;
        if (set[INDEX] && *set[INDEX] && atoi(set[INDEX]) != i) continue;
        if (set[NAME] && *set[NAME] && !icontains(name, set[NAME])) continue;
        if (k->api < VK_API_VERSION_1_3 || (k->ext & 7) != 7 || !queue || k->lacks >= 0) continue;
        const int s = k->type == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 : k->type == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
        if (s > score) score = s, best = i;
    }
    return best;
}

static void check_marks(const VkCtx *c, const Gpu *k) {
    const int bda = ASK(k, Vulkan12Features, VULKAN_1_2_FEATURES, bufferDeviceAddress);
    const uint64_t all_rays = 1ull << DEFERRED | 1ull << ACCEL | 1ull << RAYS;
    const int rays = (k->ext & all_rays) == all_rays, accel = rays && bda && ASK(k, AccelerationStructureFeaturesKHR, ACCELERATION_STRUCTURE_FEATURES_KHR, accelerationStructure) && !k->no_ray_fn;
    const char *r = set[REFLEX] ? set[REFLEX] : "off";
    const int low = strcmp(r, "off") && strcmp(r, "0"), reflex = low && HAS(k, PRESENT_ID) && HAS(k, LOW_LATENCY), lag = !strcmp(r, "auto") && !reflex && HAS(k, ANTI_LAG);
    const int validated = set[VALIDATION] && *set[VALIDATION] == '1' && layer, report = set[REPORT] && instance_ext & 1 && map_room && !messenger_fails;
#define MARK(name, want) CHECK(!c->name == !(want), #name " is %d", c->name)
    MARK(has_custom_border_color, HAS(k, BORDER)); MARK(has_eds, HAS(k, EDS1)); MARK(has_eds2, HAS(k, EDS2)); MARK(has_eds3, HAS(k, EDS3)); MARK(has_vertex_input_dynamic_state, HAS(k, VERTEX));
    MARK(has_conditional_rendering, HAS(k, COND)); MARK(has_provoking_vertex, HAS(k, PROVOKING)); MARK(has_robustness2, HAS(k, ROBUST)); MARK(has_fragment_shader_interlock, HAS(k, INTERLOCK));
    MARK(has_transform_feedback, HAS(k, XFB) && ASK(k, TransformFeedbackFeaturesEXT, TRANSFORM_FEEDBACK_FEATURES_EXT, transformFeedback));
    MARK(has_device_fault, HAS(k, FAULT) && ASK(k, FaultFeaturesEXT, FAULT_FEATURES_EXT, deviceFault));
    MARK(has_memory_budget, HAS(k, BUDGET)); MARK(has_buffer_device_address, bda); MARK(has_buffer_marker, HAS(k, MARKER)); MARK(has_nv_checkpoints, checkpoints && HAS(k, CHECKPOINT));
    MARK(has_hdr_metadata, hdr && HAS(k, HDR_META)); MARK(has_surface_caps2, instance_ext >> 2 & 1); MARK(has_fs_exclusive, instance_ext >> 2 & 1 && HAS(k, FULLSCREEN));
    MARK(has_accel_struct, accel); MARK(has_ray_query, accel && ASK(k, RayQueryFeaturesKHR, RAY_QUERY_FEATURES_KHR, rayQuery));
    MARK(has_nv_reflex, reflex && ASK(k, PresentIdFeaturesKHR, PRESENT_ID_FEATURES_KHR, presentId)); MARK(has_amd_antilag, lag && ASK(k, AntiLagFeaturesAMD, ANTI_LAG_FEATURES_AMD, antiLag));
    MARK(has_host_query_reset, ASK(k, Vulkan12Features, VULKAN_1_2_FEATURES, hostQueryReset)); MARK(has_depth_resolve_min, k->features & 1);
    CHECK(c->has_calibrated == (HAS(k, CAL_KHR) ? 2 : HAS(k, CAL_EXT) ? 1 : 0), "the clock %d", c->has_calibrated);
    CHECK((asked >> LOW_LATENCY & 1) == (uint64_t)reflex && (asked >> PRESENT_ID & 1) == (uint64_t)reflex && (asked >> ANTI_LAG & 1) == (uint64_t)lag, "low latency");
    CHECK((asked >> GPL & 1) == (uint64_t)(gpl_ok && HAS(k, GPL) && HAS(k, LIBRARY)) && (asked >> GPL & 1) == (asked >> LIBRARY & 1), "libraries");
    CHECK((asked >> ADDR & 1) == (uint64_t)(report && HAS(k, ADDR)), "the reports on addresses");
    CHECK(!(asked >> ADDR & 1) || ((listens & VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT) && messengers), "nobody listens to the reports");
    const int import = HAS(k, HOST_MEM) && !(set[IMPORT] && *set[IMPORT] == '1');
    CHECK(c->has_external_memory_host == import && c->min_imported_host_alignment == (import ? 4096 : 0), "memory of our own");
    const int loop = HAS(k, LOOP) && HAS(k, LOCAL) && ASK(k, AttachmentFeedbackLoopLayoutFeaturesEXT, ATTACHMENT_FEEDBACK_LOOP_LAYOUT_FEATURES_EXT, attachmentFeedbackLoopLayout) &&
                     ASK(k, DynamicRenderingLocalReadFeaturesKHR, DYNAMIC_RENDERING_LOCAL_READ_FEATURES_KHR, dynamicRenderingLocalRead);
    const int f = set[FEEDBACK] ? *set[FEEDBACK] : 0;
    CHECK(c->feedback == (f == '0' ? VK_FEEDBACK_OFF : loop && f != 'r' ? VK_FEEDBACK_LAYOUT : VK_FEEDBACK_RESTART), "feedback %d", c->feedback);
    CHECK(vk_caps.demote == ASK(k, Vulkan13Features, VULKAN_1_3_FEATURES, shaderDemoteToHelperInvocation), "demote");
    CHECK(c->validation == validated && c->messenger == (messengers ? (VkDebugUtilsMessengerEXT)(uintptr_t)6 : 0) && messengers == (!messenger_fails && (validated || report)), "validation");
    uint32_t main = 9, copies = 9;
    for (uint32_t q = k->families; q--;) {
        if ((k->flags[q] & 3) == 3 && k->shows >> q & 1) main = q;
        if ((k->flags[q] & 7) == 4) copies = q;
    }
    if (copies == 9) copies = main;
    CHECK(c->gfx_family == main && c->xfer_family == copies && c->xfer_shared == (main == copies), "families %u %u", c->gfx_family, c->xfer_family);
    CHECK(c->gfx_queue == (VkQueue)(uintptr_t)(100 + main) && c->xfer_queue == (VkQueue)(uintptr_t)(100 + copies), "the queues");
    CHECK(asked_queues == 1u + (main != copies) && asked_families[0] == main && (main == copies || asked_families[1] == copies), "the queues asked for");
    CHECK(c->msaa_mask == (15 & (1 | k->features % 15)) && c->rt_scratch_align == (rays && bda && ASK(k, AccelerationStructureFeaturesKHR, ACCELERATION_STRUCTURE_FEATURES_KHR, accelerationStructure) ? 128u : 0u), "limits");
    const VkDeviceSize block = (VkDeviceSize)(set[BLOCK] ? *set[BLOCK] == '0' ? 256 : 128 : 64) << 20;
    CHECK(c->vma_block == block && vma.preferredLargeHeapBlockSize == block, "the blocks");
    CHECK(!(vma.flags & VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT) == !bda && !(vma.flags & VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT) == !HAS(k, BUDGET), "the allocator");
}

static void say_marks(const VkCtx *c) {
    rt_log("ctx: gpu %d families %u %u shared %d; %d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d%d; msaa %u align %u %u feedback %d import %d block %llu demote %d flags %#x", c->device_index, c->gfx_family, c->xfer_family,
           c->xfer_shared, c->has_custom_border_color, c->has_eds, c->has_eds2, c->has_eds3, c->has_vertex_input_dynamic_state, c->has_conditional_rendering, c->has_transform_feedback, c->has_provoking_vertex,
           c->has_device_fault, c->has_memory_budget, c->has_robustness2, c->has_buffer_device_address, c->has_fragment_shader_interlock, c->has_buffer_marker, c->has_nv_checkpoints, c->has_astc_ldr != 0, c->has_calibrated,
           c->has_hdr_metadata, c->has_surface_caps2, c->has_fs_exclusive, c->has_nv_reflex, c->has_amd_antilag, c->has_accel_struct, c->has_ray_query, c->has_sample_shading != 0, c->has_depth_resolve_min,
           c->has_host_query_reset != 0, c->validation, c->msaa_mask, c->rt_scratch_align, c->min_imported_host_alignment, c->feedback, c->has_external_memory_host, (unsigned long long)c->vma_block, vk_caps.demote, vma.flags);
}

static void one(int trace) {
    computer(trace);
    said_n = 0, said[0] = 0, listener = NULL, listens = 0;
#ifdef DEVICE_SRC
    if (gpus == 1) g[0].lacks = -1;   // it says this in other words
#else
    if (trace && gpus == 1) g[0].lacks = -1;
#endif
    if (!mesa_given) mesa[0] = 0;
    if (ngx & 2 && trace) ngx &= ~2;
    const int want = expected();
    last_ok = want < 0 ? 0 : want;
    CHECK(!vk_ctx(), "a context before the start");
    const int ok = vk_init();
    CHECK(ok == (want >= 0 && !fail), "the start is %d, expected gpu %d, step %d fails", ok, want, fail);
    CHECK(!strcmp(mesa, mesa_given ? "/mine" : "/games/totk/mesa-cache"), "Mesa's cache is at %s", mesa);
    if (ok) {
        CHECK(vk_init() && instances == 1 && devices == 1, "a second start");
        const VkCtx *c = vk_ctx();
        CHECK(c && c->device_index == want && c->phys == (VkPhysicalDevice)(uintptr_t)(want + 1) && c->mem_props.memoryHeapCount == (uint32_t)want + 1, "gpu %d, expected %d", c ? c->device_index : -1, want);
        say_marks(c);
        if (!trace) check_marks(c, &g[want]);
        const long before = vk_validation_errors_total();
        if (listener) {
            const VkDebugUtilsMessengerCallbackDataEXT d = {.pMessage = "words"};
            const int was = noted;
            listener(VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT, VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT, &d, NULL);
            listener(VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT, VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT, &d, NULL);
            const size_t n = said_n;
            listener(VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT, VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT, &d, NULL);
#ifndef DEVICE_SRC
            if (!trace) listener(VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT, VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT, &d, NULL), CHECKED(noted == was + 1, "the map hears nothing");
#endif
            CHECK(vk_validation_errors_total() == before + 1 && said_n == n && noted <= was + 1, "the messages");
        }
        char line[64];
        vk_validation_summary(line, 0);
        if (!trace) rt_log("no errors: %s", line);   // the old file keeps the first start's reason
        const int checked = c->validation && messengers;
        if (!trace) CHECK((strcmp(line, "0 validation errors") == 0) == checked, "without errors: %s", line);
        vk_validation_summary(line, 3);
        CHECK(!strcmp(line, "3 validation errors"), "with errors: %s", line);
        const long errors = vk_validation_errors_total();
        vk_shutdown();
        CHECK(vk_validation_errors_total() == errors, "the errors are forgotten");
    }
    vk_shutdown();
    CHECK(!vk_ctx() && !instances && !devices && !allocators && !timelines && !messengers && !crumbs && !headroom, "something stays: %d %d %d %d %d", instances, devices, allocators, timelines, messengers);
    if (!trace) return;
    const char *lines[300];   // in order of the alphabet: when a line is said does not matter
    int n = 0;
    for (char *l = strtok(said, "\n"); l && n < 300; l = strtok(NULL, "\n")) lines[n++] = l;
    qsort(lines, (size_t)n, sizeof *lines, by_name);
    for (int i = 0; i < n; i++) puts(lines[i]);
}

static void probe(void) {
    // the probe, before errors are counted: it passes, and each step that fails is named
    computer(0);
    gpus = 1, fail = 0, g[0].lacks = -1, g[0].ext |= 7, g[0].api = VK_API_VERSION_1_3, g[0].flags[0] = 7, g[0].shows = 15, last_ok = 0, set[INDEX] = set[NAME] = NULL, ngx = 0;
    for (self_fails = 0; self_fails <= 5; self_fails++) {
        if (self_fails == 1) fail = F_DEVICE; else fail = 0;
        CHECK(probe_vkdevice() == (self_fails != 0) && !devices && !buffers && !mem_open, "the probe, step %d", self_fails);
    }
    self_fails = 0;
}

int main(int argc, char **argv) {
    const int trace = !strcmp(argv[argc - 1], "trace");
    if (argc > 2) seed = (uint32_t)atoi(argv[2]) * 2654435761u;
    if (!trace) probe();
    for (int i = 0; i < 200; i++) one(trace);
    if (trace) return 0;
    printf("ok\n");
    return 0;
}
