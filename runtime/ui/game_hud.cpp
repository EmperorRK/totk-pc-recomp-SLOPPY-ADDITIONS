// The port's own displays over the game's screen: health over enemies (TOTK_ENEMY_HEALTH), damage a second
// (TOTK_DAMAGE_METER), Link's life (TOTK_HEALTH_BAR) and stamina (TOTK_STAMINA_BAR), the uses left on his gear
// (TOTK_DURABILITY_HUD) and the marker on the actor chosen in the actor watcher. They are drawn from what actors.c reads and change nothing in the game.
//
// They show only while the game draws its world with the HUD on: not on the map or a loading screen (no scene camera),
// and not while the HUD is hidden for the free camera or a photo. A place in the world is brought to the screen with the
// scene's own camera; there is no test against the scenery, so a label also shows through a wall.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <unordered_map>

#include "imgui.h"
#include "ui/game_hud.h"

extern "C" {
#include "cfg.h"
#include "damage_meter.h"
#include "gfx.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"
#include "spawner.h"
#include "ui_text.h"
}
#include "vk_scene.h"

static ActorRef g_mark = {0, ACTOR_NO_ID};
void game_hud_mark(const ActorRef *r) { g_mark = r ? *r : ActorRef{0, ACTOR_NO_ID}; }

const char *game_hud_actor_name(const char *actor) {
    static std::unordered_map<std::string, const char *> names;
    static bool filled;
    if (!filled && spawner_category_count() > 0) {
        filled = true;
        for (int c = 0; c < spawner_category_count(); c++) {
            const char *const *shown = spawner_item_names(c);
            for (int i = 0; shown && i < spawner_item_count(c); i++) names.emplace(spawner_item_actor(c, i), shown[i]);
        }
    }
    auto it = names.find(actor);
    return it != names.end() && it->second && *it->second ? it->second : actor;
}

enum { AS_BAR = 1, AS_NUMBER = 2 };
static int looks(const char *key) {   // "0", "bar", "number" or "both"
    const char *v = cfg_value(key);
    if (!v) return 0;
    return !strcmp(v, "bar") ? AS_BAR : !strcmp(v, "number") ? AS_NUMBER : !strcmp(v, "both") ? AS_BAR | AS_NUMBER : 0;
}

struct Wants { int health, life, stamina; bool damage, gear, mark; };
static Wants wants(void) {
    if (!actors_supported()) return {};
    return {looks("TOTK_ENEMY_HEALTH"), looks("TOTK_HEALTH_BAR"), looks("TOTK_STAMINA_BAR"), cfg_bool("TOTK_DAMAGE_METER") != 0,
            cfg_bool("TOTK_DURABILITY_HUD") != 0, cfg_bool("TOTK_ACTOR_WATCHER") && g_mark.id != ACTOR_NO_ID};
}

static VkSceneCam g_cam;
bool game_hud_live(void) {
    Wants w = wants();
    if (!w.health && !w.life && !w.stamina && !w.damage && !w.gear && !w.mark) return false;
    actors_want((w.health || w.damage ? ACTORS_ENEMIES : 0) | (w.life || w.stamina || w.gear ? ACTORS_LINK : 0));
    // The game draws its world for a moment behind the end of a loading screen, so wait until it has for a while
    static uint64_t since;
    uint64_t now = plat_now_ns();
    if (!vk_scene_camera_share(&g_cam) || frame_step_world_us() < 0) since = 0;
    else if (!since) since = now;
    return since && now - since > 1800000000ull && !freecam_hide_hud_active();
}

// ---- drawing

struct Pen {
    ImDrawList *dl;
    ImFont *font;
    float s;                // screen pixels for one of the 1920 x 1080 layout
    float x, y, w, h;       // the picture in the target
    void text(float px, float py, float size, ImU32 col, const char *str) const {   // with a thin dark edge
        float o = fmaxf(1.f, size * .06f);
        ImU32 dark = IM_COL32(0, 0, 0, (int)(((col >> IM_COL32_A_SHIFT) & 255) * 200 / 255));
        for (int i = 0; i < 4; i++)
            dl->AddText(font, size, ImVec2(px + (i & 1 ? o : -o), py + (i & 2 ? o : -o)), dark, str);
        dl->AddText(font, size, ImVec2(px, py), col, str);
    }
    float width(float size, const char *str) const { return font->CalcTextSizeA(size, FLT_MAX, 0, str).x; }
    void bar(float px, float py, float bw, float bh, float part, ImU32 col) const {
        part = std::clamp(part, 0.f, 1.f);
        dl->AddRectFilled(ImVec2(px - s, py - s), ImVec2(px + bw + s, py + bh + s), IM_COL32(0, 0, 0, 170), bh * .4f);
        if (part > 0) dl->AddRectFilled(ImVec2(px, py), ImVec2(px + bw * part, py + bh), col, bh * .35f);
    }
};

