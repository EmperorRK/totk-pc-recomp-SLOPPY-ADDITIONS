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
// What the GPU may be doing with each image. An image is used only in the layout it is in, and only once a barrier
// has made what happened before it finished and seen; a barrier waits for everything done since the one before it.
static struct { VkImageLayout layout; VkPipelineStageFlags2 used, ready; VkAccessFlags2 wrote, sees; } fake_img[2 * FAKE_MOST];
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
#define FAKE_DROP(name, Handle, kind) VKAPI_ATTR void VKAPI_CALL name(VkDevice dev, Handle h, const VkAllocationCallbacks *cb) { (void)cb; CHECK(dev == ctx.device, "device"); if (h) fake_drop(h, kind); }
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
    *o = (VkImage)(h ? (uintptr_t)h : FAKE_BAD);
    if (h) memset(&fake_img[h], 0, sizeof *fake_img);
    *m = (VmaAllocation)(uintptr_t)(h + FAKE_MOST);
    return h ? VK_SUCCESS : VK_ERROR_OUT_OF_DEVICE_MEMORY;
}
void vmaDestroyImage(VmaAllocator v, VkImage i, VmaAllocation m) { (void)v; CHECK((uintptr_t)m == (uintptr_t)i + FAKE_MOST, "another image's memory"); fake_drop(i, 'I'); }
static PFN_vkVoidFunction fake_command;   // what the next question for a command gives; null: something
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice dev, const char *n) { (void)dev; return fake_command ? fake_command : fake_no_push && !strcmp(n, "vkCmdPushDescriptorSetKHR") ? NULL : (PFN_vkVoidFunction)(uintptr_t)1; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateGraphicsPipelines(VkDevice dev, VkPipelineCache pc, uint32_t n, const VkGraphicsPipelineCreateInfo *i, const VkAllocationCallbacks *cb, VkPipeline *o) {
    (void)pc, (void)cb;
    const VkPipelineRenderingCreateInfo *r = i->pNext;
    const VkPipelineColorBlendAttachmentState *b = i->pColorBlendState->pAttachments;
    CHECK(dev == ctx.device && n == 1 && i->stageCount == 2 && r->colorAttachmentCount == 1 && i->pColorBlendState->attachmentCount == 1, "pipeline");
    CHECK(i->pStages[0].stage == VK_SHADER_STAGE_VERTEX_BIT && i->pStages[1].stage == VK_SHADER_STAGE_FRAGMENT_BIT && !strcmp(i->pStages[0].pName, "main") && !strcmp(i->pStages[1].pName, "main"), "stages");
    CHECK(i->pDynamicState->dynamicStateCount == 2 && i->pDynamicState->pDynamicStates[0] == VK_DYNAMIC_STATE_VIEWPORT && i->pDynamicState->pDynamicStates[1] == VK_DYNAMIC_STATE_SCISSOR, "dynamic state");
    CHECK(i->pViewportState->viewportCount == 1 && i->pViewportState->scissorCount == 1 && i->pRasterizationState->lineWidth == 1 && !i->pRasterizationState->cullMode && i->pMultisampleState->rasterizationSamples == 1 && i->pInputAssemblyState->topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, "fixed state");
    const uint64_t h = fake_new('P', fake[fake_id(i->pStages[0].module, 'M')].a << 32 | fake[fake_id(i->pStages[1].module, 'M')].a, fake[fake_id(i->layout, 'L')].a);
    fake[h].c = (uint64_t)r->pColorAttachmentFormats[0];
    if (h) note("graphics pipeline for %d blend %d %d %d %d %d %d %d %x\n", r->pColorAttachmentFormats[0], b->blendEnable, b->srcColorBlendFactor, b->dstColorBlendFactor, b->colorBlendOp, b->srcAlphaBlendFactor, b->dstAlphaBlendFactor, b->alphaBlendOp, b->colorWriteMask);
    *o = (VkPipeline)(uintptr_t)h;
    return h ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY;
}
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
static int fake_covers(VkPipelineStageFlags2 has, VkPipelineStageFlags2 needs) { return has & VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT || !(needs & ~has); }
static int fake_allows(VkAccessFlags2 has, VkAccessFlags2 needs) {
    const VkAccessFlags2 writes = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    return !(needs & writes & (has & VK_ACCESS_2_MEMORY_WRITE_BIT ? 0 : ~has)) && !(needs & ~writes & (has & VK_ACCESS_2_MEMORY_READ_BIT ? 0 : ~has));
}
static void fake_use(VkImage h, VkImageLayout l, VkPipelineStageFlags2 at, VkAccessFlags2 does, int writes) {
    const uintptr_t i = (uintptr_t)h;
    CHECK(i < 2 * FAKE_MOST && fake_img[i].layout == l, "image %d is used in layout %d, not %d", (int)i, l, fake_img[i].layout);
    CHECK(fake_covers(fake_img[i].ready, at) && fake_allows(fake_img[i].sees, does), "image %d is used at %llx for %llx, a barrier allows %llx, %llx", (int)i, (unsigned long long)at, (unsigned long long)does, (unsigned long long)fake_img[i].ready, (unsigned long long)fake_img[i].sees);
    fake_img[i].used |= at;
    if (writes) fake_img[i].wrote = does, fake_img[i].ready = 0, fake_img[i].sees = 0;
}
static void fake_barrier(const VkImageMemoryBarrier2 *b) {
    const uintptr_t i = (uintptr_t)b->image;
    CHECK(b->oldLayout == VK_IMAGE_LAYOUT_UNDEFINED || b->oldLayout == fake_img[i].layout, "image %d leaves layout %d but is in %d", (int)i, b->oldLayout, fake_img[i].layout);
    CHECK(fake_covers(b->srcStageMask, fake_img[i].used), "a barrier waits for %llx, image %d is used at %llx", (unsigned long long)b->srcStageMask, (int)i, (unsigned long long)fake_img[i].used);
    CHECK(b->oldLayout == VK_IMAGE_LAYOUT_UNDEFINED || fake_allows(b->srcAccessMask, fake_img[i].wrote), "a barrier passes on %llx, image %d was written with %llx", (unsigned long long)b->srcAccessMask, (int)i, (unsigned long long)fake_img[i].wrote);
    fake_img[i].layout = b->newLayout, fake_img[i].used = 0, fake_img[i].wrote = 0, fake_img[i].ready = b->dstStageMask, fake_img[i].sees = b->dstAccessMask;
}
static __attribute__((unused)) VkImage fake_game(int n, VkImageLayout l) {   // the game's image n, just drawn into by the game: whoever used it before must be done
    const int i = FAKE_MOST + n;
    CHECK(!fake_img[i].used, "nothing waits for the use of the game's image %d", n);
    fake_img[i].layout = l, fake_img[i].used = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, fake_img[i].wrote = VK_ACCESS_2_MEMORY_WRITE_BIT, fake_img[i].ready = 0, fake_img[i].sees = 0;
    return (VkImage)(uintptr_t)i;
}
static struct { VkImage img; VkImageLayout layout; int read; } fake_arg[16];
static uint32_t fake_args;
static VkImage fake_out, fake_from;   // what a shader wrote last, and what was blitted last
static void fake_run(VkPipelineStageFlags2 at) {   // what a dispatch or draw does to its arguments
    for (uint32_t i = 0; i < fake_args; i++)
        if (fake_arg[i].img && !fake_arg[i].read) fake_out = fake_arg[i].img;
    for (uint32_t i = 0; i < fake_args; i++)
        if (fake_arg[i].img) fake_use(fake_arg[i].img, fake_arg[i].layout, at, fake_arg[i].read ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, !fake_arg[i].read);
}
static VkImage fake_drawn;   // between the beginning and the end of rendering, what is drawn into
static int fake_rendering, fake_onto_format;
static uint64_t fake_bound;
static uint64_t bound_code, bound_args;
VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer cb, VkPipelineBindPoint p, VkPipeline o) { (void)cb; const uint64_t i = fake_id(o, 'P'); bound_code = fake[i].a, bound_args = fake[i].b, fake_bound = i, fake_args = 0; note("bind %d shader %llu\n", p, (unsigned long long)bound_code); }
void rec_push(PFN_vkCmdPushDescriptorSetKHR fn, VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t s, uint32_t n, const VkWriteDescriptorSet *w) {
    (void)cb, (void)bp;
    CHECK(fn && !s && fake[fake_id(l, 'L')].a == bound_args, "arguments of another layout");
    for (uint32_t i = 0; i < n; i++) {
        CHECK(w[i].dstBinding < 16 && (fake[fake_id(l, 'L')].a >> 4 * w[i].dstBinding & 15) == (uint64_t)w[i].descriptorType + 1 && w[i].descriptorCount == 1, "argument %u is another type", i);
        if (w[i].descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) { const VkDescriptorBufferInfo *b = w[i].pBufferInfo; fake_arg[i].img = VK_NULL_HANDLE, fake_args = i + 1; note("arg %u buffer %d %llu+%llu\n", w[i].dstBinding, (int)(uintptr_t)b->buffer, (unsigned long long)b->offset, (unsigned long long)b->range); continue; }
        const VkDescriptorImageInfo *m = w[i].pImageInfo;
        const uint64_t v = fake_id(m->imageView, 'V');
        const int sampled = w[i].descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        fake_arg[i].img = (VkImage)(uintptr_t)fake[v].a, fake_arg[i].layout = m->imageLayout, fake_arg[i].read = sampled, fake_args = i + 1;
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
VKAPI_ATTR void VKAPI_CALL vkCmdDispatch(VkCommandBuffer cb, uint32_t x, uint32_t y, uint32_t z) { (void)cb; note("dispatch %u %u %u\n", x, y, z); fake_run(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT); fake_dispatched(x, y, z); }
VKAPI_ATTR void VKAPI_CALL vkCmdBeginRendering(VkCommandBuffer cb, const VkRenderingInfo *r) {
    (void)cb;
    const VkRenderingAttachmentInfo *a = r->pColorAttachments;
    const uint64_t v = fake_id(a->imageView, 'V');
    CHECK(!fake_rendering++ && r->colorAttachmentCount == 1 && r->layerCount == 1, "rendering");
    fake_drawn = (VkImage)(uintptr_t)fake[v].a, fake_onto_format = (int)(fake[v].b / 16);
    fake_use(fake_drawn, a->imageLayout, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, 1);
    note("render onto %s load %d store %d area %d %d %u %u\n", fake_name(fake_drawn), a->loadOp, a->storeOp, r->renderArea.offset.x, r->renderArea.offset.y, r->renderArea.extent.width, r->renderArea.extent.height);
}
VKAPI_ATTR void VKAPI_CALL vkCmdEndRendering(VkCommandBuffer cb) { (void)cb; CHECK(!--fake_rendering, "the end of no rendering"); note("rendered\n"); }
VKAPI_ATTR void VKAPI_CALL vkCmdSetViewport(VkCommandBuffer cb, uint32_t f, uint32_t n, const VkViewport *v) { (void)cb; CHECK(!f && n == 1, "viewport"); note("viewport %g %g %g %g %g %g\n", v->x, v->y, v->width, v->height, v->minDepth, v->maxDepth); }
VKAPI_ATTR void VKAPI_CALL vkCmdSetScissor(VkCommandBuffer cb, uint32_t f, uint32_t n, const VkRect2D *v) { (void)cb; CHECK(!f && n == 1, "scissor"); note("scissor %d %d %u %u\n", v->offset.x, v->offset.y, v->extent.width, v->extent.height); }
VKAPI_ATTR void VKAPI_CALL vkCmdDraw(VkCommandBuffer cb, uint32_t n, uint32_t k, uint32_t f, uint32_t g) {
    (void)cb;
    CHECK(fake_rendering && fake[fake_bound].c == (uint64_t)fake_onto_format, "a pipeline for format %d draws into %d", (int)fake[fake_bound].c, fake_onto_format);
    note("draw %u %u %u %u\n", n, k, f, g);
    fake_run(VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT);
}
VKAPI_ATTR void VKAPI_CALL vkCmdBlitImage(VkCommandBuffer cb, VkImage from, VkImageLayout fl, VkImage to, VkImageLayout tl, uint32_t n, const VkImageBlit *r, VkFilter f) {
    (void)cb;
    CHECK(n == 1 && !fake_rendering, "blit");
    fake_from = from;
    fake_use(from, fl, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, 0);
    fake_use(to, tl, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, 1);
    note("blit %s %d,%d %d,%d to %s %d,%d %d,%d filter %d\n", fake_name(from), r->srcOffsets[0].x, r->srcOffsets[0].y, r->srcOffsets[1].x, r->srcOffsets[1].y, fake_name(to), r->dstOffsets[0].x, r->dstOffsets[0].y, r->dstOffsets[1].x, r->dstOffsets[1].y, f);
}
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) {
    (void)cb;
    for (uint32_t i = 0; i < d->memoryBarrierCount; i++) { const VkMemoryBarrier2 *b = &d->pMemoryBarriers[i]; note("barrier %llx/%llx to %llx/%llx\n", (unsigned long long)b->srcStageMask, (unsigned long long)b->srcAccessMask, (unsigned long long)b->dstStageMask, (unsigned long long)b->dstAccessMask); }
    for (uint32_t i = 0; i < d->imageMemoryBarrierCount; i++) {
        const VkImageMemoryBarrier2 *b = &d->pImageMemoryBarriers[i];
        CHECK(b->srcQueueFamilyIndex == b->dstQueueFamilyIndex && b->subresourceRange.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT && b->subresourceRange.levelCount && b->subresourceRange.layerCount, "image barrier");
        fake_barrier(b);
        note("barrier %s layout %d to %d, %llx/%llx to %llx/%llx\n", fake_name(b->image), b->oldLayout, b->newLayout, (unsigned long long)b->srcStageMask, (unsigned long long)b->srcAccessMask, (unsigned long long)b->dstStageMask, (unsigned long long)b->dstAccessMask);
    }
}
