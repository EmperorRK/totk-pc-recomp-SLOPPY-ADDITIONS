// The toast: one short line at the top of the picture for a moment (menu_toast and its kin, ui/menu.h). The present path
// asks and draws.
#pragma once
#include "ui/menu.h"

bool toast_live(void);
void toast_draw(const MenuTarget *t, float scale);
