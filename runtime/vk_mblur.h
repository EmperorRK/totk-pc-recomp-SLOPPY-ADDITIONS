// Camera motion blur (TOTK_MOTION_BLUR, percent of the frame's motion, 0 = off). See vk_mblur.c.
#pragma once

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_mblur_objects_wanted(void);   // moving objects too (TOTK_MOTION_BLUR_OBJECTS): vk_dlaa.c follows the scene for it
int  vk_mblur_wanted(void);   // 1 when the strength is above 0 (or the debug view is on)
// Records the two passes for a VK_JOB_SCENE_LATE job: j->scene the finished scene colour, j->depth the linear depth,
// j->obj_id the object classes (may be missing), pc[0..2] the projection scales and the far plane, j->reproj with
// reproj_ok 1 when the scene before this one was seen through a camera close to this one's.
void vk_mblur_exec(VkExec *ex, const VkExecJob *j);
void vk_mblur_release(void);
