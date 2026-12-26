// Runs runtime/vk_pools.c with vk_poolmem.c, vk_poolmap.c and an imitated driver. One thread makes pools, gives them up at
// once or by way of a replay, and maps virtual ones; others look addresses up all the while. A table with one entry a page
// says what each lookup has to give. A pool's memory must stay until what the GPU was given with it is over, and the game
// must not get memory back that the GPU still uses.
// clang <a runtime file's flags> tests/pools_test.c runtime/vk_pools.c runtime/vk_poolmem.c runtime/vk_poolmap.c <platform>
#include "vk_pools.h"
#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_bury.h"
#include "vk_poolmap.h"
#include "vk_upload.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) ((void)((c) || (wrong(__LINE__, #c), 0)))
#define GET(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define SET(x, v) __atomic_store_n(&(x), v, __ATOMIC_RELEASE)
static void wrong(int line, const char *what) { printf("line %d: %s\n", line, what); fflush(stdout); _Exit(1); }
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
void rt_log(const char *f, ...) { (void)f; }
static int zeros = 1, checks;
int cfg_bool(const char *k) { CHECK(!strcmp(k, "TOTK_FIX_ZERO")); return zeros; }
int rt_knob(const char *k, const char *d) { CHECK(!strcmp(k, "RESOLVE_CHECK") && !strcmp(d, "0")); return checks; }
static uint32_t rnd(void) { static _Thread_local uint32_t s = 5; s = s * 1664525 + 1013904223; return s >> 8; }

