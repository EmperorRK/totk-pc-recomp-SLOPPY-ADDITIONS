// Is a uniform block the same object's as another one, a frame later? Asked before a draw is moved by the difference: the
// block found for last frame (vk_mvprev.c) can be another object's, and then the motion would be made up.
#pragma once
#include <stddef.h>

typedef enum { LBK_OTHER, LBK_SAME, LBK_MOVED } LbkAnswer;

// How far each word may have moved. The rules for matrices take the block for 3x4 matrices in a row: in every four words
// three of rotation and scale, then one of place.
typedef enum {
    LBK_WORDS,      // anything: a tenth of its value, but at least 1 and at most 4
    LBK_TURNED,     // matrices, one of two that could be it: turned any way, its place a tenth, at least 1 and at most 16
    LBK_PLACED,     // matrices, nothing else could be it: its place 1000, the rest whatever it is
} LbkRule;

// bytes: a multiple of 4. Words that are not ordinary floats in both blocks (integers, zeros) never speak against it.
LbkAnswer lbk_compare(const void *now, const void *then, size_t bytes, LbkRule rule);
