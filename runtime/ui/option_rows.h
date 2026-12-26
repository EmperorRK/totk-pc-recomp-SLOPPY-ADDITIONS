// The settings menu's rows (ui/option_rows.cpp), one line each. Each shows a setting of the cfg table (cfg.h) and changes it
// through cfg_set: A or a click steps it (toggle, next value) or opens its list, left and right step it. A dot marks a value
// away from its default, and a row is greyed out with a note when an environment variable fixes it. The description of the
// row under the cursor (controller) or the mouse is drawn by opt_host_desc.
//
// A page is a function that calls the rows from top to bottom, between opt_begin with an id of its own and opt_end. key is
// always the setting's TOTK_ name, and cfg.c has to know it (cfg_meta). Dear ImGui is behind all of this: present path only.
#pragma once
#include "imgui.h"

extern "C" {
#include "ui_text.h"
}

void opt_begin(const char *id, float scale);
void opt_end(void);
// The share of the width the left pane of the Amiibo and Autobuild pages takes (TOTK_MENU_SPLIT).
float opt_split(void);
// Where the controller's cursor goes on the page drawn next: to its first row, as after a change of the tab.
void opt_focus_first(void);
// Reopening the menu: the row that had the cursor takes it again, scrolled into view; the first row if none did.
void opt_focus_restore(void);
// To one row, by its key or id, as soon as that row is drawn. The page scrolls to it.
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
// Makes the row that follows unusable: grey, with note as the reason below it and in its description.
void opt_disable_next(UiTextId note);
void opt_disable_next_text(const char *note);   // note: kept until the picture is done
// The next row's description pane shows text in place of its desc: a text longer than the pane's own buffer (the
// release notes of the Updates rows). text must outlive the frame; the mouse wheel scrolls the pane.
void opt_long_desc_next(const char *text);
// The description pane shows the first row's text this frame, unless a row is hovered or focused (search results while
// the cursor is in the search field).
void opt_desc_follow_first(void);

// Between the rows: a title for those that follow, and a paragraph, which warn puts in the warning colour.
void opt_group(UiTextId title);
void opt_text(UiTextId text, bool warn = false);

// The rows return true in the picture in which the player changed the setting; it is changed by then.
//
// On or off. inverted turns the words round, for a setting that is named after what it takes away.
bool opt_toggle(const char *key, UiTextId label, UiTextId desc, bool inverted = false);
// One of the values cfg_meta lists for the key; names has their names in the same order. A key without a default of its own
// can also be left unset, and that choice comes first: names then starts with its name. note, or NULL: a line below the value,
// where "default" would stand.
bool opt_choice(const char *key, UiTextId label, const UiTextId *names, int n, UiTextId desc,
                const char *note = nullptr);
// The same with a list made on the spot, such as the PC's sound devices: names[i] is shown for values[i], and the value ""
// leaves the key unset. cur is the choice in effect. With -1 the row looks for the setting among the values, and shows it as it
// is when it is not there.
bool opt_choice_list(const char *key, UiTextId label, const char *const *values, const char *const *names, int n,
                     UiTextId desc, int cur = -1, const char *note = nullptr);
// Test hook (TOTK_MENU_TEST_SET, PICK_<key>): value becomes the setting's value as a pick from the row's list makes
// it, so the row reports the change on its next draw and its caller's change handler runs.
void opt_test_pick(const char *key, const char *value);
// The same choice with plain-text label and description, for rows whose text is not in the catalog (the Cheats tab's
// native switches). A choice of more than two values opens a list when A / a click is pressed; left and right still step.
bool opt_choice_text(const char *id, const char *label, const char *const *values, const char *const *names, int n,
                     const char *desc, int cur = -1, const char *note = nullptr);
// Something to do: true when the player chose it (A or a click). id starts with "##" and is the row's own on its page; value
// stands at the right.
bool opt_button(const char *id, UiTextId label, UiTextId desc, const char *value = "");
// The caller's own words in every place, for things the catalog cannot name, such as a mod. Returns what the player did:
//   0 nothing, 2 chose it (A or a click), -1 left, 1 right
//   3 or 4 moved it up or down, only when movable: the arrows drawn on it, Ctrl+Up and Ctrl+Down, or the top and left button
int opt_text_row(const char *id, const char *label, const char *value, const char *note, const char *desc,
                 bool movable);
// The same row with a colour box behind its value.
int opt_swatch_row(const char *id, const char *label, const char *value, const char *desc, ImU32 color);
// The switch, the title and the paragraph with the caller's own words, for the cheats of a cheat file. The switch does not know
// what it switches: true means the player wants the other state, and the caller sees to it. value replaces the words On and
// Off. With a TOTK_ name as its id the row is greyed out while the environment sets that name.
bool opt_toggle_text(const char *id, const char *label, const char *desc, bool on, const char *value = nullptr);
void opt_group_text(const char *title);
void opt_text_str(const char *text, bool warn = false);
// Something the caller draws itself (a graph, a colour field), placed and found like a row: draw it only when this is true.
bool opt_area(const char *id, const char *label);
// For the ImGui item just drawn in an area: its description while the mouse is on it.
void opt_custom_item(const char *id, const char *label, const char *desc);
// A number between lo and hi. Left and right change it by step, and by ten steps when they are held; fmt is its printf format.
// The keyboard can type a value in: Enter, a click on the value or a digit typed while the row is selected (a
// controller's A steps it, as before).
// note as for opt_choice. fallback names the setting that counts as long as key is not set, so the row shows that one's value
// until the player changes it. Going back to that value takes key out of totk.ini again, and "default" is then the
// fallback's when key has no default.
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

// The table of the key bindings (ui/binds_page.cpp): a line of column titles, then rows of a label and three cells, each of
// which the cursor can stand on. key is the setting without TOTK_; "<key>#<0, 1 or 2>" is a cell's name for opt_focus_key. A
// cell that is not enabled is grey and passed over. note, or NULL, comes after the description. A row returns -1, or the
// cell that was chosen (A, Enter, a click), or 10 plus the cell that was cleared (Delete, Backspace, the controller's top button).
void opt_bind_header(UiTextId c0, UiTextId c1, UiTextId c2);
int opt_bind_row(const char *key, const char *label, UiTextId desc, const char *const cells[3], const bool enabled[3],
                 const char *note = nullptr);

// Writing totk.ini waits until the changes have stopped for a moment, or a held slider would write it for every picture.
// The menu calls opt_save_tick for each picture, with force when it closes. 1: something still waits to be written.
int opt_save_tick(int force);
// For whoever changes a setting without a row: it is written like the others.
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