// ---- the driver. A buffer's handle is an object that remembers what it was made of.
enum { KEEP = 0x600d600d, DEAD = 0xdeaddead };
typedef struct { uint32_t live; uint64_t size, pages; VmaAllocation video; } Buf;
typedef struct { uint32_t live; uint64_t at, size; } Mem;
static VkCtx ctx;
static int no_ctx;
VkCtx *vk_ctx(void) { return no_ctx ? NULL : &ctx; }
static int buffers, memories, allocations, asked, refuse_import, refuse_create, refuse_video, refuse_bind, types_now = 6, needs_more;
VkResult vkCreateBuffer(VkDevice d, const VkBufferCreateInfo *i, const VkAllocationCallbacks *a, VkBuffer *b) {
    (void)d, (void)a;
    CHECK(i->size && i->usage & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    if (refuse_create) return VK_ERROR_OUT_OF_HOST_MEMORY;
    Buf *n = malloc(sizeof *n);
    *n = (Buf){KEEP, i->size, 0, NULL}, *b = (VkBuffer)n;
    __atomic_add_fetch(&buffers, 1, __ATOMIC_RELAXED);
    return VK_SUCCESS;
}
void vkDestroyBuffer(VkDevice d, VkBuffer b, const VkAllocationCallbacks *a) { (void)d, (void)a; Buf *n = (Buf *)b; CHECK(n->live == KEEP); n->live = DEAD, __atomic_sub_fetch(&buffers, 1, __ATOMIC_RELAXED); }
void vkGetBufferMemoryRequirements(VkDevice d, VkBuffer b, VkMemoryRequirements *r) { (void)d; *r = (VkMemoryRequirements){((Buf *)b)->size + (uint64_t)needs_more, 256, 0xf}; }
static VkResult VKAPI_PTR ask(VkDevice d, VkExternalMemoryHandleTypeFlagBits t, const void *p, VkMemoryHostPointerPropertiesEXT *o) {
    (void)d, (void)t;
    CHECK((uintptr_t)p % 4096 == 0);
    asked++, o->memoryTypeBits = (uint32_t)types_now;
    return VK_SUCCESS;
}
PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice d, const char *n) { (void)d; CHECK(!strcmp(n, "vkGetMemoryHostPointerPropertiesEXT")); return (PFN_vkVoidFunction)ask; }
VkResult vkAllocateMemory(VkDevice d, const VkMemoryAllocateInfo *i, const VkAllocationCallbacks *a, VkDeviceMemory *m) {
    (void)d, (void)a;
    const VkImportMemoryHostPointerInfoEXT *p = i->pNext;
    CHECK((uintptr_t)p->pHostPointer % 65536 == 0 && i->allocationSize % 65536 == 0);

    if (refuse_import || !(types_now >> i->memoryTypeIndex & 1)) return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    CHECK(i->memoryTypeIndex == (types_now & 4 ? 2u : 1u));             // coherent, if there is one
    Mem *n = malloc(sizeof *n);
    *n = (Mem){KEEP, (uintptr_t)p->pHostPointer, i->allocationSize}, *m = (VkDeviceMemory)n;
    __atomic_add_fetch(&memories, 1, __ATOMIC_RELAXED);
    return VK_SUCCESS;
}
void vkFreeMemory(VkDevice d, VkDeviceMemory m, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK(((Mem *)m)->live == KEEP); ((Mem *)m)->live = DEAD, __atomic_sub_fetch(&memories, 1, __ATOMIC_RELAXED); }
VkResult vkBindBufferMemory(VkDevice d, VkBuffer b, VkDeviceMemory m, VkDeviceSize o) { (void)d; CHECK(!o); if (refuse_bind) return VK_ERROR_UNKNOWN; ((Buf *)b)->pages = ((Mem *)m)->at; return VK_SUCCESS; }
void vkGetDeviceImageMemoryRequirements(VkDevice d, const VkDeviceImageMemoryRequirements *i, VkMemoryRequirements2 *r) { (void)d, (void)i; r->memoryRequirements = (VkMemoryRequirements){262144, 1024, 0x9}; }
VkResult vmaAllocateMemory(VmaAllocator v, const VkMemoryRequirements *r, const VmaAllocationCreateInfo *i, VmaAllocation *a, VmaAllocationInfo *o) {
    (void)v, (void)o;
    CHECK(r->memoryTypeBits == 9 && r->alignment == 65536 && r->size % 65536 == 0 && i->flags & VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT);
    if (refuse_video) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    Mem *n = malloc(sizeof *n);
    *n = (Mem){KEEP, 0, r->size}, *a = (VmaAllocation)n, __atomic_add_fetch(&allocations, 1, __ATOMIC_RELAXED);
    return VK_SUCCESS;
}
VkResult vmaBindBufferMemory(VmaAllocator v, VmaAllocation a, VkBuffer b) { (void)v; if (refuse_bind) return VK_ERROR_UNKNOWN; ((Buf *)b)->video = a; return VK_SUCCESS; }
void vmaFreeMemory(VmaAllocator v, VmaAllocation a) { (void)v; CHECK(((Mem *)a)->live == KEEP); ((Mem *)a)->live = DEAD, __atomic_sub_fetch(&allocations, 1, __ATOMIC_RELAXED); }
static int filled;
VkCommandBuffer vk_upload_begin(void) { return NULL; }
void vk_upload_end(void) {}
uint64_t upload_newest(void) { return 9; }
void rc_vkCmdFillBuffer(VkCommandBuffer cb, VkBuffer b, VkDeviceSize o, VkDeviceSize n, uint32_t v) { (void)cb; CHECK(((Buf *)b)->video && !o && n == VK_WHOLE_SIZE && !v); filled++; }
void rc_vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) { (void)cb, (void)d; }

