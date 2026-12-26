// Images of our own passes, and views of other pictures for them (vk_own.h).
#include "vk_own.h"

VkSampler own_sampler(VkFilter filter) {
    const VkSamplerAddressMode edge = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    const VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = filter, .minFilter = filter,
                                    .addressModeU = edge, .addressModeV = edge, .addressModeW = edge};
    VkSampler s;
    return vkCreateSampler(vk_ctx()->device, &si, NULL, &s) == VK_SUCCESS ? s : VK_NULL_HANDLE;
}

static VkImageView make_view(VkImage img, VkFormat f, int opaque) {
    const VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = f,
                                      .components.a = opaque ? VK_COMPONENT_SWIZZLE_ONE : VK_COMPONENT_SWIZZLE_IDENTITY,
                                      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView v;
    return vkCreateImageView(vk_ctx()->device, &vi, NULL, &v) == VK_SUCCESS ? v : VK_NULL_HANDLE;
}

void own_wait_idle(void) {   // this uses every queue, so nobody may submit meanwhile
    vk_queue_lock();
    vkDeviceWaitIdle(vk_ctx()->device);
    vk_queue_unlock();
}

int own_image(OwnImage *m, uint32_t w, uint32_t h, VkFormat f, VkImageUsageFlags usage) {
    if (m->img && m->w == w && m->h == h) return 1;
    if (m->img) own_wait_idle(), own_image_free(m);
    const VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f, .extent = {w, h, 1},
                                  .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
    const VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    OwnImage o = {.w = w, .h = h};
    if (vmaCreateImage(vk_ctx()->vma, &ci, &ai, &o.img, &o.mem, NULL) != VK_SUCCESS) return 0;
    o.view = make_view(o.img, f, 0);
    if (!o.view) return own_image_free(&o), 0;
    *m = o;
    return 1;
}

void own_image_free(OwnImage *m) {
    if (m->view) vkDestroyImageView(vk_ctx()->device, m->view, NULL);
    if (m->img) vmaDestroyImage(vk_ctx()->vma, m->img, m->mem);
    *m = (OwnImage){0};
}

VkImageView own_view(OwnViews *v, unsigned frame, VkImage img, VkFormat f, int opaque) {
    VkImageView *mine = &v->of[frame % OWN_FRAMES];
    if (*mine) vkDestroyImageView(vk_ctx()->device, *mine, NULL);
    return *mine = make_view(img, f, opaque);
}

void own_views_free(OwnViews *v) {
    for (int i = 0; i < OWN_FRAMES; i++)
        if (v->of[i]) vkDestroyImageView(vk_ctx()->device, v->of[i], NULL);
    *v = (OwnViews){0};
}
