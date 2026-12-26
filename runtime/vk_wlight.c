// Placed lights (TOTK_WORLD_LIGHTS, on by default; nothing runs until a light is placed): up to WLIGHT_MAX lights the
// player sets down in the world with a key (TOTK_WORLD_LIGHT_KEY, TOTK_WORLD_LIGHT_PAD) or the menu. A light stays
// where it was placed: it keeps its world position while the player and the camera move, and it is written to
// world-lights.txt beside the executable, so it is there again after a restart.
//
// One press sets a light LIGHT_HEIGHT metres above the player's feet, with the look (WLightLook) the TOTK_WORLD_LIGHT_
// settings hold at that moment. A press while standing within PICK_RANGE of a light takes that one away instead. With
// all of them placed, a new one replaces the oldest. While the free camera is on (freecam.c), the camera stands in for
// the player: the light goes where the camera is, so it can be put anywhere the camera can fly. A spotlight points
// where TOTK_WORLD_LIGHT_AIM says: along the camera's view, straight down, at the character or as the settings stand.
//
// One light can be selected (a light just placed is): the settings then hold its look, and a change of them goes to it
// (vk_wlight_menu_sync). With none selected they are the next light's.
//
// The pass (wlight.comp) is a row of the scene stage (vk_scene.c stages[]), after the ambient occlusion and before the
// reflections, so the occlusion does not darken a light's own patch and reflections show the lit scene. It adds each
// light to the lit scene colour, shaded by the G-buffer's albedo, normal and material bits, with contact shadows
// marched through the depth on screen. What it cannot do: light the water's surface and other things the game draws
// after the scene stage, and stop at a wall the screen does not show (the reach is the only limit there).
//
// With hardware ray tracing on (vk_hwrt.c, TOTK_HWRT_LIGHTS) the WLIGHT_RT shadow-casting lights nearest to the camera
// get real shadows as well: the trace sends rays from each surface point to the light and leaves what arrives in a
// half-size image, a channel a light, which the pass filters and multiplies in. Those shadows reach as far as the light
// does and come from the geometry the rays hold, in the picture or not.
#include "vk_wlight.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "vk.h"
#include "vk_exec.h"
#include "vk_frame.h"
#include "vk_hwrt.h"
#include "vk_prof.h"
#include "vk_scene.h"
#include "wlight_spv.h"

enum { UBO_SLOTS = 8, UBO_STRIDE = 2304 };
#define LIGHT_HEIGHT 2.5f   // above the player's feet (m): clear of the head, so the player is lit from above
#define PICK_RANGE 2.5f     // a press with the placing point this near a light takes that light away (m)
#define SEE_RANGE 400.0f    // a light further from the camera than this is left out (m)
#define AIM_HEIGHT 1.0f     // what a light aimed at the player points at: this far above the feet (m)
// A light's strength at 100 % brightness, in the scene colour's units (the sun's is about 10 by day): with
// wlight.comp's falloff the ground under a light placed above the player comes out about as bright as in sunlight
#define WL_GAIN 24.0f
#define BLINK_NS 900000000ull   // how long a light picked in the menu blinks
#define SAVE_NS 500000000ull    // the file is written this long after the last change of a held slider
#define RAD 0.017453293f

typedef struct {
    float pos[3];           // world, the light itself
    WLightLook k;
    uint8_t used;
    uint32_t serial;        // order of placing: the lowest is the oldest
} WLight;

// The colours the setting had by name before it took any (sRGB); world-lights.txt and totk.ini may still hold them
static const struct { const char *name; uint32_t rgb; } colors[] = {
    {"warm", 0xFFE5BF}, {"white", 0xFFFFFF}, {"cool", 0xCEE7FF}, {"red", 0xFF7661},
    {"green", 0x89FFA0}, {"blue", 0x7CADFF}, {"purple", 0xE1A0FF},
};
enum { NCOLORS = sizeof colors / sizeof colors[0] };

static struct {
    PlatMutex lock;         // the lights; taken by the input thread (hotkey), the menu and the recording thread
    WLight l[WLIGHT_MAX];
    uint32_t serial;
    uint32_t selected;      // the serial of the light the menu changes, 0 none
    uint32_t shown;         // the one whose look the settings hold (vk_wlight_menu_sync)
    uint32_t blink;         // the light that blinks until blink_until
    uint64_t blink_until, dirty;   // dirty: when a change not yet in the file was made, 0 none
    int loaded, count;      // atomics, for vk_wlight_wanted
} L = {.lock = PLAT_MUTEX_INIT};

static struct {
    unsigned seen;
    int on, debug;
} P = {.seen = ~0u};

