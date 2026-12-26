// Test of runtime/vk_fsr.c and of the images of runtime/vk_own_image.c on a pretended GPU: when FSR scales, what each pass
// is told, that every picture is waited for (fake_vulkan.h), and that a refusal of the driver leaves nothing.
//   fsr_test [random <seed>] [trace]
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fsr_easu_spv.h"
#include "fsr_rcas_spv.h"
#include "host.h"
#include "vk.h"
#ifdef FSR_SRC   // another file in place of runtime/vk_fsr.c
#include FSR_SRC
#endif

#define CHECK(c, ...) ((c) ? (void)0 : wrong(__LINE__, __VA_ARGS__))
static uint32_t seed = 1;
static uint32_t rnd(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }
static char said[1 << 14];
static size_t said_n;
static _Noreturn void wrong(int line, const char *f, ...) {
    va_list a;
    va_start(a, f);
    printf("line %d: ", line), vprintf(f, a), printf("\n%s", said);
    va_end(a);
    exit(1);
}
void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (said_n > sizeof said - 2048) said_n = 0;
    said_n += (size_t)vsnprintf(said + said_n, 1024, f, a);
    va_end(a);
    said[said_n++] = '\n', said[said_n] = 0;
}
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
static const char *upscaler = "fsr";
static int sharpness = 50;
const char *cfg_value(const char *n) { CHECK(!strcmp(n, "TOTK_UPSCALER"), "asked for %s", n); return upscaler; }
int cfg_int(const char *n) { CHECK(!strcmp(n, "TOTK_SHARPNESS"), "asked for %s", n); return sharpness; }
#include "fake_vulkan.h"

static uint32_t wide, high;   // of the pictures the passes write
static int passes;
static void fake_dispatched(uint32_t x, uint32_t y, uint32_t z) { passes++; CHECK(x == (wide + 15) / 16 && y == (high + 15) / 16 && z == 1, "%u x %u groups for %u x %u", x, y, wide, high); }

// One present of the game's image `from`; the swapchain image is ready to be copied into, as the present leaves it.
static int shown(int slot, int from, VkFormat fmt, int sw, int sh, const int crop[4], const int out[4]) {
    noted_n = 0, noted[0] = 0, passes = 0, wide = (uint32_t)out[2], high = (uint32_t)out[3];
    const VkImage src = fake_game(from, VK_IMAGE_LAYOUT_GENERAL), dst = (VkImage)(uintptr_t)(FAKE_MOST + 100);
    fake_img[FAKE_MOST + 100].layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, fake_img[FAKE_MOST + 100].ready = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    fake_img[FAKE_MOST + 100].sees = VK_ACCESS_2_TRANSFER_WRITE_BIT, fake_img[FAKE_MOST + 100].wrote = 0, fake_img[FAKE_MOST + 100].used = 0;
    const int did = vk_fsr_record((VkCommandBuffer)8, (unsigned)slot, src, fmt, sw, sh, crop, dst, out);
    if (!did) { CHECK(!noted_n, "commands without a picture:\n%s", noted); fake_img[FAKE_MOST + from].used = 0; return 0; }
    const int s = sharpness < 0 ? 0 : sharpness > 100 ? 100 : sharpness;
    CHECK(passes == (s ? 2 : 1), "%d passes at sharpness %d", passes, sharpness);
    float p[8] = {(float)crop[2], (float)crop[3], (float)sw, (float)sh, (float)out[2], (float)out[3], (float)crop[0], (float)crop[1]};
    char want[512];
    uint32_t bits[8];
    memcpy(bits, p, 32);
    sprintf(want, "bind 1 shader %d\narg 0 game%d view %d layout 1 sampler %d\narg 1 own%dx%d/97 view %d layout 1 sampler 0\n %x %x %x %x %x %x %x %x\n", (int)sizeof fsr_easu_spv, from,
            fmt * 16 + VK_COMPONENT_SWIZZLE_ONE, VK_FILTER_LINEAR * 16 + VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, out[2], out[3], 97 * 16, bits[0], bits[1], bits[2], bits[3], bits[4], bits[5], bits[6], bits[7]);
    CHECK(strstr(noted, want), "EASU: wanted\n%sin\n%s", want, noted);
    const float r[8] = {(float)out[2], (float)out[3], (float)(100 - s) / 50.0f};
    memcpy(bits, r, 32);
    sprintf(want, "bind 1 shader %d\narg 0 own%dx%d/97 view %d layout 1 sampler 18\narg 1 own%dx%d/97 view %d layout 1 sampler 0\n %x %x %x 0 0 0 0 0\n", (int)sizeof fsr_rcas_spv, out[2], out[3], 97 * 16, out[2], out[3], 97 * 16, bits[0], bits[1], bits[2]);
    CHECK(!s || strstr(noted, want), "RCAS: wanted\n%sin\n%s", want, noted);
    sprintf(want, "blit own%dx%d/97 0,0 %d,%d to game100 %d,%d %d,%d filter 0\n", out[2], out[3], out[2], out[3], out[0], out[1], out[0] + out[2], out[1] + out[3]);
    CHECK(fake_from == fake_out, "not the last picture is shown");
    CHECK(strstr(noted, want), "copy: wanted\n%sin\n%s", want, noted);
    CHECK(fake_img[FAKE_MOST + from].ready == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT && !fake_img[FAKE_MOST + from].used, "the game may draw into the picture while it is read");
    return 1;
}
static const int crop[4] = {10, 20, 1600, 900}, big[4] = {0, 60, 2560, 1440};
static const VkFormat RGBA8 = VK_FORMAT_R8G8B8A8_SRGB;

