// totk.exe --probe-vkmem: the renderer's memory and textures, in the finished program and on this machine's GPU, without
// any game file. tex_probe_tiles.c has what needs no GPU. Here:
// - formats: each of the game's has a Vulkan one or a reason why not, and what this GPU lacks is listed;
// - memory: a pool in the game's heap that the GPU writes and reads, the watch on writes to it, files read into it, and a
//   virtual pool, whose pages are looked up;
// - textures: uploaded from their tiles, read back from the image, uploaded again after the storage was written.
// The first thing that is wrong ends it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "probe_vk.h"
#include "tex.h"
#include "tex_probe.h"

enum { KB = 1024, PAGE = 4096 };
#define U(x) ((unsigned long long)(x))

// ---- formats
enum { FORMATS = 0x9d, FORMAT_D24S8 = 0x35, FORMAT_BC1 = 0x42, FORMAT_ASTC = 0x79 };
static struct { unsigned mapped, supported, unsupported, unmapped, fallback; } formats;

static int check_formats(void) {
    TexVkFormat t;
    for (int f = 0; f < FORMATS; f++) {
        if (!tex_vk_format(f, &t)) {
            formats.unmapped++;
            EXPECT(t.reason, "format %#x has no Vulkan format and no reason", f);
            printf("probe-vkmem: unmapped %#x: %s\n", f, t.reason);
            continue;
        }
        int w, h, bytes = nvn_fmt_bpb(f, &w, &h);
        EXPECT(!t.astc_bw || (bytes == 16 && w == t.astc_bw && h == t.astc_bh), "ASTC format %#x: %d bytes for %dx%d, but %ux%u in the table",
               f, bytes, w, h, t.astc_bw, t.astc_bh);
        formats.mapped++, formats.fallback += t.vk != t.ideal;
        int has = tex_vk_format_supported(&t);
        if (has) formats.supported++;
        else formats.unsupported++, printf("probe-vkmem: unsupported %#x: VkFormat %d lacks features %#x on this GPU\n", f, (int)t.vk, (unsigned)t.need);
        // what others fall back on has to be there itself
        EXPECT(has || (f != FORMAT_ASTC && f != FORMAT_D24S8), "the GPU cannot take what format %#x falls back on", f);
        EXPECT(f != FORMAT_D24S8 || t.vk == VK_FORMAT_D32_SFLOAT_S8_UINT, "D24S8 falls back on VkFormat %d", (int)t.vk);
    }
    return 1;
}

// ---- memory
typedef struct { VkBuffer buffer; VkDeviceSize at; } Place;

static void gpu_copy(Place from, Place to, VkDeviceSize n) {
    VkCommandBuffer cb = vk_upload_begin();
    probe_barrier(cb, PROBE_ANY, PROBE_COPY_READ);
    vkCmdCopyBuffer(cb, from.buffer, to.buffer, 1, &(VkBufferCopy){from.at, to.at, n});
    probe_barrier(cb, PROBE_COPY_WRITE, PROBE_CPU);
    vk_upload_end();
    vk_upload_flush(1);
}

static uint64_t pages_written(const uint8_t *at, uint64_t size, uint64_t first[64]) {   // since the last question
    return mem_written_pages((uintptr_t)at, size, first, 64);
}

static struct { uint64_t gpu_pages, file_pages[2]; } watched;   // what the watch says of writes the CPU did not make: told, not judged

