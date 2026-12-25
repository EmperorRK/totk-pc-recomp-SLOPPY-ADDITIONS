// Graphics and compute pipelines and descriptor layouts of the Vulkan replay. The op-stream replay (vk_exec.c)
// collects NVN state into a VkPipeState and asks for the pipeline of each draw; this file maps that state to Vulkan,
// numbers the descriptor bindings and keeps the caches.
//
// Binding model. The translator (tools/xlate/Program.cs, Ryujinx 1.3.2's SPIR-V back end) decorates every resource of a
// shader with DescriptorSet 0 and numbers the bindings of each shader from 1 in the order it meets them (Accessor
// Create*Binding); binding 0 is Ryujinx's support buffer (ResourceManager: SupportBuffer.Binding, a std140 uniform
// buffer every shader declares). The numbering is per shader, so the vertex and fragment stages of one program collide.
// The scheme here:
//   - one descriptor set, set 0, per pipeline; no push constants (Ryujinx's SPIR-V uses none);
//   - binding 0: the support buffer, one uniform buffer shared by all stages of the pipeline;
//   - vertex stage: its own bindings 1..n unchanged; fragment stage: its bindings b >= 1 move to b + n (the SPIR-V
//     Binding decorations are rewritten when the module is created; vk_layout.c makes the layouts); compute: its own bindings;
//   - descriptor types from the reflection: constant buffers UNIFORM_BUFFER, storage buffers STORAGE_BUFFER, textures
//     COMBINED_IMAGE_SAMPLER (UNIFORM_TEXEL_BUFFER for buffer textures, SAMPLED_IMAGE for separate ones), images
//     STORAGE_IMAGE (STORAGE_TEXEL_BUFFER for buffer images), array lengths as descriptor counts;
//   - set 0 is a push-descriptor set (VK_KHR_push_descriptor) when its descriptors fit maxPushDescriptors (32 on the RX
//     9070; a pipeline layout may hold one push set only, which rules out a set per stage); larger ones (a vertex and a
//     fragment stage near the census maxima of 15 and 27) are ordinary sets the replay allocates (VkPipeInfo.push 0).
//     On a discrete GPU under Mesa's Intel driver no set is pushed (ensure_init).
// A fixed layout per stage combination (Ryujinx's own back end: a binding per constant buffer, storage buffer, texture
// and image slot per stage) would hold about 150 descriptors and could never be pushed, so layouts are made per distinct
// binding list and shared by every pipeline with that list; VkPipeInfo.bindings tells the replay which NVN slot feeds
// each binding.
//
// Fragment inputs the vertex stage does not write (stages are translated separately) get
// outputs added to the vertex module, as Vulkan rejects such pairs, initialised to (0, 0, 0, 1) as Maxwell reads an
// unwritten output (docs/maxwell.md 1.2). The unwritten components of an output the vertex stage does write
// start at (0, 0, 0, 1) in the translator (tools/xlate, ComponentsToInitialize).
//
// Pipeline key. Everything Vulkan 1.3 can take as dynamic state is dynamic: viewports and scissors with count, depth
// bias, blend constants, stencil masks and references, cull mode, front face, topology (within its class), depth and
// stencil tests and ops, depth bias enable, rasterizer discard; vertex input (VK_EXT_vertex_input_dynamic_state, else
// binding strides only); and, where VK_EXT_extended_dynamic_state3 offers them, depth clamp, polygon mode, blend enables,
// equations, write masks and alpha to coverage. The key holds the rest: shaders, target formats, sample count, topology
// class, depth clip mode, logic op and what is not dynamic on the GPU. The VkPipelineCache persists to
// pipeline-cache.bin next to totk.exe (TOTK_PIPELINE_CACHE overrides the path).
//
// The binding conventions are those of Ryujinx's shader translator (MIT, tools/vendor/ryujinx).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "loadwin.h"
#include "platform/platform.h"
#include "tex.h"
#include "vk_dynamic.h"
#include "vk_layout.h"
#include "vk_pipecache.h"
#include "vk_pipekeys.h"
#include "vk_pipes.h"
#include "vk_varying.h"
#include "vk_warm.h"

#define LOG_ONCE(...) do { static volatile int32_t once_; if (!plat_xchg32(&once_, 1)) rt_log(__VA_ARGS__); } while (0)

// ---- device capabilities and the pipeline cache (set up on first use, under P.lock)

static struct {
    PlatMutex lock;
    volatile int32_t ready;
    VkDevice device;
    VklRules sets;
    int indep;                         // stage-independent layouts (vk_caps.gpl): vertex set 0, fragment set 1
    VkdySet dyn;
    VkpbRules build;
    PFN_vkCmdPushDescriptorSetKHR push;
    PFN_vkUpdateDescriptorSetWithTemplate tpl_update;
    PFN_vkCmdPushDescriptorSetWithTemplateKHR tpl_push;
    char cache_path[PLAT_PATH_MAX * 2];
} P = {.lock = PLAT_MUTEX_INIT};

