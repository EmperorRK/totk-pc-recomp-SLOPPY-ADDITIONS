// See vk_dlaa.h. The parts: scene_follow.c tells where the game is in its frame, cam_jitter.c shifts the scene,
// scene_motion.c makes the motion of its pixels, upscaler.c runs the engine, game_fxaa.c leaves out the game's draws the
// result replaces. This file puts them in order.
//
// The upscaler runs once a frame, either in place, when the scene is over and as large as the output: bloom, tonemap
// and HUD then work on its picture; or, from a smaller scene, at the pass in which the game scales it: the picture goes
// into that pass's target, and whatever the game draws from the scene in larger passes until the end of the frame reads
// the picture instead (vk_dlaa_swap_img, vk_texdesc.c), for on 1.4.3 a tonemap may do the scaling and would otherwise
// bring the shifted scene to the screen. The HUD comes later and is neither shifted nor upscaled.
//
// Frame generation (vk_fg.cpp) wants three things of the frame, with or without an upscaler: at the scene's end its
// depth and motion, before the HUD the finished picture, and after the copy into the window's texture the generated
// frame itself.
//
// Chunked replays: the scan plans, in the order of the game's commands, and a chunk records what was planned before its
// op, once the chunks before it are done. The targets a plan names were looked up without making anything, so the record
// looks their images up again (present_day).
#include "vk_dlaa.h"

#include <string.h>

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

const VkTexImage *vk_dlaa_swap_img;
VkImageView vk_dlaa_swap_view;
int vk_dlaa_fg_on;

static struct {
    int broken;                  // the engine failed: off for the rest of the run
    int fresh;                   // what the engine remembers does not fit the next frame
    SceneSize *size;             // the last picture's,
    VkImage from;                // and the light target it was made from
    float shift[2];              // the shift of the scene in it
    uint64_t made;               // its frame
    uint64_t pictures, missed, cuts[3];   // for the log. cuts: another size, no motion or a cut, another target
    uint8_t particles;           // the frame's particles in the scene (VkExecJob.part)
} up;

static struct {                  // frame generation, this frame
    int ready;                   // it has the depth and motion
    int planned;                 // a scan found the window's texture
    int done;
    int hdr;                     // the display is, so the float picture is what counts
    VkExecTarget picture;        // the picture before the HUD
} gen;

static uint64_t this_frame(void) { return __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1; }

static void present_day(VkExecTarget *t) {
    const VkTexImage *i = t->tex ? vk_texture_get(t->tex) : NULL;
    if (i) t->img = i, t->image = i->image;
}

// The targets of the scene as the record at hand may use them.
static int scene_now(const VkExec *ex, SceneTargets *t) {
    const int lit = scene_targets(t);
    if (ex->chunked) present_day(&t->color), present_day(&t->depth), present_day(&t->classes);
    return lit;
}

int vk_upscaler_running(void) { return scene_use.upscaled && up.pictures ? vk_upscaler_engine() : UPSCALER_OFF; }

int vk_dlaa_scales(void) {
    unsigned out[2], scene[2];
    res_sizes(out, scene);
    return scene_use.upscaled && scene[0] < out[0];
}

// ---- the scene's motion
static SceneMotionAsk motion_ask(const SceneTargets *t, const VkExecTarget *depth, VkImageView view, int objects) {
    SceneMotionAsk a = {.scene = t, .depth = depth, .depth_view = view, .objects = objects, .particles = up.particles};
    if (scene_use.upscaled) cam_shift(a.shift), a.bias = upscaler_bias();
    return a;
}

int vk_dlaa_scene_motion(VkExec *ex, uint32_t w, uint32_t h, VkImageView *mv) {
    SceneTargets t;
    SceneSize *s;
    int moves;
    if (!scene_followed() || !scene_now(ex, &t)) return 0;
    if (!scene_motion_made(&s, &moves)) {
        if (t.color.width != w || t.color.height != h || t.depth.width != w || t.depth.height != h) return 0;
        unsigned out[2], scene[2];
        res_sizes(out, scene);
        const int scales = scene_use.upscaled && w < out[0];   // the images the upscaler will ask for
        s = scene_size(w, h, scales ? out[0] : w, scales ? out[1] : h, scene_use.upscaled);
        if (!s) return 0;
        VkExecTarget own;
        VkImageView view;
        const VkExecTarget *depth = scene_depth(&t.depth, &own, &view);
        const SceneMotionAsk a = motion_ask(&t, depth, view, 1);
        const VkProfSpan span = vk_prof_begin(ex->cb, PROF_UP_MV);
        moves = scene_motion(ex, s, &a);
        vk_prof_end(ex->cb, &span, 1);
        ex->recorded += 6;
        vk_exec_draw_new_cb(ex);
    }
    if (!moves || s->w != w || s->h != h) return 0;
    *mv = s->motion.view;
    return 1;
}

