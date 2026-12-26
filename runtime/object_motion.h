// The motion of what moves by itself in the picture: characters, animals, doors, whatever swings. The upscalers, frame
// generation and the motion blur need to know where each pixel was a frame ago. For the whole picture the camera's movement
// gives that (scene_motion.c); a character who walks along with the camera would then seem to fly past.
//
// So the scene's draws that move their object are drawn a second time, into the image of motion vectors: with the same
// vertices, the vertex shader's variant that also writes the position from last frame's blocks and camera
// (tools/xlate/totk/PreviousPosition.cs), and a fragment shader that writes the difference (shaders/mvobj_fs.frag). They are
// noted while the scene is replayed and recorded once the picture is complete.
#pragma once
#include "vk.h"
#include "vk_binds.h"
#include "vk_bufdesc.h"
#include "vk_exec.h"
#include "vk_streams.h"
#include "vk_texdesc.h"
#include "support_block.h"

// What the recording context has for the draw just recorded.
typedef struct {
    const VkPipeState *state;
    const VkStreams *streams;
    VktdTable *textures;
    VkbfTable *buffers;
    VkSupport *support;
} OmvDraw;

void omv_note_blocks(VkExec *ex);       // for each draw recorded: its uniform blocks, which are last frame's in the next
void omv_note_draw(VkExec *ex, const OmvDraw *d, const VkDrawIndexedIndirectCommand *cmd, VkBuffer index, VkDeviceSize at, VkIndexType type);

// Records this frame's noted draws into motion, tested against depth (the scene's, same size). Only those seen through the
// scene's camera: the block at that address. The caller's command buffer has none of its state left then; 0: nothing to draw.
int omv_draw_noted(VkExec *ex, uint64_t camera, VkImageView motion, VkImageView depth, uint32_t w, uint32_t h);
const char *omv_drawn(void);            // " <banks of the position>/<those that moved>:<draws>" of the last ones, for vk_mvcheck.c
void omv_forget_pipelines(void);        // the device is about to go
