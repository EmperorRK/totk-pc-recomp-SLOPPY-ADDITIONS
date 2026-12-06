// The Cheats tab of the in-game menu: the port's own switches first (native_cheats.c, docs/cheats-native.md), each a
// code patch set it switches live, then the cheats of the mods' cheat files (cheats.c): a heading per mod in the Mods
// tab's order, a row per cheat in file order and a line per group label of the file; a cheat that cannot be switched
// here is greyed out with the reason. While code cheats wait for a rebuild, a row on top restarts the game into it.
#include <stdio.h>
#include <string.h>

#include "imgui.h"
#include "ui/option_rows.h"

extern "C" {
#include "cheats.h"
#include "native_cheats.h"
#include "ui_text.h"
}

// The texts of the native switches, in native_cheats.h's order: one line per switch, and the same order the patch sets
// are declared in (recomp/patches-v121.txt for 1.2.1, patches-v143.txt for 1.4.3). A switch added there without a text
// here shows the "not in this build" pair rather than an empty row.
static void native_texts(int i, UiTextId *label, UiTextId *desc) {
    switch (i) {
    case 0: *label = UI_MENU_NATIVE_ARROWS, *desc = UI_MENU_NATIVE_ARROWS_DESC; break;
    case 1: *label = UI_MENU_NATIVE_HEALTH, *desc = UI_MENU_NATIVE_HEALTH_DESC; break;
    case 2: *label = UI_MENU_NATIVE_DURABILITY, *desc = UI_MENU_NATIVE_DURABILITY_DESC; break;
    case 3: *label = UI_MENU_NATIVE_STAMINA, *desc = UI_MENU_NATIVE_STAMINA_DESC; break;
    case 4: *label = UI_MENU_NATIVE_ZONAI, *desc = UI_MENU_NATIVE_ZONAI_DESC; break;
    case 5: *label = UI_MENU_NATIVE_FOOD, *desc = UI_MENU_NATIVE_FOOD_DESC; break;
    case 6: *label = UI_MENU_NATIVE_SHOPPING, *desc = UI_MENU_NATIVE_SHOPPING_DESC; break;
    case 7: *label = UI_MENU_NATIVE_BATTERY, *desc = UI_MENU_NATIVE_BATTERY_DESC; break;
    case 8: *label = UI_MENU_NATIVE_TIMESTOP, *desc = UI_MENU_NATIVE_TIMESTOP_DESC; break;
    case 9: *label = UI_MENU_NATIVE_FALL, *desc = UI_MENU_NATIVE_FALL_DESC; break;
    case 10: *label = UI_MENU_NATIVE_STEALTH, *desc = UI_MENU_NATIVE_STEALTH_DESC; break;
    case 11: *label = UI_MENU_NATIVE_AMIIBO, *desc = UI_MENU_NATIVE_AMIIBO_DESC; break;
    default: *label = UI_MENU_NATIVE_UNAVAILABLE, *desc = UI_MENU_NATIVE_UNAVAILABLE_DESC; break;
    }
}

// The multi-value switches, in native_cheats.c's choice table order: a selector row (option_rows.h opt_choice_text)
static void native_choice_texts(int i, UiTextId *label, UiTextId *desc) {
    switch (i) {
    case 0: *label = UI_MENU_NATIVE_DAMAGE, *desc = UI_MENU_NATIVE_DAMAGE_DESC; break;
    case 1: *label = UI_MENU_NATIVE_GLIDER, *desc = UI_MENU_NATIVE_GLIDER_DESC; break;
    case 2: *label = UI_MENU_NATIVE_PICKUP, *desc = UI_MENU_NATIVE_PICKUP_DESC; break;
    case 3: *label = UI_MENU_NATIVE_AMIIBO_DROPS, *desc = UI_MENU_NATIVE_AMIIBO_DROPS_DESC; break;
    default: *label = UI_MENU_NATIVE_UNAVAILABLE, *desc = UI_MENU_NATIVE_UNAVAILABLE_DESC; break;
    }
}

