// Dear ImGui's Vulkan back end on the game's device. The present path only.
#pragma once
#include "ui/menu.h"

bool menu_backend_up(const MenuTarget &t);   // ready for images of t's format, starting it when needed; false: it cannot start
bool menu_backend_ready(void);
