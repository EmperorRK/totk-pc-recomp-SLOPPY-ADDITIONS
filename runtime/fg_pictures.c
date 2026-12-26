// See fg_pictures.h.
//
// AMD's code finds the HUD by comparing the picture before it with the finished one, byte by byte, and keeps what differs
// out of the interpolation. So the copy has to hold exactly the bytes the game's last draw leaves in its window texture. That
// draw writes the float picture to an sRGB target, and the rounding of such a target is up to the GPU: a blit rounds in
// another way (on an RX 9070 one channel in ten came out one lower, and the picture had noise all over). A draw to an
// sRGB target of ours gives the same bytes. It goes through an sRGB view of the image that AMD's code then reads as plain
// numbers. On an HDR display the float picture is compared, and copied as it is.
#include "fg_pictures.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fg_hudless_spv.h"
#include "hdr_fullscreen_spv.h"
#include "host.h"
#include "texel_image.h"
#include "vk_cfx.h"
#include "vk_rec.h"

typedef struct { VkImage img; VmaAllocation mem; } Image;
static struct {
    Image before[2], made[2], copy;   // copy: of the finished HDR picture, where AMD's code cannot read it
    VkImageView encode[2];            // before[] as sRGB targets
    FgPictures is;                    // what they are, but for the images
    int copies, now;
} room;

// ---- images
static int image(VkCommandBuffer cb, Image *i, VkFormat format, VkImageUsageFlags more, VkFormat also) {
    const VkFormat views[2] = {format, also};
    const VkImageFormatListCreateInfo list = {.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO, .viewFormatCount = 2, .pViewFormats = views};
    const VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = also ? &list : NULL, .imageType = VK_IMAGE_TYPE_2D,
                                  .flags = also ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0, .format = format, .extent = {room.is.w, room.is.h, 1},
                                  .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                                  .usage = more | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    const VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(vk_ctx()->vma, &ci, &ai, &i->img, &i->mem, NULL) != VK_SUCCESS) return i->img = VK_NULL_HANDLE, 0;
    const VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_NONE,
                                     .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                     .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                                     .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                     .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                     .image = i->img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier2(cb, &(VkDependencyInfo){.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b});
    return 1;
}

static VkImageView view_of(VkImage img, VkFormat format, uint32_t level, uint32_t layer, VkImageUsageFlags usage) {
    const VkImageViewUsageCreateInfo only = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, .usage = usage};
    const VkImageViewCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .pNext = &only, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                      .format = format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, layer, 1}};
    VkImageView v;
    return vkCreateImageView(vk_ctx()->device, &ci, NULL, &v) == VK_SUCCESS ? v : VK_NULL_HANDLE;
}

static void empty(void) {             // nothing on the GPU uses them
    Image *const all[] = {&room.before[0], &room.before[1], &room.made[0], &room.made[1], &room.copy};
    for (int i = 0; i < 2; i++)
        if (room.encode[i]) vkDestroyImageView(vk_ctx()->device, room.encode[i], NULL);
    for (int i = 0; i < 5; i++)
        if (all[i]->img) vmaDestroyImage(vk_ctx()->vma, all[i]->img, all[i]->mem);
    memset(&room, 0, sizeof room);
}

