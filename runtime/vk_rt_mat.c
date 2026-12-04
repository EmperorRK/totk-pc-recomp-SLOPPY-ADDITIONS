// Phase 10B Hardware Ray Tracing — Bindless Material Heap & Per-Draw Material Table.
//
// A Vulkan 1.2 bindless texture heap of RT_MAT_SLOTS COMBINED_IMAGE_SAMPLER slots (one immutable linear sampler), created
// with UPDATE_AFTER_BIND so a slot can be filled while descriptors are bound, and PARTIALLY_BOUND so an empty slot is
// never an error. A draw whose fragment shader can discard (OpKill / OpDemoteToHelperInvocation) registers its alpha
// texture here; the RT trace shader samples that slot at the barycentric UV of a ray hit to decide whether the hit is
// opaque (alpha cutout). The same space holds the per-draw RtDrawMeta table the trace shader indexes by triangle
// material id, and no other module owns a VkImageView from the game here in a way that could outlive it: a destroyed
// image's slots are pointed at the 1x1 dummy before the image's views are released (vk_exec_image_gone).
#include "vk_rt_mat.h"

#include <string.h>

#include "host.h"
#include "vk.h"

#define RT_MAT_MAP   8192u

typedef struct {
    uint64_t key;       // 0 empty
    VkImageView view;
    uint32_t slot;
} RtMatEnt;

static struct {
    int tried, ok, logged;
    VkSampler sampler;
    VkDescriptorSetLayout dsl;
    VkDescriptorPool pool;
    VkDescriptorSet set;
    VkImage dummy_img;
    VmaAllocation dummy_alloc;
    VkImageView dummy_view;
    int dummy_ready;

    RtMatEnt map[RT_MAT_MAP];
    uint32_t n_used;
    uint32_t used_slot[RT_MAT_SLOTS];   // slot -> index into map (UINT32_MAX empty)

    VkBuffer meta_buf;
    VmaAllocation meta_alloc;
    uint8_t *meta_ptr;
} M;

typedef char rt_mat_meta_size_check[(sizeof(RtDrawMeta) == 16u) ? 1 : -1];

static uint64_t view_key(VkImageView view) {
    uint64_t h = (uint64_t)(uintptr_t)view * 0x9E3779B97F4A7C15ull;
    h ^= h >> 29, h *= 0xBF58476D1CE4E5B9ull, h ^= h >> 32;
    return h ? h : 1;
}

static int make_dummy(VkCtx *c) {
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R8_UNORM, .extent = {1, 1, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &M.dummy_img, &M.dummy_alloc, NULL) != VK_SUCCESS) return 0;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = M.dummy_img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8_UNORM,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    return vkCreateImageView(c->device, &vi, NULL, &M.dummy_view) == VK_SUCCESS;
}

