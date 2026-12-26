// runtime/vk_dlaa.c: what is recorded, in which order and with what, when the parts around it say this or that. The parts
// are pretended; `log` gets a word for each call.
#include "vk_dlaa.h"
#include "cam_jitter.h"
#include "cfg.h"
#include "host.h"
#include "input.h"
#include "nvn_api.h"
#include "upscaler.h"
#include "vk_exec.h"
#include "vk_ffx.h"
#include "vk_fg.h"
#include "vk_mblur.h"
#include "vk_post.h"
#include "vk_prof.h"
#include "vk_rain_lens.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
static char done[2048], said[4096];
__attribute__((format(printf, 1, 2))) static void did(const char *fmt, ...) { va_list v; const size_t n = strlen(done); va_start(v, fmt), vsnprintf(done + n, sizeof done - n, fmt, v), va_end(v); }
void rt_log(const char *fmt, ...) { va_list v; const size_t n = strlen(said); va_start(v, fmt), vsnprintf(said + n, sizeof said - n, fmt, v), va_end(v); }
static void expect(int line, const char *want) {
    if (strcmp(done, want)) printf("got  %s\nwant %s\n", done, want), failed(line, "what was recorded");
    done[0] = 0;
}
#define EXPECT(want) expect(__LINE__, want)
#define IMG(n) ((VkImage)(uintptr_t)(n))
#define VIEW(n) ((VkImageView)(uintptr_t)(n))
#define CB ((VkCommandBuffer)(uintptr_t)1)
static int id(VkImage i) { return (int)(uintptr_t)i; }

// ---- the settings, the frame
GfxStats gfx_counters;
VkBindEpoch vk_bind_epoch;
static unsigned version = 3, out[2] = {1920, 1080}, scene[2] = {1280, 720};
static int effects_after, mv_debug, blur, fg_wanted, fg_engine = VK_FG_FSR3, fg_active, hdr, engine = UPSCALER_FSR3, can_run = 1, on = 1, objects = 1;
unsigned cfg_version(void) { return version; }
int cfg_bool(const char *n) { return CHECK(!strcmp(n, "TOTK_DLAA_EFFECTS_AFTER")), effects_after; }
int rt_knob(const char *n, const char *d) { (void)d; return CHECK(!strcmp(n, "DLAA_MVDEBUG")), mv_debug; }
void res_sizes(unsigned o[2], unsigned s[2]) { memcpy(o, out, sizeof out), memcpy(s, scene, sizeof scene); }
int vk_mblur_objects_wanted(void) { return blur; }
uint64_t kern_now_ns(void) { static uint64_t t; return t += 10; }
int vk_hdr_active(void) { return hdr; }
static int copy_known = 1, copy_from, copy_format = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
int vk_hdr_copy_source(VkImage win, VkImage *src, VkFormat *fmt) { return CHECK(id(win) == 3 || id(win) == 23), *src = IMG(copy_from), *fmt = (VkFormat)copy_format, copy_known; }
static unsigned open_menus;
unsigned menu_ui_open_mask(const char *const *names, unsigned n) { return CHECK(n == 3 && names[2]), open_menus; }

