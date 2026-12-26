// totk.exe --probe-astc: the ASTC decoder on the GPU (vk_astc.c, shaders/astc_decode.comp) against the one on the CPU
// (tex_astc.c), texel by texel, for every footprint, linear and sRGB. No game file.
//
// The blocks are made for it. Of a block's 13 lowest bits, 11 say how it is built and 2 how many partitions it has: for each
// of these 8192 numbers that can make a sound block of the footprint there is one, the rest of its bits by chance. Then come
// blocks of one colour, sound and not, and blocks of chance alone, most of them malformed. Each picture has two levels with
// cut edges; both what the decoder wrote and what then is in the image are compared.
//
// With TOTK_ASTC_BC the picture is packed again, as BC3, which loses something: block_right says how much is allowed. At the
// end, a picture of 2048 x 2048 is timed on both.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bc3_decode.h"
#include "host.h"
#include "platform/platform.h"
#include "probe_vk.h"
#include "tex.h"

#define U(x) ((unsigned long long)(x))

static const uint8_t footprints[14][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {6, 6}, {8, 5}, {8, 6}, {8, 8}, {10, 5}, {10, 6},
                                          {10, 8}, {10, 10}, {12, 10}, {12, 12}};
typedef struct { uint64_t low, high; } Block;

// ---- blocks
enum { PLANES = 2, PARTS = 4, OF_ONE_COLOUR = 40, BY_CHANCE = 200, MOST = 8192 + OF_ONE_COLOUR + BY_CHANCE };
static uint64_t sound[PLANES][PARTS], one_colour, malformed;   // what was made, for the last line

static int two_planes(unsigned low) { return (low >> 10 & 1) && ((low & 3) || (low >> 7 & 3) != 2); }   // elsewhere that bit is a size
static int is_one_colour(Block b) { return (b.low & 0x1ff) == 0x1fc; }
static Block by_chance(void) { return (Block){probe_random(), probe_random()}; }
static int is_sound(Block b, uint32_t bw, uint32_t bh) {
    uint8_t texels[12 * 12 * 4];
    return astc_decode_block((const uint8_t *)&b, bw, bh, false, texels);
}

// Four numbers of 13 bits say where the colour goes on: from less than to, twice, or all bits set for nowhere
static Block of_one_colour(int kind) {
    enum { NOWHERE = 1, WRONG_WAY, HDR, BIT_MISSING };   // 0: sound with a place
    uint64_t from[2], to[2];
    for (int i = 0; i < 2; i++) from[i] = probe_below(4000), to[i] = from[i] + 1 + probe_below(4000);
    if (kind == NOWHERE) from[0] = from[1] = to[0] = to[1] = 0x1fff;
    if (kind == WRONG_WAY) { int i = probe_below(2); uint64_t was = from[i]; from[i] = to[i], to[i] = was; }
    Block b = {0xdfc | from[0] << 12 | to[0] << 25 | from[1] << 38 | to[1] << 51, probe_random()};
    if (kind == HDR) b.low |= 0x200;
    if (kind == BIT_MISSING) b.low &= ~(probe_below(2) ? 0x400ull : 0x800ull);
    return b;
}

static int make_blocks(Block *b, uint32_t bw, uint32_t bh) {
    int n = 0;
    for (unsigned low = 0; low < 8192; low++) {
        Block t = {low};
        if (is_one_colour(t)) continue;
        for (int tries = 0; tries < 24; tries++) {   // the end points may need more room than the weights leave, by their kind
            t = by_chance();
            t.low = (t.low & ~8191ull) | low;
            if (!is_sound(t, bw, bh)) continue;
            b[n++] = t, sound[two_planes(low)][low >> 11]++;
            break;
        }
    }
    for (int i = 0; i < OF_ONE_COLOUR; i++, one_colour++) b[n++] = of_one_colour(i % 5);
    for (int i = 0; i < BY_CHANCE; i++, n++) b[n] = by_chance(), malformed += !is_sound(b[n], bw, bh);
    return n;
}

