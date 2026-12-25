// The game's resource size table (restbl.c): System/Resource/ResourceSizeTable.Product.<n>.Nin_NX_NVN.rsizetable.zs, a
// zstd-compressed RESTBL. The game sizes the buffer it loads a file into from the file's entry, so a mod file larger
// than the original needs a larger entry, and a file a mod adds needs one of its own. romfs.c merges the tables the
// mods ship and raises the entries of the files they serve (romfs.c restbl_overlay).
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct Restbl Restbl;

// The table of a decompressed RESTBL (copied); NULL when it is not one.
Restbl *restbl_parse(const uint8_t *data, size_t n);
void restbl_free(Restbl *t);
// The table's key of a RomFS path: the path without a trailing .zs or .mc, into buf.
const char *restbl_key(const char *path, char *buf, size_t n);
// 1 with *size when key has an entry.
int restbl_get(const Restbl *t, const char *key, uint32_t *size);
// The entry of key raised to size (added when missing); 1 when the table changed.
int restbl_raise(Restbl *t, const char *key, uint32_t size);
// Every entry of shipped larger than base's (or missing from base) raised in t; the number of entries raised.
int restbl_merge(Restbl *t, const Restbl *base, const Restbl *shipped);
// Each entry of from whose key one of keys[0..n) names, raised in t; the number raised.
int restbl_take(Restbl *t, const Restbl *from, const char *const *keys, size_t n);
// The table as a decompressed RESTBL (malloc'd); NULL when out of memory.
uint8_t *restbl_write(const Restbl *t, size_t *n);

// The entry a file of the key's type and decompressed size needs when the game has none for it; 0 for a type the
// table never lists (streamed sound and video).
uint32_t restbl_estimate(const char *key, uint64_t size);
// The entry of a file the game lists with `entry` for its own copy of old bytes, now new bytes: raised by the growth
// times the type's factor, never lowered. scaled: the sizes are compressed ones (a mesh codec .mc file), whose entry
// grows in proportion.
uint32_t restbl_grow(const char *key, uint32_t entry, uint64_t old, uint64_t new_size, int scaled);

// A mesh codec file (.mc): its header records the unpacked size, rounded up to 4 KiB, which the compressed one tells
// little about. restbl_mc_size reads it from the file's first RESTBL_MC_HEAD bytes, 0 when they are no such header.
// restbl_grow_mc: the entry `want` guessed from the compressed sizes (restbl_grow, restbl_estimate), raised to what the
// unpacked size `now` needs: entry plus the growth over the game's own copy, unpacked to `was`, or the estimate of the
// type when the game has none (was 0). `want` stays when now is 0.
#define RESTBL_MC_HEAD 12
uint64_t restbl_mc_size(const uint8_t *p, size_t n);
uint32_t restbl_grow_mc(const char *key, uint32_t entry, uint32_t want, uint64_t was, uint64_t now);

// The items of the BYML table p[0..n) (array items and hash entries, nested ones included); 0 when p is no BYML table
// this reads. restbl_grow_byml: the entry `grown` (restbl_grow's) raised to entry times the growth of that count when
// the key names a BYML resource (.byml, .bgyml) that gained items, whose heap holds one object per item (and a quarter
// more of that growth).
uint64_t restbl_byml_nodes(const uint8_t *p, size_t n);
// restbl_byml_items 0 (TOTK_RESTBL_BYML_ITEMS=0, a test switch) leaves restbl_grow_byml at `grown`: the size from
// bytes alone, as before item counting, to reproduce a mod's resource heap running out.
extern int restbl_byml_items;
uint32_t restbl_grow_byml(const char *key, uint32_t entry, uint32_t grown, const uint8_t *old, size_t old_n,
                          const uint8_t *now, size_t now_n);

// The members of the SARC archive p[0..n): each(name, data, size, ctx) for every named member, in the archive's order.
// 0 when p is not a SARC archive or a member lies outside it.
typedef void RestblMember(const char *name, const uint8_t *data, size_t size, void *ctx);
int restbl_sarc_each(const uint8_t *p, size_t n, RestblMember *each, void *ctx);

// A pack (Pack/**/*.pack.zs, decompressed: a SARC archive) whose members the game loads as resources of their own, each
// sized by its own entry. The entries of a mod's pack `mod` raised in t against the game's table `base` and the game's
// copy of the pack `orig` (NULL for a pack the game lacks): a member that grew by restbl_grow, a member the game's copy
// lacks by restbl_estimate, the others left as they are. note(key, entry before, entry after, ctx) for each raised
// entry. The number raised; -1 when either pack is not a SARC archive.
typedef void RestblNote(const char *key, uint32_t was, uint32_t now, void *ctx);
int restbl_pack_raise(Restbl *t, const Restbl *base, const uint8_t *mod, size_t mod_n, const uint8_t *orig,
                      size_t orig_n, RestblNote *note, void *ctx);

// restbl_pack_raise in two steps, so the packs can be read on several threads and their entries raised in one order:
// restbl_pack_wants reads only base and the packs and lists in w each member entry restbl_pack_raise would raise to
// (key and size, in the pack's order; -1 when either pack is not a SARC archive, w then empty), restbl_wants_apply
// raises them in t the way restbl_pack_raise does and returns the number raised.
typedef struct { char *keys; uint32_t *at, *want; size_t n, cap, keys_n, keys_cap; } RestblWants;
int restbl_pack_wants(const Restbl *base, const uint8_t *mod, size_t mod_n, const uint8_t *orig, size_t orig_n,
                      RestblWants *w);
int restbl_wants_apply(Restbl *t, const RestblWants *w, RestblNote *note, void *ctx);
void restbl_wants_free(RestblWants *w);

// restbl_probe.c, part of --probe-mods: the number of failed checks.
int restbl_probe(void);