// ---- the replay
void vk_exec_barrier(VkExec *ex) { (void)ex, did("||| "); }
void vk_exec_draw_new_cb(VkExec *ex) { (void)ex, did("rebind "); }
void vk_exec_pass_end(VkExec *ex) { (void)ex, did("end "); }
void vk_exec_pass_begin(VkExec *ex) { (void)ex, did("begin "); }
VkImageView vk_exec_target_view(const VkTexImage *i, VkFormat f, VkImageViewType t, uint32_t a, uint32_t l, uint32_t b, uint32_t n, int blocks) { (void)f, (void)t, (void)l, (void)b, (void)blocks; return CHECK(i && a == VK_IMAGE_ASPECT_COLOR_BIT && n == 1), VIEW(40); }
static tex_t pins[8];
static VkTexImage images[8];
static int looked_up;
const VkTexImage *vk_texture_get(const tex_t *t) { looked_up++; return t == &pins[7] ? NULL : &images[t - pins]; }   // images are 20 and up: the ones of today
void vk_cfx_barrier(VkCommandBuffer cb) { CHECK(cb == CB), did("| "); }
static VkImageBlit blit;
void rc_vkCmdBlitImage(VkCommandBuffer cb, VkImage a, VkImageLayout al, VkImage b, VkImageLayout bl, uint32_t n, const VkImageBlit *r, VkFilter f) {
    CHECK(cb == CB && al == VK_IMAGE_LAYOUT_GENERAL && bl == al && n == 1 && f == VK_FILTER_NEAREST), blit = *r, did("blit%d>%d ", id(a), id(b));
}
VkProfSpan vk_prof_begin(VkCommandBuffer cb, VkProfScope s) { (void)cb; return did(s == PROF_UP_MV ? "(" : "["), (VkProfSpan){.slot = s}; }
void vk_prof_end(VkCommandBuffer cb, const VkProfSpan *s, uint32_t n) { (void)cb, (void)n, did(s->slot == PROF_UP_MV ? ") " : "] "); }
void vk_mvcheck_output(VkCommandBuffer cb, VkImage o, uint32_t w, uint32_t h) { (void)cb, CHECK(o && w && h); }
void vk_post_upscaled(VkExec *ex, VkImage i, VkImageView v, uint32_t w, uint32_t h) { (void)ex, (void)v, did("post%d:%ux%u ", id(i), w, h); }
void vk_rain_lens_over(VkExec *ex, const VkExecTarget *t) { (void)ex, did("lens%d ", id(t->image)); }
const uint8_t *vk_usnap_bytes(uint64_t a, uint64_t n) { static uint8_t b[256]; return a == 1 && n == 11 * 16 ? b : NULL; }
int nvn_depth_minus_w(void) { return 0; }

// ---- scene_follow.c
SceneUse scene_use;
static SceneTargets targets;
static int lit = 1, handled_, over, hud, window;
static SceneStep step;
static VkExecTarget hud_target, window_target;
static int hud_ready;
SceneStep scene_pass(const VkExec *ex) { (void)ex; return step; }
int scene_targets(SceneTargets *t) { return *t = targets, lit; }
int scene_handled(void) { return handled_; }
int scene_over(const VkExec *ex) { (void)ex; return over; }
int scene_hud_draw(const VkExec *ex, int ready, VkExecTarget *p) { (void)ex; return hud_ready = ready, *p = hud_target, hud && ready; }
int scene_window(VkExecTarget *w) { return *w = window_target, window; }
void scene_next_frame(void) { did("next "); }
void scene_forget(void) { did("forget "); }

// ---- cam_jitter.c
static uint64_t block = 1;
uint64_t cam_block(void) { return block; }
const float *cam_block_depth_range(void) { static const float r[2] = {0, 1}; return r; }
void cam_shift(float p[2]) { p[0] = 0.25f, p[1] = 0.5f; }
void cam_shift_due(float p[2]) { p[0] = 0.125f, p[1] = 0.375f; }
void cam_scene_draw(const VkExec *ex) { (void)ex, did("draw "); }
void cam_shift_viewport(const VkExec *ex, VkViewport *v) { (void)ex, v->x++; }
void cam_scene_depth(VkImage d) { did("depth%d ", id(d)); }
void cam_next_shift(uint32_t w, uint32_t o) { did("shift%u:%u ", w, o); }
void cam_frame(int made) { did("frame%d ", made); }
void cam_restart(void) { did("restart "); }
uint64_t cam_shift_rests(void) { return 0; }
void cam_game_present(void) { did("game "); }
void cam_blocks_plain(VkExec *ex) { (void)ex, did("plain "); }

