// The settings menu's rows (ui/option_rows.cpp), one line each. Each shows a setting of the cfg table (cfg.h) and changes it
// through cfg_set: A or a click steps it (toggle, next value) or opens its list, left and right step it. A dot marks a value
// away from its default, and a row is greyed out with a note when an environment variable fixes it. The description of the
// row under the cursor (controller) or the mouse is drawn by opt_host_desc.
//
//   opt_begin("##screen", scale);
//   opt_toggle("TOTK_QUICKSAVE", UI_MENU_QUICKSAVE, UI_MENU_QUICKSAVE_DESC);
//   opt_end();
//
// key: the setting's TOTK_ name, which must have a cfg_meta row. Present path only (ImGui).
#pragma once
#include "imgui.h"

extern "C" {
#include "ui_text.h"
}

void opt_begin(const char *id, float scale);
void opt_end(void);
// The share of the width the left pane of the Amiibo and Autobuild pages takes (TOTK_MENU_SPLIT).
float opt_split(void);
// The next page's first row takes the controller's cursor (opening the menu, switching tabs).
void opt_focus_first(void);
// Reopening the menu: the row that had the cursor takes it again, scrolled into view; the first row if none did.
void opt_focus_restore(void);
// The row of key (or button id) takes the cursor, scrolled into view, when it is next drawn.
void opt_focus_key(const char *key);
// The key (or id) of the row that last had the cursor, "" none: what Back and a page's memory return to.
const char *opt_focused_key(void);

// Capture: while fn is set, the pages' rows report themselves to fn and draw nothing (opt_begin and opt_end draw no
// panes, opt_group names the group the next rows report). The menu runs every row function this way to build its index.
// key: the setting or the row's id (a binding row: "<key>#0"); value: what the row shows; disabled: the note of a greyed
// row, else NULL. The strings last for the call only. fn NULL stops it.
typedef void (*OptCaptureFn)(void *ctx, const char *key, const char *label, const char *desc, const char *group,
                             const char *value, const char *disabled);
void opt_capture(OptCaptureFn fn, void *ctx);
bool opt_capturing(void);
// The next row is greyed out like one the environment fixes, with note under its label and in its description.
void opt_disable_next(UiTextId note);
void opt_disable_next_text(const char *note);   // note must outlive the frame
// The next row's description pane shows text in place of its desc: a text longer than the pane's own buffer (the
// release notes of the Updates rows). text must outlive the frame; the mouse wheel scrolls the pane.
void opt_long_desc_next(const char *text);
// The description pane shows the first row's text this frame, unless a row is hovered or focused (search results while
// the cursor is in the search field).
void opt_desc_follow_first(void);

// Page text that is not a row: a group heading in the accent colour, a wrapped paragraph (warn: the warning colour).
void opt_group(UiTextId title);
void opt_text(UiTextId text, bool warn = false);

// The return value of every row: true when it changed the setting this frame.
// inverted: the row shows "on" while the key is 0 (a setting whose key names the opposite).
bool opt_toggle(const char *key, UiTextId label, UiTextId desc, bool inverted = false);
// One name per value of the key's cfg_meta values list, in its order. When the key has no fixed default (an empty
// def), names[0] is the automatic choice (the key unset) and names[1..] follow the values. note: a short line under
// the value in place of the "default" mark (NULL: none).
bool opt_choice(const char *key, UiTextId label, const UiTextId *names, int n, UiTextId desc,
                const char *note = nullptr);
// A choice over a list the caller builds (devices, window sizes): values[i] is written, names[i] shown; "" means the key
// unset. cur: the index in effect, -1 to find cfg_value(key) in values (no match: the value shown as it is).
bool opt_choice_list(const char *key, UiTextId label, const char *const *values, const char *const *names, int n,
                     UiTextId desc, int cur = -1, const char *note = nullptr);
// Test hook (TOTK_MENU_TEST_SET, PICK_<key>): value becomes the setting's value as a pick from the row's list makes
// it, so the row reports the change on its next draw and its caller's change handler runs.
void opt_test_pick(const char *key, const char *value);
// The same choice with plain-text label and description, for rows whose text is not in the catalog (the Cheats tab's
// native switches). A choice of more than two values opens a list when A / a click is pressed; left and right still step.
bool opt_choice_text(const char *id, const char *label, const char *const *values, const char *const *names, int n,
                     const char *desc, int cur = -1, const char *note = nullptr);
