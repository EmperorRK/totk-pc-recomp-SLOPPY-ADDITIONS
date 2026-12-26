// runtime/scene_follow.c on frames written down pass by pass, as the game draws them.
#include "scene_follow.h"
#include "platform/platform.h"
#include "vk_pass.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
static unsigned out_w, out_h, w, h;
void res_sizes(unsigned o[2], unsigned s[2]) { o[0] = out_w, o[1] = out_h, s[0] = w, s[1] = h; }

// ---- vk_pass.c's rules, shortened
#define F11 VK_FORMAT_B10G11R11_UFLOAT_PACK32
#define F16 VK_FORMAT_R16G16B16A16_SFLOAT
#define D32 VK_FORMAT_D32_SFLOAT
#define D16 VK_FORMAT_D16_UNORM
#define RGBA VK_FORMAT_R8G8B8A8_UNORM
int vk_pass_scene_color(VkFormat f) { return f == F11 || f == F16; }
int vk_pass_scene_shaped(const VkExecTarget *c) { return c->width * h == c->height * w; }
int vk_pass_scene_large(const VkExecTarget *c) { return c->width * 2 > w && c->height * 2 > h; }
int vk_pass_is_bloom_start(const VkExec *e, uint32_t scene) { return e->color[0].image && !e->depth.image && vk_pass_scene_color(e->color[0].format) && e->color[0].width * 4 <= scene; }
int vk_pass_is_geometry(const VkExec *e, uint32_t min) { return e->pass_ncolor >= 3 && e->depth.format == D32 && e->depth.width >= min; }

// ---- the game's passes
static tex_t pins[32];
static VkExecTarget target(int id, VkFormat f, unsigned tw, unsigned th) {
    return (VkExecTarget){.tex = &pins[id], .image = (VkImage)(uintptr_t)(id + 1), .format = f, .width = tw, .height = th, .samples = 1};
}
enum { CLASSES, ALBEDO, LIGHT, DEPTH, LAMP_DEPTH, OTHER_DEPTH, HALF, HALF_DEPTH, BLOOM, OUTPUT, WINDOW, SMALL, ICON, ICON_DEPTH, SECOND };
static VkExec ex;
static SceneStep step(int n, VkExecTarget c, VkExecTarget z) {
    ex.pass_ncolor = n, ex.color[0] = c, ex.depth = z, ex.pos++;
    if (n < 3) ex.color[1] = ex.color[2] = (VkExecTarget){0};
    return scene_pass(&ex);
}
#define NONE (VkExecTarget){0}
#define LIGHT_T target(LIGHT, F11, w, h)
#define DEPTH_T target(DEPTH, D32, w, h)
static SceneStep gbuffer(void) {
    ex.color[1] = target(ALBEDO, RGBA, w, h), ex.color[2] = LIGHT_T;
    return step(3, target(CLASSES, RGBA, w, h), DEPTH_T);
}
static SceneStep half_gbuffer(void) {
    ex.color[1] = target(HALF, RGBA, w / 2, h / 2), ex.color[2] = target(HALF, F11, w / 2, h / 2);
    return step(3, target(SMALL, RGBA, w / 2, h / 2), target(HALF_DEPTH, D32, w / 2, h / 2));
}
static SceneStep lamps(void) { return step(1, LIGHT_T, target(LAMP_DEPTH, D16, w, h)); }
static SceneStep blended(void) { return step(1, LIGHT_T, DEPTH_T); }      // fog, particles
static SceneStep composite(void) { return step(1, LIGHT_T, NONE); }       // half-size clouds laid over
static SceneStep bloom(void) { return step(1, target(BLOOM, F11, w / 4, h / 4), NONE); }
static SceneStep scaling(void) { return step(1, target(OUTPUT, F11, out_w, out_h), NONE); }
static SceneStep window(void) { return step(1, target(WINDOW, RGBA, out_w, out_h), NONE); }
static VkExecTarget pic, shown;
static int draw(void) { return scene_hud_draw(&ex, 1, &pic); }

