// The pass layer: recognition of TotK's render passes and the table of effect hooks (vk_pass.h).
#include "vk_pass.h"
#include "vk_post.h"
#include "vk_itemtype.h"
#include "vk_matlayer.h"
#include "vk_color_grade.h"
#include "vk_dlaa.h"
#include "host.h"
#include "vk_exec.h"
#include "vk_gamelights.h"
#include "vk_hud_hide.h"
#include "vk_pad_photo.h"
#include "vk_hwrt.h"
#include "vk_msaa.h"
#include "vk_particles.h"
#include "vk_rain_lens.h"
#include "vk_scene.h"
#include "vk_water.h"
#include "vk_game_ao.h"
#include "vk_wet.h"
#include "vk_skycolor.h"

// ---- Recognition

int vk_pass_gbuffer(const VkExec *ex, VkPassGbuf *g) {
    *g = (VkPassGbuf){0};
    if (ex->pass_noatt || ex->pass_w < 640 || ex->depth.format != VK_FORMAT_D32_SFLOAT || ex->depth.level) return 0;
    for (uint32_t i = 0; i < ex->pass_ncolor && i < 8; i++) {
        const VkExecTarget *t = &ex->color[i];
        if (!t->image || t->level || t->width != ex->pass_w || t->height != ex->pass_h) continue;
        if (i == 0 && t->format == VK_FORMAT_R8G8B8A8_UNORM) g->obj_id = t;
        else if (i == 1 && t->format == VK_FORMAT_R8G8B8A8_SRGB) g->albedo = t;
        else if (i == 3 && t->format == VK_FORMAT_R8G8B8A8_UNORM) g->normal = t;
        else if (t->format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && !g->scene) g->scene = t;
        else if (t->format == VK_FORMAT_R32_SFLOAT && !g->lin_depth) g->lin_depth = t;
    }
    return 1;
}

int vk_pass_is_lighting(const VkExec *ex, const VkExecTarget *scene) {
    const VkExecTarget *t = &ex->color[0];
    // Half the scene, rounded down: the scene is 2133x1199 at a 2560x1440 output with DLAA
    return scene->image && ex->pass_ncolor == 8 && t->image && t->img && !t->level &&
           t->format == VK_FORMAT_R8G8B8A8_UNORM && ex->pass_w == scene->width / 2 && ex->pass_h == scene->height / 2;
}

int vk_pass_is_lamp_light(const VkExec *ex, const VkExecTarget *scene) {
    const VkExecTarget *t = &ex->color[1];
    // A quarter of the scene, each halving rounded down
    return scene->image && ex->pass_ncolor >= 3 && t->image && t->img && !t->level && !t->base_layer &&
           t->format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && ex->color[0].format == VK_FORMAT_R8G8B8A8_UNORM &&
           ex->pass_w == scene->width / 2 / 2 && ex->pass_h == scene->height / 2 / 2;
}

int vk_pass_is_light_volumes(const VkExec *ex, const VkExecTarget *amb) {
    const VkExecTarget *t = &ex->color[0];
    return amb->image && ex->pass_ncolor == 3 && ex->depth.image && t->image == amb->image && t->level == amb->level &&
           t->base_layer == amb->base_layer && ex->color[1].image == amb->image;
}

int vk_pass_is_interior_mask(const VkExec *ex, const VkExecTarget *scene) {
    const VkExecTarget *t = &ex->color[0];
    // An eighth of the scene, each halving rounded down
    return scene->image && ex->pass_ncolor == 1 && !ex->depth.image && t->image && t->img && !t->level &&
           !t->base_layer && t->format == VK_FORMAT_R8G8B8A8_UNORM && ex->pass_w == scene->width / 2 / 2 / 2 &&
           ex->pass_h == scene->height / 2 / 2 / 2;
}

int vk_pass_is_composite(const VkExec *ex, const VkExecTarget *scene) {
    return scene->image && ex->pass_ncolor >= 1 && ex->color[0].image == scene->image && !ex->color[0].level &&
           ex->depth.format == VK_FORMAT_D16_UNORM && ex->pass_w == scene->width && ex->pass_h == scene->height;
}

