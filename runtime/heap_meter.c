// Heap meter: how full the game's texture heap is, now and at its fullest since the start. For the menu's Texture packs
// tab (ui/menu.cpp) and the log (vk_census.c): the extra texture heap (TOTK_TEX_HEAP_EXTRA_MB) costs RAM
// for its whole size whether textures fill it or not, and nothing else tells the player how much a pack really takes.
//
// The world's textures live in one NVN memory pool inside the game heap "TextureHeap" (agl::TextureDataMgr). The game
// hands the pool out with a two-level segregated fit allocator, "aglTextureDataMgr::CompactibleHeap", whose records lie
// outside the pool. The allocator keeps no total, so the meter adds up its free blocks: the pool's size less those is
// what the textures take. Offsets, from the allocator's code (1.2.1 / 1.4.3):
//   manager      *(*(main+0x4635730)) / *(*(main+0x3966068))   (the pool is made in main+0xeb2994 / main+0xccc3d8)
//   allocator    manager +0x40
//   bitmaps      +0x40, one word: which rows have free blocks; +0x44, one word per row: which of its 32 classes do
//   rows         27 / 30 (blocks below 4 / 16 GiB; a larger one is filed in the last row)
//   list heads   +0xb0 / +0xc0, 32 pointers per row
//   pool         address +0x1c18 / +0x1f28, size +0x1c20 / +0x1f30
//   block        magic +0 (0xd15ab1ed free), address +0x18, size +0x20, the next free block of its class +0x28: a signed
//                word in 4-byte units from the field / in 8-byte units from the block; the lists are circular
//
// The reader takes no lock of the game's, so a block can move while it is read. Every pointer is checked, a sum that
// breaks a rule is dropped, and the next sample tries again. Nothing here writes guest memory.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"

#define FREE_MAGIC 0xd15ab1edu
#define BLOCKS_MAX 65536     // more free blocks than this is a broken list
#define SAMPLE_MS 500

typedef struct { uint64_t manager, rows, heads, pool; } Site;

static const Site *site(void) {
    static const Site v121 = {0x4635730, 27, 0xb0, 0x1c18}, v143 = {0x3966068, 30, 0xc0, 0x1f28};
    return rt_game_version == 121 ? &v121 : rt_game_version == 143 ? &v143 : NULL;
}

static uint64_t ptr(uint64_t a) { return a && !(a & 7) && mem_guest_readable(a, 8) ? LD64(a) : 0; }

typedef struct { uint64_t size, free, largest, blocks; } Sum;

// One pass over the free lists. 0: the pool is not there yet, or a list changed under the reader.
static int sum_free(const Site *s, Sum *out) {
    uint64_t heap = ptr(ptr(ptr(MOD_MAIN_BASE + s->manager)) + 0x40);
    if (!heap || !mem_guest_readable(heap, s->pool + 16)) return 0;
    uint64_t base = LD64(heap + s->pool), size = LD64(heap + s->pool + 8);
    if (!base || !size) return 0;
    Sum r = {size, 0, 0, 0};
    uint32_t rows = LD32(heap + 0x40);
    for (uint64_t i = 0; i < s->rows; i++) {
        if (!(rows >> i & 1)) continue;
        uint32_t classes = LD32(heap + 0x44 + 4 * i);
        for (uint64_t j = 0; j < 32; j++) {
            if (!(classes >> j & 1)) continue;
            uint64_t head = LD64(heap + s->heads + (i << 8) + 8 * j), b = head;
            do {
                if (!b || b & 7 || !mem_guest_readable(b, 0x48) || LD32(b) != FREE_MAGIC) return 0;
                uint64_t at = LD64(b + 0x18), n = LD64(b + 0x20);
                if (at < base || n > size || at - base > size - n || ++r.blocks > BLOCKS_MAX) return 0;
                r.free += n;
                if (n > r.largest) r.largest = n;
                int64_t step = (int32_t)LD32(b + 0x28);
                b = !step ? head : RT_V143 ? b + (uint64_t)(step * 8) : b + 0x28 + (uint64_t)(step * 4);
            } while (b != head);
        }
    }
    if (r.free > size) return 0;
    *out = r;
    return 1;
}

static struct { uint64_t used, size, peak, largest, blocks, ms, tries, misses, ns; } M;

