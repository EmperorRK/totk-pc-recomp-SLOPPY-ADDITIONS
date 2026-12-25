// The Outfits page: what Link wears, or tries on in the inventory, goes out as a code (text) or as a card (a portrait
// that carries the same bytes in its bottom edge, outfit_code.c) and comes back in from the clipboard, a file or the
// outfits folder. A loaded outfit is tried on (armor_preview.c), put on or kept as an armor set (armor_sets.c).
//
// A card is taken like a clean screenshot without the HUD. In play the menu's camera frames Link from the front first
// (menu_cam_portrait); in the inventory the picture is cut round the Link who stands there.
#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#include "imgui.h"
#include "ui/menu.h"
#include "ui/menu_bg.h"
#include "ui/option_rows.h"
#include "ui/outfits_page.h"

extern "C" {
#include "armor_preview.h"
#include "armor_sets.h"
#include "armor_dye.h"
#include "card_clip.h"
#include "cfg.h"
#include "folder_pick.h"
#include "fs.h"
#include "gfx.h"
#include "host.h"
#include "inv_cam.h"
#include "menu_cam.h"
#include "outfit_card.h"
#include "outfit_code.h"
#include "platform/platform.h"
#include "screenshot.h"
#include "ui_text.h"
#include "vk.h"
}

static const char kDiscord[] = "https://discord.gg/SwQAXwrNHd";
enum { CARDS = 120, THUMB_W = 150, THUMB_H = 216, THUMB_COLS = 8, CARD_W = 800, FILE_CAP = 48 << 20 };

// ---- small things

static void cut_copy(char *out, size_t cap, const char *in) {   // never half a UTF-8 character
    size_t n = strlen(in);
    if (n >= cap) {
        n = cap - 1;
        while (n && ((unsigned char)in[n] & 0xc0) == 0x80) n--;
    }
    memcpy(out, in, n), out[n] = 0;
}

static std::string outfits_dir(void) {
    char exe[PLAT_PATH_MAX];
    if (plat_exe_path(exe, sizeof exe))
        if (char *cut = plat_last_sep(exe)) return *cut = 0, std::string(exe) + "/outfits";
    return "outfits";
}

static bool has_piece(const Outfit &o) { return o.actor[0][0] || o.actor[1][0] || o.actor[2][0]; }
static bool repeated(const Outfit &o, int p) {   // a costume can stand in more than one slot
    for (int q = 0; q < p; q++)
        if (!strcmp(o.actor[q], o.actor[p])) return true;
    return false;
}
// The piece's name, and whether this game has it. armor_piece reads the game's files at a piece's first use only
static bool piece(const char *actor, ArmorPiece *pc) { return armor_piece(actor, pc) != 0; }

static std::string outfit_title(const Outfit &o) {
    if (o.name[0]) return o.name;
    ArmorPiece pc;
    for (int p : {ARMOR_UPPER, ARMOR_HEAD, ARMOR_LOWER})
        if (o.actor[p][0]) return piece(o.actor[p], &pc), pc.name;
    return "";
}

static std::string piece_line(const Outfit &o, int p) {
    ArmorPiece pc;
    piece(o.actor[p], &pc);
    std::string s = pc.name;
    if (o.dyes && o.dye[p] > 0 && pc.dyeable) s += std::string("  ·  ") + menu_text((UiTextId)(UI_MENU_DYE_0 + o.dye[p]));
    return s;
}

static std::string looks_line(const Outfit &o) {
    static const UiTextId names[ARMOR_LOOKS] = {UI_MENU_ZGWC_SKIN, UI_MENU_ZGWC_HAIR, UI_MENU_ZGWC_EYES, UI_MENU_ZGWC_NAILS};
    std::string s;
    for (int k = 0; o.looks && k < ARMOR_LOOKS; k++)
        if (o.look[k] >= 0) s += (s.empty() ? "" : "  ·  ") + std::string(menu_text(names[k])) + " " + std::to_string(o.look[k] + 1);
    return s;
}

// ---- the outfit Link shows: pieces tried on in the inventory over what he wears. false before a save is loaded

static bool shown_outfit(Outfit *o) {
    static ArmorDyeState s;
    if (!armor_dye_state(&s)) return false;
    *o = {};
    memcpy(o->actor, s.actor, sizeof o->actor);
    memcpy(o->dye, s.dye, sizeof o->dye);
    armor_preview_look(o->actor, o->dye);
    o->dyes = cfg_bool("TOTK_OUTFIT_DYES");
    o->looks = s.zgw && cfg_bool("TOTK_OUTFIT_COLORS");
    for (int k = 0; k < ARMOR_LOOKS; k++) o->look[k] = s.most[k] ? s.look[k] : -1;
    o->zgw = s.zgw != 0;
    o->game = rt_game_version == 143 ? 143 : rt_game_version == 121 ? 121 : 0;
    o->day = (int)(plat_unix_time_ns() / 86400000000000ull);
    cut_copy(o->by, sizeof o->by, cfg_value("TOTK_OUTFIT_CREATOR"));
    return true;
}

static bool copy_code(const Outfit &o) {
    char text[OUTFIT_TEXT_MAX];
    return outfit_text(&o, text, sizeof text) && plat_clipboard_set(text);
}

