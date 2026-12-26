// How much larger the game's heaps get for what the player and the mods ask, and what of it the game can take.
//
// The game has one large heap and cuts it into named ones by a table (heap_table.c). Five things want more than the
// table gives:
// - larger pictures: the render targets of the output, the scene and the sun's shadow map live in a heap of a fixed
//   size inside "Graphics". Shipped it holds 1920x1080, and at 2560x1440 it runs out on the title screen. Its size
//   follows the pixels of output and scene (MacNativeGames measured a 3440x1440 output with a 4620x1935 scene: +258 MiB
//   crashed, +400 MiB loaded; the rule here gives +750 MiB).
// - grass further out: the map of the near grass gets larger textures (grass_growth).
// - textures: packs, mod patches, a co-op friend's area and the player's own extra (settle_textures).
// - actors: the draw distance and co-op.
// - content mods with tables of their own (mod_heaps.c).
// The application pool and the game's heap grow by the same amounts (memory.c mem_init asks here first of all), so that
// no other heap gets smaller. Everything is settled once: pool, table and patches must agree for the whole run.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_core.h"
#include "heap_guard.h"
#include "host.h"
#include "mods.h"
#include "platform/platform.h"
#include "resolution_own.h"

#define NAME_GRASS "\xe8\x8d\x89"   // 草
#define NAME_WORLD "\xe3\x82\xb2\xe3\x83\xbc\xe3\x83\xa0\xe3\x82\xb0\xe3\x83\xa9\xe3\x83\x95\xe3\x82\xa3\xe3\x83\x83\xe3\x82\xaf\xe3\x82\xb9"   // ゲームグラフィックス, which "TextureHeap" is cut from
#define MIB 1024ull                 // in KiB, the unit of this file

// The render target heap stays under 2 GiB for the scene's sake: 1.2.1 finds textures in a pool by a signed 32-bit
// offset (recomp/patches-v121.txt, set pooloff), and nothing larger was ever run. An 8K output alone may pass it.
#define TARGETS_MOST_KIB (1984 * MIB)

// ---- the budget
// Past a certain growth the game fails an allocation while it loads and dies on a null read. What it boots with was
// measured on 1.2.1 at 3840x2160 with a scene of the same size:
//   ZGW with its larger heap layout, the pool growing along: 916480 KiB booted, the same and 27954 KiB of grass died at
//     main+0x110c094. The game's heap was then past 0xBC000000, where it dies whatever grew.
//   The same with the pool held below that (memory.c GAME_HEAP_CEILING), so that growth past about 913714 KiB comes out
//     of the heap's unnamed rest: 72 MiB of the rest ran for 15 minutes, 110 MiB booted, 128 MiB died at main+0x1188650,
//     192 MiB at main+0xd2fb54. The game takes from that rest while it plays too, so the budget ends at the 72 MiB.
//   ZGW held at its first layout (plugin_init.c zgw_heap_tab), or no plugin at all: the pool may grow along, and shadow
//     map 4096 with grass 400 % ran (heap 3478 MiB), as did growths up to 9922560 KiB with 4096 MB of extra textures.
// So the budget depends on the version and on whether every plugin in the build is one whose heap layout is held.
#define BUDGET_POOL_HELD 990208ull
#define BUDGET_POOL_GROWS 916480ull
// The last measurement, and past it two for each further megabyte of textures, which grow two heaps of the table. Mod
// patches come on top of the slider, so a full slider leaves them 1 GiB.
#define TEXTURES_MOST_MB (HEAP_TEXTURE_SLIDER_MB + 1024)
#define BUDGET_LAYOUT_HELD (9922560 + 2 * MIB * (TEXTURES_MOST_MB - 4096))

typedef struct { uint64_t boot, textures; } Budget;

static Budget budget(void) {
    int held = plugins_heap_known();
    Budget b = {BUDGET_POOL_GROWS, BUDGET_POOL_GROWS};
    if (rt_game_version == 121) b.boot = b.textures = held ? BUDGET_LAYOUT_HELD : BUDGET_POOL_HELD;
    else if (RT_V143 && held) b.textures = BUDGET_LAYOUT_HELD;   // its shadow and grass were not run past the old wall
    const char *test = getenv("TOTK_HEAP_BUDGET");   // KiB, to look for the wall without a build
    double kib = test ? strtod(test, NULL) : 0;
    if (kib <= 0) return b;
    uint64_t set = (uint64_t)kib;
    if (set != b.boot)
        rt_log("resolution: heap budget %llu KiB (TOTK_HEAP_BUDGET), the measured default is %u KiB", (unsigned long long)set,
               (unsigned)b.boot);
    return (Budget){set, set};
}

