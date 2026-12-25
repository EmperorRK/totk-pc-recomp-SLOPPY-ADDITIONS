// The game's own FXAA, and its draw that scales a smaller scene to the output, where they are not wanted (vk_dlaa.h
// vk_dlaa_skip_draw). Their draws are known by the fragment shader: the FNV-1a hash of its SPIR-V, as in the names of
// a frame dump (vk_dump.c). Another translator gives other hashes; the switch then says once that it finds nothing.
//
// What the game does after the bloom, seen in dumps with its own FXAA switch on and off:
//   the scene as large as the output: the tonemap in place, then the FXAA over the light target, which has the depth;
//   a smaller scene: the tonemap into a scratch image, a second FXAA from there back into the light target, without
//   the depth, then the scaling draw into a target of the output's size. On 1.4.3 that is the first FXAA's shader, or at
//   some sizes a tonemap; on 1.2.1 that shader or one that reads twelve texels around the source pixel.
//
// So with an upscaler:
//   it scales: its picture is already in the target of the scaling draw. On 1.2.1 that draw goes; it counts texels of the
//   small scene, and with the larger picture in its place it would show the top left corner. On 1.4.3 it stays where it
//   is not the FXAA, for a tonemap may do the scaling, and reads the picture instead of the scene (vk_dlaa_swap_img).
//   The second FXAA would soften what the upscaler gets, so a plain copy takes its place: the light target needs what is
//   in the scratch image.
//   FSR or TAA in place: the first FXAA goes. The game ran it in 17 frames of 96 there, and the picture went from soft
//   to sharp and back.
// fxaa = 0 takes both FXAAs out in every frame. The scaling draw stays when nobody else has filled its target.
#include <string.h>

#include "cfg.h"
#include "fxaa_copy_spv.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "scene_follow.h"
#include "vk_dlaa.h"
#include "vk_shader_sel.h"

typedef enum { OTHER, FXAA, FXAA_SMALL } Kind;

static const struct { uint64_t hash; Kind kind; } SHADERS[] = {
    // 1.4.3, by what the translator added over time: as it was, sun shadows, their filter, zeroed locals, per-cascade shadows
    {0xf450003ebeb3dc52ull, FXAA}, {0x0a12f4bc2a9a4fbeull, FXAA}, {0x5c43ae18948d52cbull, FXAA},
    {0xaad42238801d31d8ull, FXAA}, {0xde20aef90fea4ce6ull, FXAA}, {0x755964e8dce7f34dull, FXAA},
    {0xba11c29f17450462ull, FXAA}, {0xc3c02a4760bf4aeaull, FXAA},              // 1.2.1, which has a build of its own
    {0x74315e0de33fa4ecull, FXAA_SMALL}, {0x626b8ed8812e3f83ull, FXAA_SMALL},  // both, the second with zeroed locals
};

static uint64_t hash_of(const GfxShader *s) {
    uint64_t words = 0, h = 0xcbf29ce484222325ull;
    const uint8_t *b = (const uint8_t *)gfx_shader_spirv(s, &words);
    for (uint64_t i = 0; b && i < words * 4; i++) h = (h ^ b[i]) * 0x100000001b3ull;
    return h;
}

