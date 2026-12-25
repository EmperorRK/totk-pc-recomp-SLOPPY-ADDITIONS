// Shared by the system overrides: runtime/ov_system.c, ov_input.c and ov_gfx.c, and their probe.
// oe_push_message, oe_set_focus and ov_nv_state are in gfx.h (the window posts focus messages, the NVN layer
// allocates through the recorded callbacks).
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "gfx.h"

// ---- ov_system.c
int ov_handheld(void);                     // TOTK_OPERATION_MODE=handheld (default docked); fatal on another value
const char *ov_language(void);             // the game's language, a Switch language code ("en-US", "zh-Hans", ...)
int ov_pt_br_pack_path(char *buf, size_t n);   // 1 when pre-1.4.3 has <exe_dir>/romfs-pt-br/Mals/EUen.Product.121.sarc.zs
int ov_pt_br_pack_active(void);            // 1 when that imported 1.4.3 PT-BR pack is present and Portuguese is selected
const char *ov_shared_font_dir(char *buf, size_t n);   // TOTK_SHARED_FONTS, else <romfs>/../../firmware/shared-fonts
uint64_t ov_bfttf_size(const uint8_t *p, uint64_t len); // decoded font size of a BFTTF image, 0 if it is not one
