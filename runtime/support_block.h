// The uniform block the translated shaders read beside the game's own: what the console's GPU knows by itself or the
// translator adds (viewport, point size, soft shadows, HDR and colour values).
#pragma once
#include "vk.h"
#include "vk_exec.h"

// Offsets as the translator has them (Ryujinx's SupportBuffer, our fields behind it: tools/xlate/hooks.patch,
// tools/xlate/totk/SunShadow.cs). What has no comment stays zero here: the replay does it in other ways.
typedef struct {
    uint32_t alpha_test[4], is_bgra[8][4];
    float view_inverse[4];          // 2 / width, 2 / height
    float view_size[4];
    int32_t scale_count[4];
    float render_scale[73][4];      // 1: the game sees its own sizes
    int32_t feedback_offset[4], feedback_vertices[4];
    float point_size[4];            // x: for vertex shaders that write none
    float pcss[4];                  // soft sun shadows: softness, then the narrowest, widest and search radius
    float shadow_spread[4];         // x: of the game's own four samples
    float cascade_depth[4], cascade_scale[4];   // soft sun shadows: each cascade against the second
    float hdr[4];                   // shaders/hdr_tonemap.frag
    float grade[16];                // vk_color_grade.c
} SupBlock;

typedef struct VkSupport VkSupport;     // one recording context's
VkSupport *sup_new(void);
void sup_forget(VkSupport *s);          // a new command buffer
VkDescriptorBufferInfo sup_block(VkSupport *s, VkExec *ex);     // for a draw or dispatch of ex as it stands

// How each of the four cascades of the sun's shadow map relates to the second, from the game's camera block (the fragment
// shaders' c4). 0, and all ones, when it holds no cascades.
int sup_cascades(const float camera[], float depth[4], float scale[4]);
