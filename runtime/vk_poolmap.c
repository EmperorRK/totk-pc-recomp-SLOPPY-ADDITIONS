#include "vk_poolmap.h"
#include <stdlib.h>
#include <string.h>
#include "host.h"

// Every 64 KiB of address space has the numbers of the pools in it, in the order of the index: by their start, those with
// the same start by age. The last that holds the range is the answer. Up to four numbers are in the entry itself, more in a
// chain of nodes.
//
// Readers take no lock. They note `gen`, read, and look whether it is still the same. What they read may be changed under
// them, so nothing here is ever given back to the system.
enum { REGION = 16, LEAF = 30, TOP = 47, SLOTS = 1 << 16, CHAIN = 0xffff, IN_NODE = 14, IDS = 512 };
enum { LEAF_N = 1 << (LEAF - REGION) };

typedef struct {
    uint64_t lo, hi, base, end;
    VkBuffer buffer;
    VmaAllocation alloc;
    void *pool;
    uint16_t cls;
    uint8_t ask, used;
} __attribute__((aligned(64))) Slot;
_Static_assert(sizeof(Slot) == 64, "a slot is a cache line");
typedef struct { uint32_t next; uint16_t id[IN_NODE]; } Node;       // the ids end at a 0

static uint64_t gen;                            // odd: being changed, or incomplete
static uint64_t *top[1 << (TOP - LEAF)];        // leaves: LEAF_N entries each
static Slot slots[SLOTS];                       // from 1 on, below CHAIN
static Node *nodes[1024];                       // blocks of 1024; node 0 is not used
static uint32_t nnodes = 1, free_node;
static uint16_t free_slot[SLOTS];
static int nfree, nslots = 1, missing;

#define GET(x) __atomic_load_n(&(x), __ATOMIC_RELAXED)
#define SET(x, v) __atomic_store_n(&(x), v, __ATOMIC_RELAXED)

uint64_t pm_gen(void) { return __atomic_load_n(&gen, __ATOMIC_ACQUIRE); }

void pm_begin(void) {
    SET(gen, gen + (gen & 1 ? 2 : 1));
    __atomic_thread_fence(__ATOMIC_SEQ_CST);    // before any change; and pm_remove sees who was given a pool before
}

void pm_end(void) { __atomic_store_n(&gen, gen + (missing ? 2 : 1), __ATOMIC_RELEASE); }

static Node *node(uint32_t i) { return &__atomic_load_n(&nodes[i / 1024], __ATOMIC_ACQUIRE)[i % 1024]; }

static uint32_t node_new(void) {
    uint32_t i = free_node;
    if (i) { free_node = node(i)->next; return i; }
    i = nnodes++;
    if (i / 1024 >= 1024) rt_fatal("vk: too many memory pools");
    if (!nodes[i / 1024]) {
        Node *b = calloc(1024, sizeof *b);
        if (!b) rt_fatal("vk: out of memory for the map of the pools");
        __atomic_store_n(&nodes[i / 1024], b, __ATOMIC_RELEASE);
    }
    return i;
}

// The numbers in an entry, read by the thread that changes them; takes the entry's nodes back.
static int ids_take(uint64_t e, uint16_t ids[IDS]) {
    int n = 0;
    if (e >> 48 != CHAIN) {
        for (; e; e >>= 16) ids[n++] = (uint16_t)e;
        return n;
    }
    for (uint32_t i = (uint32_t)e, next; i; i = next) {
        Node *k = node(i);
        for (int j = 0; j < IN_NODE && k->id[j]; j++) ids[n++] = k->id[j];
        next = k->next, SET(k->next, free_node), free_node = i;
    }
    return n;
}

static uint64_t ids_put(const uint16_t *ids, int n) {
    uint64_t e = 0;
    if (n <= 4) {
        while (n--) e = e << 16 | ids[n];
        return e;
    }
    uint32_t next = 0;
    for (int from = (n - 1) / IN_NODE * IN_NODE; from >= 0; from -= IN_NODE) {      // the last node first
        uint32_t i = node_new();
        Node *k = node(i);
        for (int j = 0; j < IN_NODE; j++) SET(k->id[j], from + j < n ? ids[from + j] : 0);
        SET(k->next, next), next = i;
    }
    return (uint64_t)CHAIN << 48 | next;
}

static uint64_t *entry(uint64_t region) {
    uint64_t **t = &top[region >> (LEAF - REGION)];
    if (!*t) {
        uint64_t *leaf = calloc(LEAF_N, sizeof *leaf);
        if (!leaf) rt_fatal("vk: out of memory for the map of the pools");
        __atomic_store_n(t, leaf, __ATOMIC_RELEASE);
    }
    return &(*t)[region & (LEAF_N - 1)];
}

