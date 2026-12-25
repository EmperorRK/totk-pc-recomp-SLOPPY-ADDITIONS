// The settings menu's background image. The player puts pictures in the backgrounds folder next to totk.exe and picks
// one on the General tab (menu_bg); menu_bg_fit, menu_bg_dim and menu_bg_blur say how it covers the screen, how much
// black lies over it and how soft it is. While the menu is open the picture fills the screen behind the menu window,
// in place of the game image the menu otherwise shows through its own translucent panel.
//
// Loading runs off the render thread: a detached thread decodes the file (stb_image), scales it down to the screen
// size (area average) and blurs it (three box passes, close to a Gaussian), so the frame that opens the menu does not
// wait on a large JPEG. The next menu frame uploads the pixels once into a sampled Vulkan image and registers it with
// the Dear ImGui Vulkan back end; drawing it is then one textured quad on ImGui's background draw list per frame.
// A new picture, blur or screen size loads again; the old image goes after the queue is idle, since the last frames'
// command buffers may still sample it.

#include <atomic>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#endif

#include "imgui.h"
#include "backends/imgui_impl_vulkan.h"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#define STBI_MAX_DIMENSIONS 8192   // 8192 x 8192 RGBA is 256 MiB while it decodes; a bigger picture is refused
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include "third_party/stb/stb_image.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include "ui/menu_bg.h"

extern "C" {
#include "cfg.h"
#include "platform/platform.h"
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void vk_queue_lock(void);
void vk_queue_unlock(void);
}

static const char kDir[] = "backgrounds";
static const char *const kExts[] = {".png", ".jpg", ".jpeg", ".bmp", ".tga"};

static int has_image_ext(const char *name) {
    size_t l = strlen(name);
    for (const char *e : kExts) {
        size_t el = strlen(e);
        if (l > el && !strcasecmp(name + l - el, e)) return 1;
    }
    return 0;
}

static int by_name(const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); }

int menu_bg_list(char names[][128], int max) {
    int n = 0;
#ifdef _WIN32
    CreateDirectoryA(kDir, NULL);   // fails harmlessly when it is there
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA("backgrounds\\*", &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && has_image_ext(fd.cFileName) && n < max &&
                strlen(fd.cFileName) < 128)
                snprintf(names[n++], 128, "%s", fd.cFileName);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    mkdir(kDir, 0755);
    if (DIR *d = opendir(kDir)) {
        while (struct dirent *e = readdir(d))
            if (e->d_name[0] != '.' && has_image_ext(e->d_name) && n < max && strlen(e->d_name) < 128)
                snprintf(names[n++], 128, "%s", e->d_name);
        closedir(d);
    }
#endif
    qsort(names, n, 128, by_name);
    return n;
}

// ---- decoding (the loader thread)

struct Job {
    char path[160];
    char file[128];
    int blur;              // menu_bg_blur, in pixels at 1080 lines
    int screen_w, screen_h;
    // results, valid once done is set
    unsigned char *px;     // RGBA, w * h * 4, malloc'd
    int w, h;
    char error[128];
    std::atomic<int> done{0};
};

// Area average to dw x dh: each output pixel is the mean of the source pixels its footprint covers (a box filter with
// whole-pixel edges), so a large photo does not alias when it shrinks to the screen.
static unsigned char *shrink(const unsigned char *src, int sw, int sh, int dw, int dh) {
    unsigned char *dst = (unsigned char *)malloc((size_t)dw * dh * 4);
    if (!dst) return NULL;
    for (int y = 0; y < dh; y++) {
        int y0 = (int)((long long)y * sh / dh), y1 = (int)((long long)(y + 1) * sh / dh);
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < dw; x++) {
            int x0 = (int)((long long)x * sw / dw), x1 = (int)((long long)(x + 1) * sw / dw);
            if (x1 <= x0) x1 = x0 + 1;
            unsigned sum[4] = {0, 0, 0, 0};
            for (int yy = y0; yy < y1; yy++) {
                const unsigned char *p = src + ((size_t)yy * sw + x0) * 4;
                for (int xx = x0; xx < x1; xx++, p += 4)
                    sum[0] += p[0], sum[1] += p[1], sum[2] += p[2], sum[3] += p[3];
            }
            unsigned cnt = (unsigned)((y1 - y0) * (x1 - x0));
            unsigned char *d = dst + ((size_t)y * dw + x) * 4;
            for (int c = 0; c < 4; c++) d[c] = (unsigned char)((sum[c] + cnt / 2) / cnt);
        }
    }
    return dst;
}

