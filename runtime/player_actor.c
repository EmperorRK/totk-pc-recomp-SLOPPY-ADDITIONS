// Link's actor and where he is. The game's scene has a list of components, and the one with the number 13 a list of the actors that
// are always there; Link's is the one with the name "Player". Any of it may be missing or about to go while a world loads, so all
// reads are checked ones.
#include <math.h>
#include <string.h>

#include "host.h"
#include "layout.h"
#include "platform/platform.h"

enum { SCENE = 0x1e8 };                                                        // in the module that has the scene
enum { COMPONENT_COUNT = 0x50, COMPONENTS = 0x58, RESIDENTS = 13 };            // in the scene
enum { LINK_COUNT = 0x20, LINKS = 0x28, LINK_SIZE = 0x70, LINK_DATA = 0x08 };  // in that component
enum { ACTOR = 0x40 };                                                         // in a link's data
enum { NAME = 0x218, POSITION = 0x2b4 };                                       // in an actor

static int read_to(void *out, uint64_t at, size_t n) { return at && plat_mem_read(at, out, n); }
static uint64_t pointer(uint64_t base, uint64_t offset) {
    uint64_t p;
    return base && read_to(&p, base + offset, sizeof p) ? p : 0;
}
static int count(uint64_t base, uint64_t offset, int least, int most) {   // 0 if it cannot be one
    int32_t n;
    return base && read_to(&n, base + offset, sizeof n) && n >= least && n <= most ? n : 0;
}

static uint64_t scene_now(void) {
    if (RT_V143) return pointer(pointer(MOD_MAIN_BASE, 0x3add238), SCENE);
    if (!RT_V110) return pointer(pointer(MOD_MAIN_BASE, 0x4728538), SCENE);
    return pointer(pointer(pointer(MOD_MAIN_BASE, 0x4630a68), 0), SCENE);   // 1.1.0 gets there through its table of addresses
}

uint64_t frame_player_actor(void) {
    static const char player[] = "Player";
    uint64_t scene = scene_now();
    if (!count(scene, COMPONENT_COUNT, RESIDENTS + 1, 256)) return 0;
    uint64_t residents = pointer(pointer(scene, COMPONENTS), RESIDENTS * sizeof(uint64_t)), links = pointer(residents, LINKS);
    int n = links ? count(residents, LINK_COUNT, 1, 64) : 0;
    for (uint64_t link = links; n--; link += LINK_SIZE) {
        uint64_t actor = pointer(pointer(link, LINK_DATA), ACTOR);
        char name[sizeof player];
        if (read_to(name, pointer(actor, NAME), sizeof name) && !memcmp(name, player, sizeof name)) return actor;
    }
    return 0;
}

int frame_step_player_pos(float xyz[3]) {
    uint64_t actor = frame_player_actor();
    return actor && read_to(xyz, actor + POSITION, 3 * sizeof *xyz) && isfinite(xyz[0]) && isfinite(xyz[2]);
}
