// Placed emitters (TOTK_EMITTERS, off by default): up to MAX_EMITTERS spots the player sets down in the world with a key
// (TOTK_EMITTER_KEY, TOTK_EMITTER_PAD) or the menu's button, each giving off one kind of particle: fireflies,
// butterflies, leaves, embers, snow or sparkles. This file keeps the list; vk_particles.c draws them.
//
// They work like the placed lights (vk_wlight.c): one press sets an emitter at Link's feet, or below the free camera's
// place while that is on, with the kind, amount and reach the settings hold at that moment (each keeps its own). A
// press within PICK_RANGE of one takes it away instead, one more than fits replaces the oldest, and the list is written to
// world-emitters.txt beside the executable, so they are there again after a restart.
#include "vk_emitters.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "vk_particles.h"

#define PICK_RANGE 2.5f

static const struct { const char *name; uint8_t kind; } kinds[] = {
    {"fireflies", PART_FIREFLY}, {"butterflies", PART_BUTTERFLY}, {"leaves", PART_LEAF},
    {"embers", PART_ASH},        {"snow", PART_SNOW},             {"sparkles", PART_SPARKLE},
};
enum { NKINDS = sizeof kinds / sizeof kinds[0] };

static struct {
    PlatMutex lock;   // taken by the input thread (hotkey), the menu and the replay's thread
    Emitter e[MAX_EMITTERS];
    uint32_t serial;
    int loaded, count;   // atomics, for vk_emitters_wanted
} L = {.lock = PLAT_MUTEX_INIT};

static const char *kind_name(uint8_t kind) {
    for (int i = 0; i < NKINDS; i++)
        if (kinds[i].kind == kind) return kinds[i].name;
    return kinds[0].name;
}

static uint8_t kind_of(const char *s) {
    for (int i = 0; i < NKINDS; i++)
        if (!strcmp(s, kinds[i].name)) return kinds[i].kind;
    return kinds[0].kind;
}

static float clampf(double v, float lo, float hi) { return v >= lo ? v <= hi ? (float)v : hi : lo; }   // NaN: lo

static int file_path(char *out, size_t cap) {
    if (!plat_exe_path(out, cap)) return 0;
    char *cut = plat_last_sep(out);
    if (!cut) cut = strrchr(out, '/');
    if (!cut || (size_t)(cut - out) + 24 >= cap) return 0;
    strcpy(cut + 1, "world-emitters.txt");
    return 1;
}

static void recount(void) {   // under lock
    int n = 0;
    for (int i = 0; i < MAX_EMITTERS; i++) n += L.e[i].used;
    __atomic_store_n(&L.count, n, __ATOMIC_RELEASE);
}

static void save(void) {   // under lock
    char path[1024];
    if (!file_path(path, sizeof path)) return;
    FILE *f = fopen(path, "w");
    if (!f) {
        rt_log("placed emitters: %s could not be written; they last until the game closes", path);
        return;
    }
    fputs("# Placed emitters (Particles): x y z reach_m amount_percent kind, one a line\n", f);
    for (uint32_t s = 0; s <= L.serial; s++)   // oldest first, so the order of placing survives
        for (int i = 0; i < MAX_EMITTERS; i++)
            if (L.e[i].used && L.e[i].serial == s)
                fprintf(f, "%.3f %.3f %.3f %.1f %.0f %s\n", (double)L.e[i].pos[0], (double)L.e[i].pos[1],
                        (double)L.e[i].pos[2], (double)L.e[i].reach, (double)L.e[i].amount, kind_name(L.e[i].kind));
    fclose(f);
}

static void load(void) {   // under lock, once
    if (L.loaded) return;
    char path[1024], line[256], name[32];
    FILE *f = file_path(path, sizeof path) ? fopen(path, "r") : NULL;
    int n = 0;
    while (f && n < MAX_EMITTERS && fgets(line, sizeof line, f)) {
        Emitter w = {0};
        if (line[0] == '#' || sscanf(line, "%f %f %f %f %f %31s", &w.pos[0], &w.pos[1], &w.pos[2], &w.reach, &w.amount,
                                     name) != 6 || !isfinite(w.pos[0] + w.pos[1] + w.pos[2]))
            continue;
        w.reach = clampf(w.reach, 1.0f, 20.0f), w.amount = clampf(w.amount, 10.0f, 300.0f);
        w.kind = kind_of(name), w.used = 1, w.serial = ++L.serial;
        L.e[n++] = w;
    }
    if (f) fclose(f);
    recount();
    __atomic_store_n(&L.loaded, 1, __ATOMIC_RELEASE);
    if (n) rt_log("placed emitters: %d read from %s", n, path);
}