unsigned char *menu_image_shrink(const unsigned char *rgba, int w, int h, int to_w, int to_h) { return shrink(rgba, w, h, to_w, to_h); }

unsigned char *menu_image_load(const unsigned char *data, size_t n, int *w, int *h) {
    int channels;
    return n < 0x7fffffff ? stbi_load_from_memory(data, (int)n, w, h, &channels, 4) : NULL;   // stb_image's own malloc is free()'s
}

// One box pass of radius r along a line of n pixels, stride apart (4 channels), edges clamped, into tmp then back.
static void box_line(unsigned char *line, size_t stride, int n, int r, unsigned char *tmp) {
    unsigned sum[4] = {0, 0, 0, 0};
    unsigned win = 2u * (unsigned)r + 1;
    auto at = [&](int i) -> const unsigned char * { return line + (size_t)(i < 0 ? 0 : i >= n ? n - 1 : i) * stride; };
    for (int i = -r; i <= r; i++)
        for (int c = 0; c < 4; c++) sum[c] += at(i)[c];
    for (int i = 0; i < n; i++) {
        for (int c = 0; c < 4; c++) tmp[(size_t)i * 4 + c] = (unsigned char)((sum[c] + win / 2) / win);
        const unsigned char *add = at(i + r + 1), *sub = at(i - r);
        for (int c = 0; c < 4; c++) sum[c] += add[c] - sub[c];
    }
    for (int i = 0; i < n; i++) memcpy(line + (size_t)i * stride, tmp + (size_t)i * 4, 4);
}

// Three box passes per axis: close to a Gaussian of the same width.
static void blur(unsigned char *px, int w, int h, int r) {
    if (r <= 0) return;
    unsigned char *tmp = (unsigned char *)malloc((size_t)(w > h ? w : h) * 4);
    if (!tmp) return;
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < h; y++) box_line(px + (size_t)y * w * 4, 4, w, r, tmp);
        for (int x = 0; x < w; x++) box_line(px + (size_t)x * 4, (size_t)w * 4, h, r, tmp);
    }
    free(tmp);
}

static void decode(void *arg) {
    Job *j = (Job *)arg;
    int w = 0, h = 0, ch = 0;
    unsigned char *px = stbi_load(j->path, &w, &h, &ch, 4);
    if (!px) {
        // stb_image's reasons are terse ("can't fopen", "unknown image type"): the two a player meets, in words
        const char *why = stbi_failure_reason() ? stbi_failure_reason() : "unreadable";
        if (!strcmp(why, "can't fopen")) why = "the file cannot be opened";
        else if (!strcmp(why, "unknown image type")) why = "not a PNG, JPG, BMP or TGA picture";
        else if (!strcmp(why, "too large")) why = "larger than 8192 pixels on a side";
        snprintf(j->error, sizeof j->error, "%s", why);
        j->done.store(1, std::memory_order_release);
        return;
    }
    // At most the size that covers the screen: more pixels would only be sampled down again every frame.
    double s = fmax((double)j->screen_w / w, (double)j->screen_h / h);
    if (s < 1.0) {
        int dw = (int)ceil(w * s), dh = (int)ceil(h * s);
        if (unsigned char *small = shrink(px, w, h, dw < 1 ? 1 : dw, dh < 1 ? 1 : dh)) {
            stbi_image_free(px);
            px = small;
            w = dw < 1 ? 1 : dw;
            h = dh < 1 ? 1 : dh;
        } else {   // keep the full image rather than fail; the sampler shrinks it
            unsigned char *copy = (unsigned char *)malloc((size_t)w * h * 4);
            if (copy) memcpy(copy, px, (size_t)w * h * 4);
            stbi_image_free(px);
            px = copy;
        }
    } else {   // stb's buffer goes through stbi_image_free; hand on a malloc'd one
        unsigned char *copy = (unsigned char *)malloc((size_t)w * h * 4);
        if (copy) memcpy(copy, px, (size_t)w * h * 4);
        stbi_image_free(px);
        px = copy;
    }
    if (!px) {
        snprintf(j->error, sizeof j->error, "out of memory");
        j->done.store(1, std::memory_order_release);
        return;
    }
    blur(px, w, h, (int)lround(j->blur * (h < w ? h : w) / 1080.0));
    j->px = px, j->w = w, j->h = h;
    j->done.store(1, std::memory_order_release);
}