// ---- what the module calls, in one string of letters
static char did[256];
static int ndid;
static void does(char c) { if (ndid < 255) did[ndid++] = c, did[ndid] = 0; }
static int happened(const char *what) { int same = !strcmp(did, what); if (!same) printf("%s, not %s\n", did, what); did[ndid = 0] = 0; return same; }
static uint64_t issued = 10, done = 10, waited;
uint64_t vk_sync_issued(void) { return GET(issued); }
uint64_t vk_sync_fence_done(void) { return GET(done); }
int vk_sync_fence_wait(uint64_t v, uint64_t ns) { (void)ns; CHECK(v <= issued); waited = v, does('w'); return 1; }
void vk_queue_marker_wait(void) { does('M'); }
uint64_t vk_upload_flush(int w) { CHECK(!w); does('u'); return 0; }
void vk_wait_note(int w, uint64_t ns) { (void)ns; CHECK(w == VKW_FINI); }
void vk_mem_collect(void) { does('c'); }
void mem_thaw(uint64_t a, uint64_t n) { CHECK(a && n); does('t'); }
void mem_heap_commit(uint64_t a, uint64_t n) { CHECK(a % 65536 == 0 && n % 65536 == 0); does('h'); }
void vk_texture_range_gone(uint64_t lo, uint64_t n, VmaAllocation a) { (void)lo, (void)n; if (a) CHECK(((Mem *)a)->live == KEEP); does('i'); }
uint64_t bury_value(void) { return issued + 1; }
static struct { uint64_t v; void (*fn)(void *); void *arg; } later[4096];
static int nlater;
void vk_completion_add_free(uint64_t v, void (*fn)(void *), void *arg) { CHECK(nlater < 4096); later[nlater].v = v, later[nlater].fn = fn, later[nlater++].arg = arg; does('l'); }
static void over(uint64_t v) {
    done = v;
    if (issued < v) issued = v;
    int left = 0;
    for (int i = 0; i < nlater; i++) if (later[i].v <= v) later[i].fn(later[i].arg); else later[left++] = later[i];
    nlater = left;
}
VkBindEpoch vk_bind_epoch;
static int refuse_shadow, shadow_touches, shadow_now;
static uint64_t shadow_last;
int shadow_make(VkCtx *c, ShadowPool *p, uint64_t lo, uint64_t hi, VkBufferUsageFlags u) {
    (void)c;
    if (refuse_shadow) return 0;
    VkBufferCreateInfo b = {.size = hi - lo, .usage = u};
    p->m.lo = lo & ~4095ull, p->m.hi = (hi + 4095) & ~4095ull, p->m.shadow = (void *)p;
    return vkCreateBuffer(NULL, &b, NULL, &p->buffer) == VK_SUCCESS;
}
void shadow_touch_first(ShadowPool *p) { (void)p; shadow_touches++; }
uint64_t shadow_leave(ShadowPool *p, int *t) { CHECK(p->buffer); *t = shadow_now; does('s'); return shadow_last; }
void shadow_free(VkCtx *c, ShadowPool *p) { (void)c; vkDestroyBuffer(NULL, p->buffer, NULL); p->buffer = VK_NULL_HANDLE; }
void mirror_offer(Mirror *m, uint64_t lo, uint64_t hi, VkBuffer g, ShadowPool *s) { *m = (Mirror){.lo = lo, .hi = hi, .guest = g, .shadow = s}; }
void mirror_leave(Mirror *m) { CHECK(m->guest); does('m'); }
void mirror_no_wait(Mirror *m) { (void)m; does('n'); }
void mirror_free(VkCtx *c, Mirror *m) { (void)c, *m = (Mirror){0}; }
uint64_t mirror_gen(void) { return 1000; }

// ---- small cases
static pool_t pool(uint64_t at, uint64_t size, uint32_t flags) { return (pool_t){.mem = (uint8_t *)(uintptr_t)at, .size = size, .flags = flags}; }
enum { SEEN = NVN_MEMORY_POOL_FLAGS_CPU_CACHED | NVN_MEMORY_POOL_FLAGS_GPU_CACHED, PHYS = NVN_MEMORY_POOL_FLAGS_PHYSICAL | NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS | NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS,
       VIRT = NVN_MEMORY_POOL_FLAGS_VIRTUAL | NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS | NVN_MEMORY_POOL_FLAGS_GPU_CACHED };
#define G (1ull << 32)
static nvn_mapping_t map(uint64_t at, pool_t *p, uint64_t off, uint64_t size) { return (nvn_mapping_t){.physical_pool = (void *)p, .physical_offset = (int64_t)off, .virtual_offset = (int64_t)at, .size = size}; }