// A pool in the game's heap. The replay tells of the GPU's writes before and after them, and syncs before it submits; where
// the heap itself cannot be given to the GPU, that is what moves the bytes, so it is done here as well
static int check_heap_pool(pool_t *pool) {
    uint8_t *m = pool->mem;
    uint64_t at = (uintptr_t)m, pages[64];
    enum { GPU_AT = 0x1000, GPU_SIZE = 128 * KB, CPU_AT = 0x30000, CPU_SIZE = 4 * PAGE };
    VkMemSpan s;
    EXPECT(vk_pool_init(pool), "no pool of the renderer at %#llx in the heap", U(at));
    EXPECT(!vk_mem_resolve(at + pool->size - 16, 32, &s), "a range over the pool's end is found");
    EXPECT(vk_mem_resolve(at + GPU_AT, GPU_SIZE, &s) && s.buffer && s.offset == GPU_AT && s.avail == pool->size - GPU_AT,
           "a range of the pool is found at %#llx with %#llx bytes after it", U(s.offset), U(s.avail));

    ProbeBuffer b = probe_buffer(GPU_SIZE);
    probe_noise(b.at, GPU_SIZE);
    vmaFlushAllocation(vk_ctx()->vma, b.memory, 0, VK_WHOLE_SIZE);
    pages_written(m, pool->size, pages);
    vk_mem_gpu_pending(at + GPU_AT, GPU_SIZE);
    gpu_copy((Place){b.buffer}, (Place){s.buffer, s.offset}, GPU_SIZE);
    vk_gpu_written(at + GPU_AT, GPU_SIZE);
    EXPECT(!memcmp(m + GPU_AT, b.at, GPU_SIZE), "the heap does not hold what the GPU wrote to it");
    watched.gpu_pages = pages_written(m, pool->size, pages);
    printf("probe-vkmem: GPU copy of 128 KiB into the heap: equal; write watch reported %llu of 32 pages\n", U(watched.gpu_pages));

    probe_noise(m + CPU_AT, CPU_SIZE);
    uint64_t n = mem_written_peek(at, pool->size, pages, 64);
    EXPECT(n == 4 && pages[0] == at + CPU_AT && pages[3] == at + CPU_AT + 3 * PAGE, "the CPU wrote 4 pages, the watch reports %llu", U(n));
    EXPECT(vk_mem_resolve(at + CPU_AT, CPU_SIZE, &s), "the pages the CPU wrote are not found");
    vk_mem_shadow_sync(0);
    gpu_copy((Place){s.buffer, s.offset}, (Place){b.buffer}, CPU_SIZE);
    probe_buffer_seen(&b);
    EXPECT(!memcmp(b.at, m + CPU_AT, CPU_SIZE), "the GPU does not read what the CPU wrote to the heap");
    probe_buffer_free(&b);

    // Who asks "written since?" gets the number to ask with next time
    uint32_t since, none;
    vk_mem_changed(at, pool->size, 0, &since);
    m[0x8000]++;
    EXPECT(vk_mem_changed(at + 0x8000, PAGE, since, &since) == 1, "a write of the CPU is not seen by the next question");
    EXPECT(vk_mem_changed(at, pool->size, since, &since) == 0, "a question right after another finds a write");
    vk_guest_written(at + 0x9000, 4);
    EXPECT(vk_mem_changed(at + 0x9000, PAGE, since, &since) == 1, "a write that was told of is not seen");
    EXPECT(vk_mem_changed(RT_KERNEL_BASE, PAGE, 0, &none) == -1, "the kernel's region counts as watched");
    printf("probe-vkmem: write watch: the CPU's pages exactly; later questions see writes of the CPU and those told of\n");

    int step = vk_mem_merge_selftest();
    EXPECT(!step, "write-back merge on the GPU: check %d of its own test", step);
    printf("probe-vkmem: write-back merge on the GPU: changed words written and marked, a staged copy leaves marked words alone\n");
    return 1;
}

