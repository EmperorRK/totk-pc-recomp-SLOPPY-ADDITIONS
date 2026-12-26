// Which frames drew into a target (runtime/vk_drawn.c) and the images drawn into in place of others (runtime/vk_standin.c)
// on their own: tables that are full, memory that runs out, what goes with its texture. exec_test.c has them at work.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_drawn.h"
#include "vk_exec.h"
#include "vk_standin.h"

#define CHECK(c) ((c) ? (void)0 : (printf("standin_test.c:%d: %s\n", __LINE__, #c), fflush(stdout), _Exit(1)))

void rt_log(const char *f, ...) { (void)f; }
void rt_fatal(const char *f, ...) { printf("%s\n", f); _Exit(1); }
static VkCtx context;
VkCtx *vk_ctx(void) { return &context; }
static int images, views, uploads, out_of_memory, out_of_views, at_once;
static uintptr_t names = 1;
VkResult vmaCreateImage(VmaAllocator m, const VkImageCreateInfo *c, const VmaAllocationCreateInfo *a, VkImage *i, VmaAllocation *mem, VmaAllocationInfo *info) {
    (void)m, (void)a, (void)c;
    if (out_of_memory) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    if (info) info->size = 1;
    images++, *i = (VkImage)names, *mem = (VmaAllocation)names++;
    return VK_SUCCESS;
}
void vk_defer_image(VkImage i, VmaAllocation a) { CHECK((uintptr_t)i == (uintptr_t)a); images--; }
void vmaDestroyImage(VmaAllocator m, VkImage i, VmaAllocation a) { (void)m; vk_defer_image(i, a), at_once++; }
VkResult vkCreateImageView(VkDevice d, const VkImageViewCreateInfo *c, const VkAllocationCallbacks *a, VkImageView *v) {
    (void)d, (void)a, (void)c;
    if (out_of_views) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    views++, *v = (VkImageView)names++;
    return VK_SUCCESS;
}
void vk_defer_view(VkImageView v) { CHECK(v); views--; }
void vkDestroyImageView(VkDevice d, VkImageView v, const VkAllocationCallbacks *a) { (void)d, (void)a; vk_defer_view(v), at_once++; }
static VkImage other_maker;   // another thread makes the same stand-in while this one is at it
VkCommandBuffer vk_upload_begin(void) {
    uploads++;
    if (other_maker) {
        VkTexImage t = {.image = other_maker, .type = VK_IMAGE_TYPE_2D, .width = 64, .height = 64, .layers = 2, .levels = 1};
        StandIn s;
        other_maker = VK_NULL_HANDLE;
        CHECK(standin_for(&t, 0, VK_FORMAT_R16G16B16A16_UINT, 0, 1, &s));
    }
    return (VkCommandBuffer)3;
}
void vk_upload_end(void) { uploads--; }
static int commands;
void vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) { (void)cb, (void)d; commands++; }
void vkCmdCopyImage(VkCommandBuffer cb, VkImage a, VkImageLayout la, VkImage b, VkImageLayout lb, uint32_t n, const VkImageCopy *r) { (void)cb, (void)a, (void)la, (void)b, (void)lb, (void)n, (void)r; commands++; }

#define FORMAT VK_FORMAT_R16G16B16A16_UINT
static VkTexImage texture(uintptr_t name) { return (VkTexImage){.image = (VkImage)name, .type = VK_IMAGE_TYPE_2D, .width = 64, .height = 32, .layers = 6, .levels = 7}; }

