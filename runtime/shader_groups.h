// The game's own shaders by what they are (shader_groups.c): the Shader manager page switches groups of them off and on
// while the game runs.
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SG_NONE,
#define SG(id) SG_##id,
#include "shader_groups.inc"
#undef SG
    SG_COUNT
} ShaderGroup;

enum { SG_IDLE, SG_READING, SG_READY, SG_FAILED };   // shader_groups_state

// For the page. shader_groups_watch: the page is on screen (called every frame it is): reads the game's shader archives
// in the background the first time and counts draws from then on.
void shader_groups_watch(void);
int shader_groups_state(void);
const char *shader_group_word(ShaderGroup g);   // its name in shader_groups.inc
int shader_group_found(ShaderGroup g);    // shaders of the group in the game's archives
int shader_group_drawn(ShaderGroup g);    // how many of them drew in the last second
int shader_group_off(ShaderGroup g);      // 1 while the player has it off; every group is on at each start
void shader_group_set(ShaderGroup g, int off);
void shader_groups_reset(void);

// For the replay. shader_groups_on is 0 until something above needs the draws looked at.
extern int shader_groups_on;
// 1 when the draw is left out. fs, vs: gfx_shader_code_id of its shaders, 0 without one; a dispatch passes its shader
// as fs.
int shader_groups_skip(uint64_t vs, uint64_t fs);
void shader_groups_tick(void);   // once per present (gfx_present.c)

#ifdef __cplusplus
}
#endif