// ---- scene_motion.c
static SceneSize size, other_size, *next_size = &size;
static int made, moves = 1, kept, last_camera = 1;
static SceneMotionAsk asked;
static uint32_t wanted_size[5];
SceneSize *scene_size(uint32_t w, uint32_t h, uint32_t ow, uint32_t oh, int p) {
    const uint32_t s[5] = {w, h, ow, oh, (uint32_t)p};
    memcpy(wanted_size, s, sizeof s);
    if (next_size) next_size->w = w, next_size->h = h, next_size->out_w = ow, next_size->out_h = oh, next_size->out.w = ow, next_size->out.h = oh, next_size->motion.w = w, next_size->motion.h = h;
    return next_size;
}
int scene_motion(VkExec *ex, SceneSize *s, const SceneMotionAsk *a) { (void)ex; CHECK(s == next_size); return asked = *a, did("motion "), moves; }
int scene_motion_made(SceneSize **s, int *m) { return *s = &size, *m = moves, made; }
int scene_last_camera(VkDescriptorBufferInfo *b) { return b->offset = 77, last_camera; }
void scene_depth_keep(VkExec *ex, const VkExecTarget *z) { (void)ex, did("keep%d ", id(z->image)); }
const VkExecTarget *scene_depth(const VkExecTarget *z, VkExecTarget *own, VkImageView *v) {
    *v = VIEW(kept ? 52 : 51);
    if (!kept) return z;
    return *own = *z, own->image = IMG(9), own->level = 0, own;
}
void scene_motion_frame(void) { did("day "); }
void scene_motion_restart(void) { did("anew "); }
uint64_t scene_motion_count(int m) { (void)m; return 0; }

// ---- upscaler.c
static int run_ok = 1, follows;
static UpscalerFrame ran;
int upscaler_can_run(void) { return can_run; }
int vk_upscaler_on(void) { return on; }
int vk_upscaler_engine(void) { return engine; }
const char *upscaler_name(int e) { return e == UPSCALER_DLSS ? "DLSS" : "FSR"; }
void upscaler_follow_settings(int r) { follows = r; }
float upscaler_bias(void) { return 0.65f; }
int upscaler_run(VkExec *ex, const UpscalerFrame *f) { (void)ex; return ran = *f, did("engine%s ", f->reset ? "!" : ""), run_ok; }
int vk_fg_objects_on(void) { return objects; }
const char *vk_ffx_version(void) { return "FSR 4.1.2"; }

// ---- vk_fg.cpp
static int cut, prepared = 1, menu = -1;
static VkFgScene gave;
VkFgEngine vk_fg_engine(void) { return (VkFgEngine)fg_engine; }
int vk_fg_active(void) { return fg_active; }
int vk_fg_wanted(void) { return fg_wanted; }
void vk_fg_menu(int o) { menu = o; }
int vk_fg_camera(const float *r, int m, const float dr[2], VkFgScene *s) { return CHECK(r && !m && dr[1] == 1), s->near_m = 7, cut; }
int vk_fg_prepare(VkCommandBuffer cb, const VkFgScene *s) { (void)cb; return gave = *s, did("prepare%s ", s->reset ? "!" : ""), prepared; }
int vk_fg_hudless(VkCommandBuffer cb, VkImage s, VkFormat f, uint32_t l, uint32_t a, uint32_t w, uint32_t h, int d) { (void)cb, (void)f, (void)l, (void)a, (void)w, (void)h; return did("hudless%d%s ", id(s), d ? "hdr" : ""), 1; }
int vk_fg_generate(VkCommandBuffer cb, uint64_t fence, uint64_t frame, VkImage w, VkFormat f, uint32_t x, uint32_t y) { (void)cb, (void)f, (void)x, (void)y; return CHECK(fence == 99 && frame == gfx_counters.frames + 1), did("generate%d ", id(w)), 1; }
void vk_fg_mark(VkCommandBuffer cb, int w) { (void)cb; if (w == FG_T_MV0) did("<"); if (w == FG_T_MV1) did("> "); }
void vk_fg_cpu(uint64_t ns) { CHECK(ns && ns < 1000), did("cpu "); }
void vk_fg_frame(void) { did("fg "); }

// ---- the game
static VkExec ex = {.cb = CB, .fence = 99};
static VkExecTarget target(int n, VkFormat f, unsigned w, unsigned h) { return (VkExecTarget){.tex = &pins[n], .img = &images[n], .image = IMG(n), .format = f, .width = w, .height = h}; }
static void present(void) { gfx_counters.frames++, vk_dlaa_frame(); }
static void clean(void) { done[0] = 0, said[0] = 0; }
static void use(int up, int gen) { on = up, fg_wanted = gen, present(), CHECK(scene_use.upscaled == up && scene_use.generated == gen && vk_dlaa_fg_on == gen), clean(); }
static VkExecJob plan(SceneStep s) { VkExecJob j = {0}; step = s; CHECK(vk_dlaa_plan(&ex, &j)); return j; }
static void run(SceneStep s) { VkExecJob j = plan(s); j.part = 4, vk_dlaa_exec(&ex, &j); }