void outfit_share_set(int set) {
    static ArmorState st;
    armor_sets_state(&st);
    if (set < 0 || set >= ARMOR_SETS || !st.sets[set].used) return;
    Outfit o = {};
    char title[ARMOR_TEXT];
    memcpy(o.actor, st.sets[set].set.actor, sizeof o.actor);
    armor_sets_title(&st, set, title, sizeof title);
    cut_copy(o.name, sizeof o.name, title);
    cut_copy(o.by, sizeof o.by, cfg_value("TOTK_OUTFIT_CREATOR"));
    o.game = rt_game_version == 143 ? 143 : rt_game_version == 121 ? 121 : 0;
    o.day = (int)(plat_unix_time_ns() / 86400000000000ull);
    menu_toast(copy_code(o) ? UI_MENU_OUTFIT_CODE_COPIED : UI_MENU_ACTION_FAILED, 2500);
}

// ---- pictures

static bool decode(const uint8_t *data, size_t n, std::vector<uint8_t> *px, int *w, int *h) {
    unsigned char *p = menu_image_load(data, n, w, h);
    if (!p) return false;
    px->assign(p, p + (size_t)*w * *h * 4);
    free(p);
    return true;
}

static bool read_picture(const std::string &path, std::vector<uint8_t> *px, int *w, int *h) {
    const int64_t size = plat_file_size(path.c_str());
    if (size <= 0 || size > FILE_CAP) return false;
    uint64_t n = 0;
    uint8_t *data = plat_file_read(path.c_str(), &n);
    if (!data) return false;
    const bool ok = decode(data, n, px, w, h);
    free(data);
    return ok;
}

// ---- the outfits folder: a thread reads the cards that are new to it, the page draws the last list it finished

struct Card {
    std::string file;
    int64_t size;
    Outfit o;
};
struct Shelf {
    std::vector<Card> cards;
    std::vector<uint8_t> thumbs;   // THUMB_COLS across, one per card
};
static PlatMutex shelf_lock = PLAT_MUTEX_INIT;
static Shelf shelf, fresh;                 // shelf: the presenting thread's; fresh: the reader's, under the lock
static bool reading, fresh_ready;          // under the lock
static bool thumbs_changed;

static int shelf_height(size_t n) { return (int)((n + THUMB_COLS - 1) / THUMB_COLS) * THUMB_H; }
static void thumb_row(const std::vector<uint8_t> &from, size_t i, int y, std::vector<uint8_t> &to, size_t j) {
    const size_t pitch = (size_t)THUMB_COLS * THUMB_W * 4;
    memcpy(&to[(j / THUMB_COLS * THUMB_H + y) * pitch + j % THUMB_COLS * THUMB_W * 4],
           &from[(i / THUMB_COLS * THUMB_H + y) * pitch + i % THUMB_COLS * THUMB_W * 4], THUMB_W * 4);
}

struct ReadJob { Shelf known; std::vector<Card> found; };
static void read_shelf(void *arg) {
    ReadJob *job = (ReadJob *)arg;
    const std::string dir = outfits_dir();
    Shelf out;
    out.thumbs.assign((size_t)THUMB_COLS * THUMB_W * 4 * shelf_height(job->found.size()), 0);
    for (Card &c : job->found) {
        const size_t slot = out.cards.size();
        const auto &have = job->known.cards;
        auto same = std::find_if(have.begin(), have.end(), [&](const Card &k) { return k.file == c.file && k.size == c.size; });
        if (same != have.end()) {
            c.o = same->o;
            for (int y = 0; y < THUMB_H; y++) thumb_row(job->known.thumbs, same - have.begin(), y, out.thumbs, slot);
        } else {
            std::vector<uint8_t> px;
            int w, h;
            if (!read_picture(dir + "/" + c.file, &px, &w, &h) || !outfit_from_picture(px.data(), w, h, &c.o)) memset(&c.o, 0, sizeof c.o);
            else if (unsigned char *small = menu_image_shrink(px.data(), w, h, THUMB_W, THUMB_H)) {
                for (int y = 0; y < THUMB_H; y++)
                    memcpy(&out.thumbs[((slot / THUMB_COLS * THUMB_H + y) * (size_t)THUMB_COLS + slot % THUMB_COLS) * THUMB_W * 4],
                           small + (size_t)y * THUMB_W * 4, THUMB_W * 4);
                free(small);
            }
        }
        out.cards.push_back(c);   // a picture without an outfit stays in the list, so it is read once only
    }
    plat_mutex_lock(&shelf_lock);
    fresh = std::move(out);
    fresh_ready = true, reading = false;
    plat_mutex_unlock(&shelf_lock);
    delete job;
}

static int add_file(const char *name, void *ctx) {
    ((std::vector<std::string> *)ctx)->push_back(name);
    return 1;
}