static uint64_t left_of(uint64_t whole, uint64_t used) { return whole > used ? whole - used : 0; }
static uint64_t whole_mib(uint64_t kib) { return (kib + MIB - 1) / MIB * MIB; }
static uint64_t pool_bytes(uint64_t kib) { return (kib + 2 * MIB - 1) / (2 * MIB) * (2 * MIB) << 10; }

// ---- what each part wants
static struct {
    uint64_t targets, grass, slider;
    int grass_percent;
    uint64_t textures_most;   // UINT64_MAX: what is asked fits
    int textures_settled;
    uint64_t textures, textures_asked;
    int textures_why, textures_low;
} G = {.grass_percent = 100, .textures_most = UINT64_MAX};

// Three frames of the sun's shadow map are in flight, each four cascades of 16-bit depth.
static uint64_t shadow_kib(unsigned side) {
    return side > RES_SHADOW ? ((uint64_t)side * side - RES_SHADOW * RES_SHADOW) * (3 * 4 * 2) / 1024 : 0;
}

// The pixels a size has beyond the shipped one's, as a share of those.
static double beyond(ResSize size, ResSize shipped) {
    return fmax(0, (double)size.w * size.h / (shipped.w * shipped.h) - 1);
}

static uint64_t targets_growth(ResSize out, ResSize scene, unsigned shadow) {
    double times = 1 + (beyond(out, RES_OUT) + beyond(scene, RES_SCENE));
    return (uint64_t)ceil(HEAP_TARGETS_KIB * times / MIB) * MIB - HEAP_TARGETS_KIB + whole_mib(shadow_kib(shadow));
}

double heap_scene_pixels(ResSize out, unsigned shadow) {
    double times = (double)(TARGETS_MOST_KIB - shadow_kib(shadow)) / HEAP_TARGETS_KIB - 1 - beyond(out, RES_OUT);
    return (1 + fmax(0, times)) * RES_SCENE.w * RES_SCENE.h;
}

// The near grass map grows on both sides, so its heap by the square.
static uint64_t grass_growth(int percent) {
    return percent > 100 ? (uint64_t)HEAP_GRASS_KIB * (unsigned)(percent * percent - 10000) / 10000 : 0;
}

uint64_t res_actor_heap_extra_kib(void) {
    return draw_distance_actor_heap_extra_kib() + coop_actor_heap_kib(HEAP_ACTORS_KIB);
}

static uint64_t slider_kib(void) {
    const char *v = cfg_get("TOTK_TEX_HEAP_EXTRA_MB");
    if (!v || !*v) return 0;
    char *end;
    long mb = strtol(v, &end, 10);
    if (end != v && !*end && mb >= 0 && mb <= (long)HEAP_TEXTURE_SLIDER_MB) return (uint64_t)mb * MIB;
    rt_log("resolution: TOTK_TEX_HEAP_EXTRA_MB=%s is not 0..%u; 0", v, HEAP_TEXTURE_SLIDER_MB);
    return 0;
}

// ---- sharing the budget out
// The shadow map comes first, on its own: it sharpens every outline, which shows more than grass in the distance.
static unsigned fit_shadow(ResSize out, ResSize scene, unsigned asked, uint64_t most) {
    static const unsigned smaller[] = {3072, 2048, 1536, 1024, RES_SHADOW};
    uint64_t wants = targets_growth(out, scene, asked);
    if (asked <= RES_SHADOW || wants <= most) return asked;
    unsigned side = 0;
    for (size_t i = 0; i < sizeof smaller / sizeof *smaller && !side; i++)
        if (targets_growth(out, scene, smaller[i]) <= most) side = smaller[i];
    rt_log("resolution: TOTK_SHADOW_RES=%u would take %llu KiB of heap growth on its own, past the %u KiB that boots; the "
           "sun shadow map is %s", asked, (unsigned long long)wants, (unsigned)most, side ? "smaller" : "the game's own");
    return side;
}

// Then the grass. Its heap has no parent in the table, so only a shorter range makes it smaller.
static int fit_grass(int asked, uint64_t room, uint64_t most) {
    int fits = (int)fmin(400, sqrt((double)room * 10000 / HEAP_GRASS_KIB + 10000));
    if (asked <= fits || asked <= 100) return asked;
    rt_log("resolution: TOTK_GRASS_RANGE=%d asks for %llu KiB of grass heap beside that shadow map, past the %u KiB of "
           "heap growth that boots; the grass range is %d %%", asked, (unsigned long long)grass_growth(asked), (unsigned)most,
           fits);
    return fits;
}