static void sizes(unsigned ow, unsigned oh, unsigned sw, unsigned sh) { out_w = ow, out_h = oh, w = sw, h = sh, scene_forget(); }
static void begin(void) { scene_next_frame(), ex.fence++, ex.pos = 0; }

static void in_place(void) {
    sizes(1920, 1080, 1920, 1080), scene_use = (SceneUse){.upscaled = 1, .generated = 1};
    SceneTargets t;
    begin();
    CHECK(blended() == SCENE_NOTHING);                 // at night the light target comes before the G-buffer
    CHECK(!scene_targets(&t) && gbuffer() == SCENE_NOTHING && lamps() == SCENE_NOTHING);
    CHECK(blended() == SCENE_LIT && blended() == SCENE_NOTHING && composite() == SCENE_NOTHING);
    CHECK(scene_targets(&t) && t.color.tex == &pins[LIGHT] && t.depth.tex == &pins[DEPTH] && t.classes.tex == &pins[CLASSES]);
    CHECK(step(1, target(HALF, F16, 960, 540), target(HALF_DEPTH, D32, 960, 540)) == SCENE_NOTHING);   // half-size particles
    CHECK(scene_targets(&t) && t.color.tex == &pins[LIGHT]);
    CHECK(!draw() && !scene_over(&ex) && !scene_handled());
    CHECK(bloom() == SCENE_DRAWN && scene_over(&ex) && scene_handled() && !draw());
    CHECK(bloom() == SCENE_NOTHING && gbuffer() == SCENE_NOTHING && scene_targets(&t));   // the menu's own scene
    CHECK(blended() == SCENE_NOTHING && !draw());      // the tonemap has the depth
    composite();
    CHECK(!scene_hud_draw(&ex, 0, &pic) && draw() && pic.tex == &pins[LIGHT] && !draw() && !scene_window(&shown));
    window();
    CHECK(!draw() && scene_window(&shown) && shown.tex == &pins[WINDOW]);
    begin();                                           // without a HUD
    CHECK(!scene_window(&shown) && !scene_targets(&t) && !scene_handled() && !scene_over(&ex) && !t.classes.tex);
    CHECK(t.color.tex == &pins[LIGHT]);                // still there for the records of the last frame
    gbuffer(), blended(), bloom(), window();
    CHECK(draw() && pic.tex == &pins[LIGHT] && scene_window(&shown));
}

static void scaled(void) {
    sizes(1920, 1080, 1280, 720), scene_use = (SceneUse){.upscaled = 1, .generated = 1};
    begin(), gbuffer();
    CHECK(half_gbuffer() == SCENE_NOTHING);
    SceneTargets t;
    CHECK(!scene_targets(&t) && t.classes.width == 1280);
    CHECK(step(1, target(HALF, F16, 640, 360), target(HALF_DEPTH, D32, 640, 360)) == SCENE_NOTHING && !scene_targets(&t));
    CHECK(blended() == SCENE_LIT);
    CHECK(scaling() == SCENE_NOTHING);                 // the scope: a copy of the output's size before the scene is over
    CHECK(bloom() == SCENE_NOTHING && scene_over(&ex) && !scene_handled());
    CHECK(step(1, target(SECOND, F11, 1800, 1080), NONE) == SCENE_NOTHING && step(1, target(OUTPUT, F11, 1920, 1080), DEPTH_T) == SCENE_NOTHING);
    CHECK(scaling() == SCENE_SCALED && scene_handled() && scaling() == SCENE_NOTHING);
    CHECK(!draw() && draw() && pic.tex == &pins[OUTPUT]);     // the first draw is the scaling
    // the same without an upscaler: motion for frame generation, at the scene's end
    begin(), gbuffer(), blended(), bloom(), scaling(), CHECK(!draw());
    CHECK(step(1, target(SECOND, F16, 1920, 1080), NONE) == SCENE_NOTHING && !draw() && !draw());   // some other picture
    scaling(), CHECK(draw() && pic.tex == &pins[OUTPUT]);
    scene_use.upscaled = 0, begin(), gbuffer(), blended();
    CHECK(bloom() == SCENE_DRAWN);
    window();
    CHECK(!draw() && !scene_window(&shown));           // the scaling draw has not come
    scaling(), CHECK(!draw()), window(), CHECK(draw() && pic.tex == &pins[OUTPUT] && scene_window(&shown));
    // a scene larger than the output
    sizes(1280, 720, 1920, 1080), begin(), gbuffer(), blended();
    CHECK(bloom() == SCENE_DRAWN);
    scaling(), CHECK(!draw()), CHECK(draw() && pic.tex == &pins[OUTPUT]);
}