static int later;             // vk_pipeline_async_enable: draws leave missing pipelines to the builders (vk_pipes.c)

// The cache's file is next to totk.exe unless told otherwise, so that every folder with a game has its own, and the other
// files of the pipelines and shaders are next to it.
static void choose_path(void) {
    const char *own = cfg_get("TOTK_PIPELINE_CACHE");
    char exe[sizeof P.cache_path], *end;
    P.cache_path[0] = 0;
    if (own && *own) snprintf(P.cache_path, sizeof P.cache_path, "%s", own);
    else if (plat_exe_path(exe, sizeof exe) && (end = plat_last_sep(exe))) snprintf(P.cache_path, sizeof P.cache_path, "%.*s/pipeline-cache.bin", (int)(end - exe), exe);
}

static void open_keys(void) {
    const char *end = plat_last_sep(P.cache_path);
    char path[sizeof P.cache_path + 32];
    snprintf(path, sizeof path, "%.*spipeline-keys.bin", end ? (int)(end + 1 - P.cache_path) : 0, P.cache_path);
    gfx_shader_record_at(path);         // shader-answers.bin next to it
    vkpk_open(path);
}


static int ensure_init(void) {
    if (P.ready) return 1;
    if (!vk_init()) return 0;
    plat_mutex_lock(&P.lock);
    if (P.ready) {
        plat_mutex_unlock(&P.lock);
        return 1;
    }
    VkCtx *c = vk_ctx();
    P.device = c->device;
    VkPhysicalDevicePushDescriptorPropertiesKHR pd = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR};
    VkPhysicalDeviceProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &pd};
    vkGetPhysicalDeviceProperties2(c->phys, &p2);
    P.indep = vk_caps.gpl;
    rt_log(vk_caps.gpl ? "vk_pipeline: graphics pipeline library on: a draw whose pipeline is building gets a fast-linked one, "
                   "the optimised build replaces it when done"
                 : "vk_pipeline: graphics pipeline library off: draws wait for or skip pipelines that are building");
    const char *ps = cfg_get("TOTK_PUSH_STAGE"), *vo = cfg_get("TOTK_VS_OUTS");
    // Mesa's Intel driver gives a push set new descriptor memory whenever the previous one is still in use by the GPU
    // and copies the whole previous set into it before the writes (Mesa src/intel/vulkan/anv_descriptor_set.c,
    // anv_push_descriptor_set_init, copy_old_descriptors), for the template and the plain push alike. A push per draw
    // pays that copy every time: on an Arc B580 it was 40-58% of the recording thread's cycles and held the Great Sky
    // Island at 15-20 fps (#1226). Sets from the pools are written once and kept while the draws repeat them
    // (vk_binds.c), so on a discrete GPU under ANV no set is pushed. Integrated Intel GPUs keep
    // pushing: their copy reads system memory, and the pool path has not been timed there.
    int push = ps && *ps ? strcmp(ps, "none") != 0 : !vk_caps.anv_discrete;
    P.sets = (VklRules){.device = c->device, .most_pushed = push ? pd.maxPushDescriptors : 0,
                        .pushed_stage = ps && !strcmp(ps, "fs") ? GFX_STAGE_FS : GFX_STAGE_VS};
    int all = vo && !strcmp(vo, "all");
    vkvy_open(all);
    if (P.indep) rt_log("vk_pipeline: stage-independent layouts: vertex set 0, fragment set 1, %s; vertex outputs: %s",
                        !push ? "no set pushed" : P.sets.pushed_stage == GFX_STAGE_VS ? "vertex set pushed" : "fragment set pushed",
                        all ? "all 32 locations" : "union of paired fragment inputs");
    else if (!push) rt_log("vk_pipeline: no descriptor set pushed, every set comes from the pools");
    // vk_device.c enables every feature the GPU reports in this chain, so the query tells what is enabled.
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT e3 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT};
    VkPhysicalDeviceProvokingVertexFeaturesEXT pvf = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT,
                                                      .pNext = c->has_eds3 ? &e3 : NULL};
    VkPhysicalDeviceVulkan13Features v13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                                            .pNext = c->has_provoking_vertex ? (void *)&pvf : (c->has_eds3 ? (void *)&e3 : NULL)};
    VkPhysicalDeviceFeatures2 f2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &v13};
    vkGetPhysicalDeviceFeatures2(c->phys, &f2);
    P.build.last_vertex = c->has_provoking_vertex && pvf.provokingVertexLast;
    if (!P.build.last_vertex) rt_log("vk_pipeline: provokingVertexLast unavailable: flat outputs come from the first vertex (NVN: last)");
    // Maxwell warps have 32 lanes; the translator assumes it (maxwell.md 3.4). Pin 32 where the driver allows it.
    if (v13.subgroupSizeControl) {
        VkPhysicalDeviceVulkan13Properties p13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES};
        VkPhysicalDeviceProperties2 q2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &p13};
        vkGetPhysicalDeviceProperties2(c->phys, &q2);
        rt_log("vk_pipeline: subgroup size %u-%u, requiredSubgroupSizeStages %#x, pinning %u on %#x", p13.minSubgroupSize,
               p13.maxSubgroupSize, (unsigned)p13.requiredSubgroupSizeStages, vk_caps.sg_size, (unsigned)vk_caps.sg_pin_stages);
    }
    vkf_open(&(VkfHas){.fill_modes = f2.features.fillModeNonSolid, .depth_clamp = f2.features.depthClamp, .logic_op = f2.features.logicOp,
                       .two_sources = f2.features.dualSrcBlend});