static void read_cfg(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) == v) return;
    __atomic_store_n(&P.on, cfg_bool("TOTK_WORLD_LIGHTS"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.debug, cfg_int("TOTK_WORLD_LIGHTS_DEBUG"), __ATOMIC_RELAXED);
    __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
}

// ---- a light's look and the settings

static float clampf(double v, float lo, float hi) { return v >= lo ? v <= hi ? (float)v : hi : lo; }   // NaN: lo

uint32_t vk_wlight_color(const char *s) {
    for (int c = 0; c < NCOLORS; c++)
        if (!strcmp(s, colors[c].name)) return colors[c].rgb;
    if (*s == '#') s++;
    char *end;
    unsigned long v = strtoul(s, &end, 16);
    return end == s + 6 && !*end ? (uint32_t)v : colors[0].rgb;
}

static void tidy(WLightLook *k) {
    k->reach = clampf(k->reach, 1.0f, 100.0f), k->bright = clampf(k->bright, 5.0f, 1000.0f);
    k->heading = clampf(k->heading, 0.0f, 360.0f), k->tilt = clampf(k->tilt, -90.0f, 90.0f);
    k->cone = clampf(k->cone, 5.0f, 170.0f), k->soft = clampf(k->soft, 0.0f, 100.0f);
}

static WLightLook look_from_cfg(void) {
    WLightLook k;
    memset(&k, 0, sizeof k);   // compared with memcmp
    k.rgb = vk_wlight_color(cfg_value("TOTK_WORLD_LIGHT_COLOR"));
    k.reach = (float)cfg_double("TOTK_WORLD_LIGHT_RADIUS"), k.bright = (float)cfg_double("TOTK_WORLD_LIGHT_BRIGHTNESS");
    k.heading = (float)cfg_double("TOTK_WORLD_LIGHT_HEADING"), k.tilt = (float)cfg_double("TOTK_WORLD_LIGHT_TILT");
    k.cone = (float)cfg_double("TOTK_WORLD_LIGHT_CONE"), k.soft = (float)cfg_double("TOTK_WORLD_LIGHT_SOFTNESS");
    k.shadows = cfg_bool("TOTK_WORLD_LIGHT_SHADOWS") != 0, k.glow = cfg_bool("TOTK_WORLD_LIGHT_GLOW") != 0;
    k.spot = !strcmp(cfg_value("TOTK_WORLD_LIGHT_SHAPE"), "spot"), k.follow = cfg_bool("TOTK_WORLD_LIGHT_FOLLOW") != 0;
    tidy(&k);
    return k;
}

static void set_number(const char *key, float v) {
    char s[32];
    snprintf(s, sizeof s, "%.4g", (double)v);
    cfg_set(key, s);
}

static void look_to_cfg(const WLightLook *k) {
    char s[16];
    snprintf(s, sizeof s, "#%06X", (unsigned)k->rgb & 0xFFFFFFu);
    cfg_set("TOTK_WORLD_LIGHT_COLOR", s);
    set_number("TOTK_WORLD_LIGHT_RADIUS", k->reach), set_number("TOTK_WORLD_LIGHT_BRIGHTNESS", k->bright);
    set_number("TOTK_WORLD_LIGHT_HEADING", k->heading), set_number("TOTK_WORLD_LIGHT_TILT", k->tilt);
    set_number("TOTK_WORLD_LIGHT_CONE", k->cone), set_number("TOTK_WORLD_LIGHT_SOFTNESS", k->soft);
    cfg_set("TOTK_WORLD_LIGHT_SHADOWS", k->shadows ? "1" : "0"), cfg_set("TOTK_WORLD_LIGHT_GLOW", k->glow ? "1" : "0");
    cfg_set("TOTK_WORLD_LIGHT_SHAPE", k->spot ? "spot" : "lamp"), cfg_set("TOTK_WORLD_LIGHT_FOLLOW", k->follow ? "1" : "0");
}

// The world direction of a compass heading (0 north, which is -z, 90 east) and a tilt (90 up, -90 down), and back. The
// angles are kept to a tenth of a degree, as the settings hold them.
static void dir_of(const WLightLook *k, float d[3]) {
    float c = cosf(k->tilt * RAD);
    d[0] = c * sinf(k->heading * RAD), d[1] = sinf(k->tilt * RAD), d[2] = -c * cosf(k->heading * RAD);
}

static void point_along(WLightLook *k, const float d[3]) {
    float flat = hypotf(d[0], d[2]);
    if (flat < 1e-6f && fabsf(d[1]) < 1e-6f) return;
    k->tilt = roundf(atan2f(d[1], flat) / RAD * 10.0f) / 10.0f;
    if (flat < 1e-4f) return;   // straight up or down: the heading stays
    float h = atan2f(d[0], -d[2]) / RAD;
    k->heading = fabsf(roundf((h < 0 ? h + 360.0f : h) * 10.0f) / 10.0f);   // fabsf: due north is 0, not -0
}

