// What the files of the renderer (vk_*.c) offer each other, by subject. Include this one: the recorder's header has to come
// last, since it takes over the names of Vulkan's commands.
#pragma once
#include "vk_device.h"
#include "vk_marks.h"
#include "vk_memory.h"
#include "vk_textures.h"
#include "vk_pipeline.h"
#include "vk_submit.h"
#include "vk_present.h"
#include "vk_rec.h"