#define PROC(field, name) (P.field = (void *)vkGetDeviceProcAddr(c->device, name))
    PROC(push, "vkCmdPushDescriptorSetKHR");
    // Descriptor update templates (core 1.1; the push variant comes with VK_KHR_push_descriptor on 1.1): the driver
    // walks a layout prepared when the layout is made instead of parsing write structs every draw (DXVK does so for the
    // same reason). TOTK_DESC_TEMPLATE=0 keeps the write structs.
    if (!cfg_bool("TOTK_DESC_TEMPLATE")) {
        rt_log("vk_pipeline: descriptor update templates off (TOTK_DESC_TEMPLATE=0)");
    } else if (c->props.apiVersion >= VK_API_VERSION_1_1 && PROC(sets.create_template, "vkCreateDescriptorUpdateTemplate") &&
               PROC(sets.destroy_template, "vkDestroyDescriptorUpdateTemplate") && PROC(tpl_update, "vkUpdateDescriptorSetWithTemplate")) {
        if (!PROC(tpl_push, "vkCmdPushDescriptorSetWithTemplateKHR"))
            rt_log("vk_pipeline: vkCmdPushDescriptorSetWithTemplateKHR missing: push sets are written with write structs");
    } else {
        rt_log("vk_pipeline: descriptor update templates unavailable: sets are written with write structs");
    }
    // TOTK_VK_DYN_VERTEX=0/1 forces dynamic vertex input off or on. Default off on Intel's frozen Windows driver for its
    // older integrated GPUs (UHD 630, Ice Lake: Vulkan 1.3.215 and older), which draws nothing with it; LAS Recomp
    // turns it off there for the same reason. Also off on Intel's current Windows driver for its integrated GPUs
    // (vk_caps.intel_igpu_win): on UHD Graphics (i3-1215U, 101.6129; i3-1305U, 101.7088) and Iris Xe (101.7092) it
    // drew black rectangles over walls, trees and floating islands, and vk_dyn_vertex = 0 removed them (issues #970,
    // #992, #81). Mesa's ANV on the same GPUs keeps it: a report there (#989) had both switches off and its glitch stayed.
    const char *dv = cfg_get("TOTK_VK_DYN_VERTEX");   // no fixed default: it depends on the GPU, see above
    int intel_legacy = c->props.vendorID == 0x8086 && c->props.apiVersion <= VK_MAKE_API_VERSION(0, 1, 3, 215);
    int dv_on = dv && *dv ? strcmp(dv, "0") != 0 : !intel_legacy && !vk_caps.intel_igpu_win;
    if (dv_on && c->has_vertex_input_dynamic_state) PROC(dyn.inputs, "vkCmdSetVertexInputEXT");
    if (!dv_on && c->has_vertex_input_dynamic_state)
        rt_log("vk_pipeline: dynamic vertex input off (%s)",
               dv && *dv      ? "TOTK_VK_DYN_VERTEX=0"
               : intel_legacy ? "Intel's older Windows driver draws nothing with it"
                              : "Intel's Windows driver for integrated GPUs draws black patches with it");
    // AMD's own driver keeps the shaders it compiles in caches of its own, keyed by program path (Windows' D3DSCache
    // folder for the exe, %LOCALAPPDATA%\AMD\VkCache), which outlive our pipeline cache, and finds them by the SPIR-V
    // without the vertex input mode: a vertex shader compiled for dynamic vertex input is handed to a pipeline with
    // fixed vertex input and the other way round, and the first frame after a change of TOTK_VK_DYN_VERTEX draws black
    // or loses the device. Metroid Dread Recomp measured it on a Ryzen 9900X's Radeon iGPU
    // (runtime/snxvk/src_new/nx/gpu/vk/pipeline.c spv_marked, vk_create_module): a copy of the folder at a new path
    // drew right both ways, and one constant more in the SPIR-V body ended it where a changed header word did not. So
    // with dynamic vertex input off on that driver every module gets one unused constant (vk_spirv.c mark), and neither
    // mode's compiled shaders match the other's. The default mode stays unmarked, so the caches of players who never
    // change it stay valid.
    P.build.mark = vk_caps.amd_prop && !P.dyn.inputs && c->has_vertex_input_dynamic_state ? 0x544b0001u : 0;
    if (P.build.mark) rt_log("vk_pipeline: AMD's driver with dynamic vertex input off: shader modules marked for this mode");
    P.sets.push_templates = P.tpl_push != NULL;
    vkl_open(&P.sets);
    if (c->has_eds3) {
        if (e3.extendedDynamicState3DepthClampEnable && f2.features.depthClamp) PROC(dyn.clamp, "vkCmdSetDepthClampEnableEXT");
        if (e3.extendedDynamicState3PolygonMode) PROC(dyn.polygon, "vkCmdSetPolygonModeEXT");
        if (e3.extendedDynamicState3ColorBlendEnable) PROC(dyn.blends, "vkCmdSetColorBlendEnableEXT");
        if (e3.extendedDynamicState3ColorBlendEquation) PROC(dyn.blend, "vkCmdSetColorBlendEquationEXT");
        if (e3.extendedDynamicState3ColorWriteMask) PROC(dyn.writes, "vkCmdSetColorWriteMaskEXT");
        if (e3.extendedDynamicState3AlphaToCoverageEnable) PROC(dyn.a2c, "vkCmdSetAlphaToCoverageEnableEXT");
    }
    // TOTK_VK_DYN_A2C=0/1 forces dynamic alpha to coverage off or on. Default off on AMD's Windows driver branch for
    // RDNA 2 and older (vk_caps.amd_sc), which applies alpha to coverage while the dynamic state says off: on an RX 590
    // (24.9.1) TotK, which never turns it on, drew Link and the NPCs with depth but no colour (black silhouettes) and
    // dithered other surfaces into checkerboards (issue #67, RX 470/570/580). Taken out of the dynamic state, it goes
    // into the pipeline key and the characters draw. Also off on Intel's Windows driver for its integrated GPUs
    // (vk_caps.intel_igpu_win): UHD Graphics and Iris Xe drew coloured noise on branches, foliage and wood with it, and
    // vk_dyn_a2c = 0 removed it (issues #970, #992, #419).
    const char *da = cfg_get("TOTK_VK_DYN_A2C");   // no fixed default: it depends on the driver, see above
    int da_on = da && *da ? strcmp(da, "0") != 0 : !vk_caps.amd_sc && !vk_caps.intel_igpu_win;
    if (!da_on && P.dyn.a2c) {
        P.dyn.a2c = NULL;
        rt_log("vk_pipeline: dynamic alpha to coverage off (%s)",
               da && *da        ? "TOTK_VK_DYN_A2C=0"
               : vk_caps.amd_sc ? "AMD's driver for RDNA 2 and older"
                                : "Intel's Windows driver for integrated GPUs draws coloured noise with it");
    }
