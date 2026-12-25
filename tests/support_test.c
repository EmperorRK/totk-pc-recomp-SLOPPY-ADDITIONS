// The translator's own uniform block (runtime/vk_support.c): every field at the place the shaders read it, a new block
// only when it says something else, and the soft shadows' factors against slopes measured on the cascades themselves.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "memx.h"
#include "vk_color_grade.h"
#include "vk_support.h"
#include "vk_transient.h"

#define CHECK(x) ((x) ? (void)0 : (printf("line %d: %s\n", __LINE__, #x), exit(1)))
static int lines;
void rt_log(const char *f, ...) { (void)f, lines++; }
int vk_memx_mode = 1;
void vk_memx_bad(const char *f, int l, size_t n) { (void)f, (void)l, (void)n, abort(); }

// ---- settings
static unsigned version = 1;
static int soft, shadow = 2, asked_soft, asked_shadow;
static const char *own;
unsigned cfg_version(void) { return version; }
int cfg_int(const char *k) { return !strcmp(k, "TOTK_PCSS") ? asked_soft++, soft : !strcmp(k, "TOTK_SHADOW_SCALE") ? asked_shadow++, shadow : (abort(), 0); }
const char *cfg_get(const char *k) { CHECK(!strcmp(k, "TOTK_PCSS_K")); return own; }
static void set(int percent, const char *k) { soft = percent, own = k, version++; }

static int hdr;
static float grade = 5;
int vk_hdr_wanted(void) { return hdr; }
void vk_hdr_support(float o[4]) { for (int i = 0; i < 4; i++) o[i] = 100.0f + (float)i; }
void vk_color_support(float o[16]) { for (int i = 0; i < 16; i++) o[i] = grade + (float)i; }

// ---- the command buffer's memory
static uint8_t memory[1 << 20];
static uint32_t used, blocks;
static VkExec *owner;
VkTransient *vk_exec_transient(VkExec *ex) { CHECK(ex == owner); return (VkTransient *)memory; }
uint8_t *vkt_alloc(VkTransient *t, uint64_t n, VkBuffer *b, VkDeviceSize *at) {
    CHECK(t == (VkTransient *)memory && n == 1552);
    blocks++, *b = (VkBuffer)(uintptr_t)77, *at = used, used += 2048;
    CHECK(used <= sizeof memory);
    return memset(memory + *at, 0xee, n);
}

static VksuKept kept;
static float at(VkDescriptorBufferInfo i, int byte) { float f; memcpy(&f, memory + i.offset + byte, 4); return f; }
static int near_to(double a, double b, double part) { return fabs(a - b) <= part * fabs(b); }

// ---- the sun
static float c4[0x940 / 4];
static const float ENDS[4] = {6, 30, 120, 450};
static double place(int c, const double p[3], int row) {       // of a point in cascade c's map
    const float *m = c4 + 4 * (42 + 4 * c);
    double h[4];
    for (int r = 0; r < 4; r++) h[r] = m[4 * r] * p[0] + m[4 * r + 1] * p[1] + m[4 * r + 2] * p[2] + m[4 * r + 3];
    return h[row] / h[3];
}
static void slope(int c, double dist, double *uv, double *depth) {      // measured
    double len[3];
    for (int r = 0; r < 3; r++) {
        double sum = 0;
        for (int a = 0; a < 3; a++) {
            double p[3] = {0, 0, -dist}, q[3] = {0, 0, -dist}, e = 1e-3 * (1 + dist);
            p[a] += e, q[a] -= e;
            double d = (place(c, p, r) - place(c, q, r)) / (2 * e);
            sum += d * d;
        }
        len[r] = sqrt(sum);
    }
    *uv = sqrt(len[0] * len[1]), *depth = len[2];
}
static void make_sun(int seed) {
    srand((unsigned)seed);
    for (size_t i = 0; i < sizeof c4 / 4; i++) c4[i] = 1e9f;    // whatever else is in it must not be read
    for (int c = 0; c < 4; c++) {
        float *m = c4 + 4 * (42 + 4 * c), k = 0.1f / powf(4.0f, (float)c);
        for (int r = 0; r < 3; r++) for (int a = 0; a < 4; a++) m[4 * r + a] = k * ((float)(rand() % 2000) / 1000.0f - 1.0f) * (r == 2 ? 0.3f + 0.1f * (float)c : 1.0f);
        int warped = c || seed % 2;       // the first one is not, in the game
        m[12] = warped ? k * 0.02f : 0, m[13] = warped ? k * 0.01f : 0, m[14] = warped ? -k * 0.05f : 0, m[15] = 1;
        c4[4 * 58 + c] = ENDS[c];
    }
}
static void expect_sun(VkDescriptorBufferInfo b) {
    double uv[4], deep[4];
    for (int c = 0; c < 4; c++) {
        double u0, d0, u1, d1;
        slope(c, c ? ENDS[c - 1] : ENDS[0] / 2, &u0, &d0), slope(c, ENDS[c], &u1, &d1);
        uv[c] = sqrt(u0 * u1), deep[c] = sqrt(d0 * d1);
    }
    for (int c = 0; c < 4; c++) CHECK(near_to(at(b, 1456 + 4 * c), uv[c] / uv[1], 1e-3) && near_to(at(b, 1440 + 4 * c), uv[c] / deep[c] / (uv[1] / deep[1]), 1e-3));
}
static int plain_sun(VkDescriptorBufferInfo b) {
    for (int i = 0; i < 8; i++) if (at(b, 1440 + 4 * i) != 1) return 0;
    return 1;
}

