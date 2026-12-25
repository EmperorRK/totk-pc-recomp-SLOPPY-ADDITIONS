// The dye rows' rules (runtime/armor_dye.c) against a fake GameData whose writes land three frames later: clang -std=gnu11
// -Iruntime tests/armor_dye_test.c -o <out> && <out>. Opens no game and reads no game files.
#include "../runtime/armor_dye.c"

#include <stdarg.h>

enum { ROOT = 1, STRUCT, INT, ENUM, BOOL, ELEMENT, STRING, SET_INT, SET_ENUM, SET_BOOL, REREAD };
enum { LIST = 4, LAND = 3 };
static uint64_t now = 1000000000ull;
static int fails, checks, zgw = 1, stuck, frame;
static char rereads[64];
static const char *const list[LIST] = {"Armor_002_Head", "Armor_001_Upper", "Armor_022_Lower", "Armor_002_Upper"};
static Cpu cpu;

typedef struct { uint64_t of; uint32_t name; uint32_t v; } Field;   // one value: the struct it is in, its name's hash
static Field fields[64];
static int nfields;
static struct { Field f; int at; } queue[64];
static int nqueue;

static uint32_t *field(uint64_t of, uint32_t name, int make) {
    for (int i = 0; i < nfields; i++)
        if (fields[i].of == of && fields[i].name == name) return &fields[i].v;
    if (!make) return NULL;
    fields[nfields] = (Field){of, name, 0};
    return &fields[nfields++].v;
}

uint64_t plat_now_ns(void) { return now; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
void rt_log(const char *f, ...) { (void)f; }
int armor_piece(const char *actor, ArmorPiece *out) {
    memset(out, 0, sizeof *out);
    return out->dyeable = strcmp(actor, "Armor_022_Lower") != 0, 1;
}

// Struct ids: 100 + i a list entry, 200 Global, 201 Families, 202 Config, 300 the 001/002 upper family, 301 the 002 head's
uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    (void)c;
    va_list a;
    va_start(a, n);
    uint64_t v[8] = {0};
    for (int i = 0; i < n; i++) v[i] = va_arg(a, uint64_t);
    va_end(a);
    uint64_t *out = (uint64_t *)(uintptr_t)v[1];
    uint64_t of = fn >= STRUCT && fn <= SET_BOOL && fn != ELEMENT ? *(uint64_t *)(uintptr_t)v[2] : 0;
    switch (fn) {
    case ROOT:
        *out = v[2] == name_hash("ZGW.ArmorDye.Customization.Global") ? 200 : v[2] == name_hash("ZGW.ArmorDye.Customization.Families") ? 201 :
               v[2] == name_hash("ZGW_STATIC.Config") ? 202 : 0;
        return zgw && *out;
    case STRUCT:
        if (of != 201) return 0;
        *out = v[3] == name_hash("Armor_001_Upper") || v[3] == name_hash("Armor_002_Upper") ? 300 : v[3] == name_hash("Armor_002_Head") ? 301 : 0;
        return *out != 0;
    case ELEMENT:
        if (v[4] >= LIST) return 0;
        return *out = 100 + v[4], 1;
    case STRING: return *out = (uint64_t)(uintptr_t)list[of - 100], 1;
    case INT: case ENUM: case BOOL: {
        uint32_t *f = field(of, (uint32_t)v[3], 0);
        if (!f) return 0;
        if (fn == BOOL) *(uint8_t *)out = (uint8_t)*f;
        else *(uint32_t *)out = *f;
        return 1;
    }
    case SET_INT: case SET_ENUM: case SET_BOOL:
        if (!stuck) queue[nqueue].f = (Field){of, (uint32_t)v[3], (uint32_t)v[1]}, queue[nqueue++].at = frame + LAND;
        return 1;
    case REREAD: snprintf(rereads + strlen(rereads), sizeof rereads - strlen(rereads), "%d ", (int)v[1]); return 1;
    }
    return 0;
}

static ArmorDyeGame game = {ROOT, STRUCT, INT, ENUM, BOOL, ELEMENT, STRING, SET_INT, SET_ENUM, SET_BOOL, REREAD, 1, 2, 3, {0, 1, 2}};
static ArmorDyeState s;

static void frames(int n) {
    while (n--) {
        frame++, now += 16000000;
        for (int i = 0; i < nqueue; i++)
            if (queue[i].at == frame) *field(queue[i].f.of, queue[i].f.name, 1) = queue[i].f.v;
        armor_dye_state(&s);
        if (armor_dye_due()) armor_dye_apply(&cpu, &game);
    }
    armor_dye_state(&s);
}

static void check(int ok, const char *what) {
    checks++;
    if (!ok) fails++, printf("FAIL %s\n", what);
}

static uint32_t val(int of, const char *name) { uint32_t *f = field(of, name_hash(name), 0); return f ? *f : 999; }