// ---- the texture (the render thread)

struct MenuTexture {
    VkDevice device;
    VkQueue queue;
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkSampler sampler;
    VkDescriptorSet set;
};
static struct Shared : MenuTexture { bool failed; } shared[MENU_TEX_COUNT];
static struct Background : MenuTexture {
    Job *job;                 // the load in flight, NULL when none
    char file[128];           // what the texture holds
    int blur, screen_w, screen_h;
    char failed[128];         // a file that failed with fail_blur at fail_w x fail_h: not tried again until one changes
    int fail_blur, fail_w, fail_h;
    char error[160];
    int w, h;
} g;

static void tex_free(MenuTexture &g) {
    if (!g.device) return;
    if (g.image || g.set) {   // the last recorded frames may still sample it
        vk_queue_lock();
        vkQueueWaitIdle(g.queue);
        vk_queue_unlock();
    }
    if (g.set) ImGui_ImplVulkan_RemoveTexture(g.set);
    if (g.sampler) vkDestroySampler(g.device, g.sampler, NULL);
    if (g.view) vkDestroyImageView(g.device, g.view, NULL);
    if (g.image) vkDestroyImage(g.device, g.image, NULL);
    if (g.memory) vkFreeMemory(g.device, g.memory, NULL);
    g.set = VK_NULL_HANDLE, g.sampler = VK_NULL_HANDLE, g.view = VK_NULL_HANDLE, g.image = VK_NULL_HANDLE;
    g.memory = VK_NULL_HANDLE;
}

static void tex_free(void) {
    tex_free(g);
    g.file[0] = 0;
}

static int mem_type(VkPhysicalDevice phys, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return (int)i;
    return -1;
}