int vk_pass_is_linear_depth(const VkExec *ex, const VkExecTarget *scene) {
    const VkExecTarget *t = &ex->color[0];
    return scene->image && ex->pass_ncolor == 1 && !ex->depth.image && t->image && t->format == VK_FORMAT_R32_SFLOAT &&
           t->width == scene->width && t->height == scene->height && !t->level;
}

int vk_pass_is_shadow_cascade(const VkExec *ex) {
    return !ex->pass_noatt && ex->pass_ncolor == 0 && ex->depth.image && ex->depth.format == VK_FORMAT_D16_UNORM &&
           ex->pass_w >= 256 && ex->pass_w == ex->pass_h;
}

// The game renders several small HDR cubes, told apart by their mip chains (64x64 in the open world):
//  - the probe of the surroundings it captures, a face a frame: 4 levels, two images that take turns;
//  - the environment cube its lighting reads, filtered from the probe two faces a frame: 5 levels, down to 4x4;
//  - scratch cubes of one level (64, 32 and 16 wide) for the filtering;
//  - the inventory's own cube, rendered as that menu opens: 7 levels, down to 1x1.
// Only the second is the environment of the scene, and only it is rendered in full on every frame of play: on the
// frame a menu opens the game renders the probe or a scratch cube and stops there.
int vk_pass_is_sky_cube(const VkExec *ex) { return vk_pass_is_env_cube_level(ex) && !ex->color[0].level; }

int vk_pass_is_env_cube_level(const VkExec *ex) {
    if (ex->pass_noatt || ex->pass_ncolor != 1) return 0;
    const VkExecTarget *t = &ex->color[0];
    uint32_t w = t->width << t->level;   // of level 0
    if (!t->image || !t->img || w < 16 || w > 128 || t->width != t->height) return 0;
    if (t->img->layers != 6 || t->img->levels < 2 || w >> (t->img->levels - 1) != 4) return 0;
    return t->format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 || t->format == VK_FORMAT_R16G16B16A16_SFLOAT;
}

int vk_pass_is_sky_lookup(const VkExec *ex) {
    const VkExecTarget *t = &ex->color[0];
    return !ex->pass_noatt && ex->pass_ncolor == 1 && !ex->depth.image && t->image && t->img && !t->level &&
           t->format == VK_FORMAT_R16G16B16A16_SFLOAT && t->width == 256 && t->height == 256 && t->img->layers == 1 &&
           t->img->levels == 1 && !t->is3d;
}

int vk_pass_is_enclosure(const VkExec *ex) {
    const VkExecTarget *t = &ex->color[0];
    return ex->pass_ncolor == 1 && t->image && t->img && !t->level && t->format == VK_FORMAT_R16_SFLOAT &&
           t->width == 16 && t->height == 16 && t->img->layers == 6 && t->base_layer < 6;
}

int vk_pass_scene_color(VkFormat f) {
    return f == VK_FORMAT_B10G11R11_UFLOAT_PACK32 || f == VK_FORMAT_R16G16B16A16_SFLOAT;
}

// A target of the scene's shape (resolution.c's scene size, within 5 %; the dynamic resolution tiers keep it). In the
// inventory the game renders the items' icons as the slots fill in, each through a G-buffer and a light target of its
// own with a D32F depth, square (432x432 or 426x426 at a 3840x2160 scene) and with no wider G-buffer before it in the
// frame; DLSS armed on that (vk_dlaa.c), scaled it to the output and wrote it over the menu, so a weapon filled the
// screen on the frames an icon was drawn.
int vk_pass_scene_shaped(const VkExecTarget *c) {
    unsigned o[2], s[2];
    res_sizes(o, s);
    uint64_t a = (uint64_t)c->width * s[1], b = (uint64_t)c->height * s[0];
    return a * 20 >= b * 19 && b * 20 >= a * 19;
}

// More than half the scene size resolution.c set, on each side (the dynamic resolution tiers go down to 80 %). Around
// the quick weapon menu the only G-buffer before the scene's end is at times the half-size one (1920x1080 at a
// 3840x2160 scene), and the half-size RGBA16F effects target with its D32F depth armed; DLSS scaled the effects to the
// output in place of the scene, which showed dark and blurred for that frame.
int vk_pass_scene_large(const VkExecTarget *c) {
    unsigned o[2], s[2];
    res_sizes(o, s);
    return c->width * 2 > s[0] && c->height * 2 > s[1];
}

