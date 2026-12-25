// runtime/game_fxaa.c: which of the game's draws go, get the copy or stay. Compiled with -DGAME=121 and 143. The words of
// the pretended shaders were computed to have the hashes of the game's: none of the game is in here.
#include "vk_dlaa.h"
#include "cfg.h"
#include "fxaa_copy_spv.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "scene_follow.h"
#include "vk_shader_sel.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
#ifndef GAME
#define GAME 143
#endif
const int rt_game_version = GAME;
GfxStats gfx_counters;
SceneUse scene_use;
const VkTexImage *vk_dlaa_swap_img;
static char said[4096];
void rt_log(const char *fmt, ...) { va_list v; const size_t n = strlen(said); va_start(v, fmt), vsnprintf(said + n, sizeof said - n, fmt, v), va_end(v); }
static int fxaa = 1, handled, engine = UPSCALER_DLSS;
int cfg_bool(const char *n) { return CHECK(!strcmp(n, "TOTK_FXAA")), fxaa; }
int scene_handled(void) { return handled; }
int vk_upscaler_engine(void) { return engine; }
static unsigned out[2] = {1920, 1080}, scene[2] = {1280, 720};
void res_sizes(unsigned o[2], unsigned s[2]) { memcpy(o, out, sizeof out), memcpy(s, scene, sizeof scene); }
void plat_once(PlatOnce *o, void (*f)(void *), void *a) { static int once; (void)o; if (!once) once = 1, f(a); }

struct GfxShader { const uint32_t *words; uint64_t n; };
static int read_words;
const uint32_t *gfx_shader_spirv(const GfxShader *s, uint64_t *n) { return read_words++, *n = s->n, s->words; }
static const uint32_t w143[8] = {0x03010002, 0x00010707, 0x00010601, 0x05000600, 0x00010200, 0x01000302, 0x0f0f0100, 0x01060006};
static const uint32_t w121[8] = {0x01010701, 0x00000006, 0x00000301, 0x00001f00, 0x0206011f, 0x01010101, 0x0f000301, 0x033f0203};
static const uint32_t wsmall[8] = {0x00010102, 0x00030100, 0x00010103, 0x06010702, 0x07000000, 0x1f060101, 0x01001f00, 0x01000106};
static const uint32_t wother[8] = {1, 2, 3, 4, 5, 6, 7, 8};
static const GfxShader fxaas[2] = {{w143, 8}, {w121, 8}}, small = {wsmall, 8}, other = {wother, 8}, broken = {NULL, 8}, *mine;
static GfxShader own;
static int refuse;
const GfxShader *gfx_shader_own(const uint32_t *spirv, uint64_t words, const char *res) {
    CHECK(words == sizeof fxaa_copy_spv / 4 && !memcmp(spirv, fxaa_copy_spv, sizeof fxaa_copy_spv) && strstr(res, "\"handle\":8") && strstr(res, "\"binding\":1"));
    return refuse ? NULL : (mine = &own);
}
static int locked;
void vk_texture_lock(void) { CHECK(!locked), locked = 1; }
void vk_texture_unlock(void) { CHECK(locked), locked = 0; }
static VkTexImage source, picture;
static int no_source;
const VkTexImage *vk_texture_by_id_locked(int id, view_t *v, int *h) { return CHECK(locked && id == 0x12345 && !v && !h), no_source ? NULL : &source; }
static int samples;
int vk_exec_draw_samples(VkExec *ex, const GfxShader *fs, const VkTexImage *img) { (void)ex; return CHECK(fs && img == &picture), samples; }

static VkExec ex;
static const GfxShader *used;
static int draw(const GfxShader *s, unsigned w, unsigned h, int depth) {
    ex.pass_w = w, ex.pass_h = h, ex.depth.image = depth ? (VkImage)(uintptr_t)9 : VK_NULL_HANDLE, ex.tex[NVN_STAGE_FS][0] = 0xabc00012345ull;
    used = s;
    const int skip = vk_dlaa_skip_draw(&ex, &used);
    CHECK(!locked && (used == s || (used == mine && !skip)));
    return skip ? 'x' : used == s ? '.' : 'c';
}
static void frame(int on, int upscaled, int e, unsigned w) { gfx_counters.frames++, fxaa = on, scene_use.upscaled = upscaled, engine = e, scene[0] = w, scene[1] = w * 9 / 16, handled = 0, vk_dlaa_swap_img = NULL; }