static void places(void) {
    VkExecJob j;
    step = SCENE_NOTHING, CHECK(!vk_dlaa_plan(&ex, &j));
    step = SCENE_LIT, scene_use.generated = 0, CHECK(!vk_dlaa_plan(&ex, &j)), scene_use.generated = 1;
    CHECK(plan(SCENE_LIT).kind == VK_JOB_SCENE_DEPTH && plan(SCENE_DRAWN).kind == VK_JOB_DLSS && !plan(SCENE_DRAWN).scene.tex);
    j = plan(SCENE_SCALED), CHECK(j.kind == VK_JOB_DLSS && j.scene.image == IMG(4));
    run(SCENE_LIT), EXPECT("keep2 ");
}

static void upscaled(void) {
    use(1, 0);
    CHECK(vk_upscaler_running() == UPSCALER_OFF && !vk_dlaa_resolved_jitter(NULL));
    float px[2];
    vk_dlaa_pending_jitter(px), CHECK(px[0] == 0.125f && px[1] == 0.375f);
    handled_ = 1, vk_dlaa_pending_jitter(px), CHECK(!px[0] && !px[1]), handled_ = 0;
    const uint64_t epoch = vk_bind_epoch.v;
    run(SCENE_SCALED);
    EXPECT("||| (motion ) [engine! ] | post60:1920x1080 blit60>4 | rebind depth2 shift1280:1920 plain lens4 ");
    CHECK(wanted_size[0] == 1280 && wanted_size[1] == 720 && wanted_size[2] == 1920 && wanted_size[3] == 1080 && wanted_size[4] == 1);
    CHECK(vk_dlaa_swap_img == &images[1] && vk_dlaa_swap_view == VIEW(61) && vk_bind_epoch.v == epoch + 1);
    CHECK(asked.scene->color.image == IMG(1) && asked.depth->image == IMG(2) && asked.depth_view == VIEW(51) && asked.shift[0] == 0.25f && asked.shift[1] == 0.5f && asked.bias == 0.65f && asked.objects && asked.particles == 4);
    CHECK(ran.color->image == IMG(1) && ran.color_view == VIEW(40) && ran.depth->image == IMG(2) && ran.depth_view == VIEW(51) && ran.size == &size && ran.shift[0] == 0.25f && ran.shift[1] == 0.5f && ran.camera->near_m == 7);
    CHECK(blit.srcOffsets[1].x == 1920 && blit.srcOffsets[1].y == 1080 && blit.dstOffsets[1].x == 1920 && blit.dstOffsets[1].y == 1080);
    CHECK(vk_upscaler_running() == UPSCALER_FSR3 && vk_dlaa_scales() && strstr(said, "1 pictures by FSR, now 1920x1080 from 1280x720"));
    CHECK(vk_dlaa_resolved_jitter(px) && px[0] == 0.25f && px[1] == 0.5f);
    handled_ = 1, clean(), present(), EXPECT("fg next day frame1 "), handled_ = 0;
    CHECK(!vk_dlaa_swap_img && !vk_dlaa_swap_view && !vk_dlaa_resolved_jitter(px) && !px[0] && !px[1]);
    // What earlier frames knew
    run(SCENE_SCALED), CHECK(!ran.reset), present();
    run(SCENE_SCALED), CHECK(!ran.reset), present();
    moves = 0, run(SCENE_SCALED), CHECK(ran.reset), moves = 1, present();
    cut = 1, run(SCENE_SCALED), CHECK(ran.reset), present();
    engine = UPSCALER_DLSS, run(SCENE_SCALED), CHECK(!ran.reset), engine = UPSCALER_FSR3, cut = 0, present();   // DLSS sees a cut itself
    block = 0, run(SCENE_SCALED), CHECK(!ran.reset && ran.camera->near_m == 7), block = 1, present();
    next_size = &other_size, run(SCENE_SCALED), CHECK(ran.reset), present(), run(SCENE_SCALED), CHECK(!ran.reset), present();
    targets.color.image = IMG(5), run(SCENE_SCALED), CHECK(ran.reset), present(), run(SCENE_SCALED), CHECK(!ran.reset), present();
    // In place, with a kept depth
    out[0] = 1280, out[1] = 720, kept = 1, targets.color.level = 1, targets.color.base_layer = 2, clean(), run(SCENE_DRAWN);
    EXPECT("||| (motion ) [engine ] | blit60>5 | rebind depth2 shift1280:1280 plain ");
    CHECK(!vk_dlaa_swap_img && !vk_dlaa_scales() && wanted_size[2] == 1280 && ran.depth->image == IMG(9) && ran.depth_view == VIEW(52));
    CHECK(blit.dstSubresource.mipLevel == 1 && blit.dstSubresource.baseArrayLayer == 2 && !blit.srcSubresource.mipLevel);
    kept = 0, targets.color = target(1, VK_FORMAT_B10G11R11_UFLOAT_PACK32, 1280, 720), out[0] = 1920, out[1] = 1080;
    // Records of a chunk look their images up again
    ex.chunked = 1, present(), clean(), run(SCENE_SCALED), CHECK(ran.color->image == IMG(21) && ran.depth->image == IMG(22) && looked_up == 4);
    EXPECT("||| (motion ) [engine! ] | post60:1920x1080 blit60>24 | rebind depth22 shift1280:1920 plain lens24 ");
    targets.classes.tex = NULL, targets.color.tex = &pins[7], run(SCENE_SCALED), CHECK(ran.color->image == IMG(1));   // no such texture any more
    targets.color.tex = &pins[1], targets.classes.tex = &pins[6], ex.chunked = 0, present(), clean();
}

