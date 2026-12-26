// What one command buffer of the replay needs until the GPU is done with it: scratch memory, descriptor sets and the list
// of storage ranges it writes. vkt_open ties all of it to the submission's fence value; the completion thread then
// reports the written ranges, resets the pools and puts pools and blocks back for the next command buffer.
// One thread records with a VkTransient; opening, and the hand-back, are safe from any.
#ifndef VK_TRANSIENT_H
#define VK_TRANSIENT_H
#include "vk.h"

typedef struct VkTransient VkTransient;

VkTransient *vkt_open(uint64_t fence);
uint64_t vkt_serial(const VkTransient *t);   // unique for good, never 0
uint64_t vkt_fence(const VkTransient *t);

// size bytes the CPU writes and the GPU reads, at an offset that is a multiple of 256.
uint8_t *vkt_alloc(VkTransient *t, uint64_t size, VkBuffer *buf, VkDeviceSize *off);

// A set of the layout, good until the fence. many: more of the same layout will follow, so take them several at a time.
// *pool (may be NULL): the pool it came from, for vkt_pool_open.
VkDescriptorSet vkt_set(VkTransient *t, VkDescriptorSetLayout layout, int many, VkDescriptorPool *pool);

// The GPU writes [addr, addr+size): reported with vk_gpu_written behind the fence, once per range.
void vkt_written(VkTransient *t, uint64_t addr, uint64_t size);

// Any thread, no lock: 1 when the pool belongs to the VkTransient with this serial and its reset has not begun, 0 when
// not (*holder: who has it, 0 for nobody), -1 when the pool is not known here.
int vkt_pool_open(uint64_t pool, uint64_t serial, uint64_t *holder);

void vkt_counts(uint64_t *batches, uint64_t *taken, uint64_t *reset);   // sets taken several at a time, pools in and out
void vkt_report(void);                       // after a device loss: who holds which pool
void vkt_shutdown(void);                     // the device is idle: destroys what is handed back
#endif