static void shelf_tick(bool now) {
    static uint64_t looked;
    plat_mutex_lock(&shelf_lock);
    const bool busy = reading;
    if (fresh_ready) shelf = std::move(fresh), fresh_ready = false, thumbs_changed = true;
    plat_mutex_unlock(&shelf_lock);
    if (busy || (!now && looked && plat_now_ns() - looked < 2000000000ull)) return;
    looked = plat_now_ns();
    const std::string dir = outfits_dir();
    std::vector<std::string> names;
    plat_file_list(dir.c_str(), ".png", add_file, &names);
    std::sort(names.begin(), names.end(), [](const std::string &a, const std::string &b) { return a > b; });   // the newest date first
    if (names.size() > CARDS) names.resize(CARDS);
    ReadJob *job = new ReadJob;
    bool same = names.size() == shelf.cards.size();
    for (size_t i = 0; i < names.size(); i++) {
        job->found.push_back({names[i], plat_file_size((dir + "/" + names[i]).c_str()), {}});
        same = same && shelf.cards[i].file == names[i] && shelf.cards[i].size == job->found[i].size;
    }
    if (same) return delete job;
    job->known = shelf;
    reading = true;   // no reader runs: nobody else looks
    if (!plat_thread_spawn(read_shelf, job, "outfit cards", 0)) reading = false, delete job;
}

// ---- taking a card

static struct {
    int step;                // 0 none, 1 the camera is on its way, 2 the picture was asked for
    uint64_t at;
    bool inventory;
    Outfit o;
} make;
static char name_typed[OUTFIT_NAME], note_typed[OUTFIT_NOTE];
static std::string pick_file;                // the chosen outfit's card, "" for one that came as text
static Outfit pick;
static bool picked, use_dyes = true, use_looks = true;
static UiTextId told = UI_TEXT_COUNT;        // the answer under the import rows
static bool told_bad;

static void tell(UiTextId id, bool bad = false) { told = id, told_bad = bad; }
static void choose(const Outfit &o, const std::string &file) {
    pick = o, pick_file = file, picked = true;
}

static bool card_start(void) {
    Outfit o;
    if (make.step || !shown_outfit(&o) || !has_piece(o)) return false;
    cut_copy(o.name, sizeof o.name, name_typed[0] ? name_typed : outfit_title(o).c_str());
    cut_copy(o.note, sizeof o.note, note_typed);
    make.o = o, make.inventory = inv_doll() != 0, make.at = plat_now_ns(), make.step = 1;
    if (!make.inventory) menu_cam_portrait(1);
    return true;
}

void outfits_tick(void) {
    if (make.step == 1) {
        if (!make.inventory && !menu_is_open()) {   // the camera follows the menu: closed on the way, there is no portrait
            make.step = 0;
            menu_cam_portrait(0);
        } else if (make.inventory || plat_now_ns() - make.at > 1300000000ull) {
            if (screenshot_card_request()) make.step = 2;
            else if (plat_now_ns() - make.at > 5000000000ull) outfit_card_saved(0, "");
        }
    }
}

int outfit_card_path(char *path, size_t cap) {
    const std::string dir = outfits_dir();
    plat_file_mkdir_p(dir.c_str());
    std::string word;   // of the name, what every file system and chat takes
    for (const char *p = make.o.name; *p && word.size() < 32; p++) {
        const bool plain = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9');
        if (plain) word += *p;
        else if (!word.empty() && word.back() != '-') word += '-';
    }
    while (!word.empty() && word.back() == '-') word.pop_back();
    struct tm tm;
    if (!plat_localtime((int64_t)(plat_unix_time_ns() / 1000000000ull), &tm)) plat_local_time(&tm);
    const int n = snprintf(path, cap, "%s/%04d-%02d-%02d_%02d.%02d.%02d_%s.png", dir.c_str(), tm.tm_year + 1900, tm.tm_mon + 1,
                           tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, word.empty() ? "outfit" : word.c_str());
    if (n > 0 && (size_t)n < cap) return 1;
    outfit_card_saved(0, "");
    return 0;
}

// 5:7 at the picture's full height, round Link: the middle in play, the right of the inventory's screen
int outfit_card_rect(int w, int h, int out[4]) {
    out[3] = h, out[2] = std::min(w, (int)lround(h * 5 / 7.0));
    const double mid = make.inventory ? w / 2.0 + (1445 - 960) * std::min(w / 1920.0, h / 1080.0) : w / 2.0;
    out[0] = std::max(0, std::min(w - out[2], (int)lround(mid - out[2] / 2.0))), out[1] = 0;
    return 1;
}

int outfit_card_write(const char *path, const uint8_t *rgba, int w, int h) {
    unsigned char *small = NULL;
    if (w > CARD_W) {   // a 4K card would be more than a chat takes: rt_write_png_try does not compress
        const int sh = (int)lround((double)h * CARD_W / w);
        if (!(small = menu_image_shrink(rgba, w, h, CARD_W, sh))) return 0;
        rgba = small, w = CARD_W, h = sh;
    }
    const int strip = outfit_strip_height(&make.o, w);
    int ok = 0;
    if (strip) {
        std::vector<uint8_t> card((size_t)w * (h + strip) * 4);
        memcpy(card.data(), rgba, (size_t)w * h * 4);
        Outfit back;
        ok = outfit_strip_draw(&make.o, card.data(), w, h + strip) && outfit_from_picture(card.data(), w, h + strip, &back) &&
             rt_write_png_try(path, card.data(), (uint32_t)w, (uint32_t)(h + strip));
    }
    free(small);
    return ok;
}