static int make_room(VkCommandBuffer cb, uint32_t w, uint32_t h, VkFormat format, int copies) {
    if (room.is.w == w && room.is.h == h && room.is.before_format == format && room.copies == copies) return 1;
    if (room.is.w) {                  // the size of the window texture hardly ever changes
        vk_present_drain();
        vk_queue_lock();
        vkDeviceWaitIdle(vk_ctx()->device);
        vk_queue_unlock();
        empty();
    }
    const int bytes = format == VK_FORMAT_R8G8B8A8_UNORM;
    // AMD's code keeps a weight in the alpha of what it makes, which the small float format has not got
    room.is = (FgPictures){.before_format = format, .made_format = bytes ? format : VK_FORMAT_R16G16B16A16_SFLOAT, .w = w, .h = h};
    room.copies = copies;
    int ok = 1;
    for (int i = 0; i < 2 && ok; i++) {
        ok = image(cb, &room.before[i], format, bytes ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0, bytes ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_UNDEFINED) &&
             image(cb, &room.made[i], room.is.made_format, VK_IMAGE_USAGE_STORAGE_BIT, VK_FORMAT_UNDEFINED);
        if (ok && bytes) ok = (room.encode[i] = view_of(room.before[i].img, VK_FORMAT_R8G8B8A8_SRGB, 0, 0, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) != VK_NULL_HANDLE;
    }
    if (ok && copies) ok = image(cb, &room.copy, format, 0, VK_FORMAT_UNDEFINED);
    if (!ok) rt_log("fg: no memory for pictures of %ux%u: no frame generation until the next start", w, h);
    return ok;
}

// ---- the draw
static struct {
    int tried;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout set;
    VkPipelineLayout layout;
    VkPipeline pipe;
} draw;

static VkShaderModule module(const uint32_t *code, size_t bytes) {
    const VkShaderModuleCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code};
    VkShaderModule m;
    return vkCreateShaderModule(vk_ctx()->device, &ci, NULL, &m) == VK_SUCCESS ? m : VK_NULL_HANDLE;
}

static VkPipeline pipeline(VkShaderModule vs, VkShaderModule fs) {
    const VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main"}};
    const VkFormat target = VK_FORMAT_R8G8B8A8_SRGB;
    const VkPipelineRenderingCreateInfo targets = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &target};
    const VkPipelineVertexInputStateCreateInfo none = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    const VkPipelineInputAssemblyStateCreateInfo triangles = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    const VkPipelineViewportStateCreateInfo later = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    const VkPipelineRasterizationStateCreateInfo fill = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
    const VkPipelineMultisampleStateCreateInfo one = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    const VkPipelineColorBlendAttachmentState all = {.colorWriteMask = 0xf};
    const VkPipelineColorBlendStateCreateInfo blend = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &all};
    const VkDynamicState with_draw[2] = {VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT, VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT};
    const VkPipelineDynamicStateCreateInfo dynamic = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = with_draw};
    const VkGraphicsPipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &targets, .stageCount = 2, .pStages = stages,
                                             .pVertexInputState = &none, .pInputAssemblyState = &triangles, .pViewportState = &later, .pRasterizationState = &fill,
                                             .pMultisampleState = &one, .pColorBlendState = &blend, .pDynamicState = &dynamic, .layout = draw.layout};
    VkPipeline p;
    return vkCreateGraphicsPipelines(vk_ctx()->device, VK_NULL_HANDLE, 1, &ci, NULL, &p) == VK_SUCCESS ? p : VK_NULL_HANDLE;
}

static int draw_ready(void) {
    if (draw.tried) return draw.pipe != VK_NULL_HANDLE;
    draw.tried = 1, draw.push = vk_pipeline_push_fn();
    const VkDevice d = vk_ctx()->device;
    const VkDescriptorSetLayoutBinding from = {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    const VkDescriptorSetLayoutCreateInfo si = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, .bindingCount = 1, .pBindings = &from};
    if (vkCreateDescriptorSetLayout(d, &si, NULL, &draw.set) != VK_SUCCESS) draw.set = VK_NULL_HANDLE;
    const VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &draw.set};
    if (!draw.set || vkCreatePipelineLayout(d, &li, NULL, &draw.layout) != VK_SUCCESS) draw.layout = VK_NULL_HANDLE;
    const VkShaderModule vs = module(hdr_fullscreen_spv, sizeof hdr_fullscreen_spv), fs = module(fg_hudless_spv, sizeof fg_hudless_spv);
    if (draw.push && draw.layout && vs && fs) draw.pipe = pipeline(vs, fs);
    if (vs) vkDestroyShaderModule(d, vs, NULL);
    if (fs) vkDestroyShaderModule(d, fs, NULL);
    if (!draw.pipe) rt_log("fg: the picture before the HUD cannot be drawn: no frame generation until the next start");
    return draw.pipe != VK_NULL_HANDLE;
}

