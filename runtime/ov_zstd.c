// Puts the host's zstd in place of the game's (guest_zstd.h). The patch set "zstd" (recomp/patches-v121.txt,
// patches-v143.txt; TOTK_ZSTD_NATIVE=0 leaves it out) sends the game's calls of its two decoder functions to two addresses
// on the patch page. That page is where this version's main ends, so this file is compiled for each install.
#if __has_include("patches.h")
#include "patches.h"
#endif
#ifdef RT_PATCH_PAGE
#include "dispatch.h"
#include "guest_zstd.h"
#include "host.h"

// The game's functions, for the calls that stay with them; the patch set is there for these two versions only.
#define MULTI_FRAME (rt_game_version == 121 ? 0x70007bd0b0ull : 0x700003a1f0ull)   // ZSTD_decompressMultiFrame
#define USING_DDICT (rt_game_version == 121 ? 0x70007bd0a0ull : 0x700003a1e0ull)   // ZSTD_decompress_usingDDict

static void multi_frame(Cpu *c) { guest_zstd_call(c, MULTI_FRAME, ZSTD_ARGS_ALL); }
static void using_ddict(Cpu *c) { guest_zstd_call(c, USING_DDICT, ZSTD_ARGS_DDICT); }

__attribute__((constructor)) static void put_in_place(void) {
    rt_register_host(RT_PATCH_PAGE + 0xff0, multi_frame);
    rt_register_host(RT_PATCH_PAGE + 0xfe0, using_ddict);
}
#endif
