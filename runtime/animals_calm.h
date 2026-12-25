// "Animals ignore Link" (animals_calm.c).
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

int animals_calm_supported(void);   // 1 on game versions 1.2.1 and 1.4.3
void animals_calm_guest(void);      // on the game thread that reads the pad: follows the setting

#ifdef __cplusplus
}
#endif
