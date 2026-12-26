// The Vulkan device: what was opened, what it can do, and what is asked when it is lost. Included through vk.h.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnullability-completeness"
#include "vk_mem_alloc.h"
#pragma clang diagnostic pop

// How a draw reads a target that an earlier draw of the same pass wrote (feedback; TOTK_FEEDBACK):
enum {
    VK_FEEDBACK_OFF,        // in GENERAL, with nothing in between (0)
    VK_FEEDBACK_RESTART,    // the pass ends, and goes on behind a full barrier (restart, or the GPU can't do the next)
    VK_FEEDBACK_LAYOUT      // a barrier inside the pass: VK_EXT_attachment_feedback_loop_layout and dynamicRenderingLocalRead
};

// The device must have Vulkan 1.3, swapchains, push descriptors, VK_EXT_depth_clip_control and the features that vk_device.c
// asks for. has_*: it has this too, and it is on.
typedef struct VkCtx {
    VkInstance instance;
    VkPhysicalDevice phys;
    int device_index;                   // which of the instance's
    VkDevice device;
    VkPhysicalDeviceProperties props;
    VkPhysicalDeviceMemoryProperties mem_props;

    VkQueue gfx_queue, xfer_queue;      // draws, compute and presents; copies alone
    uint32_t gfx_family, xfer_family;
    int xfer_shared;                    // there is no queue for copies: xfer_queue is gfx_queue, under the same lock
    VkSemaphore timeline;               // counts the submissions (vk_sync.h)

    VmaAllocator vma;
    VkDeviceSize vma_block;             // the size of its blocks (TOTK_VMA_BLOCK_MIB)

    int validation;                     // TOTK_VK_VALIDATION=1 and the layer is there
    volatile int32_t validation_errors; // what it found
    VkDebugUtilsMessengerEXT messenger;

    int feedback;                       // VK_FEEDBACK_*
    // state that is set while recording instead of made into a pipeline
    int has_eds, has_eds2, has_eds3, has_vertex_input_dynamic_state;
    // what the game's draws use
    int has_custom_border_color, has_conditional_rendering, has_transform_feedback, has_provoking_vertex, has_astc_ldr;
    int has_robustness2, has_buffer_device_address, has_fragment_shader_interlock;
    // memory. Without the first, the game's pools have a copy the GPU uses (vk_shadow.c), as under Wine
    int has_external_memory_host, has_memory_budget;
    uint32_t min_imported_host_alignment;
    // looking into it: a lost device, the pass it was in (AMD, NVIDIA), and its clock beside ours
    int has_device_fault, has_buffer_marker, has_nv_checkpoints, has_calibrated;
    int has_host_query_reset;           // queries are reset by the CPU
    // the window
    int has_surface_caps2, has_fs_exclusive, has_hdr_metadata, has_nv_reflex, has_amd_antilag;
    // MSAA
    int has_sample_shading;
    int has_depth_resolve_min;          // a D32F resolve can take the smallest sample
    uint32_t msaa_mask;                 // sample counts that colour and depth both have
    // ray tracing
    int has_accel_struct, has_ray_query;
    uint32_t rt_scratch_align;
    PFN_vkCreateAccelerationStructureKHR vkCreateAccelerationStructureKHR;
    PFN_vkDestroyAccelerationStructureKHR vkDestroyAccelerationStructureKHR;
    PFN_vkGetAccelerationStructureBuildSizesKHR vkGetAccelerationStructureBuildSizesKHR;
    PFN_vkGetAccelerationStructureDeviceAddressKHR vkGetAccelerationStructureDeviceAddressKHR;
    PFN_vkCmdBuildAccelerationStructuresKHR vkCmdBuildAccelerationStructuresKHR;
} VkCtx;

VkCtx *vk_ctx(void);            // NULL: vk_init was not called, failed, or vk_shutdown was
int vk_init(void);              // 1: there is a device (again, at a second call); 0: the log says why not
void vk_shutdown(void);
int vk_selftest(void);          // 0: passed
long vk_validation_errors_total(void);                      // of every device so far
void vk_validation_summary(char out[64], long errors);      // the words for so many; none counts only if the layer listened

// ---- what differs between makers and drivers (vk_caps.c)
typedef struct {
    int amd, amd_prop, amd_sc;          // an AMD GPU; with AMD's own driver; with its branch for RDNA 1 and 2
    int mesa, anv_discrete;             // RADV, ANV or NVK; ANV on an Arc card
    int intel_igpu_win;                 // Intel's Windows driver on a GPU inside the CPU
    int float64;                        // shaders may use doubles; 0: they are translated to do without
    int demote;                         // and OpDemoteToHelperInvocation
    int gpl;                            // pipelines are linked from libraries (TOTK_GPL)
    int null_attach;                    // an empty colour slot gets a small image of our own (TOTK_NULL_ATTACH, vk_standin.c)
    uint32_t sbuf_align;                // storage buffers must start at a multiple of this and are bound from below; 0: they need not
    uint32_t sg_size;                   // sg_pin_stages are compiled for subgroups of this size
    VkShaderStageFlags sg_pin_stages;
} VkCaps;
extern VkCaps vk_caps;
// In this order: which driver it is; the features to ask for; whether to ask for pipeline libraries; and, with the
// device there, everything else.
void vk_caps_driver(VkPhysicalDevice phys);
void vk_caps_features(VkPhysicalDeviceFeatures *wanted);
int vk_caps_gpl(const VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT *features,
                const VkPhysicalDeviceGraphicsPipelineLibraryPropertiesEXT *properties);
void vk_caps_init(VkCtx *c);

// ---- the window system's say in it (gfx_window_win.c, gfx_window_sdl.c)
int gfx_window_vk_extensions(const char **out, int max);    // the instance extensions it needs; how many
int gfx_window_vk_presentable(VkInstance instance, VkPhysicalDevice phys, uint32_t family);

// ---- a lost device
// With the result of a submit, present or wait that failed, before the game stops. For VK_ERROR_DEVICE_LOST the first call
// logs all there is to know: the marks below, what the driver says, and what was under way.
void vk_device_fault_report(VkResult r);
void vk_present_fault_log(void);        // the parts of that report. They take no locks
void vk_sync_stall_log(void);
void vk_mem_fault_log(void);

// RenderDoc (rdoc.c, TOTK_RDOC)
void rdoc_init(void);                   // before the instance
int rdoc_active(void);
void rdoc_after_present(uint64_t frame);