// The bloom chain's first pass: at most a quarter of the scene's width, into level 0 of a scene colour target. At some
// views (seen in the yard of Lookout Landing) the game draws a full-screen pass without depth into the light target,
// then a half-size scene colour target and its mips, and only then the light target with the scene depth. Level 1 of
// those mips is a quarter of the scene's width; taken for the bloom it ended the scene before anything was armed, DLSS
// skipped those frames, and the picture flickered between anti-aliased frames and plain ones as the view changed.
// The pass also has the scene's shape (resolution.c's scene size, within 5 %) and no depth. In rain by a waterfall the
// game drew two transparents into the light target with the scene depth before its sky lookups (25x25 and 256x256
// RGBA16F) and its quarter-size particles (960x540 RGBA16F with a depth of their own), which then ended the armed
// scene: DLSS ran before the mist and most transparents, which were drawn over its picture unprocessed, on runs of
// frames, and the mist in the distance darkened or brightened for a frame wherever a frame in between came out whole.
int vk_pass_is_bloom_start(const VkExec *ex, uint32_t scene_w) {
    const VkExecTarget *c = &ex->color[0];
    if (!ex->pass_w || ex->pass_w * 4 > scene_w || !c->image || !vk_pass_scene_color(c->format) || c->level ||
        ex->depth.image)
        return 0;
    unsigned o[2], s[2];
    res_sizes(o, s);
    uint64_t a = (uint64_t)ex->pass_w * s[1], b = (uint64_t)ex->pass_h * s[0];
    return a * 20 >= b * 19 && b * 20 >= a * 19;
}

// A pass that draws geometry into a G-buffer: three or more colour targets with a D32F depth at least min_w wide. The
// game draws more than one a frame (a half-size one too, and one per item icon in the inventory); which one is the
// scene's stays the caller's question.
int vk_pass_is_geometry(const VkExec *ex, uint32_t min_w) {
    const VkExecTarget *z = &ex->depth;
    return ex->pass_ncolor >= 3 && z->image && z->format == VK_FORMAT_D32_SFLOAT && z->width >= min_w;
}

// ---- Hooks

static int dlaa_plan(const VkExec *ex, int pass, VkExecJob *j) {
    if (!pass || !vk_dlaa_plan(ex, j)) return 0;
    j->part = vk_particles_planned();   // particles already in the scene colour: the upscaler needs their motion
    return 1;
}
// The game's FXAA draw with fxaa off, or its scaling draw while DLSS or FSR scales the scene, skipped; its FXAA at the
// scene size before an upscaler, swapped for a copy (vk_dlaa.c).
static int dlaa_draw(VkExec *ex, VkFxDraw *d) { return vk_dlaa_skip_draw(ex, &d->fs) ? VK_FX_DRAW_SKIP : 0; }
static void dlaa_scan_draw(VkExec *s, const GfxShader *fs) { (void)fs, vk_dlaa_scan_draw(s); }
// Cel shading off (TOTK_CEL_SHADING=0): a cel-shaded fragment shader is swapped for its smooth companion after the
// shader memo and before the pipeline memo, so the toggle takes effect on the next draw (vk_cel.c vk_cel_select).
static int cel_draw(VkExec *ex, VkFxDraw *d) {
    (void)ex;
    if (d->has_fs && d->fs) d->fs = vk_cel_select(d->fs);
    return 0;
}

