// The pipelines of the Vulkan replay: sets up what they need at the first use and hands the replay's questions to the
// files that answer them.
//   vk_allow     what this GPU and its driver may be asked for      vk_layout     which descriptors a pipeline takes, where
//   vk_fixedfn   NVN's state in Vulkan's values                     vk_dynamic    the state that commands set
//   vk_spirv     changes to a translated shader                     vk_varying    values between the two shaders
//   vk_pipebuild the building                                       vk_pipes      the table of pipelines, the builders
//   vk_pipecache the driver's cache and its file                    vk_pipekeys   what was built, for the next start
//   vk_warm      the building ahead of the draws                    vk_pipecheck  the self-test
//
// How the translator's shaders are bound. The translator (tools/xlate) is built on Ryujinx's (MIT, tools/vendor/ryujinx), which
// numbers the resources of each shader from 1 on, all in set 0; binding 0 is its support buffer. The numbers of a vertex
// and a fragment shader collide. Where the driver links pipelines from parts, each has a set of its own, 0 and 1;
// elsewhere both are in set 0 and the fragment shader's numbers move up behind the vertex shader's (vk_layout.h).
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "loadwin.h"
#include "platform/platform.h"
#include "vk_allow.h"
#include "vk_dynamic.h"
#include "vk_layout.h"
#include "vk_pipecache.h"
#include "vk_pipekeys.h"
#include "vk_pipes.h"
#include "vk_varying.h"
#include "vk_warm.h"

static PlatMutex setup = PLAT_MUTEX_INIT;
static volatile int32_t is_ready;
static int apart;                       // each shader has its own set (vk_layout.h)
static int later;                       // draws leave missing pipelines to the builders
static struct {
    PFN_vkCmdPushDescriptorSetKHR push;
    PFN_vkCmdPushDescriptorSetWithTemplateKHR push_filled;
    PFN_vkUpdateDescriptorSetWithTemplate fill;
} call;
static char folder[PLAT_PATH_MAX * 2];  // of the cache's file, and of all that goes with it; "": none

// ---- setting up

// The cache's file is next to totk.exe, so that every folder with a game has its own, unless a setting names another.
static void find_files(char *cache, size_t n) {
    const char *own = cfg_get("TOTK_PIPELINE_CACHE"), *end;
    char exe[sizeof folder];
    cache[0] = folder[0] = 0;
    if (own && *own) {
        snprintf(cache, n, "%s", own);
        end = plat_last_sep(cache);
        snprintf(folder, sizeof folder, "%.*s", end ? (int)(end - cache) : 1, end ? cache : ".");
    } else if (plat_exe_path(exe, sizeof exe) && (end = plat_last_sep(exe))) {
        snprintf(folder, sizeof folder, "%.*s", (int)(end - exe), exe);
        snprintf(cache, n, "%s/pipeline-cache.bin", folder);
    }
}