// The render thread, each frame (vk_mem_census): a sample every SAMPLE_MS. The menu reads the result on that thread too.
void heap_meter_frame(void) {
    const Site *s = site();
    uint64_t now = plat_now_ms();
    if (!s || now - M.ms < SAMPLE_MS) return;
    M.ms = now;
    uint64_t t0 = plat_now_ns();
    Sum r;
    int ok = 0;
    for (int k = 0; k < 3 && !ok; k++) ok = sum_free(s, &r);
    M.ns += plat_now_ns() - t0;
    M.tries++;
    if (!ok) {
        M.misses++;
        return;
    }
    M.size = r.size, M.used = r.size - r.free, M.largest = r.largest, M.blocks = r.blocks;
    if (M.used > M.peak) M.peak = M.used;
}

int heap_meter_tex(uint64_t *used, uint64_t *peak, uint64_t *size) {
    *used = M.used, *peak = M.peak, *size = M.size;
    return M.size != 0;
}

void heap_meter_log(uint64_t frame) {
    if (!M.size) return;
    rt_log("heap: texture heap at frame %llu: %llu of %llu MiB in use, %llu MiB at most so far; largest free block %llu "
           "MiB, %llu free blocks; %llu samples (%llu missed), %.1f us each", (unsigned long long)frame,
           (unsigned long long)(M.used >> 20), (unsigned long long)(M.size >> 20), (unsigned long long)(M.peak >> 20),
           (unsigned long long)(M.largest >> 20), (unsigned long long)M.blocks, (unsigned long long)M.tries,
           (unsigned long long)M.misses, (double)M.ns / 1e3 / (double)(M.tries ? M.tries : 1));
}

// ---- the heap tree (TOTK_HEAP_TREE=1, diagnostic): every game heap of a MiB or more, its place, size and free bytes.
// sead::Heap: name +0x20, start +0x28, size +0x30, parent +0x38, children +0x48 (first; the list's end is +0x40, the
// node's offset in a child +0x54). sead::ExpHeap: free blocks +0xb8 (first; end +0xb0, node offset +0xc4), a block's
// size at +0x18.
#define TREE_MAX 4096

static void heap_name(uint64_t heap, char *out, size_t cap) {
    uint64_t p = LD64(heap + 0x20);
    size_t i = 0;
    for (; i + 1 < cap && p && mem_guest_readable(p + i, 1) && LD8(p + i); i++) out[i] = (char)LD8(p + i);
    out[i] = 0;
}

static void tree(uint64_t h, uint64_t root, int depth, int *left) {
    if (!h || h & 7 || !mem_guest_readable(h, 0xe0) || depth > 12 || --*left < 0) return;
    uint64_t size = LD64(h + 0x30), vt = LD64(h) - MOD_MAIN_BASE, room = 0, big = 0;
    int exp = vt == (RT_V143 ? 0x3900d18u : 0x45b7450u);
    if (size < 1 << 20) return;
    if (exp) {
        int64_t off = (int32_t)LD32(h + 0xc4);
        int n = 0;
        for (uint64_t e = ptr(h + 0xb8); e && e != h + 0xb0 && n < BLOCKS_MAX; e = ptr(e + 8), n++) {
            uint64_t b = e - (uint64_t)off, f = mem_guest_readable(b, 0x20) ? LD64(b + 0x18) : 0;
            room += f;
            if (f > big) big = f;
        }
    }
    char name[128];
    heap_name(h, name, sizeof name);
    rt_log("heap tree: %*s%s: at %llu MiB, %.1f MiB%s", 2 * depth, "", name,
           (unsigned long long)((LD64(h + 0x28) - root) >> 20), (double)size / 1048576.0, exp ? "" : " (no free list)");
    if (exp) rt_log("heap tree: %*s  free %.1f MiB, largest %.1f MiB", 2 * depth, "", (double)room / 1048576.0,
                    (double)big / 1048576.0);
    int64_t off = (int32_t)LD32(h + 0x54);
    for (uint64_t e = ptr(h + 0x48); e && e != h + 0x40 && *left > 0; e = ptr(e + 8)) tree(e - (uint64_t)off, root, depth + 1, left);
}

// heap: any game heap; the tree starts at its topmost parent. 0: the texture manager's own.
void heap_meter_tree(uint64_t heap) {
    const char *on = getenv("TOTK_HEAP_TREE");
    if (!on || !atoi(on) || !site()) return;
    if (!heap) heap = ptr(ptr(ptr(MOD_MAIN_BASE + site()->manager)) + 0x3b8);
    for (int i = 0; i < 16; i++) {
        uint64_t up = heap ? ptr(heap + 0x38) : 0;
        if (!up) break;
        heap = up;
    }
    if (!heap || !mem_guest_readable(heap, 0xe0)) return;
    int left = TREE_MAX;
    tree(heap, LD64(heap + 0x28), 0, &left);
}