// The textures get what is left. Their heap and the one it is cut from both grow in the table, so each megabyte counts
// twice. Only the player's extra and the patches' room are measured against it; the cap then holds for a pack too.
static uint64_t fit_textures(uint64_t slider, uint64_t room, uint64_t most) {
    uint64_t patches = mods_patch_tex_kib(), asked = slider + patches, fits = room / 2 / MIB * MIB;
    if (asked <= room / 2) return UINT64_MAX;
    rt_log("resolution: TOTK_TEX_HEAP_EXTRA_MB=%u and the mod patches' %llu KiB would grow TextureHeap and its parent by "
           "%llu KiB together, past the %u KiB of heap growth that boots; the texture heap grows by %llu KiB instead (about "
           "%llu MB)", (unsigned)(slider / MIB), (unsigned long long)patches, (unsigned long long)asked * 2, (unsigned)most,
           (unsigned long long)fits, (unsigned long long)(fits / MIB));
    return fits;
}

unsigned heap_growth_settle(ResSize out, ResSize scene, unsigned shadow) {
    Budget most = budget();
    G.slider = slider_kib();
    shadow = fit_shadow(out, scene, shadow, most.boot);
    G.targets = targets_growth(out, scene, shadow);
    uint64_t used = G.targets + res_actor_heap_extra_kib() + mod_heaps_extra_kib();
    int percent = cfg_int("TOTK_GRASS_RANGE");
    percent = percent < 50 ? 50 : percent > 400 ? 400 : percent;
    G.grass_percent = fit_grass(percent, left_of(most.boot, used), most.boot);
    G.grass = grass_growth(G.grass_percent);
    G.textures_most = fit_textures(G.slider, left_of(most.textures, used + G.grass), most.textures);
    return shadow;
}

// ---- the texture heap
static int set_is_on(const char *set, const char *env) {   // mem_init runs before rt_patches_init reads the switches
    const char *v = cfg_get(env);
    return rt_patch_set(set) >= 0 && (!v || strcmp(v, "0"));
}

// ZGW takes 13 % more texture heap than the table says, in its first layout too (on 1.2.1 with the 4K pack the game
// asked for 4500756 KiB where the table said 3990392, 13 % of the texture heap's 3925880 more). A plugin the port does
// not know may be another ZGW.
static unsigned plugin_share(void) { return plugins_has_zgw_heap() || !plugins_heap_known() ? 13 : 0; }

#define TEXTURES_NEAR_KIB (6400 * MIB)
#define FAR_ROOM_KIB (24 * MIB)   // what the set texplace takes of the parent heap

// The most the game's own addressing takes, and what the menu says when that is the reason.
static uint64_t reach_kib(int *why) {
    if (!RT_V143 && !(rt_game_version == 121 && set_is_on("pool64", "TOTK_POOL64_PATCH"))) {
        // The texture loader keeps byte offsets in 32 bits, so the pool must stay below 4 GiB: 495 MiB as shipped and
        // 3584 more, or 3072 when ZGW adds its share.
        *why = RES_TEX_POOL32;
        return (plugins_has_zgw_heap() ? 3072 : 3584) * MIB;
    }
    // Offsets of 64 bits, by the set pool64 on 1.2.1. The streaming manager still links its texture objects by signed
    // 32-bit offsets, 8 GiB far on 1.2.1 and 16 on 1.4.3. Past that the set texplace has to put the pool at the top of
    // the heap, and 1.4.3's allocator needs its last bin mended (texclass).
    int far = set_is_on("texplace", "TOTK_TEXPLACE_PATCH") && (!RT_V143 || set_is_on("texclass", "TOTK_TEXCLASS_PATCH"));
    *why = RES_TEX_LIMIT;
    return far ? TEXTURES_MOST_MB * MIB : TEXTURES_NEAR_KIB;
}

