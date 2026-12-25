// A Vulkan for tests of our own passes: things are made and destroyed on paper, any of them can fail to be made, and
// commands are noted as lines of text. Included once by a test, after its CHECK; the test defines `ctx`.
#pragma once
#include <vulkan/vulkan.h>

enum { FAKE_MOST = 4096 };
static struct { char kind; int there; uint64_t a, b, c, d; } fake[FAKE_MOST];   // by handle; kind: Set layout, pipeline Layout, Module, Pipeline, sAmpler, View, Image, Buffer, Query
static int fake_n = 1, fake_fail, fake_step, fake_live, fake_no_push, fake_idles, queue_locked;
static char noted[1 << 18];
static size_t noted_n;
static void note(const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (noted_n > sizeof noted - 4096) noted_n = 0;
    noted_n += (size_t)vsnprintf(noted + noted_n, 2048, f, a);
    va_end(a);
}
static uint64_t fake_new(char kind, uint64_t a, uint64_t b) {   // 0: this one fails
    if (++fake_step == fake_fail) return 0;
    CHECK(fake_n < FAKE_MOST, "too many things");
    fake[fake_n].kind = kind, fake[fake_n].there = 1, fake[fake_n].a = a, fake[fake_n].b = b, fake_live++;
    return (uint64_t)fake_n++;
}
static uint64_t fake_id(const void *h, char kind) { const uint64_t i = (uintptr_t)h; CHECK(i && i < FAKE_MOST && fake[i].there && fake[i].kind == kind, "handle %#llx is no %c", (unsigned long long)i, kind); return i; }
static void fake_drop(const void *h, char kind) { fake[fake_id(h, kind)].there = 0, fake_live--; }

#define FAKE_BAD ((uintptr_t)0xBAD0BAD)   // what a failure may leave in the handle
#define FAKE_MAKE(name, Info, Handle, kind, a, b) VKAPI_ATTR VkResult VKAPI_CALL name(VkDevice dev, const Info *i, const VkAllocationCallbacks *cb, Handle *o) { \
    (void)cb; CHECK(dev == ctx.device, "device"); const uint64_t h = fake_new(kind, (uint64_t)(a), (uint64_t)(b)); *o = (Handle)(h ? (uintptr_t)h : FAKE_BAD); return h ? VK_SUCCESS : VK_ERROR_OUT_OF_DEVICE_MEMORY; }
#define FAKE_DROP(name, Handle, kind) VKAPI_ATTR void VKAPI_CALL name(VkDevice dev, Handle h, const VkAllocationCallbacks *cb) { (void)cb; CHECK(dev == ctx.device, "device"); fake_drop(h, kind); }
static uint64_t fake_bindings(const VkDescriptorSetLayoutCreateInfo *i) {   // 4 bits for each type
    uint64_t v = 0;
    CHECK(i->flags == VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, "not for pushed descriptors");
    for (uint32_t k = 0; k < i->bindingCount; k++) CHECK(i->pBindings[k].binding == k && i->pBindings[k].descriptorCount == 1, "binding"), v |= (uint64_t)(i->pBindings[k].descriptorType + 1) << 4 * k;
    return v;
}
FAKE_MAKE(vkCreateDescriptorSetLayout, VkDescriptorSetLayoutCreateInfo, VkDescriptorSetLayout, 'S', fake_bindings(i), i->pBindings[0].stageFlags) FAKE_DROP(vkDestroyDescriptorSetLayout, VkDescriptorSetLayout, 'S')
FAKE_MAKE(vkCreatePipelineLayout, VkPipelineLayoutCreateInfo, VkPipelineLayout, 'L', fake[fake_id(i->pSetLayouts[0], 'S')].a, i->pPushConstantRanges[0].size) FAKE_DROP(vkDestroyPipelineLayout, VkPipelineLayout, 'L')
FAKE_MAKE(vkCreateShaderModule, VkShaderModuleCreateInfo, VkShaderModule, 'M', i->codeSize, 0) FAKE_DROP(vkDestroyShaderModule, VkShaderModule, 'M')
FAKE_MAKE(vkCreateSampler, VkSamplerCreateInfo, VkSampler, 'A', i->magFilter * 16 + i->addressModeU + (i->minFilter != i->magFilter || i->addressModeV != i->addressModeU || i->maxLod != 0) * 256, 0) FAKE_DROP(vkDestroySampler, VkSampler, 'A')
FAKE_MAKE(vkCreateImageView, VkImageViewCreateInfo, VkImageView, 'V', (uintptr_t)i->image, i->format * 16 + i->components.a) FAKE_DROP(vkDestroyImageView, VkImageView, 'V')
VKAPI_ATTR VkResult VKAPI_CALL vkCreateComputePipelines(VkDevice dev, VkPipelineCache pc, uint32_t n, const VkComputePipelineCreateInfo *i, const VkAllocationCallbacks *cb, VkPipeline *o) {
    (void)pc, (void)cb;
    CHECK(dev == ctx.device && n == 1 && i->stage.stage == VK_SHADER_STAGE_COMPUTE_BIT && !strcmp(i->stage.pName, "main"), "pipeline");
    const uint64_t h = fake_new('P', fake[fake_id(i->stage.module, 'M')].a, fake[fake_id(i->layout, 'L')].a);
    *o = (VkPipeline)(uintptr_t)h;
    return h ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY;
}
FAKE_DROP(vkDestroyPipeline, VkPipeline, 'P')
VkResult vmaCreateImage(VmaAllocator v, const VkImageCreateInfo *i, const VmaAllocationCreateInfo *ai, VkImage *o, VmaAllocation *m, VmaAllocationInfo *info) {
    (void)v, (void)ai, (void)info;
    const uint64_t h = fake_new('I', (uint64_t)i->extent.width << 32 | i->extent.height, (uint64_t)i->format << 32 | i->usage);
    *o = (VkImage)(h ? (uintptr_t)h : FAKE_BAD), *m = (VmaAllocation)(uintptr_t)(h + FAKE_MOST);
    return h ? VK_SUCCESS : VK_ERROR_OUT_OF_DEVICE_MEMORY;
}
void vmaDestroyImage(VmaAllocator v, VkImage i, VmaAllocation m) { (void)v; CHECK((uintptr_t)m == (uintptr_t)i + FAKE_MOST, "another image's memory"); fake_drop(i, 'I'); }
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice dev, const char *n) { (void)dev; return fake_no_push && !strcmp(n, "vkCmdPushDescriptorSetKHR") ? NULL : (PFN_vkVoidFunction)(uintptr_t)1; }
void vk_queue_lock(void) { CHECK(!queue_locked++, "the queues' lock again"); }
void vk_queue_unlock(void) { CHECK(!--queue_locked, "the queues' lock"); }
VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice dev) { (void)dev; CHECK(queue_locked, "waited without the queues' lock"); fake_idles++; return VK_SUCCESS; }

