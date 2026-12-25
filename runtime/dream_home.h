// The larger Dream Home (runtime/dream_home.c, TOTK_DREAM_HOME).
#pragma once
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// GameData/GameDataList.Product.<n>.byml.zs with room for the larger house, for rom_made.c change: 0 with the
// setting off; in NULL only asks whether it is on.
int dream_home_schema_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n);
// Whether that list is served this start: without it the house code stays the game's own.
void dream_home_schema_served(int served);
// The setting is on, but this start runs the game's own 15 rooms (a mod changes the house's save layout or its code).
int dream_home_refused(void);

#ifdef __cplusplus
}
#endif
