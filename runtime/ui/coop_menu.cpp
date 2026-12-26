// The rows of the menu's Online tab: the room, voice, this player's name, colour and character, the others, trades and the
// connection. Which page each stands on is ui/menu_dock.inc's to say. What co-op draws over the game is ui/coop_overlay.cpp.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imgui.h"
#include "ui/color_picker.h"
#include "ui/menu.h"
#include "ui/option_rows.h"

extern "C" {
#include "cfg.h"
#include "coop_chat.h"
#include "coop_player.h"
#include "coop_core.h"
#include "menu_palette.h"
#include "ui_text.h"
}

// Who this player is drawn as, in this game and the others' (char_model.c, tools/coop/characters.py).
static void character_row(void) {
    enum { CHARACTERS = 9 };
    static const char *const value[CHARACTERS] = {"link", "zelda", "zelda_dress", "riju", "tulin", "purah", "teba", "yona", "mineru"};
    const char *shown[CHARACTERS] = {"Link", "Zelda", "", "Riju", "Tulin", "Purah", "Teba", "Yona", "Mineru"};
    shown[2] = menu_text(UI_MENU_COOP_CHARACTER_DRESS);
    opt_choice_list("TOTK_COOP_CHARACTER", UI_MENU_COOP_CHARACTER, value, shown, CHARACTERS, UI_MENU_COOP_CHARACTER_DESC);
}

static void voice_devices(int recording, const char *key, UiTextId label, UiTextId desc) {
    static char list[2][24][256];
    static int count[2];
    static double refresh[2];
    if (!refresh[recording] || ImGui::GetTime() >= refresh[recording]) {
        count[recording] = coop_devices(recording, list[recording], 24);
        refresh[recording] = ImGui::GetTime() + 1;
    }
    const char *values[26] = {""}, *names[26] = {menu_text(UI_MENU_AUDIO_DEVICE_DEFAULT)};
    const char *value = cfg_value(key);
    bool missing = value && *value;
    int n = 1;
    for (int i = 0; i < count[recording]; i++) {
        values[n] = names[n] = list[recording][i];
        if (missing && !strcmp(value, values[n])) missing = false;
        n++;
    }
    if (missing) { values[n] = names[n] = value; n++; }
    opt_choice_list(key, label, values, names, n, desc, -1, missing ? "Disconnected" : nullptr);
}

static void set_name_color(uint32_t rgb) {
    char hex[16];
    snprintf(hex, sizeof hex, "%06X", rgb);
    cfg_set("TOTK_COOP_NAME_COLOR", hex);
    opt_save_soon();
}

// The name colour picker, with the name as the others see it, on the dark label it is drawn on.
static void name_color_picker(const char *name, uint32_t rgb, float scale) {
    static ColorPicker picker;
    const ColorPickerRows rows = {
        "##name_field", "##name_light", "##name_vivid", "##name_hue",
        "Name color field", "Click or drag to choose a color. Left to right changes the hue, up and down the lightness.",
        "Name lightness", "How bright the name is. The hue and vividness stay the same.",
        "Name vividness", "From grey to the strongest color the screen can show at this lightness and hue.",
        "Name hue", "Around the color wheel: 30 red, 110 yellow, 145 green, 200 cyan, 265 blue, 330 pink. The brightness stays the same.",
        80, 70, 200,
        45,   // darker names are hard to read on their dark label (the hex row still takes them)
        name};
    if (color_picker(&picker, rows, &rgb, scale)) set_name_color(rgb);
}

// What a connection problem usually means, for the player reading it.
static const char *net_advice(const CoopNet &v) {
    if (v.stalled) return "No reply for 3 seconds: the connection may be about to drop, or that game is loading.";
    if (v.slow >= 2) return "Short freezes in the last minute. Wi-Fi, a busy connection or a stuttering game can cause this.";
    if (v.rtt >= 150) return "Every action arrives late. Distance to the host, a VPN or a busy upload can cause this.";
    if (v.jitter >= 40) return "The delay keeps changing. A cable instead of Wi-Fi often helps.";
    return "";
}