// The game reads files right into memory the watch is on: that has to work, whether the system's cache is between or not
static int check_file_read(uint8_t *to) {
    enum { SIZE = 2 * PAGE };
    static const char *const how[] = {"buffered", "unbuffered"};
    static uint8_t data[SIZE];
    char path[PLAT_PATH_MAX + 64];
    uint64_t pages[64];
    EXPECT(plat_temp_dir(path, PLAT_PATH_MAX), "no folder for a temporary file");
    snprintf(path + strlen(path), 64, "/tvk-%u.tmp", plat_process_id());
    probe_noise(data, SIZE);
    int written = plat_file_write(path, data, SIZE), right[2] = {0};
    for (int i = 0; i < 2 && written; i++, to += SIZE) {
        PlatFile *f = i ? plat_file_open_unbuffered(path) : plat_file_open(path);
        if (!f) break;
        pages_written(to, SIZE, pages);
        uint64_t start = plat_now_ns();
        int64_t got = plat_file_pread(f, to, SIZE, 0);
        uint64_t us = (plat_now_ns() - start) / 1000;
        plat_file_close(f);
        right[i] = got == SIZE && !memcmp(to, data, SIZE);
        watched.file_pages[i] = pages_written(to, SIZE, pages);
        printf("probe-vkmem: read of 8 KiB %s into a watched page: %llu us, write watch saw %llu of 2 pages\n", how[i], U(us), U(watched.file_pages[i]));
    }
    plat_file_delete(path);
    EXPECT(written, "the temporary file cannot be written");
    for (int i = 0; i < 2; i++) EXPECT(right[i], "a file read %s into watched memory", how[i]);
    return 1;
}

// A virtual pool: pages of 64 KiB that show pages of another pool
typedef struct { uint64_t at, size; int64_t shows; uint64_t follows; } Look;   // shows: the place in the other pool, -1 nothing
static int check_looks(uint64_t base, VkBuffer buffer, const Look *t, int n, const char *when) {
    for (int i = 0; i < n; i++) {
        VkMemSpan s;
        int found = vk_mem_resolve(base + t[i].at, t[i].size, &s);
        EXPECT(found == (t[i].shows >= 0), "virtual pool %s: %#llx + %#llx is %sfound", when, U(t[i].at), U(t[i].size), found ? "" : "not ");
        EXPECT(!found || (s.buffer == buffer && s.offset == (uint64_t)t[i].shows && s.alloc_offset == s.offset), "virtual pool %s: %#llx shows %#llx",
               when, U(t[i].at), U(s.offset));
        EXPECT(!t[i].follows || s.avail == t[i].follows, "virtual pool %s: %#llx bytes follow %#llx", when, U(s.avail), U(t[i].at));
    }
    return 1;
}

static int check_virtual_pool(pool_t *physical, pool_t *virtual) {
    EXPECT(vk_pool_init(physical) && vk_pool_init(virtual), "no physical or no virtual pool");
    uint64_t base = (uintptr_t)virtual->mem;
    const void *of = physical;
    const nvn_mapping_t show[] = {{.physical_pool = of, .physical_offset = 0x20000, .virtual_offset = 0, .size = 0x20000},
                                  {.physical_pool = of, .physical_offset = 0, .virtual_offset = 0x50000, .size = 0x10000}},
                        hide = {.size = 0x10000};
    EXPECT(vk_pool_map_virtual(virtual, 2, show), "two ranges cannot be shown in the virtual pool");
    VkMemSpan p, s;
    EXPECT(vk_mem_resolve((uintptr_t)physical->mem, physical->size, &p) && !p.offset && p.alloc, "the physical pool is not found");
    static const Look then[] = {{8, 4, 0x20008}, {0x10010, 16, 0x30010}, {0x8000, 0x18000, 0x28000, 0x18000}, {0x18000, 0x10000, -1},
                                {0x20000, 4, -1}, {0x50000, 0x10000, 0}, {0x60000, 4, -1}},
                      later[] = {{8, 4, -1}, {0x10000, 4, 0x30000}, {0x50000, 4, 0}};
    if (!check_looks(base, p.buffer, then, sizeof then / sizeof *then, "mapped")) return 0;

    // Written through one address, read through the other
    enum { WORDS = 64, AT = 0x100 };
    const uint32_t word = 0xa5c3a5c3;
    EXPECT(vk_mem_resolve(base + 0x50000, 0x10000, &s), "the page is gone again");
    VkCommandBuffer cb = vk_upload_begin();
    vkCmdFillBuffer(cb, s.buffer, s.offset + AT, 4 * WORDS, word);
    probe_barrier(cb, PROBE_FILL, PROBE_COPY_READ);
    vk_upload_end();
    ProbeBuffer b = probe_buffer(4 * WORDS);
    gpu_copy((Place){p.buffer, AT}, (Place){b.buffer}, 4 * WORDS);
    probe_buffer_seen(&b);
    int same = 0;
    for (int i = 0; i < WORDS; i++) same += !memcmp(b.at + 4 * i, &word, 4);
    probe_buffer_free(&b);
    EXPECT(same == WORDS, "%d of %d words the GPU wrote through the virtual pool are in the physical one", same, WORDS);

    EXPECT(vk_pool_map_virtual(virtual, 1, &hide), "a range cannot be taken out of the virtual pool");
    if (!check_looks(base, p.buffer, later, sizeof later / sizeof *later, "after one page was taken out")) return 0;
    printf("probe-vkmem: virtual pool: 3 pages shown, 1 taken out, each address right, a GPU write through one read through the other\n");
    return 1;
}

