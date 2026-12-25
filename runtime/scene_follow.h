// Where the game is in its 3D picture, told from the targets of its passes alone: the G-buffer, the lit scene, the end
// of the scene, the pass that scales it to the output, the HUD and the copy into the window's texture. Nothing is
// recorded here. The replay asks in the order of the game's commands: the submitting thread itself, or its scan when
// chunks of the submission are recorded side by side.
#pragma once
#include "vk.h"
#include "vk_exec.h"

// The narrowest scene the passes are recognised by: Ultra Performance makes 640 wide of a 1080p output, a window less.
#define SCENE_MIN_W 320u

// Who needs the scene followed. Set between two frames; an upscaler that fails takes itself out at once.
typedef struct {
    int upscaled;       // an upscaler
    int generated;      // frame generation
    int blurred;        // the motion blur, with moving objects
    int late_effects;   // the upscaler, in place, goes before the particles instead of after them
} SceneUse;
extern SceneUse scene_use;
static inline int scene_followed(void) { return scene_use.upscaled || scene_use.generated || scene_use.blurred; }

// What is due before the pass that begins.
typedef enum {
    SCENE_NOTHING,
    SCENE_LIT,          // the first pass into the lit scene: everything solid is drawn, the depth is still theirs alone
    SCENE_DRAWN,        // the scene is over, and the upscaler works in place (or there is none)
    SCENE_SCALED,       // the scene is over, and this pass scales it to the output: ex->color[0]
} SceneStep;
SceneStep scene_pass(const VkExec *ex);

// The lit scene, its depth and the object classes beside it (the green of G-buffer target 0; no tex: not seen), as the
// last pass that drew the lit scene had them. They outlive the frame, for records still being made.
typedef struct { VkExecTarget color, depth, classes; } SceneTargets;
int scene_targets(SceneTargets *t);          // 1 once this frame drew into the lit scene
int scene_handled(void);                     // SCENE_DRAWN or SCENE_SCALED was answered this frame
int scene_over(const VkExec *ex);            // the op ex records comes after the scene's end

// Frame generation's part, asked at each draw. ready: the scene's motion is made, or planned. 1: *picture holds the
// finished picture without the HUD, which this draw is about to go over.
int scene_hud_draw(const VkExec *ex, int ready, VkExecTarget *picture);
int scene_window(VkExecTarget *window);      // 1 once the picture was copied into the window's texture this frame

void scene_next_frame(void);                 // at each present
void scene_forget(void);                     // and none of what earlier frames showed holds any more
