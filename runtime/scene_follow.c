// See scene_follow.h. What the game does with its scene, seen in frame dumps of 1.2.1 and 1.4.3:
//
// 1. The G-buffer: three or more colour targets with a D32F depth. One of them is the light target (R11G11B10F or
//    RGBA16F), into which glowing surfaces go at once. A half-size G-buffer and one per item icon follow the same
//    shape, so the widest of the frame counts.
// 2. The lighting draws into the light target with a D16 depth of its own.
// 3. Fog, clouds, faded plants, particles: into the light target, blended, with the scene's depth or with none.
// 4. The bloom, a chain of small passes: the scene is over.
// 5. Tonemap and FXAA, and with a scene smaller than the output a pass without depth that scales it into a target of the
//    output's size.
// 6. The HUD, over that target or over the light target, in passes without depth.
// 7. One draw into the window's 8-bit texture.
#include "scene_follow.h"

#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk_pass.h"

SceneUse scene_use;

static struct {
    int gbuffer;                 // a G-buffer pass came
    uint32_t width;              // the widest one's
    int lit;                     // the lit scene is known: `now` below
    int over;                    // and drawn. Read by the chunks (scene_over)
    uint64_t over_fence;         // the submission and op it ended at
    uint32_t over_pos;
    int handled;
    int bloom;                   // the bloom has begun
    VkImage bare;                // a target the scene may have gone into without any depth
    VkImage light;               // the light target, from the G-buffer
    VkExecTarget light_depth;    // the G-buffer's depth
    VkImage lamp_depth;          // the lighting's own depth
    int composed, particles, after, wrong;   // see particles_begin
    int scaled, hud, window;     // the scaling draw, the HUD's first draw, the copy into the window's texture came
    VkExecTarget output, shown;  // the target of the scaling draw, the window's texture
} f;
static uint32_t regular;         // upscaled frames in a row in which the particles came where they are expected
static SceneTargets now;
static PlatMutex now_lock = PLAT_MUTEX_INIT;   // records read the targets while the scan is ahead of them

static uint32_t output_width(void) {
    unsigned out[2], scene[2];
    res_sizes(out, scene);
    return out[0];
}
static int output_sized(const VkExecTarget *t) {
    unsigned out[2], scene[2];
    res_sizes(out, scene);
    return t->width == out[0] && t->height == out[1];
}
static int flat(const VkExecTarget *t) { return !t->is3d && t->samples <= 1; }
static int same_size(const VkExecTarget *a, const VkExecTarget *b) { return a->width == b->width && a->height == b->height; }

static void lit_scene(const VkExecTarget *color, const VkExecTarget *depth) {
    plat_mutex_lock(&now_lock);
    now.color = *color, now.depth = *depth;
    plat_mutex_unlock(&now_lock);
    f.lit = 1, f.bare = VK_NULL_HANDLE;
}

int scene_targets(SceneTargets *t) {
    plat_mutex_lock(&now_lock);
    *t = now;
    plat_mutex_unlock(&now_lock);
    return f.lit;
}

static void scene_ends(const VkExec *ex) {
    f.over_fence = ex->fence, f.over_pos = ex->pos;
    __atomic_store_n(&f.over, 1, __ATOMIC_RELEASE);
}

// The scan ends the scene while chunks with earlier ops still record its draws. A chunk behind the end was handed out
// after the scan had come past its ops.
int scene_over(const VkExec *ex) {
    if (!__atomic_load_n(&f.over, __ATOMIC_ACQUIRE)) return 0;
    return !ex->chunked || ex->fence != f.over_fence || ex->pos >= f.over_pos;
}

int scene_handled(void) { return f.handled; }

// ---- the G-buffer
static void gbuffer(const VkExec *ex) {
    const VkExecTarget *z = &ex->depth, *classes = &ex->color[0];
    if (!f.gbuffer || z->width > f.width) f.width = z->width;
    // A second G-buffer means more scene to come (the scope while it zooms in): what was taken for the lit scene was not
    f.gbuffer = 1, f.lit = 0;

    if (classes->image && classes->format == VK_FORMAT_R8G8B8A8_UNORM && same_size(classes, z) && flat(classes)) {
        plat_mutex_lock(&now_lock);
        if (!now.classes.tex || classes->width >= now.classes.width) now.classes = *classes;
        plat_mutex_unlock(&now_lock);
    }
    if (z->width < f.width) return;
    // The one target of the depth's size in a scene colour format. Two would leave it open which is the light.
    const VkExecTarget *light = NULL;
    int found = 0;
    for (uint32_t i = 0; i < ex->pass_ncolor && i < 8; i++) {
        const VkExecTarget *t = &ex->color[i];
        if (t->image && vk_pass_scene_color(t->format) && same_size(t, z) && !t->level && flat(t)) light = t, found++;
    }
    f.light = found == 1 ? light->image : VK_NULL_HANDLE;
    f.light_depth = *z, f.lamp_depth = VK_NULL_HANDLE;
}

