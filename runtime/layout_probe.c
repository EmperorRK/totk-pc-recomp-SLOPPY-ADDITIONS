// The edits to the game's screen layouts, on made-up files: the speech bubble hint (dialogue_hint.h) and the HUD elements
// (hud_elements.h). Part of --probe-mods (mods_probe.c). Needs no game files.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "dialogue_hint.h"
#include "host.h"
#include "hud_elements.h"

static int fails;
#define CHECK(c, what) do { if (!(c)) { fails++; fprintf(stderr, "FAIL layouts: %s\n", what); } } while (0)

static void wr16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { wr16(p, v & 0xffff), wr16(p + 2, v >> 16); }

// A minimal layout with one unrelated picture and both parts of the speech bubble hint.
static void probe_balloon(void) {
    uint8_t layout[20 + 3 * 104] = {0}, expected[sizeof layout];
    memcpy(layout, "FLYT", 4);
    wr16(layout + 4, 0xfeff);
    wr16(layout + 6, 20);
    wr32(layout + 12, sizeof layout);
    wr16(layout + 16, 3);
    const char *names[] = {"P_ChallengeMarkSh_00", "P_Base_00", "P_ChallengeMark_00"};
    for (int i = 0; i < 3; i++) {
        uint8_t *s = layout + 20 + i * 104;
        memcpy(s, "pic1", 4);
        wr32(s + 4, 104);
        memcpy(s + 12, names[i], strlen(names[i]));
        memset(s + 76, 0x40, 8);
    }
    memcpy(expected, layout, sizeof layout);
    memset(expected + 20 + 76, 0, 8);
    memset(expected + 20 + 208 + 76, 0, 8);
    CHECK(hide_balloon_hint(layout, sizeof layout) && !memcmp(layout, expected, sizeof layout),
          "dialogue hint changes only the two picture sizes");
    memset(layout + 20 + 76, 0x40, 8);
    uint8_t *last = layout + 20 + 208;
    last[12] = 'X';
    CHECK(!hide_balloon_hint(layout, sizeof layout) && layout[20 + 76], "missing mark keeps its shadow");
    memcpy(last + 12, names[0], strlen(names[0]) + 1);
    CHECK(!hide_balloon_hint(layout, sizeof layout) && layout[20 + 76], "ambiguous shadow leaves the layout alone");
    wr32(last + 4, 105);
    CHECK(!hide_balloon_hint(layout, sizeof layout) && layout[20 + 76], "reject oversized layout section");
}

// A layout with the sensor's two panes and an unrelated one: both sensor panes lose their scale, nothing else changes;
// one missing pane leaves the layout alone.
static void probe_hud_panes(void) {
    uint8_t layout[20 + 3 * 84] = {0}, expected[sizeof layout];
    memcpy(layout, "FLYT", 4);
    wr16(layout + 4, 0xfeff);
    wr16(layout + 6, 20);
    wr32(layout + 12, sizeof layout);
    wr16(layout + 16, 3);
    const char *names[] = {"N_Sensor_01", "N_Noise_00", "N_Sensor_00"};
    for (int i = 0; i < 3; i++) {
        uint8_t *s = layout + 20 + i * 84;
        memcpy(s, "pan1", 4);
        wr32(s + 4, 84);
        memcpy(s + 12, names[i], strlen(names[i]));
        memset(s + 68, 0x3f, 16);
    }
    memcpy(expected, layout, sizeof layout);
    memset(expected + 20 + 68, 0, 8);
    memset(expected + 20 + 168 + 68, 0, 8);
    const HudElement *sensor = &hud_elements[HUD_EL_SENSOR];
    CHECK(hud_hide_panes(layout, sizeof layout, sensor) && !memcmp(layout, expected, sizeof layout),
          "HUD sensor zeroes the scale of its two panes only");
    memset(layout + 20 + 68, 0x3f, 8);
    memset(layout + 20 + 168 + 68, 0x3f, 8);
    layout[20 + 168 + 12] = 'X';
    CHECK(!hud_hide_panes(layout, sizeof layout, sensor) && layout[20 + 68] == 0x3f,
          "HUD element with a missing pane leaves the layout alone");
}

// An animation with the four minimap clip panes, each with an x curve 0 -> 765 over frames 0 and 1, and a y curve:
// only the x key at frame 1 moves.
static void probe_hud_minimap(void) {
    enum { ENT = 32 + 4, TAG = 8 + 8, CUR = 12 + 24, ONE = ENT + TAG + 2 * CUR, PAI = 20 + 16, N = 20 + PAI + 4 * ONE };
    uint8_t a[N] = {0}, expected[N];
    memcpy(a, "FLAN", 4);
    wr16(a + 4, 0xfeff);
    wr16(a + 6, 20);
    wr32(a + 12, N);
    wr16(a + 16, 1);
    uint8_t *pai = a + 20;
    memcpy(pai, "pai1", 4);
    wr32(pai + 4, N - 20);
    wr16(pai + 8, 1);
    wr16(pai + 14, 4);
    wr32(pai + 16, 20);
    float x[2][3] = {{0, 0, 0}, {1, 765, 0}}, y[2][3] = {{0, 0, 0}, {1, -360, 0}};
    for (int e = 0; e < 4; e++) {
        size_t eo = PAI + (size_t)e * ONE;
        wr32(pai + 20 + 4 * e, (uint32_t)eo);
        uint8_t *ent = pai + eo;
        snprintf((char *)ent, 28, "N_Cut_0%d", e);
        ent[28] = 1;
        wr32(ent + 32, ENT);
        uint8_t *tag = ent + ENT;
        memcpy(tag, "FLPA", 4);
        tag[4] = 2;
        wr32(tag + 8, TAG);
        wr32(tag + 12, TAG + CUR);
        for (int c = 0; c < 2; c++) {
            uint8_t *cur = tag + TAG + c * CUR;
            cur[1] = (uint8_t)c, cur[2] = 2;
            wr16(cur + 4, 2);
            wr32(cur + 8, 12);
            memcpy(cur + 12, c ? y : x, sizeof x);
        }
    }
    memcpy(expected, a, N);
    for (int e = 0; e < 4; e++) {
        float moved = 765 + HUD_MINIMAP_SHIFT;
        memcpy(expected + 20 + PAI + e * ONE + ENT + TAG + 12 + 12 + 4, &moved, 4);
    }
    CHECK(hud_hide_minimap(a, N) && !memcmp(a, expected, N), "HUD minimap moves only the minimap end of the x keys");
    expected[20 + PAI + 3 * ONE + 7] = '9';   // N_Cut_09: one clip pane missing
    memcpy(a, expected, N);
    CHECK(!hud_hide_minimap(a, N) && !memcmp(a, expected, N),
          "HUD minimap with a clip pane missing leaves the animation alone");
}

int layout_probe(void) {
    fails = 0;
    probe_balloon();
    probe_hud_panes();
    probe_hud_minimap();
    printf("layouts: %s\n", fails ? "FAIL" : "ok");
    return fails;
}
