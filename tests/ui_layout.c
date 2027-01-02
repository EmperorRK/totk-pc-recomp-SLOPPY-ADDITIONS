// Standalone. No game files or GPU required: cc -O2 tests/ui_layout.c -lm
// The preset format reads back what it wrote and refuses damaged files as a whole, and the matrix step equals computing
// the pane with changed values, also below a scaled and rotated parent.
#undef NDEBUG
#include "../runtime/ui_layout.h"
#include <assert.h>

// a pane's global matrix as the game builds it: parent * translation * rotation about z * scale
static void pane(const float *par, float x, float y, float deg, float sx, float sy, float out[12]) {
    float c = cosf(deg * 0.017453293f), s = sinf(deg * 0.017453293f);
    float l[12] = {sx * c, -sy * s, 0, x, sx * s, sy * c, 0, y, 0, 0, 1, 0};
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 4; k++)
            out[4 * r + k] = par[4 * r] * l[k] + par[4 * r + 1] * l[4 + k] + par[4 * r + 2] * l[8 + k] + (k == 3 ? par[4 * r + 3] : 0);
}

static int bad(const char *t) {
    static UiPreset p;
    int line = ui_preset_read(t, &p);
    assert(!line || !p.n);
    return line;
}

int main(void) {
    static UiPreset a, b;
    char text[UI_LAYOUT_TEXT], again[UI_LAYOUT_TEXT];
    assert(!ui_preset_read(UI_LAYOUT_HEAD "\r\n# note\r\n\r\n[Pouch_00]\r\n  Pa_SlideList_00 = 40 -20.5 1.1 0.9 \r\n"
                           "[PlayerStatus_00]\nPa_HeartGauge_00=1 2 1 1\n[Pouch_00]\nN_Align_01 = 0 0 1 1\n"
                           "N_Info_00 = 0.1 0 1 1", &a));
    assert(a.n == 4 && a.panel[0].x == 40 && a.panel[0].y == -20.5f && !strcmp(a.panel[1].layout, "PlayerStatus_00"));
    assert(ui_preset_write(&a, text, sizeof text) > 0 && !strstr(text, "N_Align_01"));   // vanilla panels are not kept
    assert(!ui_preset_read(text, &b) && b.n == 3 && b.panel[0].sx == 1.1f && b.panel[1].x == 0.1f);
    assert(ui_preset_write(&b, again, sizeof again) > 0 && !strcmp(text, again));
    assert(ui_preset_write(&a, text, 40) == -1);
    assert(!bad(UI_LAYOUT_HEAD));
    assert(bad("") && bad("[Pouch_00]\n") == 1 && bad("totk-ui-layout 2\n") == 1);
#define H UI_LAYOUT_HEAD "\n[Pouch_00]\n"
    assert(bad(UI_LAYOUT_HEAD "\nA = 0 0 1 1\n") == 2);
    assert(bad(H "A = 0 0 1\n") == 3 && bad(H "A = 0 0 1 1 1\n") == 3 && bad(H "A 0 0 1 1\n") == 3);
    assert(bad(H "A = nan 0 1 1\n") == 3 && bad(H "A = 0 inf 1 1\n") == 3 && bad(H "A = 0 0 0 1\n") == 3 && bad(H "A = 0 0 1 -1\n") == 3);
    assert(bad(H "A = 1 0 1 1\nA = 2 0 1 1\n") == 4 && bad(H "../A = 1 0 1 1\n") == 3);
    assert(ui_preset_name_ok("My layout-2") && !ui_preset_name_ok("../x") && !ui_preset_name_ok("a.b") && !ui_preset_name_ok(""));

    const float id[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    float root[12], got[12], want[12];
    pane(id, 30, -12, 25, 0.75f, 1.3f, root);
    UiPanel p = {"Pouch_00", "A", 123, -45, 1.5f, 0.6f};
    for (int turn = 0; turn < 3; turn++) {
        pane(root, 200, 80, 30.0f * turn, 0.9f, 1.1f, got);
        ui_panel_apply(&p, root, got);
        pane(root, 200 + p.x, 80 + p.y, 30.0f * turn, 0.9f * p.sx, 1.1f * p.sy, want);
        for (int i = 0; i < 12; i++) assert(fabsf(got[i] - want[i]) < 1e-3f);
    }
    // the vanilla panel leaves every bit alone
    UiPanel v = {"Pouch_00", "A", 0, 0, 1, 1};
    memcpy(want, got, sizeof got);
    ui_panel_apply(&v, root, got);
    assert(!memcmp(want, got, sizeof got));

    // the dialogue's size: nothing at 100; the box keeps its lower edge; the replies stay on the picture, and clear of the
    // box once it reaches them
    static UiPreset d;
    ui_dialog_panels(100, &d);
    assert(!d.n);
    for (int percent = 85; percent <= 150; percent++) {
        if (percent == 100) continue;
        ui_dialog_panels(percent, &d);
        assert(d.n == UI_DIALOG_PANELS && d.n <= UI_LAYOUT_MAX);
        const UiPanel *box = &d.panel[0], *reply = &d.panel[8], *caption = &d.panel[9];
        for (int i = 0; i < d.n; i++) assert(ui_panel_ok(&d.panel[i]) && !ui_panel_is_vanilla(&d.panel[i]));
        for (int i = 1; i < 8; i++) assert(d.panel[i].y == box->y && d.panel[i].sx == box->sx && d.panel[i].sy == box->sx);
        assert(!strcmp(reply->pane, "N_BtnNum_00") && !strcmp(caption->layout, "MessageDemo_00"));
        assert(box->sx == (float)percent / 100 && fabsf(-474 * box->sy + box->y + 474) < 1e-3f);
        assert(fabsf(-462 * caption->sy + caption->y + 462) < 1e-3f);
        // the game's numbers: six replies 30 right of a pane at 660 70, 186 wide to each side, from 74 to 544 below it
        float left = 660 + reply->x + (30 - 186) * reply->sx, edge = 660 + reply->x + (30 + 186) * reply->sx;
        float top = 70 + reply->y - 74 * reply->sy, low = 70 + reply->y - 544 * reply->sy, name = -238 * box->sy + box->y;
        assert(fabsf(edge - 876) < 1e-2f && top < 540 && low > -540);
        assert(left >= 459 * box->sx || low >= name - 1e-2f);
        if (percent < 106) assert(reply->y == 0);   // beside the box, as in the game
    }

    // the editor: a panel in the middle of the picture, 1920x1080 units, its origin at its centre
    UiPanelView w = {0, {"Pouch_00", "A", 10, 20, 1.2f, 1}, .3f, .2f, .5f, .6f, 1 / 1920.0f, -1 / 1080.0f, .4f, .4f};
    UiPanel q;
    float box[4];
    ui_panel_drag(&w, 0, .1f, .05f, 0, &q, box);
    assert(fabsf(q.x - 202) < .01f && fabsf(q.y + 34) < .01f && q.sx == 1.2f && q.sy == 1 && fabsf(box[0] - .4f) < 1e-5f);
    ui_panel_drag(&w, 0, 0, 0, 0, &q, box);
    assert(!memcmp(&q, &w.at, sizeof q));
    for (int e = 1; e < 16; e++) {
        if ((e & 3) == 3 || (e & 12) == 12) continue;
        for (int keep = 0; keep < 2; keep++) {
            ui_panel_drag(&w, e, .05f, -.08f, keep, &q, box);
            // the edges not taken stay, and the box is where the new values put the old one
            if (!(e & UI_EDGE_L) ) assert(fabsf(box[0] - w.x0) < 1e-5f);
            if (e & UI_EDGE_L) assert(fabsf(box[2] - w.x1) < 1e-5f);
            if (!(e & UI_EDGE_T)) assert(fabsf(box[1] - w.y0) < 1e-5f);
            if (e & UI_EDGE_T) assert(fabsf(box[3] - w.y1) < 1e-5f);
            float ox = w.ox + (q.x - w.at.x) * w.ux, oy = w.oy + (q.y - w.at.y) * w.uy;
            assert(fabsf(ox + (w.x0 - w.ox) * q.sx / w.at.sx - box[0]) < 1e-5f);
            assert(fabsf(oy + (w.y1 - w.oy) * q.sy / w.at.sy - box[3]) < 1e-5f);
            if (keep) assert(fabsf(q.sx / w.at.sx - q.sy / w.at.sy) < 1e-5f);
        }
    }
    ui_panel_drag(&w, UI_EDGE_R, .05f, 0, 0, &q, box);
    assert(fabsf(q.sx - 1.5f) < 1e-5f && fabsf(box[2] - .55f) < 1e-5f);
    ui_panel_drag(&w, UI_EDGE_R | UI_EDGE_B, -9, -9, 0, &q, box);   // through itself: the smallest size, never mirrored
    assert(q.sx == UI_EDIT_SCALE_MIN && q.sy == UI_EDIT_SCALE_MIN && ui_panel_ok(&q));
    ui_panel_drag(&w, 0, 50, -50, 0, &q, box);                      // thrown off the picture: its middle stays on
    assert(fabsf((box[0] + box[2]) / 2 - 1) < 1e-4f && fabsf((box[1] + box[3]) / 2) < 1e-4f);
    static UiPreset s;
    UiPanel one = {"Pouch_00", "A", 1, 0, 1, 1}, two = {"Pouch_00", "B", 2, 0, 1, 1};
    assert(ui_preset_put(&s, &one) && ui_preset_put(&s, &two) && s.n == 2);
    one.x = 5;
    assert(ui_preset_put(&s, &one) && s.n == 2 && s.panel[0].x == 5);
    one.x = 0;
    assert(ui_preset_put(&s, &one) && s.n == 1 && !strcmp(s.panel[0].pane, "B") && ui_preset_put(&s, &one) && s.n == 1);
    puts("ui_layout: ok");
    return 0;
}
