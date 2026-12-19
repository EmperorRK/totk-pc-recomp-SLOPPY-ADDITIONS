// Keep the player visible near the camera (player_fade.c): the player's camera fade capsule set to 0.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Sets the Radius and Height floats in the root of the ActiveCameraAlphaParam table p[0..n) (BYML) to 0, their old
// values in was[0] (Radius) and was[1] (Height). 2 when both were changed; 0 when the table lacks one of them (nothing
// changed); -1 when p is not a BYML table with a dictionary root or a key is no float.
int player_fade_patch_byml(uint8_t *p, size_t n, float was[2]);

// TOTK_KEEP_PLAYER_VISIBLE is on.
int player_fade_off_wanted(void);

// Pack/Actor/Player.pack.zs with the fade capsule set to 0, for romfs.c packed_overlay: 0 with the setting off;
// with in NULL, 1 when the setting is on (romfs.c asks before it reads the pack).
int player_fade_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n);