static void net_line(const CoopNet &v, int mine) {
    char line[200];
    if (!v.known) snprintf(line, sizeof line, "Ping not known (older build, or still measuring)");
    else if (v.host) snprintf(line, sizeof line, "Hosting the room");
    else {
        const char *problem = coop_netstat_problem(&v);
        int n = snprintf(line, sizeof line, "%s  |  %d ms to the room  |  %d ms jitter  |  %d slow replies in the last minute",
                         *problem ? problem : "Good", v.rtt, v.jitter, v.slow);
        // everything between two players passes through the room
        if (mine >= 0 && n > 0 && n < (int)sizeof line) snprintf(line + n, sizeof line - n, "  |  about %d ms to you", v.rtt + mine);
    }
    bool warn = coop_netstat_grade(&v) >= COOP_NET_FAIR;
    opt_text_str(line, warn);
    if (warn) opt_text_str(net_advice(v), true);
}

// The last replies to this game's pings by the other end of link id: the room for a guest, a guest for the host.
static void reply_graph(int id, float scale) {
    char key[24];
    float samples[60], high = 150;
    int n = coop_graph(id, samples);
    for (int j = 0; j < n; j++) if (samples[j] > high) high = samples[j];
    snprintf(key, sizeof key, "##rtt%d", id);
    if (n < 2 || !opt_area(key, "Round trip")) return;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 18 * scale);
    ImGui::PlotLines(key, samples, n, 0, "Round trip (ms), last 60 replies", 0, high, ImVec2(ImGui::GetContentRegionAvail().x - 18 * scale, 52 * scale));
    opt_custom_item(key, "Round trip", "How long this game's messages took to the other side and back, one a second.");
    ImGui::Dummy(ImVec2(0, 6 * scale));
}

// The Connection page (ui/menu.cpp TAB_CONNECTION): everything known about each player's connection, for finding out where a
// delay comes from.
extern "C" void coop_menu_connection(float scale) {
    opt_begin("##connection", scale);
    int players = 0;
    if (coop_net_state(&players) != COOP_NET_ONLINE) {
        opt_text(UI_MENU_COOP_NOBODY);
        opt_end();
        return;
    }
    const CoopNet own = coop_net_own();
    for (int id = 0; id < COOP_PLAYERS; id++) {
        CoopDiag d;
        CoopNet v = own;
        char line[256], why[240], other[COOP_NAME];
        const bool told = coop_diag(id, &d) != 0;
        const bool known = told && d.self ? own.known : coop_player_net(id, other, &v);
        if (!told && !known) continue;
        opt_group_text(told ? d.name : other);
        const bool self = told && d.self;
        if (known) net_line(v, !self && own.known && !own.host ? own.rtt : -1);
        if (self ? !own.host : own.host) reply_graph(self ? 0 : id, scale);
        if (!told) continue;
        const char *where = coop_place_text(coop_place(id));
        int n = 0;
        auto add = [&](const char *fmt, auto... a) {
            if (n < (int)sizeof line) n += snprintf(line + n, sizeof line - n, "%s", n ? "  |  " : "");
            if (n < (int)sizeof line) n += snprintf(line + n, sizeof line - n, fmt, a...);
        };
        if (d.fps >= 0) add("%d fps", d.fps);
        else add("Older build: fps not known%s", "");
        if (d.pass_ms >= 0) add("held up %d ms", d.pass_ms);
        if (d.menu) add("menu open%s", "");
        if (*where) add("%s", where);
        opt_text_str(line, d.fps >= 0 && d.fps < 25);
        if (d.direct) {
            snprintf(line, sizeof line, "Traffic: %d KB/s in, %d KB/s out  |  %d KB waiting  |  %d old updates skipped/s  |  network %d ms  |  %d KB resent",
                     d.in_kbs, d.out_kbs, d.waiting_kb, d.replaced, d.tcp_ms, d.resent_kb);
            opt_text_str(line, d.waiting_kb >= 16);
        }
        if (!d.self) {
            snprintf(line, sizeof line, "Seen here: %d updates/s  |  longest gap %d ms  |  %d ms late  |  smoothed by %d ms",
                     d.seen.updates, d.seen.gap_ms, d.seen.late_ms, d.seen.delay_ms);
            opt_text_str(line, !d.seen.updates || d.seen.late_ms >= 300);
        }
        coop_diag_advice(id, &d, why, sizeof why);
        if (*why) opt_text_str(why, true);
    }
    opt_end();
}

