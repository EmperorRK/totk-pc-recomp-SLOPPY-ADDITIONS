// For the files that show and edit settings: here cfg_value and its kin mean the player's own value, not what the
// effects bypass (cfg.h cfg_effects_bypass) or a look preset (cfg_overlay_set) makes the renderer read meanwhile. Without it, the menu opened during a
// bypass would show every effect as off and write that back when a row is changed. Include it after cfg.h. What the
// renderer reads right now is still there as (cfg_value)("..."), with the name in parentheses.
#pragma once
#define cfg_value(key) cfg_stored(key)
#define cfg_int(key) cfg_stored_int(key)
#define cfg_double(key) cfg_stored_double(key)
#define cfg_bool(key) cfg_stored_bool(key)
