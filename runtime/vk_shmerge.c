#include "vk_shmerge.h"
#include <stdlib.h>
#include <string.h>
#include "host.h"

enum { SIZE = 4096, WORDS = SIZE / 4, SETS = WORDS / 64, BUCKETS = 4096, RANGE_BUCKETS = 512, AT_ONCE = 64 };

// Words of a page that a submission will copy into the shadow. Until it has, the shadow holds an older word than was
// agreed on, which must not be taken for one the GPU wrote.
typedef struct Late {
    struct Late *next_of_page, *next;       // next: in the order of the submissions
    struct Page *page;
    uint64_t value;
    uint64_t words[SETS];
} Late;

typedef struct Page {
    struct Page *next;
    uint64_t at;
    uint32_t id;            // the pool's; 0: it is gone, and only late copies are left
    int refs;               // ranges below
    Late *late;
    // The bytes agreed on. Pages the GPU does not write do without: NULL while a late copy is all there is. Should the GPU
    // begin to write it meanwhile, `from` has the bytes, whole, where the caller keeps them for the copy.
    uint8_t *agreed;
    const uint8_t *from;
} Page;

// What the GPU writes, each range once, however often it is begun.
typedef struct Range {
    struct Range *next, **link, *all_next, **all_link;
    uint64_t lo, hi;
    uint32_t id;            // 0: no shadow, or a pool that is gone
    int begun;
} Range;

static Page *pages[BUCKETS], *free_pages;
static uint8_t *free_bytes;     // SIZE each; the first of them point on
static Range *ranges[RANGE_BUCKETS], *all_ranges;
static int nranges;
static Late *first_late, **last_late = &first_late, *free_lates;

static void *block(size_t size) {
    void *p = malloc(size * AT_ONCE);
    if (!p) rt_fatal("vk: out of memory for the shadow's merge");
    return p;
}

static Page **page_bucket(uint32_t id, uint64_t at) { return &pages[((at >> 12) * 0x9e3779b97f4a7c15ull + id * 0x85ebca6bull) >> 32 & (BUCKETS - 1)]; }

static Page *page_find(uint32_t id, uint64_t at) {
    Page *p = *page_bucket(id, at);
    while (p && (p->at != at || p->id != id)) p = p->next;
    return p;
}

static Page *page_new(uint32_t id, uint64_t at) {
    if (!free_pages) {
        Page *b = block(sizeof *b);
        for (int i = 0; i < AT_ONCE; i++) b[i].next = free_pages, free_pages = &b[i];
    }
    Page *p = free_pages, **bucket = page_bucket(id, at);
    free_pages = p->next;
    *p = (Page){.next = *bucket, .at = at, .id = id};
    return *bucket = p;
}

static void agree(Page *p, const uint8_t *bytes) {
    if (!free_bytes) {
        // On pages of their own, like those they are copied from: at other distances the copy can be several times slower
        uint8_t *b = block(SIZE + SIZE / AT_ONCE);
        b += -(uintptr_t)b & (SIZE - 1);
        for (int i = 0; i < AT_ONCE; i++, b += SIZE) memcpy(b, &free_bytes, sizeof free_bytes), free_bytes = b;
    }
    p->agreed = free_bytes;
    memcpy(&free_bytes, p->agreed, sizeof free_bytes);
    memcpy(p->agreed, bytes, SIZE);
}

static void page_unhash(Page *p) {
    Page **at = page_bucket(p->id, p->at);
    while (*at != p) at = &(*at)->next;
    *at = p->next;
}

static void page_free(Page *p) {
    if (p->agreed) memcpy(p->agreed, &free_bytes, sizeof free_bytes), free_bytes = p->agreed;
    p->next = free_pages, free_pages = p;
}

static void page_unused(Page *p) {
    if (p->refs || p->late) return;
    if (p->id) page_unhash(p);
    page_free(p);
}

static void late_add(Page *p, uint64_t value, const uint64_t words[SETS]) {
    Late *l = p->late;
    if (l && l->value == value) {
        for (int i = 0; i < SETS; i++) l->words[i] |= words[i];
        return;
    }
    if (!free_lates) {
        Late *b = block(sizeof *b);
        for (int i = 0; i < AT_ONCE; i++) b[i].next = free_lates, free_lates = &b[i];
    }
    l = free_lates, free_lates = l->next;
    l->value = value, l->page = p, l->next = NULL;
    memcpy(l->words, words, sizeof l->words);
    l->next_of_page = p->late, p->late = l;     // the newest first
    *last_late = l, last_late = &l->next;
}