// A row that runs an action: true on A or a click. id: unique on the page and not a setting ("##copy_info"); value:
// shown on the right ("" none).
bool opt_button(const char *id, UiTextId label, UiTextId desc, const char *value = "");
// A row whose label, value, note (under the value) and description are text, not catalog ids: a mod's folder name.
// Returns 2 (A / click), -1 / +1 (left / right), 3 / 4 (move up / down: the top / left face buttons, Ctrl+Up /
// Ctrl+Down, the drawn arrows; movable rows only) or 0.
int opt_text_row(const char *id, const char *label, const char *value, const char *note, const char *desc,
                 bool movable);
// The same row with a colour box behind its value.
int opt_swatch_row(const char *id, const char *label, const char *value, const char *desc, ImU32 color);
// Rows and text that are not settings of the cfg table: a label and description of the caller's own (the cheats of
// the cheat files). opt_toggle_text shows on / off (value: shown instead, NULL for On / Off) and returns true on A, a
// click, left or right; the caller changes its state. id: unique on the page, the environment check uses it.
bool opt_toggle_text(const char *id, const char *label, const char *desc, bool on, const char *value = nullptr);
void opt_group_text(const char *title);
void opt_text_str(const char *text, bool warn = false);
// Something the caller draws itself (a graph, a colour field), placed and found like a row: draw it only when this is true.
bool opt_area(const char *id, const char *label);
// For the ImGui item just drawn in an area: its description while the mouse is on it.
void opt_custom_item(const char *id, const char *label, const char *desc);
// lo..hi in steps of step (left and right held for a second go ten times as fast); fmt formats the value ("%.0f %%").
// The keyboard can type a value in: Enter, a click on the value or a digit typed while the row is selected (a
// controller's A steps it, as before).
// note: a short line under the value in place of the "default" mark (NULL: none). fallback: the setting that applies
// while key is unset; the row shows its value then, and a change sets key. A key with no table default of its own takes
// the "default" mark from the fallback's default, and a step onto the fallback's value unsets key again.
bool opt_slider(const char *key, UiTextId label, float lo, float hi, UiTextId desc, float step = 1,
                const char *fmt = "%g", const char *note = nullptr, const char *fallback = nullptr);
// Plain-text float slider not backed by cfg_meta: edits *val directly in lo..hi with arrows, held acceleration and
// typing; marks "default" when *val matches def_val.
bool opt_slider_text(const char *id, const char *label, float *val, float def_val, float lo, float hi,
                     const char *desc, float step = 0.01f, const char *fmt = "%.2f", const char *note = nullptr);
// The same slider with its top end named instead of numbered: at hi the key stores word (e.g. "display") and the row
// shows word_text (e.g. "Monitor rate (240 Hz)"); below it cur is the value shown (negative reads the key).
bool opt_slider_word(const char *key, UiTextId label, float lo, float hi, float cur, UiTextId desc, float step = 1,
                     const char *fmt = "%g", const char *word = "display", const char *word_text = nullptr);

// A whole number typed in for key (id: the row's own name, unique on the page; the key may have another row too). A,
// Enter or a click starts typing: the digit keys write the number, Backspace deletes, Enter / A, moving off the row or a
// click elsewhere sets it (clamped to lo..hi), Esc / B cancels. Left and right step it by one (held: ten at a time), so
// a controller alone can set it. cur: the value shown, below lo for none ("-"). fmt formats it ("%d fps").
bool opt_number_entry(const char *id, const char *key, UiTextId label, UiTextId desc, int lo, int hi, int cur,
                      const char *fmt = "%d");
// A row the keyboard types text into (a size such as 2560x1080): the digits and accept's extra characters ('.', '-',
// 'x'). A, Enter or a click starts typing; Enter / A / a click sets it, and so does leaving the row,
// unless accept takes words (OPT_ACCEPT_NAME or a space): those are dropped then. value: shown while not typing. True on
// the frame the text was set, which is then in out; the caller checks and applies it.
bool opt_typed_row(const char *id, UiTextId label, UiTextId desc, const char *value, const char *accept, char *out,
                   size_t cap);
