// Pictures of an HDR10 window for people without HDR: screenshots, the recorder's frames and thumbnails. Each pixel's PQ
// code goes back to light, the HUD's white becomes white, and everything brighter is cut off there.
#include "vk_hdr.h"

#include <math.h>
#include <string.h>

#include "platform/platform.h"
#include "vk.h"

static float light_of(int code) {   // nits of a 10-bit PQ code (SMPTE ST 2084)
    const float m1 = 0.1593017578125f, m2 = 78.84375f, c1 = 0.8359375f, c2 = 18.8515625f, c3 = 18.6875f;
    const float p = powf((float)code / 1023.0f, 1.0f / m2);
    return 10000.0f * powf(fmaxf(p - c1, 0.0f) / (c2 - c3 * p), 1.0f / m1);
}

static int byte_of(float light) {   // sRGB, 0 to 1
    const float s = light <= 0.0031308f ? 12.92f * light : 1.055f * powf(light, 1.0f / 2.4f) - 0.055f;
    return (int)(s * 255.0f + 0.5f);
}

// Powers are slow and a frame has millions of values. The range 0 to 1 is cut into steps so small that the byte grows by
// one at most within a step: the step gives the byte at its start, and one comparison tells whether the next has begun.
enum { STEPS = 16384 };
static struct { float nits[1024], begin[257]; uint8_t at[STEPS + 1]; } T;   // begin: the least light that gives the byte
static volatile int filled;

static void fill(void) {
    static PlatMutex lock = PLAT_MUTEX_INIT;
    plat_mutex_lock(&lock);
    if (!filled) {
        for (int i = 0; i < 1024; i++) T.nits[i] = light_of(i);
        for (int i = 0; i <= STEPS; i++) T.at[i] = (uint8_t)byte_of((float)i / STEPS);
        for (int b = 1; b < 256; b++) {   // floats from 0 up are in the order of their bits
            uint32_t below = 0, from = 0x3f800000;
            while (from - below > 1) {
                const uint32_t mid = (below + from) / 2;
                float light;
                memcpy(&light, &mid, 4);
                if (byte_of(light) >= b) from = mid;
                else below = mid;
            }
            memcpy(&T.begin[b], &from, 4);
        }
        T.begin[256] = 2.0f;
        __atomic_store_n(&filled, 1, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&lock);
}

void vk_hdr_to_srgb8(const uint8_t *in, uint8_t *out, size_t px, int a2r) {   // a2r: red in the high bits; in may be out
    if (!__atomic_load_n(&filled, __ATOMIC_ACQUIRE)) fill();
    const float white = vk_hdr_nits().ui;
    float lin[1024];
    for (int i = 0; i < 1024; i++) lin[i] = T.nits[i] / white;
    const int red = a2r ? 20 : 0, blue = 20 - red;
    for (size_t i = 0; i < px; i++, in += 4, out += 4) {
        uint32_t v;
        memcpy(&v, in, 4);
        const float r = lin[v >> red & 1023], g = lin[v >> 10 & 1023], b = lin[v >> blue & 1023];
        // Rec. 2020 to Rec. 709: the inverse of ITU-R BT.2087's matrix
        const float light[3] = {1.6605f * r + -0.5876f * g + -0.0728f * b, -0.1246f * r + 1.1329f * g + -0.0083f * b,
                                -0.0182f * r + -0.1006f * g + 1.1187f * b};
        for (int k = 0; k < 3; k++) {
            const float l = fminf(fmaxf(light[k], 0.0f), 1.0f);
            const int byte = T.at[(int)(l * STEPS)];
            out[k] = (uint8_t)(byte + (l >= T.begin[byte + 1]));
        }
        out[3] = 255;
    }
}

void vk_hdr_to_srgb8_fast(const uint8_t *in, uint8_t *out, size_t px, int a2r) { vk_hdr_to_srgb8(in, out, px, a2r); }
