// What the GPU changed in the mirrors, back into the game's memory (vk_wback.h).
//
// While a submission is recorded, every range the GPU writes is noted. Ahead of the part that writes it, the words are
// copied aside (wb_keep), and at the end of the submission, or of the part (TOTK_SYNC_AHEAD_PARTS), a compute shader
// compares and writes back what differs (merge). A word that both the CPU and the GPU changed takes the GPU's value.
// Ranges too large for that, or not made of whole words, are copied back as they are.
#include "vk_wback.h"

#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_ahead.h"
#include "vk_landing.h"
#include "vk_rec.h"
#include "wb_merge_spv.h"

#define ADD(x, v) __atomic_fetch_add(&(x), v, __ATOMIC_RELAXED)
#define MIB(x) ((double)(x) / 1048576.0)

typedef struct { Mirror *m; uint64_t off, size; int chunk; uint64_t at; } Write;    // the old words: at `at` in the chunk
typedef struct { VkBuffer buffer; VmaAllocation alloc; uint64_t size, used, busy; } Chunk;   // busy: until this submission is over

static PlatMutex lock = PLAT_MUTEX_INIT;        // the writes and chunks, against the other recording threads
static Write *writes;                           // [0, merged) are written back, [0, kept) copied aside, [0, sealed) next
static int nwrites, rwrites, merged, kept, sealed;
static MirrorRun *whole;                        // written back as they are
static int nwhole, rwhole;
static Chunk *chunks;
static int nchunks, rchunks, open_chunk = -1;

static struct { uint64_t whole, merged, dispatches, kept, chunks_made; uint64_t parts, masks, mask_bytes, mask_failed; } n;

static void *more(void *p, int *room, size_t size) {
    *room = *room ? *room * 2 : 64;
    p = realloc(p, (size_t)*room * size);
    if (!p) rt_fatal("vk: out of memory for the write-back");
    return p;
}

static void barrier(VkCommandBuffer cb, VkPipelineStageFlags2 after, VkAccessFlags2 written, VkPipelineStageFlags2 before, VkAccessFlags2 used) {
    VkMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = after, .srcAccessMask = written,
                          .dstStageMask = before, .dstAccessMask = used};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}
enum { ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, SHADER = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT };
#define SHADER_RW (VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT)

// ---- the shader
static struct { int tried; PFN_vkCmdPushDescriptorSetKHR push; VkDescriptorSetLayout set; VkPipelineLayout layout; VkPipeline pipe; } sh;

static void shader_free(VkCtx *c) {
    if (sh.pipe) vkDestroyPipeline(c->device, sh.pipe, NULL);
    if (sh.layout) vkDestroyPipelineLayout(c->device, sh.layout, NULL);
    if (sh.set) vkDestroyDescriptorSetLayout(c->device, sh.set, NULL);
    memset(&sh, 0, sizeof sh);
}

static int shader_ready(void) {
    if (sh.tried) return sh.pipe != VK_NULL_HANDLE;
    VkCtx *c = vk_ctx();
    VkDescriptorSetLayoutBinding b[5];
    for (uint32_t i = 0; i < 5; i++) b[i] = (VkDescriptorSetLayoutBinding){i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo si = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                          .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, .bindingCount = 5, .pBindings = b};
    VkPushConstantRange constants = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &sh.set,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &constants};
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof wb_merge_spv, .pCode = wb_merge_spv};
    VkShaderModule module = VK_NULL_HANDLE;
    sh.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    if (sh.push && vkCreateDescriptorSetLayout(c->device, &si, NULL, &sh.set) == VK_SUCCESS &&
        vkCreatePipelineLayout(c->device, &li, NULL, &sh.layout) == VK_SUCCESS && vkCreateShaderModule(c->device, &mi, NULL, &module) == VK_SUCCESS) {
        VkComputePipelineCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = sh.layout,
            .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main"}};
        if (vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &pi, NULL, &sh.pipe) != VK_SUCCESS) sh.pipe = VK_NULL_HANDLE;
    }
    if (module) vkDestroyShaderModule(c->device, module, NULL);
    int ok = sh.pipe != VK_NULL_HANDLE;
    if (!ok) shader_free(c), rt_log("mem: write-back merge off: its pipeline could not be created");
    sh.tried = 1;
    return ok;
}

