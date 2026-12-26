// The placed lights (runtime/vk_wlight.c) without the game or a GPU: their file and its older form, the settings that
// follow the selected light, aiming, the nearest four and eight, and the numbers the shaders get.
//     placed_lights_check             runs the checks in an empty folder
//     placed_lights_check dump FILE   writes the shaders' numbers for the lights in world-lights.txt: wlight.comp's
//                                     uniform block, then the fog's count, positions, colours and beams (light_bench.py)
#include "vk_wlight.c"

#include <assert.h>

// ---- stand-ins

static struct { char key[48], value[32]; } cfg[32];
static int ncfg;
static unsigned version = 1;
void cfg_set(const char *k, const char *v) {
    int i = 0;
    while (i < ncfg && strcmp(cfg[i].key, k)) i++;
    if (i == ncfg) snprintf(cfg[ncfg++].key, sizeof cfg[0].key, "%s", k);
    snprintf(cfg[i].value, sizeof cfg[i].value, "%s", v);
    version++;
}
const char *cfg_value(const char *k) {
    for (int i = 0; i < ncfg; i++)
        if (!strcmp(cfg[i].key, k)) return cfg[i].value;
    return "0";
}
double cfg_double(const char *k) { return strtod(cfg_value(k), NULL); }
int cfg_int(const char *k) { return atoi(cfg_value(k)); }
int cfg_bool(const char *k) { return cfg_int(k) != 0; }
unsigned cfg_version(void) { return version; }

static float player[3] = {10, 0, 0}, ahead[3] = {0, 0, -1};
static uint64_t clock_ns = 1000000000;
static FreecamTelemetry cam;
int frame_step_player_pos(float p[3]) { return memcpy(p, player, sizeof player), 1; }
int gfx_camera_view(float eye[3], float dir[3]) { return memset(eye, 0, 12), memcpy(dir, ahead, sizeof ahead), 1; }
void freecam_get_telemetry(FreecamTelemetry *t) { *t = cam; }
void menu_toast_value(int text, double v, int ms) { (void)text, (void)v, (void)ms; }
int plat_exe_path(char *out, size_t cap) { return snprintf(out, cap, "./totk.exe") > 0; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
uint64_t plat_now_ns(void) { return clock_ns; }
void rt_log(const char *f, ...) { (void)f; }

static uint8_t ubo[UBO_SLOTS * UBO_STRIDE];
static uint32_t ray_light;   // the light with ray-traced shadows
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
int vk_cel_enabled(void) { return 0; }
float vk_depth_near(float n) { return n; }
int vk_hwrt_light_vis(uint32_t s, VkImageView *v, uint32_t *w, uint32_t *h) { return *v = 0, *w = *h = 8, s == ray_light ? 2 : -1; }
VkImageView vk_exec_target_view(const VkTexImage *t, VkFormat f, VkImageViewType y, uint32_t a, uint32_t l, uint32_t b,
                                uint32_t n, int s) {
    return (void)t, (void)f, (void)y, (void)a, (void)l, (void)b, (void)n, (void)s, (VkImageView)(uintptr_t)1;
}
VkImageView vk_scene_normal_view(const VkExecTarget *a, const VkExecTarget *b) { return (void)a, (void)b, (VkImageView)(uintptr_t)1; }
void vk_texture_storage_written(const VkTexImage *t) { (void)t; }
VkProfSpan vk_prof_begin(VkCommandBuffer cb, VkProfScope p) { return (void)cb, (void)p, (VkProfSpan){0}; }
void vk_prof_end(VkCommandBuffer cb, const VkProfSpan *s, uint32_t n) { (void)cb, (void)s, (void)n; }

#define STUB(name, ...) VKAPI_ATTR VkResult VKAPI_CALL name(__VA_ARGS__) { return VK_SUCCESS; }
#define GONE(name, type) VKAPI_ATTR void VKAPI_CALL name(VkDevice d, type h, const VkAllocationCallbacks *a) { (void)d, (void)h, (void)a; }
#pragma clang diagnostic ignored "-Wunused-parameter"
STUB(vkCreateComputePipelines, VkDevice d, VkPipelineCache c, uint32_t n, const VkComputePipelineCreateInfo *i, const VkAllocationCallbacks *a, VkPipeline *o)
STUB(vkCreateDescriptorSetLayout, VkDevice d, const VkDescriptorSetLayoutCreateInfo *i, const VkAllocationCallbacks *a, VkDescriptorSetLayout *o)
STUB(vkCreatePipelineLayout, VkDevice d, const VkPipelineLayoutCreateInfo *i, const VkAllocationCallbacks *a, VkPipelineLayout *o)
STUB(vkCreateSampler, VkDevice d, const VkSamplerCreateInfo *i, const VkAllocationCallbacks *a, VkSampler *o)
STUB(vkCreateShaderModule, VkDevice d, const VkShaderModuleCreateInfo *i, const VkAllocationCallbacks *a, VkShaderModule *o)
GONE(vkDestroyDescriptorSetLayout, VkDescriptorSetLayout)
GONE(vkDestroyPipeline, VkPipeline)
GONE(vkDestroyPipelineLayout, VkPipelineLayout)
GONE(vkDestroySampler, VkSampler)
GONE(vkDestroyShaderModule, VkShaderModule)
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice d, const char *n) { return (PFN_vkVoidFunction)(uintptr_t)1; }
void rc_vkCmdBindPipeline(VkCommandBuffer c, VkPipelineBindPoint b, VkPipeline p) {}
void rc_vkCmdDispatch(VkCommandBuffer c, uint32_t x, uint32_t y, uint32_t z) {}
void rc_vkCmdPipelineBarrier2(VkCommandBuffer c, const VkDependencyInfo *i) {}
void rec_push(PFN_vkCmdPushDescriptorSetKHR fn, VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t set, uint32_t n,
              const VkWriteDescriptorSet *w) {}
