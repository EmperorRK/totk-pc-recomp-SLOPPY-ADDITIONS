// HDR output, between its files: vk_hdr.c (settings, display, which picture is shown), vk_hdr_shader.c (the game's
// shaders), vk_hdr_pass.c (the passes of the present) and vk_hdr_srgb.c (pictures for people without HDR). What the rest of
// the renderer calls is in vk.h.
#pragma once
typedef struct { float peak, game, ui, hue; } HdrNits;   // brightness in nits: the display's most, the game's white, the HUD's white; hue 0 to 1
HdrNits vk_hdr_nits(void);                                // from the settings, at once when they change; any thread