static void set_up(const VkCtx *c) {
    VkalDevice device;
    vkal_ask(c, &device);
    VkalRules may = vkal_rules(&device);
#define GET(name) ((PFN_##name)(void *)vkGetDeviceProcAddr(c->device, #name))
    VkdySet by_command = {
        .inputs = may.inputs ? GET(vkCmdSetVertexInputEXT) : NULL,
        .clamp = may.clamp ? GET(vkCmdSetDepthClampEnableEXT) : NULL,
        .polygon = may.polygon ? GET(vkCmdSetPolygonModeEXT) : NULL,
        .blends = may.blends ? GET(vkCmdSetColorBlendEnableEXT) : NULL,
        .blend = may.blend ? GET(vkCmdSetColorBlendEquationEXT) : NULL,
        .writes = may.writes ? GET(vkCmdSetColorWriteMaskEXT) : NULL,
        .a2c = may.a2c ? GET(vkCmdSetAlphaToCoverageEnableEXT) : NULL,
    };
    vkf_open(&(VkfHas){.fill_modes = device.core.fillModeNonSolid, .depth_clamp = device.core.depthClamp,
                       .logic_op = device.core.logicOp, .two_sources = device.core.dualSrcBlend});
    vkdy_open(&by_command);
    vkvy_open(may.all_outputs);

    // An update template is made with the layout and spares the driver the reading of a structure per descriptor and draw.
    VklRules layouts = {.device = c->device, .most_pushed = may.most_pushed, .pushed_stage = may.pushed_stage};
    call.push = GET(vkCmdPushDescriptorSetKHR);
    if (may.templates) {
        call.fill = GET(vkUpdateDescriptorSetWithTemplate);
        call.push_filled = GET(vkCmdPushDescriptorSetWithTemplateKHR);
        layouts.create_template = GET(vkCreateDescriptorUpdateTemplate);
        layouts.destroy_template = GET(vkDestroyDescriptorUpdateTemplate);
        layouts.push_templates = call.push_filled != NULL;
    }
#undef GET
    vkl_open(&layouts);

    char cache[sizeof folder + 32];
    find_files(cache, sizeof cache);
    vkpb_open(&(VkpbRules){.device = c->device, .last_vertex = device.last_vertex, .mark = may.mark, .enter = vkpc_enter, .leave = vkpc_leave,
                           .cache = vkpc_open(c, cache, may.hold_back, rt_knob("PIPE_SAVE_QUIET", "1"))});
    apart = vk_caps.gpl;
    vkps_open(&(VkpsRules){.device = c->device, .parts = vk_caps.gpl, .waiting = may.waiting, .built = vkpk_note});
    if (later && folder[0]) {
        char keys[sizeof folder + 32];
        snprintf(keys, sizeof keys, "%s/pipeline-keys.bin", folder);
        gfx_shader_record_at(keys);     // its own file is next to it
        vkpk_open(keys);
    }

    rt_log("vk_pipeline: %s; up to %u descriptors pushed; update templates %s; by command:%s%s%s%s%s%s%s; builds %s while the cache is saved",
           vk_caps.gpl ? "linked from parts first, whole ones follow (VK_EXT_graphics_pipeline_library)" : "whole ones only",
           may.most_pushed, call.fill ? "on" : "off", by_command.inputs ? " vertex input," : "", by_command.clamp ? " depth clamp," : "",
           by_command.polygon ? " polygon mode," : "", by_command.blends ? " blending," : "", by_command.blend ? " blend equations," : "",
           by_command.writes ? " write masks," : "", by_command.a2c ? " alpha to coverage," : "", may.hold_back ? "wait" : "go on");
    if (!device.last_vertex) rt_log("vk_pipeline: flat values come from the first vertex, not from the last as in NVN: the driver has no provokingVertexLast");
}

int vk_pipeline_ready(void) {
    if (is_ready) return 1;
    if (!vk_init()) return 0;
    plat_mutex_lock(&setup);
    if (!is_ready) set_up(vk_ctx()), plat_xchg32(&is_ready, 1);
    plat_mutex_unlock(&setup);
    return 1;
}

int vk_pipeline_set_indep(int on) {
    if (!vk_pipeline_ready()) return 0;
    int was = apart;
    apart = on && vk_caps.gpl;
    return was;
}

PFN_vkCmdPushDescriptorSetKHR vk_pipeline_push_fn(void) { return vk_pipeline_ready() ? call.push : NULL; }
PFN_vkCmdPushDescriptorSetWithTemplateKHR vk_pipeline_push_tpl_fn(void) { return vk_pipeline_ready() ? call.push_filled : NULL; }
PFN_vkUpdateDescriptorSetWithTemplate vk_pipeline_update_tpl_fn(void) { return vk_pipeline_ready() ? call.fill : NULL; }

// ---- for the draws and dispatches. A dispatch never goes without its pipeline: what it computes may be needed later.

void vk_pipeline_async_enable(void) {
    const char *now = cfg_get("TOTK_PIPE_SYNC");
    if (!now || !*now || !strcmp(now, "0")) later = 1;
}
int vk_pipeline_async_on(void) { return later; }

VkPipeline vk_pipeline_graphics_async(const VkPipeState *s, const GfxShader *key_fs, const VkPipeInfo **info, int *pending, uint32_t wait_ms) {
    if (info) *info = NULL;
    if (pending) *pending = 0;
    return s->vs && vk_pipeline_ready() ? vkps_graphics(s, key_fs, apart, later, wait_ms, info, pending) : VK_NULL_HANDLE;
}