VkResult vmaCreateBuffer(VmaAllocator v, const VkBufferCreateInfo *b, const VmaAllocationCreateInfo *a, VkBuffer *o, VmaAllocation *m,
                         VmaAllocationInfo *i) {
    return i->pMappedData = ubo, VK_SUCCESS;
}
void vmaDestroyBuffer(VmaAllocator v, VkBuffer b, VmaAllocation a) {}
VkResult vmaFlushAllocation(VmaAllocator v, VmaAllocation a, VkDeviceSize o, VkDeviceSize n) { return VK_SUCCESS; }

// ---- the checks

static VkFrame frame_at(float x, float y, float z) {   // a camera there that looks north (-z)
    VkFrame f = {.ok = 1, .px = 1, .py = 1, .znear = 0.1f, .zfar = 1000};
    f.view[0] = f.view[5] = f.view[10] = 1, f.view[3] = -x, f.view[7] = -y, f.view[11] = -z;
    return f;
}

static const WlightUBO *draw(VkFrame f) {
    static VkTexImage t = {.usage = VK_IMAGE_USAGE_STORAGE_BIT};
    static VkExec ex;
    VkExecJob j = {.fr = f};
    j.scene.img = j.depth.img = j.albedo.img = &t, j.scene.samples = 1;
    j.scene.width = j.albedo.width = 640, j.scene.height = j.albedo.height = 360;
    memset(ubo, 0, sizeof ubo);
    uint32_t slot = G.ubo_slot % UBO_SLOTS;
    vk_wlight_exec(&ex, &j);
    return (const WlightUBO *)(ubo + slot * UBO_STRIDE);
}

static int near_to(double a, double b) { return fabs(a - b) < 0.01; }

static void again(void) { memset(&L, 0, sizeof L); }   // as after a restart

static void defaults(void) {
    static const char *const d[][2] = {{"LIGHTS", "1"}, {"LIGHT_COLOR", "#FFE5BF"}, {"LIGHT_BRIGHTNESS", "100"}, {"LIGHT_RADIUS", "10"},
        {"LIGHT_SHADOWS", "1"}, {"LIGHT_SHAPE", "lamp"}, {"LIGHT_AIM", "camera"}, {"LIGHT_HEADING", "0"}, {"LIGHT_TILT", "-90"},
        {"LIGHT_CONE", "60"}, {"LIGHT_SOFTNESS", "40"}, {"LIGHT_FOLLOW", "0"}, {"LIGHT_GLOW", "1"}};
    for (size_t i = 0; i < sizeof d / sizeof d[0]; i++) {
        char k[48];
        snprintf(k, sizeof k, "TOTK_WORLD_%s", d[i][0]);
        cfg_set(k, d[i][1]);
    }
}