#undef PROC
    vkdy_open(&P.dyn);
    choose_path();
    // Whether a save while the game runs keeps builds waiting: where the driver needs it (vk_pipecache.c), as a draw can be
    // held up for the whole copy, 55 ms for 120 MB
    const char *hold = cfg_get("TOTK_PIPE_CACHE_LOCK");
    int hold_back = hold && (!strcmp(hold, "0") || !strcmp(hold, "1")) ? *hold == '1' : c->props.vendorID == 0x8086;
    P.build.device = c->device, P.build.enter = vkpc_enter, P.build.leave = vkpc_leave;
    P.build.cache = vkpc_open(c, P.cache_path, hold_back, rt_knob("PIPE_SAVE_QUIET", "1"));
    vkpb_open(&P.build);
    // What a draw that waits for its pipeline does about the parts (vk_pipes.h): a part takes 0.1 ms from the driver's disk
    // cache and 5-180 ms without it.
    const char *own = cfg_get("TOTK_GPL_DRAW_BUILD");
    vkps_open(&(VkpsRules){.device = c->device, .parts = vk_caps.gpl, .built = vkpk_note,
                           .waiting = own && !strcmp(own, "0") ? VKPS_LEAVE : strcmp(cfg_value("TOTK_PIPE_WAIT"), "draw") ? VKPS_SHARE : VKPS_ALONE});
    rt_log("vk_pipeline: max push descriptors %u; dynamic vertex input %d, depth clamp %d, polygon mode %d, blend enable %d, "
           "blend equation %d, write mask %d, alpha to coverage %d; saves %s builds",
           pd.maxPushDescriptors, !!P.dyn.inputs, !!P.dyn.clamp, !!P.dyn.polygon, !!P.dyn.blends, !!P.dyn.blend, !!P.dyn.writes, !!P.dyn.a2c,
           hold_back ? "hold back" : "run beside");
    if (later && P.cache_path[0]) open_keys();
    plat_xchg32(&P.ready, 1);
    plat_mutex_unlock(&P.lock);
    return 1;
}