// ---- textures
enum { MOST_LEVELS = 3 };
typedef struct { tex_t t; uint8_t *texels[MOST_LEVELS]; const char *name; } Picture;   // texels: what each level should hold

static Picture picture(const char *name, pool_t *pool, uint64_t at, int format, int w, int h, int levels) {
    static uint64_t serial;
    Picture p = {.name = name,
                 .t = {.magic = MAGIC('T', 'E', 'X', 0), .pool_flags = pool->flags, .pool = pool, .off = at, .mem = pool->mem + at, .serial = ++serial,
                       .d = {.target = NVN_TEXTURE_TARGET_2D, .format = format, .width = w, .height = h, .depth = 1, .levels = levels}}};
    nvn_tex_layout(&p.t.d, &p.t.L);
    return p;
}

static void picture_free(Picture *p) {
    vk_texture_release(&p->t);
    for (int i = 0; i < MOST_LEVELS; i++) free(p->texels[i]), p->texels[i] = NULL;
}

static size_t picture_noise(Picture *p, int level, ProbeLevel *l) {
    probe_level(&p->t.d, level, 0, l);
    size_t n = (size_t)l->row * l->rows;
    if (!p->texels[level]) p->texels[level] = malloc(n);
    probe_noise(p->texels[level], n);
    return n;
}

static void picture_store(Picture *p) {   // new texels into the tiles, as the game writes them
    ProbeLevel l;
    for (int i = 0; i < p->t.d.levels; i++) picture_noise(p, i, &l), probe_tile(p->texels[i], p->t.mem + l.base, &l);
}

enum { FROM_IMAGE, AS_THE_GAME };
static int picture_check(Picture *p, int how, const char *when) {
    for (int i = 0; i < p->t.d.levels; i++) {
        ProbeLevel l;
        probe_level(&p->t.d, i, 0, &l);
        size_t n = (size_t)l.row * l.rows;
        uint8_t *got = calloc(1, n);
        const view_t v = {.set_levels = 1, .base_level = i, .nlevels = 1};
        const NVNcopyRegion all = {.width = p->t.d.width >> i, .height = p->t.d.height >> i, .depth = 1};
        int read = 1;
        if (how == FROM_IMAGE) read = vk_texture_read_image(&p->t, &v, &all, got, l.row, n);
        else vk_read_texels(&p->t, &v, &all, got, l.row, n);
        int same = !memcmp(got, p->texels[i], n);
        free(got);
        EXPECT(read && same, "%s %s: level %d %s", p->name, when, i, read ? "has other texels" : "cannot be read");
    }
    return 1;
}