static void stand_ins(void) {
    StandIn a, b;
    VkTexImage t = texture(1 << 20);
    CHECK(standin_for(&t, 1, FORMAT, 0, 6, &a) && a.width == 8 && a.height == 4 && images == 1 && views == 1);
    CHECK(standin_for(&t, 1, FORMAT, 2, 1, &b) && b.image == a.image && b.view != a.view && images == 1 && views == 2);
    CHECK(standin_for(&t, 1, FORMAT, 0, 6, &b) && b.view == a.view && views == 2);
    CHECK(standin_for(&t, 1, VK_FORMAT_R32G32_UINT, 0, 6, &b) && b.image != a.image && images == 2);
    commands = 0;
    CHECK(standin_return((VkCommandBuffer)3, a.image, 0, 1) == 3 && commands == 3);
    CHECK(standin_return((VkCommandBuffer)3, (VkImage)9999, 0, 1) == 0 && commands == 3);
    // Dropped: the texture's stand-ins go, nobody else's, and it gets no new one.
    VkTexImage u = texture(2 << 20);
    CHECK(standin_for(&u, 0, FORMAT, 0, 1, &b) && images == 3);
    vk_exec_bc_gone(t.image);
    CHECK(images == 1 && views == 1 && !standin_return((VkCommandBuffer)3, a.image, 0, 1) && standin_return((VkCommandBuffer)3, b.image, 0, 1));
    t.gone = 1;
    CHECK(!standin_for(&t, 1, FORMAT, 0, 6, &a) && images == 1);
    // No memory, then another try
    out_of_memory = 1, t.gone = 0;
    CHECK(!standin_for(&t, 1, FORMAT, 0, 6, &a) && images == 1);
    out_of_memory = 0;
    CHECK(standin_for(&t, 1, FORMAT, 0, 6, &a) && images == 2);
    vk_exec_bc_gone(t.image);
    // Two threads at once: one is kept, and both get it
    VkTexImage v = texture(3 << 20);
    other_maker = v.image;
    CHECK(standin_for(&v, 0, FORMAT, 0, 1, &a) && images == 2 && standin_for(&v, 0, FORMAT, 0, 1, &b) && a.image == b.image);
    // The table is full: no more, and those in it stay
    int n = 0;
    while (n < 1000) {
        VkTexImage w = texture((uintptr_t)(4 << 20) + (uintptr_t)n);
        if (!standin_for(&w, 0, FORMAT, 0, 1, &a)) break;
        n++;
    }
    CHECK(n == 126 && images == 128 && standin_for(&u, 0, FORMAT, 0, 1, &b));
    // Another thread takes the last place while this one makes its image
    vk_exec_bc_gone((VkImage)(uintptr_t)(4 << 20)), other_maker = (VkImage)(uintptr_t)(4 << 20);
    VkTexImage late = texture(5 << 20);
    CHECK(images == 127 && !standin_for(&late, 0, FORMAT, 0, 1, &a) && images == 128 && standin_for(&u, 0, FORMAT, 0, 1, &b));
    for (int i = 0; i < n; i++) vk_exec_bc_gone((VkImage)((uintptr_t)(4 << 20) + (uintptr_t)i));
    vk_exec_bc_gone(u.image), vk_exec_bc_gone(v.image);
    CHECK(!images && !views && !uploads);
}

static void empty_slots(void) {
    VkImageView a = standin_empty(100, 50, 1, 1);
    CHECK(a && a == standin_empty(100, 50, 1, 1) && a == standin_empty(20, 50, 1, 1) && images == 1);
    CHECK(a != standin_empty(100, 50, 1, 4) && a != standin_empty(101, 50, 1, 1) && a != standin_empty(100, 51, 1, 1) && a != standin_empty(100, 50, 2, 1) && images == 5);
    out_of_views = 1;
    CHECK(!standin_empty(300, 300, 1, 1) && images == 5);
    out_of_views = 0, out_of_memory = 1;
    CHECK(!standin_empty(300, 300, 1, 1) && images == 5);
    out_of_memory = 0;
    int n = 5;
    while (n < 1000 && standin_empty(1000 + (uint32_t)n, 1000, 1, 1)) n++;
    CHECK(n == 24 && a == standin_empty(1, 1, 1, 1));
    at_once = 0;
    vk_exec_null_attach_release();
    CHECK(!images && !views && !uploads && at_once == 48);
    CHECK(standin_empty(100, 50, 1, 1) && images == 1);   // a new device
    vk_exec_null_attach_release();
}

static void frames(void) {
    VkImage a = (VkImage)77;
    CHECK(!drawn_before(a, 0, 0, 5));
    drawn_note(a, 0, 0, 5);
    CHECK(!drawn_before(a, 0, 0, 5) && drawn_before(a, 0, 0, 6) == 5 && drawn_before(a, 0, 0, 9) == 5);
    CHECK(!drawn_before(a, 1, 0, 9) && !drawn_before(a, 0, 1, 9) && !drawn_before((VkImage)78, 0, 0, 9));
    drawn_note(a, 0, 0, 7), drawn_note(a, 0, 0, 7);
    CHECK(drawn_before(a, 0, 0, 7) == 5 && drawn_before(a, 0, 0, 8) == 7);
    // Levels and slices of one image that meet in a row of the table are told apart.
    for (uint32_t i = 0; i < 2000; i++) drawn_note((VkImage)78, i, 0, 8), drawn_note((VkImage)79, 0, i, 8);
    for (uint32_t i = 2000; i < 4000; i++) CHECK(!drawn_before((VkImage)78, i, 0, 9) && !drawn_before((VkImage)79, 0, i, 9));
    // A frame draws into many targets while others come once and never again: those of every frame are remembered.
    enum { EVERY = 300 };
    for (uint64_t f = 10; f < 60; f++) {
        for (uint32_t i = 0; i < EVERY; i++) {
            if (f > 10) CHECK(drawn_before((VkImage)(uintptr_t)(0x100000 + 0x40 * i), i % 3, i % 5, f) == f - 1);
            drawn_note((VkImage)(uintptr_t)(0x100000 + 0x40 * i), i % 3, i % 5, f);
        }
        for (uint32_t i = 0; i < 100; i++) drawn_note((VkImage)(uintptr_t)(0x9000000 + f * 0x10000 + 0x40 * i), 0, 0, f);
    }
    for (uint32_t i = 0; i < 40000; i++) drawn_note((VkImage)(uintptr_t)(0x20000000 + 0x40 * i), 0, 0, 60);
    CHECK(!drawn_before(a, 0, 0, 60));   // the oldest went
}

int main(void) {
    stand_ins(), empty_slots(), frames();
    printf("stand-ins, empty slots and frames\n");
    return 0;
}