static void small(void) {
    VkMemSpan s;
    // No device; pools the GPU has no part in; empty ones
    pool_t a = pool(G + 0x1000, 0x5000, SEEN), b = pool(G + 0x1000, 0, SEEN), c = pool(G, 0x9000, NVN_MEMORY_POOL_FLAGS_GPU_NO_ACCESS);
    no_ctx = 1, CHECK(!vk_pool_init(&a)), no_ctx = 0;
    CHECK(vk_pool_init(&b) && vk_pool_init(&c) && !vk_mem_resolve(G + 0x1000, 1, &s) && !buffers && happened(""));
    // Imported: the pages around it, asked for the memory types once
    CHECK(vk_pool_init(&a) && happened("th") && asked == 1);
    CHECK(vk_mem_resolve(G + 0x1010, 0x4ff0, &s) && s.offset == 0x1010 && s.avail == 0x10000 - 0x1010 && !s.alloc && s.cls == VK_MCLS_HOST_CACHED && s.pool);
    CHECK(((Buf *)s.buffer)->pages == G && !vk_mem_resolve(G + 0x1010, 0x5000, &s) && !s.buffer && !vk_mem_resolve(G + 0xfff, 1, &s));
    CHECK(vk_mem_resolve(G + 0x1000, 1, &s) && vk_mem_span_live(&s) && vk_mem_span_inplace(&s) == 1);
    Mirror *m = &((Pool *)s.pool)->mirror;
    m->buffer = (VkBuffer)(uintptr_t)64, m->state = MIRROR_ON, s.buffer = m->buffer;
    CHECK(vk_mem_span_inplace(&s) == 2);
    uint64_t lo, size;
    uint32_t flags;
    int on, physical;
    CHECK(vk_mem_pool_info(G + 0x1001, &lo, &size, &flags, &on) && lo == G + 0x1000 && size == 0x5000 && flags == SEEN && on && !vk_mem_pool_info(G, &lo, &size, &flags, &on));
    CHECK(vk_pool_alone(m) == 1);
    b = pool(G + 0x5fff, 0x1000, NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED), vk_pool_init(&b);
    CHECK(asked == 1 && vk_pool_alone(m) == 0 && happened("th"));
    CHECK(vk_mem_resolve(G + 0x6001, 1, &s) && s.cls == VK_MCLS_HOST_UNC && vk_pool_alone(&((Pool *)s.pool)->mirror) == 0);
    // Used: the game waits for the GPU, and the memory stays until the submission being recorded is over
    vk_pool_fini(&b);
    CHECK(happened("mtiuMcl") && vk_pool_alone(m) == 1 && buffers == 2 && memories == 2);
    over(issued), CHECK(buffers == 2);
    over(issued + 1), CHECK(buffers == 1 && memories == 1);
    // Not used: no wait
    vk_pool_init(&b), happened("th"), vk_pool_fini(&b), CHECK(happened("mticl")), over(issued + 1);
    vk_pool_fini(&b), CHECK(happened(""));
    // By the replay thread: until then it can be looked up, and that is counted; no wait
    CHECK(vk_pool_fini_begin(&a, &lo, &size, &physical) && lo == G + 0x1000 && size == 0x5000 && !physical && happened("nt"));
    uint64_t late = vk_mem_dying_resolves();
    VkMemSpan quick = {0};
    CHECK(vk_mem_resolve(G + 0x1010, 4, &s) && s.offset == 0x1010 && vk_mem_dying_resolves() == late + 1);
    CHECK(s.avail == 0x10000 - 0x1010 && !s.alloc_offset && s.cls == VK_MCLS_HOST_CACHED && !pm_find(G + 0x1010, 4, &quick));
    Pool *p = s.pool;
    vk_pool_fini_queued(&a);
    CHECK(happened("mtiucl") && !vk_mem_resolve(G + 0x1010, 4, &s) && vk_pool_alone(&p->mirror) == -1 && !vk_pool_fini_begin(&a, &lo, &size, &physical));
    over(issued + 1), CHECK(!buffers && !memories);
    // The driver's answer has changed: asked again, and only once
    types_now = 2, vk_pool_init(&a), CHECK(asked == 2 && buffers == 1), vk_pool_init(&b), CHECK(asked == 2 && buffers == 2);
    // The same object again without an end in between: the old one goes the same way
    vk_mem_resolve(G + 0x1010, 4, &s), did[ndid = 0] = 0, a = pool(G + 0x20000, 0x1000, SEEN);
    CHECK(vk_pool_init(&a) && happened("mtiuMclth") && !vk_mem_resolve(G + 0x1010, 4, &s) && vk_mem_resolve(G + 0x20000, 4, &s));
    vk_pool_fini(&a), vk_pool_fini(&b), over(issued + 1), CHECK(!buffers && !memories), did[ndid = 0] = 0;
    // The driver refuses: the game goes on, and nothing is left behind
    for (int i = 0; i < 4; i++) {
        refuse_import = i == 0, refuse_create = i == 1, refuse_bind = i == 2, needs_more = i == 3;
        CHECK(vk_pool_init(&a) && !vk_mem_resolve(G + 0x20000, 4, &s) && !buffers && !memories && pools_not_imported() == i + 1);
        vk_pool_fini(&a), over(issued + 1);
    }
    refuse_import = refuse_create = refuse_bind = needs_more = 0, did[ndid = 0] = 0;

    // Shadows: only their own last reader counts
    pools_setup(1), vk_pool_init(&a), CHECK(happened("t") && !memories && buffers == 1);
    refuse_shadow = 1, vk_pool_init(&b), CHECK(happened("t") && !vk_mem_resolve(G + 0x6001, 1, &s)), vk_pool_fini(&b), CHECK(happened("ticl")), refuse_shadow = 0;
    static const struct { uint64_t last; int touched; const char *what; } ends[] = {{5, 0, "msticl"}, {12, 0, "mstiwcl"}, {5, 1, "mstiuMcl"}, {21, 0, "mstiuMcl"}};
    for (int i = 0; i < 4; i++) {
        shadow_touches = 0, CHECK(vk_mem_resolve(G + 0x20001, 1, &s) && shadow_touches == 1 && s.offset == 1 && !vk_mem_span_live(&s) && !vk_mem_span_inplace(&s));
        issued = 20, done = 10, waited = 0, shadow_last = ends[i].last, shadow_now = ends[i].touched;
        vk_pool_fini(&a);
        CHECK(happened(ends[i].what) && waited == (i == 1 ? 12 : 0));
        vk_pool_init(&a), did[ndid = 0] = 0;
    }
    vk_pool_fini(&a), over(issued + 1), pools_setup(0), did[ndid = 0] = 0;
    CHECK(!buffers);

    // Physical and virtual
    pool_t f = pool(G * 2, 0x80000, PHYS), g = pool(G * 3, 0x80000, PHYS), v = pool(G * 4, 0x100000, VIRT);
    refuse_video = 1, CHECK(!vk_pool_init(&f) && !buffers), refuse_video = 0;
    refuse_bind = 1, CHECK(!vk_pool_init(&f) && !buffers && !allocations), refuse_bind = 0;
    CHECK(vk_pool_init(&f) && filled == 1 && vk_pool_init(&g) && vk_pool_init(&v) && happened(""));
    CHECK(vk_mem_resolve(G * 2 + 0x100, 4, &s) && s.offset == 0x100 && s.alloc_offset == 0x100 && s.avail == 0x80000 - 0x100 && s.alloc && !s.pool && s.cls == VK_MCLS_DEVICE);
    CHECK(!vk_mem_resolve(G * 4, 4, &s));
    nvn_mapping_t r[3] = {map(0, &f, 0x20000, 0x30000), map(0x30000, &f, 0x50000, 0x20000), map(0x50000, &g, 0x70000, 0x10000)};
    CHECK(vk_pool_map_virtual(&v, 3, r));
    CHECK(vk_mem_resolve(G * 4 + 0x10, 0x4fff0, &s) && s.offset == 0x20010 && s.alloc_offset == 0x20010 && s.avail == 0x4fff0 && ((Buf *)s.buffer)->video == s.alloc);
    CHECK(!vk_mem_resolve(G * 4 + 0x10, 0x4fff1, &s) && vk_mem_resolve(G * 4 + 0x50000, 0x10000, &s) && s.offset == 0x70000 && s.avail == 0x10000);
    r[0] = map(0x20000, NULL, 0, 0x10000), CHECK(vk_pool_map_virtual(&v, 1, r) && vk_mem_resolve(G * 4, 4, &s) && s.avail == 0x20000 && !vk_mem_resolve(G * 4 + 0x20000, 1, &s));
    r[0] = map(0xf0000, &f, 0, 0x20000), CHECK(!vk_pool_map_virtual(&v, 1, r));           // past its end
    CHECK(pm_find(G * 2, 4, &s) && vk_pool_init(&a));       // the quick lookup is back even so
    r[0] = map(0, &a, 0, 0x10000), CHECK(!vk_pool_map_virtual(&v, 1, r) && !vk_pool_map_virtual(&f, 1, r) && !vk_pool_map_virtual(&a, 1, r));
    vk_pool_fini(&a), over(issued + 1), did[ndid = 0] = 0;
    VkMemStats st;
    vk_mem_stats(&st), CHECK(st.physical_pools == 2 && st.virtual_pools == 1 && !st.imported_pools && st.upload_batches == 9 && st.import_failures == 5);
    // f was used through v; so is its memory waited for. Its pages are empty, those of g are not
    vk_pool_fini(&f), CHECK(happened("iuMcl") && !vk_mem_resolve(G * 4, 1, &s) && vk_mem_resolve(G * 4 + 0x50000, 1, &s) && allocations == 2);
    CHECK(vk_pool_fini_begin(&g, &lo, &size, &physical) && physical && happened(""));
    late = vk_mem_dying_resolves(), CHECK(vk_mem_resolve(G * 4 + 0x50000, 1, &s) && vk_mem_dying_resolves() == late + 1);
    vk_pool_fini(&v), CHECK(happened("icl"));
    vk_pool_fini_queued(&g), CHECK(happened("iucl")), over(issued + 1), CHECK(!allocations);
    // Used through a virtual pool only
    r[0] = map(0, &f, 0, 0x10000), CHECK(vk_pool_init(&f) && vk_pool_init(&v) && vk_pool_map_virtual(&v, 1, r) && vk_mem_resolve(G * 4, 1, &s));
    vk_pool_fini(&f), CHECK(happened("iuMcl")), vk_pool_fini(&v), over(issued + 1);
    // One that has no whole number of pages: nothing is behind the rest
    v = pool(G * 4, 0x18000, VIRT), CHECK(vk_pool_init(&v) && !vk_mem_resolve(G * 4 + 0x10000, 1, &s)), vk_pool_fini(&v), over(issued + 1);
    // Shadows of pools on their way out are still brought up to date
    pools_setup(1), vk_pool_init(&a), CHECK(vk_pool_fini_begin(&a, &lo, &size, &physical)), shadow_touches = 0;
    CHECK(vk_mem_resolve(G + 0x20001, 1, &s) && shadow_touches == 1), vk_pool_fini_queued(&a), over(issued + 1), pools_setup(0);
    // Over in another order than given up
    vk_pool_init(&a), vk_pool_init(&b), vk_pool_init(&f), vk_pool_fini(&a), vk_pool_fini(&b), vk_pool_fini(&f);
    CHECK(nlater == 3);
    later[2].fn(later[2].arg), later[1].fn(later[1].arg), later[0].fn(later[0].arg), nlater = 0;
    CHECK(!buffers && !memories && !allocations);
    pools_shutdown(&ctx);
    vk_pool_init(&a), vk_pool_init(&b), vk_mem_resolve(G + 0x20000, 1, &s), vk_pool_fini(&b), did[ndid = 0] = 0;
    pools_shutdown(&ctx);                       // whether over or not
    nlater = 0;
    CHECK(!buffers && !memories && !allocations);
    checks = 0;
}