int vk_pipeline_ready(void) { return ensure_init(); }

PFN_vkCmdPushDescriptorSetKHR vk_pipeline_push_fn(void) { return ensure_init() ? P.push : NULL; }
PFN_vkCmdPushDescriptorSetWithTemplateKHR vk_pipeline_push_tpl_fn(void) { return ensure_init() ? P.tpl_push : NULL; }
PFN_vkUpdateDescriptorSetWithTemplate vk_pipeline_update_tpl_fn(void) { return ensure_init() && P.tpl_update ? P.tpl_update : NULL; }

int vk_pipeline_set_indep(int on) {
    if (!ensure_init()) return 0;
    plat_mutex_lock(&P.lock);
    int was = P.indep;
    P.indep = on && vk_caps.gpl;
    plat_mutex_unlock(&P.lock);
    return was;
}

// ---- lookups. Building in the background is for pipelines that draw; a compute one is built at once, as a dispatch that is
// left out can change what the game computes.

void vk_pipeline_async_enable(void) {
    const char *e = cfg_get("TOTK_PIPE_SYNC");
    if (!e || !*e || !strcmp(e, "0")) later = 1;
}
int vk_pipeline_async_on(void) { return later; }

VkPipeline vk_pipeline_graphics_async(const VkPipeState *s, const GfxShader *key_fs, const VkPipeInfo **info, int *pending, uint32_t wait_ms) {
    if (info) *info = NULL;
    if (pending) *pending = 0;
    return s->vs && ensure_init() ? vkps_graphics(s, key_fs, P.indep, later, wait_ms, info, pending) : VK_NULL_HANDLE;
}

VkPipeline vk_pipeline_graphics(const VkPipeState *s, const VkPipeInfo **info) {
    if (info) *info = NULL;
    return s->vs && ensure_init() ? vkps_graphics(s, NULL, P.indep, 0, 0, info, NULL) : VK_NULL_HANDLE;
}

VkPipeline vk_pipeline_compute(const GfxShader *cs, const VkPipeInfo **info) {
    if (info) *info = NULL;
    return cs && ensure_init() ? vkps_compute(cs, info) : VK_NULL_HANDLE;
}

// ---- ahead of the draws (vk_warm.h)

static int cache_dir(char *dir, size_t n) {     // where the cache's file is and all that goes with it
    const char *end = plat_last_sep(P.cache_path);
    if (end) snprintf(dir, n, "%.*s", (int)(end - P.cache_path), P.cache_path);
    return end != NULL;
}

void vk_pipeline_prewarm(void) {
    const char *gpu = rt_config()->gpu;
    if (!later || (gpu && !strcmp(gpu, "null"))) return;
    lw_begin(LW_GPU);
    int ready = ensure_init();
    lw_end(LW_GPU);
    if (!ready) return;
    if (cfg_bool("TOTK_PIPE_PREBUILD")) vkwm_known(P.indep);
    else rt_log("vk_pipeline: the pipelines of earlier runs are not built ahead (TOTK_PIPE_PREBUILD=0)");
    vkpk_forget();
    char dir[sizeof P.cache_path];
    if (cache_dir(dir, sizeof dir)) vkwm_start(dir);
}

void vk_pipeline_prewarm_guest(void) { vkwm_guest_runs(); }

// totk.exe --prepare-shaders (tools/prepare_shaders.py) and --warm-shaders. Neither runs a game. The first translates the
// shaders listed next to totk.exe; both then build what each shader needs once, so that the driver has it in the cache of
// its own, where a part that took 30-50 ms is found in 0.1 ms. AMD's driver keeps that cache by the path of the exe and
// throws old entries out, so the second is worth its few seconds after another folder was prepared.
static int prepare(const char *what, int translate) {
    char dir[sizeof P.cache_path];
    if (!ensure_init() || !cache_dir(dir, sizeof dir)) return fprintf(stderr, "%s: no Vulkan device\n", what), 1;
    int failed = translate ? gfx_shader_prepare_seed(dir, (int)plat_cpu_usable(), vkwm_translators()) : 0;
    if (failed || vkwm_prepare(dir) || translate) return failed;
    return fprintf(stderr, "%s: no shaders in %s/shader-prepared.bin (tools/prepare_shaders.py writes it)\n", what, dir), 1;
}
int vk_pipeline_prepare_shaders(void) { return prepare("prepare-shaders", 1); }
int vk_pipeline_warm_shaders(void) { return prepare("warm-shaders", 0); }