VkPipeline vk_pipeline_graphics(const VkPipeState *s, const VkPipeInfo **info) {
    if (info) *info = NULL;
    return s->vs && vk_pipeline_ready() ? vkps_graphics(s, NULL, apart, 0, 0, info, NULL) : VK_NULL_HANDLE;
}

VkPipeline vk_pipeline_compute(const GfxShader *cs, const VkPipeInfo **info) {
    if (info) *info = NULL;
    return cs && vk_pipeline_ready() ? vkps_compute(cs, info) : VK_NULL_HANDLE;
}

// ---- ahead of them (vk_warm.h)

void vk_pipeline_prewarm(void) {
    const char *gpu = rt_config()->gpu;
    if (!later || (gpu && !strcmp(gpu, "null"))) return;
    lw_begin(LW_GPU);
    int ready = vk_pipeline_ready();
    lw_end(LW_GPU);
    if (!ready) return;
    if (cfg_bool("TOTK_PIPE_PREBUILD")) vkwm_known(apart);
    else rt_log("vk_pipeline: the pipelines of earlier runs are not built ahead (TOTK_PIPE_PREBUILD=0)");
    vkpk_forget();
    if (folder[0]) vkwm_start(folder);
}
void vk_pipeline_prewarm_guest(void) { vkwm_guest_runs(); }

// totk.exe --prepare-shaders (tools/prepare_shaders.py) and --warm-shaders. Neither runs a game. The first translates the
// shaders listed next to totk.exe; both then build what each shader needs once, so that the driver has it in the cache of
// its own, where a part that took 30-50 ms is found in 0.1 ms. AMD's driver keeps that cache by the path of the exe and
// throws old entries out, so the second is worth its few seconds after another folder was prepared.
static int prepare(const char *what, int translate) {
    if (!vk_pipeline_ready() || !folder[0]) return fprintf(stderr, "%s: no Vulkan device\n", what), 1;
    int failed = translate ? gfx_shader_prepare_seed(folder, (int)plat_cpu_usable(), vkwm_translators()) : 0;
    if (failed || vkwm_prepare(folder) || translate) return failed;
    return fprintf(stderr, "%s: no shaders in %s/shader-prepared.bin (tools/prepare_shaders.py writes it)\n", what, folder), 1;
}
int vk_pipeline_prepare_shaders(void) { return prepare("prepare-shaders", 1); }
int vk_pipeline_warm_shaders(void) { return prepare("warm-shaders", 0); }

// ---- the files, and the end

void vk_pipeline_stats(VkPipeStats *s) { vkps_counts(s); }

void vk_pipeline_save(void) {           // the game's process ends without vk_pipeline_shutdown, so also when the window closes
    if (is_ready) vkps_report(), vkpk_write(), vkpc_save();
    gfx_shader_record_flush(1);
}

static void keep_saved(void *unused) {  // a thread, as all of it waits for the disk
    (void)unused;
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    for (unsigned turn = 0;; turn++) {
        plat_sleep_ms(500);
        if (!is_ready) continue;
        VkPipeStats s;
        vkps_counts(&s);
        if (turn % 4 == 0) vkpk_write();
        gfx_shader_record_flush(0);
        vkpc_tick(plat_now_ms(), s.graphics + s.compute);
    }
}

void vk_pipeline_autosave(void) {
    static int32_t runs;
    if (is_ready && !plat_xchg32(&runs, 1) && !plat_thread_spawn(keep_saved, NULL, "pipe autosave", 0))
        rt_log("vk_pipeline: no thread for the saves: pipelines and shaders are saved at the end only");
}

void vk_pipeline_shutdown(void) {
    if (!is_ready) return;
    vkwm_stop();
    vkps_rest();
    vk_pipeline_save();
    plat_mutex_lock(&setup);
    vkDeviceWaitIdle(vk_ctx()->device);
    plat_xchg32(&is_ready, 0);
    vkps_close(), vkl_close(), vkpc_close();
    plat_mutex_unlock(&setup);
}