void outfit_card_saved(int ok, const char *path) {
    menu_cam_portrait(0);
    make.step = 0;
    if (ok) {
        const char *name = path;
        for (const char *p = path; *p; p++)
            if (*p == '/' || *p == '\\') name = p + 1;
        choose(make.o, name);
        rt_log("outfit card: %s", name);
        shelf_tick(true);
    } else {
        rt_log("outfit card: not written %s", path);
    }
    tell(ok ? UI_MENU_OUTFIT_CARD_MADE : UI_MENU_ACTION_FAILED, !ok);
    menu_toast(ok ? UI_MENU_OUTFIT_CARD_MADE : UI_SCREENSHOT_FAILED, 2500);
}

void outfit_card_draw(ImDrawList *dl, int width, int height) {
    float r[4] = {0, 0, 1, 1};
    if (!gfx_picture_rect(r) || r[2] <= 0 || r[3] <= 0) r[0] = r[1] = 0, r[2] = r[3] = 1;
    int cut[4];
    outfit_card_rect((int)(r[2] * width), (int)(r[3] * height), cut);
    const Outfit &o = make.o;
    const float x = r[0] * width + cut[0], y = r[1] * height, w = (float)cut[2], h = (float)cut[3], u = h / 1080;
    // The inventory writes about the piece under the cursor below Link: the caption starts above that
    const float top = y + h * (make.inventory ? 0.69f : 0.76f), fade = 60 * u, left = x + 40 * u, room = w - 80 * u;
    const ImU32 dark = IM_COL32(14, 24, 29, 255), gold = IM_COL32(253, 218, 136, 255), white = IM_COL32(242, 244, 230, 255),
                soft = IM_COL32(158, 182, 180, 255);
    dl->AddRectFilledMultiColor(ImVec2(x, top - fade), ImVec2(x + w, top), dark & 0xffffff, dark & 0xffffff, dark, dark);
    dl->AddRectFilled(ImVec2(x, top), ImVec2(x + w, y + h), dark);
    ImFont *font = ImGui::GetFont();
    float at = top - 14 * u;
    auto line = [&](const std::string &s, float px, ImU32 color, float indent = 0) {
        float size = px * u, wide = font->CalcTextSizeA(size, FLT_MAX, 0, s.c_str()).x;
        if (wide > room - indent) size *= (room - indent) / wide;
        dl->AddText(font, size, ImVec2(left + indent, at + (px * u - size) / 2), color, s.c_str());
        at += px * u * 1.2f;
    };
    line(o.name, 44, gold);
    if (o.by[0]) {
        char by[OUTFIT_BY + 64];
        snprintf(by, sizeof by, menu_text(UI_MENU_OUTFIT_BY), o.by);
        line(by, 25, soft);
    }
    at += 8 * u;
    static const ImU32 swatch[ARMOR_DYES] = {
        0, IM_COL32(56, 96, 190, 255), IM_COL32(190, 48, 44, 255), IM_COL32(222, 192, 62, 255), IM_COL32(232, 232, 226, 255),
        IM_COL32(40, 40, 44, 255), IM_COL32(124, 76, 164, 255), IM_COL32(70, 140, 70, 255), IM_COL32(120, 180, 220, 255),
        IM_COL32(40, 56, 110, 255), IM_COL32(216, 128, 52, 255), IM_COL32(226, 146, 170, 255), IM_COL32(170, 40, 110, 255),
        IM_COL32(238, 226, 150, 255), IM_COL32(120, 84, 56, 255), IM_COL32(140, 142, 146, 255)};
    for (int p = 0; p < ARMOR_PARTS; p++) {
        if (!o.actor[p][0] || repeated(o, p)) continue;
        ArmorPiece pc;
        piece(o.actor[p], &pc);
        const bool dyed = o.dyes && o.dye[p] > 0 && pc.dyeable;
        const ImVec2 dot(left + 9 * u, at + 16 * u);
        if (dyed) dl->AddCircleFilled(dot, 9 * u, swatch[o.dye[p]]);
        dl->AddCircle(dot, 9 * u, dyed ? white : soft, 0, 1.6f * u);
        line(piece_line(o, p), 27, white, 30 * u);
    }
    if (std::string s = looks_line(o); !s.empty()) line(s, 23, soft);
    if (o.note[0]) line(o.note, 23, soft);
}

// ---- getting an outfit

static bool take_text(const char *text) {
    Outfit o;
    if (!text || !outfit_from_text(text, strlen(text), &o)) return false;
    choose(o, "");
    tell(UI_MENU_OUTFIT_READ);
    return true;
}

// A card from elsewhere joins the outfits folder. keep: its file as it is, NULL for a picture from the clipboard
static bool take_picture(const std::vector<uint8_t> &px, int w, int h, const char *keep) {
    Outfit o;
    if (!outfit_from_picture(px.data(), w, h, &o)) return false;
    char path[PLAT_PATH_MAX];
    std::string file;
    const Outfit was = make.o;
    make.o = o;   // outfit_card_path names the file after it
    if (make.step == 0 && outfit_card_path(path, sizeof path)) {
        int ok = 0;
        uint64_t n = 0;
        uint8_t *data = keep ? plat_file_read(keep, &n) : NULL;
        if (data && n > 8 && !memcmp(data, "\x89PNG", 4)) ok = plat_file_write(path, data, n);
        else ok = rt_write_png_try(path, px.data(), (uint32_t)w, (uint32_t)h);
        free(data);
        if (ok) file = strrchr(path, '/') + 1;
    }
    make.o = was;
    choose(o, file);
    tell(UI_MENU_OUTFIT_READ);
    shelf_tick(true);
    return true;
}