// In replay order, indexed by the VK_FX_HOOK_* names. At a pass start contact shadows come before the scene effects,
// which read the scene colour the march darkened, and DLAA's records last, as it copies the lit scene both finished. At
// a draw: DLSS's skip, then cel shading's swap, the material layer's and the
// ray-traced character shadows' textures (with the characters' ambient light, which swaps the shader once more), then the scene's tonemap mark (vk_scene.c), then the colour grade, which
// sees the tonemap draw with the shader it is recorded with, then the HUD hide, which marks that draw too (the colour
// grade's stand-in has the size of the target it replaces) and skips the HUD's draws after it.
const VkFxHook vk_fx_hooks[VK_FX_HOOKS] = {
    // The water in the G-buffer, between its passes and the second lighting: before everything that reads the lit scene
    [VK_FX_HOOK_WATER] = {.name = "realistic water", .plan = vk_water_plan, .exec = vk_water_exec, .revive = 1},
    // A copy of the normals before the composite, for the wet surfaces among the scene effects after it
    [VK_FX_HOOK_WET] = {.name = "wet surfaces' normals", .plan = vk_wet_plan, .exec = vk_wet_keep, .revive = 1},
    // The game's own ambient occlusion scaled in its lighting target before the composite reads it
    [VK_FX_HOOK_GAME_AO] = {.name = "the game's ambient occlusion", .plan = vk_game_ao_plan, .exec = vk_game_ao_exec,
                            .revive = 1},
    [VK_FX_HOOK_CONTACT] = {.name = "contact shadows", .plan = vk_contact_plan, .exec = vk_contact_exec, .at_flush = 1,
                            .revive = 1},
    [VK_FX_HOOK_SCENE] = {.name = "scene effects", .plan = vk_scene_plan, .exec = vk_scene_exec,
                          .flush_prep = vk_msaa_flush, .at_flush = 1, .revive = 1},
    [VK_FX_HOOK_DLSS] = {.name = "DLSS", .plan = dlaa_plan, .exec = vk_dlaa_exec, .pass_prep = vk_dlaa_pass_prep,
                         .draw = dlaa_draw, .scan_draw = dlaa_scan_draw},
    [VK_FX_HOOK_CEL] = {.name = "cel shading", .draw = cel_draw},
    [VK_FX_HOOK_MATL] = {.name = "material layer", .draw = vk_matlayer_draw, .scan_draw = vk_matlayer_scan_draw},
    // After the material layer: it changes the shader that row gave a marked draw, and marks only what has no mark
    [VK_FX_HOOK_ITEMTYPE] = {.name = "gloss per type of item", .draw = vk_itemtype_draw},
    [VK_FX_HOOK_CHAR_SUN] = {.name = "character sun shadows and ambient light", .draw = vk_hwrt_char_draw},
    [VK_FX_HOOK_TONEMAP] = {.name = "tonemap mark", .draw = vk_scene_tonemap_draw},
    // The game's tonemap draw renders into a stand-in, graded before the HUD once its pass ends (SDR only).
    [VK_FX_HOOK_COLOR_GRADE] = {.name = "colour grade", .draw = vk_color_grade_draw, .scan_draw = vk_color_grade_scan_draw, .pass_end = vk_color_grade_exec},
    // After the grade's row, so that its pass_end sees the graded picture
    [VK_FX_HOOK_POST] = {.name = "finished picture", .draw = vk_post_draw, .pass_end = vk_post_tonemap_end},
    // The sky lookup, recoloured once its pass ends, before anything reads it. The environment is changed as the
    // lighting starts and put back after the late effects of the scene stage's row, which are lit by it too.
    [VK_FX_HOOK_SKYCOLOR] = {.name = "sky colour", .draw = vk_skycolor_draw, .pass_end = vk_skycolor_pass_end},
    [VK_FX_HOOK_ENVCOLOR] = {.name = "environment colour", .plan = vk_envcolor_plan, .exec = vk_envcolor_exec},
    [VK_FX_HOOK_GAMELIGHTS] = {.name = "the game's lamps", .draw = vk_gamelights_draw, .scan_draw = vk_gamelights_scan_draw},
    // Drops on the lens over the graded picture, before the HUD.
    [VK_FX_HOOK_RAIN_LENS] = {.name = "rain on the lens", .draw = vk_rain_lens_draw, .pass_end = vk_rain_lens_pass_end},
    [VK_FX_HOOK_PAD_PHOTO] = {.name = "Purah Pad photo", .draw = vk_pad_photo_draw, .pass_end = vk_pad_photo_pass_end},
    [VK_FX_HOOK_HUD_HIDE] = {.name = "HUD hide", .draw = vk_hud_hide_draw, .scan_draw = vk_hud_hide_scan_draw},
};
const int vk_fx_nhooks = VK_FX_HOOKS;