// Copies w x h RGBA pixels into a new device-local image through a staging buffer and one submission, waited on.
static int tex_upload(const MenuTarget *t, const unsigned char *px, int w, int h, MenuTexture &g) {
    VkDevice dev = t->device;
    size_t bytes = (size_t)w * h * 4;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    int ok = 0;
    do {
        VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8G8B8A8_UNORM;   // as the font atlas: the menu draws in the swapchain's encoding
        ici.extent = {(uint32_t)w, (uint32_t)h, 1};
        ici.mipLevels = 1, ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vkCreateImage(dev, &ici, NULL, &g.image) != VK_SUCCESS) break;
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(dev, g.image, &req);
        int ti = mem_type(t->phys, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = (uint32_t)ti;
        if (ti < 0 || vkAllocateMemory(dev, &mai, NULL, &g.memory) != VK_SUCCESS) break;
        if (vkBindImageMemory(dev, g.image, g.memory, 0) != VK_SUCCESS) break;

        VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = g.image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = VK_FORMAT_R8G8B8A8_UNORM;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(dev, &vci, NULL, &g.view) != VK_SUCCESS) break;
        VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxLod = 0;
        if (vkCreateSampler(dev, &sci, NULL, &g.sampler) != VK_SUCCESS) break;

        VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = bytes;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        if (vkCreateBuffer(dev, &bci, NULL, &staging) != VK_SUCCESS) break;
        vkGetBufferMemoryRequirements(dev, staging, &req);
        ti = mem_type(t->phys, req.memoryTypeBits,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = (uint32_t)ti;
        if (ti < 0 || vkAllocateMemory(dev, &mai, NULL, &staging_mem) != VK_SUCCESS) break;
        if (vkBindBufferMemory(dev, staging, staging_mem, 0) != VK_SUCCESS) break;
        void *map = NULL;
        if (vkMapMemory(dev, staging_mem, 0, bytes, 0, &map) != VK_SUCCESS) break;
        memcpy(map, px, bytes);
        vkUnmapMemory(dev, staging_mem);

        VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pci.queueFamilyIndex = t->queue_family;
        if (vkCreateCommandPool(dev, &pci, NULL, &pool) != VK_SUCCESS) break;
        VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cai.commandPool = pool;
        cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cai.commandBufferCount = 1;
        VkCommandBuffer cb;
        if (vkAllocateCommandBuffers(dev, &cai, &cb) != VK_SUCCESS) break;
        VkCommandBufferBeginInfo cbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cb, &cbi);
        VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = g.image;
        b.subresourceRange = vci.subresourceRange;
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL,
                             1, &b);
        VkBufferImageCopy region = {};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = ici.extent;
        vkCmdCopyBufferToImage(cb, staging, g.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0,
                             NULL, 1, &b);
        vkEndCommandBuffer(cb);
        VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (vkCreateFence(dev, &fci, NULL, &fence) != VK_SUCCESS) break;
        VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cb;
        vk_queue_lock();
        VkResult r = vkQueueSubmit(t->queue, 1, &si, fence);
        vk_queue_unlock();
        if (r != VK_SUCCESS || vkWaitForFences(dev, 1, &fence, VK_TRUE, 5000000000ull) != VK_SUCCESS) break;
        g.set = ImGui_ImplVulkan_AddTexture(g.sampler, g.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        ok = g.set != VK_NULL_HANDLE;
    } while (0);
    if (fence) vkDestroyFence(dev, fence, NULL);
    if (pool) vkDestroyCommandPool(dev, pool, NULL);
    if (staging) vkDestroyBuffer(dev, staging, NULL);
    if (staging_mem) vkFreeMemory(dev, staging_mem, NULL);
    return ok;
}

static int g_shown;

int menu_bg_shown(void) { return g_shown; }
const char *menu_bg_error(void) { return g.error; }

VkDescriptorSet menu_texture(MenuTextureId id, const MenuTarget *t, const unsigned char *pixels, int width, int height, bool changed) {
    Shared &tex = shared[id];
    if (changed) {
        tex_free(tex);
        tex.failed = false;
    }
    if (!tex.set && pixels && !tex.failed) {
        tex.device = t->device;
        tex.queue = t->queue;
        if (!tex_upload(t, pixels, width, height, tex)) {
            tex_free(tex);
            tex.failed = true;
            rt_log("menu: upload of the %s texture failed", id == MENU_TEX_ART ? "letters and signs" : id == MENU_TEX_EFFECTS ? "effects" : id == MENU_TEX_OUTFITS ? "outfit cards" : "armor");
        }
    }
    return tex.set;
}

void menu_bg_release(void) {
    for (Shared &tex : shared) tex_free(tex), tex = {};
    tex_free();
    g.device = VK_NULL_HANDLE;
}

