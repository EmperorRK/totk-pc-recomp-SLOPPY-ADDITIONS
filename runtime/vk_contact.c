// Contact shadows (TOTK_CONTACT_SHADOWS, percent, 0: off): the small shadows where things touch the ground, too fine for the
// game's shadow maps. One compute pass (shaders/contact_shadow.comp) darkens the game's lit scene in place, right after the
// game has put it together and before anything transparent, the sky or its own effects are drawn over it.
//
// The game's frame, as far as it matters here (vk_pass.c knows these passes):
//   1. for one face of a cube around the camera, how near the rock is (16x16; not in every frame)
//   2. the G-buffer: scene colour, depth, normals
//   3. the lighting at half size; its first target's alpha is how much of the sun the shadow maps let through
//   4. the composite of both into the scene colour
//   -> the march, before whatever comes next
// Only sunlight is taken away: ambient light and textures stay, and a frame without pass 3 gets no contact shadows, as
// darkening everything makes rooms and caves flat and black. Some caves count as sunlit in the game's shadow maps; for
// those the shader looks at the cube's upward face.
//
// vk_contact_plan follows the passes in the order of the replay and says when the march is due, vk_contact_exec records it.
// The two may run on different threads (vk_fx_hooks in vk_pass.c), so each has its own state.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "contact_shadow_spv.h"
#include "host.h"
#include "nvn_api.h"
#include "vk_exec.h"
#include "vk_frame.h"
#include "vk_own.h"
#include "vk_pass.h"
#include "vk_prof.h"
#include "vk_scene.h"

int vk_contact_strength(void) {   // asked at every pass, by several threads
    static unsigned of = ~0u;     // the settings' version the value is from
    static int percent;
    const unsigned now = cfg_version();
    if (__atomic_load_n(&of, __ATOMIC_ACQUIRE) != now) {
        const int s = cfg_int("TOTK_CONTACT_SHADOWS");
        __atomic_store_n(&percent, s < 0 ? 0 : s > 100 ? 100 : s, __ATOMIC_RELAXED);
        __atomic_store_n(&of, now, __ATOMIC_RELEASE);
    }
    return __atomic_load_n(&percent, __ATOMIC_RELAXED);
}

typedef struct {   // as in contact_shadow.comp; planned in VkExecJob.pc
    float scale[2], near, far, sun[3], strength;
    int32_t size[2], show, have;
} MarchParams;
enum { HAVE_OVERHEAD = 1, HAVE_NORMALS = 2 };
_Static_assert(sizeof(MarchParams) <= sizeof((VkExecJob){0}.pc), "the plan holds the parameters");

// ---- when: the plan
static struct {
    VkExecTarget scene, depth, normal;   // of the last G-buffer
    VkExecTarget sun;                    // the lighting after it; frees with its frame, so it counts in sun_frame only
    VkExecTarget cube;                   // the last look around, of cube_frame
    uint64_t sun_frame, cube_frame;
    uint64_t camera;                     // where the game's camera block is
    int due;                             // the composite has begun, and the march comes before the next pass
} seen;
enum { CUBE_FRAMES = 30 };               // the game leaves the cube out in some frames; an older one does, or the shadows would blink

static uint64_t frame_now(void) { return __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED); }   // replay and presents are in one order

static int notice(const VkExec *ex) {   // 1: a pass of the lit scene's making, or of no concern to it, so the march still waits
    // The camera block is what the fragment stage has bound at 4. The composite binds it after its beginning, so the
    // block of an earlier pass has to do; it is one and the same for the whole frame.
    const p_bind_buf *b = &ex->ubo[1][1];
    if (b->addr && b->size == VK_C4_BYTES) seen.camera = b->addr;
    VkPassGbuf g;
    vk_pass_gbuffer(ex, &g);
    if (g.scene && g.lin_depth && g.scene->img && g.scene->img->usage & VK_IMAGE_USAGE_STORAGE_BIT) {
        // a second G-buffer pass over the same scene comes after its lighting (cooking has one): that lighting stays
        if (seen.scene.image != g.scene->image || seen.depth.image != g.lin_depth->image || seen.sun_frame != frame_now()) seen.sun = (VkExecTarget){0};
        seen.scene = *g.scene, seen.depth = *g.lin_depth, seen.normal = g.normal ? *g.normal : (VkExecTarget){0};
        seen.due = 0;
    } else if (vk_pass_is_enclosure(ex)) seen.cube = ex->color[0], seen.cube_frame = frame_now();
    else if (vk_pass_is_lighting(ex, &seen.scene)) seen.sun = ex->color[0], seen.sun_frame = frame_now();
    else if (vk_pass_is_composite(ex, &seen.scene)) seen.due = seen.camera != 0;
    else return 0;
    return 1;
}

int vk_contact_plan(const VkExec *ex, int pass, VkExecJob *j) {
    const int strength = vk_contact_strength();
    if (!strength) {   // and forget everything: by the time it is switched on, the game may have freed it
        memset(&seen, 0, sizeof seen);
        return 0;
    }
    if ((pass && notice(ex)) || !seen.due) return 0;
    seen.due = 0;
    const VkExecTarget sun = seen.sun_frame == frame_now() ? seen.sun : (VkExecTarget){0};
    seen.sun = (VkExecTarget){0};

    // Rows of the camera block: the projection's x and y scale, the near and far plane, and how deep a point lies in the
    // first shadow map, which grows away from the sun.
    const float(*row)[4] = (const float(*)[4])(uintptr_t)seen.camera;
    const float *away = row[VK_C4_SHADOW + 2], long_ = sqrtf(away[0] * away[0] + away[1] * away[1] + away[2] * away[2]);
    MarchParams p = {.scale = {row[VK_C4_PROJ][0], row[VK_C4_PROJ + 1][1]}, .near = row[VK_C4_NEAR_FAR][0], .far = row[VK_C4_NEAR_FAR][1], .strength = (float)strength / 100.0f,
                     .size = {(int32_t)seen.scene.width, (int32_t)seen.scene.height}};
    if (!(p.scale[0] > 0 && p.scale[1] > 0 && p.far > 1 && long_ > 1e-6f)) return 0;
    for (int i = 0; i < 3; i++) p.sun[i] = -away[i] / long_;
    *j = (VkExecJob){.scene = seen.scene, .depth = seen.depth, .normal = seen.normal, .sun = sun};
    if (frame_now() - seen.cube_frame <= CUBE_FRAMES) j->encl = seen.cube;
    memcpy(j->pc, &p, sizeof p);
    return 1;
}