static void report_row(void) {
    static double copied = -10;
    if (opt_text_row("##coop_report", "Copy connection report", ImGui::GetTime() - copied < 3 ? "Copied" : "Copy", nullptr,
                     "Copies these numbers as text to paste into a chat. No addresses, names or password. A reading every second is also kept in "
                     "coop-net.csv in the log folder.", false) == 2) {
        static char report[8192];
        coop_diag_report(report, sizeof report);
        ImGui::SetClipboardText(report);
        copied = ImGui::GetTime();
    }
}

// Who is in the room, one row each: their connection, or where they are when that says more.
static void who_rows(void) {
    for (int id = 0; id < COOP_PLAYERS; id++) {
        CoopDiag d;
        CoopNet v;
        char key[24], value[96], other[COOP_NAME];
        if (!coop_diag(id, &d)) continue;
        const bool known = d.self ? (v = coop_net_own()).known : coop_player_net(id, other, &v) && v.known;
        const char *problem = known ? coop_netstat_problem(&v) : "", *where = coop_place_text(coop_place(id));
        int n = 0;
        if (known && v.host) n = snprintf(value, sizeof value, "Host");
        else if (known) n = snprintf(value, sizeof value, "%d ms%s%s", v.rtt, *problem ? ", " : "", problem);
        else n = snprintf(value, sizeof value, "Connected");
        if (*where && n < (int)sizeof value) n += snprintf(value + n, sizeof value - n, ", %s", where);
        const char *team = coop_team_name(coop_player_team(id));
        if (*team && n < (int)sizeof value) snprintf(value + n, sizeof value - n, ", team %s", team);
        snprintf(key, sizeof key, "##coop_who%d", id);
        opt_text_row(key, d.name, value, nullptr, "The ping to the room, and where this player is when that is not the open world. More on the Connection page.", false);
    }
}

