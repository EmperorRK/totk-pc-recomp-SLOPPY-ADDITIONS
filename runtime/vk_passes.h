// The passes of the replay: which targets the game set, when a pass over them opens and closes, the barrier between
// passes, and clears. The parts every other file uses are in vk_exec.h (vk_exec_pass_begin and the functions after it).
#pragma once
#include "vk.h"
#include "vk_exec.h"

void passes_open(void);                                  // before the first submission: the settings
int passes_set(VkExec *ex, const p_set_rt *targets);     // OP_SET_RT into ex->rt; 1 when they are others than before
// The images behind ex->rt, unless they were looked up since. scan: for the state scan of a chunked replay, which makes
// nothing; 1 when the chunk that records this point will make an image (target_of).
int passes_resolve(VkExec *ex, int scan);
void passes_barrier(VkExec *ex, int bits);               // OP_BARRIER
void passes_clear_color(VkExec *ex, const p_clear_color *c);
void passes_clear_depth(VkExec *ex, const p_clear_ds *c);