static void both(void) {                               // the upscaler and frame generation
    use(1, 1);
    run(SCENE_SCALED);
    EXPECT("||| <(motion > ) prepare cpu [engine ] | post60:1920x1080 blit60>4 | rebind depth2 shift1280:1920 plain lens4 ");
    CHECK(gave.depth == IMG(2) && gave.mv == IMG(62) && gave.w == 1280 && gave.h == 720 && gave.ow == 1920 && gave.oh == 1080 && gave.jx == 0.25f && gave.jy == 0.5f && gave.near_m == 7);
    present(), clean(), run(SCENE_SCALED), CHECK(!gave.reset && !ran.reset);
    present(), block = 0, run(SCENE_SCALED), CHECK(gave.reset && !ran.reset), block = 1;       // without a camera none can be made
    present(), moves = 0, run(SCENE_SCALED), CHECK(gave.reset && ran.reset), moves = 1;
    present(), clean(), targets.depth.level = 1, run(SCENE_SCALED), CHECK(!strstr(done, "prepare") && strstr(said, "not an image of its own")), said[0] = 0;
    present(), clean(), run(SCENE_SCALED), CHECK(!said[0]), targets.depth.level = 0;
    present(), clean();
}

static void generated(void) {
    use(0, 1), run(SCENE_DRAWN);
    EXPECT("||| depth2 <motion > prepare rebind cpu ");
    CHECK(wanted_size[2] == 1280 && !wanted_size[4] && asked.shift[0] == 0 && asked.shift[1] == 0 && asked.bias == 0 && asked.objects && asked.particles == 4 && gave.jx == 0 && gave.ow == 1920);
    present(), objects = 0, moves = 0, run(SCENE_DRAWN), CHECK(gave.reset && !asked.objects), moves = 1, objects = 1;
    present(), cut = 1, run(SCENE_DRAWN), CHECK(gave.reset), cut = 0;
    present(), block = 0, run(SCENE_DRAWN), CHECK(gave.reset), block = 1;
    present(), kept = 1, clean(), run(SCENE_DRAWN), CHECK(gave.depth == IMG(9) && strstr(done, "depth2 ")), kept = 0;
    const VkExecTarget z = targets.depth;
    for (int i = 0; i < 4; i++) {
        present(), clean();
        if (i == 0) targets.depth.base_layer = 1;
        if (i == 1) targets.depth.format = VK_FORMAT_D16_UNORM;
        if (i == 2) targets.depth.width = 640;
        if (i == 3) targets.depth.height = 360;
        run(SCENE_DRAWN), EXPECT("||| depth2 "), targets.depth = z;
    }
    present(), next_size = NULL, clean(), run(SCENE_DRAWN), EXPECT("||| depth2 "), CHECK(strstr(said, "no memory")), next_size = &size;

    // The HUD and the window
    present(), clean(), hud = 1, vk_dlaa_hud(&ex), EXPECT(""), CHECK(!hud_ready);      // no motion this frame
    vk_dlaa_sub_end(&ex), EXPECT("");
    run(SCENE_DRAWN), clean(), hud = 0, vk_dlaa_hud(&ex), EXPECT(""), CHECK(hud_ready), hud = 1;
    ex.dirty = 0, vk_dlaa_hud(&ex), CHECK(ex.dirty == VK_EXEC_DIRTY_ALL);
    EXPECT("end ||| hudless4 rebind begin cpu ");
    vk_dlaa_sub_end(&ex), EXPECT(""), window = 1;
    vk_dlaa_sub_end(&ex), EXPECT("||| generate3 rebind cpu "), vk_dlaa_sub_end(&ex), EXPECT("");
    present(), run(SCENE_DRAWN), clean(), window_target.level = 1, vk_dlaa_sub_end(&ex), EXPECT("||| rebind cpu "), window_target.level = 0;
    present(), run(SCENE_DRAWN), clean(), window_target.base_layer = 1, vk_dlaa_sub_end(&ex), EXPECT("||| rebind cpu "), window_target.base_layer = 0;
    prepared = 0, present(), run(SCENE_DRAWN), clean(), vk_dlaa_hud(&ex), vk_dlaa_sub_end(&ex), EXPECT(""), prepared = 1;

    // HDR: from the float picture, if it is the one from before the HUD
    hdr = 1, copy_from = 4, present(), run(SCENE_DRAWN), clean(), vk_dlaa_hud(&ex), vk_dlaa_sub_end(&ex);
    EXPECT("end ||| hudless4hdr rebind begin cpu ||| generate4 rebind cpu ");
    copy_from = 5, present(), run(SCENE_DRAWN), vk_dlaa_hud(&ex), clean(), vk_dlaa_sub_end(&ex), EXPECT("||| rebind cpu "), CHECK(strstr(said, "another picture"));
    copy_from = 4, copy_format = 1, present(), run(SCENE_DRAWN), vk_dlaa_hud(&ex), clean(), vk_dlaa_sub_end(&ex), EXPECT("||| rebind cpu "), copy_format = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    copy_known = 0;
    for (int i = 0; i < 4; i++) present(), run(SCENE_DRAWN), vk_dlaa_hud(&ex), clean(), vk_dlaa_sub_end(&ex), EXPECT("||| rebind cpu "), CHECK(i > 1 ? !said[0] : strstr(said, "no copy") != NULL);
    copy_known = 1;

    // A chunked replay plans the picture before the HUD
    VkExecJob j;
    present(), hdr = 1, handled_ = 0, window = 0, CHECK(!vk_dlaa_hud_plan(&ex, &j)), handled_ = 1, hud = 0, CHECK(!vk_dlaa_hud_plan(&ex, &j)), hud = 1;
    CHECK(vk_dlaa_hud_plan(&ex, &j) && j.kind == VK_JOB_FG_HUD && j.scene.image == IMG(4)), clean();
    vk_dlaa_exec(&ex, &j), EXPECT("");                 // the scene's record found nothing to give
    ex.chunked = 1, vk_dlaa_hud(&ex), EXPECT(""), hud = 0, window = 1, vk_dlaa_hud_plan(&ex, &j), hud = 1, vk_dlaa_hud_plan(&ex, &j), ex.chunked = 0;
    run(SCENE_DRAWN), clean(), ex.chunked = 1, vk_dlaa_hud(&ex), EXPECT(""), ex.chunked = 0, vk_dlaa_exec(&ex, &j), EXPECT("||| hudless24hdr rebind cpu ");
    hdr = 0, copy_from = 24, vk_dlaa_sub_end(&ex), EXPECT("||| generate24 rebind cpu ");
    present(), handled_ = 1, vk_dlaa_hud_plan(&ex, &j), handled_ = 0, run(SCENE_DRAWN), clean(), vk_dlaa_sub_end(&ex), EXPECT("||| generate23 rebind cpu ");
    window = hud = 0;
}