int vk_emitters_count(void) {
    plat_mutex_lock(&L.lock);
    load();
    plat_mutex_unlock(&L.lock);
    return __atomic_load_n(&L.count, __ATOMIC_ACQUIRE);
}

int vk_emitters_wanted(void) {
    if (!cfg_bool("TOTK_EMITTERS")) return 0;
    if (!__atomic_load_n(&L.loaded, __ATOMIC_ACQUIRE)) return vk_emitters_count() > 0;
    return __atomic_load_n(&L.count, __ATOMIC_ACQUIRE) > 0;
}

int vk_emitters_list(Emitter out[MAX_EMITTERS]) {
    if (!vk_emitters_wanted()) return 0;
    int n = 0;
    plat_mutex_lock(&L.lock);
    for (int i = 0; i < MAX_EMITTERS; i++)
        if (L.e[i].used) out[n++] = L.e[i];
    plat_mutex_unlock(&L.lock);
    return n;
}

void vk_emitters_clear(void) {
    plat_mutex_lock(&L.lock);
    load();
    memset(L.e, 0, sizeof L.e);
    recount();
    save();
    plat_mutex_unlock(&L.lock);
    rt_log("placed emitters: all taken away");
}

void vk_emitters_hotkey(void) {
    if (!cfg_bool("TOTK_EMITTERS")) return;
    float at[3];
    FreecamTelemetry cam;
    freecam_get_telemetry(&cam);
    int by_cam = cam.state != FREECAM_OFF && cam.started;
    if (by_cam) {
        for (int i = 0; i < 3; i++) at[i] = (float)cam.pos[i];
        at[1] -= 1.5f;   // in view a little below the lens, not in it
    } else if (!frame_step_player_pos(at)) {
        return;
    }
    plat_mutex_lock(&L.lock);
    load();
    int near = -1, slot = -1, oldest = -1;
    float best = PICK_RANGE * PICK_RANGE;
    for (int i = 0; i < MAX_EMITTERS; i++) {
        if (!L.e[i].used) {
            if (slot < 0) slot = i;
            continue;
        }
        float dx = L.e[i].pos[0] - at[0], dy = L.e[i].pos[1] - at[1], dz = L.e[i].pos[2] - at[2];
        float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < best) best = d2, near = i;
        if (oldest < 0 || L.e[i].serial < L.e[oldest].serial) oldest = i;
    }
    int placed = near < 0;
    if (!placed) {
        L.e[near].used = 0;
    } else {
        if (slot < 0) slot = oldest;
        Emitter w = {.pos = {at[0], at[1], at[2]},
                     .reach = clampf(cfg_double("TOTK_EMITTER_RADIUS"), 1.0f, 20.0f),
                     .amount = clampf(cfg_double("TOTK_EMITTER_AMOUNT"), 10.0f, 300.0f),
                     .used = 1, .kind = kind_of(cfg_value("TOTK_EMITTER_KIND")), .serial = ++L.serial};
        L.e[slot] = w;
        rt_log("placed emitters: %s at %.1f %.1f %.1f (%s), reach %.0f m, amount %.0f%%", kind_name(w.kind),
               (double)w.pos[0], (double)w.pos[1], (double)w.pos[2], by_cam ? "the free camera" : "Link's feet",
               (double)w.reach, (double)w.amount);
    }
    recount();
    save();
    int n = __atomic_load_n(&L.count, __ATOMIC_RELAXED);
    plat_mutex_unlock(&L.lock);
    if (!placed) rt_log("placed emitters: one taken away, %d left", n);
    menu_toast_value(placed ? UI_MENU_EMITTER_PLACED : UI_MENU_EMITTER_REMOVED, n, 2500);
}
