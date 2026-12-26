// What the pipelines may use on this GPU: which state commands set, whether descriptors are pushed, how builds and saves
// share the driver's cache. Drivers that offer something they get wrong are known here; the player's settings go first.
#pragma once
#include "vk.h"

typedef struct {                                // as the driver tells it
    uint32_t vendor, api, most_pushed;          // descriptors in a pushed set
    int inputs, last_vertex;                    // vertex input by command; flat values from the last vertex
    VkPhysicalDeviceFeatures core;
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT more;      // zeros without the extension
} VkalDevice;
void vkal_ask(const VkCtx *c, VkalDevice *d);

typedef struct {
    uint8_t inputs, clamp, polygon, blends, blend, writes, a2c;         // set by commands
    uint8_t templates;                          // descriptors are written by update templates
    uint8_t all_outputs;                        // vk_varying.h
    uint8_t hold_back;                          // vk_pipecache.h
    uint32_t most_pushed;                       // vk_layout.h
    int pushed_stage, waiting;                  // vk_layout.h, vk_pipes.h
    uint32_t mark;                              // vk_spirv.h
} VkalRules;
VkalRules vkal_rules(const VkalDevice *d);      // by d, vk_caps and the settings; logs what is not as usual