void sm_over(uint64_t done) {
    while (first_late && first_late->value <= done) {
        Late *l = first_late, **at = &l->page->late;
        first_late = l->next;
        if (!first_late) last_late = &first_late;
        while (*at != l) at = &(*at)->next_of_page;
        *at = l->next_of_page;
        page_unused(l->page);
        l->next = free_lates, free_lates = l;
    }
}

// Which words of two pages differ. 0: none.
static int differ(const uint8_t *a, const uint8_t *b, uint64_t words[SETS]) {
    int any = 0;
    for (int i = 0; i < SETS; i++, a += 256, b += 256) {
        uint64_t m = 0;
        for (int k = 0; k < 256; k += 64) {
            if (!memcmp(a + k, b + k, 64)) continue;
            for (int w = 0; w < 64; w += 4) {
                uint32_t x, y;
                memcpy(&x, a + k + w, 4), memcpy(&y, b + k + w, 4);
                m |= (uint64_t)(x != y) << ((k + w) / 4);
            }
        }
        words[i] = m, any |= m != 0;
    }
    return any;
}

// The next run of set words from *from on, as bytes of the page.
static int next_run(const uint64_t words[SETS], int *from, int *to) {
    int i = *to / 4;
    while (i < WORDS && !(words[i / 64] >> (i % 64))) i = (i / 64 + 1) * 64;
    if (i >= WORDS) return 0;
    i += __builtin_ctzll(words[i / 64] >> (i % 64));
    *from = i * 4;
    while (i < WORDS && words[i / 64] >> (i % 64) & 1) i++;
    *to = i * 4;
    return 1;
}

uint32_t sm_pool_id(void) {
    static uint32_t last;
    if (!++last) last = 1;
    return last;
}

void sm_pool_gone(uint32_t id) {
    for (Range *r = all_ranges; r; r = r->all_next)
        if (r->id == id) r->id = 0;
    for (int i = 0; i < BUCKETS; i++)
        for (Page **at = &pages[i]; *at;) {
            Page *p = *at;
            if (p->id != id) { at = &p->next; continue; }
            *at = p->next;
            p->id = 0, p->refs = 0;
            page_unused(p);
        }
}

static Range **range_bucket(uint64_t lo, uint64_t hi) { return &ranges[(lo * 0x9e3779b97f4a7c15ull + hi) >> 40 & (RANGE_BUCKETS - 1)]; }

static int inside(const SmPool *p, uint64_t lo, uint64_t hi) { return p && p->shadow && lo >= p->lo && hi <= p->hi; }

void sm_begin(const SmPool *p, uint64_t lo, uint64_t hi) {
    if (hi <= lo) return;
    uint32_t id = inside(p, lo, hi) ? p->id : 0;
    Range **bucket = range_bucket(lo, hi), *r = *bucket;
    while (r && (r->lo != lo || r->hi != hi)) r = r->next;
    if (r && r->id == id) { r->begun++; return; }   // the newest of this range is the first found
    r = malloc(sizeof *r);
    if (!r) rt_fatal("vk: out of memory for the shadow's merge");
    *r = (Range){.next = *bucket, .link = bucket, .all_next = all_ranges, .all_link = &all_ranges, .lo = lo, .hi = hi, .id = id, .begun = 1};
    if (r->next) r->next->link = &r->next;
    if (r->all_next) r->all_next->all_link = &r->all_next;
    *bucket = all_ranges = r, nranges++;
    if (!id) return;
    for (uint64_t at = lo & ~(uint64_t)(SIZE - 1); at < hi; at += SIZE) {
        Page *page = page_find(id, at);
        if (!page) page = page_new(id, at);
        if (!page->agreed) agree(page, page->late ? page->from : p->shadow + (at - p->lo));
        page->refs++;
    }
}

