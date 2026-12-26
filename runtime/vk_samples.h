// How many samples of the game's test shapes passed the depth test (NVN's samples-passed counter), counted with Vulkan
// occlusion queries.
//
// The game resets the counter, draws the shapes, asks for a report, and reads it two updates later to leave out what was
// hidden. A Vulkan query must begin and end inside one pass, so one count is made of many queries: each stretch of draws
// within a pass gets one, and the completion thread adds them up when the GPU is done, in the order of the submissions.
#ifndef VK_SAMPLES_H
#define VK_SAMPLES_H
#include <stdint.h>
#include <vulkan/vulkan.h>

// The counter as the ops so far left it. Part of the queue's state: a chunk starts with what the scan found.
typedef struct {
    uint8_t on;          // draws count
    uint8_t reported;    // there was a report since the last reset
    uint8_t always;      // the game reports without a reset in between, so every draw counts from then on
} VkSamplesMode;

// What a recording context has counted since the last report or reset. Zeroed: nothing.
typedef struct {
    uint16_t running;    // the query that runs + 1, 0 none
    uint16_t first, last;   // runs of queries (vk_samples.c), + 1
    uint8_t missed;      // a draw got no query
} VkSamplesRun;

int vkq_ready(void);     // 0: this device cannot count; reports are 0 then

// What the reset and report ops do to the mode, for the replay and for the scan ahead of it.
void vkq_mode_reset(VkSamplesMode *m);
void vkq_mode_report(VkSamplesMode *m);

int vkq_begin(VkSamplesRun *r, VkCommandBuffer cb);   // before a draw, in a pass, when none runs; 1: recorded one command
int vkq_end(VkSamplesRun *r, VkCommandBuffer cb);     // before the pass ends; 1: recorded one command

// Hands what r counted to the completion thread, behind fence. No query may run.
enum { VKQ_ADD, VKQ_REPORT, VKQ_RESET };              // to the count; also write it to addr (0: nowhere); or forget it all
void vkq_hand_over(VkSamplesRun *r, uint64_t fence, int what, uint64_t addr);

void vkq_shutdown(void);  // the device is idle; every VkSamplesRun must be zeroed
#endif