// Where a place in the world is on the target; false behind the camera
static bool project(const Pen &p, const float at[3], ImVec2 *out) {
    const float *m = g_cam.vp;
    float c[4];
    for (int i = 0; i < 4; i++) c[i] = m[i * 4] * at[0] + m[i * 4 + 1] * at[1] + m[i * 4 + 2] * at[2] + m[i * 4 + 3];
    if (!(c[3] > .05f)) return false;
    *out = ImVec2(p.x + (c[0] / c[3] * .5f + .5f) * p.w, p.y + (.5f - c[1] / c[3] * .5f) * p.h);
    return true;
}

static ImU32 life_color(float part) {
    return part > .5f ? IM_COL32(226, 62, 52, 235) : part > .25f ? IM_COL32(240, 140, 40, 235) : IM_COL32(250, 206, 60, 235);
}

// How far above its feet an enemy's label goes, in metres. The game keeps no height with the actor, so by its kind.
static float label_height(const char *name) {
    static const struct { const char *start; float m; } kinds[] = {
        {"Bokoblin_Boss", 4.6f}, {"Moriblin", 3.4f}, {"Lynel", 3.7f}, {"Giant", 8}, {"Golem", 7}, {"Drake", 10},
        {"DungeonBoss", 8}, {"MiddleBoss", 6}, {"CaveMaster", 6}, {"Mogurudo", 5}, {"Sandworm", 6}, {"Treant", 6},
        {"LikeLike", 3.2f}, {"Keese", .9f}, {"Bee", .9f}, {"Chuchu", 1.4f}, {"Octarock", 1.5f},
    };
    const char *kind = strncmp(name, "Enemy_", 6) ? name : name + 6;
    for (const auto &k : kinds)
        if (!strncmp(kind, k.start, strlen(k.start))) return k.m;
    return 2.3f;
}

static void health_draw(const Pen &p, int look, const ActorInfo *e, int n) {
    const float reach = (float)cfg_int("TOTK_ENEMY_HEALTH_RANGE");
    for (int i = 0; i < n; i++) {
        if (e[i].hp <= 0 || e[i].dist > reach) continue;
        float at[3] = {e[i].pos[0], e[i].pos[1] + label_height(e[i].name), e[i].pos[2]};
        ImVec2 c;
        if (!project(p, at, &c) || c.x < p.x || c.x > p.x + p.w || c.y > p.y + p.h) continue;
        c.y = fmaxf(c.y, p.y + 130 * p.s);   // a tall enemy close by: its label stays on the screen, below its name
        // smaller far away, and fading out over the last fifth of the range
        float size = std::clamp(12.f / fmaxf(e[i].dist, 1.f), .62f, 1.f) * p.s;
        float alpha = std::clamp((reach - e[i].dist) / (reach * .2f), .25f, 1.f);
        float part = (float)e[i].hp / (float)e[i].hp_max, bw = 110 * size, bh = 9 * size;
        ImU32 col = life_color(part);
        col = (col & ~IM_COL32_A_MASK) | (ImU32)(235 * alpha) << IM_COL32_A_SHIFT;
        if (look & AS_BAR) p.bar(c.x - bw / 2, c.y - bh, bw, bh, part, col);
        if (look & AS_NUMBER) {
            char text[32];
            snprintf(text, sizeof text, "%d / %d", e[i].hp, e[i].hp_max);
            float fs = 22 * size;
            p.text(c.x - p.width(fs, text) / 2, c.y - (look & AS_BAR ? bh + 4 * size : 0) - fs, fs,
                   IM_COL32(255, 255, 255, (int)(245 * alpha)), text);
        }
    }
}