static int merging(void) {      // lock
    static int wanted = -1;
    if (wanted < 0) wanted = cfg_bool("TOTK_WB_MERGE"), rt_log("mem: write-back merge %s (TOTK_WB_MERGE)", wanted ? "on" : "off");
    return wanted && shader_ready();
}

static uint64_t alignment(void) {
    uint64_t a = vk_ctx()->props.limits.minStorageBufferOffsetAlignment;
    return a < 16 ? 16 : a;
}

// What the shader does, by its push constant:
enum { MERGE, MERGE_MARK,               // from the mirror into the game's memory, what differs from `other`; and sets its mask bits
       COPY_PAST };                     // from `other` into the mirror, but for the words with a mask bit
typedef struct { uint64_t off, size, other; } Words;    // in the pool, and where they are in the other buffer
#define WINDOW_MOST (64ull << 20)       // of a pool in one dispatch
#define GROUPS_MOST 65535u

// Words of one mirror against one other buffer. w: in order of off. value: whose mask.
static int run_shader(VkCommandBuffer cb, int mode, const Mirror *m, VkBuffer other, const Words *w, int nw, uint64_t value, uint64_t until) {
    const uint64_t align = alignment();
    VkBuffer lists;
    VmaAllocation la;
    uint32_t *list = vk_staging((uint64_t)nw * (16 + align), &lists, &la);
    int dispatches = 0;
    uint64_t at = 0;                    // in the lists; each dispatch has its own, aligned
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, sh.pipe);
    for (int i = 0; i < nw;) {
        uint64_t base = w[i].off & -align, end = base, first = at;
        uint32_t total = 0, count = 0;
        for (; i < nw; i++, count++, at += 16) {
            uint64_t e = w[i].off + w[i].size > end ? w[i].off + w[i].size : end;
            uint32_t size = (uint32_t)(w[i].size / 4);
            if (count && (e - base > WINDOW_MOST || total + size > GROUPS_MOST * 64)) break;
            uint32_t *q = list + at / 4;
            q[0] = (uint32_t)((w[i].off - base) / 4), q[1] = (uint32_t)(w[i].other / 4), q[2] = size, q[3] = total;
            total += size, end = e;
        }
        VkDescriptorBufferInfo mirror = {m->buffer, base, end - base}, guest = {m->guest, base, end - base}, that = {other, 0, VK_WHOLE_SIZE},
                               ranges = {lists, first, count * 16ull}, mask = ranges;
        if (mode != MERGE) mask = (VkDescriptorBufferInfo){m->mask.buffer, value % MASKS * m->mask.slot, m->mask.slot};
        const VkDescriptorBufferInfo *bound[5] = {mode == COPY_PAST ? &that : &mirror, &that, mode == COPY_PAST ? &mirror : &guest, &ranges, &mask};
        VkWriteDescriptorSet set[5];
        for (uint32_t k = 0; k < 5; k++)
            set[k] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = k, .descriptorCount = 1,
                                            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = bound[k]};
        uint32_t constants[4] = {count, total, (uint32_t)mode, (uint32_t)(base / 4)};
        rec_push(sh.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, sh.layout, 0, 5, set);
        vkCmdPushConstants(cb, sh.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof constants, constants);
        vkCmdDispatch(cb, (total + 63) / 64, 1, 1);
        dispatches++;
        at = (at + align - 1) & -align;
    }
    vmaFlushAllocation(vk_ctx()->vma, la, 0, VK_WHOLE_SIZE);
    vk_defer_buffer_until(lists, la, until);
    return dispatches;
}

// ---- masks
// A bit a word, MASKS submissions side by side: a 32nd of the mirror's size each. A slot is emptied by the first merge of
// the submission that takes it over, in queue order behind the last copy that went by it.
int wb_masks(void) { return vk_ahead_g.lag && vk_ahead_g.msync && vk_ahead_g.mask; }
int wb_masked(const Mirror *m, uint64_t value) { return m->mask.buffer && value && m->mask.of[value % MASKS] == value; }

static void take_mask(VkCommandBuffer cb, Mirror *m, uint64_t value) {
    if (m->mask.failed || !value || wb_masked(m, value)) return;
    if (!m->mask.buffer) {
        uint64_t align = alignment(), bytes = ((m->hi - m->lo) / 4 + 31) / 32 * 4;
        m->mask.slot = (bytes + align - 1) & -align;
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = m->mask.slot * MASKS,
                                 .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &m->mask.buffer, &m->mask.alloc, NULL) != VK_SUCCESS) {
            m->mask.buffer = VK_NULL_HANDLE, m->mask.failed = 1, n.mask_failed++;       // its writers will be waited for
            return;
        }
        n.masks++, n.mask_bytes += bi.size;
    }
    vkCmdFillBuffer(cb, m->mask.buffer, value % MASKS * m->mask.slot, m->mask.slot, 0);
    m->mask.of[value % MASKS] = value;
}

