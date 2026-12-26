// The small shift of the scene, another one each frame, from which an upscaler or TAA gets more detail than one frame
// has, and the scene's camera as the game's uniform blocks hold it.
//
// The shift goes one of two ways. On 1.2.1 it moves the viewports of the scene's draws. On 1.4.3 it goes into the
// projection and view-projection the game writes into its camera blocks (cam_in_blocks), so that the game's own
// full-screen passes, which rebuild positions from the depth with that camera, agree with the shifted depth. With the
// viewports alone they miss a slanted surface by up to half a pixel, and reflections on ponds came and went in patches.
//
// Pixels here are the scene's, right and down.
#pragma once
#include "vk.h"
#include "vk_exec.h"

// vec4 rows of the game's camera block (vertex constant bank c4): 0-2 view, 3-6 view-projection, 7-10 projection
#define CAM_BLOCK_BYTES 0x940u
#define CAM_BLOCK_VIEW_PROJ 0x30u
#define CAM_BLOCK_PROJ 0x70u

int cam_in_blocks(void);

// ---- the frame's camera and shift
uint64_t cam_block(void);                         // the block of the scene's last draw so far, 0: none seen
const float *cam_block_depth_range(void);         // near and far of the viewport of that draw
void cam_shift(float px[2]);                      // of the scene as drawn; 0 0 when nothing took one
void cam_shift_due(float px[2]);                  // likewise while its draws may still be recorded on other threads
void cam_scene_draw(const VkExec *ex);            // at the scene's draws, in the order of the game's commands
void cam_shift_viewport(const VkExec *ex, VkViewport *v);
void cam_scene_depth(VkImage depth);              // tells the scene's draws in the frames to come; none: any large D32F
void cam_next_shift(uint32_t w, uint32_t out_w);  // the picture is made: the shift for the next frame
void cam_frame(int made);                         // at each present. made: an upscaler made the frame's picture
void cam_restart(void);                           // and nothing of earlier frames holds
uint64_t cam_shift_rests(void);                   // times the shift had to rest, for the log

// ---- in the game's blocks (1.4.3)
void cam_game_present(void);                      // each present of the game, on its thread: a new shift
int cam_block_shift(uint64_t block, float clip[2]);   // the shift this file gave the block, in clip units; 0: none
// The rows that carry the shift (view-projection 0 and 1, then projection 0 and 1) without it, from the block's bytes
void cam_rows_plain(const float *block, const float clip[2], float rows[16]);
void cam_rows_as_is(const float *block, float rows[16]);
int cam_rows_write(VkCommandBuffer cb, const float rows[16], VkBuffer buf, VkDeviceSize block);   // 0: no memory
// Once the scene is over: the replay's copies of the blocks lose the shift, for everything drawn over the finished
// picture. Once per command buffer; no pass open.
void cam_blocks_plain(VkExec *ex);