static void damage_draw(const Pen &p) {
    DamageMeter d;
    if (!damage_meter_get(&d)) return;
    char big[48], small[96];
    snprintf(big, sizeof big, "%.0f", d.per_second);
    snprintf(small, sizeof small, menu_text(UI_HUD_DAMAGE_TOTAL), d.total, d.last_hit);
    float right = p.x + p.w - 48 * p.s, y = p.y + 300 * p.s, fs = 44 * p.s, ls = 22 * p.s;
    const char *unit = menu_text(UI_HUD_DAMAGE_UNIT);
    float uw = p.width(ls, unit);
    p.text(right - uw, y + fs - ls * 1.25f, ls, IM_COL32(230, 230, 220, 235), unit);
    p.text(right - uw - 8 * p.s - p.width(fs, big), y, fs, IM_COL32(255, 222, 120, 245), big);
    p.text(right - p.width(ls, small), y + fs + 2 * p.s, ls, IM_COL32(230, 230, 220, 225), small);
}

// Above the stamina: what gloom took is a dark end of the bar, yellow hearts a second, thin one
static void life_draw(const Pen &p, int look, const ActorLink &l) {
    if (l.life_max <= 0) return;
    float x = p.x + 60 * p.s, y = p.y + 310 * p.s, bw = 260 * p.s, bh = 12 * p.s, full = (float)l.life_max;
    if (look & AS_BAR) {
        p.bar(x, y, bw, bh, (float)l.life / full, IM_COL32(226, 62, 52, 235));
        if (l.broken > 0) {
            float w = bw * (float)l.broken / full;
            p.dl->AddRectFilled(ImVec2(x + bw - w, y), ImVec2(x + bw, y + bh), IM_COL32(110, 24, 64, 235), bh * .35f);
        }
        if (l.life_extra > 0) p.bar(x, y + bh + 3 * p.s, bw * fminf(1.f, (float)l.life_extra / full), bh * .6f, 1, IM_COL32(250, 206, 60, 235));
        x += bw + 12 * p.s;
    }
    if (look & AS_NUMBER) {
        char text[64];
        int n = snprintf(text, sizeof text, "%d / %d", l.life, l.life_max - l.broken);
        if (l.life_extra > 0) snprintf(text + n, sizeof text - (size_t)n, " + %d", l.life_extra);
        float fs = 24 * p.s;
        p.text(x, y + bh / 2 - fs / 2, fs, IM_COL32(255, 214, 206, 240), text);
    }
}

static void stamina_draw(const Pen &p, int look, const ActorLink &l, bool below_life) {
    if (l.stamina_max <= 0) return;
    float x = p.x + 60 * p.s, y = p.y + (below_life ? 344 : 310) * p.s, bw = 260 * p.s, bh = 12 * p.s;
    if (look & AS_BAR) {
        p.bar(x, y, bw, bh, l.stamina / l.stamina_max, IM_COL32(112, 214, 82, 235));
        for (float at = 1000; at < l.stamina_max; at += 1000)   // a mark at each full wheel
            p.dl->AddLine(ImVec2(x + bw * at / l.stamina_max, y), ImVec2(x + bw * at / l.stamina_max, y + bh),
                          IM_COL32(0, 0, 0, 170), 2 * p.s);
        if (l.stamina_extra > 0) p.bar(x, y + bh + 3 * p.s, bw * fminf(1.f, l.stamina_extra / l.stamina_max), bh * .6f, 1, IM_COL32(250, 206, 60, 235));
        x += bw + 12 * p.s;
    }
    if (look & AS_NUMBER) {
        char text[64];   // a wheel is 1000 to the game; shown as 100
        int n = snprintf(text, sizeof text, "%.0f / %.0f", l.stamina / 10, l.stamina_max / 10);
        if (l.stamina_extra > 0) snprintf(text + n, sizeof text - (size_t)n, " + %.0f", l.stamina_extra / 10);
        float fs = 24 * p.s;
        p.text(x, y + bh / 2 - fs / 2, fs, IM_COL32(220, 255, 200, 240), text);
    }
}