int vk_dlaa_prev_camera(VkDescriptorBufferInfo *block, float shift[2]) {
    if (!scene_followed() || !scene_last_camera(block)) return 0;
    cam_shift_due(shift);
    return 1;
}

void vk_dlaa_pending_jitter(float px[2]) {
    px[0] = px[1] = 0;
    if (scene_use.upscaled && !scene_handled()) cam_shift_due(px);
}

int vk_dlaa_resolved_jitter(float px[2]) {
    const int yes = scene_use.upscaled && up.made == this_frame();
    if (px) px[0] = yes ? up.shift[0] : 0, px[1] = yes ? up.shift[1] : 0;
    return yes;
}

// ---- frame generation: the scene's end
static int generator_takes(const VkExecTarget *z, uint32_t w, uint32_t h) {
    if (!z->level && !z->base_layer && z->format == VK_FORMAT_D32_SFLOAT && z->width == w && z->height == h) return 1;
    static int told;
    if (!told) told = 1, rt_log("fg: the scene's depth is not an image of its own (format %d, level %u, layer %u): no frame generation", (int)z->format, z->level, z->base_layer);
    return 0;
}

static void generator_gets(VkExec *ex, VkFgScene camera, const SceneSize *s, const VkExecTarget *depth, const float shift[2], int fresh) {
    unsigned out[2], scene[2];
    res_sizes(out, scene);
    camera.depth = depth->image, camera.mv = s->motion.img, camera.w = s->w, camera.h = s->h, camera.ow = out[0], camera.oh = out[1];
    camera.jx = shift[0], camera.jy = shift[1], camera.reset = fresh;
    gen.ready = vk_fg_prepare(ex->cb, &camera);
}

// The game's camera, into *s; it keeps the last one where there is none. -1: none; 1: it jumped since the last frame
static int camera_now(VkFgScene *s) {
    const float *rows = cam_block() ? (const float *)vk_usnap_bytes(cam_block(), 11 * 16) : NULL;
    return rows ? vk_fg_camera(rows, nvn_depth_minus_w(), cam_block_depth_range(), s) : -1;
}

static void scene_for_generator(VkExec *ex, const SceneTargets *t) {
    const uint64_t t0 = kern_now_ns();
    vk_exec_barrier(ex);
    cam_scene_depth(t->depth.image);
    if (!generator_takes(&t->depth, t->color.width, t->color.height)) return;
    SceneSize *s = scene_size(t->color.width, t->color.height, t->color.width, t->color.height, 0);
    if (!s) {
        static int told;
        if (!told) told = 1, rt_log("fg: no memory for the motion of %ux%u: no frame generation", t->color.width, t->color.height);
        return;
    }
    VkExecTarget own;
    VkImageView view;
    const VkExecTarget *depth = scene_depth(&t->depth, &own, &view);
    VkFgScene camera = {0};
    const int cut = camera_now(&camera);
    const SceneMotionAsk a = motion_ask(t, depth, view, vk_fg_objects_on());
    vk_fg_mark(ex->cb, FG_T_MV0);
    const int moves = scene_motion(ex, s, &a);
    vk_fg_mark(ex->cb, FG_T_MV1);
    generator_gets(ex, camera, s, depth, a.shift, !moves || cut);
    ex->recorded += 6;
    vk_exec_draw_new_cb(ex);
    vk_fg_cpu(kern_now_ns() - t0);
}

// ---- the upscaler
static void broken(VkExec *ex) {
    up.broken = 1, scene_use.upscaled = 0;
    cam_restart();               // no shift any more, or the picture would stay off by one
    vk_exec_draw_new_cb(ex);     // whatever it had bound by then
}