// A pack's room is made for the pack and the slider for what the player adds, so the larger of the two counts. The mod
// patches' textures (mods_patches.c) and a friend's area are in neither and come on top.
static void settle_textures(void) {
    if (G.textures_settled) return;
    res_heap_extra_kib();   // the sizes, and with them the budget
    G.textures_settled = 1;
    uint64_t pack = heap_table_mods_kib(), patches = mods_patch_tex_kib();
    uint64_t kib = (G.slider > pack ? G.slider : pack) + patches;
    kib += coop_tex_heap_kib(kib, HEAP_TEXTURE_KIB);
    G.textures_asked = kib;
    G.textures_why = RES_TEX_FULL;
    if (kib > G.textures_most) {
        kib = G.textures_most;
        G.textures_why = pack > G.slider ? RES_TEX_SLIDER : RES_TEX_BUDGET;
    }
    int why;
    uint64_t reach = reach_kib(&why);
    if (kib > reach) {
        if (why == RES_TEX_POOL32)
            rt_log("resolution: texture heap growth limited from %llu to %llu KiB for 32-bit pool offsets",
                   (unsigned long long)kib, (unsigned long long)reach);
        kib = reach;
        G.textures_why = why;
    }
    // Last what this PC can spare. A pack and the patches keep their room (heap_guard.c).
    uint64_t spare = heap_guard_tex_kib(kib, pack + patches, plugin_share(), &G.textures_low);
    if (spare < kib) {
        kib = spare;
        G.textures_why = RES_TEX_MEMORY;
    }
    G.textures = kib;
    if (kib < G.textures_asked)
        rt_log("resolution: the texture heap gets %llu of the %llu KiB asked (%llu KiB short, reason %d); textures that do "
               "not fit make the game start its panic Blood Moon over and over", (unsigned long long)kib,
               (unsigned long long)G.textures_asked, (unsigned long long)(G.textures_asked - kib), G.textures_why);
}

int heap_texture_far(void) {
    settle_textures();
    return G.textures > TEXTURES_NEAR_KIB;
}

int res_tex_heap_status(uint64_t *asked_kib, uint64_t *given_kib) {
    settle_textures();
    if (asked_kib) *asked_kib = G.textures_asked;
    if (given_kib) *given_kib = G.textures;
    return G.textures_why;
}

int res_tex_heap_low_memory(void) {
    settle_textures();
    return G.textures_low;
}

// ---- what the others grow by
int heap_grass_percent(void) {
    res_heap_extra_kib();
    return G.grass_percent;
}

uint64_t res_heap_extra_kib(void) {
    unsigned out[2];
    res_wanted(out);   // settles the sizes, which settle the growth
    return G.targets;
}

uint64_t res_grass_heap_extra_kib(void) {
    res_heap_extra_kib();
    return G.grass;
}

uint64_t res_heap_extra_bytes(void) { return pool_bytes(res_heap_extra_kib()); }
uint64_t res_grass_heap_extra_bytes(void) { return pool_bytes(res_grass_heap_extra_kib()); }
uint64_t res_actor_heap_extra_bytes(void) { return pool_bytes(res_actor_heap_extra_kib()); }

uint64_t res_tex_heap_extra_bytes(void) {
    settle_textures();
    return pool_bytes(G.textures);
}

// The pool grows by the texture heap once, although two sizes of the table do: only the parent is cut from the game's
// heap. Without the plugins' share the game's own heap ran out (a write through a null block in main+0x1188650).
uint64_t res_tex_heap_pool_bytes(void) {
    settle_textures();
    uint64_t kib = G.textures, share = plugin_share();
    if (!kib) return 0;
    if (share) kib += kib * share / 100 + 1;
    return pool_bytes(kib + (heap_texture_far() ? FAR_ROOM_KIB : 0));
}

// ---- the table
typedef struct { int32_t *at, was; } Size;

static Size size_of(const HeapTable *t, const char *heap) {
    int32_t *at = heap_table_size(t, heap);
    return (Size){at, at ? *at : 0};
}

static int can_grow(Size s, uint64_t kib) { return s.at && s.was > 0 && kib <= (uint64_t)(INT32_MAX - s.was); }

static int grow_textures(const HeapTable *t) {
    Size heap = size_of(t, "TextureHeap"), parent = size_of(t, NAME_WORLD);
    if (!heap.at || !parent.at) {
        rt_log("resolution: the HeapDef table has no TextureHeap sizes; TOTK_TEX_HEAP_EXTRA_MB left out");
        return 0;
    }
    *heap.at += (int32_t)G.textures;
    // The set texplace makes the heap inside larger than the table says; without room for that in the parent its other
    // children (CreateModelScene) would come up short.
    *parent.at += (int32_t)(G.textures + (heap_texture_far() ? FAR_ROOM_KIB : 0));
    return 1;
}