static void gear_draw(const Pen &p, const ActorLink &l) {
    static const UiTextId what[3] = {UI_HUD_WEAPON, UI_HUD_BOW, UI_HUD_SHIELD};
    float fs = 24 * p.s, y = p.y + 760 * p.s, x = p.x + 60 * p.s, wide = 0;
    for (int i = 0; i < 3; i++) wide = fmaxf(wide, p.width(fs, menu_text(what[i])));
    for (int i = 0; i < 3; i++) {
        const ActorGear &g = l.gear[i];
        if (!g.name[0] || g.uses_max <= 0) continue;
        float part = g.extra > 0 ? 1.f : (float)g.uses / (float)g.uses_max;   // the fuse's uses go first
        ImU32 col = part > .5f ? IM_COL32(235, 240, 230, 240) : part > .2f ? IM_COL32(250, 206, 60, 245) : IM_COL32(240, 80, 60, 250);
        char text[48];
        int n = snprintf(text, sizeof text, "%d / %d", g.uses, g.uses_max);
        if (g.extra > 0) snprintf(text + n, sizeof text - (size_t)n, " + %d", g.extra);
        p.text(x, y, fs, IM_COL32(205, 215, 205, 225), menu_text(what[i]));
        p.text(x + wide + 14 * p.s, y, fs, col, text);
        y += fs * 1.35f;
    }
}

static void mark_draw(const Pen &p) {
    ActorInfo e;
    if (!actors_find(g_mark, &e)) return;
    float at[3] = {e.pos[0], e.pos[1] + .5f, e.pos[2]};
    ImVec2 c;
    bool front = project(p, at, &c);
    float pad = 40 * p.s;
    if (!front) {   // behind: at the bottom, on the side it is
        float dx = e.pos[0] - g_cam.cam_world[0], dz = e.pos[2] - g_cam.cam_world[2];
        float side = dx * -g_cam.cam_fwd[2] + dz * g_cam.cam_fwd[0];
        c = ImVec2(side > 0 ? p.x + p.w : p.x, p.y + p.h * .75f);
    }
    ImVec2 q(std::clamp(c.x, p.x + pad, p.x + p.w - pad), std::clamp(c.y, p.y + pad, p.y + p.h - pad));
    bool inside = front && q.x == c.x && q.y == c.y;
    ImU32 col = IM_COL32(120, 230, 255, 245);
    float r = (inside ? 14 : 8) * p.s;
    p.dl->AddCircle(q, r + p.s, IM_COL32(0, 0, 0, 180), 0, 5 * p.s);
    p.dl->AddCircle(q, r, col, 0, 2.5f * p.s);
    char text[128];
    snprintf(text, sizeof text, "%s  %.0f m", game_hud_actor_name(e.name), e.dist);
    float fs = 22 * p.s, w = p.width(fs, text);
    p.text(std::clamp(q.x - w / 2, p.x + 8 * p.s, p.x + p.w - w - 8 * p.s), q.y - r - fs - 6 * p.s, fs, col, text);
}

void game_hud_draw(const MenuTarget *t, float scale) {
    (void)scale;
    if (!game_hud_live()) return;
    Wants w = wants();
    float r[4] = {0, 0, 1, 1};
    if (!gfx_picture_rect(r) || r[2] <= 0 || r[3] <= 0) r[0] = r[1] = 0, r[2] = r[3] = 1;
    Pen p{ImGui::GetBackgroundDrawList(), ImGui::GetFont(), 0, r[0] * t->width, r[1] * t->height, r[2] * t->width, r[3] * t->height};
    p.s = p.h / 1080.f;
    if (w.health || w.damage) {
        static ActorInfo near_by[ACTORS_NEAR];
        static double read_at = -1;
        double now = 0;
        int n = actors_enemies(near_by, &now);
        if (now != read_at) damage_meter_step(near_by, n, now), read_at = now;
        if (w.health) health_draw(p, w.health, near_by, n);
        if (w.damage) damage_draw(p);
    }
    ActorLink l;
    if ((w.life || w.stamina || w.gear) && actors_link(&l)) {
        if (w.life) life_draw(p, w.life, l);
        if (w.stamina) stamina_draw(p, w.stamina, l, w.life != 0);
        // The free camera's readout (menu_freecam.inc) stands in the same corner
        if (w.gear && !(freecam_state() != FREECAM_OFF && cfg_bool("TOTK_FREECAM_READOUT"))) gear_draw(p, l);
    }
    if (w.mark) mark_draw(p);
}
