// The game's inline updates of its uniform blocks (OP_UPDATE_UB): when they reach the real buffers, and what the draws
// between them read. One submission at a time; chunks of one (VkExec.chunked) take the scan's list instead.
#pragma once
#include "nvn_rec.h"
#include "vk.h"
#include "vk_exec.h"

void vkub_update(VkExec *ex, const p_update_ub *u);

// 1 and *out: this submission has newer bytes for some of [addr, addr+n) than the real buffer, and out has them all.
// It answers the same as long as vkub_gen does, for the rest of the command buffer.
int vkub_bind(VkExec *ex, uint64_t addr, uint64_t n, uint64_t align, VkDescriptorBufferInfo *out);
uint64_t vkub_gen(void);

// Before a shader writes [addr, addr+n): what the game wrote there earlier must not land on top of it.
void vkub_before_write(VkExec *ex, uint64_t addr, uint64_t n);

// Also here: vk_exec_ub_flush, vk_exec_ub_pending, vk_exec_ub_foreign, vk_exec_ub_perf (vk_exec.h) and
// vk_exec_upd_read (coop_core.h).