int main(int argc, char **argv) {
    source.width = 1280, source.height = 720, picture.width = 1280, picture.height = 720, samples = 1;
    if (argc > 1 && !strcmp(argv[1], "refuse")) {      // the copy is no valid shader: the FXAA stays
        refuse = 1, frame(0, 0, 0, 1280), CHECK(draw(&small, 1280, 720, 0) == '.' && strstr(said, "not valid"));
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "unknown")) {      // one kind alone is found too
        const GfxShader *f = !strcmp(argv[1], "small") ? &small : &fxaas[0];
        for (int i = 0; i < 3700; i++) frame(0, 0, 0, 1280), draw(f, 1280, 720, f != &small);
        CHECK(!strstr(said, "met no draw"));
        return 0;
    }
    if (argc > 1) {                                    // a translator whose shaders nobody knows
        for (int i = 0; i < 3700; i++) frame(1, 0, 0, 1920), draw(&other, 1920, 1080, 1);
        CHECK(!said[0]);
        for (int i = 0; i < 3599; i++) frame(0, 0, 0, 1920), CHECK(draw(&other, 1920, 1080, 1) == '.' && draw(&other, 1920, 1080, 1) == '.');
        CHECK(!said[0]), frame(0, 0, 0, 1920), draw(&other, 1920, 1080, 1), CHECK(strstr(said, "met no draw"));
        said[0] = 0;
        for (int i = 0; i < 3700; i++) frame(0, 0, 0, 1920), draw(&other, 1920, 1080, 1);
        CHECK(!said[0] && read_words == 1);            // each shader is hashed once
        static GfxShader many[9000];                   // more than there is room for
        for (int i = 0; i < 9000; i++) many[i] = other, CHECK(draw(&many[i], 1920, 1080, 1) == '.');
        CHECK(read_words >= 8191);                     // none was taken for another
        CHECK(draw(&fxaas[0], 1920, 1080, 1) == '.');  // too late to be known
        return 0;
    }
    for (int k = 0; k < 2; k++) {
        const GfxShader *f = &fxaas[k];
        frame(1, 0, 0, 1920), CHECK(draw(f, 1920, 1080, 1) == '.' && draw(&small, 1280, 720, 0) == '.');   // the game as it is
        frame(1, 0, 0, 1280), CHECK(draw(f, 1280, 720, 1) == '.' && draw(&small, 1280, 720, 0) == '.');
        frame(0, 0, 0, 1920), CHECK(draw(f, 1920, 1080, 1) == 'x' && draw(&other, 1920, 1080, 1) == '.' && draw(&broken, 1920, 1080, 1) == '.');
        fxaa = 1, CHECK(draw(f, 1920, 1080, 1) == 'x');            // the setting counts from the next frame
        frame(0, 0, 0, 1280), CHECK(draw(&small, 1280, 720, 0) == 'c' && draw(f, 1920, 1080, 0) == '.');   // nobody else fills the scaling's target
        frame(1, 1, UPSCALER_FSR3, 1920), CHECK(draw(f, 1920, 1080, 1) == '.');       // the engine has not run yet
        handled = 1, CHECK(draw(f, 1920, 1080, 1) == 'x' && draw(&small, 1280, 720, 0) == '.' && draw(f, 1920, 1080, 0) == '.');
        frame(1, 1, UPSCALER_TAA, 1920), handled = 1, CHECK(draw(f, 1920, 1080, 1) == 'x');
        frame(1, 1, UPSCALER_DLSS, 1920), handled = 1, CHECK(draw(f, 1920, 1080, 1) == '.');
        frame(1, 0, UPSCALER_FSR3, 1920), handled = 1, CHECK(draw(f, 1920, 1080, 1) == '.');   // broken by now
        // It scales
        frame(1, 1, UPSCALER_FSR3, 1280), handled = 1, CHECK(draw(&small, 1280, 720, 0) == 'c' && draw(f, 1280, 720, 1) == '.');
        vk_dlaa_swap_img = &picture, CHECK(draw(f, 1920, 1080, 0) == 'x');
        CHECK(draw(&other, 1920, 1080, 0) == (GAME == 121 ? 'x' : '.') && draw(&other, 1920, 1080, 1) == '.' && draw(&other, 1281, 720, 0) == '.');
        samples = 0, CHECK(draw(&other, 1920, 1080, 0) == '.' && draw(f, 1920, 1080, 0) == 'x'), samples = 1;
        frame(1, 0, UPSCALER_FSR3, 1280), vk_dlaa_swap_img = &picture, CHECK(draw(f, 1920, 1080, 0) == 'x');   // the picture alone is reason enough
    }
    // The copy only where it fits
    frame(0, 0, 0, 1280);
    CHECK(draw(&small, 1280, 720, 1) == '.' && draw(&small, 0, 0, 0) == '.' && draw(&small, 1281, 720, 0) == '.' && draw(&small, 1280, 721, 0) == '.' && draw(&small, 1279, 719, 0) == 'c');
    no_source = 1, CHECK(draw(&small, 1280, 720, 0) == '.'), no_source = 0;
    ex.tex[NVN_STAGE_FS][0] = 0, used = &small, ex.depth.image = VK_NULL_HANDLE, CHECK(!vk_dlaa_skip_draw(&ex, &used) && used == &small);
    used = NULL, CHECK(!vk_dlaa_skip_draw(&ex, &used));
    // Each thing is said once
    const char *const lines[] = {"a copy takes its place", "left out, the upscaler", "left out (fragment", "replaces the game's scaling"};
    for (int i = 0; i < 4; i++) {
        const char *at = strstr(said, lines[i]);
        CHECK(i == 3 && GAME == 143 ? !at : at && !strstr(at + 1, lines[i]));
    }
    for (int i = 0; i < 3700; i++) frame(0, 0, 0, 1920), CHECK(draw(&other, 1920, 1080, 1) == '.');
    CHECK(!strstr(said, "met no draw"));
    return 0;
}