static bool take_file(const std::string &path) {
    const int64_t size = plat_file_size(path.c_str());
    if (size > 0 && size < 65536) {   // a code saved as a text file
        uint64_t n = 0;
        uint8_t *data = plat_file_read(path.c_str(), &n);
        const bool ok = data && take_text(std::string((const char *)data, n).c_str());
        free(data);
        if (ok) return true;
    }
    std::vector<uint8_t> px;
    int w, h;
    if (!read_picture(path, &px, &w, &h)) return false;
    // one of the folder's own is only chosen
    const std::string dir = outfits_dir();
    const size_t cut = path.find_last_of("/\\");
    const std::string name = cut == std::string::npos ? path : path.substr(cut + 1);
    Outfit o;
    if (plat_file_size((dir + "/" + name).c_str()) == size && outfit_from_picture(px.data(), w, h, &o))
        return choose(o, name), tell(UI_MENU_OUTFIT_READ), true;
    return take_picture(px, w, h, path.c_str());
}

static void paste(void) {
    if (take_text(ImGui::GetClipboardText())) return;
    char path[PLAT_PATH_MAX];
    if (card_clip_file(path, sizeof path) && take_file(path)) return;
    int w, h;
    if (uint8_t *p = card_clip_picture(&w, &h)) {
        std::vector<uint8_t> px(p, p + (size_t)w * h * 4);
        free(p);
        if (take_picture(px, w, h, NULL)) return;
    }
    tell(UI_MENU_OUTFIT_NONE_FOUND, true);
}

static PlatMutex dialog_lock = PLAT_MUTEX_INIT;
static bool dialog_open, dialog_done;
static std::string dialog_path;
static void on_file(const char *path, void *) {
    plat_mutex_lock(&dialog_lock);
    dialog_path = path ? path : "", dialog_done = path != NULL, dialog_open = false;
    plat_mutex_unlock(&dialog_lock);
}

// ---- using one

static bool dyes_go(void) { return use_dyes && pick.dyes; }

static void try_on(void) {
    ArmorPick offer[ARMOR_PARTS];
    memset(offer, 0, sizeof offer);
    for (int p = 0; p < ARMOR_PARTS; p++) {
        ArmorPiece pc;
        offer[p].entry = -1, offer[p].dye = ARMOR_DYE_NONE;
        if (!pick.actor[p][0] || repeated(pick, p) || !piece(pick.actor[p], &pc)) continue;
        memcpy(offer[p].actor, pick.actor[p], ARMOR_ACTOR);
        if (dyes_go() && pc.dyeable) offer[p].dye = pick.dye[p] - 1, offer[p].fixed = 1;
    }
    armor_preview_offer(offer);
    tell(inv_doll() ? UI_MENU_OUTFIT_READ : UI_MENU_OUTFIT_TRY_READY);
}

static void wear(void) {
    int dye[ARMOR_PARTS], look[ARMOR_LOOKS];
    for (int p = 0; p < ARMOR_PARTS; p++) {
        ArmorPiece pc;
        dye[p] = dyes_go() && pick.actor[p][0] && piece(pick.actor[p], &pc) && pc.dyeable ? pick.dye[p] : -1;
    }
    for (int k = 0; k < ARMOR_LOOKS; k++) look[k] = use_looks && pick.looks ? pick.look[k] : -1;
    armor_sets_outfit(pick.actor, dye, look);
}

static void keep_as_set(void) {
    const int d = armor_sets_import(pick.actor, outfit_title(pick).c_str());
    if (d < 0) menu_toast(UI_MENU_ARMOR_FULL, 3000);
    else menu_toast_value(UI_MENU_ARMOR_SAVED, d + 1, 2500);
}

static std::string pick_path(void) { return outfits_dir() + "/" + pick_file; }

