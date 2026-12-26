// The settings menu's colour picker (ui/color_picker.h). It works in OKLCh (ui/oklch.h): changing the hue keeps the
// brightness. Vividness is the share of the strongest colour the screen can show at that lightness and hue, so every
// setting is a real colour.
#include "ui/color_picker.h"

#include <math.h>

#include "imgui.h"
#include "imgui_internal.h"   // PushItemFlag
#include "ui/oklch.h"
#include "ui/option_rows.h"

static uint32_t color(float l, float v, float h) {
    Oklch c = {l / 100, oklch_max_chroma(l / 100, h) * v / 100, h};
    return oklch_to_rgb(c);
}

static ImU32 paint(uint32_t c) { return IM_COL32(c >> 16 & 255, c >> 8 & 255, c & 255, 255); }

bool color_picker(ColorPicker *p, const ColorPickerRows &t, uint32_t *rgb, float scale) {
    const int COLS = ColorPicker::COLS, ROWS = ColorPicker::ROWS;
    if (!p->set || *rgb != p->shown) {
        Oklch v = oklch_from_rgb(*rgb);
        float most = oklch_max_chroma(v.l, v.h);
        p->light = v.l * 100;
        p->vivid = most > 0.001f ? fminf(100, v.c / most * 100) : 0;
        if (v.c > 0) p->hue = v.h;
        p->shown = *rgb, p->set = true;
    }
    bool changed = false;
    if (opt_area(t.field, t.field_label)) {
        float field_v = p->vivid < 20 ? 20 : p->vivid;   // a grey field would hide the hues
        if (!p->drawn || p->field_vivid != field_v) {
            p->drawn = true, p->field_vivid = field_v;
            for (int y = 0; y <= ROWS; y++)
                for (int x = 0; x <= COLS; x++)
                    p->field[y][x] = paint(color(100 - (100 - t.dark) * y / ROWS, field_v, 360.f * x / COLS));
        }
        const float in = 18 * scale;   // as far in as the rows' names
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + in);
        ImVec2 size(ImGui::GetContentRegionAvail().x - in, 120 * scale), at = ImGui::GetCursorScreenPos();
        if (size.x < 1) size.x = 1;
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);   // the rows below are the controller's way in
        ImGui::InvisibleButton(t.field, size);
        ImGui::PopItemFlag();
        opt_custom_item(t.field, t.field_label, t.field_desc);
        if (ImGui::IsItemActive()) {
            ImVec2 m = ImGui::GetIO().MousePos;
            float x = (m.x - at.x) / size.x, y = (m.y - at.y) / size.y;
            x = x < 0 ? 0 : x > 1 ? 1 : x, y = y < 0 ? 0 : y > 1 ? 1 : y;
            p->hue = 360 * x, p->light = 100 - (100 - t.dark) * y;
            if (p->vivid < 20) p->vivid = 20;
            changed = true;
        }
        ImDrawList *dl = ImGui::GetWindowDrawList();
        for (int y = 0; y < ROWS; y++)
            for (int x = 0; x < COLS; x++)
                dl->AddRectFilledMultiColor(ImVec2(at.x + size.x * x / COLS, at.y + size.y * y / ROWS),
                                            ImVec2(at.x + size.x * (x + 1) / COLS, at.y + size.y * (y + 1) / ROWS),
                                            p->field[y][x], p->field[y][x + 1], p->field[y + 1][x + 1], p->field[y + 1][x]);
        float down = (100 - p->light) / (100 - t.dark);
        ImVec2 dot(at.x + size.x * p->hue / 360, at.y + size.y * (down > 1 ? 1 : down));
        const ImU32 now = paint(changed ? color(p->light, p->vivid, p->hue) : p->shown);
        dl->AddCircleFilled(dot, 7 * scale, now);
        dl->AddCircle(dot, 7 * scale, IM_COL32(0, 0, 0, 255), 0, 3 * scale);
        dl->AddCircle(dot, 7 * scale, IM_COL32_WHITE, 0, 1.5f * scale);
        ImGui::Dummy(ImVec2(0, 6 * scale));
        if (t.sample) {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + in);
            ImVec2 c = ImGui::GetCursorScreenPos(), text = ImGui::CalcTextSize(t.sample);
            ImVec2 box(text.x + 20 * scale, text.y + 10 * scale);
            dl->AddRectFilled(c, ImVec2(c.x + box.x, c.y + box.y), IM_COL32(12, 14, 18, 255), 4 * scale);
            dl->AddText(ImVec2(c.x + 10 * scale, c.y + 5 * scale), now, t.sample);
            ImGui::Dummy(ImVec2(box.x, box.y + 6 * scale));
        }
    }
    changed |= opt_slider_text(t.light, t.light_label, &p->light, t.def_light, t.dark, 100, t.light_desc, 1, "%.0f %%");
    changed |= opt_slider_text(t.vivid, t.vivid_label, &p->vivid, t.def_vivid, 0, 100, t.vivid_desc, 1, "%.0f %%");
    changed |= opt_slider_text(t.hue, t.hue_label, &p->hue, t.def_hue, 0, 360, t.hue_desc, 1, "%.0f\xC2\xB0");
    if (!changed) return false;
    uint32_t next = color(p->light, p->vivid, p->hue);
    if (next == p->shown) return false;
    *rgb = p->shown = next;
    return true;
}