static void draw(const MenuTarget *t) {
    float W = (float)t->width, H = (float)t->height;
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const char *fit = cfg_value("TOTK_MENU_BG_FIT");
    float ia = (float)g.w / g.h, sa = W / H;
    ImVec2 p0(0, 0), p1(W, H), uv0(0, 0), uv1(1, 1);
    if (!strcmp(fit, "contain")) {   // the whole picture, black bars on the sides it does not reach
        dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, 255));
        if (ia > sa) {
            float h = W / ia;
            p0.y = (H - h) / 2, p1.y = p0.y + h;
        } else {
            float w = H * ia;
            p0.x = (W - w) / 2, p1.x = p0.x + w;
        }
    } else if (strcmp(fit, "stretch")) {   // cover, the default: fills the screen, the overhang cut off evenly
        if (ia > sa) {
            float u = sa / ia;
            uv0.x = (1 - u) / 2, uv1.x = uv0.x + u;
        } else {
            float v = ia / sa;
            uv0.y = (1 - v) / 2, uv1.y = uv0.y + v;
        }
    }
    dl->AddImage((ImTextureID)g.set, p0, p1, uv0, uv1);
    int dim = cfg_int("TOTK_MENU_BG_DIM");
    if (dim > 0) dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), IM_COL32(0, 0, 0, (dim > 100 ? 100 : dim) * 255 / 100));
}

void menu_bg_frame(const MenuTarget *t) {
    g_shown = 0;
    const char *file = cfg_value("TOTK_MENU_BG");
    bool off = !file || !*file || !strcmp(file, "off");
    int blur_px = cfg_int("TOTK_MENU_BG_BLUR");
    g.device = t->device;
    g.queue = t->queue;

    // A finished load: upload it when it still matches what is wanted, else drop it.
    if (g.job && g.job->done.load(std::memory_order_acquire)) {
        Job *j = g.job;
        g.job = NULL;
        bool current = !off && !strcmp(j->file, file) && j->blur == blur_px && j->screen_w == (int)t->width &&
                       j->screen_h == (int)t->height;
        if (current && j->px) {
            tex_free();
            if (tex_upload(t, j->px, j->w, j->h, g)) {
                snprintf(g.file, sizeof g.file, "%s", j->file);
                g.blur = j->blur, g.screen_w = j->screen_w, g.screen_h = j->screen_h, g.w = j->w, g.h = j->h;
                g.error[0] = 0;
                g.failed[0] = 0;
                rt_log("menu: background %s, %dx%d", g.file, g.w, g.h);
            } else {
                tex_free();
                snprintf(g.error, sizeof g.error, "%s: the GPU upload failed", j->file);
                snprintf(g.failed, sizeof g.failed, "%s", j->file);
                g.fail_blur = j->blur, g.fail_w = j->screen_w, g.fail_h = j->screen_h;
                rt_log("menu: background %s: the GPU upload failed", j->file);
            }
        } else if (current) {
            snprintf(g.error, sizeof g.error, "%s: %s", j->file, j->error);
            snprintf(g.failed, sizeof g.failed, "%s", j->file);
            g.fail_blur = j->blur, g.fail_w = j->screen_w, g.fail_h = j->screen_h;
            rt_log("menu: background %s: %s", j->file, j->error);
        }
        free(j->px);
        delete j;
    }

    if (off) {
        if (g.set) tex_free();
        g.error[0] = 0;
        g.failed[0] = 0;
        return;
    }
    bool loaded = g.set && !strcmp(g.file, file) && g.blur == blur_px && g.screen_w == (int)t->width &&
                  g.screen_h == (int)t->height;
    if (!loaded && !g.job) {
        bool same_failure = !strcmp(g.failed, file) && g.fail_blur == blur_px && g.fail_w == (int)t->width &&
                            g.fail_h == (int)t->height;
        if (!same_failure) {
            Job *j = new Job();
            snprintf(j->file, sizeof j->file, "%s", file);
            snprintf(j->path, sizeof j->path, "%s/%s", kDir, file);
            j->blur = blur_px, j->screen_w = (int)t->width, j->screen_h = (int)t->height;
            if (plat_thread_spawn(decode, j, "menu-bg", 0)) g.job = j;
            else delete j;
        }
    }
    // The picture in hand keeps showing while a new blur or size loads, so a slider drag does not flash the game.
    if (g.set) draw(t), g_shown = 1;
}
