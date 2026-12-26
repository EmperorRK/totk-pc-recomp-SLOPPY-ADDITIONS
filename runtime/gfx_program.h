// What the game asks the translator for, and the names that go with it. A request is a program (stage, control section,
// code, c1 constants) and the answers to what the translator may ask about the state it is drawn with. Most answers are
// never asked for, so per program there is a use: the ones that matter. Names, all of them SHA-256:
//   code hash    u32 stage, control section, u64 length, code, u32 c1 length, c1
//   input id     "TKSI", u32 1, code hash, the answers packed, all outside the use 0. The same under every translator
//   cache key    "TKSK", u32 4, translator, input id: names .spv and .res.json (gfx_store.h)
//   working key  "TKSP", u32 4, translator, code hash, all answers packed: until the first translation told the use
//   use name     "TKSU", translator, code hash: names .use, which is "TKUM", u32 1, u32 slots, attrs, fouts
// translator is TOTK_XLATE_ID, or what tools/build_xlate.py wrote into totk_xlate.id, or the hash of the program; for a
// device it must write other code for, hashed again with that. Shaders of another one are thus never found, and need no
// clearing. A .in file, named by the input id, has the whole request, for the next translator:
//   "TKSI", u32 1, stage, length, c1 length, size of GfxShaderAnswers; that, control section, code, c1.
#pragma once
#include "gfx.h"

enum { GFXPR_CONTROL = 0x880, GFXPR_ANSWERS = 147 };     // bytes of a control section, and of packed answers

typedef struct {
    int stage;                                           // GFX_STAGE_VS, _FS or _CS
    uint32_t length, c1_len;                             // code includes c1, unless the caller has another
    const uint8_t *control, *code, *c1;
    uint8_t hash[32];
} GfxProgram;
typedef struct { uint32_t slots, attrs, fouts; } GfxUse; // textures and images, vertex inputs, fragment outputs; a bit each
typedef struct { int float64, zero_locals; uint32_t sbuf_align, subgroup[3], gather_bits; } GfxHost;     // gfx_shader_set_host

void gfxpr_open(const char *translator);                 // the path of the program, or "". After gfxst_open
void gfxpr_host(const GfxHost *h);                       // before anything is named

const char *gfxpr_make(GfxProgram *p, int stage, const uint8_t *control, const uint8_t *code, uint64_t size, const uint8_t *c1);    // c1 may be NULL. What is wrong, or NULL
void gfxpr_pack(const GfxShaderAnswers *a, uint8_t out[GFXPR_ANSWERS]);         // a may be NULL here and below: all 0
void gfxpr_unpack(const uint8_t in[GFXPR_ANSWERS], GfxShaderAnswers *a);

void gfxpr_input_id(const GfxProgram *p, const GfxShaderAnswers *a, const GfxUse *u, uint8_t id[32]);
void gfxpr_key(const uint8_t id[32], uint8_t key[32]);
void gfxpr_working_key(const GfxProgram *p, const GfxShaderAnswers *a, uint8_t key[32]);

int gfxpr_use(const uint8_t code_hash[32], GfxUse *u);   // 0: not known
void gfxpr_use_is(const uint8_t code_hash[32], const GfxUse *u, int write);
void gfxpr_forget(void);                                 // the uses in memory; for tests

int gfxpr_keep(const uint8_t id[32], const GfxProgram *p, const GfxShaderAnswers *a);    // its .in file, unless there is one
uint8_t *gfxpr_kept(const uint8_t id[32], GfxProgram *p, GfxShaderAnswers *a);           // the file, which p points into, for free(); NULL: none
