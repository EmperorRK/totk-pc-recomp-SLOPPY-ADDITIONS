// The type of item a TexToGo texture belongs to, by its file name (vk_itemtype.h). tests/itemtype_check.py checks it.
//
// The game's names start with what the texture is for: a kind of actor (Armor, Weapon, Enemy, Npc), a material of the
// scenery (Rock, Wall, Wood, Metal) or a group of objects (DgnObj, TwnObj, Etc), whose material then stands in a later
// word. FarTex, Far, CmnTex and MinusObj in front say where a texture is used and tell nothing.
#include <ctype.h>
#include <string.h>
#include <strings.h>

#include "vk_itemtype.h"

typedef struct { const char *word; uint8_t type; } Word;

enum { WORDS = 100, SKIP = 101 };   // the later words decide; no answer from this name

static const Word FIRST[] = {
    {"Armor", VK_ITEM_ARMOR}, {"ZGWObj", WORDS}, {"Zelda", VK_ITEM_PEOPLE}, {"Mipha", VK_ITEM_PEOPLE},
    {"Weapon", VK_ITEM_WEAPON}, {"Quiver", VK_ITEM_WEAPON},
    {"Enemy", VK_ITEM_ENEMY}, {"Bokoblin", VK_ITEM_ENEMY}, {"Lizalfos", VK_ITEM_ENEMY}, {"Moriblin", VK_ITEM_ENEMY},
    {"Lynel", VK_ITEM_ENEMY}, {"Keese", VK_ITEM_ENEMY}, {"Octarock", VK_ITEM_ENEMY}, {"Wizzrobe", VK_ITEM_ENEMY},
    {"Chuchu", VK_ITEM_ENEMY}, {"Giant", VK_ITEM_ENEMY}, {"Sandworm", VK_ITEM_ENEMY}, {"DungeonBoss", VK_ITEM_ENEMY},
    {"AmosStatue", VK_ITEM_ENEMY}, {"Assassin", VK_ITEM_ENEMY}, {"GuardianCannon", VK_ITEM_ENEMY},
    {"Npc", VK_ITEM_PEOPLE}, {"UMii", VK_ITEM_PEOPLE}, {"Link", VK_ITEM_PEOPLE}, {"Sage", VK_ITEM_PEOPLE},
    {"RaumiGolem", VK_ITEM_PEOPLE}, {"Korok", VK_ITEM_PEOPLE}, {"HairShort", VK_ITEM_PEOPLE},
    {"Animal", VK_ITEM_PEOPLE}, {"Horse", VK_ITEM_PEOPLE}, {"Skl", VK_ITEM_PEOPLE}, {"SklHorse", VK_ITEM_PEOPLE},
    {"Dog", VK_ITEM_PEOPLE}, {"Frog", VK_ITEM_PEOPLE}, {"Goat", VK_ITEM_PEOPLE}, {"LittleBird", VK_ITEM_PEOPLE},
    {"Beetle", VK_ITEM_PEOPLE}, {"Carp", VK_ITEM_PEOPLE}, {"Dragonfly", VK_ITEM_PEOPLE}, {"Lizard", VK_ITEM_PEOPLE},
    {"Trout", VK_ITEM_PEOPLE}, {"Wolf", VK_ITEM_PEOPLE}, {"Bear", VK_ITEM_PEOPLE}, {"Bee", VK_ITEM_PEOPLE},
    {"Butterfly", VK_ITEM_PEOPLE}, {"Donkey", VK_ITEM_PEOPLE}, {"FemaleDeer", VK_ITEM_PEOPLE}, {"Fox", VK_ITEM_PEOPLE},
    {"Crow", VK_ITEM_PEOPLE}, {"Deer", VK_ITEM_PEOPLE}, {"Rabbit", VK_ITEM_PEOPLE}, {"SeaBream", VK_ITEM_PEOPLE},
    {"Bass", VK_ITEM_PEOPLE}, {"Cassowary", VK_ITEM_PEOPLE}, {"SkyCassowary", VK_ITEM_PEOPLE}, {"Hawk", VK_ITEM_PEOPLE},
    {"Boar", VK_ITEM_PEOPLE}, {"Bull", VK_ITEM_PEOPLE}, {"Crab", VK_ITEM_PEOPLE}, {"Duck", VK_ITEM_PEOPLE},
    {"Egret", VK_ITEM_PEOPLE}, {"Fish", VK_ITEM_PEOPLE}, {"Firefly", VK_ITEM_PEOPLE}, {"Kokko", VK_ITEM_PEOPLE},
    {"Moose", VK_ITEM_PEOPLE}, {"Salmon", VK_ITEM_PEOPLE}, {"Cow", VK_ITEM_PEOPLE}, {"Grasshopper", VK_ITEM_PEOPLE},
    {"Gull", VK_ITEM_PEOPLE}, {"SkyGull", VK_ITEM_PEOPLE}, {"Sheep", VK_ITEM_PEOPLE}, {"Squirrel", VK_ITEM_PEOPLE},
    {"Item", VK_ITEM_ITEM}, {"BoarMeat", VK_ITEM_ITEM}, {"ChuchuItem", VK_ITEM_ITEM}, {"SecretStone", VK_ITEM_ITEM},
    {"Rock", VK_ITEM_STONE}, {"Stone", VK_ITEM_STONE}, {"Cliff", VK_ITEM_STONE}, {"CrystalRock", VK_ITEM_STONE},
    {"HyruleCastleZonauRock", VK_ITEM_STONE}, {"HardLava", VK_ITEM_STONE}, {"HardLavaDark", VK_ITEM_STONE},
    {"Sand", VK_ITEM_TERRAIN}, {"Sandl", VK_ITEM_TERRAIN}, {"DriftSand", VK_ITEM_TERRAIN}, {"Snow", VK_ITEM_TERRAIN},
    {"Wood", VK_ITEM_WOOD}, {"BoxWood", VK_ITEM_WOOD}, {"BridgeWoodForest", VK_ITEM_WOOD}, {"ScaffoldWood", VK_ITEM_WOOD},
    {"FireWood", VK_ITEM_WOOD}, {"FireWoodBundle", VK_ITEM_WOOD},
    {"Metal", VK_ITEM_METAL}, {"BoxIron", VK_ITEM_METAL}, {"Cloth", VK_ITEM_CLOTH},
    {"Plant", VK_ITEM_PLANT}, {"Tree", VK_ITEM_PLANT}, {"Leaf", VK_ITEM_PLANT}, {"Flower", VK_ITEM_PLANT},
    {"MrgPrefab", WORDS}, {"Wall", WORDS}, {"Floor", WORDS}, {"Room", WORDS}, {"Builparts", WORDS}, {"Buildparts", WORDS},
    {"BuilParts", WORDS}, {"Bullparts", WORDS}, {"AncientHyrule", WORDS}, {"Mt", WORDS}, {"Etc", WORDS}, {"Ect", WORDS},
    {"ETC", WORDS}, {"Articles", WORDS}, {"Accessory", WORDS}, {"Obj", WORDS}, {"DgnObj", WORDS}, {"TwnObj", WORDS},
    {"FldObj", WORDS}, {"SkyObj", WORDS}, {"SpObj", WORDS}, {"AsbObj", WORDS}, {"Fishing", WORDS}, {"TBox", WORDS},
    {"Mannequin", WORDS}, {"ZonauMat", WORDS}, {"ZonauObj", WORDS}, {"ZonauStatue", WORDS}, {"CookSet", WORDS},
    {"Sign", WORDS}, {"TorchStand", WORDS}, {"BulkheadDoor", WORDS}, {"BulkheadFrame", WORDS}, {"Debris", WORDS},
    {"Violine", WORDS}, {"Flute", WORDS}, {"Bodhran", WORDS}, {"Spike", WORDS}, {"KorokWheel", WORDS},
    {"ThroneFountain", VK_ITEM_STONE},
};

