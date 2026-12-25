// The recorder thread (vk_rec.c). The Vulkan calls the replay makes into its command buffers are made by a thread of
// their own, in the same order: each call leaves its arguments in a queue (vk_callq.h) and returns. In the town on an
// RX 9070 the replay takes 17 % less time on its thread that way.
//
// A part of a submission is a command buffer from rec_begin to rec_end_cb, then handed over with rec_submit. The
// recorder begins, fills, ends and submits it, so a part never changes threads. That is not only tidy: on an RX 6700 XT
// (driver 26.10.1, issue #5) parts that another thread ended hung the GPU, or turned the scene green and white, as
// soon as a submission had more than one, although the two threads took proper turns. The submitting thread allocates
// from the part pool only while the recorder is idle (vk_sync.c claim_slot).
//
// Every vkCmd* of a file that includes vk.h goes through the wrappers declared here (the macros at the end); commands
// reached through a device function pointer have a rec_* function each. For the part being recorded they queue the
// call; for any other command buffer (uploads, the window, probes) they make it at once. A call the queue cannot carry,
// one with a pNext chain or very long lists, waits for the recorder and is then made on the calling thread.
//
// TOTK_VK_RECORDER=0 makes every call at once, the same calls in the same order; =ab does that in the A blocks
// (rt_ab), a part at a time.
#pragma once

// The submitting thread, sub_lock held. Begins cb for one submission and writes the breadcrumb `crumb` with number n
// (vk_crumbs.c; 0: none). fence: the value cb will signal.
void rec_begin(VkCommandBuffer cb, uint64_t fence, int crumb, uint64_t n);
// The end of part cb: the breadcrumb, then vkEndCommandBuffer. 1: the recorder does both, and rec_submit hands the part
// to it. 0: cb is not the recorder's; the breadcrumb is written and the caller ends cb.
int rec_end_cb(VkCommandBuffer cb, int crumb, uint64_t n);
// vkQueueSubmit2 of si under vk_queue_lock: by the recorder after a part it ended, else at once. si has the shape
// vk_sync.c submits: at most two command buffers and two signals, no wait, and at most Reflex's present ID as pNext. It
// returns before the recorder submits, so its answer is the first failure of an earlier submission, or VK_SUCCESS.
VkResult rec_submit(const VkSubmitInfo2 *si);
void rec_drain(void);              // the submitting thread: returns once the recorder has made every call so far
int rec_owns(VkCommandBuffer cb);  // cb's calls are queued: a call that goes past the wrappers needs rec_drain first
// Any thread but the recorder, before it takes the queue lock: returns once every submission handed to the recorder so
// far is on the queue. So the order on the queue stays the order of the calls (gfx_present.c vk_queue_lock).
void rec_queue_wait(void);
void rec_stats_log(void);          // TOTK_TRACE=perf: what the queue carried and who waited since the last call

// ---- commands reached through a device function pointer

void rec_push_tpl(PFN_vkCmdPushDescriptorSetWithTemplateKHR fn, VkCommandBuffer cb, VkDescriptorUpdateTemplate tpl,
                  VkPipelineLayout layout, uint32_t set, const void *data, uint32_t bytes);   // data: what tpl reads
void rec_push(PFN_vkCmdPushDescriptorSetKHR fn, VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout layout,
              uint32_t set, uint32_t n, const VkWriteDescriptorSet *w);
// vkUpdateDescriptorSetWithTemplate of a set that cb binds next, made by the recorder ahead of that bind, so the
// driver's work for it leaves the replay thread too. The set is fresh from cb's own pools and nothing else touches it.
void rec_set_tpl(PFN_vkUpdateDescriptorSetWithTemplate fn, VkCommandBuffer cb, VkDevice dev, VkDescriptorSet set,
                 VkDescriptorUpdateTemplate tpl, const void *data, uint32_t bytes);           // data: what tpl reads
void rec_vertex_input(PFN_vkCmdSetVertexInputEXT fn, VkCommandBuffer cb, uint32_t nb,
                      const VkVertexInputBindingDescription2EXT *b, uint32_t na,
                      const VkVertexInputAttributeDescription2EXT *a);
void rec_bool(PFN_vkCmdSetDepthClampEnableEXT fn, VkCommandBuffer cb, VkBool32 v);   // any command that takes one VkBool32
void rec_polygon_mode(PFN_vkCmdSetPolygonModeEXT fn, VkCommandBuffer cb, VkPolygonMode m);
void rec_blend_enable(PFN_vkCmdSetColorBlendEnableEXT fn, VkCommandBuffer cb, uint32_t first, uint32_t n, const VkBool32 *v);
void rec_blend_equation(PFN_vkCmdSetColorBlendEquationEXT fn, VkCommandBuffer cb, uint32_t first, uint32_t n,
                        const VkColorBlendEquationEXT *v);
void rec_write_mask(PFN_vkCmdSetColorWriteMaskEXT fn, VkCommandBuffer cb, uint32_t first, uint32_t n,
                    const VkColorComponentFlags *v);