// In accept: the row takes letters (Shift for capitals) and '_' as well, for names
#define OPT_ACCEPT_NAME "\x01"
// A colour row (the General tab's menu palette, menu_palette.h): a swatch and #RRGGBB. A / a click or a hex digit
// typed while the row is focused starts typing (the digits and a-f, '#' via Shift+3); Enter / A or leaving the row
// sets it, Esc / B cancels. cur: the colour shown, 0xRRGGBB. True on the frame the text was set, which is then in out;
// the caller validates it with menu_palette_parse_one.
bool opt_color_row(const char *id, UiTextId label, UiTextId desc, ImU32 cur, char *out, size_t cap);
// True while an entry is being typed in, or on the frame Esc / B cancelled one: the menu then keeps Esc and B from
// closing it, and Q / E and the shoulders from switching tabs.
bool opt_entry_active(void);
// True while a row's list is open.
bool opt_list_open(void);
// A choice over the caller's own list that is not a setting (the saved color presets and camera paths): *cur is the
// index shown. A / a click opens the list; left and right move the selection without acting.
// True when *cur was chosen from the list (the entry already shown included): the caller acts on it (loads the file).
bool opt_pick_text(const char *id, const char *label, const char *const *names, int n, int *cur, const char *desc,
                   const char *note = nullptr);

// Binding rows (remapping on the Controls tab): a label and three cells, each selectable on its own (left / right move between them).
// opt_bind_header: the column titles above them. opt_bind_row: key is the setting's name without TOTK_ (BIND_A; the
// description names it when the environment sets it); a disabled cell shows its text greyed and takes no cursor; note
// (NULL none) follows the description. Returns the cell A / Enter / a click activated (0..2), 10 + the cell Delete,
// Backspace or X cleared, or -1. opt_focus_key("<key>#<cell>") puts the cursor on a cell.
void opt_bind_header(UiTextId c0, UiTextId c1, UiTextId c2);
int opt_bind_row(const char *key, const char *label, UiTextId desc, const char *const cells[3], const bool enabled[3],
                 const char *note = nullptr);

// totk.ini is written a moment after the last change (a held slider would rewrite it every frame) and when the menu
// closes. opt_save_tick: on every frame the menu lays out; force: write now if anything is pending. 1 while a write is
// pending.
int opt_save_tick(int force);
// A change made outside a row (Reset, F10): totk.ini is written as after a row's change.
void opt_save_soon(void);

// ---- The list ui/menu_dock.inc draws the rows in, in an order of its own. Between opt_host_begin and opt_host_end, rule
// decides for each row whether it shows in this pass (OPT_SKIP or OPT_SHOW with its flags) and under which name (*name,
// unchanged for the row's own label). key NULL asks for the function's headings and paragraphs. No rule: everything.
enum { OPT_SKIP = 0, OPT_SHOW = 1, OPT_INDENT = 2, OPT_SHOWN_HIDDEN = 4 };   // SHOWN_HIDDEN: a "Hide ..." switch reads Shown / Hidden
typedef int (*OptRuleFn)(void *ctx, const char *key, const char **name);
void opt_host_begin(const char *id, float scale, ImVec2 size);
void opt_host_rule(OptRuleFn rule, void *ctx);
void opt_host_end(void);
void opt_host_heading(const char *title);
// A closed or open group: true when it was pressed. note: how many settings it holds.
bool opt_host_fold(const char *id, const char *title, const char *note, bool open);
// The description of the row under the mouse or the cursor, in a box of this size; its height for the box to keep.
void opt_host_desc(ImVec2 size);
float opt_host_desc_height(void);
void opt_host_choices(void);                  // the list a choice row opened, beside the panel; at the window's own level
void opt_host_words(const char *shown, const char *hidden, const char *more, const char *less, const char *set_back,
                    const char *def_is, const char *restart);   // def_is: a format with one %s
const char *opt_host_word(int hidden);
// The row the strip shows while the menu is held out of view: its name and value.
void opt_host_current(const char **name, const char **value);
// True when the row under the cursor takes a typed value.
bool opt_host_typable(void);
int opt_restarts_due(void);                   // settings changed that only the next start reads