static void cases(void) {
    vk_fsr_release();   // nothing was made yet
    CHECK(shown(0, 0, RGBA8, 1920, 1080, crop, big) == 1 && fake_live == 2 + 1 + 2 + 4 + 1 && !fake_idles, "%d things", fake_live);
    CHECK(strstr(said, "ready for the present\n") && strstr(said, "upscales 1600x900 to 2560x1440 (sharpness 50)\n"), "what the log says");
    said_n = 0, said[0] = 0;
    for (int i = 1; i < 30; i++) CHECK(shown(i, i % 3, RGBA8, 1920, 1080, crop, big), "frame %d", i);
    CHECK(!said_n && fake_live == 9 + 8 && !fake_idles, "%d things after 30 frames", fake_live);
    static const struct { const char *up; VkFormat fmt; int out[4], yes; } when[] = {
        {"bilinear", RGBA8, {0, 0, 2560, 1440}, 0}, {"fsr", VK_FORMAT_UNDEFINED, {0, 0, 2560, 1440}, 0}, {"fsr", RGBA8, {0, 0, 1600, 900}, 0},
        {"fsr", RGBA8, {0, 0, 1601, 900}, 1}, {"fsr", RGBA8, {0, 0, 1600, 901}, 1}, {"fsr", RGBA8, {0, 0, 1600, 902}, 1}, {"fsr", RGBA8, {0, 0, 1500, 901}, 1}, {"fsr", RGBA8, {0, 0, 1280, 720}, 0}};
    for (int i = 0; i < 8; i++) upscaler = when[i].up, CHECK(shown(0, 0, when[i].fmt, 1920, 1080, crop, when[i].out) == when[i].yes, "case %d", i);
    CHECK(fake_idles > 0, "another size waits for the frames before it");
    upscaler = "fsr";
    CHECK(shown(0, 0, RGBA8, 1920, 1080, crop, big), "the size from before");
    fake_step = 0, fake_fail = 1;
    CHECK(!shown(0, 0, RGBA8, 1920, 1080, crop, (int[4]){0, 0, 3000, 1700}), "no memory for a larger picture");
    fake_fail = 0;
    CHECK(shown(0, 0, RGBA8, 1920, 1080, crop, big), "smaller again");
    static const int sharp[] = {-5, 0, 1, 25, 100, 130};
    for (int i = 0; i < 6; i++) sharpness = sharp[i], CHECK(shown(i, 0, RGBA8, 1920, 1080, crop, big), "sharpness %d", sharp[i]);
    vk_fsr_release();
    CHECK(!fake_live, "%d things are left", fake_live);
    // Anything may fail: then the present scales, and the next frame tries the pictures again but not the pipelines.
    for (int i = 1; i <= 12; i++) {
        fake_step = 0, fake_fail = i, fake_idles = 0;
        CHECK(!shown(0, 0, RGBA8, 1920, 1080, crop, big), "failure %d", i);
        fake_fail = 0;
        CHECK(shown(0, 0, RGBA8, 1920, 1080, crop, big) == (i > 7), "after failure %d", i);
        vk_fsr_release();
        CHECK(!fake_live, "failure %d leaves %d things", i, fake_live);
    }
    fake_no_push = 1;
    CHECK(!shown(0, 0, RGBA8, 1920, 1080, crop, big), "no push descriptors");
    vk_fsr_release(), fake_no_push = 0;
}

int main(int n, char **v) {
    const int trace = !strcmp(v[n - 1], "trace");
    ctx.device = (VkDevice)(uintptr_t)0x100;
    if (n < 3 || strcmp(v[1], "random")) { cases(); return 0; }
    seed = (uint32_t)atoi(v[2]) * 2654435761u;
    int out[4] = {0, 0, 1920, 1080};
    for (int i = 0; i < 300; i++) {
        if (rnd(12) == 0) out[0] = (int)rnd(100), out[1] = (int)rnd(100), out[2] = 1 + (int)rnd(4000), out[3] = 1 + (int)rnd(2200);
        if (rnd(10) == 0) sharpness = (int)rnd(140) - 20;
        if (rnd(30) == 0) upscaler = rnd(4) ? "fsr" : "bilinear";
        if (rnd(60) == 0) vk_fsr_release();
        const int c[4] = {(int)rnd(50), (int)rnd(50), 1 + (int)rnd(1920), 1 + (int)rnd(1080)};
        const int did = shown(i, (int)rnd(3), rnd(9) ? RGBA8 : VK_FORMAT_R16G16B16A16_SFLOAT, 1920, 1080, c, out);
        if (trace) printf("%d\n%s", did, did ? noted : "");
    }
    vk_fsr_release();
    CHECK(!fake_live, "%d things are left", fake_live);
}