void wb_copy_past(VkCommandBuffer cb, const MirrorRun *r, int nr, uint64_t value) {
    static Words *w;
    static int rw;
    while (rw < nr) w = more(w, &rw, sizeof *w);
    for (int i = 0; i < nr;) {
        // As many as go into one staging buffer, of one mirror and past one submission
        const MirrorRun *first = &r[i];
        uint64_t size = 0;
        int k = 0;
        for (; i < nr && r[i].m == first->m && r[i].past == first->past && (!k || size + r[i].size <= 32u << 20); i++, k++)
            w[k] = (Words){r[i].off, r[i].size, size}, size += r[i].size;
        VkBuffer b;
        VmaAllocation a;
        uint8_t *to = vk_staging(size, &b, &a);
        for (int j = 0; j < k; j++) memcpy(to + w[j].other, (const void *)(uintptr_t)(first->m->lo + w[j].off), w[j].size);
        vmaFlushAllocation(vk_ctx()->vma, a, 0, VK_WHOLE_SIZE);
        run_shader(cb, COPY_PAST, first->m, b, w, k, first->past, value);
        vk_defer_buffer_until(b, a, value);
    }
}

// ---- the old words
// Chunks are kept for the next submissions: a new one may need a new block of memory, 8 to 11 ms on the replay thread.
enum { CHUNK = 1 << 20, CHUNKS_IDLE = 16 << 20 };

static void idle_chunks(uint64_t over) {        // lock: no more of them than CHUNKS_IDLE; not while one is in use
    uint64_t idle = 0;
    for (int i = 0; i < nchunks;) {
        Chunk *c = &chunks[i];
        if (c->busy <= over && (idle += c->size) > CHUNKS_IDLE) {
            idle -= c->size;
            vmaDestroyBuffer(vk_ctx()->vma, c->buffer, c->alloc);
            *c = chunks[--nchunks];
        } else i++;
    }
}

// lock: a chunk with room for size bytes; -1: no memory
static int chunk_for(uint64_t size) {
    if (open_chunk >= 0 && chunks[open_chunk].size - chunks[open_chunk].used >= size) return open_chunk;
    uint64_t over = vk_sync_fence_done(), want = CHUNK;
    while (want < size) want *= 2;
    int best = -1;
    for (int i = 0; i < nchunks; i++)
        if (chunks[i].busy <= over && chunks[i].size >= want && (best < 0 || chunks[i].size < chunks[best].size)) best = i;
    if (best < 0) {
        if (nchunks == rchunks) chunks = more(chunks, &rchunks, sizeof *chunks);
        Chunk c = {.size = want};
        VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = want,
                                 .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &c.buffer, &c.alloc, NULL) != VK_SUCCESS) return -1;
        chunks[best = nchunks++] = c, n.chunks_made++;
    }
    chunks[best].used = 0, chunks[best].busy = UINT64_MAX;      // until wb_end knows the submission
    // The one with more room left stays open
    if (open_chunk < 0 || chunks[best].size - size >= chunks[open_chunk].size - chunks[open_chunk].used) open_chunk = best;
    return best;
}

// The same range is often written by many draws. Entries of an older round are empty.
static struct { uint64_t round; int at; } *seen;
static int seen_bits;
static uint64_t round_now = 1;
static uint64_t hash(const Mirror *m, uint64_t off, uint64_t size) {
    return ((uint64_t)(uintptr_t)m * 31 + off * 0x9e3779b97f4a7c15ull + size) * 0xbf58476d1ce4e5b9ull;
}
static void seen_put(int i) {
    uint64_t h = hash(writes[i].m, writes[i].off, writes[i].size) >> (64 - seen_bits), mask = (1ull << seen_bits) - 1;
    while (seen[h].round == round_now) h = (h + 1) & mask;
    seen[h].round = round_now, seen[h].at = i;
}
static int noted(const Mirror *m, uint64_t off, uint64_t size) {
    if (!seen_bits) return 0;
    for (uint64_t h = hash(m, off, size) >> (64 - seen_bits), mask = (1ull << seen_bits) - 1; seen[h].round == round_now; h = (h + 1) & mask) {
        const Write *w = &writes[seen[h].at];
        if (w->m == m && w->off == off && w->size == size) return 1;
    }
    return 0;
}