int main(void) {
    check(name_hash("ColorVariation") == H_COLOR && name_hash("Blue") == 0xe2911abau && name_hash("Name") == H_NAME, "the hash is the game's");
    for (int i = 0; i < LIST; i++) *field(100 + i, H_COLOR, 1) = name_hash("None");
    for (int of = 200; of <= 301; of++)
        for (int k = 0; k < ARMOR_LOOKS && (of == 200 || of >= 300); k++) {
            char o[32];
            snprintf(o, sizeof o, "Override%s", look_names[k]);
            *field(of, name_hash(look_names[k]), 1) = 0;
            if (of >= 300) *field(of, name_hash(o), 1) = 0;
        }
    *field(202, name_hash("MaxHair"), 1) = 25;

    check(!armor_dye_state(&s), "nothing is known before the first look");
    armor_dye_wear(ARMOR_PARTS, 3);
    frames(20);
    check(!strcmp(s.actor[0], "Armor_002_Head") && !s.dye[0] && !rereads[0], "a dye picked before the first look does nothing");

    armor_dye_wear(ARMOR_PARTS, 2);
    armor_dye_state(&s);
    check(s.dye[0] == 2 && s.dye[1] == 2 && s.dye[2] == 0, "the pick shows at once, but not on a piece without dyes");
    frames(2);
    check(s.dye[0] == 2 && !rereads[0], "it stays shown while the write is on its way");
    frames(20);
    check(!strcmp(rereads, "9 10 ") && s.dye[1] == 2 && val(101, "ColorVariation") == name_hash("Red"), "both pieces are put on again once");
    check(val(103, "ColorVariation") == name_hash("None"), "a piece not worn keeps its dye");

    rereads[0] = 0;
    armor_dye_wear(1, 0);
    frames(20);
    check(!strcmp(rereads, "10 ") && s.dye[0] == 2 && s.dye[1] == 0, "one piece back to its own color");

    rereads[0] = 0;
    armor_dye_wear(1, 5);
    game.worn[1] = 3;
    frames(20);
    check(!rereads[0] && val(103, "ColorVariation") == name_hash("None") && !strcmp(s.actor[1], "Armor_002_Upper"),
          "a piece put on after the pick is left alone");

    stuck = 1, armor_dye_wear(1, 5), frames(100);
    check(!rereads[0] && s.dye[1] == 0, "a write the game drops is given up and the row shows the truth");
    stuck = 0;

    check(s.zgw && s.most[ARMOR_LOOK_HAIR] == 25 && s.most[ARMOR_LOOK_SKIN] == 17, "the highest number comes from ZGW's config");
    armor_dye_look(ARMOR_LOOK_SKIN, 4, 0), frames(30);
    check(val(200, "Skin") == 4 && val(300, "OverrideSkin") == 0 && s.look[0] == 4 && !s.own[0], "a color for every outfit");
    armor_dye_look(ARMOR_LOOK_SKIN, 9, 1), frames(30);
    check(val(200, "Skin") == 4 && val(300, "Skin") == 9 && val(300, "OverrideSkin") == 1 && val(301, "Skin") == 9 && s.own[0] && s.look[0] == 9,
          "a color for this outfit, on the family every rank of a piece shares");
    armor_dye_look(ARMOR_LOOK_EYE, 7, 1), frames(30);
    check(val(301, "Eye") == 7 && val(300, "Eye") == 0 && val(300, "OverrideEye") == 0, "eyes go with the head piece only");
    game.worn[1] = 1, frames(30);
    check(s.own[0] && s.look[0] == 9, "another rank of the piece has the same color");
    armor_dye_look(ARMOR_LOOK_SKIN, 2, 0), frames(30);
    check(val(200, "Skin") == 2 && val(300, "OverrideSkin") == 0 && s.look[0] == 2 && s.own[ARMOR_LOOK_EYE], "a shared color shows on what is worn");
    armor_dye_shared(), frames(30);
    check(!s.own[ARMOR_LOOK_EYE] && s.look[ARMOR_LOOK_EYE] == 0 && val(301, "Eye") == 7, "back to the shared colors");
    armor_dye_look(ARMOR_LOOK_SKIN, 18, 0), frames(30);
    check(val(200, "Skin") == 2, "a number past the highest is refused");

    const char shared[ARMOR_PARTS][ARMOR_ACTOR] = {"Armor_002_Head", "Armor_002_Upper", "Armor_022_Lower"};
    armor_dye_outfit(shared, (int[]){4, 6, -1}, (int[]){-1, 3, 200, -1});
    game.worn[1] = 3, frames(40);
    check(val(100, "ColorVariation") == name_hash("White") && val(103, "ColorVariation") == name_hash("Purple"), "a shared outfit's dyes, once its pieces are on");
    check(val(301, "Hair") == 3 && val(301, "OverrideHair") == 1 && val(200, "Hair") == 0, "its hair color is this outfit's own");
    check(val(200, "Skin") == 2 && !s.own[ARMOR_LOOK_SKIN] && s.look[ARMOR_LOOK_EYE] == 0, "no color where it has none or this ZGW lacks it");
    game.worn[1] = 1, frames(10);
    const uint32_t before = val(101, "ColorVariation");
    armor_dye_outfit(shared, (int[]){-1, 1, -1}, NULL), frames(40);
    check(val(101, "ColorVariation") == before && val(103, "ColorVariation") == name_hash("Purple"), "a piece that is not there dyes no other");
    game.worn[1] = 3, frames(10);

    zgw = 0, rereads[0] = 0, frames(30);
    int queued = nqueue;
    armor_dye_look(ARMOR_LOOK_HAIR, 3, 0), frames(30);
    check(!s.zgw && nqueue == queued, "without ZGW nothing of it is offered or written");
    armor_dye_wear(0, 15), frames(30);
    check(val(100, "ColorVariation") == name_hash("Gray") && !strcmp(rereads, "9 "), "the cloth dye works without ZGW");
    printf("armor dye: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
