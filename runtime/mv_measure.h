// How well motion vectors explain two pictures of a scene, one frame apart. Numbers in, numbers out: vk_mvcheck.c gets the
// pictures off the GPU, tests/mv_measure_test.c makes them up.
//
// A vector leads from a pixel to where its content was in the frame before, both without the jitter; the pictures have
// it, so `shift`, the earlier jitter less the later, comes on top. The difference of two luminances is |a - b| / (a + b).
//
// - Warp: each pixel against the earlier picture where the vector leads. New light and what was hidden before cost every
//   guess the same, so the guesses are to be compared with each other. Right vectors give the least; when another guess
//   does, it says what is wrong with them: half of the object's part, the other sign, an axis turned round.
// - Match: at a pick of pixels, where a patch of the picture really was. That is a measurement which owes nothing to the
//   vectors, exact to parts of a pixel; pixels the camera alone moves tell how exact.
// - Trail: the upscaler's picture against the frame it is made from. Where something moves by itself it is further off than
//   elsewhere when old colours are dragged along; the two are compared as a ratio, which holds between runs.
#ifndef MV_MEASURE_H
#define MV_MEASURE_H
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t w, h;
    const float *now, *before;              // luminance
    const float (*camera)[2], (*all)[2];    // vectors in pixels: the camera's part, and with what moves by itself
    float shift[2];
    const float *shown;                     // the upscaler's picture, shown_w x shown_h; NULL: none
    uint32_t shown_w, shown_h;
    float jitter[2];                        // of this frame
} MvPictures;

typedef struct { double sum; uint64_t n; } MvMean;
double mv_mean(const MvMean *m);            // NaN: of nothing

// Guesses at the vectors. For every pixel, then for those of objects: the object's part is what `all` adds to `camera`.
enum { MV_STILL, MV_CAMERA, MV_ALL, MV_ALL_BACK, MV_ALL_BARE, MV_EVERY_N };      // BACK, BARE: the shift the other way, and none
enum { MV_O_NONE, MV_O_AS_IS, MV_O_BACK, MV_O_HALF, MV_O_MORE, MV_O_TWICE, MV_O_TURN_X, MV_O_TURN_Y, MV_OBJECT_N };
extern const char *const mv_every_name[MV_EVERY_N], *const mv_object_name[MV_OBJECT_N];

// How far vectors were from what was measured, in bins of MV_BIN pixels; the last one takes all beyond.
enum { MV_BINS = 600 };
#define MV_BIN 0.05f
typedef struct { uint32_t bin[MV_BINS], n; } MvSpread;
float mv_spread_at(const MvSpread *s, double part);     // that part of them is below; NaN: of nothing
enum { MV_OFF_CAMERA, MV_OFF_ALL, MV_OFF_FLOOR, MV_OFF_N };      // objects by either vector, and what the camera alone moves

typedef struct {
    uint64_t pixels, objects, wild;         // measured; moving by themselves; whose camera vector is no number or beyond 256
    double camera_way;                      // mean length of the camera's vectors
    MvMean every[MV_EVERY_N], object[MV_OBJECT_N];
    MvSpread off[MV_OFF_N];
    uint32_t tried, nearer;                 // object pixels looked for, and found where `all` is nearer than `camera`
    double along, square;                   // along / square: how long the object's part should be, 1 when right
    uint32_t lost, box[4];                  // `all` is over 1.5 px off and `camera` nearer: how many, x0 y0 x1 y1
    MvMean trail[2];                        // 0: moves with the camera, 1: by itself
} MvMeasure;

int mv_measure(const MvPictures *p, MvMeasure *m);      // 0: too small
int mv_best_object(const MvMeasure *m);                 // the guess with the least difference, -1: no objects
void mv_measure_add(MvMeasure *sum, const MvMeasure *m);
int mv_measure_text(const MvMeasure *m, char *to, size_t room);
#endif
