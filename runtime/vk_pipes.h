// The pipelines there are, by their keys, and the threads that build the missing ones. A draw that meets a new pipeline
// gets one linked from its four parts as soon as those exist, and the whole one takes its place when it is built.
// Thread-safe. What it hands out lives until vkps_close.
#pragma once
#include "vk_pipebuild.h"

typedef struct {
    VkDevice device;
    int parts;                                  // the driver links pipelines from parts
    // What a draw that waits does about its missing parts: VKPS_SHARE has the builders at them first, with its own
    // help, VKPS_ALONE builds them itself, VKPS_LEAVE leaves them to the builder that has its pipeline.
    enum { VKPS_LEAVE, VKPS_ALONE, VKPS_SHARE } waiting;
    void (*built)(const VkPipeState *s, const GfxShader *game_fs);      // one nobody expected; with no lock held
} VkpsRules;
void vkps_open(const VkpsRules *r);
void vkps_rest(void);                           // the builders finish what they are at and drop the rest
void vkps_close(void);                          // after vkps_rest, when nothing draws

// apart as in vkpb_key. later: a missing one is left to the builders, the draw waits for it for up to wait_ms, and *pending
// says that it is not there yet. game_fs goes to built. NULL without *pending: it cannot be built.
VkPipeline vkps_graphics(const VkPipeState *s, const GfxShader *game_fs, int apart, int later, uint32_t wait_ms,
                         const VkPipeInfo **info, int *pending);
VkPipeline vkps_compute(const GfxShader *cs, const VkPipeInfo **info);

// Ahead of any draw. vkps_expect leaves a whole pipeline to the builders, behind all that draws ask for; 0: it was known or
// cannot be built. vkps_help builds along with them until none is left to begin; *low turns non-zero: from then on
// at a low priority.
int vkps_expect(const VkpbKey *whole);
void vkps_help(const int *low);
typedef struct { uint32_t left, built, failed; } VkpsAhead;
VkpsAhead vkps_ahead(int wait);                 // of those expected; wait: until none is left

// Builds a part, or with part VKPS_COMPUTE the compute pipeline of k->vs, on this thread. keep 0: for the driver's own cache
// only. idle: the thread runs at PLAT_PRIO_IDLE, and is raised while it holds the lock. *ms: what the building took.
enum { VKPS_COMPUTE = VKPB_WHOLE + 1 };
enum { VKPS_KEPT, VKPS_THERE, VKPS_FAILED, VKPS_CACHED };
int vkps_make(const VkpbKey *k, int keep, int idle, double *ms);

void vkps_counts(VkPipeStats *s);
void vkps_report(void);                         // to the log