// Looked for anywhere behind the first word, the first match in this order. Glass, ice, light and liquids have a shine
// of their own and are left alone.
static const Word LATER[] = {
    {"Water", SKIP}, {"Glass", SKIP}, {"IceWall", SKIP}, {"Lava", SKIP}, {"Sludge", SKIP}, {"Miasma", SKIP},
    {"Wood", VK_ITEM_WOOD}, {"Plank", VK_ITEM_WOOD}, {"Barrel", VK_ITEM_WOOD}, {"Basket", VK_ITEM_WOOD},
    {"Cloth", VK_ITEM_CLOTH}, {"Flag", VK_ITEM_CLOTH}, {"Carpet", VK_ITEM_CLOTH}, {"Curtain", VK_ITEM_CLOTH},
    {"Iron", VK_ITEM_METAL}, {"Metal", VK_ITEM_METAL}, {"Gold", VK_ITEM_METAL}, {"Chain", VK_ITEM_METAL},
    {"Rock", VK_ITEM_STONE}, {"Stone", VK_ITEM_STONE}, {"Statue", VK_ITEM_STONE}, {"Ruin", VK_ITEM_STONE},
    {"Relief", VK_ITEM_STONE}, {"Brick", VK_ITEM_STONE}, {"Cliff", VK_ITEM_STONE}, {"Castle", VK_ITEM_STONE}, {"Plant", VK_ITEM_PLANT}, {"Leaf", VK_ITEM_PLANT},
    {"Flower", VK_ITEM_PLANT}, {"Tree", VK_ITEM_PLANT}, {"Grass", VK_ITEM_PLANT}, {"Weed", VK_ITEM_PLANT},
    {"BoxParts", VK_ITEM_STONE}, {"Floor", VK_ITEM_STONE}, {"Wall", VK_ITEM_STONE}, {"Pillar", VK_ITEM_STONE},
    {"Sand", VK_ITEM_TERRAIN},
};