// ---- statistics, persistence, teardown

void vk_pipeline_stats(VkPipeStats *s) {
    vkps_counts(s);
}

// The game ends its process without shutting down the device, so this runs when the window closes or the game exits.
void vk_pipeline_save(void) {
    if (P.ready) vkps_report(), vkpk_write();
    gfx_shader_record_flush(1);
    if (P.ready) vkpc_save();
}

// The keys go to the disk every other second, the cache when it is time (vkpc_tick). On a thread of its own, as both wait
// for the disk.
static void autosave_main(void *arg) {
    (void)arg;
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    for (unsigned n = 0;; n++) {
        plat_sleep_ms(500);
        if (!P.ready) continue;
        if (!(n & 3)) vkpk_write();
        gfx_shader_record_flush(0);
        VkPipeStats s;
        vk_pipeline_stats(&s);
        vkpc_tick(plat_now_ms(), s.graphics + s.compute);
    }
}

void vk_pipeline_autosave(void) {
    static int32_t started;
    if (!P.ready || plat_xchg32(&started, 1)) return;
    if (!plat_thread_spawn(autosave_main, NULL, "pipe autosave", 0))
        rt_log("vk_pipeline: cannot start the autosave thread; the cache is saved at exit only");
}

void vk_pipeline_shutdown(void) {
    if (!P.ready) return;
    vkwm_stop();
    vkps_rest();
    vk_pipeline_save();
    plat_mutex_lock(&P.lock);
    vkDeviceWaitIdle(P.device);
    vkps_close();
    vkl_close();
    vkpc_close();
    plat_xchg32(&P.ready, 0);
    plat_mutex_unlock(&P.lock);
}

// ---- self-test: census shaders (probe_census_dir, tools/shader_census.py) through gfx_shader_get into pipelines.
// Graphics pairs are a fragment shader and a vertex shader of the same source file, spread over the census; compute
// shaders are spread the same way. Every pipeline is built twice (the second call must hit the cache) and the
// dynamic state of the first graphics pipeline is recorded into a throwaway command buffer.

typedef struct { const char *key, *c1, *src; size_t c1_len, src_len; int stage; uint32_t local[3]; } CensusEntry;

static const char *st_field(const char *from, const char *to, const char *name, size_t *len) {
    char pat[32];
    snprintf(pat, sizeof pat, "\"%s\": \"", name);
    const char *p = strstr(from, pat);
    if (!p || p >= to) return NULL;
    p += strlen(pat);
    const char *e = memchr(p, '"', (size_t)(to - p));
    if (!e) return NULL;
    *len = (size_t)(e - p);
    return p;
}

static int census_cmp(const void *x, const void *y) {
    const CensusEntry *a = x, *b = y;
    size_t n = a->src_len < b->src_len ? a->src_len : b->src_len;
    int c = memcmp(a->src, b->src, n);
    if (c) return c;
    if (a->src_len != b->src_len) return a->src_len < b->src_len ? -1 : 1;
    return a->stage - b->stage;
}

static char *census_read(const char *root, size_t *size) {
    char path[PLAT_PATH_MAX * 2 + 64];
    snprintf(path, sizeof path, "%s/jobs.json", root);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) free(b), b = NULL;
    fclose(f);
    if (b) b[n] = 0, *size = (size_t)n;
    return b;
}

static int census_parse(const char *jobs, CensusEntry *out, int max) {
    int n = 0;
    for (const char *p = jobs; n < max && (p = strstr(p, "\"job\": {")); p += 8) {
        const char *end = strstr(p, "\"origin\": ");
        if (!end) break;
        size_t kl, sl, cl, rl;
        const char *k = st_field(p, end, "key", &kl), *s = st_field(p, end, "stage", &sl), *c = st_field(p, end, "c1", &cl),
                   *r = st_field(p, end, "source", &rl);
        if (!k || !s || !c || !r || kl != 64) continue;
        CensusEntry *e = &out[n++];
        e->key = k, e->c1 = c, e->c1_len = cl / 2, e->src = r, e->src_len = rl;
        e->stage = !strncmp(s, "vs", sl) ? GFX_STAGE_VS : !strncmp(s, "ps", sl) ? GFX_STAGE_FS : GFX_STAGE_CS;
        e->local[0] = e->local[1] = e->local[2] = 1;
        const char *l = strstr(p, "\"local\": [");
        if (l && l < end) {
            l += 10;
            for (int i = 0; i < 3; i++) {
                while (*l == ' ' || *l == '\n' || *l == '\r' || *l == ',') l++;
                e->local[i] = (uint32_t)strtoul(l, (char **)&l, 10);
            }
        }
    }
    return n;
}

