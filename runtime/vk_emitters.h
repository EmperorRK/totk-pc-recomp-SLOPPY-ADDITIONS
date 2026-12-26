// Placed emitters (TOTK_EMITTERS): spots the player sets down in the world that give off particles. See vk_emitters.c.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { MAX_EMITTERS = 32 };
typedef struct {
    float pos[3];           // world, at the ground
    float reach, amount;    // m; percent
    uint8_t used, kind;     // kind: PART_* (vk_particles.h)
    uint32_t serial;        // order of placing: the lowest is the oldest
} Emitter;

int  vk_emitters_wanted(void);                    // 1 when the setting is on and one is placed
int  vk_emitters_list(Emitter out[MAX_EMITTERS]); // the placed ones; 0 with the setting off
int  vk_emitters_count(void);
void vk_emitters_clear(void);
void vk_emitters_hotkey(void);                    // sets one down, or takes the near one away

#ifdef __cplusplus
}
#endif