static void odd_frames(void) {
    sizes(1920, 1080, 1920, 1080), scene_use = (SceneUse){.upscaled = 1};
    SceneTargets t;
    begin(), gbuffer(), composite();                   // the inventory: no depth, bloom, then the menu over it
    CHECK(bloom() == SCENE_NOTHING && scene_over(&ex) && blended() == SCENE_NOTHING && !scene_targets(&t));
    begin(), gbuffer(), composite();                   // clouds before the first pass with the depth
    CHECK(blended() == SCENE_LIT && bloom() == SCENE_DRAWN);
    begin(), gbuffer(), blended(), gbuffer();          // the scope while it zooms in
    CHECK(!scene_targets(&t) && blended() == SCENE_LIT && bloom() == SCENE_DRAWN);
    begin();                                           // an item's icon: square
    ex.color[1] = target(ICON, RGBA, 432, 432), ex.color[2] = target(ICON, F11, 432, 432);
    step(3, target(ICON, RGBA, 432, 432), target(ICON_DEPTH, D32, 432, 432));
    CHECK(step(1, target(ICON, F11, 432, 432), target(ICON_DEPTH, D32, 432, 432)) == SCENE_NOTHING && bloom() == SCENE_NOTHING);
    begin(), gbuffer();
    VkExecTarget c = LIGHT_T;
    c.samples = 4;
    CHECK(step(1, c, DEPTH_T) == SCENE_NOTHING && step(1, LIGHT_T, target(DEPTH, D16, w, h)) == SCENE_NOTHING);
    CHECK(step(2, LIGHT_T, DEPTH_T) == SCENE_NOTHING && step(1, target(LIGHT, RGBA, w, h), DEPTH_T) == SCENE_NOTHING);
    CHECK(step(1, target(SECOND, F11, 1920, 1200), target(OTHER_DEPTH, D32, 1920, 1200)) == SCENE_NOTHING);
    begin(), gbuffer();                                // smaller than the G-buffer, larger than half
    CHECK(step(1, target(SECOND, F11, 1600, 900), target(OTHER_DEPTH, D32, 1600, 900)) == SCENE_NOTHING && !scene_targets(&t));
    begin(), gbuffer(), composite(), blended(), gbuffer(), bloom();   // more G-buffer: the clouds before it end nothing
    CHECK(!scene_over(&ex));
    scene_use = (SceneUse){0}, scene_forget(), begin(), gbuffer();
    CHECK(!scene_followed() && blended() == SCENE_NOTHING && !scene_targets(&t));
    scene_use.blurred = 1, begin(), gbuffer();
    CHECK(blended() == SCENE_LIT && bloom() == SCENE_DRAWN);
}

static void chunks(void) {
    sizes(1920, 1080, 1920, 1080), scene_use = (SceneUse){.upscaled = 1};
    begin(), gbuffer(), blended(), bloom();
    const uint32_t end = ex.pos;
    ex.chunked = 1, ex.pos = end - 1;
    CHECK(!scene_over(&ex));
    ex.pos = end;
    CHECK(scene_over(&ex));
    ex.pos = 1, ex.fence++;
    CHECK(scene_over(&ex));
    ex.chunked = 0;
}