// ---- pictures of two levels
typedef struct { uint32_t w, h; size_t blocks, texels, packed; } Level;   // the last three: where it starts in each buffer
typedef struct {
    uint32_t bw, bh;
    int srgb;
    char name[24];
    Level level[2];
    size_t blocks, texels, packed;   // of both; packed: BC3 blocks
    Block *from;
    uint8_t *want;                   // RGBA8
} Picture;

static uint32_t across(uint32_t n, uint32_t block) { return (n + block - 1) / block; }

static void picture_make(Picture *p, uint32_t bw, uint32_t bh, int srgb, uint32_t w, uint32_t h) {
    memset(p, 0, sizeof *p);
    p->bw = bw, p->bh = bh, p->srgb = srgb;
    snprintf(p->name, sizeof p->name, "%ux%u %s", bw, bh, srgb ? "sRGB" : "linear");
    for (int i = 0; i < 2; i++) {
        p->level[i] = (Level){w >> i, h >> i, p->blocks, p->texels, p->packed};
        p->blocks += across(w >> i, bw) * across(h >> i, bh), p->texels += (size_t)(w >> i) * (h >> i);
        p->packed += across(w >> i, 4) * across(h >> i, 4);
    }
    p->from = malloc(p->blocks * 16), p->want = malloc(p->texels * 4);
}

static void picture_free(Picture *p) { free(p->from), free(p->want); }

// Level 0 begins with every block that was made, level 1 is some of them
static void picture_of_blocks(Picture *p, uint32_t bw, uint32_t bh, int srgb) {
    static Block made[MOST];
    enum { COLUMNS = 61 };
    int n = make_blocks(made, bw, bh);
    picture_make(p, bw, bh, srgb, COLUMNS * bw - 1 - (bw > 5), across(n, COLUMNS) * bh - 2);
    for (size_t i = 0; i < p->blocks; i++) p->from[i] = made[i < (size_t)n ? i : probe_below(n)];
    for (int i = 0; i < 2; i++)
        astc_decode_ldr((const uint8_t *)(p->from + p->level[i].blocks), p->level[i].w, p->level[i].h, bw, bh, srgb, p->want + 4 * p->level[i].texels);
}

// ---- on the GPU
enum { AS_RGBA8, AS_BC3 };
static VkImage image_make(const Picture *p, int as, VmaAllocation *memory) {
    static const VkFormat format[2][2] = {{VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB}, {VK_FORMAT_BC3_UNORM_BLOCK, VK_FORMAT_BC3_SRGB_BLOCK}};
    VkImageCreateInfo want = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format[as][p->srgb],
                              .extent = {p->level[0].w, p->level[0].h, 1}, .mipLevels = 2, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                              .tiling = VK_IMAGE_TILING_OPTIMAL,
                              .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
    VkImage image = VK_NULL_HANDLE;
    if (vmaCreateImage(vk_ctx()->vma, &want, &(VmaAllocationCreateInfo){.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE}, &image, memory, NULL))
        return VK_NULL_HANDLE;
    return image;
}

static void image_ready(VkCommandBuffer cb, VkImage image) {   // for use in any way, from now on
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .dstStageMask = PROBE_ANY.stage, .dstAccessMask = PROBE_ANY.access,
                               .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .image = image,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1}};
    vkCmdPipelineBarrier2(cb, &(VkDependencyInfo){.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b});
}

