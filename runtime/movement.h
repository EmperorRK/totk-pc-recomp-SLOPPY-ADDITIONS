// Link's movement settings (movement.c): speeds, stamina costs. native_cheats.c starts and follows them with the
// port's other switches.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void movement_init(void);    // after rt_patches_init: the patch sets' first state
void movement_frame(void);   // every presented frame: a changed setting is taken over
int movement_live(void);     // the build carries the patch sets
int movement_hides(const char *core);   // 1 when a setting in use is the same effect as this mod cheat (its name as
                                        // native_cheats.c cheat_core leaves it)

#ifdef __cplusplus
}
#endif