void wb_note(Mirror *m, uint64_t off, uint64_t size, int shader) {
    if (off >= m->hi - m->lo) return;
    if (size > m->hi - m->lo - off) size = m->hi - m->lo - off;
    if (!size) return;
    if (m->missing) mirror_use(m, off, size, 0);        // the binding may have named less than was written
    // With a frame of lead every write is compared, not only a shader's: a plain copy would come after the game wrote the
    // next frame's words around it, and take them back.
    int words = (shader || vk_ahead_g.wbmerge) && !(off & 3) && !(size & 3) && size <= WORDS_MOST;
    plat_mutex_lock(&lock);
    words = words && merging();
    if (words && noted(m, off, size)) { plat_mutex_unlock(&lock); return; }
    int c = words ? chunk_for(size) : -1;
    if (c >= 0) {
        if (nwrites == rwrites) writes = more(writes, &rwrites, sizeof *writes);
        writes[nwrites++] = (Write){m, off, size, c, chunks[c].used};
        chunks[c].used += (size + 15) & ~15ull;
        if ((nwrites - merged) * 2 > (seen_bits ? 1 << seen_bits : 0)) {
            seen_bits = seen_bits ? seen_bits + 1 : 10;
            free(seen), seen = calloc((size_t)1 << seen_bits, sizeof *seen);
            if (!seen) rt_fatal("vk: out of memory for the write-back");
            for (int i = merged; i < nwrites; i++) seen_put(i);
        } else seen_put(nwrites - 1);
    } else {
        if (nwhole == rwhole) whole = more(whole, &rwhole, sizeof *whole);
        whole[nwhole++] = (MirrorRun){m, off, size, 0};
    }
    plat_mutex_unlock(&lock);
}

// What a thread notes, it has asked the mirror for before. Sealed first, a write is therefore never sealed without the
// CPU's bytes under it: compared with older ones, they would pass for the GPU's.
int wb_seal(void) {
    plat_mutex_lock(&lock);
    sealed = nwrites;
    int any = kept < sealed;
    plat_mutex_unlock(&lock);
    return any;
}

void wb_keep(VkCommandBuffer cb) {
    plat_mutex_lock(&lock);
    for (; kept < sealed; kept++) {
        const Write *w = &writes[kept];
        VkBufferCopy r = {w->off, w->at, w->size};
        vkCmdCopyBuffer(cb, w->m->buffer, chunks[w->chunk].buffer, 1, &r);
        n.kept += w->size;
    }
    plat_mutex_unlock(&lock);
}

// ---- back
static int by_place(const void *x, const void *y) {
    const Write *a = x, *b = y;
    if (a->m != b->m) return a->m < b->m ? -1 : 1;
    if (a->chunk != b->chunk) return a->chunk < b->chunk ? -1 : 1;
    return a->off < b->off ? -1 : a->off > b->off;
}

