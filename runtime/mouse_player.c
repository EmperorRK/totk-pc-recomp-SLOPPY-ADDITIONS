// Link as the mouse needs to know them (mouse_direct.h): using an ability, the bow in hand. Only 1.4.3's places are known.
// On the others Link is never found, so the ability camera's stick path has the gains of walking and mouse_aim_scale
// does nothing.
#include "mouse_direct.h"

#include "coop_core.h"
#include "layout.h"

// Every pointer on the way is checked: the game takes Link apart and puts them together again at any load.
static int readable(uint64_t p, uint64_t size) {
    return p >= 0x10000 && p < 1ull << 47 && p % 8 == 0 && mem_guest_readable(p, size);
}
static uint64_t follow(uint64_t at, uint64_t size) {   // the pointer stored at `at`, if size bytes can be read there
    uint64_t p = readable(at, 8) ? guest_u64(at) : 0;
    return p && readable(p, size) ? p : 0;
}

// An object of one of the game's own classes: its first word points into main.
int mouse_game_object(uint64_t p, uint64_t size) {
    return readable(p, size) && guest_u64(p) - MOD_MAIN_BASE < mouse_places()->main_size;
}

// The game holds the player by a link: +8 a slot of its actor list and +0x10 the id that slot had then. The slot (+0x40
// the actor, +0x48 its id) goes to somebody else when the actor is gone, and the ids differ. An actor's +0x24 is what
// becomes of it; 7 to 11 is the way out.
uint64_t mouse_player_actor(void) {
    uint32_t slot = mouse_places()->player_slot;
    uint64_t players = slot ? follow(MOD_MAIN_BASE + slot, 8) : 0, link = players ? follow(players, 0x38) : 0;
    if (!link) return 0;
    link += 0x20;
    uint64_t entry = follow(link + 8, 0x50);
    uint32_t id = guest_u32(link + 0x10);
    if (!entry || id == UINT32_MAX || guest_u32(entry + 0x48) != id) return 0;
    uint64_t actor = guest_u64(entry + 0x40);
    if (!mouse_game_object(actor, 0x230)) return 0;
    uint32_t phase = guest_u32(actor + 0x24);
    return phase >= 7 && phase <= 11 ? 0 : actor;
}

// The animation component (+0x158 of the actor's components, +0x228) has five layers at +0x1f0. Each says what its
// animation is for at +0x28, or when that is nothing, at +0x4c.
enum { NOTHING = 284, SHOOTS = 59, HAS_DRAWN = 205, USES_ABILITY = 61 };

static uint32_t look(void) {
    uint64_t actor = mouse_player_actor(), parts = actor ? follow(actor + 0x228, 0x160) : 0;
    uint64_t moves = parts ? guest_u64(parts + 0x158) : 0;
    if (!moves || !mouse_game_object(moves, 0x218)) return 0;
    uint32_t is = PLAYER_FOUND;
    for (int i = 0; i < 5; i++) {
        uint64_t layer = follow(moves + 0x1f0 + 8 * (uint64_t)i, 0x50);
        if (!layer) continue;
        uint32_t what = guest_u32(layer + 0x28);
        if (what == NOTHING) what = guest_u32(layer + 0x4c);
        is |= what == USES_ABILITY ? PLAYER_ABILITY : what == SHOOTS || what == HAS_DRAWN ? PLAYER_BOW : 0;
    }
    return is;
}

uint32_t mouse_player(void) {   // the camera's thread only
    static uint32_t is;
    static uint64_t when;
    static int told;
    uint64_t now = plat_now_ns();
    if (when && now - when < 50000000) return is;
    uint32_t was = when ? is : ~0u;
    when = now;
    is = look();
    if (is != was && told++ < 40)
        rt_log("mouse: player %s%s%s", is & PLAYER_FOUND ? "found" : "not found", is & PLAYER_ABILITY ? ", using an ability" : "",
               is & PLAYER_BOW ? ", bow in hand" : "");
    return is;
}