static void grow_grass(const HeapTable *t) {
    Size grass = size_of(t, NAME_GRASS);
    if (!grass.at) {
        rt_log("resolution: the HeapDef table has no grass heap; grass_range may run out of grass memory");
        return;
    }
    *grass.at += (int32_t)G.grass;
    rt_log("resolution: HeapDef grass heap %d -> %d KiB (TOTK_GRASS_RANGE)", grass.was, *grass.at);
}

static int grow_actors(const HeapTable *t, uint64_t kib) {
    Size heap = size_of(t, "ActorInstanceHeap"), parent = size_of(t, "Actor");
    if (!can_grow(heap, 0) || !can_grow(parent, kib) || parent.was < heap.was) {
        rt_log("resolution: cannot grow ActorInstanceHeap and Actor for draw_distance");
        return 0;
    }
    *heap.at += (int32_t)kib;
    *parent.at += (int32_t)kib;
    rt_log("resolution: HeapDef ActorInstanceHeap %d -> %d KiB, Actor %d -> %d KiB (TOTK_DRAW_DISTANCE)", heap.was,
           *heap.at, parent.was, *parent.at);
    return 1;
}

static void grow_for_mods(const HeapTable *t) {   // on top of what the table has, a mod's own raise included
    int n;
    const ModHeapRoom *room = mod_heaps_rooms(&n);
    char list[512] = "";
    for (size_t i = 0, used = 0; i < (size_t)n; i++) {
        Size s = size_of(t, room[i].heap);
        if (!can_grow(s, room[i].kib)) {
            rt_log("resolution: the HeapDef table has no usable %s size; that heap keeps its own", room[i].heap);
            continue;
        }
        *s.at += (int32_t)room[i].kib;
        if (used < sizeof list)
            used += (size_t)snprintf(list + used, sizeof list - used, "%s%s %d -> %d", used ? ", " : "", room[i].heap, s.was,
                                     *s.at);
    }
    rt_log("resolution: HeapDef room for content mods (mod_heap_room): %s KiB", list);
}

int res_heapdef_build(const void *in, size_t n, void **out, size_t *out_n, int *actor_grown) {
    *out = NULL;
    *actor_grown = 0;
    settle_textures();
    uint64_t actors = res_actor_heap_extra_kib(), mods = mod_heaps_extra_kib(), others = G.targets + G.grass + actors + mods;
    if (!others && !G.textures) return 0;

    HeapTable t;
    heap_table_open(&t, in, n, "the game keeps its own resolution");
    Size targets = size_of(&t, "DynamicTextureAllocatorMem"), graphics = size_of(&t, "Graphics");
    if (!targets.at || !graphics.at) {
        rt_log("resolution: the HeapDef table has no DynamicTextureAllocatorMem / Graphics sizes; the game keeps its own "
               "resolution");
        heap_table_close(&t);
        return 0;
    }
    *targets.at += (int32_t)G.targets;
    *graphics.at += (int32_t)G.targets;
    Size heap = size_of(&t, "TextureHeap"), parent = size_of(&t, NAME_WORLD);
    int textures = G.textures && grow_textures(&t);
    if (!textures && !others) {
        heap_table_close(&t);
        return 0;
    }
    if (G.grass) grow_grass(&t);
    int grown = actors && grow_actors(&t, actors);
    if (mods) grow_for_mods(&t);

    // What the game is given next to what this process holds already: the first line to compare when one start runs and
    // another dies.
    double process = 0, used = 0, limit = 0;
    plat_commit_info(&process, &used, &limit);
    rt_log("resolution: heaps grown: Graphics %d KiB, grass %d KiB, texture %d/%d KiB, growth %llu KiB; commit %.0f MB of "
           "%.0f MB", *graphics.at, size_of(&t, NAME_GRASS).was, textures ? *heap.at : 0, textures ? *parent.at : 0,
           (unsigned long long)(G.targets + G.grass), process, limit);
    *out = heap_table_pack(&t, out_n);
    if (*out) {
        *actor_grown = grown;
        if (G.targets)
            rt_log("resolution: HeapDef DynamicTextureAllocatorMem %d -> %d KiB, Graphics %d -> %d KiB", targets.was,
                   *targets.at, graphics.was, *graphics.at);
        if (textures)
            rt_log("resolution: HeapDef TextureHeap %d -> %d KiB and its parent %d -> %d KiB (TOTK_TEX_HEAP_EXTRA_MB or a "
                   "mod's HeapDef)", heap.was, *heap.at, parent.was, *parent.at);
    }
    heap_table_close(&t);
    return *out != NULL;
}
