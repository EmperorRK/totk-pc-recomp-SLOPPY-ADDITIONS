// The vertex streams of draws. A stream is looked up again only when its range or the memory under it changed, and bound
// only when that gave another buffer. Streams a draw does not read stay as they are.
#pragma once
#include "vk.h"
#include "vk_exec.h"

enum { VST_N = VK_PIPE_ZERO_BINDING + 1 };
typedef struct { VkBuffer buffer[VST_N]; VkDeviceSize offset[VST_N], size[VST_N], stride[VST_N]; } VkStreamSet;

typedef struct VkStreams VkStreams;
VkStreams *vst_new(int keep);           // 0: every stream is looked up for every draw, 2: and the kept one compared
void vst_forget(VkStreams *v);          // a new command buffer, or the bound state was replaced

// Leaves the streams of ex in ex->cb, those in reads at least. What changed since the last call is in ex->dirt.vbuf.
void vst_bind(VkStreams *v, VkExec *ex, uint32_t reads);
// Other bytes for one of them, for this draw only.
void vst_lend(VkStreams *v, VkExec *ex, int stream, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size);
uint32_t vst_lent(const VkStreams *v);  // since the last vst_bind
const VkStreamSet *vst_bound(const VkStreams *v);
uint64_t vst_wrong(const VkStreams *v);