static int draw_encoded(VkCommandBuffer cb, VkImage src, VkFormat format, uint32_t level, uint32_t layer) {
    const VkImageView from = draw_ready() ? view_of(src, format, level, layer, VK_IMAGE_USAGE_SAMPLED_BIT) : VK_NULL_HANDLE;
    if (!from) return 0;
    const VkRect2D all = {{0, 0}, {room.is.w, room.is.h}};
    const VkViewport port = {0, 0, (float)room.is.w, (float)room.is.h, 0, 1};
    const VkRenderingAttachmentInfo into = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = room.encode[room.now], .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
                                            .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    const VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = all, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &into};
    const VkDescriptorImageInfo picture = {VK_NULL_HANDLE, from, VK_IMAGE_LAYOUT_GENERAL};
    const VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .pImageInfo = &picture};
    vkCmdBeginRendering(cb, &ri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, draw.pipe);
    vkCmdSetViewportWithCount(cb, 1, &port);
    vkCmdSetScissorWithCount(cb, 1, &all);
    rec_push(draw.push, cb, VK_PIPELINE_BIND_POINT_GRAPHICS, draw.layout, 0, 1, &write);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
    vk_defer_view(from);              // the picture may be gone by the next frame
    return 1;
}

// ---- copies
static void copy(VkCommandBuffer cb, VkImage src, VkFormat from, uint32_t level, uint32_t layer, VkImage dst, VkFormat to) {
    const VkImageSubresourceLayers s = {VK_IMAGE_ASPECT_COLOR_BIT, level, layer, 1}, d = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    if (from == to) {
        vkCmdCopyImage(cb, src, VK_IMAGE_LAYOUT_GENERAL, dst, VK_IMAGE_LAYOUT_GENERAL, 1, &(VkImageCopy){s, {0}, d, {0}, {room.is.w, room.is.h, 1}});
    } else {
        const VkOffset3D end = {(int32_t)room.is.w, (int32_t)room.is.h, 1};
        vkCmdBlitImage(cb, src, VK_IMAGE_LAYOUT_GENERAL, dst, VK_IMAGE_LAYOUT_GENERAL, 1, &(VkImageBlit){s, {{0}, end}, d, {{0}, end}}, VK_FILTER_NEAREST);
    }
}

// AMD's code makes images of the picture's format that shaders write. Not every device has that for the small float format;
// halves hold all of its values.
static VkFormat readable(VkFormat f) {
    static VkFormat asked, answer;
    if (f == asked) return answer;
    VkImageFormatProperties p;
    asked = f;
    const VkImageUsageFlags needs = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const int can = f == VK_FORMAT_B10G11R11_UFLOAT_PACK32 &&
                    vkGetPhysicalDeviceImageFormatProperties(vk_ctx()->phys, f, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, needs, 0, &p) == VK_SUCCESS;
    return answer = can ? f : VK_FORMAT_R16G16B16A16_SFLOAT;
}

int fg_pictures_take(VkCommandBuffer cb, VkImage src, VkFormat format, uint32_t level, uint32_t layer, uint32_t w, uint32_t h, int hdr, FgPictures *p) {
    const VkFormat as = hdr ? readable(format) : VK_FORMAT_R8G8B8A8_UNORM;
    if (!make_room(cb, w, h, as, hdr && as != format)) return 0;
    const Image *to = &room.before[room.now];
    if (hdr) copy(cb, src, format, level, layer, to->img, as);
    else if (!draw_encoded(cb, src, format, level, layer)) return 0;
    vk_cfx_barrier(cb);
    *p = room.is, p->before_hud = to->img, p->made = room.made[room.now].img;
    return 1;
}

