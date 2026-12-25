// The translator's own uniform block, binding 0 of every shader ("support buffer"): what a translated shader has to know
// and the game's blocks do not say. The first 1392 bytes are Ryujinx's SupportBuffer; what follows is ours.
#pragma once
#include "vk.h"
#include "vk_exec.h"

typedef struct {
    float width, height, point;                 // of the viewport; of points the vertex shader gives no size
    float depth[4], scale[4], soft;             // soft shadows: per cascade of the sun, and their strength
} VksuIn;

typedef struct {                                // zeros at first; for one thread
    VksuIn in;
    VkDescriptorBufferInfo at;
    struct { uint64_t block; float rows[8], depth[4], scale[4]; } sun;
} VksuKept;

// The block for the next draw or dispatch, in the memory of ex's command buffer: the last one if it says the same.
VkDescriptorBufferInfo vksu_block(VksuKept *k, VkExec *ex);
static inline void vksu_forget(VksuKept *k) { k->at.buffer = VK_NULL_HANDLE; }     // for a new command buffer