// A first word matches as a whole, or with a number or a new capital behind it (Tree5, ZeldaV3, TreeCherry).
static int starts(const char *s, const char *word) {
    size_t n = strlen(word);
    return !strncmp(s, word, n) && !islower((unsigned char)s[n]);
}

int vk_itemtype_of_name(const char *name) {
    const char *slash = strrchr(name, '/');
    const char *s = slash ? slash + 1 : name;
    for (int again = 1; again;) {
        again = 0;
        static const char *const where[] = {"FarTex_", "Far_", "CmnTex_", "MinusObj_"};
        for (int i = 0; i < 4; i++)
            if (!strncmp(s, where[i], strlen(where[i]))) s += strlen(where[i]), again = 1;
    }
    int type = VK_ITEM_NONE, building = 0;
    size_t best = 0;
    for (size_t i = 0; i < sizeof FIRST / sizeof *FIRST; i++) {   // the longest match: BoxWood before Box
        size_t n = strlen(FIRST[i].word);
        if (n > best && starts(s, FIRST[i].word)) best = n, type = FIRST[i].type;
    }
    if (type != WORDS) return type;
    building = !strncasecmp(s, "Wall", 4) || !strncasecmp(s, "Floor", 5) || !strncasecmp(s, "Room", 4) || !strncasecmp(s, "Buil", 4) ||
               !strncasecmp(s, "Bull", 4) || !strncasecmp(s, "AncientHyrule", 13);
    const char *rest = strchr(s, '_');
    if (!rest) return building ? VK_ITEM_STONE : VK_ITEM_OBJECT;
    for (size_t i = 0; i < sizeof LATER / sizeof *LATER; i++)
        if (strstr(rest, LATER[i].word)) return LATER[i].type == SKIP ? VK_ITEM_NONE : LATER[i].type;
    return building ? VK_ITEM_STONE : VK_ITEM_OBJECT;   // walls and floors are stone unless their name says otherwise
}

int vk_itemtype_readable(const char *file, int type, char *out, size_t cap) {
    static const char *const BODY[] = {"Skin", "Hair", "Eye", "Face", "Beard"};
    const char *s = file, *end = s + strcspn(s, ".");   // a dyed variant ends in .<number>
    for (int again = 1; again;) {
        again = 0;
        static const char *const where[] = {"FarTex_", "Far_", "CmnTex_", "MinusObj_"};
        for (int i = 0; i < 4; i++)
            if (!strncmp(s, where[i], strlen(where[i]))) s += strlen(where[i]), again = 1;
    }
    int body = 0;
    for (size_t i = 0; i < sizeof BODY / sizeof *BODY; i++) {
        const char *at = strstr(s, BODY[i]);
        body |= at && at < end && (type == VK_ITEM_ARMOR || type == VK_ITEM_PEOPLE);
    }
    // the map's kind at the end: _Alb, _Nrm, _Spm and so on
    if (end - s > 4 && end[-4] == '_' && isupper((unsigned char)end[-3]) && !isupper((unsigned char)end[-2])) end -= 4;
    size_t n = 0;
    for (const char *c = s; c < end && n + 3 < cap; c++) {
        int up = isupper((unsigned char)*c), lower = c > s && islower((unsigned char)c[-1]);
        if (up && lower) out[n++] = ' ';
        out[n++] = *c == '_' ? ' ' : *c;
    }
    if (cap) out[n] = 0;
    return body;
}
