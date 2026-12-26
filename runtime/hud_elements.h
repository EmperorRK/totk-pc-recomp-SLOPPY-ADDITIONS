#pragma once

// Hide single HUD elements (rom_made.c hidden_elements): the game shows its HUD all or nothing, these edits take out
// one piece at a time by editing the UI layout archive as it is served. Each edit validates the whole little-endian
// BFLYT or BFLAN before it writes, and an element whose panes are not where expected stays on screen.

#include <stdint.h>
#include <string.h>

enum {
    HUD_EL_CLOCK,
    HUD_EL_WEATHER,
    HUD_EL_MINIMAP,
    HUD_EL_NOISE,
    HUD_EL_SENSOR,
    HUD_EL_HEARTS,
    HUD_EL_TEMPERATURE,
    HUD_EL_GEAR,
    HUD_EL_ABILITY,
    HUD_EL_COUNTER,
    HUD_EL_COUNTER_SECOND,
    HUD_EL_PICKUP,
    HUD_EL_COUNT
};

// One element: its setting (cfg.c), the layout member and the panes in it whose scale goes to zero. The panes
// are null panes or part panes that no animation scales, so the game's own animations (moving in and out, switching
// visibility) keep running on an element of zero size. The minimap has no such pane: it is the full map's layout
// (AppMap_00) put into the corner by the AppMap_00_MiniMap animation, so its edit is in hud_hide_minimap below.
typedef struct {
    const char *key;
    const char *member, *pane[2];
} HudElement;

static const HudElement hud_elements[HUD_EL_COUNT] = {
    // EnvironmentInfo_00: the corner beside the minimap. N_Time_00 holds the time text; the weather icons sit under
    // N_IsTimeOn_01, which the game shows with the clock, so the weather has its own pane (N_Weather_00).
    [HUD_EL_CLOCK] = {"TOTK_HUD_HIDE_CLOCK", "blyt/EnvironmentInfo_00.bflyt", {"N_Time_00"}},
    [HUD_EL_WEATHER] = {"TOTK_HUD_HIDE_WEATHER", "blyt/EnvironmentInfo_00.bflyt", {"N_Weather_00"}},
    [HUD_EL_MINIMAP] = {"TOTK_HUD_HIDE_MINIMAP", NULL, {NULL}},
    [HUD_EL_NOISE] = {"TOTK_HUD_HIDE_NOISE", "blyt/EnvironmentInfo_00.bflyt", {"N_Noise_00"}},
    // the sensor has its icon and its pulse in two panes at the same place
    [HUD_EL_SENSOR] = {"TOTK_HUD_HIDE_SENSOR", "blyt/EnvironmentInfo_00.bflyt", {"N_Sensor_00", "N_Sensor_01"}},
    [HUD_EL_HEARTS] = {"TOTK_HUD_HIDE_HEARTS", "blyt/PlayerStatus_00.bflyt", {"Pa_HeartGauge_00"}},
    [HUD_EL_TEMPERATURE] = {"TOTK_HUD_HIDE_TEMPERATURE", "blyt/EnvironmentInfo_00.bflyt", {"N_Temp_00"}},
    // PaShortCutGuide_00 is the top-left shortcut guide under the hearts, a part only PlayerStatus_00 uses: the d-pad
    // cross with the weapon, shield and material icons, and the L button with the current ability (power) icon
    [HUD_EL_GEAR] = {"TOTK_HUD_HIDE_GEAR", "blyt/PaShortCutGuide_00.bflyt", {"N_CrossButton_00"}},
    [HUD_EL_ABILITY] = {"TOTK_HUD_HIDE_ABILITY", "blyt/PaShortCutGuide_00.bflyt", {"N_LButton_00"}},
    // NumDisplay_00 is the counter in the top-right corner (rupees, Poes, Korok seeds, keys, points, minigame scores),
    // NumDisplaySecond_00 the one under it when two show at once: one setting, a layout each. Their In and Out
    // animations move and fade N_InOut_00 but never scale it.
    [HUD_EL_COUNTER] = {"TOTK_HUD_HIDE_COUNTER", "blyt/NumDisplay_00.bflyt", {"N_InOut_00"}},
    [HUD_EL_COUNTER_SECOND] = {"TOTK_HUD_HIDE_COUNTER", "blyt/NumDisplaySecond_00.bflyt", {"N_InOut_00"}},
    // The item name and picture shown after a pickup. The animations of the part itself scale its panes, so the edit
    // is on the part's pane in the screen layout, which has no animation.
    [HUD_EL_PICKUP] = {"TOTK_HUD_HIDE_PICKUP", "blyt/PickUpWin_00.bflyt", {"Pa_PickUpWin_00"}},
};

static inline uint16_t hud_u16(const uint8_t *p) {
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
}

static inline uint32_t hud_u32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