void vk_fx_pass_begin(VkExec *ex) {
    for (int i = 0; i < vk_fx_nhooks; i++) {
        const VkFxHook *k = &vk_fx_hooks[i];
        if (k->pass_prep) k->pass_prep(ex);
        VkExecJob j;
        if (k->plan && !ex->chunked) {
            ex->plan_pass_start = 1;
            int due = k->plan(ex, 1, &j);
            ex->plan_pass_start = 0;
            if (due) k->exec(ex, &j);
        }
    }
}

void vk_fx_flush(VkExec *ex) {
    for (int i = 0; i < vk_fx_nhooks; i++) {
        const VkFxHook *k = &vk_fx_hooks[i];
        if (!k->at_flush || !k->plan) continue;
        if (k->flush_prep) k->flush_prep(ex);
        VkExecJob j;
        if (!ex->chunked) {
            ex->plan_pass_start = 0;
            int due = k->plan(ex, 0, &j);
            if (due) k->exec(ex, &j);
        }
    }
}

// A whole-target clear outside a pass (vk_exec.c clear_color, clear_ds) clears the image directly without calling
// vk_exec_pass_begin, so the effects waiting for the pass after the composite did not run first. The cleared target can
// share pool memory with an image they read: right after the lighting composite the game clears a half-size RGBA16F
// target that lies over the full-size RGBA8 shading normal, and the clear zeroed its first 384 rows (issue #376: no
// contact shadows above a line at scene row 384, with the camera turned down toward the sun). The flush-time rows plan
// here as at a pass start, as a chunked replay's scan does at every clear (vk_exec.c scan); a plan that sees the
// composite's own targets still waits.
void vk_fx_before_clear(VkExec *ex) {
    if (ex->chunked) return;
    for (int i = 0; i < vk_fx_nhooks; i++) {
        const VkFxHook *k = &vk_fx_hooks[i];
        if (!k->at_flush || !k->plan) continue;
        VkExecJob j;
        if (k->plan(ex, 1, &j)) {
            if (k->flush_prep) k->flush_prep(ex);
            k->exec(ex, &j);
        }
    }
}

int vk_fx_draw(VkExec *ex, VkFxDraw *d) {
    for (int i = 0; i < vk_fx_nhooks; i++) {
        int r = vk_fx_hooks[i].draw ? vk_fx_hooks[i].draw(ex, d) : 0;
        if (r & VK_FX_DRAW_PASS_END) ex->fx_end |= 1u << i;
        if (r & VK_FX_DRAW_SKIP) return 1;
    }
    return 0;
}

void vk_fx_scan_draw(VkExec *s, const GfxShader *fs) {
    for (int i = 0; i < vk_fx_nhooks; i++)
        if (vk_fx_hooks[i].scan_draw) vk_fx_hooks[i].scan_draw(s, fs);
}

void vk_fx_pass_end(VkExec *ex) {
    uint32_t m = ex->fx_end;
    ex->fx_end = 0;
    for (int i = 0; m; i++, m >>= 1)
        if (m & 1) vk_fx_hooks[i].pass_end(ex);
}

int vk_fx_end_due(const VkExec *ex, int hook) { return ex->fx_end >> hook & 1; }

static void revive_opt(VkExecTarget *t) {
    const VkTexImage *ti = t->img ? vk_texture_get(t->tex) : NULL;
    t->img = ti, t->image = ti ? ti->image : VK_NULL_HANDLE;
}

int vk_fx_revive(VkExecJob *j) {
    revive_opt(&j->sun);
    revive_opt(&j->amb);
    revive_opt(&j->fog_in);
    revive_opt(&j->fog_t);
    revive_opt(&j->half_depth);
    revive_opt(&j->lamps);
    revive_opt(&j->interior);
    revive_opt(&j->albedo);
    revive_opt(&j->normal);
    revive_opt(&j->encl);
    revive_opt(&j->shadow);
    revive_opt(&j->obj_id);
    revive_opt(&j->sky_cube);
    revive_opt(&j->hw_depth);
    const VkTexImage *si = vk_texture_get(j->scene.tex), *di = vk_texture_get(j->depth.tex);
    if (!si || !di) return 0;
    j->scene.img = si, j->scene.image = si->image, j->depth.img = di, j->depth.image = di->image;
    return 1;
}
