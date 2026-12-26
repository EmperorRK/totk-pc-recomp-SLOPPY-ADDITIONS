// Recall and Ultrahand: drops a target that is not there any more (patch set "ability" of recomp/patches-*.txt).
//
// While an ability looks for its target, the game follows a reference (main+0x1bd0138 on 1.4.3, 0x1622b60 on 1.2.1,
// 0x1631510 on 1.1.0). By then its memory can be in use for something else, and the game crashes on an address that
// makes no sense, minutes to hours into play. UltraTears (kuraeow/ultratears, "ability target guard") found this kind
// of crash; the check is ours.
//
// The patch calls this in place of the load `ldr x21, [x8]`: x8 has the address of the reference, and the answer goes
// into x9, since the game's code keeps x21 where a call cannot reach it. The answer is the target, or 0 where the game's
// own code would crash on it: with 0 it goes on as if there were none in this frame. Nothing that the game can handle is
// dropped. So the check goes where the game goes:
//     reference -> target -> its link record, which is written to, unless the target is in one of the states 7 to 11
//                         -> its component -> the count of its users, which is written to
// The game skips a null reference by itself, and one whose lowest bit is set; those come back as they are.
#include <stdatomic.h>
#include <stdint.h>

#include "host.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

enum { ENTRY = 0xf60 };                          // on the patch page
enum { ID = 0x10, STATE = 0x24, LINK = 0x1a8, COMPONENT = 0x228, TARGET_BYTES = 0x230 };
enum { LINK_BACK = 0x40, LINK_ID = 0x48, LINK_USERS = 0x50, LINK_BYTES = 0x58 };
enum { COMPONENT_COUNTED = 0xb0, COUNTED_USERS = 0x90 };

static int can_read(uint64_t a, uint64_t bytes) { return a && a % 4 == 0 && mem_guest_readable(a, bytes); }
static int can_write(uint64_t a) {               // not a module's code and constants
    for (int i = 0; i < ldr_count(); i++) {
        const uint64_t into = a - ldr_module(i)->base;
        if (into < ldr_module(i)->data_off && into < ldr_module(i)->size) return 0;
    }
    return can_read(a, 4);
}

// Where the game would crash with this target; NULL: nowhere.
static const char *crash_in(uint64_t target) {
    if (!can_read(target, TARGET_BYTES)) return "the target";
    const uint32_t state = LD32(target + STATE);
    const uint64_t link = LD64(target + LINK), component = LD64(target + COMPONENT);
    if (link && (state < 7 || state > 11) && !(can_read(link + LINK_BACK, LINK_BYTES - LINK_BACK) && can_write(link + LINK_USERS))) return "its link record";
    if (!component) return NULL;
    if (!can_read(component + COMPONENT_COUNTED, 8)) return "its component";
    const uint64_t counted = LD64(component + COMPONENT_COUNTED);
    return !counted || can_write(counted + COUNTED_USERS) ? NULL : "its count of users";
}

// UltraTears asks for more than the game does: that the target's link record belongs to it. A target that fails only
// this is kept; the log tells how often it happens.
static int is_linked(uint64_t target) {
    const uint64_t link = LD64(target + LINK);
    return can_read(link + LINK_BACK, 16) && LD64(link + LINK_BACK) == target && LD32(link + LINK_ID) == LD32(target + ID);
}

static _Atomic uint64_t kept, dropped, unlinked;   // targets so far
static int worth_a_line(uint64_t n) { return n <= 20 || (n & (n - 1)) == 0; }   // of a line that could come often

static void ability_target(Cpu *c) {
    const uint64_t reference = c->x[8], target = can_read(reference, 8) ? LD64(reference) : 0;
    const char *where = !can_read(reference, 8) ? "the reference" : !target || target & 1 ? NULL : crash_in(target);
    c->x[9] = where ? 0 : target;
    if (where) {
        const uint64_t n = ++dropped;
        if (worth_a_line(n)) rt_log("ability: target dropped, the game would crash on %s: %#llx at %#llx; %llu so far", where, (unsigned long long)target, (unsigned long long)reference, (unsigned long long)n);
        return;
    }
    if (!target || target & 1) return;
    const uint64_t n = ++kept;
    if (n == 1) rt_log("ability: targets are checked (TOTK_ABILITY_GUARD=0: not)");
    if (is_linked(target)) return;
    const uint64_t odd = ++unlinked;
    if (worth_a_line(odd)) rt_log("ability: target %#llx kept without a link record of its own; %llu of %llu", (unsigned long long)target, (unsigned long long)odd, (unsigned long long)n);
}

__attribute__((constructor)) static void add_entry(void) { rt_register_host(RT_PATCH_PAGE + ENTRY, ability_target); }
#endif