// The rows the pages name one by one (ui/menu.cpp TAB_ONLINE)
extern "C" void coop_menu_tab(float scale) {
    opt_begin("##online", scale);

    int players = 0;
    int st = coop_net_state(&players);
    char value[96];
    const char *why = coop_join_error();
    if (st == COOP_NET_ONLINE) snprintf(value, sizeof value, "Online, %d player%s", players, players == 1 ? "" : "s");
    else if (st == COOP_NET_CONNECTING || coop_retrying()) snprintf(value, sizeof value, "Connecting...");
    else snprintf(value, sizeof value, st == COOP_NET_OFFLINE ? "Not connected" : "Single player");
    opt_text_row("##coop_status", "Status", value,
                 why ? why : st == COOP_NET_OFFLINE ? "Check the address, the password and that everyone has the same version and mods." : nullptr,
                 st == COOP_NET_ONLINE ? players > 1 ? "You are playing together. A lost connection is tried again by itself." : "The room is open: the others can join now. A lost connection is tried again by itself."
                                       : "Choose Host or Join below and restart the game to play together. A failed connection is tried again by itself.", false);
    {
        static const UiTextId mode_names[] = {UI_MENU_COOP_MODE_OFF, UI_MENU_COOP_MODE_HOST, UI_MENU_COOP_MODE_JOIN};
        opt_choice("TOTK_COOP_MODE", UI_MENU_COOP_MODE, mode_names, 3, UI_MENU_COOP_MODE_DESC);
    }
    {
        const char *host = cfg_get("TOTK_COOP_HOST");
        if (!host || !*host) host = "127.0.0.1";
        char out[128];
        if (opt_typed_row("TOTK_COOP_HOST", UI_MENU_COOP_HOST, UI_MENU_COOP_HOST_DESC, host, " .-_:", out, sizeof out)) {
            cfg_set("TOTK_COOP_HOST", out);
            opt_save_soon();
        }
    }
    {
        const char *ps = cfg_get("TOTK_COOP_PORT");
        int port = (ps && *ps) ? atoi(ps) : 5578;
        if (port < 1 || port > 65535) port = 5578;
        opt_number_entry("TOTK_COOP_PORT", "TOTK_COOP_PORT", UI_MENU_COOP_PORT, UI_MENU_COOP_PORT_DESC, 1, 65535, port, "%d");
    }
    {
        const char *pw = cfg_get("TOTK_COOP_PASSWORD");
        bool has_pw = pw && *pw;
        char out[64];
        if (opt_typed_row("TOTK_COOP_PASSWORD", UI_MENU_COOP_PASSWORD, UI_MENU_COOP_PASSWORD_DESC,
                          has_pw ? "********" : "None", " .-_", out, sizeof out)) {
            cfg_set("TOTK_COOP_PASSWORD", out);
            opt_save_soon();
        }
        if (has_pw && opt_button("##coop_pw_clear", UI_MENU_COOP_PASSWORD_CLEAR, UI_MENU_COOP_PASSWORD_CLEAR_DESC)) {
            cfg_set("TOTK_COOP_PASSWORD", "");
            opt_save_soon();
        }
    }
    opt_toggle("TOTK_COOP_LOCAL_ONLY", UI_MENU_COOP_LOCAL_ONLY, UI_MENU_COOP_LOCAL_ONLY_DESC);

    who_rows();
    char mods_id[16] = "";
    coop_mods_hash_str(mods_id);
    opt_text_row("##coop_mods", "Mods ID", mods_id, nullptr,
                 "Made from the mods that are on and their order. Players need the same number to play together. Texture packs do not count, so everyone can choose their own.", false);

    {
        const char *name = cfg_get("TOTK_COOP_NAME");
        if (!name || !*name) name = "Player";
        char out[COOP_NAME];
        if (opt_typed_row("TOTK_COOP_NAME", UI_MENU_COOP_NAME, UI_MENU_COOP_NAME_DESC, name, " .-_", out, sizeof out)) {
            cfg_set("TOTK_COOP_NAME", out);
            opt_save_soon();
        }
    }
    uint32_t rgb = 0xffffff;
    bool custom = menu_palette_parse_one(cfg_get("TOTK_COOP_NAME_COLOR"), &rgb);
    char hex[16];
    if (opt_color_row("TOTK_COOP_NAME_COLOR", UI_MENU_COOP_COLOR, UI_MENU_COOP_COLOR_DESC, rgb, hex, sizeof hex) &&
        menu_palette_parse_one(hex, &rgb))
        set_name_color(rgb);
    {
        const char *name = cfg_get("TOTK_COOP_NAME");
        name_color_picker(name && *name ? name : "Player", rgb, scale);
    }
    if (custom && opt_button("##coop_auto", UI_MENU_COOP_AUTO, UI_MENU_COOP_AUTO_DESC)) {
        cfg_set("TOTK_COOP_NAME_COLOR", "auto");
        opt_save_soon();
    }
    character_row();

    opt_toggle("TOTK_COOP_VOICE", UI_MENU_COOP_VOICE, UI_MENU_COOP_VOICE_DESC);
    opt_slider("TOTK_COOP_MIC_GAIN", UI_MENU_COOP_MIC_GAIN, 0, 400, UI_MENU_COOP_MIC_GAIN_DESC, 5, "%.0f %%");
    opt_toggle("TOTK_COOP_AGC", UI_MENU_COOP_AGC, UI_MENU_COOP_AGC_DESC);
    opt_toggle("TOTK_COOP_COMPRESSOR", UI_MENU_COOP_COMPRESSOR, UI_MENU_COOP_COMPRESSOR_DESC);
    opt_toggle("TOTK_COOP_ACTIVATION", UI_MENU_COOP_ACTIVATION, UI_MENU_COOP_ACTIVATION_DESC);
    opt_slider("TOTK_COOP_THRESHOLD", UI_MENU_COOP_THRESHOLD, 1, 25, UI_MENU_COOP_THRESHOLD_DESC, 1, "%.0f %%");
    opt_toggle("TOTK_COOP_GATE", UI_MENU_COOP_GATE, UI_MENU_COOP_GATE_DESC);
    voice_devices(1, "TOTK_COOP_MIC", UI_MENU_COOP_MIC, UI_MENU_COOP_MIC_DESC);
    voice_devices(0, "TOTK_COOP_OUTPUT", UI_MENU_COOP_OUTPUT, UI_MENU_COOP_OUTPUT_DESC);
    opt_toggle("TOTK_COOP_PROXIMITY", UI_MENU_COOP_PROXIMITY, UI_MENU_COOP_PROXIMITY_DESC);
    bool testing = coop_peak() >= 0;
    if (opt_text_row("##testmic", "Microphone test", testing ? "Stop" : "Start", nullptr,
                     "Watch your raw mic input peak for 15 seconds. Gain, compression and the limiter are not applied; no voice is sent during the test.", false) == 2)
        coop_monitor(!testing);
    if (testing && opt_area("##mic_peak", "Microphone level")) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 18 * scale);
        ImGui::ProgressBar(coop_peak(), ImVec2(ImGui::GetContentRegionAvail().x - 18 * scale, 16 * scale));
    }

    {   // it changes the save for good: turning it on takes a second press
        static double until;
        if (ImGui::GetTime() >= until) {
            if (opt_toggle("TOTK_COOP_PROGRESS", UI_MENU_COOP_PROGRESS, UI_MENU_COOP_PROGRESS_DESC) && cfg_bool("TOTK_COOP_PROGRESS"))
                cfg_set("TOTK_COOP_PROGRESS", "0"), until = ImGui::GetTime() + 8;
        } else if (opt_text_row("TOTK_COOP_PROGRESS", menu_text(UI_MENU_COOP_PROGRESS), "Press again to turn on", nullptr,
                                "This changes your save for good, and there is no way back but a copy of it. Back it up first, then press again.", false) == 2) {
            cfg_set("TOTK_COOP_PROGRESS", "1"), opt_save_soon(), until = 0;
        }
    }

    opt_toggle("TOTK_COOP_RESCUE", UI_MENU_COOP_RESCUE, UI_MENU_COOP_RESCUE_DESC);
    opt_toggle("TOTK_COOP_TRADING", UI_MENU_COOP_TRADING, UI_MENU_COOP_TRADING_DESC);
    {
        static const UiTextId team_names[] = {UI_MENU_COOP_TEAM_NONE, UI_MENU_COOP_TEAM_RED, UI_MENU_COOP_TEAM_BLUE, UI_MENU_COOP_TEAM_GREEN,
                                              UI_MENU_COOP_TEAM_YELLOW};
        opt_choice("TOTK_COOP_TEAM", UI_MENU_COOP_TEAM, team_names, 5, UI_MENU_COOP_TEAM_DESC);
    }
    opt_toggle("TOTK_COOP_DUEL", UI_MENU_COOP_DUEL, UI_MENU_COOP_DUEL_DESC);
    opt_toggle("TOTK_COOP_BUMP", UI_MENU_COOP_BUMP, UI_MENU_COOP_BUMP_DESC);
    opt_toggle("TOTK_COOP_PARTY_HUD", UI_MENU_COOP_PARTY_HUD, UI_MENU_COOP_PARTY_HUD_DESC);
    opt_toggle("TOTK_COOP_ARROWS", UI_MENU_COOP_ARROWS, UI_MENU_COOP_ARROWS_DESC);
    {
        static const UiTextId ping_names[] = {UI_MENU_COOP_PING_OFF, UI_MENU_COOP_PING_PROBLEMS, UI_MENU_COOP_PING_ALWAYS};
        opt_choice("TOTK_COOP_PING_HUD", UI_MENU_COOP_PING_HUD, ping_names, 3, UI_MENU_COOP_PING_HUD_DESC);
    }
    report_row();

    if (st == COOP_NET_ONLINE && players > 1) {
        if (opt_text_row("##ping", "Ping my location", "15 seconds", nullptr, "Mark your location on the shared map.", false) == 2) coop_mark(1);
        if (opt_text_row("##waypoint", "Share waypoint here", "10 minutes", nullptr, "Replace your current marker.", false) == 2) coop_mark(2);
        if (opt_text_row("##clear_pin", "Clear my marker", "", nullptr, "Remove your ping or waypoint for everyone.", false) == 2) coop_mark(0);
        {   // who hears the text and the voice: everyone, those close by, or one player
            CoopTag tags[COOP_PLAYERS];
            int n = coop_player_tags(tags, COOP_PLAYERS), count = 2, cur = 0;
            char value[COOP_PLAYERS + 3] = {CHAT_ALL, CHAT_LOCAL}, title[COOP_PLAYERS][COOP_NAME + 8], now = coop_chat_channel();
            const char *names[COOP_PLAYERS + 3] = {"Everyone", "Players near me"};
            if (coop_player_team(coop_self())) names[count] = "My team", value[count++] = CHAT_TEAM;
            for (int i = 0; i < n; i++) {
                snprintf(title[i], sizeof title[i], "Only %s", tags[i].name);
                names[count] = title[i], value[count++] = (char)('0' + tags[i].id);
            }
            for (int i = 0; i < count; i++) if (value[i] == now) cur = i;
            int was = cur;
            opt_pick_text("##chat_to", "Talk to", names, count, &cur, "Who gets your messages and hears your voice. Near means within 60 m. Local, private and team each have a key for use while you play: Controls, Keybinds.");
            if (cur != was) coop_chat_set_channel(value[cur]);
        }
        char msg[128];
        if (opt_typed_row("##room_chat", UI_MENU_COOP_CHAT, UI_MENU_COOP_CHAT_DESC, "", " .,!?:'-_()", msg, sizeof msg))
            coop_chat_send(msg);
        for (int g = 1; g <= 5; g++) {
            char key[32], title[48];
            snprintf(key, sizeof key, "##emote%d", g);
            snprintf(title, sizeof title, "Emote: %s", coop_emote_name(g));
            if (opt_text_row(key, title, "Send", nullptr, "Show this gesture above your name for three seconds.", false) == 2)
                coop_emote_request(g);
        }
    }
    opt_end();
}