// ---- many, and lookups from other threads
enum { SPOTS = 48, V_PAGES = 64, P_PAGES = 32 };
static pool_t cpu_pool[SPOTS], phys[6], virt[3];
static uint32_t cpu_is[SPOTS];                  // 0: none. Even while it changes
static uint32_t stamp;                          // odd while something changes
static struct { int phys; uint64_t off; } vis[3][V_PAGES];
static int stop;
static uint64_t looked, found;

// What a lookup has to give, by the table
static int right(uint64_t addr, uint64_t size, int ok, const VkMemSpan *s) {
    uint64_t space = addr / G;
    if (space == 1) {
        uint64_t k = (addr - G) >> 20, at = (addr - G) & 0xfffff;
        const pool_t *p = &cpu_pool[k];
        uint64_t off = at - ((uintptr_t)p->mem & 0xfffff);
        int is = cpu_is[k] && at >= ((uintptr_t)p->mem & 0xfffff) && off + size <= p->size;
        return ok == is && (!is || (s->offset == (addr & 0xffff) + (addr & 0xf0000) - ((uintptr_t)p->mem & 0xf0000) && s->pool && ((Pool *)s->pool)->key == p));
    }
    int v = (int)space - 4;
    uint64_t page = addr % G >> 16, end = page + 1;
    if (page >= V_PAGES || vis[v][page].phys < 0) return !ok;
    while (end < V_PAGES && vis[v][end].phys == vis[v][page].phys && vis[v][end].off == vis[v][end - 1].off + 65536) end++;
    uint64_t avail = (end << 16) - addr % G;
    return ok == (avail >= size) && (!ok || (s->avail == avail && s->offset == vis[v][page].off + addr % 65536 && s->alloc_offset == s->offset && s->alloc));
}
static void look(int alone) {
    uint64_t addr = rnd() % 2 ? G + (rnd() % SPOTS << 20) + rnd() % 0x60000 : G * (4 + rnd() % 3) + rnd() % (V_PAGES * 65536 + 5000), size = 1 + rnd() % 3 * (rnd() % 0x20000);
    uint32_t before = GET(stamp);
    VkMemSpan s;
    int ok = vk_mem_resolve(addr, size, &s), is = right(addr, size, ok, &s);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (alone || (!(before & 1) && GET(stamp) == before)) { CHECK(is); __atomic_add_fetch(&looked, 1, __ATOMIC_RELAXED), __atomic_add_fetch(&found, (uint64_t)ok, __ATOMIC_RELAXED); }
}
static void looker(void *arg) { (void)arg; while (!GET(stop)) look(0); }

