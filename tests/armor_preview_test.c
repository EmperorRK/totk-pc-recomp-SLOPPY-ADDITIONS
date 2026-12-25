// The armour preview's rules (runtime/armor_preview.c) against a fake doll: clang -std=gnu11 -Iruntime
// tests/armor_preview_test.c -o <out> && <out>. Opens no game and reads no game files.
#include "../runtime/armor_preview.c"

#include <stdarg.h>

enum { EQUIP = 1, REREAD = 2 };
static uint64_t now = 1000000000ull;
static int setting = 1, alive = 1, fails, checks;
static int entry = 1;
static int wears_costume, skipped;
static char calls[256];
static struct { uint64_t w[0x300 / 8]; } doll, comps;
static struct { uint8_t b[0x4700]; } eu;
static Cpu cpu;

uint64_t plat_now_ns(void) { return now; }
int plat_mem_read(uint64_t a, void *out, size_t n) { return memcpy(out, (void *)(uintptr_t)a, n), 1; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
int cfg_bool(const char *name) { return strcmp(name, "TOTK_ARMOR_PREVIEW") ? 0 : setting; }
void rt_log(const char *f, ...) { (void)f; }
static int asked;
void armor_sets_pins(void) { asked++; }
static int context = INPUT_CAM_FREE_ROAM;
int input_camera_context(void) { return context; }
uint64_t inv_doll(void) { return alive ? (uint64_t)(uintptr_t)&doll : 0; }
static _Atomic uint64_t *flags(void) { return (_Atomic uint64_t *)(void *)(eu.b + EU_FLAGS); }

uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    (void)c;
    va_list a;
    va_start(a, n);
    uint64_t v[8] = {0};
    for (int i = 0; i < n; i++) v[i] = va_arg(a, uint64_t);
    va_end(a);
    size_t at = strlen(calls);
    static uint64_t costume_read;
    if (fn == REREAD && v[1] == SLOT_HEAD && wears_costume) costume_read = now;
    if (fn == EQUIP && costume_read == now) fails++, puts("FAIL a piece overtakes the costume being read");
    if (fn == EQUIP) {
        const char *name = *(const char **)(uintptr_t)v[2];
        snprintf(calls + at, sizeof calls - at, "+%d:%s/%d ", (int)v[1], name, (int32_t)v[3]);
        if (strstr(name, "Costume")) atomic_fetch_or(flags(), EU_COSTUME);
    } else {
        snprintf(calls + at, sizeof calls - at, "-%d ", (int)v[1]);
        // as the game does: the head's costume sets the bit, which keeps the other two slots from being read
        if (atomic_load(flags()) & EU_COSTUME) skipped++;
        else if (wears_costume && v[1] == SLOT_HEAD) atomic_fetch_or(flags(), EU_COSTUME);
    }
    return 1;
}

static const Names worn = {"Hat_Head", "Shirt_Upper", "Boots_Lower"};
static ArmorPreviewGame game = {EQUIP, REREAD, {3, 4, 5}};

// ms of frames with the inventory open (hover repeated) or closed; the calls made have to be `want`.
static void frames(int ms, int part, const char *name, const Names rows, const char *want, const char *what) {
    calls[0] = 0;
    for (int t = 0; t < ms; t += 10, now += 10000000ull) {
        if (name) armor_preview_hover((uint64_t)(uintptr_t)&doll, part, name, entry);
        if (rows) armor_preview_rows(rows);
        atomic_fetch_and(flags(), ~EU_COSTUME);   // the game clears the bit every frame
        ArmorPick want[ARMOR_PARTS];
        if (!armor_preview_due(want)) continue;
        for (int p = 0; p < ARMOR_PARTS; p++) {   // armor_sets.c preview_step: worn pieces out, dyes in
            if (!strcmp(want[p].actor, worn[p])) memset(&want[p], 0, sizeof want[p]);
            else if (want[p].actor[0] && !want[p].fixed) want[p].dye = want[p].entry == 7 ? 6 : ARMOR_DYE_NONE;
        }
        armor_preview_apply(&cpu, &game, want);
    }
    checks++;
    int ok = !strcmp(calls, want);
    fails += !ok;
    printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", what, ok ? "" : ": got ", ok ? "" : calls);
}