// The bytes [from, to) of the page: what the GPU changed goes to guest memory.
static uint64_t to_guest(const SmPool *p, Page *page, int from, int to) {
    uint64_t words[SETS], n = 0;
    const uint8_t *shadow = p->shadow + (page->at - p->lo);
    if (!differ(shadow, page->agreed, words)) return 0;
    for (const Late *l = page->late; l; l = l->next_of_page)
        for (int i = 0; i < SETS; i++) words[i] &= ~l->words[i];
    for (int a, b = 0; next_run(words, &a, &b);) {
        int x = a > from ? a : from, y = b < to ? b : to;
        if (x >= y) continue;
        memcpy(page->agreed + x, shadow + x, (size_t)(y - x));
        memcpy((void *)(uintptr_t)(page->at + (uint64_t)x), page->agreed + x, (size_t)(y - x));
        n += (uint64_t)(y - x);
    }
    return n;
}

uint64_t sm_end(const SmPool *p, uint64_t lo, uint64_t hi, uint64_t done) {
    if (hi <= lo) return 0;
    sm_over(done);
    Range *r = NULL;
    for (Range *k = *range_bucket(lo, hi); k; k = k->next)
        if (k->lo == lo && k->hi == hi) r = k;      // the last found was begun first
    if (!r) return 0;
    int last = !--r->begun;
    uint64_t n = 0;
    if (r->id) {
        int ours = inside(p, lo, hi) && p->id == r->id;
        if (ours) mem_thaw(lo, hi - lo);
        for (uint64_t at = lo & ~(uint64_t)(SIZE - 1); at < hi; at += SIZE) {
            Page *page = page_find(r->id, at);
            if (ours) n += to_guest(p, page, lo > at ? (int)(lo - at) : 0, hi - at < SIZE ? (int)(hi - at) : SIZE);
            if (last) page->refs--, page_unused(page);
        }
    }
    if (last) {
        *r->link = r->next, *r->all_link = r->all_next, nranges--;
        if (r->next) r->next->link = r->link;
        if (r->all_next) r->all_next->all_link = r->all_link;
        free(r);
    }
    return n;
}

int sm_writing(uint64_t lo, uint64_t hi) {
    for (const Range *r = all_ranges; r; r = r->all_next)
        if (r->lo < hi && r->hi > lo) return 1;
    return 0;
}

int sm_writes(void) { return nranges; }

uint64_t sm_from_cpu(const SmPool *p, uint64_t lo, uint64_t hi, uint64_t value, uint64_t done, SmLate *late, void *arg) {
    uint64_t n = 0, plain = lo;     // [plain, at): pages only the CPU writes, copied together
    sm_over(done);
    for (uint64_t at = lo; at < hi; at += SIZE) {
        uint8_t *shadow = p->shadow + (at - p->lo);
        const uint8_t *guest = (const uint8_t *)(uintptr_t)at;
        Page *page = page_find(p->id, at);
        if (!page && !value) continue;
        if (at > plain && !value) memcpy(p->shadow + (plain - p->lo), (const void *)(uintptr_t)plain, at - plain), n += at - plain;
        plain = at + SIZE;
        uint64_t words[SETS];
        if (!page || !page->agreed) {       // only with a value
            if (!page) page = page_new(p->id, at);
            memset(words, 0xff, sizeof words);
            late_add(page, value, words);
            page->from = late(arg, at, guest, SIZE);
            n += SIZE;
            continue;
        }
        if (!differ(guest, page->agreed, words)) continue;
        // Guest memory is read once: the program may go on writing, and both copies must get the same word.
        for (int a, b = 0; next_run(words, &a, &b);) memcpy(page->agreed + a, guest + a, (size_t)(b - a));
        if (value) late_add(page, value, words);
        for (int a, b = 0; next_run(words, &a, &b); n += (uint64_t)(b - a)) {
            if (value) late(arg, at + (uint64_t)a, page->agreed + a, (uint64_t)(b - a));
            else memcpy(shadow + a, page->agreed + a, (size_t)(b - a));
        }
    }
    if (!value && hi > plain) memcpy(p->shadow + (plain - p->lo), (const void *)(uintptr_t)plain, hi - plain), n += hi - plain;
    return n;
}

void sm_reset(void) {
    while (all_ranges) {
        Range *r = all_ranges;
        all_ranges = r->all_next;
        free(r);
    }
    memset(ranges, 0, sizeof ranges);
    nranges = 0;
    for (int i = 0; i < BUCKETS; i++)
        while (pages[i]) {
            Page *p = pages[i];
            pages[i] = p->next;
            if (!p->late) page_free(p);
            else p->id = 0, p->refs = 0;    // lates_over frees it
        }
    sm_over(UINT64_MAX);
}