static int hexv(char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; }

// The program the game would hand NVN for a census entry, translated with default answers (as gfx_shader_probe.c).
static const GfxShader *census_shader(const char *root, const CensusEntry *e) {
    char path[PLAT_PATH_MAX * 2 + 128];
    static uint8_t c1[8192];
    uint8_t control[0x880] = {0};
    if (e->c1_len > sizeof c1) return NULL;
    for (size_t b = 0; b < e->c1_len; b++) c1[b] = (uint8_t)(hexv(e->c1[b * 2]) << 4 | hexv(e->c1[b * 2 + 1]));
    snprintf(path, sizeof path, "%s/code/%.64s.code", root, e->key);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long body = ftell(f);
    fseek(f, 0, SEEK_SET);
    size_t skip = e->stage == GFX_STAGE_CS ? 0 : 0x30, total = skip + (size_t)body;
    uint8_t *code = calloc(1, total);
    int ok = code && fread(code + skip, 1, (size_t)body, f) == (size_t)body;
    fclose(f);
    if (!ok) return free(code), NULL;
    uint32_t c1_off = (uint32_t)(total - e->c1_len), length = (uint32_t)total;
    memcpy(control + 0x700, &c1_off, 4), memcpy(control + 0x704, &length, 4);
    GfxShaderAnswers a = {0};
    if (e->stage == GFX_STAGE_CS) for (int k = 0; k < 3; k++) a.local[k] = (uint16_t)e->local[k];
    const GfxShader *s = gfx_shader_get(e->stage, control, code, total, c1, &a);
    free(code);
    return s;
}

// A state for a census pair: one target per fragment output (RGBA8 of the output's type), D32S8 depth with the test on,
// alpha blending on target 0, one RGBA32 attribute per vertex input, interleaved in stream 0.
static void selftest_state(VkPipeState *s, const GfxShader *vs, const GfxShader *fs) {
    vk_pipe_state_defaults(s);
    s->vs = vs, s->fs = fs;
    GfxShaderIo io[32];
    uint32_t outs = gfx_shader_outputs(fs, io);
    for (int i = 0; i < 8; i++)
        if (outs >> i & 1)
            s->color_fmt[i] = io[i].type == GFX_TYPE_UINT ? NVN_FORMAT_RGBA8UI : io[i].type == GFX_TYPE_SINT ? NVN_FORMAT_RGBA8I
                                                                                                            : NVN_FORMAT_RGBA8;
    s->depth_fmt = NVN_FORMAT_DEPTH32F_STENCIL8;
    s->ds.dt = 1;
    s->color.blend_en = 1;
    s->blend[0].src_rgb = NVN_BLEND_FUNC_SRC_ALPHA, s->blend[0].dst_rgb = NVN_BLEND_FUNC_ONE_MINUS_SRC_ALPHA;
    s->poly.cull = NVN_FACE_BACK;
    uint32_t ins = gfx_shader_inputs(vs, io), off = 0;
    for (int l = 0; l < 16; l++)
        if (ins >> l & 1) {
            va_st a = {io[l].type == GFX_TYPE_UINT ? NVN_FORMAT_RGBA32UI : io[l].type == GFX_TYPE_SINT ? NVN_FORMAT_RGBA32I
                                                                                                      : NVN_FORMAT_RGBA32F,
                       off, 0};
            memcpy(&s->vattr[l], &a, sizeof a);
            off += 16;
        }
    s->vstream[0].stride = off ? off : 16;
}

// Records the dynamic state of a pipeline into a command buffer that is never submitted (validation checks the calls).
static int selftest_record(const VkPipeState *s, VkPipeline pipe) {
    VkCtx *c = vk_ctx();
    VkCommandPoolCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = c->gfx_family};
    VkCommandPool pool;
    if (vkCreateCommandPool(c->device, &pi, NULL, &pool) != VK_SUCCESS) return 0;
    VkCommandBufferAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
                                      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cb;
    int ok = vkAllocateCommandBuffers(c->device, &ai, &cb) == VK_SUCCESS;
    if (ok) {
        VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                       .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        vkBeginCommandBuffer(cb, &bi);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vk_pipeline_set_dynamic(cb, s);
        ok = vkEndCommandBuffer(cb) == VK_SUCCESS;
    }
    vkDestroyCommandPool(c->device, pool, NULL);
    return ok;
}