static int point_at_player(WLightLook *k, const float from[3]) {
    float at[3];
    if (!frame_step_player_pos(at)) return 0;
    float d[3] = {at[0] - from[0], at[1] + AIM_HEIGHT - from[1], at[2] - from[2]};
    point_along(k, d);
    return 1;
}

// ---- the list and its file

static int file_path(char *out, size_t cap) {
    if (!plat_exe_path(out, cap)) return 0;
    char *cut = plat_last_sep(out);
    if (!cut) cut = strrchr(out, '/');
    if (!cut || (size_t)(cut - out) + 20 >= cap) return 0;
    strcpy(cut + 1, "world-lights.txt");
    return 1;
}

static void recount(void) {   // under lock
    int n = 0;
    for (int i = 0; i < WLIGHT_MAX; i++) n += L.l[i].used;
    __atomic_store_n(&L.count, n, __ATOMIC_RELEASE);
}

static WLight *find(uint32_t serial) {   // under lock
    for (int i = 0; serial && i < WLIGHT_MAX; i++)
        if (L.l[i].used && L.l[i].serial == serial) return &L.l[i];
    return NULL;
}

// The light placed next after the one with this serial (0: the oldest), so the order of placing survives. Under lock.
static WLight *next_after(uint32_t serial) {
    WLight *best = NULL;
    for (int i = 0; i < WLIGHT_MAX; i++)
        if (L.l[i].used && L.l[i].serial > serial && (!best || L.l[i].serial < best->serial)) best = &L.l[i];
    return best;
}

static void save(void) {   // under lock
    L.dirty = 0;
    char path[1024];
    if (!file_path(path, sizeof path)) return;
    FILE *f = fopen(path, "w");
    if (!f) {
        rt_log("placed lights: %s could not be written; the lights last until the game closes", path);
        return;
    }
    fputs("# Placed lights (Graphics, Placed lights), one a line: x y z reach_m brightness_percent colour shadows shape "
          "heading tilt cone_degrees softness_percent glow follow\n", f);
    for (const WLight *w = next_after(0); w; w = next_after(w->serial))
        fprintf(f, "%.3f %.3f %.3f %.1f %.0f #%06X %d %s %.1f %.1f %.1f %.0f %d %d\n", (double)w->pos[0], (double)w->pos[1],
                (double)w->pos[2], (double)w->k.reach, (double)w->k.bright, (unsigned)w->k.rgb & 0xFFFFFFu, w->k.shadows,
                w->k.spot ? "spot" : "lamp", (double)w->k.heading, (double)w->k.tilt, (double)w->k.cone,
                (double)w->k.soft, w->k.glow, w->k.follow);
    fclose(f);
}

static void load(void) {   // under lock, once
    if (L.loaded) return;
    char path[1024], line[256], name[32], shape[16];
    FILE *f = file_path(path, sizeof path) ? fopen(path, "r") : NULL;
    int n = 0;
    while (f && n < WLIGHT_MAX && fgets(line, sizeof line, f)) {
        // a line of an older version ends after the colour or the shadows: an all-round light with its glow
        WLight w = {.k = {.shadows = 1, .glow = 1, .tilt = -90.0f, .cone = 60.0f, .soft = 40.0f}};
        int sh = 1, glow = 1, follow = 0;
        strcpy(shape, "lamp");
        if (line[0] == '#' || sscanf(line, "%f %f %f %f %f %31s %d %15s %f %f %f %f %d %d", &w.pos[0], &w.pos[1], &w.pos[2],
                                     &w.k.reach, &w.k.bright, name, &sh, shape, &w.k.heading, &w.k.tilt, &w.k.cone,
                                     &w.k.soft, &glow, &follow) < 6 ||
            !isfinite(w.pos[0] + w.pos[1] + w.pos[2]))
            continue;
        w.k.rgb = vk_wlight_color(name), w.k.spot = !strcmp(shape, "spot");
        w.k.shadows = sh != 0, w.k.glow = glow != 0, w.k.follow = follow != 0;
        tidy(&w.k);
        w.used = 1, w.serial = ++L.serial;
        L.l[n++] = w;
    }
    if (f) fclose(f);
    recount();
    __atomic_store_n(&L.loaded, 1, __ATOMIC_RELEASE);
    if (n) rt_log("placed lights: %d read from %s", n, path);
}

static void lock_loaded(void) {
    plat_mutex_lock(&L.lock);
    load();
}

