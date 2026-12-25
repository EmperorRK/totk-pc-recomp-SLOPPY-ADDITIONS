// The effects bypass: one key or gamepad button shows the game without any picture effect of the port, and the next
// press brings all of them back. The switching itself is cfg.c's (cfg_effects_bypass_set): every effect reads its
// setting through cfg_value and follows cfg_version, so they all drop out at the next frame and come back with the
// values they had. The state ends with the run.
#include "fx_bypass.h"

#include "cfg.h"
#include "host.h"
#include "ui/menu.h"
#include "ui_text.h"

void fx_bypass_toggle(void) {
    int on = !cfg_effects_bypass();
    cfg_effects_bypass_set(on);
    rt_log("effects: %s", on ? "all bypassed (the game's own picture)" : "back on");
    menu_toast(on ? UI_FX_BYPASS_ON : UI_FX_BYPASS_OFF, 1500);
}