static void others(void) {
    // The motion blur alone
    use(0, 0), blur = 1, present(), EXPECT("fg forget restart anew "), CHECK(scene_use.blurred && !scene_use.late_effects);
    VkImageView mv = VIEW(1);
    CHECK(vk_dlaa_scene_motion(&ex, 1280, 720, &mv) && mv == VIEW(63)), EXPECT("(motion ) rebind ");
    CHECK(asked.objects && !asked.shift[0] && wanted_size[2] == 1280 && wanted_size[3] == 720 && !wanted_size[4]);
    run(SCENE_DRAWN), EXPECT("depth2 ");
    mv = VIEW(1), CHECK(!vk_dlaa_scene_motion(&ex, 1279, 720, &mv) && !vk_dlaa_scene_motion(&ex, 1280, 719, &mv));
    targets.color.height = 1, CHECK(!vk_dlaa_scene_motion(&ex, 1280, 720, &mv)), targets.color.height = 720;
    targets.depth.width = 1, CHECK(!vk_dlaa_scene_motion(&ex, 1280, 720, &mv)), targets.depth.width = 1280;
    targets.depth.height = 1, CHECK(!vk_dlaa_scene_motion(&ex, 1280, 720, &mv)), targets.depth.height = 720, EXPECT("");
    next_size = NULL, CHECK(!vk_dlaa_scene_motion(&ex, 1280, 720, &mv)), next_size = &size;
    lit = 0, CHECK(!vk_dlaa_scene_motion(&ex, 1280, 720, &mv)), lit = 1;
    moves = 0, CHECK(!vk_dlaa_scene_motion(&ex, 1280, 720, &mv)), made = 1, moves = 0, CHECK(!vk_dlaa_scene_motion(&ex, 1280, 720, &mv)), moves = 1;
    clean(), CHECK(vk_dlaa_scene_motion(&ex, 1280, 720, &mv) && mv == VIEW(63)), EXPECT("");     // made already
    CHECK(!vk_dlaa_scene_motion(&ex, 640, 720, &mv) && !vk_dlaa_scene_motion(&ex, 1280, 360, &mv)), made = 0;
    VkDescriptorBufferInfo b = {0};
    float px[2];
    CHECK(vk_dlaa_prev_camera(&b, px) && b.offset == 77 && px[0] == 0.125f), last_camera = 0, CHECK(!vk_dlaa_prev_camera(&b, px)), last_camera = 1;
    vk_dlaa_pending_jitter(px), CHECK(!px[0]);
    vk_dlaa_draw(&ex), EXPECT("draw "), vk_dlaa_scan_draw(&ex), EXPECT("draw "), ex.chunked = 1, vk_dlaa_draw(&ex), EXPECT(""), ex.chunked = 0;
    over = 1, vk_dlaa_draw(&ex), vk_dlaa_scan_draw(&ex), EXPECT(""), over = 0;
    // An upscaler asks for the picture's size beforehand
    use(1, 0), vk_dlaa_scene_motion(&ex, 1280, 720, &mv), CHECK(wanted_size[2] == 1920 && wanted_size[3] == 1080 && wanted_size[4] && asked.shift[0] == 0.25f);
    out[0] = 1280, out[1] = 800, vk_dlaa_scene_motion(&ex, 1280, 720, &mv), CHECK(wanted_size[2] == 1280 && wanted_size[3] == 720), out[0] = 1920, out[1] = 1080;
    blur = 0, use(0, 0), CHECK(!vk_dlaa_scene_motion(&ex, 1280, 720, &mv) && !vk_dlaa_prev_camera(&b, px));
    vk_dlaa_draw(&ex), vk_dlaa_scan_draw(&ex), EXPECT("");
    VkViewport v = {0};
    vk_dlaa_viewport(&ex, &v), CHECK(v.x == 1), vk_dlaa_pass_prep(&ex), EXPECT("plain ");
}

