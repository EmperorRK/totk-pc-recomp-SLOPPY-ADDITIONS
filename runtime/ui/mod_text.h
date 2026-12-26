// What the Mods page says about a mod under its name (ui/mod_text.cpp).
#pragma once
#include <string>

extern "C" {
#include "mods.h"
}

// The files it brings, whom it wins from and loses to, its cheats and its code, and why something of it is not used: one
// paragraph each, only those that apply.
std::string mod_description(const ModInfo &m);
