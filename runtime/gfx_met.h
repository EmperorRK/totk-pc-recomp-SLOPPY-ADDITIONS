// The shaders the game asked for, kept from run to run, so that they can be made before it asks again. Three files
// beside pipeline-keys.bin, each with a head of 16 bytes (name, version, bytes per record or 0) and then records:
//   shader-answers.bin   "TOTKSANS": u32 stage, code hash, input id, the answers packed, u8 priority. One per input id.
//   shader-programs.bin  "TOTKSPRG": u32 stage, u32 length, u32 c1 length, code hash, control section, code, c1. One per
//                        code hash, and on the disk before the answers that need it. This is the game's own code.
//   shader-prepared.bin  "TOTKSPRP": u8 stage, u8 priority, u16 0, input id. What an installer made ahead, most wanted first.
// tools/prepare_shaders.py writes the first two as well (seed-*.bin), with no input ids: only the translator can tell them.
#pragma once
#include "gfx_program.h"

typedef struct { uint8_t iid[32]; uint8_t stage, prio; } GfxWarmEnt;   // an input id and how soon it is wanted, 0 first

typedef struct {
    uint32_t stage, priority, length, c1_len;
    const uint8_t *code_hash, *input_id, *answers;       // 32, 32 and GFXPR_ANSWERS bytes
    const uint8_t *control, *code, *c1;
} GfxMet;

void gfxmet_open(const char *beside);                    // a file in the folder. What is noted before this is not kept
void gfxmet_note(const GfxMet *m);                       // any thread; does nothing for an input id there is already
void gfxmet_write(void);                                 // what was noted since

typedef struct { uint8_t *answers, *programs; size_t n, n_programs; void *index; } GfxMetList;
int gfxmet_load(GfxMetList *l, const char *answers, const char *programs);   // 0: one of the files is not there
int gfxmet_load_own(GfxMetList *l);                      // those of gfxmet_open; 0 also before it
int gfxmet_at(const GfxMetList *l, size_t i, GfxMet *m); // 0: its program is missing
void gfxmet_unload(GfxMetList *l);

int gfxmet_prepared_write(const char *dir, const GfxWarmEnt *e, size_t n);
size_t gfxmet_prepared(const char *dir, GfxWarmEnt **e); // for free()
size_t gfxmet_all(GfxWarmEnt **e);                       // for free(): each input id once, those met first (priority 0),
                                                         // then those prepared (1 and up). None before gfxmet_open