// Decodes the picture into an image. in_image: what the image then holds, RGBA8 or BC3; decoded: what the decoder wrote, only
// for RGBA8, NULL not wanted. *ms: from the submission to its end. 0: nothing was recorded
static int on_gpu(const Picture *p, int as, uint8_t *decoded, uint8_t *in_image, double *ms) {
    VmaAllocation memory;
    VkImage image = image_make(p, as, &memory);
    if (!image) return 0;
    size_t size = as == AS_BC3 ? p->packed * 16 : p->texels * 4;
    VkCommandBuffer cb = vk_upload_begin();
    VkBuffer blocks;
    memcpy(vk_staging(p->blocks * 16, &blocks, NULL), p->from, p->blocks * 16);
    ProbeBuffer texels = {0}, held = probe_buffer(size);
    if (as == AS_RGBA8) texels = probe_buffer(size);
    VkAstcRegion region[2];
    VkBufferImageCopy back[2];
    for (int i = 0; i < 2; i++) {
        const Level *l = &p->level[i];
        region[i] = (VkAstcRegion){.src = l->blocks * 16, .w = l->w, .h = l->h, .slices = 1, .level = i};
        back[i] = (VkBufferImageCopy){.bufferOffset = as == AS_BC3 ? l->packed * 16 : l->texels * 4, .imageExtent = {l->w, l->h, 1},
                                      .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1}};
    }
    image_ready(cb, image);
    probe_barrier(cb, PROBE_ANY, PROBE_COPY_WRITE);
    int recorded = vk_astc_record(cb, blocks, p->blocks * 16, region, 2, p->bw, p->bh, p->srgb, as == AS_BC3, image, VK_IMAGE_ASPECT_COLOR_BIT, texels.buffer);
    probe_barrier(cb, PROBE_COPY_WRITE, PROBE_ANY);
    vkCmdCopyImageToBuffer(cb, image, VK_IMAGE_LAYOUT_GENERAL, held.buffer, 2, back);
    probe_barrier(cb, PROBE_COPY_WRITE, PROBE_CPU);
    vk_upload_end();
    uint64_t start = plat_now_ns();
    vk_upload_flush(1);
    if (ms) *ms = (plat_now_ns() - start) / 1e6;
    probe_buffer_seen(&held);
    if (in_image) memcpy(in_image, held.at, size);
    if (texels.buffer) {
        probe_buffer_seen(&texels);
        if (decoded) memcpy(decoded, texels.at, size);
        probe_buffer_free(&texels);
    }
    probe_buffer_free(&held);
    vk_defer_image(image, memory);
    vk_upload_flush(1);
    return recorded;
}

// ---- the comparison
static int same_texels(const Picture *p, const uint8_t *got, const char *where) {
    for (int i = 0; i < 2; i++)
        for (size_t at = 0, n = (size_t)p->level[i].w * p->level[i].h; at < n; at++) {
            const uint8_t *w = p->want + 4 * (p->level[i].texels + at), *g = got + 4 * (p->level[i].texels + at);
            if (memcmp(w, g, 4))
                return probe_wrong("%s level %d (%s): texel (%zu,%zu) cpu %02x%02x%02x%02x gpu %02x%02x%02x%02x", p->name, i, where, at % p->level[i].w,
                                   at / p->level[i].w, w[0], w[1], w[2], w[3], g[0], g[1], g[2], g[3]);
        }
    return 1;
}

