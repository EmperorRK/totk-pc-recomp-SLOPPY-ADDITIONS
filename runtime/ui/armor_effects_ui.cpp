// The effects the game's inventory leaves out, drawn over it in its own style: the other icons of a piece in the armour
// grid, under the one the game draws, and the rows of the list beside Link that the game has no place, icon or text for.
// runtime/armor_effects.c says what and where; the icons are the game's own.
#include "ui/armor_effects_ui.h"

#include <math.h>
#include <string.h>

#include <algorithm>
#include <vector>

#include "imgui.h"
#include "ui/menu_bg.h"

extern "C" {
#include "armor_effects.h"
#include "gfx.h"
#include "ui_text.h"
}

// One tile per effect in its colours, over a soft dark copy of itself as the game's icons have
enum { COLS = 9, ROWS = 8, TILE = ARMOR_SIGN };
static std::vector<unsigned char> g_atlas;
static int g_side;

static bool atlas_make() {
    int side;
    const uint8_t *px = armor_effect_icons(&side);
    if (!px) return false;
    g_side = side;
    g_atlas.assign((size_t)COLS * TILE * ROWS * TILE * 4, 0);
    const int blur = std::max(1, side / 36);
    for (int id = 0; id < ARMOR_EFFECT_COUNT; id++) {
        uint32_t dark, light;
        const int icon = armor_effect_icon(id, &dark, &light);
        if (icon < 0) continue;
        const uint8_t *from = px + (size_t)icon * TILE * TILE * 4;
        unsigned char *to = g_atlas.data() + ((size_t)(id / COLS) * TILE * COLS * TILE + (size_t)(id % COLS) * TILE) * 4;
        auto cover = [&](int x, int y) { return x < 0 || y < 0 || x >= TILE || y >= TILE ? 0 : (int)from[(y * TILE + x) * 4 + 3]; };
        for (int y = 0; y < TILE; y++)
            for (int x = 0; x < TILE; x++) {
                const uint8_t *s = from + (y * TILE + x) * 4;
                unsigned char *d = to + (y * COLS * TILE + x) * 4;
                int shade = 0;
                for (int j = -blur; j <= blur; j++)
                    for (int i = -blur; i <= blur; i++) shade = std::max(shade, cover(x + i, y + j));
                const float a = s[3] / 255.f, back = shade / 255.f * .55f, all = a + back * (1 - a);
                for (int k = 0; k < 3; k++) {
                    const float lo = (float)(dark >> (16 - 8 * k) & 255), hi = (float)(light >> (16 - 8 * k) & 255);
                    d[k] = all > 0 ? (unsigned char)((lo + (hi - lo) * s[k] / 255.f) * a / all + .5f) : 0;
                }
                d[3] = (unsigned char)(all * 255 + .5f);
            }
    }
    return true;
}