int vk_wlight_count(void) {
    lock_loaded();
    plat_mutex_unlock(&L.lock);
    return __atomic_load_n(&L.count, __ATOMIC_ACQUIRE);
}

int vk_wlight_wanted(void) {
    read_cfg();
    if (!__atomic_load_n(&P.on, __ATOMIC_RELAXED)) return 0;
    if (!__atomic_load_n(&L.loaded, __ATOMIC_ACQUIRE)) vk_wlight_count();
    return __atomic_load_n(&L.count, __ATOMIC_ACQUIRE) > 0;
}

void vk_wlight_clear(void) {
    lock_loaded();
    memset(L.l, 0, sizeof L.l);
    L.selected = 0;
    recount();
    save();
    plat_mutex_unlock(&L.lock);
    rt_log("placed lights: all taken away");
}

// Where a light goes, and the point a placed one is picked up from: above the player's feet, or the free camera itself
static int placing_point(float at[3], int *by_cam) {
    FreecamTelemetry cam;
    freecam_get_telemetry(&cam);
    *by_cam = cam.state != FREECAM_OFF && cam.started;
    if (*by_cam) {
        for (int i = 0; i < 3; i++) at[i] = (float)cam.pos[i];
        return 1;
    }
    if (!frame_step_player_pos(at)) return 0;
    at[1] += LIGHT_HEIGHT;
    return 1;
}

// A light of this look at a free place, or in place of the oldest; it becomes the selected one. Under lock.
static WLight *add(const float at[3], const WLightLook *k) {
    WLight *w = NULL;
    for (int i = 0; i < WLIGHT_MAX && !w; i++)
        if (!L.l[i].used) w = &L.l[i];
    if (!w) w = next_after(0);
    *w = (WLight){.pos = {at[0], at[1], at[2]}, .k = *k, .used = 1, .serial = ++L.serial};
    L.selected = w->serial;
    recount();
    save();
    return w;
}

// Sets a light down; with take, takes the one at hand away instead when there is one
static void place(int take) {
    read_cfg();
    if (!__atomic_load_n(&P.on, __ATOMIC_RELAXED)) return;
    float at[3], eye[3], dir[3];
    int by_cam;
    if (!placing_point(at, &by_cam)) return;
    WLightLook k = look_from_cfg();
    const char *aim = cfg_value("TOTK_WORLD_LIGHT_AIM");
    if (!strcmp(aim, "camera")) {
        if (gfx_camera_view(eye, dir)) point_along(&k, dir);
    } else if (!strcmp(aim, "down")) {
        k.tilt = -90.0f;
    } else if (!strcmp(aim, "character")) {
        point_at_player(&k, at);
    }
    lock_loaded();
    WLight *near = NULL;
    float best = PICK_RANGE * PICK_RANGE;
    for (int i = 0; take && i < WLIGHT_MAX; i++) {
        WLight *w = &L.l[i];
        float dx = w->pos[0] - at[0], dy = w->pos[1] - at[1], dz = w->pos[2] - at[2];
        float d2 = dx * dx + dy * dy + dz * dz;
        if (w->used && d2 < best) best = d2, near = w;
    }
    if (near) {
        near->used = 0;
        if (L.selected == near->serial) L.selected = 0;
        recount();
        save();
    } else {
        add(at, &k);
        rt_log("placed lights: a %s #%06X at %.1f %.1f %.1f (%s), reach %.0f m, brightness %.0f%%, heading %.0f, tilt %.0f, "
               "cone %.0f%s", k.spot ? "spotlight" : "light", (unsigned)k.rgb, (double)at[0], (double)at[1], (double)at[2],
               by_cam ? "the free camera" : "above the player", (double)k.reach, (double)k.bright, (double)k.heading,
               (double)k.tilt, (double)k.cone, k.shadows ? ", contact shadows" : "");
    }
    int n = __atomic_load_n(&L.count, __ATOMIC_RELAXED);
    plat_mutex_unlock(&L.lock);
    if (near) rt_log("placed lights: one taken away, %d left", n);
    menu_toast_value(near ? UI_MENU_WLIGHT_REMOVED : UI_MENU_WLIGHT_PLACED, n, 2500);
}

void vk_wlight_hotkey(void) { place(1); }
void vk_wlight_place(void) { place(0); }

// ---- the menu's side

int vk_wlight_all(WLightInfo out[WLIGHT_MAX]) {
    int n = 0;
    lock_loaded();
    for (const WLight *w = next_after(0); w; w = next_after(w->serial)) {
        memcpy(out[n].pos, w->pos, sizeof w->pos);
        out[n].look = w->k, out[n++].serial = w->serial;
    }
    plat_mutex_unlock(&L.lock);
    return n;
}

