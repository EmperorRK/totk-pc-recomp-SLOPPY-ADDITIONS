// Separate frame limits for the game's menus and its cutscenes (TOTK_MENU_FPS, TOTK_CUTSCENE_FPS; 0 the normal limit).
// frame_rate.c asks fps_scene_limit for the limit of what is on screen; a cap only ever lowers the normal limit.
//
// What is on screen is looked up once per game pad read (ov_input.c npad_states), a few times a second, from the UI
// screens that are open (menu_cursor.c menu_ui_open_mask) and from the movie decoder (ov_movie.c):
//   menu      the inventory and system pages (backdrop PauseMenuBG_00) or the Purah Pad's pages with the big map
//             (AppMenuBG_00) are open. The map layout AppMap_00 says nothing: the minimap is one too.
//   cutscene  a movie is being decoded, a cutscene's subtitles (MessageDemo_00) or a name card (DemoNickname_00) are
//             up, or the world runs without the screens that are open all through play: the HUD (PlayerStatus_00), the
//             stamina wheel (PlayerStatus3D_00) and the speech balloons (BalloonMessage_00), and no fade is on. The
//             last two tell a cutscene from play with the HUD off.
// The play screens open one after the other when a save has loaded and close for a moment in other places, so without
// them it counts as a cutscene after CUTSCENE_NS. The pre-rendered movies run at 30 pictures a second by themselves.
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fps_scene.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"

#define LOOK_NS 100000000ull      // between two looks at the open screens
#define CUTSCENE_NS 1000000000ull // without the HUD this long: a cutscene

static _Atomic int scene;
static const char *const NAMES[] = {"play", "menu", "cutscene"};

static int look(uint64_t now) {
    static const char *const screens[] = {"AppMenuBG_00", "PauseMenuBG_00", "MessageDemo_00", "DemoNickname_00",
                                          "PlayerStatus_00", "PlayerStatus3D_00", "BalloonMessage_00", "LoadingFade_00",
                                          "EventFade_00"};
    static uint64_t bare_since;
    unsigned open = menu_ui_open_mask(screens, 9);
    int bare = !open && frame_step_world_us() >= 0;
    if (open & 0xc) bare_since = now - CUTSCENE_NS;   // between two subtitles it is still the cutscene
    else if (!bare) bare_since = 0;
    else if (!bare_since) bare_since = now;
    if (movie_playing() || (open & 0xc)) return FPS_SCENE_CUTSCENE;
    if (open & 3) return FPS_SCENE_MENU;
    return bare && now - bare_since >= CUTSCENE_NS ? FPS_SCENE_CUTSCENE : FPS_SCENE_PLAY;
}

static int cap_of(const char *key) {
    const char *v = cfg_value(key);
    int n = v ? atoi(v) : 0;
    return n >= 30 ? n : 0;
}

void fps_scene_guest(void) {
    static uint64_t next;
    int trace = (rt_trace & RT_TRACE_PERF) != 0;
    if (!trace && !cap_of("TOTK_MENU_FPS") && !cap_of("TOTK_CUTSCENE_FPS")) {
        atomic_store_explicit(&scene, FPS_SCENE_PLAY, memory_order_relaxed);
        return;
    }
    uint64_t now = plat_now_ns();
    if (now < next) return;
    next = now + LOOK_NS;
    int s = look(now);
    if (trace) {
        static char was[1024];
        char names[1024];
        menu_ui_open_names(names, sizeof names);
        if (strcmp(names, was)) rt_log("scene: %s, open screens:%s", NAMES[s], names);
        memcpy(was, names, sizeof was);
    }
    int old = atomic_exchange_explicit(&scene, s, memory_order_relaxed);
    if (old != s) rt_log("frame rate: now a %s scene, limit %.0f fps", NAMES[s], frame_step_limit_hz());
}

double fps_scene_limit(double hz) {
    int s = atomic_load_explicit(&scene, memory_order_relaxed);
    int cap = s == FPS_SCENE_MENU ? cap_of("TOTK_MENU_FPS") : s == FPS_SCENE_CUTSCENE ? cap_of("TOTK_CUTSCENE_FPS") : 0;
    return cap && cap < hz ? cap : hz;
}
