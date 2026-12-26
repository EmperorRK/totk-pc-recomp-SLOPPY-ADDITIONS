// Pipelines: made from the game's state and shaders, found again, kept for the next run. Included through vk.h.
#pragma once
#include "gfx.h"
#include "nvn_obj.h"
#include "vk_device.h"

// ---- the state of a draw, as the game set it
typedef struct VkPipeState {
    const GfxShader *vs, *fs;               // fs NULL: only depth
    int32_t color_fmt[8], depth_fmt;        // the targets: NVNformat, 0: none
    uint8_t samples;                        // 0 is 1
    uint8_t sample_shading;                 // every sample is shaded
    uint8_t feedback;                       // fs reads what the pass draws to, by VK_FEEDBACK_LAYOUT: 1 colour, 2 depth
    uint8_t prim;                           // NVN_DRAW_PRIMITIVE_*
    uint8_t prim_restart;                   // the highest index starts it over
    uint8_t depth_minus_w;                  // depth goes from -w to w (nvn_depth_minus_w)
    uint8_t depth_clamp, raster_discard;
    uint8_t y_flip;                         // viewports are upside down for us, so front faces are not
    blend_st blend[8];                      // each says which target it is for
    color_st color;
    chmask_st chmask;
    ms_st ms;
    poly_st poly;
    ds_st ds;
    uint32_t vattr[16];                     // va_st, by the vertex shader's location
    vs_st vstream[16];
} VkPipeState;
void vk_pipe_state_defaults(VkPipeState *s);    // everything but shaders and formats

// ---- the pipeline for it
enum { VK_PIPE_SUPPORT = GFX_RES_KINDS };       // a kind of binding more than shaders have: the support buffer
enum { VK_PIPE_ZERO_BINDING = 16 };             // where a vertex shader reads what the game gives no attribute for: 16 zeros there
#define VK_PIPE_ALL_BINDINGS 0x1ffffu           // with the 16 streams
typedef struct {
    uint16_t binding, count;
    uint8_t set;
    uint8_t kind;                               // GFX_RES_* or VK_PIPE_SUPPORT
    uint8_t stage;                              // GFX_STAGE_*, the first that has it
    VkShaderStageFlags stages;
    VkDescriptorType type;
    const GfxShaderRes *res;                    // what the shader says about it; NULL for the support buffer
} VkPipeBinding;
// Descriptors as templates read them: one after the other, each this large, and zero where a type needs less, so equal
// ones are equal bytes.
typedef union { VkDescriptorImageInfo image; VkDescriptorBufferInfo buffer; VkBufferView view; uint64_t w[3]; } VkDescSlot;
typedef struct {
    VkPipeline pipeline;                        // NULL: it can't be made
    VkPipelineLayout layout;
    VkPipelineBindPoint bind_point;
    // All in set 0, or, with pipeline libraries, the vertex shader's there and the fragment shader's in set 1.
    uint32_t n_sets, n_bindings;
    const VkPipeBinding *bindings;              // by set
    VkDescriptorSetLayout set_layout, set_layout1;
    int push, push1;                            // the set is pushed (one of them at most), not allocated
    VkDescriptorUpdateTemplate tpl[2];          // for all of the set's descriptors; NULL: write them one by one
    uint32_t vs_inputs;                         // locations the vertex shader reads
} VkPipeInfo;
// Made when first asked for, and good until vk_pipeline_shutdown. Any thread; info may be NULL.
VkPipeline vk_pipeline_graphics(const VkPipeState *s, const VkPipeInfo **info);
VkPipeline vk_pipeline_compute(const GfxShader *cs, const VkPipeInfo **info);
// For the replay: one that is not there yet is made on other threads, and after wait_ms the draw goes without (NULL, and
// *pending). Those made are noted for the next start, by key_fs if s->fs is one of ours in its place.
VkPipeline vk_pipeline_graphics_async(const VkPipeState *s, const GfxShader *key_fs, const VkPipeInfo **info, int *pending, uint32_t wait_ms);
void vk_pipeline_async_enable(void);            // from here on. Not if TOTK_PIPE_SYNC=1
int vk_pipeline_async_on(void);
// The start of the game: makes all those noted, on every core (TOTK_PIPE_PREBUILD). guest: the game has started already, so
// let it go first.
void vk_pipeline_prewarm(void);
void vk_pipeline_prewarm_guest(void);

int vk_pipeline_ready(void);                    // 0: there is no device
void vk_pipeline_save(void);                    // the driver's, to pipeline-cache.bin beside totk.exe
void vk_pipeline_autosave(void);                // now and then, on another thread
void vk_pipeline_shutdown(void);
typedef struct { uint64_t graphics, compute, failures, hits, layouts, push_layouts, async_built, pending_skips; } VkPipeStats;
void vk_pipeline_stats(VkPipeStats *s);
int vk_pipeline_selftest(void);                 // 0: passed (vk_pipecheck.c)
int vk_pipeline_set_indep(int on);              // for probes: two sets or one, from now on; returns what it was

// Entry points for descriptors, once there are pipelines. NULL for the templates' if there are none (TOTK_DESC_TEMPLATE).
PFN_vkCmdPushDescriptorSetKHR vk_pipeline_push_fn(void);
PFN_vkCmdPushDescriptorSetWithTemplateKHR vk_pipeline_push_tpl_fn(void);
PFN_vkUpdateDescriptorSetWithTemplate vk_pipeline_update_tpl_fn(void);

// ---- what is set while recording, after the pipeline was bound (vk_dynamic.c): all that the state says and is not in the
// pipeline. Viewports, scissors, the bias's values, blend constants, stencil references and masks, and vertex buffers are
// left to the caller. Returns the vertex bindings that are read, bit by bit.
uint32_t vk_pipeline_set_dynamic(VkCommandBuffer cb, const VkPipeState *s);
// Only what is new since the last call. valid 0: cb is new, or somebody else set something. *vi is kept with the state: NULL
// at first, then the caller's to free. *cmds: how many commands that was.
typedef struct VkVtxIn VkVtxIn;
uint32_t vk_pipeline_set_dynamic_delta(VkCommandBuffer cb, const VkPipeState *s, int valid, VkVtxIn **vi, uint32_t *cmds);
int vk_pipeline_vertex_input_dynamic(void);     // strides are among it; else give them with the vertex buffers

// ---- the game's words in Vulkan's (vk_fixedfn.c)
void vk_pipeline_answers(const VkPipeState *s, GfxShaderAnswers *vs, GfxShaderAnswers *fs);     // types of attributes and targets, for the translator; NULL: not asked
int vk_pipeline_tex_type(int nvn_target);                           // GFX_TEX_*
VkFormat vk_vertex_format(int nvn_format, int *type);               // one the GPU has; GFX_TYPE_*
VkPrimitiveTopology vk_pipeline_topology(int nvn_prim);             // quads and line loops have to be made into triangles and strips
uint32_t vk_pipeline_target_wmask(const VkPipeState *s, int i);
// The masks of light volumes are drawn with a small bias, so that what lies in the same plane is on one side: -1 nearer, 1
// farther; 0: this is no such draw.
int vk_pipeline_volume_bias(const VkPipeState *s);
#define VOLUME_BIAS_UNITS 16.0f
#define VOLUME_BIAS_SLOPE 1.0f
