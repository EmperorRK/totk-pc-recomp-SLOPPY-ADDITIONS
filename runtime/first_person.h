// First-person camera mounted on Link's live Head/Neck bone (G12).
// Runs through the existing CameraComponent::update (freecam.c) and FreeOrbit/camera_input (mouse_direct.c) hooks
// on 1.2.1 and 1.4.3 with zero additional binary patch sites.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 1 when the current build has the hooks first-person mode needs (1.2.1 and 1.4.3 with freecam patch enabled).
int first_person_available(void);
// 1 while first-person mode is enabled and currently driving the camera (not yielded to scope/aim/dialogue/cutscene).
int first_person_active(void);
// Flips the first_person setting, saves it and shows a short note (input.c, TOTK_FIRST_PERSON_KEY / _PAD). Does
// nothing on a build without first person. Any thread.
void first_person_toggle(void);

// Called from mouse_direct.c camera_input (before any camera mode reads last frame's sead::LookAtCamera) to restore
// the unmodified 3rd-person eye/at so FreeOrbit's lazy follow never drifts to the pole.
void first_person_before_camera_step(void);
// Called from mouse_orbit.c mouse_orbit_begin with the active PlayerCamera* ([orbit_object + 0x20]) to drive or restore
// the engine's native first-person hide counter (+0x5cf) and alpha override (+0x5a0).
void first_person_on_orbit(uint64_t player_cam);

// Called from mouse_orbit.c mouse_orbit_angles once per FreeOrbit step: the degrees to add to the orbit's final yaw this
// step so the first-person view turns toward the way Link faces while he moves (setting first_person_follow).
// player_turned: the player turned the camera this step (mouse or right stick); the follow then waits a moment.
// game_drives: the game steers the camera itself this step (recenter, aiming override). Returns 0 when off.
float first_person_follow_yaw(int player_turned, int game_drives);

// Called from freecam.c freecam_hook (CameraComponent::update) when Free Camera is off.
void first_person_camera_hook(uint64_t cam);
// Called from freecam.c when Free Camera takes over, restoring saved FOV/zNear/LookAtCamera/alpha cleanly.
void first_person_yield(uint64_t cam);

#ifdef __cplusplus
}
#endif
