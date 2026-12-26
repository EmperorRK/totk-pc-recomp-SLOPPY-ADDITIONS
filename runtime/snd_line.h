// Sample history for the sound effects: a line that keeps the last samples written to it and is read by age.
//
// The samples lie in one straight piece of memory, so a delayed block is a plain pointer and the effects' loops need no
// wrap-around. When the piece is full, the part still needed moves to its front, about once per `keep` samples.
#pragma once
#include <stddef.h>

typedef struct { float *mem; unsigned keep, room, end; } SndLine;   // the newest sample is mem[end - 1]
enum { SND_LINE_BLOCK = 256 };                                      // samples that one snd_line_room may ask for

void snd_line_init(SndLine *l, unsigned keep);                      // silence; reads may go `keep` samples back
void snd_line_free(SndLine *l);
void snd_line_compact(SndLine *l);

// Room for the next n samples (n <= SND_LINE_BLOCK). Pointers taken before this call are no longer valid. The caller
// fills them and counts them in with snd_line_wrote.
static inline float *snd_line_room(SndLine *l, unsigned n) {
    if (l->end + n > l->room) snd_line_compact(l);
    return l->mem + l->end;
}
static inline void snd_line_wrote(SndLine *l, unsigned n) { l->end += n; }

// The sample `age` samples before the next one to be written: age 1 is the newest.
static inline const float *snd_line_ago(const SndLine *l, unsigned age) { return l->mem + l->end - age; }
