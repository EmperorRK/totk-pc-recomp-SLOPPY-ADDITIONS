// FSR 1 on the present: a game picture smaller than the window is scaled up by AMD's EASU pass (shaders/fsr_easu.comp)
// and sharpened by RCAS (shaders/fsr_rcas.comp) instead of by a bilinear blit. TOTK_UPSCALER=fsr turns it on and
// TOTK_SHARPNESS (0 to 100, 0: no RCAS) sets the sharpness; both count from the next frame.
//
//   game picture (crop) --EASU--> scaled --RCAS--> sharp --copy--> its place in the swapchain image
//
// The two pictures between are RGBA16F in the size shown, and one pair serves every frame: all frames go through one
// queue, where the first barrier of a frame waits for the one before. The last step is a blit without scaling, as only a
// blit converts to the swapchain's format.
#include <string.h>

#include "cfg.h"
#include "fsr_easu_spv.h"
#include "fsr_rcas_spv.h"
#include "host.h"
#include "vk_own.h"

enum { GROUP = 16 };   // pixels a side of a workgroup in both shaders
static struct {
    int tried, ready, told;
    OwnLayout layout;
    VkSampler linear;
    VkPipeline easu, rcas;
    OwnImage scaled, sharp;
    OwnViews game;
} F;
static const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, COPY = VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                   ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
static const VkAccessFlags2 WRITTEN = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, SAMPLED = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
static const VkImageLayout GENERAL = VK_IMAGE_LAYOUT_GENERAL;

static int ready(void) {
    if (F.tried) return F.ready;
    F.tried = 1;
    static const VkDescriptorType args[] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
    F.ready = own_layout(&F.layout, VK_SHADER_STAGE_COMPUTE_BIT, 8 * sizeof(float), 2, args) &&
              (F.linear = own_sampler(VK_FILTER_LINEAR)) &&
              (F.easu = own_compute(&F.layout, fsr_easu_spv, sizeof fsr_easu_spv)) &&
              (F.rcas = own_compute(&F.layout, fsr_rcas_spv, sizeof fsr_rcas_spv));
    rt_log(F.ready ? "vk: FSR 1 (EASU + RCAS) ready for the present"
                   : "vk: FSR off: its pipelines could not be created; the present scales bilinearly");
    return F.ready;
}

static void run(VkCommandBuffer cb, VkPipeline p, VkImageView from, const OwnImage *to, const float params[8]) {
    own_bind(cb, &F.layout, p, (OwnArg[]){own_texture(F.linear, from), own_storage(to->view)}, params);
    vkCmdDispatch(cb, (to->w + GROUP - 1) / GROUP, (to->h + GROUP - 1) / GROUP, 1);
}

int vk_fsr_record(VkCommandBuffer cb, unsigned slot, VkImage src, VkFormat fmt, int sw, int sh, const int crop[4],
                  VkImage dst, const int out[4]) {
    const int x = crop[0], y = crop[1], w = crop[2], h = crop[3], ow = out[2], oh = out[3];
    if (!fmt || (ow <= w && oh <= h) || strcmp(cfg_value("TOTK_UPSCALER"), "fsr") || !ready()) return 0;
    const VkImageUsageFlags use = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (!own_image(&F.scaled, (uint32_t)ow, (uint32_t)oh, VK_FORMAT_R16G16B16A16_SFLOAT, use) ||
        !own_image(&F.sharp, (uint32_t)ow, (uint32_t)oh, VK_FORMAT_R16G16B16A16_SFLOAT, use))
        return 0;
    const VkImageView game = own_view(&F.game, slot, src, fmt, 1);   // in its own format: colours as a blit would read them
    if (!game) return 0;
    const int set = cfg_int("TOTK_SHARPNESS"), sharpness = set < 0 ? 0 : set > 100 ? 100 : set;
    if (!F.told) F.told = 1, rt_log("vk: FSR upscales %dx%d to %dx%d (sharpness %d)", w, h, ow, oh, sharpness);

    own_image_barrier(cb, src, GENERAL, GENERAL, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, CS, SAMPLED);
    const OwnImage *last = &F.scaled;
    own_image_barrier(cb, last->img, VK_IMAGE_LAYOUT_UNDEFINED, GENERAL, CS | COPY, 0, CS, WRITTEN);
    run(cb, F.easu, game, last, (float[8]){w, h, sw, sh, ow, oh, x, y});
    if (sharpness) {
        own_image_barrier(cb, F.scaled.img, GENERAL, GENERAL, CS, WRITTEN, CS, SAMPLED);
        own_image_barrier(cb, F.sharp.img, VK_IMAGE_LAYOUT_UNDEFINED, GENERAL, CS | COPY, 0, CS, WRITTEN);
        // RCAS takes stops: each halves the sharpening, 0 is the most
        run(cb, F.rcas, F.scaled.view, &F.sharp, (float[8]){ow, oh, (float)(100 - sharpness) / 50.0f});
        last = &F.sharp;
    }
    own_image_barrier(cb, last->img, GENERAL, GENERAL, CS, WRITTEN, COPY, VK_ACCESS_2_TRANSFER_READ_BIT);
    own_image_barrier(cb, src, GENERAL, GENERAL, CS, 0, ALL, 0);   // the game draws into it again only after EASU has read it
    const VkImageSubresourceLayers color = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    const VkImageBlit copy = {color, {{0, 0, 0}, {ow, oh, 1}}, color, {{out[0], out[1], 0}, {out[0] + ow, out[1] + oh, 1}}};
    vkCmdBlitImage(cb, last->img, GENERAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy, VK_FILTER_NEAREST);
    return 1;
}

void vk_fsr_release(void) {
    if (!F.tried) return;
    own_image_free(&F.scaled), own_image_free(&F.sharp), own_views_free(&F.game);
    const VkDevice d = vk_ctx()->device;
    vkDestroyPipeline(d, F.easu, NULL), vkDestroyPipeline(d, F.rcas, NULL), vkDestroySampler(d, F.linear, NULL);
    own_layout_free(&F.layout);
    memset(&F, 0, sizeof F);
}