// ---- the point before the particles
// An upscaler that runs at the bloom takes dust and sparks along with the motion of the wall behind them, for they have
// none of their own, and wipes out the smallest. In place (the scene as large as the output) it can run before them, and
// they are drawn over its picture. They begin with the first pass into the light target that has the scene's depth and
// comes after a full-size pass without any depth, which lays the half-size clouds or fog over the scene. Those layers
// have to go in: they ask the depth, pixel by pixel, whether there is sky, and over a finished picture the shaken depth
// gave the ridges of far mountains a flickering bright line.
// The lighting is told from the rest by its depth, the first D16 depth on the light target. The highlight of an ability
// brings another D16 depth and may come before or after the fog.
// Where a frame goes differently the picture would change from one frame to the next, so the point is taken only after a
// second of frames that kept to it, and one that draws more of the scene behind it (still_scene) starts the count again.
#define REGULAR_FRAMES 60u

static int particles_begin(const VkExec *ex) {
    const VkExecTarget *c = &ex->color[0], *z = &ex->depth;
    if (!scene_use.late_effects || f.wrong || f.over || !f.light) return 0;
    if (ex->pass_ncolor != 1 || c->image != f.light || c->level) return 0;
    if (!f.lamp_depth) {
        if (z->image && z->format == VK_FORMAT_D16_UNORM) f.lamp_depth = z->image;
        return 0;
    }
    if (z->image == f.lamp_depth) return 0;
    if (c->width < output_width() || !vk_pass_scene_shaped(c) || !vk_pass_scene_large(c)) return 0;
    if (!z->image) f.composed = 1;
    if (!z->image || !f.composed) return 0;
    f.particles = f.after = 1;
    return regular >= REGULAR_FRAMES;
}

static void still_scene(const VkExec *ex) {
    if (vk_pass_is_bloom_start(ex, f.light_depth.width)) {
        f.after = 0;
        return;
    }
    int more = vk_pass_is_geometry(ex, f.width);
    for (uint32_t i = 0; i < ex->pass_ncolor && i < 8; i++)
        more |= ex->color[i].image == f.light && ex->depth.image && ex->depth.image == f.lamp_depth;
    if (more) f.particles = f.after = 0, f.wrong = 1;
}

// ---- the lit scene
// One scene colour target with the scene's D32F depth, after the G-buffer: at night the game draws such a pass before it
// too. The camera rune and the particles use smaller pairs of the same formats, so a pair has to be as large as the
// widest G-buffer and as the pair known already.
static int lit_pass(const VkExec *ex) {
    const VkExecTarget *c = &ex->color[0], *z = &ex->depth;
    if (ex->pass_ncolor != 1 || !c->image || !vk_pass_scene_color(c->format) || !flat(c)) return 0;
    if (!z->image || z->format != VK_FORMAT_D32_SFLOAT || !same_size(c, z)) return 0;
    if (c->width < SCENE_MIN_W || c->width < f.width || !vk_pass_scene_shaped(c) || !vk_pass_scene_large(c)) return 0;
    return !f.lit || (c->width >= now.color.width && c->height >= now.color.height);
}

// The game's pass that scales the scene: into one target of the output's size, wider than the scene, without depth.
static int scaling_pass(const VkExec *ex) {
    const VkExecTarget *c = &ex->color[0];
    return ex->pass_ncolor == 1 && c->image && !ex->depth.image && vk_pass_scene_color(c->format) && flat(c) &&
           c->width > now.color.width && output_sized(c);
}