// What a sound BC3 block may lose. It has 8 alphas between two ends, so alpha is off by a fourteenth of its range at most. Its
// colours are on a line of four places, and a texel has to be on the place nearest to it: more than three quarters of a step off
// means the places are mixed up. Where the ends are close together, rounding alone can do that. A block of one colour has nothing
// to lose but the bits that 5-6-5 has not. *squares: the sum of the squared differences
static int block_right(const uint8_t *block, const uint8_t want[16][4], int inside, const char *name, int level, uint32_t x, uint32_t y, double *squares) {
    enum { CLOSE = 64 };
    uint8_t got[16][4], end[2][3], low[4], high[4];
    int place[16], first = __builtin_ctz(inside);
    bc3_decode(block, got, end, place);
    memcpy(low, want[first], 4), memcpy(high, low, 4);
    for (int i = 0; i < 16; i++)
        for (int c = 0; c < 4 && inside >> i & 1; c++) {
            if (want[i][c] < low[c]) low[c] = want[i][c];
            if (want[i][c] > high[c]) high[c] = want[i][c];
        }
    int flat = !memcmp(low, high, 4), length = 0, step[3];
    int allowed[4] = {flat ? 5 : 255, flat ? 3 : 255, flat ? 5 : 255, flat ? 0 : (high[3] - low[3]) / 14 + 1};
    for (int c = 0; c < 3; c++) step[c] = end[1][c] - end[0][c], length += step[c] * step[c];
    for (int i = 0; i < 16; i++) {
        if (!(inside >> i & 1)) continue;
        int along = 0;
        for (int c = 0; c < 3; c++) along += (want[i][c] - end[0][c]) * step[c];
        double nearest = length < CLOSE ? place[i] : fmin(fmax(3.0 * along / length, 0), 3);
        if (fabs(place[i] - nearest) > 0.75)
            return probe_wrong("BC3 %s level %d: texel (%u,%u) on place %d of its line, %.2f is where it belongs", name, level, x + i % 4, y + i / 4,
                               place[i], nearest);
        for (int c = 0; c < 4; c++) {
            int off = abs(got[i][c] - want[i][c]);
            *squares += off * off;
            if (off > allowed[c])
                return probe_wrong("BC3 %s level %d: texel (%u,%u) channel %d: %d, not %d", name, level, x + i % 4, y + i / 4, c, got[i][c], want[i][c]);
        }
    }
    return 1;
}

// And all blocks of a level together: chance makes pictures that BC3 is bad at (19 dB at worst on an RX 9070), so the floor
// only finds what is broken
enum { FLOOR_DB = 15 };
static double lowest_db = 99;
static int packed_right(const Picture *p, const uint8_t *packed) {
    for (int l = 0; l < 2; l++) {
        const Level *v = &p->level[l];
        const uint8_t *want = p->want + 4 * v->texels, *block = packed + 16 * v->packed;
        double squares = 0;
        for (uint32_t y = 0; y < v->h; y += 4)
            for (uint32_t x = 0; x < v->w; x += 4, block += 16) {
                uint8_t texels[16][4] = {0};
                int inside = 0;
                for (int i = 0; i < 16; i++) {
                    uint32_t tx = x + i % 4, ty = y + i / 4;
                    if (tx < v->w && ty < v->h) inside |= 1 << i, memcpy(texels[i], want + 4 * ((size_t)ty * v->w + tx), 4);
                }
                if (!block_right(block, texels, inside, p->name, l, x, y, &squares)) return 0;
            }
        double db = squares ? 10 * log10(255.0 * 255 * 4 * v->w * v->h / squares) : 99;
        if (db < lowest_db) lowest_db = db;
        EXPECT(db >= FLOOR_DB, "BC3 %s level %d: %.1f dB, below %d", p->name, l, db, FLOOR_DB);
    }
    return 1;
}

static struct { uint64_t blocks, texels, packed; } compared;
static int compare(uint32_t bw, uint32_t bh, int srgb) {
    Picture p;
    picture_of_blocks(&p, bw, bh, srgb);
    uint8_t *decoded = calloc(p.texels, 4), *held = calloc(p.texels, 4), *packed = calloc(p.packed, 16);
    int right = on_gpu(&p, AS_RGBA8, decoded, held, NULL) || probe_wrong("%s: nothing was recorded", p.name);
    right = right && same_texels(&p, decoded, "decoder output") && same_texels(&p, held, "image");
    if (right && vk_astc_bc()) {
        right = (on_gpu(&p, AS_BC3, NULL, packed, NULL) || probe_wrong("BC3 %s: nothing was recorded", p.name)) && packed_right(&p, packed);
        compared.packed += right;
    }
    compared.blocks += p.blocks, compared.texels += p.texels;
    free(decoded), free(held), free(packed);
    picture_free(&p);
    return right;
}

