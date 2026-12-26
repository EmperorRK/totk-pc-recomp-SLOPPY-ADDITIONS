// support_block.c against settings, colours and transient memory of its own: what the block holds, when a new one is made, and
// the cascades of maps whose sizes are known.
#include "../runtime/support_block.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../runtime/vk_shader_sel.h"
#include "../runtime/vk_transient.h"
#define CHECK(x) ((x) ? (void)0 : (printf("line %d: %s\n", __LINE__, #x), exit(1)))

static int pcss, shadow_scale = 2, hdr, made, logs;
static const char *factor;
static unsigned version = 1;
static uint8_t memory[256][2048];
static char said[512];
unsigned cfg_version(void) { return version; }
int cfg_int(const char *k) { return strcmp(k, "TOTK_PCSS") ? (CHECK(!strcmp(k, "TOTK_SHADOW_SCALE")), shadow_scale) : pcss; }
const char *cfg_get(const char *k) { CHECK(!strcmp(k, "TOTK_PCSS_K")); return factor; }
int vk_hdr_wanted(void) { return hdr; }
void vk_hdr_support(float o[4]) { for (int i = 0; i < 4; i++) o[i] = 10.0f + (float)i; }
void vk_color_support(float o[16]) { for (int i = 0; i < 16; i++) o[i] = 100.0f + (float)i; }
VkTransient *vk_exec_transient(VkExec *ex) { return (VkTransient *)ex; }
uint8_t *vkt_alloc(VkTransient *t, uint64_t size, VkBuffer *b, VkDeviceSize *off) {
    CHECK(t && size == 1552 && made < 256);
    *b = (VkBuffer)(uintptr_t)(made + 1), *off = 256u * (unsigned)made;
    return memset(memory[made++], 0xcc, 2048);
}
void rt_log(const char *f, ...) { va_list a; va_start(a, f), vsnprintf(said, sizeof said, f, a), va_end(a), logs++; }
void rt_fatal(const char *f, ...) { puts(f), exit(3); }

static VkExec ex;
static VkSupport *s;
static float camera[0x940 / 4];

// The block for ex as it is; what: 1 a new one was made
static const float *block(int *fresh) {
    int before = made;
    VkDescriptorBufferInfo i = sup_block(s, &ex);
    *fresh = made - before;
    CHECK(i.range == 1552 && i.offset == 256 * ((uintptr_t)i.buffer - 1));
    return (const float *)memory[(uintptr_t)i.buffer - 1];
}
#define AT(b, byte, x) (CHECK((byte) % 4 == 0), fabsf((b)[(byte) / 4] - (float)(x)) <= 1e-5f * fabsf((float)(x)))

// Cascade c spans 1 / uv metres across and 1 / deep metres in depth, seen along a tilted axis; warp: how much further away
// takes less of the map
static void cascade(int c, float uv, float deep, float end, float warp) {
    float *m = camera + 4 * (42 + 4 * c);
    const float row[16] = {0.6f * uv, 0, 0.8f * uv, 0.5f, 0, uv, 0, 0.5f, 0.8f * deep, 0, -0.6f * deep, 0.3f, 0, 0, -warp, 1};
    memcpy(m, row, sizeof row), camera[4 * 58 + c] = end;
}
static void sun(void) {
    static const float uv[4] = {0.05f, 0.0125f, 0.003f, 0.0008f}, deep[4] = {0.01f, 0.004f, 0.002f, 0.0005f}, end[4] = {8, 30, 120, 450};
    for (int c = 0; c < 4; c++) cascade(c, uv[c], deep[c], end[c], 0);
}