// Returns true when "Rebuild the game now" was chosen: the menu then asks to restart (ui/menu.cpp restart_confirm).
extern "C" bool tab_cheats(float scale) {
    opt_begin("##cheats", scale);
    static char line[512], desc[768], buttons[192];
    int n = cheats_count(), nn = native_cheats_count();
    if (!n && !nn) {
        snprintf(line, sizeof line, menu_text(UI_MENU_CHEATS_NONE), cheats_file()[0] ? cheats_file() : "<build id>.txt");
        opt_text_str(line);
        opt_end();
        return false;
    }
    bool rebuild =
        cheats_rebuild_pending() && opt_button("##restart", UI_MENU_CHEATS_REBUILD, UI_MENU_CHEATS_REBUILD_DESC);
    if (nn) {
        opt_group_text(menu_text(UI_MENU_NATIVE_GROUP));
        for (int i = 0; i < nn; i++) {
            UiTextId label, text;
            native_texts(i, &label, &text);
            // A game version's build without the set: greyed out, so a row that cannot work does not look like a switch
            // that does nothing.
            if (!native_cheats_live(i)) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
            snprintf(desc, sizeof desc, "%s", menu_text(text));
            if (opt_toggle_text(native_cheats_key(i), menu_text(label), desc, native_cheats_on(i) != 0)) {
                native_cheats_set(i, !native_cheats_on(i));
                opt_save_soon();
            }
        }
        // The multi-value switches: one selector row per effect; picking a variant switches its set and the others off
        for (int i = 0, nc = native_cheats_choice_count(); i < nc; i++) {
            UiTextId label, text;
            native_choice_texts(i, &label, &text);
            if (!native_cheats_choice_live(i)) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
            const char *values[8], *names[8];
            int n = native_cheats_choice_n(i);
            if (n > 8) n = 8;
            for (int j = 0; j < n; j++) {
                values[j] = native_cheats_choice_value(i, j);
                names[j] = native_cheats_choice_label(i, j);
            }
            snprintf(desc, sizeof desc, "%s", menu_text(text));
            opt_choice_text(native_cheats_choice_key(i), menu_text(label), values, names, n, desc, -1);
        }
    }
    if (!n) {
        opt_end();
        return rebuild;
    }
    for (int i = 0; i < n; i++) {
        const CheatInfo *c = cheats_info(i);
        // A mod's copy of a live native switch: hidden, so the two identical switches cannot be confused (the boot log
        // names each hidden one, and native_cheats.c turns its switch off).
        if (c->kind != CHEAT_HEADING && native_cheats_hides(c->name)) continue;
        if (!i || strcmp(c->mod, cheats_info(i - 1)->mod)) {
            int listed = 0;
            for (int j = i; j < n && !strcmp(cheats_info(j)->mod, c->mod); j++)
                listed += cheats_info(j)->kind != CHEAT_HEADING && !native_cheats_hides(cheats_info(j)->name);
            if (!listed) continue;   // every cheat of this mod is hidden: no heading for an empty list
            snprintf(line, sizeof line, menu_text(UI_MENU_CHEATS_MOD), c->mod, listed);
            opt_group_text(line);
        }
        UiTextId text = UI_MENU_CHEAT_CODE_DESC;
        switch (c->kind) {
        case CHEAT_HEADING:
            if (!strstr(c->name, "TID=")) opt_text_str(c->name);   // the file's title line only names the game
            continue;
        case CHEAT_CODE: break;
        case CHEAT_KEY: text = UI_MENU_CHEAT_KEY_DESC; break;
        case CHEAT_DATA: text = UI_MENU_CHEAT_DATA_DESC; break;
        case CHEAT_MASTER: text = UI_MENU_CHEAT_MASTER_DESC, opt_disable_next(UI_MENU_CHEAT_MASTER); break;
        case CHEAT_RESTORE: text = UI_MENU_CHEAT_RESTORE_DESC, opt_disable_next(UI_MENU_CHEAT_RESTORE); break;
        case CHEAT_REBUILD: text = UI_MENU_CHEAT_REBUILD_DESC, opt_disable_next(UI_MENU_CHEAT_REBUILD); break;
        case CHEAT_UNSUPPORTED:
            text = UI_MENU_CHEAT_UNSUPPORTED_DESC, opt_disable_next(UI_MENU_CHEAT_UNSUPPORTED);
            break;
        }
        if (c->kind == CHEAT_KEY)
            snprintf(desc, sizeof desc, menu_text(text), cheats_buttons(c->buttons, buttons, sizeof buttons));
        else if (c->kind == CHEAT_UNSUPPORTED)
            snprintf(desc, sizeof desc, "%s %s", menu_text(text), c->note);
        else
            snprintf(desc, sizeof desc, "%s", menu_text(text));
        if (opt_toggle_text(c->key, c->name, desc, cheats_on(i) != 0)) {
            cheats_set(i, !cheats_on(i));
            opt_save_soon();
        }
    }
    opt_end();
    return rebuild;
}