int vk_pipeline_selftest(void) {
    enum { MAXN = 20000, WANT_PAIRS = 64, WANT_CS = 16 };
    char root[PLAT_PATH_MAX * 2];
    if (!vk_init() || !ensure_init()) { printf("vk_pipeline selftest: FAILED: no Vulkan device\n"); return 1; }
    if (!probe_census_dir(root, sizeof root)) {   // the census folder, build/<version>/shaders
        printf("vk_pipeline selftest: FAILED: no build/v%d/shaders/jobs.json above the exe\n", rt_game_version);
        return 1;
    }
    size_t size;
    char *jobs = census_read(root, &size);
    CensusEntry *e = malloc(sizeof *e * MAXN);
    int n = jobs && e ? census_parse(jobs, e, MAXN) : 0;
    if (!n) { printf("vk_pipeline selftest: FAILED: no census entries\n"); free(jobs), free(e); return 1; }
    qsort(e, (size_t)n, sizeof *e, census_cmp);
    long err0 = vk_validation_errors_total();
    VkPipeStats st0;
    vk_pipeline_stats(&st0);

    // candidate pairs: each fragment shader of a source file with one of the file's vertex shaders (round robin)
    int (*pairs)[2] = malloc(sizeof *pairs * (size_t)n), np = 0, *cs = malloc(sizeof *cs * (size_t)n), nc = 0;
    for (int i = 0; i < n;) {
        int j = i, v0 = -1, nv = 0, nf = 0;
        for (; j < n && e[j].src_len == e[i].src_len && !memcmp(e[j].src, e[i].src, e[i].src_len); j++) {
            if (e[j].stage == GFX_STAGE_VS && v0 < 0) v0 = j;   // sorted by stage within a file: vertex shaders first
            nv += e[j].stage == GFX_STAGE_VS;
            if (e[j].stage == GFX_STAGE_CS) cs[nc++] = j;
        }
        for (int k = i; k < j && nv; k++)
            if (e[k].stage == GFX_STAGE_FS) pairs[np][0] = v0 + nf++ % nv, pairs[np][1] = k, np++;
        i = j;
    }
    int tried = 0, built = 0, cached = 1, shader_fail = 0, ctried = 0, cbuilt = 0, recorded = 0, varying_fix = 0;
    for (int t = 0; t < WANT_PAIRS && t < np; t++) {
        const int *pr = pairs[(long long)t * np / (np < WANT_PAIRS ? np : WANT_PAIRS)];
        tried++;
        const GfxShader *vs = census_shader(root, &e[pr[0]]), *fs = census_shader(root, &e[pr[1]]);
        if (!vs || !fs) { shader_fail++; continue; }
        if (gfx_shader_inputs(fs, NULL) & ~gfx_shader_outputs(vs, NULL)) varying_fix++;
        VkPipeState s;
        selftest_state(&s, vs, fs);
        GfxShaderAnswers fa = {0};
        vk_pipeline_answers(&s, NULL, &fa);
        const VkPipeInfo *info;
        VkPipeline p = vk_pipeline_graphics(&s, &info);
        if (!p) continue;
        built++;
        const VkPipeInfo *again;
        if (vk_pipeline_graphics(&s, &again) != p || again != info) cached = 0;
        if (!recorded) recorded = selftest_record(&s, p);
    }
    for (int t = 0; t < WANT_CS && t < nc; t++) {
        const CensusEntry *c = &e[cs[(long long)t * nc / (nc < WANT_CS ? nc : WANT_CS)]];
        ctried++;
        const GfxShader *s = census_shader(root, c);
        if (!s) { shader_fail++; continue; }
        const VkPipeInfo *info;
        VkPipeline p = vk_pipeline_compute(s, &info);
        if (!p) continue;
        cbuilt++;
        const VkPipeInfo *again;
        if (vk_pipeline_compute(s, &again) != p || again != info) cached = 0;
    }
    vk_pipeline_save();
    VkPipeStats st;
    vk_pipeline_stats(&st);
    long errors = vk_validation_errors_total() - err0;
    char validation[64];
    vk_validation_summary(validation, errors);
    printf("vk_pipeline selftest: graphics %d/%d census pairs (%d needed vertex outputs added), compute %d/%d, "
           "%d shaders failed to translate; layouts %llu (%llu push); cache hits %llu; dynamic state recorded %d; "
           "%s\n",
           built, tried, varying_fix, cbuilt, ctried, shader_fail, (unsigned long long)(st.layouts - st0.layouts),
           (unsigned long long)(st.push_layouts - st0.push_layouts), (unsigned long long)(st.hits - st0.hits), recorded,
           validation);
    free(pairs), free(cs), free(e), free(jobs);
    int ok = built > 0 && cbuilt > 0 && cached && recorded && errors == 0;
    printf("vk_pipeline selftest: %s\n", ok ? "passed" : "FAILED");
    return ok ? 0 : 1;
}
