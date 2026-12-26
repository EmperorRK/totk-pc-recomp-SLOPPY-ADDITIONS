// HDR: what the present does on an HDR10 window. The picture becomes PQ codes in an RGBA16F image of its own size
// (shaders/hdr_encode.comp), which is then scaled into the window like any other. Our menu is drawn into an image of its
// own and laid over the window at the HUD's white (shaders/hdr_ui.frag), as its colours are sRGB.
#include "vk_hdr.h"

#include <string.h>

#include "hdr_encode_spv.h"
#include "hdr_fullscreen_spv.h"
#include "hdr_ui_spv.h"
#include "host.h"
#include "vk_own.h"

static struct {
    int tried, ready;
    VkSampler nearest;
    OwnLayout encode_layout, over_layout;
    VkPipeline encode, over;
    VkFormat over_format;          // of the window `over` draws into
    OwnImage codes, menu;
    OwnViews game;
} H;
static const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                   DRAWN = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
static const VkImageLayout UNDEFINED = VK_IMAGE_LAYOUT_UNDEFINED, GENERAL = VK_IMAGE_LAYOUT_GENERAL,
                           TARGET = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, READ = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

typedef struct { int32_t at[2], size[2]; float white, peak, srgb, none; } EncodeParams;   // as in hdr_encode.comp
typedef struct { float white, none[3]; } MenuParams;                                      // as in hdr_ui.frag

static int ready(void) {
    if (H.tried) return H.ready;
    H.tried = 1;
    static const VkDescriptorType args[] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
    H.ready = (H.nearest = own_sampler(VK_FILTER_NEAREST)) &&
              own_layout(&H.encode_layout, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(EncodeParams), 2, args) &&
              own_layout(&H.over_layout, VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(MenuParams), 1, args) &&
              (H.encode = own_compute(&H.encode_layout, hdr_encode_spv, sizeof hdr_encode_spv));
    if (!H.ready) rt_log("hdr: the present passes could not be created; the picture goes out unconverted");
    return H.ready;
}