static int check_uploads(pool_t *heap) {
    Picture p = picture("RGBA8", heap, 0, NVN_FORMAT_RGBA8, 200, 120, 3), b = picture("BC1", heap, 0x40000, FORMAT_BC1, 64, 48, 1);
    picture_store(&p);
    const VkTexImage *image = vk_texture_get(&p.t);
    EXPECT(image && image->mirrored && image->levels == 3 && image->format == VK_FORMAT_R8G8B8A8_UNORM, "RGBA8 in the heap: not the image expected");
    if (!picture_check(&p, FROM_IMAGE, "after its upload")) return 0;
    uint64_t before, after;
    vk_texture_stats(NULL, NULL, &before);
    picture_store(&p);
    if (!picture_check(&p, FROM_IMAGE, "after its storage was written")) return 0;
    vk_texture_stats(NULL, NULL, &after);
    EXPECT(after - before == 1, "storage written once: %llu more uploads", U(after - before));
    if (!picture_check(&p, AS_THE_GAME, "read by the game")) return 0;

    picture_store(&b);
    image = vk_texture_get(&b.t);
    EXPECT(image && image->format == VK_FORMAT_BC1_RGBA_UNORM_BLOCK, "BC1 in the heap: not the image expected");
    if (!picture_check(&b, FROM_IMAGE, "after its upload")) return 0;
    picture_free(&p), picture_free(&b);
    return 1;
}

// In a pool the CPU cannot see, the image lies in the pool's own memory
static int check_in_place(pool_t *physical) {
    Picture p = picture("RGBA8 in a physical pool", physical, 0, NVN_FORMAT_RGBA8, 64, 64, 1);
    const VkTexImage *image = vk_texture_get(&p.t);
    EXPECT(image && image->bound && !image->mirrored, "a texture in a physical pool: %s", image ? "not in the pool's memory" : "no image");
    ProbeLevel l;
    size_t n = picture_noise(&p, 0, &l);
    vk_write_texels(&p.t, NULL, &(NVNcopyRegion){.width = 64, .height = 64, .depth = 1}, p.texels[0], l.row, n);
    if (!picture_check(&p, AS_THE_GAME, "written and read by the game")) return 0;
    picture_free(&p);
    return 1;
}

// The game puts a texture in a slot, finalizes it and makes another at the same storage: the slot shows the new one when the
// format is the same (vk_texture.c shown_at). One of another format holds something else, and the slot stays
static int check_slots(pool_t *heap) {
    enum { SLOT = 5 };
    Picture gone = picture("BC1", heap, 0x40000, FORMAT_BC1, 64, 48, 1), next = picture("BC1", heap, 0x40000, FORMAT_BC1, 16, 12, 1),
            other = picture("RGBA8", heap, 0x40000, NVN_FORMAT_RGBA8, 32, 32, 1);
    picture_store(&gone);
    EXPECT(vk_texture_get(&gone.t), "no image for the slot's texture");
    vk_texture_register(SLOT, &gone.t, NULL);
    picture_free(&gone);
    const VkTexImage *i = vk_texture_get(&next.t);
    VkImage shown = i ? i->image : VK_NULL_HANDLE;   // the record may go with the next call
    i = vk_texture_by_id(SLOT, NULL, NULL);
    EXPECT(shown && i && i->image == shown, "a slot does not follow to the new texture at its storage");
    EXPECT(vk_texture_get(&other.t), "no image for a texture of another format");
    i = vk_texture_by_id(SLOT, NULL, NULL);
    EXPECT(i && i->image == shown, "a slot follows to a texture of another format at its storage");
    picture_free(&other), picture_free(&next);

    samp_par s;
    memset(&s, 0, sizeof s);   // looked up by its bytes
    s.minf = NVN_MIN_FILTER_LINEAR_MIPMAP_LINEAR, s.magf = NVN_MAG_FILTER_LINEAR, s.lod_max = 1000, s.aniso = 16;
    s.ws = s.wt = s.wr = NVN_WRAP_MODE_REPEAT;
    vk_sampler_register(0, &s);
    VkSampler first = vk_sampler_by_id(0);
    EXPECT(first && first == vk_sampler_for(&s) && !vk_sampler_by_id(1), "samplers: not the one of the slot, or one in an empty slot");
    return 1;
}

static int check_textures(pool_t *heap, pool_t *physical) {
    if (!check_uploads(heap) || !check_in_place(physical) || !check_slots(heap)) return 0;
    uint64_t images, uploads, again;
    vk_texture_stats(&images, &uploads, &again);
    printf("probe-vkmem: textures: RGBA8 with 3 levels and BC1 equal after their upload and after new writes, one in a physical pool written "
           "and read, slots, samplers (%llu images, %llu uploads, %llu of them again)\n", U(images), U(uploads), U(again));
    return 1;
}