// Sets the scale of the element's panes in the BFLYT p[0..n) to zero: all of them or, when one is missing or on two
// panes, none. 1 when done.
static int hud_hide_panes(uint8_t *p, size_t n, const HudElement *el) {
    static const char tags[][5] = {"pan1", "pic1", "txt1", "wnd1", "bnd1", "prt1", "ali1", "scr1"};
    if (n < 20 || memcmp(p, "FLYT\xff\xfe", 6) || hud_u16(p + 6) != 20 || hud_u32(p + 12) != n) return 0;
    unsigned count = hud_u16(p + 16);
    size_t off = 20;
    uint8_t *scale[2] = {NULL, NULL};
    for (unsigned i = 0; i < count; i++) {
        if (n - off < 8) return 0;
        uint8_t *s = p + off;
        uint32_t len = hud_u32(s + 4);
        if (len < 8 || len > n - off) return 0;
        int pane = 0;
        for (size_t t = 0; t < sizeof tags / sizeof *tags; t++) pane |= !memcmp(s, tags[t], 4);
        // a pane section: flags, name (24 bytes at +12), user data, translation, rotation, scale (+68), size (+76)
        for (int k = 0; pane && len >= 84 && k < 2 && el->pane[k]; k++) {
            if (strncmp((const char *)s + 12, el->pane[k], 24)) continue;
            if (scale[k]) return 0;
            scale[k] = s + 68;
        }
        off += len;
    }
    if (off != n) return 0;
    for (int k = 0; k < 2 && el->pane[k]; k++)
        if (!scale[k]) return 0;
    for (int k = 0; k < 2 && el->pane[k]; k++) memset(scale[k], 0, 8);
    return 1;
}

// The minimap: AppMap_00_MiniMap is a one-frame animation from the full map (frame 0) to the minimap (frame 1). Its
// clip panes N_Cut_00 to N_Cut_03 hold every part of the map, and the animation moves each from the centre to the
// minimap's corner (x 0 to 765 at 1920x1080). The edit moves the minimap's end of those keys far right, off the
// screen, so the full map, which plays frame 0, stays as it is. Adds rather than sets, so a wide layout's own shift
// of those keys (tools/ultrawide_layout.py) stays in. 1 when all four were moved.
#define HUD_MINIMAP_MEMBER "anim/AppMap_00_MiniMap.bflan"
#define HUD_MINIMAP_SHIFT 20000.0f

static int hud_hide_minimap(uint8_t *p, size_t n) {
    static const char *const cuts[] = {"N_Cut_00", "N_Cut_01", "N_Cut_02", "N_Cut_03"};
    enum { NCUT = sizeof cuts / sizeof *cuts };
    uint8_t *value[NCUT] = {NULL};
    if (n < 20 || memcmp(p, "FLAN\xff\xfe", 6) || hud_u16(p + 6) != 20 || hud_u32(p + 12) != n) return 0;
    unsigned count = hud_u16(p + 16);
    size_t off = 20;
    for (unsigned i = 0; i < count; i++) {
        if (n - off < 8) return 0;
        const uint8_t *s = p + off;
        size_t len = hud_u32(s + 4);
        if (len < 8 || len > n - off) return 0;
        // pai1: frame count, loop, texture count, entry count (+14), entry offset table (+16); offsets from s
        if (!memcmp(s, "pai1", 4)) {
            if (len < 20) return 0;
            unsigned nent = hud_u16(s + 14);
            size_t table = hud_u32(s + 16);
            if (table > len || (len - table) / 4 < nent) return 0;
            for (unsigned e = 0; e < nent; e++) {
                size_t eo = hud_u32(s + table + 4 * e);
                // an entry: pane name (28 bytes), tag count, target kind, padding, tag offsets from the entry
                if (eo > len || len - eo < 32) return 0;
                const uint8_t *ent = s + eo;
                int which = -1;
                for (int c = 0; c < NCUT; c++)
                    if (!strncmp((const char *)ent, cuts[c], 28)) which = c;
                if (which < 0) continue;
                unsigned ntag = ent[28];
                if ((len - eo - 32) / 4 < ntag) return 0;
                for (unsigned t = 0; t < ntag; t++) {
                    size_t to = eo + hud_u32(ent + 32 + 4 * t);
                    // a tag: "FLPA" (pane position, rotation, scale, size), curve count, curve offsets from the tag
                    if (to > len || len - to < 8) return 0;
                    const uint8_t *tag = s + to;
                    if (memcmp(tag, "FLPA", 4)) continue;
                    unsigned ncur = tag[4];
                    if ((len - to - 8) / 4 < ncur) return 0;
                    for (unsigned c = 0; c < ncur; c++) {
                        size_t go = to + hud_u32(tag + 8 + 4 * c);
                        // a curve: index, target (0 = x), type (2 = hermite), key count, key offset from the curve
                        if (go > len || len - go < 12) return 0;
                        const uint8_t *cur = s + go;
                        if (cur[1] != 0) continue;
                        unsigned nkey = hud_u16(cur + 4);
                        size_t ko = go + hud_u32(cur + 8);
                        if (cur[2] != 2 || !nkey || ko > len || (len - ko) / 12 < nkey || value[which]) return 0;
                        // hermite keys: frame, value, slope. The minimap end is the last frame.
                        float last = -1e30f;
                        for (unsigned k = 0; k < nkey; k++) {
                            float f;
                            memcpy(&f, s + ko + 12 * k, 4);
                            if (f >= last) last = f, value[which] = p + off + ko + 12 * k + 4;
                        }
                        if (last <= 0) return 0;
                    }
                }
            }
        }
        off += len;
    }
    if (off != n) return 0;
    for (int c = 0; c < NCUT; c++)
        if (!value[c]) return 0;
    for (int c = 0; c < NCUT; c++) {
        float v;
        memcpy(&v, value[c], 4);
        v += HUD_MINIMAP_SHIFT;
        memcpy(value[c], &v, 4);
    }
    return 1;
}