int main(int argc, char **argv) {
    defaults();
    if (argc == 3 && !strcmp(argv[1], "dump")) {
        VkFrame f = frame_at(0, 2, 8);
        float pos[WLIGHT_FOG][4] = {0}, col[WLIGHT_FOG][4] = {0}, cone[WLIGHT_FOG][2][4] = {0}, n;
        FILE *o = fopen(argv[2], "wb");
        assert(o);
        fwrite(draw(f), sizeof(WlightUBO), 1, o);
        n = (float)vk_wlight_list(&f, pos, col, cone);
        fwrite(&n, 4, 1, o), fwrite(pos, sizeof pos, 1, o), fwrite(col, sizeof col, 1, o), fwrite(cone, sizeof cone, 1, o);
        return fclose(o);
    }

    // the file of 1.5.2 to 1.9.2, with and without the shadows, and a broken line
    FILE *f = fopen("world-lights.txt", "w");
    fputs("# old\n1.000 2.000 3.000 12.0 150 cool 0\n4 5 6 8 100 blue\nnan 5 6 8 100 blue 1\nrubbish\n", f);
    fclose(f);
    WLightInfo l[WLIGHT_MAX];
    assert(vk_wlight_all(l) == 2);
    assert(l[0].look.rgb == 0xCEE7FF && !l[0].look.shadows && l[0].look.reach == 12 && l[0].look.bright == 150);
    assert(l[1].look.rgb == 0x7CADFF && l[1].look.shadows && !l[1].look.spot && l[1].look.glow && l[1].pos[2] == 6);
    assert(vk_wlight_color("#102030") == 0x102030 && vk_wlight_color("A0b0C0") == 0xA0B0C0);
    assert(vk_wlight_color("#12345") == 0xFFE5BF && vk_wlight_color("") == 0xFFE5BF);

    // a spotlight placed above the player, along the camera: east and 45 degrees down
    cfg_set("TOTK_WORLD_LIGHT_SHAPE", "spot");
    ahead[0] = 0.70710678f, ahead[1] = -0.70710678f, ahead[2] = 0;
    vk_wlight_hotkey();
    assert(vk_wlight_all(l) == 3 && l[2].serial == vk_wlight_selected());
    assert(near_to(l[2].look.heading, 90) && near_to(l[2].look.tilt, -45) && near_to(l[2].pos[1], 2.5) && l[2].pos[0] == 10);
    // the settings take its look first, then carry a change to it and to no other
    vk_wlight_menu_sync();
    assert(near_to(cfg_double("TOTK_WORLD_LIGHT_HEADING"), 90));
    cfg_set("TOTK_WORLD_LIGHT_COLOR", "#00FF00"), cfg_set("TOTK_WORLD_LIGHT_CONE", "33");
    vk_wlight_menu_sync();
    vk_wlight_all(l);
    assert(l[2].look.rgb == 0x00FF00 && l[2].look.cone == 33 && l[0].look.rgb == 0xCEE7FF);
    // choosing another light brings its look and leaves it as it was
    vk_wlight_select(l[0].serial);
    vk_wlight_menu_sync(), vk_wlight_menu_sync();
    assert(!strcmp(cfg_value("TOTK_WORLD_LIGHT_COLOR"), "#CEE7FF") && !strcmp(cfg_value("TOTK_WORLD_LIGHT_SHAPE"), "lamp"));
    vk_wlight_all(l);
    assert(l[0].look.rgb == 0xCEE7FF && l[2].look.rgb == 0x00FF00);
    // with none chosen the settings are the next light's alone
    vk_wlight_select(0), vk_wlight_menu_sync();
    cfg_set("TOTK_WORLD_LIGHT_COLOR", "#111111"), vk_wlight_menu_sync();
    vk_wlight_all(l);
    assert(l[0].look.rgb == 0xCEE7FF && l[1].look.rgb == 0x7CADFF && l[2].look.rgb == 0x00FF00);

    // aimed at the player from a light moved 10 m north of them; a held slider's change reaches the file after a while
    vk_wlight_select(l[2].serial), vk_wlight_menu_sync();
    vk_wlight_move(l[2].serial, (float[]){10, AIM_HEIGHT, -10});
    vk_wlight_point(1), vk_wlight_menu_sync();
    vk_wlight_all(l);
    assert(near_to(l[2].look.heading, 180) && near_to(l[2].look.tilt, 0));
    clock_ns += SAVE_NS + 1;
    draw(frame_at(0, 0, 0));
    again();
    WLightInfo r[WLIGHT_MAX];
    assert(vk_wlight_all(r) == 3);
    for (int i = 0; i < 3; i++) assert(!memcmp(&r[i].look, &l[i].look, sizeof l[i].look) && !memcmp(r[i].pos, l[i].pos, 12));

    // what the shader gets: a camera at the origin that looks north, the beam to the south
    const WlightUBO *u = draw(frame_at(0, 0, 0));
    assert(u->proj[3] == 3 && u->dir[0][3] == -2 && near_to(u->dir[2][2], 1) && near_to(u->dir[2][3], cos(16.5 * RAD)));
    assert(near_to(u->col[2][1], WL_GAIN) && u->col[2][0] == 0 && u->col[0][3] == 0 && u->col[1][3] == 1);
    ray_light = r[2].serial;
    assert(draw(frame_at(0, 0, 0))->col[2][3] == 4);
    // following: the beam turns with the player
    vk_wlight_select(r[2].serial), vk_wlight_menu_sync();
    cfg_set("TOTK_WORLD_LIGHT_FOLLOW", "1"), vk_wlight_menu_sync();
    player[0] = 20, player[2] = -10;
    assert(near_to(draw(frame_at(0, 0, 0))->dir[2][0], 1));

    // a press at a light takes it away; the menu's button places one there all the same
    player[0] = 1, player[1] = 2 - LIGHT_HEIGHT, player[2] = 3;
    vk_wlight_hotkey();
    assert(vk_wlight_count() == 2);
    vk_wlight_place(), vk_wlight_place();
    assert(vk_wlight_count() == 4);
    uint32_t s = vk_wlight_selected();
    vk_wlight_copy(s);
    assert(vk_wlight_count() == 5 && vk_wlight_selected() != s);
    vk_wlight_remove(vk_wlight_selected());
    assert(vk_wlight_count() == 4 && !vk_wlight_selected());

    // full: the oldest goes; the rays get the four nearest that cast shadows, the fog the eight nearest
    vk_wlight_clear();
    cam.state = FREECAM_MOVE, cam.started = 1;
    cfg_set("TOTK_WORLD_LIGHT_FOLLOW", "0"), cfg_set("TOTK_WORLD_LIGHT_SHADOWS", "1");
    for (int i = 0; i < WLIGHT_MAX + 3; i++) cam.pos[2] = -5.0 * i, vk_wlight_place();
    assert(vk_wlight_all(l) == WLIGHT_MAX && l[0].pos[2] == -15);
    vk_wlight_select(l[1].serial), vk_wlight_menu_sync(), cfg_set("TOTK_WORLD_LIGHT_SHADOWS", "0"), vk_wlight_menu_sync();
    VkFrame fr = frame_at(0, 0, 0);
    float pos[WLIGHT_FOG][4], col[WLIGHT_FOG][4], cone[WLIGHT_FOG][2][4];
    uint32_t serial[4];
    assert(vk_wlight_shadow_list(&fr, pos, serial) == 4 && serial[0] == l[0].serial && serial[1] == l[2].serial &&
           serial[3] == l[4].serial);
    assert(vk_wlight_list(&fr, pos, col, cone) == WLIGHT_FOG && pos[7][2] == l[7].pos[2]);
    assert(draw(fr)->proj[3] == WLIGHT_MAX);
    cfg_set("TOTK_WORLD_LIGHTS", "0");
    assert(!vk_wlight_wanted() && !vk_wlight_list(&fr, pos, col, cone));
    puts("placed lights: passed");
    return 0;
}
