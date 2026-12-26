// The game's resource size table, System/Resource/ResourceSizeTable.Product.<n>.Nin_NX_NVN.rsizetable.zs. Before the
// game loads a resource it makes a heap of the size the table gives for it, so a mod's file that outgrew the original
// needs a larger entry, and one the game lacks needs its first. rom_sizes.c builds the table a start with mods serves.
//
// Three groups of calls: the table itself, the entry a changed file needs, and both applied to a whole pack.
#pragma once
#include <stddef.h>
#include <stdint.h>

// ---- the table
typedef struct Restbl Restbl;
Restbl *restbl_parse(const uint8_t *data, size_t n);         // from its decompressed bytes; NULL when they are not one
void restbl_free(Restbl *t);
uint8_t *restbl_write(const Restbl *t, size_t *n);           // the bytes again, malloc'd; NULL without memory
// The name a file goes by in the table: its RomFS path less a last .zs or .mc. Returns buf.
const char *restbl_key(const char *path, char *buf, size_t n);
int restbl_get(const Restbl *t, const char *key, uint32_t *size);   // 1 and *size when key has an entry
// Entries only ever grow. Each call returns how many it changed.
int restbl_raise(Restbl *t, const char *key, uint32_t size);
int restbl_merge(Restbl *t, const Restbl *base, const Restbl *shipped);   // the entries where shipped exceeds base
int restbl_take(Restbl *t, const Restbl *from, const char *const *keys, size_t n);   // from's entries of these keys

// ---- the entry a file needs. Sizes are decompressed ones.
// For a file the game has no entry for, by its type and size; 0 for a type that is streamed and never listed.
uint32_t restbl_estimate(const char *key, uint64_t size);
// For a file listed with entry whose size went from was to now; never below entry. packed: both are the sizes of .mc
// files, which say little about the memory behind them, so the entry grows in proportion.
uint32_t restbl_grow(const char *key, uint32_t entry, uint64_t was, uint64_t now, int packed);
// The decompressed size of a .zs file of size bytes, from its first head_n bytes: what the frame states, four times
// the size when it states none, size itself when it is no zstd frame.
uint64_t restbl_zs_size(const uint8_t *head, size_t head_n, uint64_t size);

// A mesh codec file (.mc) states its unpacked size, rounded up to 4 KiB, in its first RESTBL_MC_HEAD bytes;
// restbl_mc_size is 0 when p is no such header. restbl_grow_mc raises want, the entry guessed from the packed sizes, to
// what the unpacked size now needs: the growth over the game's own copy (unpacked to was), or the type's estimate when
// the game has none (was 0). want stays when now is 0.
#define RESTBL_MC_HEAD 12
uint64_t restbl_mc_size(const uint8_t *p, size_t n);
uint32_t restbl_grow_mc(const char *key, uint32_t entry, uint32_t want, uint64_t was, uint64_t now);

// The items of a BYML table (array items and hash entries, nested ones too); 0 when p is none this reads.
// restbl_grow_byml raises grown for a .byml or .bgyml that gained items: its heap holds an object per item, so the
// entry grows with their number and a quarter more.
uint64_t restbl_byml_nodes(const uint8_t *p, size_t n);
// 0 (TOTK_RESTBL_BYML_ITEMS=0, a test switch) leaves restbl_grow_byml at grown, to reproduce a heap running out.
extern int restbl_byml_items;
uint32_t restbl_grow_byml(const char *key, uint32_t entry, uint32_t grown, const uint8_t *old, size_t old_n,
                          const uint8_t *now, size_t now_n);

// ---- packs. The game loads each member of a pack (a SARC archive) as a resource with an entry of its own.
// restbl_pack_wants lists the entries the members of mod need against the game's table base and the game's copy orig
// (NULL when it has none); it changes nothing, so packs can be read on several threads. restbl_wants_apply then raises
// them in t, one pack after the other, and returns how many rose, each told to note.
typedef struct { char *keys; uint32_t *at, *want; size_t n, cap, keys_n, keys_cap; } RestblWants;   // keys + at[i]
typedef void RestblNote(const char *key, uint32_t was, uint32_t now, void *ctx);
int restbl_pack_wants(const Restbl *base, const uint8_t *mod, size_t mod_n, const uint8_t *orig, size_t orig_n,
                      RestblWants *w);   // 0, or -1 with w empty when a pack is no archive or memory ran out
int restbl_wants_apply(Restbl *t, const RestblWants *w, RestblNote *note, void *ctx);
void restbl_wants_free(RestblWants *w);