int main(void) {
    int fresh;
    s = sup_new();
    ex.pass_w = 1280, ex.pass_h = 720;
    const float *b = block(&fresh);
    // Everything there is, and zeros elsewhere
    CHECK(fresh == 1 && AT(b, 144, 2.0 / 1280) && AT(b, 148, 2.0 / 720) && AT(b, 160, 1280) && AT(b, 164, 720) && AT(b, 1392, 1));
    CHECK(b[1408 / 4] == 0 && AT(b, 1412, 0.35 / 960) && AT(b, 1416, 5.0 / 960) && AT(b, 1420, 4.0 / 960) && AT(b, 1424, 0.5));
    for (int i = 0; i < 73; i++) CHECK(b[(192 + 16 * i) / 4] == 1 && !b[(196 + 16 * i) / 4] && !b[(204 + 16 * i) / 4]);
    for (int i = 0; i < 8; i++) CHECK(b[1440 / 4 + i] == 1);
    for (int i = 0; i < 16; i++) CHECK(b[1488 / 4 + i] == 100 + i);
    for (int i = 0; i < 1552 / 4; i++)
        if (i < 36 || (i >= 38 && i < 40) || (i >= 42 && i < 48) || (i >= 340 && i != 348 && i < 352) || (i > 356 && i < 360) || (i >= 368 && i < 372)) CHECK(b[i] == 0);
    CHECK(((const uint8_t *)b)[1552] == 0xcc);
    // A new one only when something moved, or the command buffer is new
    block(&fresh), CHECK(!fresh);
    sup_forget(s), hdr = 1, b = block(&fresh), CHECK(fresh == 1 && b[1472 / 4] == 10 && b[1484 / 4] == 13), hdr = 0;
    ex.point_size = 3, b = block(&fresh), CHECK(fresh == 1 && AT(b, 1392, 3));
    ex.point_size = -1, b = block(&fresh), CHECK(fresh == 1 && AT(b, 1392, 1));
    // The game's viewport counts only in a pass, times the pass's scale
    ex.vp[0][2] = 100, ex.vp[0][3] = -50, ex.has_vp = 1, ex.pass_scale = 3, block(&fresh), CHECK(!fresh);
    ex.in_pass = 1, b = block(&fresh), CHECK(fresh == 1 && AT(b, 160, 300) && AT(b, 164, -150) && AT(b, 144, 2.0 / 300) && b[148 / 4] == 0);
    ex.pass_scale = 0, b = block(&fresh), CHECK(fresh && AT(b, 160, 100));
    ex.has_vp = 0, b = block(&fresh), CHECK(fresh && AT(b, 160, 1280));
    ex.pass_w = 0, b = block(&fresh), CHECK(fresh && !b[144 / 4]), ex.pass_w = 1280;

    // Soft shadows: the setting is read when a setting changed
    p_bind_buf *c4 = &ex.ubo[NVN_STAGE_FS][1];
    pcss = 100, block(&fresh), logs = 0, version++, b = block(&fresh), CHECK(fresh && AT(b, 1408, 0.025) && logs == 1 && b[1440 / 4] == 1);
    pcss = 900, version++, b = block(&fresh), CHECK(AT(b, 1408, 0.05));
    pcss = -4, version++, b = block(&fresh), CHECK(b[1408 / 4] == 0);
    pcss = 50, factor = "0.5", version++, b = block(&fresh), CHECK(AT(b, 1408, 0.25));
    version++, factor = "", logs = 0, b = block(&fresh), CHECK(AT(b, 1408, 0.0125) && logs == 1), version++, block(&fresh), CHECK(!fresh && logs == 1);
    // Cascades of the camera block, and only of one of its size
    sun();
    c4->addr = (uintptr_t)camera, c4->size = 0x930, block(&fresh), CHECK(!fresh);
    c4->size = 0x940, logs = 0, b = block(&fresh), CHECK(fresh && logs == 1);
    CHECK(AT(b, 1456, 4) && b[1460 / 4] == 1 && AT(b, 1464, 0.24) && AT(b, 1468, 0.064));
    CHECK(AT(b, 1440, 5 / 3.125) && b[1444 / 4] == 1 && AT(b, 1448, 1.5 / 3.125) && AT(b, 1452, 1.6 / 3.125));
    block(&fresh), CHECK(!fresh && logs == 1);
    // The answer is kept while neither the first cascade nor the ends move
    camera[4 * 46] *= 2, block(&fresh), CHECK(!fresh);
    camera[4 * 42] *= 1.01f, block(&fresh), CHECK(fresh && logs == 1);
    sun(), camera[4 * 58 + 3] = 460, block(&fresh), CHECK(fresh);
    static float other[0x940 / 4];
    memcpy(other, camera, sizeof other), other[4 * 50 + 2] *= 2;
    c4->addr = (uintptr_t)other, block(&fresh), CHECK(fresh);
    c4->addr = 0, b = block(&fresh), CHECK(fresh && b[1456 / 4] == 1);
    pcss = 0, version++, c4->addr = (uintptr_t)camera, b = block(&fresh), CHECK(b[1440 / 4] == 1);

    // Warped maps: the rate is the geometric mean of both ends
    float d[4], g[4];
    sun(), CHECK(sup_cascades(camera, d, g) && fabsf(g[0] - 4) < 1e-4f);
    cascade(2, 0.003f, 0.002f, 120, 0.01f);     // w = 1 + 0.01 away: at 30 and 120 metres 1.3 and 2.2, w's slope works on u, v and depth
    CHECK(sup_cascades(camera, d, g));
    double at[2] = {30, 120}, across = 1, deep = 1;
    for (int k = 0; k < 2; k++) {
        double e = 1e-3, z = -at[k], len[3];
        for (int r = 0; r < 3; r++) {
            const float *m = camera + 4 * (50 + r), *w = camera + 4 * 53;
            double sum = 0;
            for (int x = 0; x < 3; x++) {
                double p[3] = {0, 0, z}, q[3] = {0, 0, z};
                p[x] += e, q[x] -= e;
#define V(m, p) ((double)m[0] * p[0] + (double)m[1] * p[1] + (double)m[2] * p[2] + (double)m[3])
                double slope = (V(m, p) / V(w, p) - V(m, q) / V(w, q)) / (2 * e);
                sum += slope * slope;
            }
            len[r] = sqrt(sum);
        }
        across *= sqrt(len[0] * len[1]), deep *= len[2];
    }
    CHECK(fabs(g[2] - sqrt(across) / 0.0125) < 1e-4 && fabs(d[2] - sqrt(across) / sqrt(deep) / 3.125) < 1e-4);
    // No cascades: all ones
#define NONE(change) do { sun(); change; d[0] = g[3] = 9; CHECK(!sup_cascades(camera, d, g)); \
        for (int i = 0; i < 4; i++) CHECK(d[i] == 1 && g[i] == 1); } while (0)
    NONE(camera[4 * 58 + 2] = 30);
    NONE(camera[4 * 58 + 3] = 1e5f);
    NONE(camera[4 * 58] = NAN);
    NONE(cascade(1, 0, 0.004f, 30, 0));
    NONE(cascade(1, 0.01f, 0, 30, 0));
    NONE(cascade(3, 2e4f, 0.0005f, 450, 0));
    NONE(cascade(3, 0.0008f, 2e4f, 450, 0));
    NONE(cascade(2, 0.003f, 0.002f, 120, -0.01f));     // behind the map's own eye at 120
    NONE(cascade(0, 5, 0.01f, 8, 0));                 // 400 times the second
    NONE(cascade(0, 1e-6f, 0.01f, 8, 0));
    NONE(cascade(0, 0.05f, 1e-6f, 8, 0));
    NONE(cascade(3, 0.0008f, 900, 450, 0));
    puts("support_block: ok");
    return 0;
}