VkImage vk_hdr_encode(VkCommandBuffer cb, unsigned slot, VkImage src, VkFormat fmt, const int crop[4]) {
    const uint32_t w = (uint32_t)crop[2], h = (uint32_t)crop[3];
    if (!ready() || !own_image(&H.codes, w, h, VK_FORMAT_R16G16B16A16_SFLOAT,
                               VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
        return VK_NULL_HANDLE;
    const VkImageView game = own_view(&H.game, slot, src, fmt, 0);
    if (!game) return VK_NULL_HANDLE;
    const HdrNits n = vk_hdr_nits();
    // an sRGB format is decoded as it is read; plain 8-bit pixels hold sRGB too, and the shader decodes them
    const EncodeParams p = {{crop[0], crop[1]}, {crop[2], crop[3]}, n.ui, n.peak,
                            fmt == VK_FORMAT_R8G8B8A8_UNORM || fmt == VK_FORMAT_B8G8R8A8_UNORM, 0};
    own_image_barrier(cb, src, GENERAL, GENERAL, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    own_image_barrier(cb, H.codes.img, UNDEFINED, GENERAL, ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    own_bind(cb, &H.encode_layout, H.encode, (OwnArg[]){own_texture(H.nearest, game), own_storage(H.codes.view)}, &p);
    vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1);
    own_image_barrier(cb, src, GENERAL, GENERAL, CS, 0, ALL, 0);   // the game draws into it again only after this read
    own_image_barrier(cb, H.codes.img, GENERAL, GENERAL, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, ALL, VK_ACCESS_2_MEMORY_READ_BIT);
    return H.codes.img;
}

VkImageView vk_hdr_ui_target(VkCommandBuffer cb, uint32_t w, uint32_t h) {   // where the menu is drawn, after a clear to 0
    if (!ready() || !own_image(&H.menu, w, h, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT))
        return VK_NULL_HANDLE;
    own_image_barrier(cb, H.menu.img, UNDEFINED, TARGET, ALL, 0, DRAWN, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    return H.menu.view;
}

// One triangle over the whole window, blended by the menu's coverage.
static VkPipeline make_over(VkFormat window) {
    const VkDevice d = vk_ctx()->device;
    const VkShaderModule vs = own_module(hdr_fullscreen_spv, sizeof hdr_fullscreen_spv), fs = own_module(hdr_ui_spv, sizeof hdr_ui_spv);
    const VkStructureType STAGE = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    const VkPipelineColorBlendAttachmentState blend = {
        .blendEnable = VK_TRUE, .colorWriteMask = 15,
        .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA, .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE, .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA};
    const VkGraphicsPipelineCreateInfo gi = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext = &(VkPipelineRenderingCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                                  .colorAttachmentCount = 1, .pColorAttachmentFormats = &window},
        .stageCount = 2,
        .pStages = (VkPipelineShaderStageCreateInfo[]){{.sType = STAGE, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main"},
                                                       {.sType = STAGE, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main"}},
        .pVertexInputState = &(VkPipelineVertexInputStateCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO},
        .pInputAssemblyState = &(VkPipelineInputAssemblyStateCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                                         .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST},
        .pViewportState = &(VkPipelineViewportStateCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                                               .viewportCount = 1, .scissorCount = 1},
        .pRasterizationState = &(VkPipelineRasterizationStateCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1},
        .pMultisampleState = &(VkPipelineMultisampleStateCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                                                     .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT},
        .pColorBlendState = &(VkPipelineColorBlendStateCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                                                   .attachmentCount = 1, .pAttachments = &blend},
        .pDynamicState = &(VkPipelineDynamicStateCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2,
                                                             .pDynamicStates = (VkDynamicState[]){VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR}},
        .layout = H.over_layout.layout};
    VkPipeline p = VK_NULL_HANDLE;
    if (!vs || !fs || vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &gi, NULL, &p) != VK_SUCCESS) p = VK_NULL_HANDLE;
    vkDestroyShaderModule(d, vs, NULL), vkDestroyShaderModule(d, fs, NULL);
    if (!p) rt_log("hdr: the menu pass could not be created; the menu is not shown");
    return p;
}

// The menu over the window's image, which stays a color attachment.
void vk_hdr_ui_compose(VkCommandBuffer cb, VkImageView dst_view, VkFormat fmt, uint32_t w, uint32_t h) {
    if (!H.menu.img) return;
    if (H.over && H.over_format != fmt) {
        own_wait_idle();
        vkDestroyPipeline(vk_ctx()->device, H.over, NULL);
        H.over = VK_NULL_HANDLE;
    }
    if (!H.over && !(H.over = make_over(fmt))) return;
    H.over_format = fmt;
    own_image_barrier(cb, H.menu.img, TARGET, READ, DRAWN, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    const VkRect2D all = {{0, 0}, {w, h}};
    const VkRenderingAttachmentInfo onto = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = dst_view, .imageLayout = TARGET,
                                            .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    vkCmdBeginRendering(cb, &(VkRenderingInfo){.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = all, .layerCount = 1,
                                               .colorAttachmentCount = 1, .pColorAttachments = &onto});
    vkCmdSetViewport(cb, 0, 1, &(VkViewport){0, 0, (float)w, (float)h, 0, 1});
    vkCmdSetScissor(cb, 0, 1, &all);
    own_bind(cb, &H.over_layout, H.over, &(OwnArg){.image = {H.nearest, H.menu.view, READ}}, &(MenuParams){vk_hdr_nits().ui});
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
}

void vk_hdr_release(void) {
    if (!H.tried) return;
    own_image_free(&H.codes), own_image_free(&H.menu), own_views_free(&H.game);
    const VkDevice d = vk_ctx()->device;
    vkDestroyPipeline(d, H.encode, NULL), vkDestroyPipeline(d, H.over, NULL), vkDestroySampler(d, H.nearest, NULL);
    own_layout_free(&H.encode_layout), own_layout_free(&H.over_layout);
    memset(&H, 0, sizeof H);
}
