// The files of the shader cache. Each has a kind and a name of 32 bytes, and lies in one of two places: by itself, as
// <folder>/<name in hex><ending>, or with all others in <folder>/shader-cache.pack, which tools/pack_shader_cache.py makes
// of them. The game only reads the pack; what it writes lies by itself until the tool runs again.
//   shader-cache.pack  "TKSPACK1", u32 count, u32 0; per file, sorted by kind and name: name, u32 kind, u32 size,
//                      u64 where its bytes begin; then the bytes. All numbers little endian.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { GFXST_SPIRV = 1, GFXST_REFLECTION, GFXST_USE, GFXST_INPUTS };     // .spv, .res.json, .use, .in (in the folder "in")
enum { GFXST_PACKED = 1, GFXST_LOOSE = 2, GFXST_ANY = 3 };               // any: the pack is looked in first

void gfxst_open(const char *dir);        // once, before all others. A pack that is not whole counts as none
const char *gfxst_dir(void);             // "": no cache

// All from any thread, also at once.
uint8_t *gfxst_read(int kind, const uint8_t name[32], int where, uint64_t *size);    // for free(), with a 0 after it; NULL: none, or empty
int gfxst_has(int kind, const uint8_t name[32]);
int gfxst_write(int kind, const uint8_t name[32], const void *data, size_t size);    // whoever looks finds all of it or nothing
void gfxst_path(int kind, const uint8_t name[32], char *out, size_t cap);            // where it lies by itself

uint8_t (*gfxst_names(int kind, size_t *n))[32];                                     // for free(): every one, once
// All files of a kind, a name possibly twice: packed and then by itself. data is only good during the call.
void gfxst_read_all(int kind, void (*cb)(const uint8_t name[32], const uint8_t *data, uint64_t size, void *ctx), void *ctx);

void gfxst_hex(const uint8_t name[32], char out[65]);
int gfxst_unhex(const char *hex, uint8_t name[32]);                                  // 1: 64 digits. What follows them is not looked at