// ---- commands. A handle is noted by what it is, so two files that make things in another order give the same lines.
static const char *fake_name(const void *h) {   // of an image: the test's own by number, ours by size and format
    static char s[4][64];
    static int k;
    char *o = s[k++ & 3];
    const uint64_t i = (uintptr_t)h;
    if (i >= FAKE_MOST) sprintf(o, "game%llu", (unsigned long long)(i - FAKE_MOST));
    else sprintf(o, "own%llux%llu/%llu", (unsigned long long)(fake[fake_id(h, 'I')].a >> 32), (unsigned long long)(fake[i].a & 0xFFFFFFFF), (unsigned long long)(fake[i].b >> 32));
    return o;
}
static uint64_t bound_code, bound_args;
VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer cb, VkPipelineBindPoint p, VkPipeline o) { (void)cb; const uint64_t i = fake_id(o, 'P'); bound_code = fake[i].a, bound_args = fake[i].b; note("bind %d shader %llu\n", p, (unsigned long long)bound_code); }
void rec_push(PFN_vkCmdPushDescriptorSetKHR fn, VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t s, uint32_t n, const VkWriteDescriptorSet *w) {
    (void)cb, (void)bp;
    CHECK(fn && !s && fake[fake_id(l, 'L')].a == bound_args, "arguments of another layout");
    for (uint32_t i = 0; i < n; i++) {
        CHECK(w[i].dstBinding < 16 && (fake[fake_id(l, 'L')].a >> 4 * w[i].dstBinding & 15) == (uint64_t)w[i].descriptorType + 1 && w[i].descriptorCount == 1, "argument %u is another type", i);
        if (w[i].descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) { const VkDescriptorBufferInfo *b = w[i].pBufferInfo; note("arg %u buffer %d %llu+%llu\n", w[i].dstBinding, (int)(uintptr_t)b->buffer, (unsigned long long)b->offset, (unsigned long long)b->range); continue; }
        const VkDescriptorImageInfo *m = w[i].pImageInfo;
        const uint64_t v = fake_id(m->imageView, 'V');
        const int sampled = w[i].descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        note("arg %u %s view %llu layout %d sampler %llu\n", w[i].dstBinding, fake_name((void *)(uintptr_t)fake[v].a), (unsigned long long)fake[v].b, m->imageLayout, sampled ? (unsigned long long)fake[fake_id(m->sampler, 'A')].a : 0ull);
    }
}
static uint32_t pushed[64];
VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer cb, VkPipelineLayout l, VkShaderStageFlags st, uint32_t at, uint32_t n, const void *v) {
    (void)cb, (void)st;
    CHECK(!at && n <= fake[fake_id(l, 'L')].b && n <= sizeof pushed, "%u bytes of parameters", n);
    memcpy(pushed, v, n);
    for (uint32_t i = 0; i < n / 4; i++) note(" %x", pushed[i]);
    note("\n");
}
static void fake_dispatched(uint32_t x, uint32_t y, uint32_t z);   // the test's
VKAPI_ATTR void VKAPI_CALL vkCmdDispatch(VkCommandBuffer cb, uint32_t x, uint32_t y, uint32_t z) { (void)cb; note("dispatch %u %u %u\n", x, y, z); fake_dispatched(x, y, z); }
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) {
    (void)cb;
    for (uint32_t i = 0; i < d->memoryBarrierCount; i++) { const VkMemoryBarrier2 *b = &d->pMemoryBarriers[i]; note("barrier %llx/%llx to %llx/%llx\n", (unsigned long long)b->srcStageMask, (unsigned long long)b->srcAccessMask, (unsigned long long)b->dstStageMask, (unsigned long long)b->dstAccessMask); }
    for (uint32_t i = 0; i < d->imageMemoryBarrierCount; i++) {
        const VkImageMemoryBarrier2 *b = &d->pImageMemoryBarriers[i];
        CHECK(b->srcQueueFamilyIndex == b->dstQueueFamilyIndex && b->subresourceRange.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT && b->subresourceRange.levelCount && b->subresourceRange.layerCount, "image barrier");
        note("barrier %s layout %d to %d, %llx/%llx to %llx/%llx\n", fake_name(b->image), b->oldLayout, b->newLayout, (unsigned long long)b->srcStageMask, (unsigned long long)b->srcAccessMask, (unsigned long long)b->dstStageMask, (unsigned long long)b->dstAccessMask);
    }
}
