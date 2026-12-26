// A colour picker for the settings menu's list: a field of hue across and lightness up for the mouse, and a row for each of
// lightness, vividness and hue, which a controller can step. Used for the online name (ui/coop_menu.cpp) and the placed
// lights (ui/menu.cpp).
#pragma once
#include <stdint.h>

// The ids and texts of its four rows. The texts must stay for the call only.
struct ColorPickerRows {
    const char *field, *light, *vivid, *hue;   // row ids ("##name_field"), as ui/menu_dock.inc lists them
    const char *field_label, *field_desc, *light_label, *light_desc, *vivid_label, *vivid_desc, *hue_label, *hue_desc;
    float def_light, def_vivid, def_hue;       // where the rows show "default"
    float dark;                                // percent: the lightness at the field's lower edge and the row's low end
    const char *sample;                        // a text shown in the colour on a dark label under the field, NULL none
};
// What a picker keeps between frames: the three values, which rounding to RRGGBB and back would make drift, and the
// field's colours. One for each picker, static and zeroed.
struct ColorPicker {
    enum { COLS = 48, ROWS = 14 };
    bool set, drawn;
    uint32_t shown;
    float light, vivid, hue, field_vivid;
    uint32_t field[ROWS + 1][COLS + 1];
};
// Draws the rows for *rgb (0xRRGGBB); true when the player changed it, and *rgb is the new colour then.
bool color_picker(ColorPicker *p, const ColorPickerRows &t, uint32_t *rgb, float scale);