static void many(void) {
    for (int i = 0; i < 6; i++) phys[i] = pool(G * 10 + ((uint64_t)i << 24), P_PAGES * 65536, PHYS), vk_pool_init(&phys[i]);
    for (int i = 0; i < 3; i++) { virt[i] = pool(G * (4 + (uint64_t)i), V_PAGES * 65536, VIRT), vk_pool_init(&virt[i]); for (int k = 0; k < V_PAGES; k++) vis[i][k].phys = -1; }
    PlatThread *t[4];
    for (int i = 0; i < 4; i++) t[i] = plat_thread_new(looker, NULL, "looker");
    int made = 0;
    uint64_t t0 = plat_now_ms();
    for (int step = 0; plat_now_ms() - t0 < 2500; step++) {
        SET(stamp, stamp + 1);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        int k = (int)(rnd() % SPOTS);
        if (rnd() % 3) {
            if (cpu_is[k]) {
                uint64_t lo, size;
                int ph;
                cpu_is[k] = 0;
                if (rnd() % 2) CHECK(vk_pool_fini_begin(&cpu_pool[k], &lo, &size, &ph)), vk_pool_fini_queued(&cpu_pool[k]); else vk_pool_fini(&cpu_pool[k]);
            } else {
                cpu_pool[k] = pool(G + ((uint64_t)k << 20) + rnd() % 40 * 4096, 1 + rnd() % 0x40000, SEEN);
                CHECK(vk_pool_init(&cpu_pool[k])), cpu_is[k] = 1, made++;
            }
        } else if (rnd() % 8 == 0) {            // a physical pool goes, and another one comes
            int p = (int)(rnd() % 6);
            vk_pool_fini(&phys[p]);
            for (int i = 0; i < 3; i++) for (int j = 0; j < V_PAGES; j++) if (vis[i][j].phys == p) vis[i][j].phys = -1;
            CHECK(vk_pool_init(&phys[p]));
        } else {
            nvn_mapping_t r[8];
            int v = (int)(rnd() % 3), n = 1 + (int)(rnd() % 8);
            uint32_t next = rnd() % V_PAGES, off = rnd() % P_PAGES, p = rnd() % 6;
            for (int i = 0; i < n; i++) {
                if (rnd() % 3 == 0) next = rnd() % V_PAGES, off = rnd() % P_PAGES, p = rnd() % 6;
                uint32_t pages = 1 + rnd() % 6;
                if (next + pages > V_PAGES || off + pages > P_PAGES) next = off = 0;
                int none = rnd() % 5 == 0;
                r[i] = map(next * 65536ull, none ? NULL : &phys[p], off * 65536ull, pages * 65536ull);
                for (uint32_t j = 0; j < pages; j++) vis[v][next + j].phys = none ? -1 : (int)p, vis[v][next + j].off = (off + j) * 65536ull;
                next += pages, off += pages;
            }
            CHECK(vk_pool_map_virtual(&virt[v], n, r));
        }
        SET(stamp, stamp + 1);
        issued++;
        if (step % 8 == 0) over(issued - rnd() % 3);
        for (int i = 0; i < 4; i++) look(1);
        did[ndid = 0] = 0;
    }
    SET(stop, 1);
    for (int i = 0; i < 4; i++) plat_thread_join(t[i]);
    printf("%d pools made, %llu lookups checked, %llu of them with an answer\n", made, (unsigned long long)looked, (unsigned long long)found);
    CHECK(made > 200 && found > 10000 && found < looked);
    pools_shutdown(&ctx), nlater = 0;
    CHECK(!buffers && !memories && !allocations);
}

int main(void) {
    ctx.min_imported_host_alignment = 65536;
    ctx.mem_props.memoryTypeCount = 4;
    ctx.mem_props.memoryTypes[2].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    ctx.mem_props.memoryTypes[1].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    small();
    many();
    puts("ok");
    return 0;
}