VkImage fg_pictures_finished(VkCommandBuffer cb, const FgPictures *p, VkImage win, VkFormat format) {
    if (!room.copies) return win;
    copy(cb, win, format, 0, 0, room.copy.img, p->before_format);
    vk_cfx_barrier(cb);
    return room.copy.img;
}

void fg_pictures_turn(void) { room.now ^= 1; }

void fg_pictures_release(void) {
    const VkDevice d = vk_ctx()->device;
    empty();
    if (draw.pipe) vkDestroyPipeline(d, draw.pipe, NULL);
    if (draw.layout) vkDestroyPipelineLayout(d, draw.layout, NULL);
    if (draw.set) vkDestroyDescriptorSetLayout(d, draw.set, NULL);
    memset(&draw, 0, sizeof draw);
}

// ---- shots
typedef struct { TexelImage im; VkBuffer buf; VmaAllocation mem; char path[300]; } Shot;

static void develop(void *arg) {
    Shot *s = arg;
    uint8_t *rgba = malloc((size_t)s->im.w * s->im.h * 4);
    TexelStats st;
    vmaInvalidateAllocation(vk_ctx()->vma, s->mem, 0, VK_WHOLE_SIZE);
    if (rgba) {
        texel_stats(&s->im, &st);
        texel_picture(&s->im, &st, TEXEL_PLAIN, rgba);
        const int ok = rt_write_png_try(s->path, rgba, s->im.w, s->im.h);
        rt_log("fg: %s %s; red from %g to %g, %llu numbers are none", ok ? "wrote" : "could not write", s->path, st.lo[0], st.hi[0], (unsigned long long)st.nans);
    }
    free(rgba);
    vmaDestroyBuffer(vk_ctx()->vma, s->buf, s->mem);
    free(s);
}

static void shoot(VkCommandBuffer cb, uint64_t fence, VkImage img, VkFormat format, uint32_t w, uint32_t h, uint64_t frame, const char *what) {
    const TexelFormat *f = texel_format(format);
    Shot *s = f ? calloc(1, sizeof *s) : NULL;
    if (!s) return;
    const VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = (VkDeviceSize)w * h * texel_bytes(f), .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    const VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST, .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &s->buf, &s->mem, &info) != VK_SUCCESS) {
        free(s);
        return;
    }
    const char *dir = cfg_get("TOTK_FG_SHOT_DIR");
    s->im = (TexelImage){f, info.pMappedData, w, h, 1};
    snprintf(s->path, sizeof s->path, "%s/fg_%llu_%s.png", dir && *dir ? dir : ".", (unsigned long long)frame, what);
    vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_GENERAL, s->buf, 1, &(VkBufferImageCopy){.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {w, h, 1}});
    vk_completion_add(fence, develop, s);
}

void fg_pictures_shoot(VkCommandBuffer cb, uint64_t fence, uint64_t frame, const FgPictures *p, VkImage win, VkFormat format) {
    static int read;
    static uint64_t first;            // 0: none, or its time has not come
    static double second;
    if (!read) {
        const char *v = cfg_get("TOTK_FG_SHOT");
        read = 1;
        if (v && (*v | 0x20) == 'w') second = atof(v + 1);
        else if (v) first = strtoull(v, NULL, 10);
    }
    if (second > 0 && !first && (double)frame_step_world_us() >= second * 1e6) first = frame;
    if (!first || frame < first || frame > first + 2) return;
    vk_cfx_barrier(cb);
    shoot(cb, fence, win, format, p->w, p->h, frame, "real");
    shoot(cb, fence, p->made, p->made_format, p->w, p->h, frame, "gen");
    shoot(cb, fence, p->before_hud, p->before_format, p->w, p->h, frame, "hudless");
}