uint32_t vk_wlight_selected(void) {
    lock_loaded();
    uint32_t s = L.selected;
    plat_mutex_unlock(&L.lock);
    return s;
}

void vk_wlight_select(uint32_t serial) {
    lock_loaded();
    WLight *w = find(serial);
    L.selected = w ? serial : 0;
    if (w) L.blink = serial, L.blink_until = plat_now_ns() + BLINK_NS;
    plat_mutex_unlock(&L.lock);
}

void vk_wlight_menu_sync(void) {
    WLightLook k = look_from_cfg();
    int fill = 0;
    lock_loaded();
    WLight *w = find(L.selected);
    if (w && L.shown != L.selected) {
        k = w->k, fill = 1;
    } else if (w && memcmp(&k, &w->k, sizeof k)) {
        w->k = k;
        L.dirty = plat_now_ns();
    }
    L.shown = w ? L.selected : 0;
    plat_mutex_unlock(&L.lock);
    if (fill) look_to_cfg(&k);
}

void vk_wlight_move(uint32_t serial, const float pos[3]) {
    lock_loaded();
    WLight *w = find(serial);
    if (w) memcpy(w->pos, pos, sizeof w->pos), L.dirty = plat_now_ns();
    plat_mutex_unlock(&L.lock);
}

void vk_wlight_here(uint32_t serial) {
    float at[3];
    int by_cam;
    if (placing_point(at, &by_cam)) vk_wlight_move(serial, at);
}

// The settings take the new direction, and vk_wlight_menu_sync carries it to the selected light
void vk_wlight_point(int at_player) {
    float from[3] = {0}, eye[3], dir[3];
    WLightLook k = look_from_cfg();
    lock_loaded();
    const WLight *w = find(L.selected);
    if (w) memcpy(from, w->pos, sizeof from);
    plat_mutex_unlock(&L.lock);
    if (at_player) {
        if (!w || !point_at_player(&k, from)) return;
    } else {
        if (!gfx_camera_view(eye, dir)) return;
        point_along(&k, dir);
    }
    k.follow = 0;   // a light that follows the player would turn back at once
    look_to_cfg(&k);
}

void vk_wlight_remove(uint32_t serial) {
    lock_loaded();
    WLight *w = find(serial);
    if (w) {
        w->used = 0;
        if (L.selected == serial) L.selected = 0;
        recount();
        save();
    }
    plat_mutex_unlock(&L.lock);
}

void vk_wlight_copy(uint32_t serial) {
    lock_loaded();
    const WLight *w = find(serial);
    if (w) {
        WLight c = *w;
        c.pos[0] += 1.0f;   // beside the first, so there are two to see
        add(c.pos, &c.k);
    }
    plat_mutex_unlock(&L.lock);
}

// ---- the pass

// wlight.comp's uniform block (std140)
typedef struct {
    float size[4], proj[4], cfg[4], rt[4], pos[WLIGHT_MAX][4], col[WLIGHT_MAX][4], dir[WLIGHT_MAX][4], ext[WLIGHT_MAX][4];
} WlightUBO;
_Static_assert(sizeof(WlightUBO) <= UBO_STRIDE, "the lights' uniform block outgrew its slot");

// A light in the view space of fr. 0 when the pass leaves it out: behind the camera beyond its reach, or far away.
static int view_light(const VkFrame *fr, const WLight *w, float v[3]) {
    for (int r = 0; r < 3; r++)
        v[r] = fr->view[r * 4] * w->pos[0] + fr->view[r * 4 + 1] * w->pos[1] + fr->view[r * 4 + 2] * w->pos[2] +
               fr->view[r * 4 + 3];
    return !(v[2] > w->k.reach || v[0] * v[0] + v[1] * v[1] + v[2] * v[2] > SEE_RANGE * SEE_RANGE);
}

// A light's beam: xyz its axis in view space, w the cosine of its edge (-2: it shines all around), and *soft the factor
// that turns the cosine past the edge into 0..1 over the soft band
static void view_cone(const VkFrame *fr, const WLight *w, float cone[4], float *soft) {
    cone[0] = cone[1] = 0.0f, cone[2] = 1.0f, cone[3] = -2.0f, *soft = 1.0f;
    if (!w->k.spot) return;
    WLightLook k = w->k;
    if (k.follow) point_at_player(&k, w->pos);
    float d[3], half = k.cone * 0.5f * RAD;
    dir_of(&k, d);
    for (int r = 0; r < 3; r++) cone[r] = fr->view[r * 4] * d[0] + fr->view[r * 4 + 1] * d[1] + fr->view[r * 4 + 2] * d[2];
    cone[3] = cosf(half);
    *soft = 1.0f / fmaxf(cosf(half * (1.0f - k.soft / 100.0f)) - cone[3], 0.002f);
}