int vk_rt_mat_init(VkCtx *c) {
    if (!c) return 0;
    if (M.tried) return M.ok;
    M.tried = 1;
    memset(&M.map, 0, sizeof M.map);
    for (uint32_t i = 0; i < RT_MAT_SLOTS; i++) M.used_slot[i] = ~0u;

    // The layout's UPDATE_AFTER_BIND and PARTIALLY_BOUND bindings are only legal with Vulkan 1.2 descriptor indexing
    // features, and the heap needs maxPerStageDescriptorUpdateAfterBindSamplers >= 4096. vk_device.c fills its feature
    // chain from the driver and enables all of it, so these should be on wherever the ray-query device is; this check
    // turns a silent layout-creation failure into a log line naming the missing bit.
    VkPhysicalDeviceVulkan12Features f12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 f2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f12};
    VkPhysicalDeviceDescriptorIndexingProperties dip = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES};
    VkPhysicalDeviceProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &dip};
    vkGetPhysicalDeviceFeatures2(c->phys, &f2);
    vkGetPhysicalDeviceProperties2(c->phys, &p2);
    const char *miss = !f12.descriptorIndexing ? "descriptorIndexing"
                     : !f12.descriptorBindingPartiallyBound ? "descriptorBindingPartiallyBound"
                     : !f12.descriptorBindingSampledImageUpdateAfterBind ? "descriptorBindingSampledImageUpdateAfterBind"
                     : !f12.shaderSampledImageArrayNonUniformIndexing ? "shaderSampledImageArrayNonUniformIndexing"
                     : dip.maxPerStageDescriptorUpdateAfterBindSamplers < RT_MAT_SLOTS ? "maxPerStageDescriptorUpdateAfterBindSamplers"
                     : NULL;
    if (miss) {
        rt_log("vk_rt_mat: the device cannot host the %u-slot update-after-bind heap (%s); alpha cutout stays off",
               RT_MAT_SLOTS, miss);
        return 0;
    }

    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                              .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
                              .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
                              .maxLod = 0.0f};
    if (vkCreateSampler(c->device, &si, NULL, &M.sampler) != VK_SUCCESS) {
        rt_log("vk_rt_mat: sampler creation failed; alpha cutout stays off");
        return 0;
    }
    if (!make_dummy(c)) {
        rt_log("vk_rt_mat: 1x1 dummy image creation failed; alpha cutout stays off");
        return 0;
    }

    // One immutable sampler for every slot: the layout needs the whole array, all pointing at it.
    VkSampler *imm = malloc(RT_MAT_SLOTS * sizeof *imm);
    if (!imm) return 0;
    for (uint32_t i = 0; i < RT_MAT_SLOTS; i++) imm[i] = M.sampler;
    VkDescriptorSetLayoutBinding b[2] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, RT_MAT_SLOTS, VK_SHADER_STAGE_COMPUTE_BIT, imm},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorBindingFlags flags[2] = {VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
                                         VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT, 0};
    VkDescriptorSetLayoutBindingFlagsCreateInfo bf = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
        .bindingCount = 2, .pBindingFlags = flags};
    VkDescriptorSetLayoutCreateInfo dl = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .pNext = &bf,
                                          .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT,
                                          .bindingCount = 2, .pBindings = b};
    VkResult r = vkCreateDescriptorSetLayout(c->device, &dl, NULL, &M.dsl);
    free(imm);
    if (r != VK_SUCCESS) {
        rt_log("vk_rt_mat: descriptor set layout creation failed (%d); alpha cutout stays off", (int)r);
        return 0;
    }

    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, RT_MAT_SLOTS},
                                  {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
    VkDescriptorPoolCreateInfo dp = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                     .flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT,
                                     .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = ps};
    if (vkCreateDescriptorPool(c->device, &dp, NULL, &M.pool) != VK_SUCCESS) {
        rt_log("vk_rt_mat: descriptor pool creation failed; alpha cutout stays off");
        return 0;
    }
    VkDescriptorSetAllocateInfo da = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                      .descriptorPool = M.pool, .descriptorSetCount = 1, .pSetLayouts = &M.dsl};
    if (vkAllocateDescriptorSets(c->device, &da, &M.set) != VK_SUCCESS) {
        rt_log("vk_rt_mat: descriptor set allocation failed; alpha cutout stays off");
        return 0;
    }

    // Every slot starts on the 1x1 white dummy: an unregistered texture samples alpha 1.0 and keeps a hit opaque.
    VkDescriptorImageInfo *di = malloc(RT_MAT_SLOTS * sizeof *di);
    if (!di) return 0;
    for (uint32_t i = 0; i < RT_MAT_SLOTS; i++)
        di[i] = (VkDescriptorImageInfo){VK_NULL_HANDLE, M.dummy_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = M.set, .dstBinding = 0,
                              .descriptorCount = RT_MAT_SLOTS,
                              .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = di};
    vkUpdateDescriptorSets(c->device, 1, &w, 0, NULL);
    free(di);

    // Per-draw material table, host written per G-buffer draw and read by the trace pass.
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                             .size = (VkDeviceSize)RT_MAT_META_RING * RT_MAT_META_MAX * sizeof(RtDrawMeta),
                             .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VmaAllocationCreateInfo mai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                   .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                            VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info = {0};
    if (vmaCreateBuffer(c->vma, &bi, &mai, &M.meta_buf, &M.meta_alloc, &info) != VK_SUCCESS) return 0;
    M.meta_ptr = info.pMappedData;
    if (!M.meta_ptr) return 0;
    memset(M.meta_ptr, 0, (size_t)RT_MAT_META_RING * RT_MAT_META_MAX * sizeof(RtDrawMeta));
    {
        VkDescriptorBufferInfo dbi = {M.meta_buf, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = M.set, .dstBinding = 1,
                                  .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                  .pBufferInfo = &dbi};
        vkUpdateDescriptorSets(c->device, 1, &w, 0, NULL);
    }

    rt_log("vk_rt_mat: bindless material heap ready (%u COMBINED_IMAGE_SAMPLER slots, update-after-bind + partially bound) "
           "+ %u draw material records x %u frames", RT_MAT_SLOTS, RT_MAT_META_MAX, RT_MAT_META_RING);
    return M.ok = 1;
}