static void presents(void) {
    vk_dlaa_game_present(), EXPECT("game "), CHECK(menu == -1);
    fg_active = 1, vk_dlaa_game_present(), CHECK(menu == 0), open_menus = 2, said[0] = 0, vk_dlaa_game_present(), CHECK(menu == 1 && strstr(said, "a loading fade")), said[0] = 0;
    vk_dlaa_game_present(), CHECK(menu == 1 && !said[0]), open_menus = 0, vk_dlaa_game_present(), CHECK(!menu && strstr(said, "no menu")), clean();

    on = 1, present(), EXPECT("fg forget restart anew "), CHECK(strstr(said, "upscaler: FSR on") && follows == 1);
    present(), EXPECT("fg next day frame0 ");
    fg_wanted = 1, present(), EXPECT("fg next day frame0 "), CHECK(scene_use.generated);     // comes and goes beside the upscaler
    fg_wanted = 0, blur = 1, present(), EXPECT("fg next day frame0 "), blur = 0;
    run(SCENE_SCALED), present(), run(SCENE_SCALED), CHECK(!ran.reset), present();
    on = 0, present(), clean(), on = 1, present(), run(SCENE_SCALED), CHECK(ran.reset), present();   // back on: from nothing
    effects_after = 1, present(), CHECK(!scene_use.late_effects), version++, present(), CHECK(scene_use.late_effects);
    on = 0, present(), CHECK(!scene_use.late_effects && !follows), clean(), present(), EXPECT("fg next day frame0 ");
    fg_wanted = 1, blur = 1, present(), EXPECT("fg forget restart anew "), clean(), fg_wanted = 0, present(), EXPECT("fg forget restart anew "), blur = 0;
    blur = 1, present(), clean(), on = 1, present(), EXPECT("fg forget restart anew "), on = 0, present(), EXPECT("fg forget restart anew "), blur = 0;
    // DLSS and frame generation
    engine = UPSCALER_DLSS, on = 1, fg_wanted = 1, clean(), present(), CHECK(scene_use.upscaled && !scene_use.generated && strstr(said, "no frame generation while DLSS")), said[0] = 0;
    present(), CHECK(!said[0]), on = 0, present(), CHECK(scene_use.generated);
    engine = UPSCALER_FSR4, on = 1, fg_wanted = 0, clean(), present(), CHECK(strstr(said, "FSR 4.1.2 on"));
    can_run = 0, present(), CHECK(!scene_use.upscaled), can_run = 1, present(), CHECK(scene_use.upscaled);
    engine = UPSCALER_FSR3, clean();
}