// Transform feedback into one buffer range around a draw (vk_hwrt.c vk_hwrt_draw_begin, the ray tracing capture).
void rec_xfb_begin(PFN_vkCmdBindTransformFeedbackBuffersEXT bind, PFN_vkCmdBeginTransformFeedbackEXT begin,
                   VkCommandBuffer cb, VkBuffer buf, VkDeviceSize off, VkDeviceSize size);
void rec_xfb_end(PFN_vkCmdEndTransformFeedbackEXT fn, VkCommandBuffer cb);
void rec_pass_mark(VkCommandBuffer cb, uint32_t id, int end);   // vk_crumbs.c vk_pass_mark_cmd

// ---- vkCmd*

// Commands whose arguments are plain values, by their number: name, then the types.
#define REC_VALUES(V0, V1, V2, V3, V4, V5)                                                                             \
    V0(EndRendering)                                                                                                   \
    V1(SetCullMode, VkCullModeFlags)                                                                                   \
    V1(SetDepthBiasEnable, VkBool32)                                                                                   \
    V1(SetDepthCompareOp, VkCompareOp)                                                                                 \
    V1(SetDepthTestEnable, VkBool32)                                                                                   \
    V1(SetDepthWriteEnable, VkBool32)                                                                                  \
    V1(SetFrontFace, VkFrontFace)                                                                                      \
    V1(SetPrimitiveRestartEnable, VkBool32)                                                                            \
    V1(SetPrimitiveTopology, VkPrimitiveTopology)                                                                      \
    V1(SetRasterizerDiscardEnable, VkBool32)                                                                           \
    V1(SetStencilTestEnable, VkBool32)                                                                                 \
    V2(BindPipeline, VkPipelineBindPoint, VkPipeline)                                                                  \
    V2(DispatchIndirect, VkBuffer, VkDeviceSize)                                                                       \
    V2(EndQuery, VkQueryPool, uint32_t)                                                                                \
    V2(SetStencilCompareMask, VkStencilFaceFlags, uint32_t)                                                            \
    V2(SetStencilReference, VkStencilFaceFlags, uint32_t)                                                              \
    V2(SetStencilWriteMask, VkStencilFaceFlags, uint32_t)                                                              \
    V3(BeginQuery, VkQueryPool, uint32_t, VkQueryControlFlags)                                                         \
    V3(BindIndexBuffer, VkBuffer, VkDeviceSize, VkIndexType)                                                           \
    V3(Dispatch, uint32_t, uint32_t, uint32_t)                                                                         \
    V3(ResetQueryPool, VkQueryPool, uint32_t, uint32_t)                                                                \
    V3(SetDepthBias, float, float, float)                                                                              \
    V3(WriteTimestamp, VkPipelineStageFlagBits, VkQueryPool, uint32_t)                                                 \
    V3(WriteTimestamp2, VkPipelineStageFlags2, VkQueryPool, uint32_t)                                                  \
    V4(Draw, uint32_t, uint32_t, uint32_t, uint32_t)                                                                   \
    V4(DrawIndexedIndirect, VkBuffer, VkDeviceSize, uint32_t, uint32_t)                                                \
    V4(FillBuffer, VkBuffer, VkDeviceSize, VkDeviceSize, uint32_t)                                                     \
    V5(DrawIndexed, uint32_t, uint32_t, uint32_t, int32_t, uint32_t)                                                   \
    V5(SetStencilOp, VkStencilFaceFlags, VkStencilOp, VkStencilOp, VkStencilOp, VkCompareOp)

// Commands that end in a count and a list: name, the type of the list, then the types of the values before the count.
#define REC_LISTS(L0, L2, L3, L4)                                                                                      \
    L0(ExecuteCommands, VkCommandBuffer)                                                                               \
    L0(SetScissorWithCount, VkRect2D)                                                                                  \
    L0(SetViewportWithCount, VkViewport)                                                                               \
    L2(CopyBuffer, VkBufferCopy, VkBuffer, VkBuffer)                                                                   \
    L3(CopyBufferToImage, VkBufferImageCopy, VkBuffer, VkImage, VkImageLayout)                                         \
    L3(CopyImageToBuffer, VkBufferImageCopy, VkImage, VkImageLayout, VkBuffer)                                         \
    L4(CopyImage, VkImageCopy, VkImage, VkImageLayout, VkImage, VkImageLayout)                                         \
    L4(ResolveImage, VkImageResolve, VkImage, VkImageLayout, VkImage, VkImageLayout)

#define DECL(name, ...) void rc_vkCmd##name(VkCommandBuffer, ##__VA_ARGS__);
#define DECL_LIST(name, T, ...) void rc_vkCmd##name(VkCommandBuffer, ##__VA_ARGS__, uint32_t, const T *);
REC_VALUES(DECL, DECL, DECL, DECL, DECL, DECL)
REC_LISTS(DECL_LIST, DECL_LIST, DECL_LIST, DECL_LIST)
#undef DECL
#undef DECL_LIST

void rc_vkCmdBeginRendering(VkCommandBuffer cb, const VkRenderingInfo *ri);
void rc_vkCmdBindDescriptorSets(VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout layout, uint32_t first,
                                uint32_t n, const VkDescriptorSet *sets, uint32_t ndyn, const uint32_t *dyn);