SceneStep scene_pass(const VkExec *ex) {
    const VkExecTarget *c = &ex->color[0], *z = &ex->depth;
    if (f.after && scene_use.upscaled) still_scene(ex);
    // With the upscaler before the particles the scene is over ahead of the bloom, and frame generation waits for that
    if (scene_use.generated && f.lit && f.over && !f.bloom) f.bloom = vk_pass_is_bloom_start(ex, now.color.width);
    if (!scene_followed() || f.handled) return SCENE_NOTHING;

    if (vk_pass_is_geometry(ex, SCENE_MIN_W)) {
        gbuffer(ex);
        return SCENE_NOTHING;
    }
    if (particles_begin(ex)) {
        lit_scene(c, &f.light_depth);
        scene_ends(ex);
        f.handled = 1;
        return SCENE_DRAWN;
    }
    if (!f.gbuffer) return SCENE_NOTHING;

    // In the inventory the scene goes into its target without a depth and the bloom follows; a pass that looks like the
    // lit scene comes only later, with the menu in it. So such a target ends the scene at the bloom, unless a pass with
    // the depth comes first, as it does where clouds are laid over the scene.
    if (!f.lit && !f.over) {
        if (!z->image && ex->pass_ncolor == 1 && c->image && vk_pass_scene_color(c->format) && c->width >= f.width && !c->level)
            f.bare = c->image;
        if (f.bare && vk_pass_is_bloom_start(ex, f.width)) scene_ends(ex);
    }
    if (!f.over && lit_pass(ex)) {
        const int first = !f.lit;
        lit_scene(c, z);
        return first ? SCENE_LIT : SCENE_NOTHING;
    }
    if (!f.lit) return SCENE_NOTHING;

    if (!f.over) {
        // Small passes of other formats come between with the scope or the camera rune open; the bloom's rule knows them
        if (!vk_pass_is_bloom_start(ex, now.color.width)) return SCENE_NOTHING;
        scene_ends(ex);
        f.bloom = 1;
        if (scene_use.upscaled && now.color.width < output_width()) return SCENE_NOTHING;   // at the scaling pass
        f.handled = 1;
        return SCENE_DRAWN;
    }
    if (!scaling_pass(ex)) return SCENE_NOTHING;
    f.handled = 1;
    return SCENE_SCALED;
}

// ---- the HUD
static int is_8bit(VkFormat x) {
    return x == VK_FORMAT_R8G8B8A8_UNORM || x == VK_FORMAT_R8G8B8A8_SRGB || x == VK_FORMAT_B8G8R8A8_UNORM || x == VK_FORMAT_B8G8R8A8_SRGB;
}
static void window_drawn(const VkExecTarget *t) { f.shown = *t, f.window = 1; }

// The picture is finished before the first draw without depth into the target it is in: the light target where the scene
// has the output's width, else the target of the scaling draw, whose first draw is the scaling itself (render_scale
// above 100 makes a scene wider than the output, which that draw scales down). A frame without a HUD goes straight to
// the window's texture. The order of draws is all this rule has, so it starts at the bloom.
int scene_hud_draw(const VkExec *ex, int ready, VkExecTarget *picture) {
    const VkExecTarget *c = &ex->color[0];
    if (!ready || !f.lit || !f.over || !f.bloom || f.window) return 0;
    if (ex->pass_ncolor != 1 || !c->image || c->level || !flat(c) || ex->depth.image || !output_sized(c)) return 0;
    const int to_window = is_8bit(c->format);
    if (f.hud) {
        if (to_window) window_drawn(c);
        return 0;
    }
    const int scales = now.color.width != output_width();
    if (scales && !f.scaled) {
        if (vk_pass_scene_color(c->format)) f.output = *c, f.scaled = 1;
        return 0;
    }
    const VkExecTarget *in = scales ? &f.output : &now.color;
    if (!to_window && (!vk_pass_scene_color(c->format) || c->image != in->image)) return 0;
    f.hud = 1;
    if (to_window) window_drawn(c);
    *picture = *in;
    return 1;
}

int scene_window(VkExecTarget *window) {
    *window = f.shown;
    return f.window;
}

// ---- frames
static void clear(void) {
    memset(&f, 0, sizeof f);
    plat_mutex_lock(&now_lock);
    now.classes = (VkExecTarget){0};
    plat_mutex_unlock(&now_lock);
}

void scene_next_frame(void) {
    if (f.handled) regular = !f.particles ? 0 : regular < REGULAR_FRAMES ? regular + 1 : regular;
    clear();
}

void scene_forget(void) {
    clear();
    regular = 0;
}
