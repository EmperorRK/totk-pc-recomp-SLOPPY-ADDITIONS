// The last few shown frames, scaled down, in memory the CPU reads: the flight recorder's thumbnails and the problem
// recorder's video come from one of these each.
//
// The present thread owns a ring: it asks frame_ring_ready, records into the present's command buffer, and reports with
// frame_ring_finished that a fence slot's submission is through. frame_ring_read is for any other thread and never makes
// the present wait: it copies first and then looks whether the picture was replaced meanwhile.
#pragma once
#include "img_state.h"
#include "platform/platform.h"

typedef struct { int w, h, hdr; VkFormat format; uint64_t time_ns, frame; } RingPicture;

typedef struct {
    // ---- set by the owner before the first use
    const char *name;             // for the log
    uint32_t max_w, max_h;        // no picture is larger
    unsigned slots;
    // ---- frame_ring.c's
    int off;                      // memory was refused: no more tries this session
    VkImage img;
    VmaAllocation img_mem;
    VkFormat format;              // of img
    VkBuffer buf;
    VmaAllocation buf_mem;
    uint8_t *pixels;
    struct RingSlot { uint64_t holds, writing; RingPicture pic; } *slot;   // the key complete in it, the key on its way; 0 none
    uint64_t in_fence[4];         // the key each fence slot's submission writes
    uint64_t newest;
    PlatMutex reading;            // a reader against frame_ring_free
} FrameRing;

int frame_ring_ready(FrameRing *r, VkFormat screen);   // 0: nothing can be recorded. screen: the swapchain's format
// The part `from` (x, y, w, h) of src becomes the w x h picture `key` (never 0), in slot key % slots.
void frame_ring_record(FrameRing *r, VkCommandBuffer cb, ImgState *src, const int from[4], int w, int h, int hdr, uint64_t key,
                       uint64_t frame, unsigned fence);
void frame_ring_finished(FrameRing *r, unsigned fence);
uint64_t frame_ring_newest(const FrameRing *r);        // the key finished last, 0 none
int frame_ring_read(FrameRing *r, uint64_t key, uint8_t *rgba, RingPicture *pic);   // sRGB bytes; 0: not there (any more)
void frame_ring_free(FrameRing *r);                    // the device is idle and goes away