// The others, each under their name (ui/menu.cpp TAB_PLAYERS)
extern "C" void coop_menu_players(float scale) {
    opt_begin("##players", scale);
    CoopTag roster[COOP_PLAYERS];
    int n = coop_player_tags(roster, COOP_PLAYERS);
    if (!n) opt_text(UI_MENU_COOP_NOBODY);
    static float volume[COOP_PLAYERS] = {100,100,100,100,100};
    static bool mute[COOP_PLAYERS];
    for (int j = 0; j < n; j++) {
        int id = roster[j].id;
        char key[64], title[96];
        snprintf(title, sizeof title, "%s  (Player %d)", roster[j].name, id);
        opt_group_text(title);
        if (roster[j].mod_diff) opt_text_str("Plugin or patch versions differ. Compare installs before sharing progress.", true);
        if (roster[j].stamina_cap) {
            snprintf(title, sizeof title, "Stamina capacity  %.1f wheels", roster[j].stamina_cap / 1000.f);
            opt_text_str(title);
        }
        snprintf(key, sizeof key, "##volume%d", id);
        opt_slider_text(key, "Voice volume", &volume[id], 100, 0, 150, "Listening volume for this player slot.", 5, "%.0f %%");
        snprintf(key, sizeof key, "##mute%d", id);
        if (opt_text_row(key, "Mute voice", mute[id] ? "On" : "Off", nullptr, "Silence this player locally.", false) == 2)
            mute[id] = !mute[id];
        coop_mix(id, mute[id] ? 0 : volume[id] / 100);
        snprintf(key, sizeof key, "##travel%d", id);
        if (opt_text_row(key, "Request teleport", roster[j].name, nullptr,
                         "Travel to this player if they approve. Choose safe ground first.", false) == 2) coop_request(id, 'R');
        if (coop_requested(id)) {
            snprintf(key, sizeof key, "##yes%d", id);
            if (opt_text_row(key, "Accept incoming teleport", roster[j].name, nullptr, "Allow them to come to you.", false) == 2)
                coop_request(id, 'A');
            snprintf(key, sizeof key, "##no%d", id);
            if (opt_text_row(key, "Decline incoming teleport", roster[j].name, nullptr, "Reject this request.", false) == 2)
                coop_request(id, 'D');
        }
    }
    opt_end();
}

