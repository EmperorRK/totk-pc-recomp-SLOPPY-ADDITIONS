// The toast (menu_toast.h). Any thread may set one; the newest replaces the one before.
#include "ui/menu_toast.h"

#include <float.h>
#include <stdio.h>

#include <algorithm>
#include <atomic>

#include "imgui.h"

extern "C" {
#include "platform/platform.h"
#include "ui_text.h"
}

namespace {

struct Toast {
    int text = -1;   // a UiTextId
    enum { AS_IT_IS, WITH_NUMBER, WITH_NAME } filled = AS_IT_IS;   // what its text has a place for
    double number = 0;
    char name[128] = "";
};

PlatMutex lock = PLAT_MUTEX_INIT;
Toast shown;                       // under lock
std::atomic<uint64_t> gone_at;     // when it has faded out, on plat_now_ns's clock; set under lock, read without for toast_live

constexpr uint64_t MS = 1000000;
constexpr double FADE_MS = 500;

void show(const Toast &t, int ms) {
    plat_mutex_lock(&lock);
    shown = t;
    gone_at = t.text < 0 ? 0 : plat_now_ns() + (uint64_t)std::max(ms, 1) * MS;
    plat_mutex_unlock(&lock);
}

}   // namespace

extern "C" void menu_toast(int text, int ms) {
    Toast t;
    t.text = text;
    show(t, ms);
}
extern "C" void menu_toast_value(int text, double value, int ms) {
    Toast t;
    t.text = text, t.filled = Toast::WITH_NUMBER, t.number = value;
    show(t, ms);
}
extern "C" void menu_toast_name(int text, const char *name, int ms) {
    Toast t;
    t.text = text, t.filled = Toast::WITH_NAME;
    snprintf(t.name, sizeof t.name, "%s", name);
    show(t, ms);
}

bool toast_live(void) { return plat_now_ns() < gone_at.load(std::memory_order_acquire); }

// Between the hearts and the corner of the game's own display, on a dark plate that fades with the text.
void toast_draw(const MenuTarget *t, float scale) {
    plat_mutex_lock(&lock);
    const Toast toast = shown;
    const uint64_t end = gone_at, now = plat_now_ns();
    plat_mutex_unlock(&lock);
    if (now >= end || toast.text < 0 || toast.text >= UI_TEXT_COUNT) return;

    char line[256];
    const char *text = ui_text((UiTextId)toast.text);
    if (toast.filled != Toast::AS_IT_IS) {
        if (toast.filled == Toast::WITH_NAME) snprintf(line, sizeof line, text, toast.name);
        else snprintf(line, sizeof line, text, toast.number);
        text = line;
    }

    const float strength = (float)std::min(1.0, (double)(end - now) / (double)MS / FADE_MS);
    const auto faded = [&](int alpha) { return (int)((float)alpha * strength); };
    ImFont *const font = ImGui::GetFont();
    const float letters = 1.25f * ImGui::GetFontSize(), border = 10 * scale;
    const ImVec2 size = font->CalcTextSizeA(letters, FLT_MAX, 0, text);
    const ImVec2 plate(((float)t->width - size.x) / 2 - border, 48 * scale);
    ImDrawList *const over_everything = ImGui::GetForegroundDrawList();
    over_everything->AddRectFilled(plate, ImVec2(plate.x + size.x + 2 * border, plate.y + size.y + 2 * border),
                                   IM_COL32(0, 0, 0, faded(160)), 6 * scale);
    const ImVec2 at(plate.x + border, plate.y + border);
    over_everything->AddText(font, letters, at, IM_COL32(255, 255, 255, faded(240)), text);
}