// A light's colour times its strength, linear
static void light_col(const WLight *w, float out[3]) {
    float k = WL_GAIN * w->k.bright / 100.0f;
    for (int c = 0; c < 3; c++) {
        float v = (float)(w->k.rgb >> (16 - 8 * c) & 255) / 255.0f;
        out[c] = k * (v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f));
    }
}

// The max lights nearest to the camera of those it can meet (shadows: that cast some), in the order of their slots.
// Under L.lock.
static int nearest(const VkFrame *fr, int shadows, int max, const WLight *out[], float v[][3]) {
    float d2[WLIGHT_MAX], at[WLIGHT_MAX][3];
    const WLight *w[WLIGHT_MAX];
    int n = 0, got = 0;
    for (int i = 0; i < WLIGHT_MAX; i++) {
        if (!L.l[i].used || (shadows && !L.l[i].k.shadows) || !view_light(fr, &L.l[i], at[n])) continue;
        d2[n] = at[n][0] * at[n][0] + at[n][1] * at[n][1] + at[n][2] * at[n][2];
        w[n] = &L.l[i], n++;
    }
    for (int i = 0; i < n; i++) {
        int nearer = 0;
        for (int j = 0; j < n; j++) nearer += d2[j] < d2[i] || (d2[j] == d2[i] && j < i);
        if (nearer >= max) continue;
        memcpy(v[got], at[i], sizeof at[i]);
        out[got++] = w[i];
    }
    return got;
}

int vk_wlight_shadow_list(const VkFrame *fr, float pos[WLIGHT_RT][4], uint32_t serial[WLIGHT_RT]) {
    if (!vk_wlight_wanted() || !fr->ok) return 0;
    const WLight *w[WLIGHT_RT];
    float v[WLIGHT_RT][3];
    plat_mutex_lock(&L.lock);
    int n = nearest(fr, 1, WLIGHT_RT, w, v);
    for (int i = 0; i < n; i++) memcpy(pos[i], v[i], sizeof v[i]), pos[i][3] = w[i]->k.reach, serial[i] = w[i]->serial;
    plat_mutex_unlock(&L.lock);
    return n;
}

int vk_wlight_list(const VkFrame *fr, float pos[WLIGHT_FOG][4], float col[WLIGHT_FOG][4], float cone[WLIGHT_FOG][2][4]) {
    if (!vk_wlight_wanted() || !fr->ok) return 0;
    const WLight *w[WLIGHT_FOG];
    float v[WLIGHT_FOG][3];
    plat_mutex_lock(&L.lock);
    int n = nearest(fr, 0, WLIGHT_FOG, w, v);
    for (int i = 0; i < n; i++) {
        memcpy(pos[i], v[i], sizeof v[i]), pos[i][3] = w[i]->k.reach;
        light_col(w[i], col[i]);
        view_cone(fr, w[i], cone[i][0], &cone[i][1][0]);
    }
    plat_mutex_unlock(&L.lock);
    return n;
}

int vk_wlight_bounce_list(const VkFrame *fr, float pos[WLIGHT_RT][4], float col[WLIGHT_RT][4]) {
    if (!vk_wlight_wanted() || !fr->ok) return 0;
    float d2[WLIGHT_MAX], at[WLIGHT_MAX][3];
    const WLight *w[WLIGHT_MAX];
    int n = 0, got = 0;
    plat_mutex_lock(&L.lock);
    for (int i = 0; i < WLIGHT_MAX; i++) {
        if (!L.l[i].used) continue;
        d2[n] = 0.0f;
        for (int a = 0; a < 3; a++) at[n][a] = L.l[i].pos[a] - fr->cam_world[a], d2[n] += at[n][a] * at[n][a];
        if (d2[n] <= SEE_RANGE * SEE_RANGE) w[n++] = &L.l[i];
    }
    // The WLIGHT_RT nearest, in the order of their slots, as nearest() picks them
    for (int i = 0; i < n; i++) {
        int nearer = 0;
        for (int j = 0; j < n; j++) nearer += d2[j] < d2[i] || (d2[j] == d2[i] && j < i);
        if (nearer >= WLIGHT_RT) continue;
        memcpy(pos[got], at[i], sizeof at[i]), pos[got][3] = w[i]->k.reach;
        light_col(w[i], col[got]);
        col[got++][3] = w[i]->k.shadows ? 1.0f : 0.0f;
    }
    plat_mutex_unlock(&L.lock);
    return got;
}

static struct {
    PlatMutex lock;
    int tried, ok, logged;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
    VkSampler near_samp;
    VkBuffer ubo_buf;
    VmaAllocation ubo_alloc;
    uint8_t *ubo_ptr;
    uint32_t ubo_slot;
} G = {.lock = PLAT_MUTEX_INIT};