int main(void) {
    doll.w[0x228 / 8] = (uint64_t)(uintptr_t)&comps;
    comps.w[0x230 / 8] = (uint64_t)(uintptr_t)&eu;
    uint64_t owner = (uint64_t)(uintptr_t)&doll;
    memcpy(eu.b + EU_OWNER, &owner, 8);
    const Names set = {"A_Head", "A_Upper", "Boots_Lower"}, none = {{0}};

    frames(1000, 0, "Hat_Head", NULL, "", "a worn piece needs no preview");
    frames(100, 0, "A_Head", NULL, "", "a passing cursor loads nothing");
    frames(1000, 1, "A_Upper", NULL, "+10:A_Upper/-1 ", "a resting cursor shows the piece once");
    frames(1000, 0, "A_Head", NULL, "-9 -10 -11 +9:A_Head/-1 ", "the first restore reads all three slots");
    frames(1000, 0, "B_Head", NULL, "+9:B_Head/-1 ", "the same part changes directly");
    entry = 7;
    frames(1000, 0, "B_Head", NULL, "+9:B_Head/6 ", "another copy of the piece shows its own dye");
    entry = 1;
    frames(1000, -1, "", NULL, "-9 ", "leaving the tab restores");
    frames(1000, 1, "A_Upper", set, "+9:A_Head/-1 +10:A_Upper/-1 ", "a set shows the parts that differ from the worn ones");
    frames(1000, 1, "A_Upper", none, "-9 -10 ", "rows without a pick show the worn outfit, not the grid's piece");
    frames(1000, 1, "A_Upper", NULL, "+10:A_Upper/-1 ", "back in the grid the cursor counts again");
    frames(1000, -1, NULL, NULL, "-10 ", "closing restores a doll that is still there");
    frames(1000, 0, "Costume_Head", NULL, "+9:Costume_Head/-1 ", "open again: a costume in several parts");
    frames(1000, 1, "A_Upper", NULL, "-9 -10 -11 +10:A_Upper/-1 ", "after a costume all three slots are read again");
    armor_preview_pin();
    frames(1000, 0, "A_Head", NULL, "+9:A_Head/-1 ", "a pinned piece stays on while another part is tried");
    frames(1000, 1, "B_Upper", NULL, "-9 +10:B_Upper/-1 ", "the piece under the cursor wins its slot");
    frames(1000, 1, "A_Upper", NULL, "+10:A_Upper/-1 ", "back on the pinned piece");
    frames(1000, -1, "", NULL, "", "the pin stays on in the other tabs");
    frames(1000, 0, "Costume_Head", NULL, "+9:Costume_Head/-1 ", "a costume goes on over the pin");
    frames(1000, 2, "A_Lower", NULL, "-9 -10 -11 +10:A_Upper/-1 +11:A_Lower/-1 ", "after it the pin is put on again");
    frames(1000, 1, "A_Upper", NULL, "-11 ", "the cursor on the pin");
    int here;
    checks++;
    if (armor_preview_pins(&here) != 2 || !here) fails++, puts("FAIL the pin is told");
    else puts("PASS the pin is told");
    checks += 2;
    ArmorPick got[ARMOR_PARTS];
    entry = 7;   // another copy under the cursor now; the pin keeps its own
    int n = armor_preview_pinned(got);
    entry = 1;
    if (n != 1 || got[0].actor[0] || strcmp(got[1].actor, "A_Upper") || got[1].entry != 1) fails++, puts("FAIL the pinned copies are given");
    else puts("PASS the pinned copies are given");
    armor_preview_equip();
    if (asked != 1) fails++, puts("FAIL the pins are put on when asked");
    else puts("PASS the pins are put on when asked");
    armor_preview_pin();
    frames(1000, -1, "", NULL, "-10 ", "a second press lets the pin go");
    frames(1000, 0, "Costume_Head", NULL, "+9:Costume_Head/-1 ", "a costume again");
    armor_preview_pin();
    frames(1000, 1, "A_Upper", NULL, "-9 -10 -11 +10:A_Upper/-1 ", "a pinned costume steps back for another piece");
    frames(1000, -1, "", NULL, "-10 +9:Costume_Head/-1 ", "and comes back when no piece is under the cursor");
    frames(1000, 1, "A_Upper", NULL, "-9 -10 -11 +10:A_Upper/-1 ", "over the pinned costume once more");
    armor_preview_pin();
    frames(1000, -1, "", NULL, "", "a piece pinned after a costume takes its place");
    checks++;
    if (armor_preview_pins(&here) != 2) fails++, puts("FAIL the costume's pin is gone");
    else puts("PASS the costume's pin is gone");
    frames(1000, 0, "Costume_Head", NULL, "+9:Costume_Head/-1 ", "the costume over the pinned piece");
    armor_preview_pin();
    frames(1000, -1, "", NULL, "-9 -10 -11 +9:Costume_Head/-1 ", "a costume pinned after a piece takes its place");
    checks++;
    if (armor_preview_pins(&here) != 1) fails++, puts("FAIL the piece's pin is gone");
    else puts("PASS the piece's pin is gone");
    frames(1000, -1, NULL, NULL, "-9 -10 -11 ", "closing ends the pins");
    game.worn[0] = 8, wears_costume = 1, skipped = 0;
    checks++;
    if (armor_preview_pins(&here)) fails++, puts("FAIL no pin is left");
    else puts("PASS no pin is left");
    checks++;
    armor_preview_equip();
    if (asked != 1) fails++, puts("FAIL nothing is put on without a pin");
    else puts("PASS nothing is put on without a pin");
    frames(1000, 1, "A_Upper", NULL, "+10:A_Upper/-1 ", "a piece over a worn costume");
    frames(1000, 2, "A_Lower", NULL, "-9 -10 -11 +11:A_Lower/-1 ", "another piece: his costume is read as a whole first");
    frames(1000, 0, "Hat_Head", NULL, "-9 -10 -11 ", "his costume comes back as a whole");
    checks++;
    if (skipped != 4) fails++, puts("FAIL his costume keeps its body and legs");
    else puts("PASS his costume keeps its body and legs");
    game.worn[0] = 3, wears_costume = 0;
    frames(1000, 2, "A_Lower", NULL, "+11:A_Lower/-1 ", "other clothes");
    frames(1000, 1, "A_Upper", NULL, "-9 -10 -11 +10:A_Upper/-1 ", "are looked at again");
    frames(1000, 2, "A_Lower", NULL, "-10 +11:A_Lower/-1 ", "and read slot by slot");
    frames(1000, -1, NULL, NULL, "-11 ", "closed again");
    ArmorPick offer[ARMOR_PARTS] = {{.actor = "A_Head", .entry = -1, .dye = 2, .fixed = 1}, {.actor = "B_Upper", .entry = -1, .dye = ARMOR_DYE_NONE}};
    armor_preview_offer(offer);
    frames(1000, -1, "", NULL, "+9:A_Head/2 +10:B_Upper/-1 ", "a shared outfit goes on when the inventory opens, in its dyes");
    Names look = {"Hat_Head", "Shirt_Upper", "Boots_Lower"};
    int dye[ARMOR_PARTS] = {9, 9, 4};
    checks++;
    if (!armor_preview_look(look, dye) || strcmp(look[0], "A_Head") || dye[0] != 3 || strcmp(look[1], "B_Upper") || dye[1] != 0 ||
        strcmp(look[2], "Boots_Lower") || dye[2] != 4) fails++, puts("FAIL the outfit he shows is told");
    else puts("PASS the outfit he shows is told");
    context = INPUT_CAM_DISABLED, alive = 0;
    frames(3000, -1, NULL, NULL, "", "the inventory falls silent inside it: its Link is gone for a while");
    alive = 1;
    frames(1000, -1, "", NULL, "+9:A_Head/2 +10:B_Upper/-1 ", "the outfit goes on again when it is back");
    context = INPUT_CAM_FREE_ROAM;
    frames(1000, -1, NULL, NULL, "-9 -10 -11 ", "it ends with the inventory");
    checks++;
    if (armor_preview_look(look, dye)) fails++, puts("FAIL nothing is shown then");
    else puts("PASS nothing is shown then");
    frames(1000, 0, "Costume_Head", NULL, "+9:Costume_Head/-1 ", "and is not there the next time");
    checks++;
    if (!armor_preview_look(look, dye) || strcmp(look[0], "Costume_Head") || look[1][0] || look[2][0]) fails++, puts("FAIL a costume is the whole outfit");
    else puts("PASS a costume is the whole outfit");
    frames(1000, 2, "A_Lower", NULL, "-9 -10 -11 +11:A_Lower/-1 ", "a piece after it");
    setting = 0;
    frames(1000, 1, "A_Upper", NULL, "-11 ", "switching the setting off restores");
    checks++;
    if (armor_preview_held()) fails++, puts("FAIL nothing is held after the restore");
    else puts("PASS nothing is held after the restore");
    setting = 1;
    frames(1000, 0, "A_Head", NULL, "+9:A_Head/-1 ", "on again");
    alive = 0;
    frames(1000, -1, NULL, NULL, "", "a doll that is gone is left alone");
    alive = 1;
    owner = 1, memcpy(eu.b + EU_OWNER, &owner, 8);
    frames(1000, 0, "A_Head", NULL, "", "a component that is not the doll's own is left alone");
    printf("%d checks, %d failures\n", checks, fails);
    return fails != 0;
}