// ---- time. Sound blocks only: malformed ones are quicker
static void timing(uint32_t bw, uint32_t bh) {
    enum { SIDE = 2048, KINDS = 4096, TIMES = 4 };
    Picture p;
    picture_make(&p, bw, bh, 0, SIDE, SIDE);
    for (size_t i = 0; i < p.blocks; i++) {
        if (i >= KINDS) { p.from[i] = p.from[i - KINDS]; continue; }
        do p.from[i] = by_chance(); while (is_one_colour(p.from[i]) || !is_sound(p.from[i], bw, bh));
    }
    uint64_t start = plat_now_ns();
    astc_decode_ldr_mt((const uint8_t *)p.from, SIDE, SIDE, bw, bh, false, p.want);
    double cpu = (plat_now_ns() - start) / 1e6, whole = 0, us[2];
    uint64_t texels[2], calls[2];
    vk_astc_time_enable(1);
    vk_astc_time_get(bw, bh, &texels[0], &calls[0], &us[0]);
    for (int i = 0; i < TIMES; i++) on_gpu(&p, AS_RGBA8, NULL, NULL, &whole);   // the last one counts for the whole time
    vk_astc_time_get(bw, bh, &texels[1], &calls[1], &us[1]);
    vk_astc_time_enable(0);
    double million = (texels[1] - texels[0]) / 1e6;
    printf("probe-astc: 2048x2048 %ux%u: CPU (worker pool) %.1f ms; GPU dispatches %.0f us per M texel (%llu decodes timed, %.2f M texels), "
           "batch wall with the next level %.1f ms\n", bw, bh, cpu, million > 0 ? (us[1] - us[0]) / million : 0.0, U(calls[1] - calls[0]), million, whole);
    picture_free(&p);
}

static int every_footprint(void) {
    EXPECT(vk_astc_gpu(), "the compute decoder is not available (TOTK_ASTC=cpu or pipeline creation failed)");
    for (int i = 0; i < 28; i++) if (!compare(footprints[i / 2][0], footprints[i / 2][1], i & 1)) return 0;
    for (int i = 0; i < PLANES * PARTS - 1; i++)   // two planes with four partitions are malformed
        EXPECT(sound[i / PARTS][i % PARTS], "no sound block with %d plane(s) and %d partition(s) was made", i / PARTS + 1, i % PARTS + 1);
    return 1;
}

int probe_astc(void) {
    probe_name = "probe-astc";
    plat_setenv("TOTK_ASTC_BC", "1");   // the encoder is there too then; vk_astc_record says each time whether to use it
    if (!vk_init()) return probe_wrong("vk_init"), 1;
    printf("probe-astc: GPU %s, textureCompressionASTC_LDR %d, mode %d\n", vk_ctx()->props.deviceName, vk_ctx()->has_astc_ldr, vk_astc_mode());
    int right = every_footprint();
    if (right) {
        if (vk_astc_bc()) printf("probe-astc: BC3 encode: %llu cases within the bounds, lowest PSNR %.1f dB (floor %d)\n", U(compared.packed), lowest_db, FLOOR_DB);
        else printf("probe-astc: BC3 encoder not available on this device: not checked\n");
        for (int side = 4; side <= 12; side += side < 8 ? 2 : 4) timing(side, side);
    }
    char validation[64];
    if (!probe_end(right, validation)) return 1;
    printf("probe-astc: passed (14 footprints x linear/sRGB, %llu blocks, %llu texels bit-exact with astc_decode_ldr; sound blocks: ", U(compared.blocks), U(compared.texels));
    for (int i = 0; i < PLANES * PARTS - 1; i++) printf("%s%dp %llu, ", i / PARTS ? "dual " : "", i % PARTS + 1, U(sound[i / PARTS][i % PARTS]));
    printf("%llu of one colour, %llu malformed by chance; %s)\n", U(one_colour), U(malformed), validation);
    return 0;
}
