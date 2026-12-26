// What the game's state objects mean to Vulkan: blending, tests, faces, topology, vertex input and the formats of
// targets and vertex attributes. One VkfState holds all of it, so that what a pipeline is built with and what a command
// buffer sets can only come from the same place.
#pragma once
#include "vk.h"

typedef struct { uint8_t fill_modes, depth_clamp, logic_op, two_sources; } VkfHas;   // what the device can do
void vkf_open(const VkfHas *has);

// Vulkan's values, but for: topology_class; logic, the operation plus one, 0 off; writes, four bits a target. A target
// that does not blend has zeros in blend. No padding: compared as bytes.
typedef struct {
    uint8_t cull, front, topology, polygon, clamp, a2c, discard, restart;
    uint8_t depth_test, depth_write, depth_op, stencil_test, bias, targets, blends, logic;
    uint8_t stencil[2][4];                      // front, back: fail, pass, depth fail, compare
    uint32_t writes;
    uint8_t blend[8][6];                        // source, destination, operation; the same of alpha
} VkfState;
void vkf_state(const VkPipeState *s, VkfState *to);

enum { VKF_POINTS, VKF_LINES, VKF_TRIANGLES, VKF_PATCHES };
int vkf_topology_class(int topology);           // the part of a topology that a pipeline fixes

int vkf_two_sources(const VkPipeState *s);      // the fragment shader's output 1 is the second source of target 0's blending
VkFormat vkf_target(int nvn_format, int *depth, int *stencil);   // of an attachment

// An attribute the shader reads and the game gives no format for comes from the binding VK_PIPE_ZERO_BINDING.
typedef struct {
    uint32_t n_attr, n_bind, streams;           // streams: one bit per binding
    VkVertexInputAttributeDescription2EXT a[32];
    VkVertexInputBindingDescription2EXT b[17];
} VkfInputs;
void vkf_inputs(const VkPipeState *s, VkfInputs *to);