static void rows_picked(void) {
    if (!picked) return;
    static std::string head, lines[ARMOR_PARTS], facts;
    head = outfit_title(pick);
    opt_group_text(head.c_str());
    int owned[ARMOR_PARTS] = {0}, missing_files = 0;
    const int known = armor_sets_owned(pick.actor, owned);
    for (int p = 0; p < ARMOR_PARTS; p++) {
        if (!pick.actor[p][0] || repeated(pick, p)) continue;
        ArmorPiece pc;
        const bool here = piece(pick.actor[p], &pc);
        missing_files += !here;
        lines[p] = piece_line(pick, p);
        if (!here) lines[p] += std::string("  (") + menu_text(UI_MENU_OUTFIT_NOT_HERE) + ")";
        else if (known && !owned[p]) lines[p] += std::string("  (") + menu_text(UI_MENU_ARMOR_MISSING) + ")";
        opt_text_str(lines[p].c_str(), !here || (known && !owned[p]));
    }
    facts = looks_line(pick);
    if (pick.by[0]) {
        char by[OUTFIT_BY + 64];
        snprintf(by, sizeof by, menu_text(UI_MENU_OUTFIT_BY), pick.by);
        facts += (facts.empty() ? "" : "\n") + std::string(by);
    }
    if (pick.day) {
        struct tm tm;
        char day[32];
        if (plat_localtime((int64_t)pick.day * 86400 + 43200, &tm)) {
            snprintf(day, sizeof day, "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
            facts += (facts.empty() ? "" : pick.by[0] ? ", " : "\n") + std::string(day);
        }
    }
    if (pick.game) facts += pick.game == 143 ? "  ·  1.4.3" : "  ·  1.2.1";
    if (pick.zgw) facts += "  ·  ZGW";
    if (pick.note[0]) facts += std::string("\n") + pick.note;
    if (!facts.empty()) opt_text_str(facts.c_str());
    if (missing_files) opt_text(pick.zgw ? UI_MENU_OUTFIT_NEEDS_ZGW : UI_MENU_OUTFIT_NEEDS_MOD, true);

    static ArmorDyeState s;
    const bool loaded = armor_dye_state(&s) != 0, live = armor_sets_live() != 0;
    if (pick.dyes && opt_toggle_text("##outfit_use_dyes", menu_text(UI_MENU_OUTFIT_USE_DYES), menu_text(UI_MENU_OUTFIT_USE_DYES_DESC), use_dyes))
        use_dyes = !use_dyes;
    if (pick.looks && s.zgw &&
        opt_toggle_text("##outfit_use_colors", menu_text(UI_MENU_OUTFIT_USE_COLORS), menu_text(UI_MENU_OUTFIT_USE_COLORS_DESC), use_looks))
        use_looks = !use_looks;
    if (!cfg_bool("TOTK_INVENTORY_PLUS") || !cfg_bool("TOTK_ARMOR_PREVIEW")) opt_disable_next(UI_MENU_OUTFIT_NEEDS_TRY);
    if (opt_button("##outfit_try", UI_MENU_OUTFIT_TRY, UI_MENU_OUTFIT_TRY_DESC)) try_on();
    if (!loaded || !live) opt_disable_next(UI_MENU_OUTFIT_NEEDS_SAVE);
    if (opt_button("##outfit_wear", UI_MENU_OUTFIT_WEAR, UI_MENU_OUTFIT_WEAR_DESC)) wear();
    if (!cfg_bool("TOTK_INVENTORY_PLUS") || !cfg_bool("TOTK_ARMOR_SETS")) opt_disable_next(UI_MENU_OUTFIT_NEEDS_SETS);
    if (opt_button("##outfit_set", UI_MENU_OUTFIT_SET, UI_MENU_OUTFIT_SET_DESC)) keep_as_set();
    if (opt_button("##outfit_pick_code", UI_MENU_OUTFIT_CODE, UI_MENU_OUTFIT_PICK_CODE_DESC))
        tell(copy_code(pick) ? UI_MENU_OUTFIT_CODE_COPIED : UI_MENU_ACTION_FAILED);
    if (pick_file.empty()) return;
#ifdef _WIN32
    if (opt_button("##outfit_copy", UI_MENU_OUTFIT_COPY, UI_MENU_OUTFIT_COPY_DESC))
        tell(card_clip_put(pick_path().c_str()) ? UI_MENU_OUTFIT_COPIED : UI_MENU_ACTION_FAILED);
#endif
    if (opt_button("##outfit_discord", UI_MENU_OUTFIT_DISCORD, UI_MENU_OUTFIT_DISCORD_DESC)) {
        const bool put = card_clip_put(pick_path().c_str());
        if (!put) plat_open_folder(outfits_dir().c_str());   // to drag the card in from
        const bool ok = plat_open_url(kDiscord);
        tell(!ok ? UI_MENU_ACTION_FAILED : put ? UI_MENU_OUTFIT_COPIED : UI_MENU_OUTFIT_DRAG, !ok);
    }
    static uint64_t sure_until;
    static std::string sure_for;
    const bool sure = plat_now_ns() < sure_until && sure_for == pick_file;
    if (opt_button("##outfit_delete", UI_MENU_OUTFIT_DELETE, UI_MENU_OUTFIT_DELETE_DESC, sure ? menu_text(UI_MENU_LOOK_AGAIN) : "")) {
        sure_until = sure ? 0 : plat_now_ns() + 4000000000ull, sure_for = pick_file;
        if (sure) {
            plat_file_delete(pick_path().c_str());
            pick_file.clear();   // the outfit stays chosen until another is
            shelf_tick(true);
        }
    }
}

// ---- the page

static void cards_grid(float scale, const std::vector<int> &shown) {
    if (shown.empty() || !opt_area("##outfit_grid", menu_text(UI_MENU_GRP_OUTFIT_CARDS))) return;
    const MenuTarget *t = menu_target();
    const int th = shelf_height(shelf.cards.size());
    const VkDescriptorSet tex = t ? menu_texture(MENU_TEX_OUTFITS, t, shelf.thumbs.data(), THUMB_COLS * THUMB_W, th, thumbs_changed) : VK_NULL_HANDLE;
    thumbs_changed = false;
    if (!tex) return;
    const float in = 18 * scale, gap = 10 * scale, room = ImGui::GetContentRegionAvail().x - 2 * in;
    const int cols = std::max(2, (int)((room + gap) / (118 * scale + gap)));
    const float w = (room - gap * (cols - 1)) / cols, h = w * THUMB_H / THUMB_W;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 at(ImGui::GetCursorScreenPos().x + in, ImGui::GetCursorScreenPos().y);
    for (size_t n = 0; n < shown.size(); n++) {
        const int i = shown[n];
        const ImVec2 a(at.x + (n % cols) * (w + gap), at.y + (n / cols) * (h + gap)), b(a.x + w, a.y + h);
        ImGui::PushID((int)n);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);   // the list above is the controller's way in
        const bool hit = ImGui::InvisibleButton("##card", ImVec2(w, h));
        ImGui::PopItemFlag();
        const bool over = ImGui::IsItemHovered();
        static std::string title;
        title = outfit_title(shelf.cards[i].o);
        opt_custom_item("##outfit_grid", title.c_str(), menu_text(UI_MENU_OUTFIT_CARD_DESC));
        ImGui::PopID();
        const float u0 = (float)(i % THUMB_COLS) / THUMB_COLS, v0 = (float)(i / THUMB_COLS * THUMB_H) / th;
        dl->AddImage((ImTextureID)tex, a, b, ImVec2(u0, v0), ImVec2(u0 + 1.f / THUMB_COLS, v0 + (float)THUMB_H / th));
        const bool on = picked && pick_file == shelf.cards[i].file;
        if (on || over) dl->AddRect(a, b, on ? IM_COL32(253, 218, 136, 255) : IM_COL32(255, 255, 255, 170), 3 * scale, 0, (on ? 3 : 2) * scale);
        if (hit) choose(shelf.cards[i].o, shelf.cards[i].file);
    }
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, at.y + ((shown.size() + cols - 1) / cols) * (h + gap)));
    ImGui::Dummy(ImVec2(1, 1));
}