static void log_pictures(const SceneSize *s) {
    if (up.pictures != 1 && up.pictures != 300 && up.pictures % 3600) return;
    rt_log("upscaler: %llu pictures by %s, now %ux%u from %ux%u; %llu frames without one, motion in %llu, none in %llu; started afresh "
           "for another size %llu times, a cut or no camera %llu, another target %llu; the shift rested %llu times",
           (unsigned long long)up.pictures, upscaler_name(vk_upscaler_engine()), s->out_w, s->out_h, s->w, s->h, (unsigned long long)up.missed,
           (unsigned long long)scene_motion_count(1), (unsigned long long)scene_motion_count(0), (unsigned long long)up.cuts[0],
           (unsigned long long)up.cuts[1], (unsigned long long)up.cuts[2], (unsigned long long)cam_shift_rests());
}

static void afresh(int reason) { up.fresh = 1, up.cuts[reason]++; }

// `to`: the target of the game's scaling pass, or NULL: the scene itself.
static void picture(VkExec *ex, const SceneTargets *t, const VkExecTarget *to) {
    const VkExecTarget *c = &t->color, *into = to ? to : c;
    VkCommandBuffer cb = ex->cb;
    const int engine = vk_upscaler_engine();
    vk_exec_barrier(ex);
    SceneSize *s = scene_size(c->width, c->height, into->width, into->height, 1);
    if (!s) {
        rt_log("upscaler: no memory for %ux%u from %ux%u: off until the next start", into->width, into->height, c->width, c->height);
        broken(ex);
        return;
    }
    VkExecTarget own;
    VkImageView view;
    const VkExecTarget *depth = scene_depth(&t->depth, &own, &view);
    const SceneMotionAsk a = motion_ask(t, depth, view, 1);
    if (scene_use.generated) vk_fg_mark(cb, FG_T_MV0);
    VkProfSpan span = vk_prof_begin(cb, PROF_UP_MV);
    const int moves = scene_motion(ex, s, &a);
    if (scene_use.generated) vk_fg_mark(cb, FG_T_MV1);
    static VkFgScene camera = {.near_m = 0.1f, .far_m = 25000, .fov_y = 0.8727f};   // until the first one is read
    const int cut = engine != UPSCALER_DLSS || scene_use.generated ? camera_now(&camera) : 0;
    if (s != up.size) afresh(0);
    if (!moves || (cut > 0 && engine != UPSCALER_DLSS)) afresh(1);
    if (c->image != up.from) afresh(2);
    vk_prof_end(cb, &span, 1);
    if (scene_use.generated && generator_takes(depth, s->w, s->h)) {
        const uint64_t t0 = kern_now_ns();
        generator_gets(ex, camera, s, depth, a.shift, up.fresh || cut);
        ex->recorded += 2;
        vk_fg_cpu(kern_now_ns() - t0);
    }

    const UpscalerFrame f = {.color = c, .depth = depth, .depth_view = view, .size = s, .shift = {a.shift[0], a.shift[1]}, .camera = &camera, .reset = up.fresh,
                             .color_view = vk_exec_target_view(c->img, c->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, c->level, c->base_layer, 1, 0)};
    span = vk_prof_begin(cb, PROF_UP_EVAL);
    const int ok = upscaler_run(ex, &f);
    vk_prof_end(cb, &span, 1);
    if (!ok) {
        broken(ex);
        return;
    }
    up.fresh = 0, up.size = s, up.from = c->image;
    up.made = this_frame(), up.shift[0] = a.shift[0], up.shift[1] = a.shift[1];
    vk_cfx_barrier(cb);
    vk_mvcheck_output(cb, s->out.img, s->out_w, s->out_h);   // TOTK_MV_CHECK (test)
    if (to) vk_post_upscaled(ex, s->out.img, s->out.view, s->out_w, s->out_h);

    static int show = -1;        // TOTK_DLAA_MVDEBUG=1 (test): the motion as light, right in red and down in green
    if (show < 0) show = rt_knob("DLAA_MVDEBUG", "0");
    const VkCfxImg *from = show ? &s->motion : &s->out;
    const VkImageBlit all = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{0}, {(int32_t)from->w, (int32_t)from->h, 1}},
                             .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, into->level, into->base_layer, 1},
                             .dstOffsets = {{0}, {(int32_t)s->out_w, (int32_t)s->out_h, 1}}};
    vkCmdBlitImage(cb, from->img, VK_IMAGE_LAYOUT_GENERAL, into->image, VK_IMAGE_LAYOUT_GENERAL, 1, &all, VK_FILTER_NEAREST);
    vk_cfx_barrier(cb);
    if (to) vk_dlaa_swap_img = c->img, vk_dlaa_swap_view = s->out.view, vk_bind_epoch_bump();
    ex->recorded += 4;
    vk_exec_draw_new_cb(ex);

    cam_scene_depth(t->depth.image);   // the game's own, not the copy
    cam_next_shift(s->w, s->out_w);
    cam_blocks_plain(ex);
    up.pictures++;
    log_pictures(s);
}