static void before_particles(void) {
    sizes(1920, 1080, 1920, 1080), scene_use = (SceneUse){.upscaled = 1, .generated = 1, .late_effects = 1};
    for (int i = 0; i < 60; i++) {
        begin(), gbuffer(), lamps(), blended(), composite();
        CHECK(blended() == SCENE_NOTHING && bloom() == SCENE_DRAWN);
    }
    SceneTargets t;
    begin(), gbuffer(), lamps();
    CHECK(step(1, LIGHT_T, target(OTHER_DEPTH, D16, w, h)) == SCENE_NOTHING);   // an ability's highlight
    CHECK(blended() == SCENE_LIT && composite() == SCENE_NOTHING && !scene_over(&ex));
    CHECK(blended() == SCENE_DRAWN && scene_over(&ex) && scene_targets(&t) && t.depth.tex == &pins[DEPTH]);
    composite(), CHECK(!draw());                       // clouds: not the HUD, the bloom has not come
    bloom(), composite(), CHECK(draw());
    // the lighting again after the point: that frame and the next sixty go without
    begin(), gbuffer(), lamps(), composite();
    CHECK(blended() == SCENE_DRAWN && lamps() == SCENE_NOTHING);
    for (int i = 0; i < 60; i++) {
        begin(), gbuffer(), lamps(), composite();
        CHECK(blended() == SCENE_LIT && bloom() == SCENE_DRAWN);
    }
    begin(), gbuffer(), lamps(), composite(), CHECK(blended() == SCENE_DRAWN);
    begin(), gbuffer(), lamps(), composite(), CHECK(blended() == SCENE_DRAWN);
    begin(), gbuffer(), half_gbuffer(), lamps(), composite();        // the half-size one has another light and depth
    CHECK(lamps() == SCENE_NOTHING && blended() == SCENE_DRAWN && scene_targets(&t) && t.depth.tex == &pins[DEPTH]);
    begin(), gbuffer(), ex.color[1] = target(SECOND, F16, w, h);
    CHECK(step(3, target(CLASSES, RGBA, w, h), DEPTH_T) == SCENE_NOTHING);        // two lights: which one?
    lamps(), composite(), CHECK(blended() == SCENE_LIT);
    CHECK(step(0, NONE, NONE) == SCENE_NOTHING);
    begin();                                           // a frame without a scene (loading) does not count against it
    begin(), gbuffer(), lamps(), composite(), CHECK(blended() == SCENE_DRAWN && bloom() == SCENE_NOTHING && lamps() == SCENE_NOTHING);
    begin(), gbuffer(), lamps(), composite(), CHECK(blended() == SCENE_DRAWN);   // after the bloom it does not matter
    begin(), gbuffer(), lamps(), blended(), CHECK(bloom() == SCENE_DRAWN);       // nothing without a depth: at the bloom
    begin(), gbuffer(), lamps(), composite(), CHECK(blended() == SCENE_LIT);
    for (int i = 0; i < 90; i++) {                     // twice the same in one frame, with more scene between: never regular
        begin(), gbuffer(), lamps(), composite(), blended(), lamps(), composite();
        CHECK(blended() == SCENE_NOTHING && bloom() == SCENE_DRAWN);
    }
    for (int i = 0; i < 61; i++) begin(), gbuffer(), lamps(), composite(), blended(), bloom();
    CHECK(scene_over(&ex));
    scene_use.late_effects = 0, begin(), gbuffer(), lamps(), composite(), CHECK(blended() == SCENE_LIT);
    scene_use.late_effects = 1, scene_forget(), gbuffer(), lamps(), composite(), CHECK(blended() == SCENE_LIT);
    scene_use.late_effects = 0;
}

int main(void) {
    in_place(), scaled(), odd_frames(), chunks(), before_particles();
    return 0;
}