void tab_outfits(float scale) {
    opt_begin("##outfits", scale);
    if (!opt_capturing()) {
        shelf_tick(false);
        // the inventory is read again when the page comes back into view (pieces sold or found meanwhile)
        static uint64_t looked;
        const uint64_t t = plat_now_ns();
        if (t - looked > 2000000000ull) armor_sets_refresh();
        looked = t;
    }
    static Outfit now;
    const bool loaded = shown_outfit(&now), any = loaded && has_piece(now);

    opt_group(UI_MENU_GRP_OUTFIT_SHARE);
    static std::string lines[ARMOR_PARTS], title;
    if (!cfg_bool("TOTK_INVENTORY_PLUS")) opt_text(UI_MENU_OUTFIT_NEEDS_PLUS, true);
    else if (!loaded) opt_text(UI_MENU_OUTFIT_NEEDS_SAVE);
    else if (!any) opt_text(UI_MENU_DYE_NOTHING);
    for (int p = 0; any && p < ARMOR_PARTS; p++)
        if (now.actor[p][0] && !repeated(now, p)) opt_text_str((lines[p] = piece_line(now, p)).c_str());
    if (any) title = outfit_title(now);
    char typed[OUTFIT_NOTE];
    if (opt_typed_row("##outfit_name", UI_MENU_OUTFIT_NAME, UI_MENU_OUTFIT_NAME_DESC, name_typed[0] ? name_typed : title.c_str(), " .-'",
                      typed, sizeof name_typed)) snprintf(name_typed, sizeof name_typed, "%s", typed);
    if (opt_typed_row("##outfit_creator", UI_MENU_OUTFIT_CREATOR, UI_MENU_OUTFIT_CREATOR_DESC, cfg_value("TOTK_OUTFIT_CREATOR"), " .-'",
                      typed, OUTFIT_BY)) cfg_set("TOTK_OUTFIT_CREATOR", typed), opt_save_soon();
    if (opt_typed_row("##outfit_note", UI_MENU_OUTFIT_NOTE, UI_MENU_OUTFIT_NOTE_DESC, note_typed, " .-'", typed, sizeof note_typed))
        snprintf(note_typed, sizeof note_typed, "%s", typed);
    opt_toggle("TOTK_OUTFIT_DYES", UI_MENU_OUTFIT_DYES, UI_MENU_OUTFIT_DYES_DESC);
    if (now.zgw || opt_capturing()) opt_toggle("TOTK_OUTFIT_COLORS", UI_MENU_OUTFIT_COLORS, UI_MENU_OUTFIT_COLORS_DESC);
    if (!any) opt_disable_next(UI_MENU_OUTFIT_NEEDS_SAVE);
    if (opt_button("##outfit_make", UI_MENU_OUTFIT_MAKE, UI_MENU_OUTFIT_MAKE_DESC)) card_start();
    if (!any) opt_disable_next(UI_MENU_OUTFIT_NEEDS_SAVE);
    if (opt_button("##outfit_code", UI_MENU_OUTFIT_CODE, UI_MENU_OUTFIT_CODE_DESC)) {
        Outfit o = now;
        cut_copy(o.name, sizeof o.name, name_typed[0] ? name_typed : title.c_str());
        cut_copy(o.note, sizeof o.note, note_typed);
        tell(copy_code(o) ? UI_MENU_OUTFIT_CODE_COPIED : UI_MENU_ACTION_FAILED);
    }

    opt_group(UI_MENU_GRP_OUTFIT_GET);
    if (opt_button("##outfit_paste", UI_MENU_OUTFIT_PASTE, UI_MENU_OUTFIT_PASTE_DESC)) paste();
    if (opt_button("##outfit_file", UI_MENU_OUTFIT_FILE, UI_MENU_OUTFIT_FILE_DESC)) {
        plat_mutex_lock(&dialog_lock);
        const bool ask = !dialog_open;
        dialog_open = true;
        plat_mutex_unlock(&dialog_lock);
        if (ask) file_pick(outfits_dir().c_str(), menu_text(UI_MENU_GRP_OUTFIT_CARDS), "png;jpg;jpeg;txt", on_file, NULL);
    }
    std::string chosen;
    plat_mutex_lock(&dialog_lock);
    if (dialog_done) chosen = dialog_path, dialog_done = false;
    plat_mutex_unlock(&dialog_lock);
    if (!chosen.empty() && !take_file(chosen)) tell(UI_MENU_OUTFIT_NONE_FOUND, true);
    if (opt_button("##outfit_folder", UI_MENU_OUTFIT_FOLDER, UI_MENU_OUTFIT_FOLDER_DESC)) {
        plat_file_mkdir_p(outfits_dir().c_str());
        if (!plat_open_folder(outfits_dir().c_str())) tell(UI_MENU_ACTION_FAILED, true);
    }
    if (told != UI_TEXT_COUNT) opt_text(told, told_bad);
    rows_picked();

    opt_group(UI_MENU_GRP_OUTFIT_CARDS);
    std::vector<int> shown;
    static std::vector<std::string> titles;
    std::vector<const char *> names;
    titles.clear();
    int cur = 0;
    for (size_t i = 0; i < shelf.cards.size(); i++) {
        if (!has_piece(shelf.cards[i].o)) continue;
        if (picked && pick_file == shelf.cards[i].file) cur = (int)shown.size();
        shown.push_back((int)i);
        titles.push_back(outfit_title(shelf.cards[i].o) + (shelf.cards[i].o.by[0] ? std::string("  ·  ") + shelf.cards[i].o.by : ""));
    }
    for (const std::string &s : titles) names.push_back(s.c_str());
    if (shown.empty()) opt_text(UI_MENU_OUTFIT_NO_CARDS);
    else {
        const int was = cur;
        if (opt_pick_text("##outfit_card", menu_text(UI_MENU_OUTFIT_CARD), names.data(), (int)names.size(), &cur, menu_text(UI_MENU_OUTFIT_CARD_DESC)) ||
            cur != was) choose(shelf.cards[shown[cur]].o, shelf.cards[shown[cur]].file);
    }
    cards_grid(scale, shown);
    opt_end();
}

