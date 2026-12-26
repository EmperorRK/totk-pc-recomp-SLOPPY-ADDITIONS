// The game's save layout for the Dream Home (GameDataList), grown from 15 rooms to 128 (runtime/house_schema.c).
#pragma once
#include <stddef.h>
#include <stdint.h>

#define HOUSE_BASE 15     // rooms the game keeps
#define HOUSE_ROOMS 128   // rooms the save and the controller have room for with the setting on
#define HOUSE_BUILD 32    // rooms the shop gives out: past them the game drops rooms while building (house_flow.c)
#define HOUSE_LINKS (3 * HOUSE_ROOMS)

#ifdef __cplusplus
extern "C" {
#endif

// A copy of the GameDataList raw[0..n) (BYML 7, either byte order) with room for HOUSE_ROOMS rooms and HOUSE_LINKS
// connections, malloc'd into *out. 0 when the list is not laid out as the game's, *why says what differs; raw is only
// read.
int house_schema_expand(const uint8_t *raw, size_t n, uint8_t **out, size_t *out_n, const char **why);

#ifdef __cplusplus
}
#endif