// What can be traded, the offer to each player and the offers under way (ui/menu.cpp TAB_TRADE)
extern "C" void coop_menu_trade(float scale) {
    opt_begin("##trade", scale);
    CoopTag roster[COOP_PLAYERS];
    int n = coop_player_tags(roster, COOP_PLAYERS);
    if (!n) {
        opt_text(UI_MENU_COOP_NOBODY);
    } else if (cfg_bool("TOTK_COOP_TRADING")) {
        static int mat_index, qty = 1;
        char mat[64] = "";
        // Read once a second: the network thread needs the same lock for every pose it sends.
        static CoopMaterial list[400];
        static int mats;
        static double next_list;
        int count = 0;
        if (ImGui::GetTime() >= next_list) mats = coop_trade_list(list, 400), next_list = ImGui::GetTime() + 1;
        if (mats) {
            if (mat_index >= mats) mat_index = 0;
            snprintf(mat, sizeof mat, "%s", list[mat_index].name), count = list[mat_index].count;
            char title[96];
            snprintf(title, sizeof title, "Trade item (you have %d)", count);
            if (opt_text_row("##trade_item", title, mat, nullptr, "Cycle through stackable materials in your pouch.", false) == 2)
                mat_index = (mat_index + 1) % mats;
            if (qty > count) qty = count;
            if (qty < 1) qty = 1;
            if (qty > 99) qty = 99;
            float qf = (float)qty;
            if (opt_slider_text("##trade_qty", "Trade quantity", &qf, 1, 1, 99, "Amount offered in this trade.", 1, "%.0f"))
                qty = (int)(qf + 0.5f);
            CoopTradeView tv[TRADE_MAX];
            int nv = coop_trade_views(tv, TRADE_MAX);
            for (int j = 0; j < n; j++) {
                int id = roster[j].id;
                char key[64], line[192];
                snprintf(key, sizeof key, "##trade_offer%d", id);
                snprintf(title, sizeof title, "Offer %s x%d", mat, qty);
                if (opt_text_row(key, title, roster[j].name, nullptr, "Send this reviewed offer; they can accept or decline.", false) == 2)
                    coop_trade_offer(id, mat, qty);
                for (int v = 0; v < nv; v++) {
                    if (tv[v].peer != id) continue;
                    unsigned tx = tv[v].txid;
                    if (tv[v].state == TRADE_OUT_OFFERED) {
                        snprintf(line, sizeof line, "Waiting for %s to review %s x%d", roster[j].name, tv[v].item, tv[v].qty);
                        opt_text_str(line);
                    } else if (tv[v].state == TRADE_OUT_ACCEPTED) {
                        snprintf(line, sizeof line, "%s accepted %s x%d - confirm to send", roster[j].name, tv[v].item, tv[v].qty);
                        opt_text_str(line);
                        snprintf(key, sizeof key, "##trade_confirm%x", tx);
                        if (opt_text_row(key, "Confirm trade", roster[j].name, nullptr, "Deduct the items and send them.", false) == 2)
                            coop_trade_action(tx, 'C');
                        snprintf(key, sizeof key, "##trade_cancel%x", tx);
                        if (opt_text_row(key, "Cancel trade", roster[j].name, nullptr, "Withdraw this offer before sending.", false) == 2)
                            coop_trade_action(tx, 'D');
                    } else if (tv[v].state == TRADE_OUT_CONFIRM) {
                        snprintf(line, sizeof line, "Checking and sending %s x%d...", tv[v].item, tv[v].qty);
                        opt_text_str(line);
                    } else if (tv[v].state == TRADE_OUT_DEDUCTED) {
                        snprintf(line, sizeof line, "Sent %s x%d - waiting for receipt", tv[v].item, tv[v].qty);
                        opt_text_str(line);
                    } else if (tv[v].state == TRADE_OUT_REFUND) {
                        snprintf(line, sizeof line, "%s could not take it; returning your items", roster[j].name);
                        opt_text_str(line, true);
                    } else if (tv[v].state == TRADE_IN_OFFERED) {
                        snprintf(line, sizeof line, "%s offers %s x%d", roster[j].name, tv[v].item, tv[v].qty);
                        opt_text_str(line);
                        snprintf(key, sizeof key, "##trade_accept%x", tx);
                        if (opt_text_row(key, "Accept offer", roster[j].name, nullptr, "Confirm you want this trade. The sender still has to send.", false) == 2)
                            coop_trade_action(tx, 'A');
                        snprintf(key, sizeof key, "##trade_decline%x", tx);
                        if (opt_text_row(key, "Decline offer", roster[j].name, nullptr, "Reject this offer.", false) == 2)
                            coop_trade_action(tx, 'D');
                    } else if (tv[v].state == TRADE_IN_ACCEPTED) {
                        snprintf(line, sizeof line, "Accepted %s x%d - waiting for sender to send", tv[v].item, tv[v].qty);
                        opt_text_str(line);
                    } else if (tv[v].state == TRADE_IN_COMMIT || tv[v].state == TRADE_IN_VERIFY) {
                        snprintf(line, sizeof line, "Adding %s x%d to your pouch...", tv[v].item, tv[v].qty);
                        opt_text_str(line);
                    }
                }
            }
        } else {
            opt_text_str("No stackable materials found in the pouch.");
        }
    }
    opt_end();
}