int main(void) {
    static VkExec x;
    VkExec *ex = owner = &x;
    x.pass_w = 640, x.pass_h = 360;

    // every byte of the block
    VkDescriptorBufferInfo b = vksu_block(&kept, ex);
    CHECK(b.buffer == (VkBuffer)(uintptr_t)77 && b.range == 1552 && blocks == 1);
    for (int i = 0; i < 1552; i += 4) {
        float want = i == 144 ? 2.0f / 640 : i == 148 ? 2.0f / 360 : i == 160 ? 640 : i == 164 ? 360 : i >= 192 && i < 1360 ? (i % 16 ? 0 : 1) : i == 1392 ? 1
                   : i == 1412 ? 0.35f / 960 : i == 1416 ? 5.0f / 960 : i == 1420 ? 4.0f / 960 : i == 1424 ? 0.5f : i >= 1440 && i < 1472 ? 1
                   : i >= 1488 ? 5.0f + (float)(i - 1488) / 4 : 0;
        CHECK(at(b, i) == want);
    }

    // the size: the viewport's in a pass that has one, larger with the pass's targets
    x.vp[0][2] = 100, x.vp[0][3] = 50, x.has_vp = 1, b = vksu_block(&kept, ex), CHECK(at(b, 160) == 640 && blocks == 1);
    x.in_pass = 1, b = vksu_block(&kept, ex), CHECK(at(b, 160) == 100 && at(b, 164) == 50 && at(b, 144) == 2.0f / 100 && at(b, 148) == 2.0f / 50 && blocks == 2);
    x.pass_scale = 1, vksu_block(&kept, ex), CHECK(blocks == 2);
    x.pass_scale = 3, b = vksu_block(&kept, ex), CHECK(at(b, 160) == 300 && at(b, 164) == 150);
    x.has_vp = 0, b = vksu_block(&kept, ex), CHECK(at(b, 160) == 640 && at(b, 164) == 360);
    x.pass_w = x.pass_h = 0, b = vksu_block(&kept, ex), CHECK(at(b, 144) == 0 && at(b, 148) == 0 && at(b, 160) == 0);
    x.pass_w = 640, x.pass_h = 360, x.pass_scale = 0;
    x.point_size = 7, b = vksu_block(&kept, ex), CHECK(at(b, 1392) == 7);
    x.point_size = 0, b = vksu_block(&kept, ex), CHECK(at(b, 1392) == 1);

    // the same again: the last one; for a new command buffer a new one
    uint32_t n = blocks;
    VkDescriptorBufferInfo c = vksu_block(&kept, ex);
    CHECK(blocks == n && c.offset == b.offset && c.buffer == b.buffer && c.range == b.range);
    vksu_forget(&kept), c = vksu_block(&kept, ex), CHECK(blocks == n + 1 && c.offset != b.offset && !memcmp(memory + b.offset, memory + c.offset, 1552));
    grade = 9, hdr = 1;
    vksu_forget(&kept), c = vksu_block(&kept, ex), CHECK(at(c, 1488) == 9 && at(c, 1548) == 24 && at(c, 1472) == 100 && at(c, 1484) == 103);

    // soft shadows: read again when a setting changed, and only then
    n = (uint32_t)asked_soft, lines = 0;
    vksu_block(&kept, ex), CHECK((uint32_t)asked_soft == n && !lines);
    set(100, NULL), b = vksu_block(&kept, ex), CHECK(at(b, 1408) == 0.025f && asked_soft == (int)n + 1 && lines == 1 && plain_sun(b));
    set(50, ""), b = vksu_block(&kept, ex), CHECK(near_to(at(b, 1408), 0.0125, 1e-6) && lines == 2);
    set(200, "0.5"), b = vksu_block(&kept, ex), CHECK(at(b, 1408) == 1);
    set(900, "0.5"), b = vksu_block(&kept, ex), CHECK(at(b, 1408) == 1 && lines == 3);
    set(-5, NULL), b = vksu_block(&kept, ex), CHECK(at(b, 1408) == 0);

    // the cascades
    p_bind_buf *cam = &x.ubo[1][1];
    for (int seed = 1; seed < 40; seed++) {
        make_sun(seed), cam->addr = (uintptr_t)c4, cam->size = 0x940;
        set(0, NULL), CHECK(plain_sun(vksu_block(&kept, ex)));
        set(100, NULL), expect_sun(vksu_block(&kept, ex));
        cam->size = 0x930, CHECK(plain_sun(vksu_block(&kept, ex))), cam->size = 0x940;
    }
    expect_sun(vksu_block(&kept, ex));
    cam->addr = 0, CHECK(plain_sun(vksu_block(&kept, ex))), cam->addr = (uintptr_t)c4;
    // the answer is kept until the first row, the ends or the address change
    expect_sun(b = vksu_block(&kept, ex)), n = blocks;
    float was = c4[4 * 46], first = c4[4 * 42];
    c4[4 * 46] *= 3, c = vksu_block(&kept, ex), CHECK(blocks == n && c.offset == b.offset);
    static float other[0x940 / 4];
    memcpy(other, c4, sizeof c4), cam->addr = (uintptr_t)other, c = vksu_block(&kept, ex), CHECK(blocks == n + 1), expect_sun(c);
    cam->addr = (uintptr_t)c4, vksu_block(&kept, ex);
    c4[4 * 46] = was, c4[4 * 42] = first * 1.5f, expect_sun(vksu_block(&kept, ex));
    c4[4 * 42] = first, expect_sun(vksu_block(&kept, ex));
    c4[4 * 58 + 3] = 460, c = vksu_block(&kept, ex), CHECK(!near_to(at(c, 1456 + 12), at(b, 1456 + 12), 1e-6)), c4[4 * 58 + 3] = 450;
    // and what makes no sense leaves all at 1
    static const struct { int row, col; float v; } odd[] = {{58, 0, 0}, {58, 1, 6}, {58, 2, 20}, {58, 3, 2e5f}, {58, 3, NAN}, {42 + 15, 3, -100}, {42 + 3, 3, 0}, {42 + 7, 2, 10}};
    for (size_t i = 0; i < sizeof odd / sizeof *odd; i++) {
        make_sun(3);
        c4[4 * odd[i].row + odd[i].col] = odd[i].v, c4[4 * 42] += 1e-3f * (float)(i + 1), CHECK(plain_sun(vksu_block(&kept, ex)));
    }
    for (int k = 0; k < 4; k++) {               // flat, and far too steep, in one cascade
        make_sun(4), c4[4 * 42] += 0.01f * (float)(k + 1);
        for (int a = 0; a < 3; a++) for (int r = 0; r < 2; r++) c4[4 * (42 + 4 * (k & 1 ? 2 : 0) + (k & 2 ? 2 : r)) + a] *= k & 1 ? 1e6f : 0;
        CHECK(plain_sun(vksu_block(&kept, ex)));
    }
    for (int k = 0; k < 4; k++) {               // the same in all of them: uv, then depth
        make_sun(3);
        for (int c = 0; c < 4; c++) for (int r = k & 1 ? 2 : 0; r < (k & 1 ? 3 : 2); r++) for (int a = 0; a < 4; a++) c4[4 * (42 + 4 * c + r) + a] *= k & 2 ? 1e9f : 1e-9f;
        c4[4 * 58] += 0.01f * (float)(k + 1), CHECK(plain_sun(vksu_block(&kept, ex)));
    }
    make_sun(3), expect_sun(vksu_block(&kept, ex));
    CHECK(asked_shadow == 1);

    // two threads' blocks know nothing of each other
    static VksuKept second;
    n = blocks, vksu_block(&second, ex), CHECK(blocks == n + 1), vksu_block(&kept, ex), CHECK(blocks == n + 1);
    printf("ok\n");
    return 0;
}
