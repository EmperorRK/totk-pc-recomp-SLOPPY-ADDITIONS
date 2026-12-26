// The world light probes of the ray-traced bounce light. See vk_rt_probes.c; the shaders' side is
// runtime/shaders/hwrt_probe.glsl.
#pragma once
#include <stdint.h>

#include "vk.h"
#include "vk_frame.h"
#include "vk_rec.h"

#ifdef __cplusplus
extern "C" {
#endif

// Where the probes' share of the trace's counters lies (hwrt_probe_trace.comp RtStats): eight values of four bytes
// after the trace's own
#define RT_PROBE_STATS_OFF   80u
#define RT_PROBE_STATS_BYTES 32u

// What a frame's update takes from the trace that ran before it (vk_hwrt.c trace_frame)
typedef struct {
    PFN_vkCmdPushDescriptorSetKHR push;
    VkSampler lin, nearest;
    VkBuffer uv_buf, meta_buf, stats_buf;   // the frame's per-vertex and per-triangle data and the trace's counters
    VkDeviceSize uv_bytes, meta_bytes, stats_bytes;
    VkImageView depth;            // the game's linear depth, full size
    VkImageView albedo;           // the G-buffer's albedo, or none: the colour cache then learns nothing this frame
    VkImageView classes;          // the G-buffer's object classes, or none
    uint32_t full_w, full_h;      // the size of those three
    VkImageView shadow;           // the game's four shadow cascades as a depth array, or none
    float rec_base;               // where the frame's per-draw material records start
    int cover_casts, has_cells, cutout;
    // The probes stand in for the game's ambient light (rt_ambient): they keep the sky's light too, and the light of
    // lamps and fires bounces. The rest is read with it set only.
    int ambient;
    VkImageView env, env_amb;     // levels 2 and 3 of the game's environment cube, or none: the sky's light then stays as it was
    float env_scale;              // the game's factor on the cube (VkFrame.env_scale)
    VkImageView lamps;            // the game's lamp light image, quarter size, or none
    VkImageView added;            // the light its light volumes added after that, half size (hwrt_added.comp), or none
    int lights;                   // the player's placed lights: how many, xyz relative to the camera with the reach
    float lpos[4][4], lcol[4][4]; // (m) in w; the light with 1 in w when it casts shadows
    const uint32_t *prev_stats;   // the probes' counters of the frame before (RT_PROBE_STATS_BYTES), or NULL
} VkRtProbeIn;

// What the pass that adds the bounced light to the picture binds (hwrt_skylight.frag)
typedef struct {
    VkBuffer ubo;
    VkDeviceSize ubo_off, ubo_bytes;
    VkImageView irr, dist, state;
    VkImageView vox;   // the colour cache (3D), for the test view that shows what it holds
} VkRtProbeOut;

// Records the frame's probe update into cb: every probe shoots its rays into the TLAS the trace built and takes the
// result in. 0 when the probes cannot be made or the frame has no usable camera; out then holds nothing.
int vk_rt_probes_update(VkCtx *c, VkCommandBuffer cb, const VkFrame *fr, const VkRtProbeIn *in, VkRtProbeOut *out);
// One line about what the probes' rays found, for the log (buf gets "" before the first update)
void vk_rt_probes_describe(char *buf, int n);
void vk_rt_probes_release(VkCtx *c);

#ifdef __cplusplus
}
#endif
