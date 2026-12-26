// Upload batches: a command buffer that texture uploads and copies of texels record into, submitted ahead of the work that
// reads the result. Batches are numbered from 1, in the order of the queue.
#ifndef VK_UPLOAD_H
#define VK_UPLOAD_H
#include "vk.h"

uint64_t upload_newest(void);   // the newest batch opened so far; it may still be open
uint64_t upload_done(void);     // the GPU is past every batch up to this one
void upload_retire(void);       // gives back the staging buffers of the batches that are over
void upload_keep(VkBuffer buffer, VmaAllocation alloc, uint64_t size);  // the open batch destroys it once it is over
void upload_holds(uint64_t size);           // the open batch keeps so much more memory
void upload_shutdown(void);     // after a flush that waited; the device is idle
#endif