// Seven bindings: depth, albedo, the scene colour (storage), normal, the uniform block, the object classes, the
// ray-traced visibility of the lights.
static int init(VkCtx *c) {
    G.tried = 1;
    G.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding b[7];
    for (uint32_t i = 0; i < 7; i++)
        b[i] = (VkDescriptorSetLayoutBinding){.binding = i, .descriptorCount = 1,
                                              .descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                              : i == 4 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                                       : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                              .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                           .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                           .bindingCount = 7, .pBindings = b};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &G.dsl};
    VkSamplerCreateInfo ni = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
                              .minFilter = VK_FILTER_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = UBO_SLOTS * UBO_STRIDE,
                              .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
    VmaAllocationCreateInfo bai = {.usage = VMA_MEMORY_USAGE_AUTO,
                                   .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                            VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo binfo = {0};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof wlight_spv,
                                   .pCode = wlight_spv};
    VkShaderModule m = VK_NULL_HANDLE;
    if (!G.push || vkCreateDescriptorSetLayout(c->device, &dci, NULL, &G.dsl) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &li, NULL, &G.layout) != VK_SUCCESS ||
        vkCreateSampler(c->device, &ni, NULL, &G.near_samp) != VK_SUCCESS ||
        vmaCreateBuffer(c->vma, &bci, &bai, &G.ubo_buf, &G.ubo_alloc, &binfo) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) {
        rt_log("vk: placed lights off: their pipeline could not be created");
        return 0;
    }
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = G.layout};
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &G.pipe);
    vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) {
        rt_log("vk: placed lights off: their pipeline could not be created");
        return 0;
    }
    G.ubo_ptr = (uint8_t *)binfo.pMappedData;
    return G.ok = 1;
}

