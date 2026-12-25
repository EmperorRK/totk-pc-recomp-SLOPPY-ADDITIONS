// What a render target of the game comes to: which part of which image, seen as what format, and what all targets
// together make of a pass. Decisions only: nothing is recorded here.
#pragma once
#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_exec.h"

// Target of slot colour (depth 0) or depth (1): t with the view v (NULL: the texture as it is), img its image or NULL.
// *o has no image when nothing can be drawn there (the reason is logged once).
// scan: only look, for the state scan of a chunked replay. 1: recording it will make an image, which the scan cannot
// know; *o is empty then.
int target_of(const tex_t *t, const view_t *v, const VkTexImage *img, int depth, int scan, VkExecTarget *o);

// ex->color and ex->depth hold the targets of a pass: its size, layers, samples and formats, for the pass and for the
// pipelines (VkPipeState), with pipe_gen and ans_ok moved on where they changed.
void target_pass(VkExec *ex, uint32_t slots);

// Once for each reason.
#define SAY_ONCE(...) do { static int32_t said_; if (!plat_xchg32(&said_, 1)) rt_log("vk: " __VA_ARGS__); } while (0)