// ---- all of it on the GPU
static int check_gpu(void) {
    uint64_t heap = 0;
    EXPECT(!mem_set_heap_size(16 * KB * KB, &heap) && heap, "no heap of 16 MiB");
    uint8_t *h = (uint8_t *)(uintptr_t)heap, *gpu = (uint8_t *)(uintptr_t)RT_GPU_VA_BASE;
    enum { CACHED = NVN_MEMORY_POOL_FLAGS_GPU_CACHED, HIDDEN = NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS };
    // the remaining bits of the last two are as the game sets them
    pool_t p[4] = {
        {.flags = NVN_MEMORY_POOL_FLAGS_CPU_CACHED | CACHED, .mem = h + 0x100000, .game_mem = h + 0x100000, .size = 256 * KB},
        {.flags = NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED | CACHED, .mem = h + 0x400000, .game_mem = h + 0x400000, .size = 1024 * KB},
        {.flags = NVN_MEMORY_POOL_FLAGS_PHYSICAL | HIDDEN | 0x88, .mem = gpu + (1ull << 32), .game_mem = h + 0x800000, .size = 256 * KB, .span = 256 * KB},
        {.flags = NVN_MEMORY_POOL_FLAGS_VIRTUAL | HIDDEN | CACHED | 0x80, .mem = gpu + (2ull << 32), .size = 512 * KB, .span = 512 * KB}};
    pool_t *memory = &p[0], *textures = &p[1], *physical = &p[2], *virtual = &p[3];
    for (int i = 0; i < 4; i++) p[i].magic = NVN_POOL_MAGIC;
    if (!check_heap_pool(memory) || !check_file_read(memory->mem + 0x38000) || !check_virtual_pool(physical, virtual)) return 0;
    EXPECT(vk_pool_init(textures), "no pool for textures");
    if (!check_textures(textures, physical)) return 0;
    VkMemStats s;
    vk_mem_stats(&s);
    EXPECT(s.imported_pools == 2 && s.physical_pools == 1 && s.virtual_pools == 1 && !s.import_failures, "pools: %llu in the heap, %llu physical, "
           "%llu virtual, %llu failures", U(s.imported_pools), U(s.physical_pools), U(s.virtual_pools), U(s.import_failures));
    for (int i = 3; i >= 0; i--) vk_pool_fini(&p[i]);
    vk_mem_stats(&s);
    EXPECT(!s.imported_pools && !s.physical_pools && !s.virtual_pools, "pools are left after all were finalized");
    return 1;
}

int probe_vkmem(void) {
    probe_name = "probe-vkmem";
    unsigned blocks = 0;
    if (!probe_tiles()) return 1;
    unsigned copies = probe_checks;
    if (!probe_astc_cpu(&blocks)) return 1;
    if (!vk_init()) return probe_wrong("vk_init"), 1;
    printf("probe-vkmem: GPU %s\n", vk_ctx()->props.deviceName);
    int right = check_formats();
    if (right)
        printf("probe-vkmem: cpu part passed (%u checks of copies, %u astc blocks, formats: %u mapped, %u supported by the GPU, %u unsupported "
               "by the GPU, %u unmapped, %u with a fallback)\n", copies, blocks, formats.mapped, formats.supported, formats.unsupported, formats.unmapped,
               formats.fallback);
    unsigned before = probe_checks;
    right = right && check_gpu();
    vk_sync_shutdown();   // the end of a pool may have started its thread
    char validation[64];
    if (!probe_end(right, validation)) return 1;
    printf("probe-vkmem: passed (%u checks of copies, %u astc blocks, %u formats mapped, %u GPU checks, GPU writes seen by write watch %llu/32 pages, "
           "file reads seen %llu/2 buffered and %llu/2 unbuffered, %s)\n", copies, blocks, formats.mapped, probe_checks - before, U(watched.gpu_pages),
           U(watched.file_pages[0]), U(watched.file_pages[1]), validation);
    return 0;
}
