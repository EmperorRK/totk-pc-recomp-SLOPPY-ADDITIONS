// Vulkan objects that are to go, but that the GPU may still use. Each waits here for the work that could name it: every
// submission up to the one being recorded, whichever thread records it, and every upload batch opened so far.
#ifndef VK_BURY_H
#define VK_BURY_H
#include "vk.h"

enum { BURY_IMAGE, BURY_VIEW, BURY_BUFFER, BURY_MEMORY };   // BURY_MEMORY: free(handle)

// until: a submission known to use it that may be further ahead than the one being recorded, or 0
void bury(int kind, uint64_t handle, VmaAllocation alloc, uint64_t until);

// The value something given up now has to wait for: that of the submission being recorded, or of the next one.
uint64_t bury_value(void);

int  bury_dig(int most);        // destroys what is free to go, `most` at the most; 1: there is more
int  bury_count(void);
void bury_fault_log(void);      // without a lock
void bury_shutdown(void);       // the device is idle: destroys all
#endif