// Asked at every draw on several threads, so each shader's kind is kept beside its address in one word. Addresses have
// 47 bits.
static Kind kind_of(const GfxShader *s) {
    enum { ROOM = 1 << 13 };
    static uint64_t known[ROOM];
    const uint64_t a = (uint64_t)(uintptr_t)s;
    uint32_t at = (uint32_t)((a >> 4) * 0x9e3779b97f4a7c15ull >> 51);
    for (int tries = 0; tries < ROOM; tries++, at = (at + 1) % ROOM) {
        uint64_t k = __atomic_load_n(&known[at], __ATOMIC_RELAXED);
        if (!k) {
            const uint64_t h = hash_of(s);
            uint64_t mine = a << 2;
            for (size_t i = 0; i < sizeof SHADERS / sizeof *SHADERS; i++)
                if (SHADERS[i].hash == h) mine |= SHADERS[i].kind;
            if (__atomic_compare_exchange_n(&known[at], &k, mine, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) k = mine;
        }                        // else somebody was faster, perhaps with this very shader: k is what they put there
        if (k >> 2 == a) return (Kind)(k & 3);
    }
    return OTHER;
}

// ---- the copy (shaders/fxaa_copy.frag). It reads the game's fragment texture 0, whose handle has number 8.
static const GfxShader *copy;
static void copy_make(void *arg) {
    (void)arg;
    static const char bindings[] =
        "{\"key\":\"fxaa_copy\",\"stage\":\"ps\",\"notes\":[],\"cbufs\":[],\"sbufs\":[],\"textures\":[{\"binding\":1,\"type\":3,"
        "\"format\":\"Unknown\",\"cbuf_slot\":-1,\"handle\":8,\"array\":1,\"separate\":false,\"flags\":0}],\"images\":[]}";
    copy = gfx_shader_own(fxaa_copy_spv, sizeof fxaa_copy_spv / 4, bindings);
    if (!copy) rt_log("fxaa: the copy that replaces it below the output's size is not valid: it stays");
}

// NULL where the pass does not look like the one the copy is for: the copy goes texel by texel.
static const GfxShader *copy_for(const VkExec *ex) {
    const uint64_t handle = ex->tex[NVN_STAGE_FS][0];
    if (ex->depth.image || !ex->pass_w || !handle) return NULL;
    vk_texture_lock();
    const VkTexImage *from = vk_texture_by_id_locked((int)(handle & 0xfffff), NULL, NULL);
    const int covers = from && from->width >= ex->pass_w && from->height >= ex->pass_h;
    vk_texture_unlock();
    if (!covers) return NULL;
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, copy_make, NULL);
    return copy;
}

// ---- the draws
static struct { uint64_t frame; int off, scales; } now = {.frame = ~0ull};   // fxaa = 0; an upscaler scales the scene
static int found;                // fxaa = 0 met one of them

static void look_at_frame(void) {
    const uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (frame == now.frame) return;
    unsigned out[2], scene[2];
    res_sizes(out, scene);
    now.frame = frame, now.off = !cfg_bool("TOTK_FXAA"), now.scales = scene_use.upscaled && scene[0] < out[0];
    static int waited;
    if (now.off && !found && waited < 3600 && ++waited == 3600)
        rt_log("fxaa: fxaa = 0 met no draw of the game's FXAA in %d frames: this translator's shaders have other hashes, it stays on", waited);
}

static void tell(int *told, const char *what, const GfxShader *fs) {
    if (!__atomic_exchange_n(told, 1, __ATOMIC_RELAXED)) rt_log("fxaa: %s (fragment shader %016llx)", what, (unsigned long long)hash_of(fs));
}

int vk_dlaa_skip_draw(VkExec *ex, const GfxShader **shader) {
    static int told[4];
    const GfxShader *fs = *shader;
    look_at_frame();
    const int off = now.off, scales = now.scales;
    const int scaled = vk_dlaa_swap_img != NULL;             // the upscaler's picture is where the scaling draw goes
    const int in_place = !scales && scene_use.upscaled && scene_handled() && vk_upscaler_engine() != UPSCALER_DLSS;
    if (!fs || !(off || scales || scaled || in_place)) return 0;

    if (scaled && !RT_V143 && !ex->depth.image && ex->pass_w > vk_dlaa_swap_img->width + 1 && vk_exec_draw_samples(ex, fs, vk_dlaa_swap_img)) {
        tell(&told[0], "the upscaler's picture replaces the game's scaling", fs);
        return 1;
    }
    switch (kind_of(fs)) {
    case FXAA_SMALL: {
        const GfxShader *c = off || scales ? copy_for(ex) : NULL;
        if (c) *shader = c, tell(&told[1], "a copy takes its place below the output's size", fs);
        if (c && off) found = 1;
        return 0;
    }
    case FXAA:
        if (!ex->depth.image) return scaled;                 // this is the scaling draw
        if (off) found = 1;
        if (off || in_place) tell(&told[2 + in_place], in_place ? "left out, the upscaler smooths the edges" : "left out", fs);
        return off || in_place;
    default:
        return 0;
    }
}