// ---- the plan and its records
int vk_dlaa_plan(const VkExec *ex, VkExecJob *j) {
    switch (scene_pass(ex)) {
    case SCENE_LIT:              // The upscalers alone keep the depth of the scene's end: DLSS did slightly worse with the copy
        *j = (VkExecJob){.kind = VK_JOB_SCENE_DEPTH};
        return scene_use.generated;
    case SCENE_DRAWN:
        *j = (VkExecJob){.kind = VK_JOB_DLSS};
        return 1;
    case SCENE_SCALED:
        *j = (VkExecJob){.kind = VK_JOB_DLSS, .scene = ex->color[0]};
        return 1;
    default:
        return 0;
    }
}

static void picture_before_hud(VkExec *ex, const VkExecTarget *t) {
    vk_exec_barrier(ex);
    vk_fg_hudless(ex->cb, t->image, t->format, t->level, t->base_layer, t->width, t->height, gen.hdr);
    ex->recorded += 4;
    vk_exec_draw_new_cb(ex);
    gen.picture = *t;
}

void vk_dlaa_exec(VkExec *ex, const VkExecJob *j) {
    VkExecTarget given = j->scene;
    if (ex->chunked || j->kind == VK_JOB_FG_HUD) present_day(&given);
    if (j->kind == VK_JOB_FG_HUD) {
        if (!gen.ready) return;
        const uint64_t t0 = kern_now_ns();
        picture_before_hud(ex, &given);
        vk_fg_cpu(kern_now_ns() - t0);
        return;
    }
    SceneTargets t;
    scene_now(ex, &t);
    if (j->kind == VK_JOB_SCENE_DEPTH) {
        scene_depth_keep(ex, &t.depth);
        return;
    }
    up.particles = j->part;
    if (scene_use.upscaled) {
        picture(ex, &t, given.tex ? &given : NULL);
        if (given.tex) vk_rain_lens_over(ex, &given);   // drops on the lens stand still, so they come after
    } else if (scene_use.generated) {
        scene_for_generator(ex, &t);
    } else {
        cam_scene_depth(t.depth.image);                 // only the motion blur wants the scene, and it has run
    }
}

// ---- frame generation: the HUD and the window
void vk_dlaa_hud(VkExec *ex) {
    VkExecTarget t;
    if (ex->chunked || !scene_hud_draw(ex, gen.ready, &t)) return;
    const uint64_t t0 = kern_now_ns();
    gen.hdr = vk_hdr_active();
    vk_exec_pass_end(ex);
    picture_before_hud(ex, &t);
    ex->dirty = VK_EXEC_DIRTY_ALL;
    vk_exec_pass_begin(ex);
    vk_fg_cpu(kern_now_ns() - t0);
}

// The scan is ahead of the record that makes the motion, so it takes the planned one for made; the copy's record looks
// again.
int vk_dlaa_hud_plan(const VkExec *ex, VkExecJob *j) {
    VkExecTarget t, window;
    const int due = scene_hud_draw(ex, scene_handled(), &t);
    gen.planned |= scene_window(&window);
    if (!due) return 0;
    gen.hdr = vk_hdr_active();
    *j = (VkExecJob){.kind = VK_JOB_FG_HUD, .scene = t};
    return 1;
}

// On an HDR display the present reads the float picture the window's texture was copied from (vk_hdr.c), so the new
// frame has to be made from that one, if it is the one that was taken before the HUD.
static int hdr_picture_fits(const VkExecTarget *window) {
    VkImage from = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    const int copied = vk_hdr_copy_source(window->image, &from, &format);
    if (copied && from == gen.picture.image && format == gen.picture.format) return 1;
    static int told;             // the first frame of each window texture always ends here: vk_hdr.c knows it from its present on
    if (told < 4)
        told++, rt_log("fg: HDR: the window shows %s (format %d, before the HUD it was %d): such frames get none in between",
                       copied ? "another picture than the one before the HUD" : "no copy of a float picture", (int)format, (int)gen.picture.format);
    return 0;
}