void vk_wlight_exec(VkExec *ex, const VkExecJob *j) {
    if (!vk_wlight_wanted()) return;
    if (!j->fr.ok || !j->scene.img || !j->depth.img || !j->albedo.img || j->scene.samples != 1 ||
        !(j->scene.img->usage & VK_IMAGE_USAGE_STORAGE_BIT))
        return;
    uint32_t fw = j->scene.width, fh = j->scene.height;
    WlightUBO u = {.size = {(float)fw, (float)fh, 1.0f / (float)fw, 1.0f / (float)fh}};
    // the lights into view space; the ones behind the camera beyond their reach and the far ones are left out
    int n = 0, n_rt = 0;
    VkImageView rt_v = VK_NULL_HANDLE;
    uint32_t rt_w = 0, rt_h = 0;
    uint64_t now = plat_now_ns();
    plat_mutex_lock(&L.lock);
    if (L.dirty && now - L.dirty > SAVE_NS) save();
    for (int i = 0; i < WLIGHT_MAX; i++) {
        const WLight *w = &L.l[i];
        float v[3];
        if (!w->used || !view_light(&j->fr, w, v)) continue;
        memcpy(u.pos[n], v, sizeof v), u.pos[n][3] = w->k.reach;
        light_col(w, u.col[n]);
        if (w->serial == L.blink && now < L.blink_until && (L.blink_until - now) / 150000000ull % 2)
            for (int c = 0; c < 3; c++) u.col[n][c] *= 0.05f;
        view_cone(&j->fr, w, u.dir[n], &u.ext[n][0]);
        u.ext[n][1] = w->k.glow ? 1.0f : 0.0f;
        // 0: no shadows, 1: contact shadows from the depth on screen, 2 + c: those and the ray-traced visibility in
        // channel c of this frame's trace
        u.col[n][3] = 0.0f;
        if (w->k.shadows) {
            int ch = vk_hwrt_light_vis(w->serial, &rt_v, &rt_w, &rt_h);
            u.col[n][3] = ch >= 0 ? 2.0f + (float)ch : 1.0f;
            n_rt += ch >= 0;
        }
        n++;
    }
    plat_mutex_unlock(&L.lock);
    if (!n) return;
    if (n_rt) u.rt[0] = (float)rt_w - 1.0f, u.rt[1] = (float)rt_h - 1.0f, u.rt[2] = 1.0f;

    VkCtx *c = vk_ctx();
    plat_mutex_lock(&G.lock);
    if (!G.tried) init(c);
    VkImageView depth_v = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView scene_v = vk_exec_target_view(j->scene.img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                              VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView alb_v = vk_exec_target_view(j->albedo.img, j->albedo.format, VK_IMAGE_VIEW_TYPE_2D,
                                            VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    // without a G-buffer of the scene's size there is no surface to shade
    VkImageView normal_v = vk_scene_normal_view(&j->normal, &j->scene);
    VkImageView cls_v = vk_scene_normal_view(&j->obj_id, &j->scene);
    if (!G.ok || !depth_v || !scene_v || !alb_v || !normal_v || j->albedo.width != fw || j->albedo.height != fh) {
        plat_mutex_unlock(&G.lock);
        return;
    }
    int debug = __atomic_load_n(&P.debug, __ATOMIC_RELAXED);
    u.proj[0] = j->fr.px, u.proj[1] = j->fr.py, u.proj[2] = j->fr.zfar, u.proj[3] = (float)n;
    u.cfg[0] = vk_cel_enabled() ? 1.0f : 0.0f, u.cfg[1] = debug == 1 ? 1.0f : 0.0f, u.cfg[2] = cls_v ? 1.0f : 0.0f;
    u.cfg[3] = vk_depth_near(j->fr.znear);
    uint32_t slot = G.ubo_slot++ % UBO_SLOTS;
    memcpy(G.ubo_ptr + slot * UBO_STRIDE, &u, sizeof u);
    vmaFlushAllocation(c->vma, G.ubo_alloc, slot * UBO_STRIDE, sizeof u);

    VkDescriptorImageInfo d[6] = {{G.near_samp, depth_v, VK_IMAGE_LAYOUT_GENERAL},
                                  {G.near_samp, alb_v, VK_IMAGE_LAYOUT_GENERAL},
                                  {VK_NULL_HANDLE, scene_v, VK_IMAGE_LAYOUT_GENERAL},
                                  {G.near_samp, normal_v, VK_IMAGE_LAYOUT_GENERAL},
                                  // without the object classes the depth: cfg.z tells the shader not to read it
                                  {G.near_samp, cls_v ? cls_v : depth_v, VK_IMAGE_LAYOUT_GENERAL},
                                  // without ray-traced visibility the depth: rt.z tells the shader not to read it
                                  {G.near_samp, n_rt ? rt_v : depth_v, VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorBufferInfo bi = {G.ubo_buf, slot * UBO_STRIDE, sizeof(WlightUBO)};
    VkWriteDescriptorSet wr[7];
    for (uint32_t i = 0; i < 7; i++) {
        wr[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i,
                                       .descriptorCount = 1,
                                       .descriptorType = i == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                       : i == 4 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                                : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
        if (i == 4) wr[i].pBufferInfo = &bi;
        else wr[i].pImageInfo = &d[i < 4 ? i : i - 1];
    }
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkImageMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                .srcStageMask = CS,
                                .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
                                .dstStageMask = ALL,
                                .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                                .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = j->scene.image,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                           .pImageMemoryBarriers = &mb};
    VkProfSpan span = vk_prof_begin(cb, PROF_WLIGHT);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.pipe);
    rec_push(G.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.layout, 0, 7, wr);
    vkCmdDispatch(cb, (fw + 7) / 8, (fh + 7) / 8, 1);
    vk_prof_end(cb, &span, 1);
    vk_texture_storage_written(j->scene.img);   // a write-back snapshot of the scene colour made before is stale
    vkCmdPipelineBarrier2(cb, &di);
    ex->recorded += 5;
    if (!G.logged) {
        G.logged = 1;
        rt_log("vk: placed lights on a %ux%u scene: %d in view, %d with ray-traced shadows%s%s", fw, fh, n, n_rt,
               cls_v ? "" : ", no object classes (characters shade as other surfaces)", debug == 1 ? " (debug view)" : "");
    }
    plat_mutex_unlock(&G.lock);
}

void vk_wlight_release(void) {
    plat_mutex_lock(&L.lock);
    if (L.dirty) save();
    plat_mutex_unlock(&L.lock);
    VkCtx *c = vk_ctx();
    if (!c || !G.tried) return;
    plat_mutex_lock(&G.lock);
    if (G.ubo_buf) vmaDestroyBuffer(c->vma, G.ubo_buf, G.ubo_alloc), G.ubo_buf = VK_NULL_HANDLE, G.ubo_ptr = NULL;
    if (G.pipe) vkDestroyPipeline(c->device, G.pipe, NULL), G.pipe = VK_NULL_HANDLE;
    if (G.near_samp) vkDestroySampler(c->device, G.near_samp, NULL), G.near_samp = VK_NULL_HANDLE;
    if (G.layout) vkDestroyPipelineLayout(c->device, G.layout, NULL), G.layout = VK_NULL_HANDLE;
    if (G.dsl) vkDestroyDescriptorSetLayout(c->device, G.dsl, NULL), G.dsl = VK_NULL_HANDLE;
    G.tried = G.ok = G.logged = 0;
    plat_mutex_unlock(&G.lock);
}
