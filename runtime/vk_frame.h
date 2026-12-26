// What the game tells its own shaders about a frame, under names.
//
// TotK's lighting passes bind two uniform blocks the effects added to the frame read: the camera block (fragment
// uniform slot 1, 0x940 bytes; c4 in the translated shaders) and the light block (fragment slot 6, 0x11c0 bytes; c9).
// Both are arrays of four-float rows. vk_frame_read turns them into a VkFrame once per scene (vk_scene.c
// vk_scene_plan), the job carries it (VkExecJob.fr), and every effect reads fields instead of row numbers. A row an
// effect needs and this file does not name yet is added here, with how it was measured, so the next effect finds it.
// docs/pipeline.md lists the rows and the passes they belong to.
#pragma once
#include <stdint.h>

// The camera block's rows (c4), measured on game 1.2.1; the view, projection and sun rows also hold on 1.4.3
enum {
    VK_C4_BYTES = 0x940,
    VK_C4_VIEW = 0,        // rows 0..2: world to view, 3x4 row-major
    VK_C4_VIEW_PROJ = 3,   // rows 3..6: world to clip
    VK_C4_PROJ = 7,        // rows 7..10: view to clip; [7].x and [8].y are the projection's scales
    VK_C4_NEAR_FAR = 14,   // x near, y far (m)
    VK_C4_SHADOW = 42,     // rows 42..57: four rows (x, y, depth, w) for each of the four shadow cascades, taking the
                           // view-space point (x, y, -depth, 1) to the cascade's map; uv = row 0 and 1 over w
    VK_C4_SHADOW_SPLIT = 58,   // xyz: the view depths where cascades 1, 2 and 3 begin
};
// The light block's rows (c9), measured on game 1.2.1
enum {
    VK_C9_BYTES = 0x11c0,
    VK_C9_SUN_DIR = 4,     // xyz: the sun's (at night the moon's) world direction, pointing away from it
    VK_C9_SUN_COLOR = 5,   // rgb: its light
    // The fog, as the lighting shaders compute it (read from their SPIR-V): five terms. Four layers have a colour
    // (rgb) with an opacity (w) in their first row: the two distance layers ramp with the view distance d as
    // pow(clamp(d * [row + 2].x + [row + 1].w), [row + 2].y), the height layers ramp with world height. The fifth, the
    // sky haze, fades the land into the sky's colour (a texture looked up by view direction):
    // [27].z * (1 - pow(1 - clamp(d * [26].x - [26].y), [27].x)). The game changes the opacities with its weather:
    // under cloud they are about twice the clear-sky values.
    VK_C9_FOG_FAR = 16,    // rows 16..18: a distance layer
    VK_C9_FOG_NEAR = 19,   // rows 19..21: the other distance layer
    VK_C9_FOG_SKY = 26,    // rows 26, 27: the sky haze; [26].x its slope over distance, [27].z its opacity
    VK_C9_FOG_HEIGHT = 30, // rgb and opacity of the height fog; its ramp is row 29, its fade-in over distance row 28
    VK_C9_FOG_HEIGHT_COPY = 10,   // rgb: the height fog's colour once more
    VK_C9_FOG_LOW = 68,    // rgb and opacity of a second height layer; its ramp is row 69
    VK_C9_CAVE_TINT = 81,  // rgb: a factor on a character's ambient light where the environment mask's blue marks a cave,
                           // w: its strength
    // The environment block (fragment slot 10, c13 in the shader dumps), 0x3a0 bytes on 1.2.1 (vk_frame_env_bytes)
    VK_C13_BYTES = 0x3a0,
    VK_C13_BYTES_143 = 0x370,   // on 1.4.3: three rows less, all of them between rows 39 and 49; rows 0 to 39 are the same
    VK_C13_RAIN = 1,       // w: the rain falling now, 0.8 in heavy rain, 0.725 in rain and a sunshower, else 0
    VK_C13_CLOUDS = 1,     // [1].z: added to the map of cloud shadows the sun's light goes through (0 none .. 1 all of it):
                           // 0 in clear weather, so clouds cast shadows, and 1 under a closed sky, so none show
    VK_C13_WET = 14,       // w: how wet the game's own surfaces are, 0..1: 1 in heavy rain, falling by about 0.015 a
                           // second after it
    VK_C13_FAR_AMBIENT = 38,   // rows 38, 39 rgb: the light in the shade far from the camera; near it that light is the
                           // environment cube's times [37].x
    VK_C13_ENV_SCALE = 37, // x: the lighting pass's factor on the environment cube, its ambient light near the camera
    VK_C13_CHAR_AMB = 40,  // rgb of rows 40 and 41: a character's ambient light at the top and the bottom of the screen
                           // (the vertex shader of the composite's character draws blends between them)
    VK_C13_OCC_CURVE = 49, // the curve the lighting shaders put a surface's baked occlusion through (occ_curve)
    VK_C13_OCC_CURVE_143 = 46, // the same row on 1.4.3
    // The block of the frame's clocks and view constants (fragment slot 11, c14), 0x13c0 bytes
    VK_C14_BYTES = 0x13c0,
    VK_C14_CLOCK = 6,      // x: a clock in seconds that wraps, stopped while the game's world stands still
};

