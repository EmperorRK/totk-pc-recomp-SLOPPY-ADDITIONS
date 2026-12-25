// Dear ImGui's Vulkan back end (menu_backend.h). It is told once which format it draws into, so a swapchain of another
// format (HDR switched on) means shutting it down and starting it again.
#include "ui/menu_backend.h"

#include "imgui.h"
#include "backends/imgui_impl_vulkan.h"
#include "ui/menu_bg.h"
#include "ui/menu_fonts.h"

// vk.h, which is C only
extern "C" void vk_queue_lock(void);
extern "C" void vk_queue_unlock(void);

// The format the back end draws into; undefined while it is not running. ImGui keeps a pointer to it.
static VkFormat g_draws_into = VK_FORMAT_UNDEFINED;

bool menu_backend_ready(void) { return g_draws_into != VK_FORMAT_UNDEFINED; }

static void shut_down(void) {
    if (!menu_backend_ready()) return;
    menu_bg_release();   // its descriptor set is from the back end's pool
    ImGui_ImplVulkan_Shutdown();
    menu_fonts_forget();   // the glyph texture went with it
    g_draws_into = VK_FORMAT_UNDEFINED;
}

static bool start(const MenuTarget &t) {
    ImGui_ImplVulkan_InitInfo info = {};
    info.ApiVersion = VK_API_VERSION_1_3;   // what vk_device.c asks of every device; dynamic rendering is part of it
    info.Instance = t.instance;
    info.PhysicalDevice = t.phys;
    info.Device = t.device;
    info.Queue = t.queue;
    info.QueueFamily = t.queue_family;
    info.DescriptorPoolSize = 16;   // the glyphs, the menu's background picture and room for more
    // One set of vertex buffers per recording, used in turn. A picture may record twice (menu_overlay_photo_draw) and
    // two pictures may be under way on the GPU (gfx_present.c), so the fifth recording is the first that may reuse one.
    info.ImageCount = 4;
    info.MinImageCount = 2;
    info.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    info.UseDynamicRendering = true;
    g_draws_into = t.format;
    VkPipelineRenderingCreateInfo &into = info.PipelineRenderingCreateInfo;
    into.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    into.pColorAttachmentFormats = &g_draws_into;
    into.colorAttachmentCount = 1;
    if (ImGui_ImplVulkan_Init(&info)) return true;
    g_draws_into = VK_FORMAT_UNDEFINED;
    return false;
}

bool menu_backend_up(const MenuTarget &t) {
    if (menu_backend_ready() && g_draws_into != t.format) {
        vk_queue_lock();
        vkQueueWaitIdle(t.queue);   // pictures under way still use its pipeline
        vk_queue_unlock();
        shut_down();
    }
    return menu_backend_ready() || start(t);
}

extern "C" void menu_vk_release(void) { shut_down(); }
