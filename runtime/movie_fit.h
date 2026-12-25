// Turns a decoded movie frame (three planes: brightness, and two of colour at half the size) into the frame the game
// takes: NV12, the brightness and then the colour pairs, without gaps between the rows.
//
// The game draws that frame over its whole picture. On an output of another shape than the movie's it would be
// stretched, so the picture can be made narrower or lower inside its frame, with black beside it: stretched again it
// has its own shape.
#pragma once
#include <stdint.h>

typedef struct MovieFit MovieFit;

// For movies of w x h (both even). out_w x out_h is the output whose shape counts; 0 x 0 leaves the picture as it is.
// NULL: out of memory.
MovieFit *movie_fit_new(int w, int h, unsigned out_w, unsigned out_h);
void movie_fit_free(MovieFit *f);
// The size of the picture inside the frame; 1 when that is smaller than the frame.
int movie_fit_size(const MovieFit *f, int *w, int *h);
void movie_fit_frame(MovieFit *f, const uint8_t *const plane[3], const int stride[3], uint8_t *nv12);