static void fails(int how) {
    use(1, 0), run(SCENE_SCALED), present(), clean();
    if (how) next_size = NULL; else run_ok = 0;
    run(SCENE_SCALED);
    EXPECT(how ? "||| restart rebind " : "||| (motion ) [engine ] restart rebind ");
    CHECK(!scene_use.upscaled && !vk_upscaler_running() && !vk_dlaa_swap_img && !vk_dlaa_resolved_jitter(NULL) && (!how || strstr(said, "no memory")));
    next_size = &size, run_ok = 1, present(), CHECK(!scene_use.upscaled), present(), CHECK(!scene_use.upscaled);
}

int main(int argc, char **argv) {
    for (int i = 0; i < 8; i++) images[i].image = IMG(20 + i);
    targets = (SceneTargets){target(1, VK_FORMAT_B10G11R11_UFLOAT_PACK32, 1280, 720), target(2, VK_FORMAT_D32_SFLOAT, 1280, 720), target(6, VK_FORMAT_R8G8B8A8_UNORM, 1280, 720)};
    window_target = target(3, VK_FORMAT_R8G8B8A8_UNORM, 1920, 1080), hud_target = ex.color[0] = target(4, VK_FORMAT_B10G11R11_UFLOAT_PACK32, 1920, 1080);
    size = other_size = (SceneSize){.out = {.img = IMG(60), .view = VIEW(61)}, .motion = {.img = IMG(62), .view = VIEW(63)}};
    const char *what = argc > 1 ? argv[1] : "";
    if (!strcmp(what, "engine")) fails(0);
    else if (!strcmp(what, "memory")) fails(1);
    else if (!strcmp(what, "debug")) mv_debug = 1, use(1, 0), run(SCENE_SCALED), CHECK(strstr(done, "blit62>4") && blit.srcOffsets[1].x == 1280 && blit.srcOffsets[1].y == 720 && blit.dstOffsets[1].x == 1920);
    else upscaled(), both(), generated(), others(), presents(), use(0, 1), places();
    return 0;
}
