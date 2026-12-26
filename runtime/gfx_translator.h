// The translator, totk_xlate (tools/xlate): a program of its own that runs beside the game and answers one line of JSON
// per shader. Processes of it are started when they are needed and stay for the next request. Whoever asks waits for one
// that is free, and for its answer: give the guest's core up first (kern_core_away).
#pragma once
#include "gfx_program.h"

void gfxtr_open(const char *program);            // its path, or "": there is none
void gfxtr_host(const GfxHost *h);               // what the device needs, in every request from now on
int gfxtr_most(void);                            // processes at a time while the game runs (TOTK_XLATE_PROCS, 2)
void gfxtr_limit(int n);                         // as many instead, until 0 is given

// What to ask: p with a (NULL: no answers), whose code lies in the file at code, into key's .spv and .res.json in folder.
// For free(); NULL: no memory.
char *gfxtr_request(const GfxProgram *p, const GfxShaderAnswers *a, const uint8_t key[32], const char *code, const char *folder);
// One line there and one back, as much of it as there is room for: "ok ..." or "fail <why>". A process that ends instead
// is replaced once. 0: no answer.
int gfxtr_ask(const char *line, char *reply, size_t cap);
uint64_t gfxtr_asked(void);                      // lines sent
