// Reads SARC archives: the packs, message archives and layout archives of the game, once decompressed.
//
//   Sarc a;
//   if (sarc_open(&a, data, size))
//       for (size_t i = 0; i < a.n; i++) { SarcFile f = sarc_at(&a, i); ... }
//
// sarc_open checks every member, so the loop needs no error path: an archive that is cut short is refused before the
// first member is used. Nothing is copied; the names and the data point into the caller's buffer.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct { const char *name; const uint8_t *data; size_t size; } SarcFile;   // name NULL: a member without one
typedef struct { const uint8_t *nodes, *names, *data; size_t n; } Sarc;

int sarc_open(Sarc *a, const uint8_t *p, size_t size);   // 0 when p is not a whole little-endian SARC archive
SarcFile sarc_at(const Sarc *a, size_t i);
// How many members have exactly this name; *f is the first of them.
size_t sarc_find(const Sarc *a, const char *name, SarcFile *f);
// Where in p the member lies and how long it is; 0 when there is none, or p is no archive.
int sarc_member(const uint8_t *p, size_t size, const char *name, size_t *at, size_t *n);
// each(name, data, size, ctx) for every named member in the archive's order; 0 when sarc_open refuses p, each is then
// never called.
int sarc_each(const uint8_t *p, size_t size, void (*each)(const char *name, const uint8_t *data, size_t size, void *ctx),
              void *ctx);
