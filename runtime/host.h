// All that parts of the runtime use of each other. Each header below is about one subject; this one is for files that need several.
//
// An address of the game is the same number in the host, so its memory can be used directly. All of it is below 2^39, since the
// messages to services have no more bits for an address. The modules begin at 0x7000000000 (layout.h). memory.h has the rest.
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "boot.h"
#include "cpu.h"
#include "dispatch.h"
#include "frame_rate.h"
#include "game_files.h"
#include "hostfn.h"
#include "log.h"
#include "memory.h"
#include "modules.h"
#include "oom.h"
#include "patch_sets.h"
#include "perf.h"
#include "resolution.h"
#include "threads.h"

#define RT_RESULT(module, description) ((uint32_t)(description) << 9 | (uint32_t)(module))   // how the Switch numbers its errors
void rt_sha256(const void *data, size_t n, uint8_t out[32]);

// ---- services (ipc.c and others)
int ipc_svc(Cpu *c, uint32_t number);                  // 1 if it is one for services
void ipc_handle_closed(int kind, void *object);        // the last handle to a session or a transfer memory was closed
void fs_init(void);                                    // the game's files; more than once does no harm
void account_uid(uint64_t out[2]);                     // the player's account, always the same one for a profile
uint32_t fs_save_commit_count(void);                   // how often the game saved, and loaded (save_live.c)
uint32_t fs_save_load_count(void);

// ---- between two frames, on the game's thread that presents them
void movie_tick(Cpu *c);
void coop_tick(Cpu *c);

// ---- on the screen
int gfx_world_to_screen(const float world[3], float out[2], float *distance);   // out: parts of the window's size; 0 behind the camera
int gfx_camera_view(float eye[3], float ahead[3]);     // where the camera stands and the way it looks in the world; 0 without one
void menu_toast(int text, int ms);                     // a line at the top for a moment, one of ui_text.h
void menu_toast_value(int text, double value, int ms);   // with a number or a name in it
void menu_toast_name(int text, const char *name, int ms);
