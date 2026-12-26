// Placed lights (TOTK_WORLD_LIGHTS): lights the player sets down in the world. See vk_wlight.c.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;
typedef struct VkFrame VkFrame;

// How many can be placed; of those, how many get ray-traced shadows and how many light the volumetric fog (the nearest)
enum { WLIGHT_MAX = 32, WLIGHT_RT = 4, WLIGHT_FOG = 8 };

typedef struct {
    uint32_t rgb;                       // 0xRRGGBB, sRGB
    float reach, bright;                // m; percent
    float heading, tilt, cone, soft;    // a spotlight's: degrees (0 north, 90 east; 90 up), the beam's full angle, percent
    uint8_t shadows, spot, glow, follow;   // glow: the light itself shows; follow: the beam stays on the player
} WLightLook;
typedef struct {
    float pos[3];
    WLightLook look;
    uint32_t serial;                    // names the light; the lowest is the oldest
} WLightInfo;

int  vk_wlight_wanted(void);   // 1 when the setting is on and a light is placed
// Records the pass for a VK_JOB_SCENE_FX job: j->scene the lit scene colour, j->depth the linear depth, j->albedo,
// j->normal and j->obj_id the G-buffer, j->fr the camera.
void vk_wlight_exec(VkExec *ex, const VkExecJob *j);
void vk_wlight_release(void);
// For the ray tracing (vk_hwrt.c trace_frame): the lights of this camera that cast shadows, the nearest ones. pos[i] is
// light i in view space with its reach (m) in w, serial[i] the number that names it to vk_hwrt_light_vis. Returns
// how many; 0 with the setting off.
int  vk_wlight_shadow_list(const VkFrame *fr, float pos[WLIGHT_RT][4], uint32_t serial[WLIGHT_RT]);
// For the volumetric fog (vk_vfog.c): the lights of this camera as wlight.comp shades with them, the nearest ones. pos[i]
// is light i in view space with its reach (m) in w, col[i] its colour times its strength; cone[i][0] its beam's axis with
// the cosine of the beam's edge in w (-2: all around), cone[i][1][0] the factor of the soft edge. Returns how many; 0
// with the setting off.
int  vk_wlight_list(const VkFrame *fr, float pos[WLIGHT_FOG][4], float col[WLIGHT_FOG][4], float cone[WLIGHT_FOG][2][4]);
// For the bounce light (vk_rt_probes.c): the WLIGHT_RT placed lights nearest to the camera, in view or not. pos[i] is light
// i in the world relative to the camera with its reach (m) in w, col[i] its light with 1 in w when it casts shadows. A
// spotlight counts as shining all around. Returns how many; 0 with the setting off.
int  vk_wlight_bounce_list(const VkFrame *fr, float pos[WLIGHT_RT][4], float col[WLIGHT_RT][4]);
// input.c, on a fresh press of TOTK_WORLD_LIGHT_KEY or TOTK_WORLD_LIGHT_PAD: sets a light down above the player (at
// the free camera while that is on), or takes away the one standing there.
void vk_wlight_hotkey(void);

// The menu's rows. A serial names a light; one no light has does nothing.
void vk_wlight_place(void);                       // sets a light down, also where one stands already
void vk_wlight_clear(void);                       // takes all lights away
int  vk_wlight_count(void);
int  vk_wlight_all(WLightInfo out[WLIGHT_MAX]);   // every placed light, the oldest first
uint32_t vk_wlight_selected(void);                // the light the settings belong to, 0: the next one placed
void vk_wlight_select(uint32_t serial);           // it blinks, to be found; 0: none
void vk_wlight_menu_sync(void);                   // before the rows: a new selection's look into the settings, else a
                                                  // change of the settings into the selected light
void vk_wlight_move(uint32_t serial, const float pos[3]);
void vk_wlight_here(uint32_t serial);             // to where a new one would go
void vk_wlight_point(int at_player);              // the settings' direction: at the player (the selected light's only) or
                                                  // the way the camera looks
void vk_wlight_remove(uint32_t serial);
void vk_wlight_copy(uint32_t serial);             // a second one a metre beside it, selected
uint32_t vk_wlight_color(const char *s);          // "#RRGGBB" or an older version's colour name as 0xRRGGBB; else warm

#ifdef __cplusplus
}
#endif