// lock: the writes since the last merge. They are closed by it: a later part that writes the same range compares with what
// is there after this. Compared with the first state, a word that the later part puts back to it would look unchanged.
static int merge(VkCommandBuffer cb, uint64_t value, uint64_t part) {
    static Write *w;
    static Words *words;
    static int rw, rwords;
    int count = nwrites - merged, dispatches = 0, masks = wb_masks();
    while (rw < count) w = more(w, &rw, sizeof *w);
    while (rwords < count) words = more(words, &rwords, sizeof *words);
    memcpy(w, writes + merged, sizeof *w * (size_t)count);
    qsort(w, (size_t)count, sizeof *w, by_place);
    if (masks) for (int i = 0; i < count; i++) take_mask(cb, w[i].m, value);
    barrier(cb, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, SHADER, SHADER_RW);
    for (int i = 0; i < count;) {
        Mirror *m = w[i].m;
        int c = w[i].chunk, k = 0, marks = masks && wb_masked(m, value);
        for (; i < count && w[i].m == m && w[i].chunk == c; i++) {
            words[k++] = (Words){w[i].off, w[i].size, w[i].at};
            uint64_t lo = m->lo + w[i].off;
            if (vk_ahead_g.lag) land_put(lo, lo + w[i].size, value, part, !marks);
            if (vk_ahead_on) vk_ahead_read(lo, w[i].size, AH_WBM, value);
            n.merged += w[i].size;
        }
        dispatches += run_shader(cb, marks ? MERGE_MARK : MERGE, m, chunks[c].buffer, words, k, value, value);
        __atomic_store_n(&m->written, mirror_sub, __ATOMIC_RELAXED);
    }
    barrier(cb, SHADER, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT | ALL,
            VK_ACCESS_2_HOST_READ_BIT | VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    n.dispatches += (uint64_t)dispatches;
    merged = nwrites, round_now++;
    return dispatches * 3 + 3;
}

int wb_part(VkCommandBuffer cb, uint64_t value, uint64_t part) {
    plat_mutex_lock(&lock);
    int did = merged < nwrites ? merge(cb, value, part) : 0;
    n.parts += did > 0;
    plat_mutex_unlock(&lock);
    return did;
}

static int by_offset(const void *x, const void *y) {
    const MirrorRun *a = x, *b = y;
    if (a->m != b->m) return a->m < b->m ? -1 : 1;
    return a->off < b->off ? -1 : a->off > b->off;
}

static int copy_whole(VkCommandBuffer cb, uint64_t value, uint64_t part) {      // lock
    static VkBufferCopy *r;
    static int rr;
    int commands = 2;
    while (rr < nwhole) r = more(r, &rr, sizeof *r);
    qsort(whole, (size_t)nwhole, sizeof *whole, by_offset);
    barrier(cb, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    for (int i = 0; i < nwhole; commands++) {
        Mirror *m = whole[i].m;
        uint32_t k = 0;
        for (; i < nwhole && whole[i].m == m; i++) {
            uint64_t off = whole[i].off, end = off + whole[i].size;
            if (vk_ahead_g.lag) land_put(m->lo + off, m->lo + end, value, part, 1);
            if (vk_ahead_on) vk_ahead_read(m->lo + off, end - off, AH_WB, value);
            // The regions of one copy must not overlap
            if (k && off <= r[k - 1].srcOffset + r[k - 1].size) {
                if (end > r[k - 1].srcOffset + r[k - 1].size) r[k - 1].size = end - r[k - 1].srcOffset;
            } else r[k++] = (VkBufferCopy){off, off, end - off};
        }
        for (uint32_t j = 0; j < k; j++) n.whole += r[j].size;
        vkCmdCopyBuffer(cb, m->buffer, m->guest, k, r);
        __atomic_store_n(&m->written, mirror_sub, __ATOMIC_RELAXED);
    }
    barrier(cb, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT | ALL,
            VK_ACCESS_2_HOST_READ_BIT | VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    nwhole = 0;
    return commands;
}

int wb_end(VkCommandBuffer cb, uint64_t value, uint64_t part) {
    int commands = 0;
    plat_mutex_lock(&lock);
    if (merged < nwrites) commands += merge(cb, value, part);
    if (nwhole) commands += copy_whole(cb, value, part);
    // The last part's copies aside are still to be recorded (vk_sync.c, prologue), for the same submission
    for (int i = 0; i < nchunks; i++) if (chunks[i].busy == UINT64_MAX) chunks[i].busy = value;
    open_chunk = -1;
    plat_mutex_unlock(&lock);
    return commands;
}

void wb_begin(void) {
    plat_mutex_lock(&lock);
    nwrites = merged = kept = sealed = 0, round_now++;
    idle_chunks(vk_sync_fence_done());
    plat_mutex_unlock(&lock);
}

// ---- the end, log lines, a check
void wb_free(VkCtx *c, Mirror *m) {
    if (m->mask.buffer) vmaDestroyBuffer(c->vma, m->mask.buffer, m->mask.alloc);
    memset(&m->mask, 0, sizeof m->mask);
}

void wb_shutdown(VkCtx *c) {
    shader_free(c);
    for (int i = 0; i < nchunks; i++) vmaDestroyBuffer(c->vma, chunks[i].buffer, chunks[i].alloc);
    free(chunks), free(writes), free(whole), free(seen);
    chunks = NULL, writes = NULL, whole = NULL, seen = NULL, open_chunk = -1;
    nchunks = rchunks = nwrites = rwrites = merged = kept = sealed = nwhole = rwhole = seen_bits = 0;
}

void wb_log(uint64_t frames) {
    uint64_t v[5], *s = &n.whole;
    for (int i = 0; i < 5; i++) v[i] = __atomic_exchange_n(&s[i], 0, __ATOMIC_RELAXED);
    double f = frames ? (double)frames : 1;
    rt_log("mem: write-back per frame: compared %.3f MiB in %.1f dispatches (%.3f MiB kept aside, %.2f new buffers), copied whole %.3f MiB",
           MIB(v[1]) / f, v[2] / f, MIB(v[3]) / f, v[4] / f, MIB(v[0]) / f);
}

void wb_ahead_log(void) {
    rt_log("mem: sync-ahead: %llu parts wrote mirrors back at their end; masks for %llu mirrors (%.1f MiB), %llu failed", (unsigned long long)n.parts,
           (unsigned long long)n.masks, MIB(n.mask_bytes), (unsigned long long)n.mask_failed);
}

// --probe-vkmem: a merge and a copy past its mask on the GPU, with a "mirror" and a "guest" the CPU can see. 0: right, -1: no
// shader, else what was wrong.
int vk_mem_merge_selftest(void) {
    enum { N = 4096 / 4, B = 3 * 4096 };
    VkCtx *c = vk_ctx();
    if (!shader_ready()) return -1;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = B, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VkBuffer b[3];                      // the mirror, the game's memory, the words before
    VmaAllocation a[3];
    uint32_t *p[3];
    for (int i = 0; i < 3; i++) {
        VmaAllocationInfo info;
        if (vmaCreateBuffer(c->vma, &bi, &ai, &b[i], &a[i], &info) != VK_SUCCESS) {
            while (i--) vmaDestroyBuffer(c->vma, b[i], a[i]);
            return 5;
        }
        p[i] = info.pMappedData;
    }
    static _Alignas(4096) uint32_t cpu[B / 4];          // what the CPU has when it copies
    for (uint32_t i = 0; i < B / 4; i++) p[0][i] = i * 7, p[1][i] = 1u << 30 | i, p[2][i] = 0, cpu[i] = 2u << 30 | i;
    // Two ranges, not at the start of their windows; every fifth word was changed
    const Words w[2] = {{4 * 40, 4 * 64, 0}, {4096 + 4 * 8, 4 * 100, 256 + 16}};
    for (int k = 0; k < 2; k++)
        for (uint32_t i = 0; i < w[k].size / 4; i++) p[2][w[k].other / 4 + i] = p[0][w[k].off / 4 + i] ^ (i % 5 ? 0 : 0xff);
    for (int i = 0; i < 3; i++) vmaFlushAllocation(c->vma, a[i], 0, VK_WHOLE_SIZE);
    Mirror m = {.lo = (uintptr_t)cpu, .hi = (uintptr_t)cpu + B, .guest = b[1], .buffer = b[0]};
    MirrorRun r = {&m, 0, 2 * 4096, 6};
    uint64_t until = vk_sync_issued();
    VkCommandBuffer cb = vk_upload_begin();
    take_mask(cb, &m, 6);
    int bad = m.mask.failed ? 6 : 0;
    if (!bad) {
        barrier(cb, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, SHADER, SHADER_RW);
        run_shader(cb, MERGE_MARK, &m, b[2], w, 2, 6, until);
        barrier(cb, SHADER, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, SHADER, SHADER_RW);
        wb_copy_past(cb, &r, 1, until);
        barrier(cb, SHADER, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    }
    vk_upload_end();
    vk_upload_flush(1);
    for (int i = 0; i < 3; i++) vmaInvalidateAllocation(c->vma, a[i], 0, VK_WHOLE_SIZE);
    for (uint32_t i = 0; i < B / 4 && !bad; i++) {
        int changed = 0;
        for (int k = 0; k < 2; k++) changed |= i >= w[k].off / 4 && i < (w[k].off + w[k].size) / 4 && (i - w[k].off / 4) % 5 == 0;
        if (p[1][i] != (changed ? i * 7 : 1u << 30 | i)) bad = 1;                               // written back: the changed words only
        else if (p[0][i] != (changed || i >= 2 * N ? i * 7 : 2u << 30 | i)) bad = 2;             // the CPU's bytes around them
    }
    wb_free(c, &m);
    for (int i = 0; i < 3; i++) vmaDestroyBuffer(c->vma, b[i], a[i]);
    return bad;
}
