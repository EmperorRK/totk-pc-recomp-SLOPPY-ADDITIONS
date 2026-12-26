// Shaders that crashed the graphics driver while they were built ahead of the game. A crash inside the driver ends the
// process, so each thread writes down in shader-prepare-journal.bin what it hands to the driver. A journal that is still
// there at the next start names what was being built at the crash, and it goes to shader-prepare-skip.txt with the GPU and
// its driver: with these it is not built ahead any more, only when a draw needs it.
#pragma once
#include "vk.h"

enum { VKCL_SLOTS = 64 };                       // threads of a preparation
void vkcl_open(const char *dir, const VkPhysicalDeviceProperties *gpu);     // the journal and the list there; once
int vkcl_listed(const uint8_t id[32]);
void vkcl_begin(const char *dir);               // a new journal, after vkcl_open
void vkcl_at(int slot, const uint8_t id[32], int stage);        // id NULL: the driver came back
void vkcl_end(const char *dir);                 // all came back: no journal