static int full(uint64_t e) {
    int n = 0;
    if (e >> 48 == CHAIN) for (uint32_t i = (uint32_t)e; i; i = node(i)->next) n += IN_NODE;
    return n + IN_NODE > IDS;
}

int pm_add(const PmPool *p) {
    int no = p->hi <= p->lo || p->hi >> TOP || (!nfree && nslots == CHAIN);
    for (uint64_t r = p->lo >> REGION; !no && r <= (p->hi - 1) >> REGION; r++) no = full(*entry(r));
    if (no) { missing++; return 0; }
    int number = nfree ? free_slot[--nfree] : nslots++;
    Slot *s = &slots[number];
    SET(s->lo, p->lo), SET(s->hi, p->hi), SET(s->base, p->base), SET(s->end, p->end);
    SET(s->buffer, p->buffer), SET(s->alloc, p->alloc), SET(s->pool, p->pool);
    SET(s->cls, (uint16_t)p->cls), SET(s->ask, (uint8_t)p->ask), SET(s->used, 0);
    for (uint64_t r = p->lo >> REGION; r <= (p->hi - 1) >> REGION; r++) {
        uint64_t *e = entry(r);
        uint16_t ids[IDS];
        int n = ids_take(*e, ids), at = n;
        while (at && slots[ids[at - 1]].lo > p->lo) ids[at] = ids[at - 1], at--;
        ids[at] = (uint16_t)number;
        SET(*e, ids_put(ids, n + 1));
    }
    return number;
}

int pm_remove(int number) {
    if (!number) { missing--; return 1; }
    Slot *s = &slots[number];
    for (uint64_t r = s->lo >> REGION; r <= (s->hi - 1) >> REGION; r++) {
        uint64_t *e = entry(r);
        uint16_t ids[IDS];
        int n = ids_take(*e, ids), k = 0;
        for (int i = 0; i < n; i++) if (ids[i] != number) ids[k++] = ids[i];
        SET(*e, ids_put(ids, k));
    }
    free_slot[nfree++] = (uint16_t)number;
    return GET(s->used);
}

void pm_ask(int number) { if (number) SET(slots[number].ask, 1); }

static inline Slot *holds(uint16_t id, uint64_t addr, uint64_t end, Slot *before) {
    Slot *s = &slots[id];
    return addr >= GET(s->lo) && end <= GET(s->hi) ? s : before;
}

int pm_find(uint64_t addr, uint64_t size, VkMemSpan *out) {
    uint64_t g = pm_gen(), end = addr + size;
    // An empty range may belong to a pool that ends there, which this place need not know
    if (g & 1 || end <= addr || addr >> TOP) return 0;
    const uint64_t *leaf = __atomic_load_n(&top[addr >> LEAF], __ATOMIC_ACQUIRE);
    if (!leaf) return 0;
    uint64_t e = GET(leaf[addr >> REGION & (LEAF_N - 1)]);
    Slot *s = NULL;
    if (__builtin_expect(e >> 48 != CHAIN, 1)) {
        for (; e; e >>= 16) s = holds((uint16_t)e, addr, end, s);
    } else {
        // A chain that is changed meanwhile may lead anywhere, even in a circle
        int most = IDS / IN_NODE + 1;
        for (uint32_t i = (uint32_t)e; i && most--;) {
            const Node *k = node(i);
            for (int j = 0; j < IN_NODE; j++) {
                uint16_t id = GET(k->id[j]);
                if (!id) break;
                s = holds(id, addr, end, s);
            }
            i = GET(k->next);
        }
    }
    if (!s || GET(s->ask)) return 0;
    uint64_t base = GET(s->base);
    out->buffer = GET(s->buffer);
    out->offset = addr - base;
    out->avail = GET(s->end) - addr;
    out->alloc = GET(s->alloc);
    out->alloc_offset = out->alloc ? addr - base : 0;
    out->cls = GET(s->cls);
    out->pool = GET(s->pool);
    if (__builtin_expect(!GET(s->used), 0)) {   // said before the look at gen, so either pm_remove sees it or this sees gen
        SET(s->used, 1);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
    }
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return GET(gen) == g;
}

void pm_reset(void) {
    pm_begin();
    for (int i = 0; i < (int)(sizeof top / sizeof *top); i++) if (top[i]) memset(top[i], 0, LEAF_N * sizeof *top[i]);
    // Nodes and slots start over; what they hold is still readable
    nslots = 1, nfree = missing = 0, nnodes = 1, free_node = 0;
    pm_end();
}