void armor_effects_draw(const MenuTarget *t) {
    if (!armor_effects_live()) return;
    static ArmorEffectView v;
    armor_effects_view(&v);
    if (g_atlas.empty() && !atlas_make()) return;
    const VkDescriptorSet tex = menu_texture(MENU_TEX_EFFECTS, t, g_atlas.data(), COLS * TILE, ROWS * TILE, false);
    float r[4] = {0, 0, 1, 1};
    if (!gfx_picture_rect(r) || r[2] <= 0 || r[3] <= 0) r[0] = r[1] = 0, r[2] = r[3] = 1;
    const float pw = r[2] * t->width, ph = r[3] * t->height, x0 = r[0] * t->width, y0 = r[1] * t->height;
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    // size: of the icon's picture in pixels; its tile has a clear edge around it
    auto icon = [&](int id, float cx, float cy, float size, float alpha) {
        uint32_t dark, light;
        if (!tex || armor_effect_icon(id, &dark, &light) < 0) return false;
        const float half = size * .5f * TILE / g_side, u = (float)(id % COLS), w = (float)(id / COLS);
        dl->AddImage((ImTextureID)tex, ImVec2(cx - half, cy - half), ImVec2(cx + half, cy + half),
                     ImVec2((u * TILE + .5f) / (COLS * TILE), (w * TILE + .5f) / (ROWS * TILE)),
                     ImVec2((u * TILE + TILE - .5f) / (COLS * TILE), (w * TILE + TILE - .5f) / (ROWS * TILE)),
                     IM_COL32(255, 255, 255, (int)(255 * alpha)));
        return true;
    };

    if (v.cells && v.cell_alpha > 0) {
        auto hidden = [&](float ix, float iy, float rx, float ry) {
            for (int h = 0; h < v.hides; h++) {
                const float *b = v.hide[h];
                if (ix + rx > b[0] && ix - rx < b[2] && iy + ry > b[1] && iy - ry < b[3]) return true;
            }
            return false;
        };
        dl->PushClipRect(ImVec2(x0 + v.clip[0] * pw, y0 + v.clip[1] * ph), ImVec2(x0 + v.clip[2] * pw, y0 + v.clip[3] * ph), true);
        for (int i = 0; i < v.cells; i++) {
            const ArmorEffectCell &c = v.cell[i];
            const float a = c.alpha * v.cell_alpha;
            if (a <= 0) continue;
            // The game's icon is in the cell's upper left corner. The others go down from there, then along the top
            // edge; the number is in the lower right corner.
            static const float place[][2] = {{-48, 48}, {-48, 14}, {-48, -20}, {-48, -54}, {-14, 48}, {20, 48}, {54, 48}};
            int at = c.shown;
            for (int k = c.shown; k < c.n && at < (int)IM_ARRAYSIZE(place); k++) {
                uint32_t dark, light;
                if (armor_effect_icon(c.effect[k], &dark, &light) < 0) continue;
                const float ix = c.x + place[at][0] * c.ux, iy = c.y - place[at][1] * c.uy;
                at++;
                if (hidden(ix, iy, 28 * c.ux, 28 * c.uy)) continue;
                icon(c.effect[k], x0 + ix * pw, y0 + iy * ph, 62 * c.uy * ph, a);
            }
        }
        dl->PopClipRect();
    }

    if (!v.rows || v.row_alpha <= 0) return;
    const float ux = v.ux * pw, uy = v.uy * ph;
    // four rows take the room there is; more stand closer together
    const int all = v.above + v.rows;
    const float step = all <= 4 ? 84.f : std::min(84.f, 306.f / (all - 1)), k = std::min(1.f, step / 66);
    const float box = 30 * k;
    ImFont *font = ImGui::GetFont();
    const int a = (int)(255 * v.row_alpha);
    for (int i = 0; i < v.rows; i++) {
        const ArmorEffectRow &row = v.row[i];
        const float cx = x0 + v.x * pw, cy = y0 + v.y * ph + (v.above + i) * step * uy;
        dl->AddRectFilled(ImVec2(cx - box * ux, cy - box * uy), ImVec2(cx + box * ux, cy + box * uy), IM_COL32(16, 24, 28, a * 200 / 255), 3 * k * uy);
        icon(row.effect, cx, cy - 2 * k * uy, 74 * k * uy, v.row_alpha);
        for (int b = 0; b < 3 && row.level; b++) {   // the level, as the game's three bars
            const float bx = cx + (17 * (b - 1) - 7) * k * ux, by = cy + 22 * k * uy;
            dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + 14 * k * ux, by + 4 * k * uy),
                              b < row.level ? IM_COL32(104, 190, 255, a) : IM_COL32(70, 84, 92, a));
        }
        char text[96];
        const char *str = armor_effect_text(row.effect, text, sizeof text);
        const float size = std::max(30 * k, 21.f) * uy, tx = cx + 41 * ux, ty = cy - size * .5f;
        for (int o = 0; o < 4; o++)
            dl->AddText(font, size, ImVec2(tx + (o & 1 ? 1.5f : -1.5f) * uy, ty + (o & 2 ? 1.5f : -1.5f) * uy), IM_COL32(0, 0, 0, a * 110 / 255), str);
        dl->AddText(font, size, ImVec2(tx, ty), row.set_bonus ? IM_COL32(255, 230, 60, a) : IM_COL32(255, 255, 240, a), str);
    }
}