typedef struct VkFrame {
    uint8_t ok;            // the camera block was readable and has a projection
    uint8_t sun_ok;        // sun_view has a direction (0: sun_view is straight up)
    uint8_t light_ok;      // the light block was readable: sun_color is the game's
    float view[12];        // world to view rows
    float view_proj[16];   // world to clip
    float proj[16];        // view to clip
    float px, py;          // the projection's scales: view x = ndc x * depth / px, view y likewise with py
    float znear, zfar;     // m; the linear depth target holds (view depth - znear) / (zfar - znear): vk_depth_near
    float cam_world[3];    // the camera's world position
    float cam_fwd[3];      // its forward direction in the world
    float sun_view[3];     // toward the sun (the moon at night), view space: the depth axis of the first shadow
                           // cascade, which is where the game's shadows say the light comes from
    float sun_world[3];    // the same in the world
    float sun_cube[3];     // the same as the game's environment cube takes a direction: the world's with z negated
    float sun_color[3];    // the sun's light (light_ok)
    float occ_curve[4];    // VK_C13_OCC_CURVE (vk_frame_read_env): occlusion o of 0..1 becomes
                           // mix(o^z, clamp(o * y + w), x); a village by day's values without the block
    float rain;            // the rain falling now, 0..1
    float wet;             // the wetness the game keeps for its surfaces, 0..1: 1 in rain, falling slowly after it
    float fog[6][4];       // (light_ok, else no fog) three layers of the fog as the composite adds it, TOTK_FOG in them, in
                           // the order it adds them: FOG_NEAR, FOG_FAR, FOG_HEIGHT, each its colour and opacity, then its
                           // ramp over the view distance d: pow(clamp(d * x + y), z), of FOG_HEIGHT
                           // 1 - pow(1 - clamp(d * x + y), z)
    float env_scale;       // VK_C13_ENV_SCALE; 1 without the block
    float char_amb[8];     // VK_C13_CHAR_AMB, two rows; char_amb_ok: the block was readable
    float cave_tint[4];    // VK_C9_CAVE_TINT (light_ok)
    uint8_t char_amb_ok;
    float shadow_m[64];    // VK_C4_SHADOW, row-major, 16 floats a cascade
    float shadow_split[3]; // VK_C4_SHADOW_SPLIT
} VkFrame;

// Reads the blocks at the guest addresses c4 and c9 (c9 0: none bound). 0, with f->ok 0, when the camera block is not
// readable or holds no projection.
int vk_frame_read(uint64_t c4, uint64_t c9, VkFrame *f);
// The size of this game version's environment block
uint32_t vk_frame_env_bytes(void);
// The values a frame takes from the environment block (c13, 0 for none): f->occ_curve, rain, wet, env_scale and
// char_amb.
void vk_frame_read_env(uint64_t c13, VkFrame *f);
// The near plane a shader adds when it turns the linear depth target into metres: view depth = d * (zfar - near) +
// near (each effect shader's lin_z). znear is the camera block's (VkFrame.znear, 0 when the block was not read: the
// depth then reads as d * zfar, as every effect read it before). depth_near = 0 gives 0 always and depth_near = ab
// in the A blocks of an A/B run, to compare the two readings in one start of the game.
float vk_depth_near(float znear);
// A tint as a colour factor of brightness 1: hue 0..360 (0 red, 120 green, 240 blue), amount 0 (white) to 1 (the full hue)
void vk_frame_tint(float hue, float amount, float rgb[3]);
// A world direction as the game's environment cube takes it, and a view-space direction in the world
void vk_frame_view_to_world(const VkFrame *f, const float v[3], float out[3]);

// ---- Live edits of the light block (vk_frame.c), called by vk_usnap.c as it builds a submission's uniform snapshot
void vk_frame_edit_begin(void);              // vk_usnap_begin: a new submission
void vk_frame_light_bound(uint64_t addr);    // bind_ranges: the submission binds a light block at this guest address
// bytes is the snapshot's copy of guest [lo, hi); the submission's light blocks inside it take the settings' edits
// (TOTK_FOG). Returns at once when every setting is at the game's value.
void vk_frame_edit(uint64_t lo, uint64_t hi, uint8_t *bytes);