void rc_vkCmdBindVertexBuffers2(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkBuffer *buf,
                                const VkDeviceSize *off, const VkDeviceSize *size, const VkDeviceSize *stride);
void rc_vkCmdBlitImage(VkCommandBuffer cb, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl, uint32_t n,
                       const VkImageBlit *r, VkFilter filter);
void rc_vkCmdClearAttachments(VkCommandBuffer cb, uint32_t na, const VkClearAttachment *a, uint32_t nr, const VkClearRect *r);
void rc_vkCmdClearColorImage(VkCommandBuffer cb, VkImage img, VkImageLayout l, const VkClearColorValue *v, uint32_t n,
                             const VkImageSubresourceRange *r);
void rc_vkCmdClearDepthStencilImage(VkCommandBuffer cb, VkImage img, VkImageLayout l, const VkClearDepthStencilValue *v,
                                    uint32_t n, const VkImageSubresourceRange *r);
void rc_vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *di);
void rc_vkCmdPushConstants(VkCommandBuffer cb, VkPipelineLayout layout, VkShaderStageFlags stages, uint32_t off,
                           uint32_t bytes, const void *data);
void rc_vkCmdSetBlendConstants(VkCommandBuffer cb, const float c[4]);

#ifndef VK_REC_IMPL
#define vkCmdBeginQuery rc_vkCmdBeginQuery
#define vkCmdBeginRendering rc_vkCmdBeginRendering
#define vkCmdBindDescriptorSets rc_vkCmdBindDescriptorSets
#define vkCmdBindIndexBuffer rc_vkCmdBindIndexBuffer
#define vkCmdBindPipeline rc_vkCmdBindPipeline
#define vkCmdBindVertexBuffers2 rc_vkCmdBindVertexBuffers2
#define vkCmdBlitImage rc_vkCmdBlitImage
#define vkCmdExecuteCommands rc_vkCmdExecuteCommands
#define vkCmdClearAttachments rc_vkCmdClearAttachments
#define vkCmdClearColorImage rc_vkCmdClearColorImage
#define vkCmdClearDepthStencilImage rc_vkCmdClearDepthStencilImage
#define vkCmdCopyBuffer rc_vkCmdCopyBuffer
#define vkCmdCopyBufferToImage rc_vkCmdCopyBufferToImage
#define vkCmdCopyImage rc_vkCmdCopyImage
#define vkCmdCopyImageToBuffer rc_vkCmdCopyImageToBuffer
#define vkCmdDispatch rc_vkCmdDispatch
#define vkCmdDispatchIndirect rc_vkCmdDispatchIndirect
#define vkCmdDraw rc_vkCmdDraw
#define vkCmdDrawIndexed rc_vkCmdDrawIndexed
#define vkCmdDrawIndexedIndirect rc_vkCmdDrawIndexedIndirect
#define vkCmdEndQuery rc_vkCmdEndQuery
#define vkCmdEndRendering rc_vkCmdEndRendering
#define vkCmdFillBuffer rc_vkCmdFillBuffer
#define vkCmdPipelineBarrier2 rc_vkCmdPipelineBarrier2
#define vkCmdPushConstants rc_vkCmdPushConstants
#define vkCmdResetQueryPool rc_vkCmdResetQueryPool
#define vkCmdResolveImage rc_vkCmdResolveImage
#define vkCmdSetBlendConstants rc_vkCmdSetBlendConstants
#define vkCmdSetCullMode rc_vkCmdSetCullMode
#define vkCmdSetDepthBias rc_vkCmdSetDepthBias
#define vkCmdSetDepthBiasEnable rc_vkCmdSetDepthBiasEnable
#define vkCmdSetDepthCompareOp rc_vkCmdSetDepthCompareOp
#define vkCmdSetDepthTestEnable rc_vkCmdSetDepthTestEnable
#define vkCmdSetDepthWriteEnable rc_vkCmdSetDepthWriteEnable
#define vkCmdSetFrontFace rc_vkCmdSetFrontFace
#define vkCmdSetPrimitiveRestartEnable rc_vkCmdSetPrimitiveRestartEnable
#define vkCmdSetPrimitiveTopology rc_vkCmdSetPrimitiveTopology
#define vkCmdSetRasterizerDiscardEnable rc_vkCmdSetRasterizerDiscardEnable
#define vkCmdSetScissorWithCount rc_vkCmdSetScissorWithCount
#define vkCmdSetStencilCompareMask rc_vkCmdSetStencilCompareMask
#define vkCmdSetStencilOp rc_vkCmdSetStencilOp
#define vkCmdSetStencilReference rc_vkCmdSetStencilReference
#define vkCmdSetStencilTestEnable rc_vkCmdSetStencilTestEnable
#define vkCmdSetStencilWriteMask rc_vkCmdSetStencilWriteMask
#define vkCmdSetViewportWithCount rc_vkCmdSetViewportWithCount
#define vkCmdWriteTimestamp rc_vkCmdWriteTimestamp
#define vkCmdWriteTimestamp2 rc_vkCmdWriteTimestamp2
#endif