void vk_rt_mat_release(VkCtx *c) {
    if (!c || !M.tried) return;
    if (M.meta_buf) vmaDestroyBuffer(c->vma, M.meta_buf, M.meta_alloc);
    if (M.pool) vkDestroyDescriptorPool(c->device, M.pool, NULL);
    if (M.dsl) vkDestroyDescriptorSetLayout(c->device, M.dsl, NULL);
    if (M.dummy_view) vkDestroyImageView(c->device, M.dummy_view, NULL);
    if (M.dummy_img) vmaDestroyImage(c->vma, M.dummy_img, M.dummy_alloc);
    if (M.sampler) vkDestroySampler(c->device, M.sampler, NULL);
    memset(&M, 0, sizeof M);
}

VkDescriptorSetLayout vk_rt_mat_dsl(void) { return M.dsl; }
VkDescriptorSet vk_rt_mat_set(void) { return M.set; }
// The dummy starts in UNDEFINED; the first trace dispatch transitions and clears it to the layout every slot declares.
// Called from vk_hwrt_exec inside the frame's command buffer.
void vk_rt_mat_dummy_prime(VkCommandBuffer cb) {
    if (!M.ok || M.dummy_ready || !cb || !M.dummy_img) return;
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                              .srcAccessMask = 0, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                              .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                              .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                              .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                              .image = M.dummy_img,
                              .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    VkClearColorValue white;
    memset(&white, 0, sizeof white);
    white.float32[0] = 1.0f, white.float32[1] = 1.0f, white.float32[2] = 1.0f, white.float32[3] = 1.0f;
    VkImageSubresourceRange r = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cb, M.dummy_img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &white, 1, &r);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    M.dummy_ready = 1;
}

uint8_t *vk_rt_mat_meta_ptr(uint32_t ring) {
    if (!M.meta_ptr) return NULL;
    return M.meta_ptr + (size_t)(ring % RT_MAT_META_RING) * RT_MAT_META_MAX * sizeof(RtDrawMeta);
}

static void write_slot(VkCtx *c, uint32_t slot, VkImageView view) {
    VkDescriptorImageInfo di = {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = M.set, .dstBinding = 0,
                              .dstArrayElement = slot, .descriptorCount = 1,
                              .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &di};
    vkUpdateDescriptorSets(c->device, 1, &w, 0, NULL);
}

int vk_rt_mat_slot(VkImageView view) {
    if (!M.ok || !view) return -1;
    VkCtx *c = vk_ctx();
    if (!c) return -1;
    uint64_t key = view_key(view);
    uint32_t i = (uint32_t)key & (RT_MAT_MAP - 1);
    for (uint32_t n = 0; n < 32; n++, i = (i + 1) & (RT_MAT_MAP - 1)) {
        if (M.map[i].key == key && M.map[i].view == view) return (int)M.map[i].slot;
        if (!M.map[i].key) {
            if (M.n_used >= RT_MAT_SLOTS) return -1;
            uint32_t slot = 0;
            for (; slot < RT_MAT_SLOTS; slot++)
                if (M.used_slot[slot] == ~0u) break;
            if (slot >= RT_MAT_SLOTS) return -1;
            M.map[i] = (RtMatEnt){key, view, slot};
            M.used_slot[slot] = i;
            M.n_used++;
            write_slot(c, slot, view);
            return (int)slot;
        }
    }
    return -1;
}

// A view is about to be released (vk_exec_image_gone hands it to the deferred release): point its slot at the dummy, so
// no descriptor can outlive the view. Linear in the registered textures (a few hundred), not in the 4096 slots.
void vk_rt_mat_view_gone(VkImageView view) {
    if (!M.ok || !view) return;
    VkCtx *c = vk_ctx();
    if (!c) return;
    for (uint32_t s = 0; s < RT_MAT_SLOTS; s++) {
        uint32_t i = M.used_slot[s];
        if (i == ~0u || M.map[i].view != view) continue;
        write_slot(c, s, M.dummy_view);
        M.map[i] = (RtMatEnt){0, VK_NULL_HANDLE, 0};
        M.used_slot[s] = ~0u;
        M.n_used--;
    }
}

void vk_rt_mat_meta_flush(uint32_t ring) {
    if (!M.ok || !M.meta_ptr) return;
    VkCtx *c = vk_ctx();
    if (!c) return;
    ring %= RT_MAT_META_RING;
    vmaFlushAllocation(c->vma, M.meta_alloc, (VkDeviceSize)ring * RT_MAT_META_MAX * sizeof(RtDrawMeta),
                       (VkDeviceSize)RT_MAT_META_MAX * sizeof(RtDrawMeta));
}

uint32_t vk_rt_mat_used(void) { return M.n_used; }