void vk_dlaa_sub_end(VkExec *ex) {
    VkExecTarget window;
    if (gen.done || !gen.ready || !scene_window(&window)) return;
    gen.done = 1;
    const uint64_t t0 = kern_now_ns();
    if (gen.planned) present_day(&window);
    vk_exec_barrier(ex);
    const VkExecTarget *t = !gen.hdr ? &window : hdr_picture_fits(&window) ? &gen.picture : NULL;
    if (t && !t->level && !t->base_layer) vk_fg_generate(ex->cb, ex->fence, this_frame(), t->image, t->format, t->width, t->height);
    ex->recorded += 4;
    vk_exec_draw_new_cb(ex);
    vk_fg_cpu(kern_now_ns() - t0);
}

// ---- draws and passes
void vk_dlaa_draw(VkExec *ex) {
    if (!ex->chunked && scene_followed() && !scene_over(ex)) cam_scene_draw(ex);
}
void vk_dlaa_scan_draw(const VkExec *ex) {
    if (scene_followed() && !scene_over(ex)) cam_scene_draw(ex);
}
void vk_dlaa_viewport(VkExec *ex, VkViewport *v) { cam_shift_viewport(ex, v); }
void vk_dlaa_pass_prep(VkExec *ex) { cam_blocks_plain(ex); }

// ---- presents
// Frame generation rests while the game shows the map, a menu or a fade; its screens are read on its own thread. (The
// minimap's screen is open all the time and does not count.)
void vk_dlaa_game_present(void) {
    cam_game_present();
    if (!vk_fg_active()) return;
    static const char *const screens[] = {"AppMenuBG_00", "LoadingFade_00", "EventFade_00"};
    static unsigned before = ~0u;
    const unsigned open = menu_ui_open_mask(screens, 3);
    if (open != before)
        rt_log("fg: %s%s%s%s", open & 1 ? "a menu's background is up; " : "", open & 2 ? "a loading fade is up; " : "", open & 4 ? "an event's fade is up; " : "",
               open ? "no frames in between" : "no menu or fade is up");
    before = open;
    vk_fg_menu(open != 0);
}

static int before_particles(void) {
    static unsigned read;
    static int wanted;
    if (read != cfg_version() + 1) read = cfg_version() + 1, wanted = cfg_bool("TOTK_DLAA_EFFECTS_AFTER");
    return wanted;
}

void vk_dlaa_frame(void) {
    vk_dlaa_swap_img = NULL, vk_dlaa_swap_view = VK_NULL_HANDLE;
    vk_bind_epoch_bump();
    memset(&gen, 0, sizeof gen);
    vk_fg_frame();

    const int engine = vk_upscaler_engine();
    const SceneUse was = scene_use;
    SceneUse is = {.upscaled = upscaler_can_run() && vk_upscaler_on() && !up.broken};
    // DLSS beside frame generation has never been tried on a GPU
    const int apart = is.upscaled && engine == UPSCALER_DLSS;
    if (apart && vk_fg_engine() != VK_FG_OFF) {
        static int told;
        if (!told) told = 1, rt_log("fg: no frame generation while DLSS runs");
    }
    is.generated = !apart && vk_fg_wanted();
    is.blurred = vk_mblur_objects_wanted();
    is.late_effects = is.upscaled && before_particles();
    upscaler_follow_settings(is.upscaled);

    if (is.upscaled != was.upscaled)
        rt_log("upscaler: %s %s", engine == UPSCALER_FSR4 && vk_ffx_version()[0] ? vk_ffx_version() : upscaler_name(engine), is.upscaled ? "on" : "off");
    if (is.generated != was.generated) rt_log("fg: the scene is %s", is.generated ? "followed" : "no longer followed");

    const int handled = scene_handled(), followed = scene_followed();
    scene_use = is, vk_dlaa_fg_on = is.generated;
    // Another use of the scene starts from nothing. Only what comes and goes beside a running upscaler (frame generation
    // when a menu opens, the motion blur) leaves its history alone
    if (is.upscaled != was.upscaled || followed != scene_followed() || (!is.upscaled && is.generated != was.generated)) {
        scene_forget(), cam_restart(), scene_motion_restart();
        up.fresh = 1;
        return;
    }
    if (followed && !handled) up.missed++;
    scene_next_frame(), scene_motion_frame();
    cam_frame(handled);
}
