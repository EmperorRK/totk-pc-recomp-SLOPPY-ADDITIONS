// The state that commands set instead of the pipeline: which that is on this device, and its recording. What a command
// buffer holds already is not recorded again.
#pragma once
#include "vk_fixedfn.h"

typedef struct {                                // NULL: the pipeline has it
    PFN_vkCmdSetVertexInputEXT inputs;
    PFN_vkCmdSetDepthClampEnableEXT clamp;
    PFN_vkCmdSetPolygonModeEXT polygon;
    PFN_vkCmdSetColorBlendEnableEXT blends;
    PFN_vkCmdSetColorBlendEquationEXT blend;
    PFN_vkCmdSetColorWriteMaskEXT writes;
    PFN_vkCmdSetAlphaToCoverageEnableEXT a2c;
} VkdySet;
void vkdy_open(const VkdySet *set);
uint32_t vkdy_list(const VkDynamicState **states);   // for the pipelines, which must all declare the same
void vkdy_fixed(VkfState *s);                   // leaves in a state what a pipeline is built with, zeros for the rest