// card, code, paste, load:<file>, name:<text>, try, wear, set, dyes:<0|1>, colors:<0|1>, copy; what: the shown outfit and the
// chosen one in the log
void outfits_test(const char *what) {
    const char *arg = strchr(what, ':');
    auto is = [&](const char *w) { return !strncmp(what, w, strlen(w)) && (!what[strlen(w)] || what[strlen(w)] == ':'); };
    char text[OUTFIT_TEXT_MAX] = "";
    Outfit o;
    if (is("card")) rt_log("outfits: test: card %s", card_start() ? "started" : "refused");
    else if (is("code")) rt_log("outfits: test: code %s", shown_outfit(&o) && outfit_text(&o, text, sizeof text) ? text : "none");
    else if (is("paste")) paste();
    else if (is("load") && arg) rt_log("outfits: test: %s", take_file(arg[1] == '/' || strchr(arg + 1, ':') ? arg + 1 : outfits_dir() + "/" + (arg + 1)) ? "read" : "nothing in it");
    else if (is("text") && arg) rt_log("outfits: test: %s", take_text(arg + 1) ? "read" : "no code");
    else if (is("name") && arg) snprintf(name_typed, sizeof name_typed, "%s", arg + 1);
    else if (is("note") && arg) snprintf(note_typed, sizeof note_typed, "%s", arg + 1);
    else if (is("try")) try_on();
    else if (is("wear")) wear();
    else if (is("set")) keep_as_set();
    else if (is("dyes") && arg) use_dyes = arg[1] == '1';
    else if (is("colors") && arg) use_looks = arg[1] == '1';
    else if (is("focus") && arg) opt_focus_key(arg + 1);
    else if (is("copy")) rt_log("outfits: test: copy %d", card_clip_put(pick_path().c_str()));
    else if (is("what")) {
        if (shown_outfit(&o))
            rt_log("outfits: shown %s %d, %s %d, %s %d; colors %d %d %d %d", o.actor[0], o.dye[0], o.actor[1], o.dye[1], o.actor[2],
                   o.dye[2], o.look[0], o.look[1], o.look[2], o.look[3]);
        int own[ARMOR_PARTS] = {0};
        const int known = armor_sets_owned(pick.actor, own);
        rt_log("outfits: chosen '%s' by '%s' file '%s': %s %s %s, owned %d: %d %d %d", pick.name, pick.by, pick_file.c_str(), pick.actor[0],
               pick.actor[1], pick.actor[2], known, own[0], own[1], own[2]);
    }
}