// ---- the march itself
static struct {
    int tried, ready, show, told, told_cube;
    OwnLayout layout;
    VkSampler nearest;
    VkPipeline march;
    int no_sun;                      // the last frame had no lighting pass
    unsigned frames, changes;        // since that changed, and how often it did
} C;

static int ready(void) {
    if (C.tried) return C.ready;
    C.tried = 1;
    const VkDescriptorType READ = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    C.ready = own_layout(&C.layout, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(MarchParams), 5,
                         (VkDescriptorType[]){READ, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, READ, READ, READ}) &&
              (C.nearest = own_sampler(VK_FILTER_NEAREST)) && (C.march = own_compute(&C.layout, contact_shadow_spv, sizeof contact_shadow_spv));
    if (!C.ready) return rt_log("vk: contact shadows off: their pipeline could not be created"), 0;
    static const char *const shows[] = {"", " (debug view)", " (debug view: sun visibility)", " (debug view: overhead cover)"};
    const char *s = cfg_get("TOTK_CONTACT_DEBUG");
    C.show = s ? atoi(s) : 0;
    C.show = C.show < 0 ? 0 : C.show > 3 ? 3 : C.show;
    rt_log("vk: contact shadows on, strength %d%%%s", vk_contact_strength(), shows[C.show]);
    return 1;
}

static VkImageView view_of(const VkTexImage *t, VkFormat f, uint32_t layer) {
    return t ? vk_exec_target_view(t, f, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1, 0) : VK_NULL_HANDLE;
}

static void tell_sun(int there) {   // in the log, each time the lighting pass goes missing or comes back
    if (there == C.no_sun) {
        if (C.changes++ < 200)
            rt_log(there ? "vk: contact shadows: sun visibility back after %u frames"
                         : "vk: contact shadows: no sun visibility after %u frames, contact shadows off until it returns", C.frames);
        C.no_sun = !there, C.frames = 0;
    }
    C.frames++;
}

void vk_contact_exec(VkExec *ex, const VkExecJob *j) {
    if (!ready()) return;
    const VkImageView depth = view_of(j->depth.img, VK_FORMAT_R32_SFLOAT, 0), scene = view_of(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, 0);
    if (!depth || !scene) return;
    const VkImageView sun = view_of(j->sun.img, VK_FORMAT_R8G8B8A8_UNORM, 0);
    tell_sun(sun != VK_NULL_HANDLE);
    if (!sun) return;
    // The cube may be of an earlier frame and its image gone since, so it is asked for by the game's texture. Layer 2 is up.
    const VkImageView up = view_of(j->encl.img ? vk_texture_get(j->encl.tex) : NULL, VK_FORMAT_R16_SFLOAT, 2);
    const VkImageView normal = vk_scene_normal_view(&j->normal, &j->scene);
    MarchParams p;
    memcpy(&p, j->pc, sizeof p);
    p.near = vk_depth_near(p.near), p.show = C.show, p.have = (up ? HAVE_OVERHEAD : 0) | (normal ? HAVE_NORMALS : 0);
    if (!C.told)
        C.told = 1, rt_log("vk: contact shadows on a %dx%d scene, sun toward %.3f %.3f %.3f (view space), far %g; sunlit pixels only",
                           p.size[0], p.size[1], p.sun[0], p.sun[1], p.sun[2], p.far);
    if (up && !C.told_cube) C.told_cube = 1, rt_log("vk: contact shadows: the game's enclosure cube found; none under rock overhead");

    vk_exec_barrier(ex);   // this one also ends the special layout of targets the game sampled while drawing into them
    const VkProfSpan span = vk_prof_begin(ex->cb, PROF_CONTACT);
    const OwnArg args[] = {own_texture(C.nearest, depth), own_storage(scene), own_texture(C.nearest, sun),
                           own_texture(C.nearest, up ? up : depth), own_texture(C.nearest, normal ? normal : depth)};   // not read without
    own_bind(ex->cb, &C.layout, C.march, args, &p);
    vkCmdDispatch(ex->cb, ((uint32_t)p.size[0] + 7) / 8, ((uint32_t)p.size[1] + 7) / 8, 1);
    vk_prof_end(ex->cb, &span, 1);
    vk_texture_storage_written(j->scene.img);   // a copy for the CPU made before this is out of date
    own_barrier(ex->cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    ex->recorded += 6;
    vk_exec_draw_new_cb(ex);   // the game's own pipeline and descriptors have to be bound again
}

void vk_contact_release(void) {
    if (!C.tried) return;
    vkDestroyPipeline(vk_ctx()->device, C.march, NULL), vkDestroySampler(vk_ctx()->device, C.nearest, NULL);
    own_layout_free(&C.layout);
    memset(&C, 0, sizeof C), memset(&seen, 0, sizeof seen);
}
