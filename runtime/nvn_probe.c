// totk.exe --probe-nvn: the NVN front end in the finished program, with the null back end whatever TOTK_GPU says.
//
// Every proc is called the way the game does it, by the address nvn_proc_address gives for its name and with the
// arguments in a Cpu, on the guest's main thread:
//   objects      what a setter or a builder was given comes back from the getters, on the built object too;
//   records      each command alone in a recording: the record it leaves, read as a back end reads it;
//   effects      what a submit writes to memory, in order, and never before the submit;
//   recordings   random recordings that call and copy each other while their memory ends, each with a number of event
//                increments known beforehand; the event must show it after every submit, in every way of keeping
//                recordings, and nothing may be left over at the end;
//   stops        procs without an implementation and wrong uses end the program with their name, in child processes.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nvn_api.h"
#include "platform/platform.h"

static int checks, failed;
#define CHECK(ok, ...) do { checks++; if (!(ok) && failed++ < 40) { printf("  FAIL %s:%d: ", __func__, __LINE__); printf(__VA_ARGS__); putchar('\n'); } } while (0)
#define ULL(v) ((unsigned long long)(v))

// ---- calls
static Cpu *cpu;                                 // the guest main thread's
static uint64_t call(const char *name, int n, const uint64_t *args) {
    char full[96];
    snprintf(full, sizeof full, "nvn%s", name);
    uint64_t at = nvn_proc_address(full);
    if (!at) rt_fatal("probe-nvn: no proc %s", full);
    for (int i = 0; i < 9; i++) cpu->x[i] = i < n ? args[i] : 0xbad0bad0bad00000ull + (unsigned)i;
    cpu->pc = at;
    rt_dispatch(CPUB(cpu));
    return cpu->x[0];
}
#define P(p) ((uint64_t)(uintptr_t)(p))
#define CALL(name, ...) call(name, (int)(sizeof (uint64_t[]){__VA_ARGS__} / 8), (const uint64_t[]){__VA_ARGS__})
static void floats(float a, float b, float c) {   // the next call's float arguments
    const float f[] = {a, b, c};
    for (int i = 0; i < 3; i++) {
        uint32_t bits;
        memcpy(&bits, &f[i], 4);
        cpu->v[i] = bits;
    }
}
static float float_result(void) {
    float f;
    uint32_t bits = (uint32_t)cpu->v[0];
    memcpy(&f, &bits, 4);
    return f;
}

// ---- the objects all parts use
enum { POOL_SIZE = 0x40000, EVENT_AT = 0x100, DATA_AT = 0x1000, TEXELS_AT = 0x10000 };
static NVNdevice device;
static NVNqueue queue;
static NVNmemoryPool pool;
static NVNevent event;
static NVNtexture texture;
static NVNcommandBuffer cb;
static uint8_t *memory;                          // the pool's
static uint8_t *control;                         // 64 KiB of control memory
static volatile uint32_t *counter;               // the event's value

static void set_up(void) {
    NVNdeviceBuilder db;
    NVNqueueBuilder qb;
    NVNmemoryPoolBuilder mb;
    NVNeventBuilder eb;
    NVNtextureBuilder tb;
    CALL("DeviceBuilderSetDefaults", P(&db));
    CHECK(CALL("DeviceInitialize", P(&device), P(&db)) == 1, "no device");
    CALL("QueueBuilderSetDefaults", P(&qb));
    CALL("QueueBuilderSetDevice", P(&qb), P(&device));
    CHECK(CALL("QueueInitialize", P(&queue), P(&qb)) == 1, "no queue");
    memory = mem_kernel_alloc(POOL_SIZE, 0x1000);
    control = mem_kernel_alloc(0x10000, 0x10000);
    CALL("MemoryPoolBuilderSetDefaults", P(&mb));
    CALL("MemoryPoolBuilderSetDevice", P(&mb), P(&device));
    CALL("MemoryPoolBuilderSetFlags", P(&mb), NVN_MEMORY_POOL_FLAGS_CPU_CACHED | NVN_MEMORY_POOL_FLAGS_GPU_CACHED);
    CALL("MemoryPoolBuilderSetStorage", P(&mb), P(memory), POOL_SIZE);
    CHECK(CALL("MemoryPoolInitialize", P(&pool), P(&mb)) == 1, "no pool");
    CALL("EventBuilderSetDefaults", P(&eb));
    CALL("EventBuilderSetStorage", P(&eb), P(&pool), EVENT_AT);
    CHECK(CALL("EventInitialize", P(&event), P(&eb)) == 1, "no event");
    counter = (volatile uint32_t *)(void *)(memory + EVENT_AT);
    CALL("TextureBuilderSetDefaults", P(&tb));
    CALL("TextureBuilderSetDevice", P(&tb), P(&device));
    CALL("TextureBuilderSetTarget", P(&tb), NVN_TEXTURE_TARGET_2D);
    CALL("TextureBuilderSetSize2D", P(&tb), 64, 64);
    CALL("TextureBuilderSetFormat", P(&tb), NVN_FORMAT_RGBA8);
    CALL("TextureBuilderSetStorage", P(&tb), P(&pool), TEXELS_AT);
    CHECK(CALL("TextureInitialize", P(&texture), P(&tb)) == 1, "no texture");
    CHECK(CALL("CommandBufferInitialize", P(&cb), P(&device)) == 1, "no command buffer");
}

// ---- objects
typedef struct { const char *object, *what; uint64_t value; } Kept;
// Set<what>(object, value), then Get<what>(object) == value.
static void kept(const char *object, void *o, const char *what, uint64_t value) {
    char set[96], get[96];
    snprintf(set, sizeof set, "%sSet%s", object, what);
    snprintf(get, sizeof get, "%sGet%s", object, what);
    CALL(set, P(o), value);
    uint64_t got = CALL(get, P(o));
    CHECK(got == value, "%s: %#llx, was set to %#llx", get, ULL(got), ULL(value));
}
#define IS(value, name, ...) do { uint64_t got_ = CALL(name, __VA_ARGS__), want_ = (value); \
    CHECK(got_ == want_, "%s: %#llx, expected %#llx", name, ULL(got_), ULL(want_)); } while (0)
#define IS_FLOAT(value, name, ...) do { CALL(name, __VA_ARGS__); float got_ = float_result(), want_ = (value); \
    CHECK(got_ == want_, "%s: %g, expected %g", name, got_, want_); } while (0)
// Get(object, &out...) fills n ints.
static void outs(const char *name, const void *o, int n, const int32_t *want) {
    int32_t out[4] = {-77, -77, -77, -77};
    uint64_t a[5] = {P(o), P(&out[0]), P(&out[1]), P(&out[2]), P(&out[3])};
    call(name, n + 1, a);
    for (int i = 0; i < 4; i++)
        CHECK(out[i] == (i < n ? want[i] : -77), "%s: value %d is %d", name, i, out[i]);
}
#define OUTS(name, o, ...) outs(name, o, (int)(sizeof (int32_t[]){__VA_ARGS__} / 4), (const int32_t[]){__VA_ARGS__})

static void device_and_memory(void) {
    int32_t v = 0;
    CALL("DeviceGetInteger", P(&device), 0, P(&v));
    CHECK(v == 55, "NVN version %d, the game asks for 55", v);
    CALL("DeviceGetInteger", P(&device), 1, P(&v));
    CHECK(v == 15, "NVN minor version %d, the game asks for 15", v);
    uint64_t handle = CALL("DeviceGetTextureHandle", P(&device), 0x12345, 0x678);
    CHECK(NVN_HANDLE_TEX(handle) == 0x12345 && NVN_HANDLE_SAMP(handle) == 0x678, "texture handle %#llx", ULL(handle));

    NVNdeviceBuilder db;
    NVNqueueBuilder qb;
    CALL("DeviceBuilderSetDefaults", P(&db));
    kept("DeviceBuilder", &db, "Flags", 5);
    CALL("QueueBuilderSetDefaults", P(&qb));
    static const Kept of_queue[] = {{"", "Flags", 3}, {"", "CommandMemorySize", 0x20000}, {"", "ComputeMemorySize", 0x40000},
                                    {"", "ControlMemorySize", 0x8000}, {"", "CommandFlushThreshold", 0x1000}, {"", "Device", 0x1234560}};
    for (size_t i = 0; i < sizeof of_queue / sizeof *of_queue; i++) kept("QueueBuilder", &qb, of_queue[i].what, of_queue[i].value);
    CALL("QueueBuilderSetQueueMemory", P(&qb), P(memory), 0x3000);
    IS(P(memory), "QueueBuilderGetMemory", P(&qb));
    IS(0x3000, "QueueBuilderGetMemorySize", P(&qb));

    NVNmemoryPoolBuilder mb;
    CALL("MemoryPoolBuilderSetDefaults", P(&mb));
    kept("MemoryPoolBuilder", &mb, "Device", P(&device));
    kept("MemoryPoolBuilder", &mb, "Flags", NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS | NVN_MEMORY_POOL_FLAGS_PHYSICAL);
    CALL("MemoryPoolBuilderSetStorage", P(&mb), P(control), 0x10000);
    IS(P(control), "MemoryPoolBuilderGetMemory", P(&mb));
    IS(0x10000, "MemoryPoolBuilderGetSize", P(&mb));
    NVNmemoryPool hidden;                        // the CPU may not look: it gets an address no host memory stands for
    CHECK(CALL("MemoryPoolInitialize", P(&hidden), P(&mb)) == 1, "no GPU pool");
    uint64_t at = CALL("MemoryPoolGetBufferAddress", P(&hidden));
    CHECK(nvn_gpu_only(at) && nvn_gpu_only(at + 0xffff), "a GPU pool at %#llx", ULL(at));
    IS(0, "MemoryPoolMap", P(&hidden));
    CHECK(nvn_pool_find(at + 0x8000, 0x8000) == (const pool_t *)(const void *)&hidden, "the GPU pool is not found by address");
    CHECK(!nvn_pool_find(at + 0x8000, 0x8001), "a range past the end of a pool is found");
    CALL("MemoryPoolFinalize", P(&hidden));
    CHECK(!nvn_pool_find(at, 1), "a finalized pool is found");

    IS(P(memory), "MemoryPoolMap", P(&pool));
    IS(P(memory), "MemoryPoolGetBufferAddress", P(&pool));
    IS(POOL_SIZE, "MemoryPoolGetSize", P(&pool));
    CHECK(nvn_pool_find(P(memory), POOL_SIZE) == (const pool_t *)(const void *)&pool, "the pool is not found by address");

    NVNbufferBuilder bb;
    NVNbuffer buffer;
    CALL("BufferBuilderSetDefaults", P(&bb));
    kept("BufferBuilder", &bb, "Device", P(&device));
    CALL("BufferBuilderSetStorage", P(&bb), P(&pool), DATA_AT, 0x800);
    IS(P(&pool), "BufferBuilderGetMemoryPool", P(&bb));
    IS(DATA_AT, "BufferBuilderGetMemoryOffset", P(&bb));
    IS(0x800, "BufferBuilderGetSize", P(&bb));
    CHECK(CALL("BufferInitialize", P(&buffer), P(&bb)) == 1, "no buffer");
    IS(P(memory) + DATA_AT, "BufferGetAddress", P(&buffer));
    IS(P(memory) + DATA_AT, "BufferMap", P(&buffer));
    IS(0x800, "BufferGetSize", P(&buffer));
    IS(P(&pool), "BufferGetMemoryPool", P(&buffer));
    IS(DATA_AT, "BufferGetMemoryOffset", P(&buffer));
    CALL("BufferFinalize", P(&buffer));

    NVNtexturePool tp;
    NVNsamplerPool sp;
    CALL("TexturePoolInitialize", P(&tp), P(&pool), 0x2000, 300);
    IS(P(&pool), "TexturePoolGetMemoryPool", P(&tp));
    IS(0x2000, "TexturePoolGetMemoryOffset", P(&tp));
    IS(300, "TexturePoolGetSize", P(&tp));
    CALL("SamplerPoolInitialize", P(&sp), P(&pool), 0x3000, 400);
    IS(P(&pool), "SamplerPoolGetMemoryPool", P(&sp));
    IS(0x3000, "SamplerPoolGetMemoryOffset", P(&sp));
    IS(400, "SamplerPoolGetSize", P(&sp));

    // A virtual pool shows what is mapped into it.
    NVNmemoryPool physical, virtual;
    CALL("MemoryPoolBuilderSetFlags", P(&mb), NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS | NVN_MEMORY_POOL_FLAGS_PHYSICAL);
    CALL("MemoryPoolBuilderSetStorage", P(&mb), P(control), 0x10000);
    CHECK(CALL("MemoryPoolInitialize", P(&physical), P(&mb)) == 1, "no physical pool");
    CALL("MemoryPoolBuilderSetFlags", P(&mb), NVN_MEMORY_POOL_FLAGS_CPU_NO_ACCESS | NVN_MEMORY_POOL_FLAGS_VIRTUAL);
    CALL("MemoryPoolBuilderSetStorage", P(&mb), 0, 0x40000);
    CHECK(CALL("MemoryPoolInitialize", P(&virtual), P(&mb)) == 1, "no virtual pool");
    nvn_mapping_t map = {.physical_pool = &physical, .virtual_offset = 0x20000, .size = 0x10000};
    IS(1, "MemoryPoolMapVirtual", P(&virtual), 1, P(&map));
    CALL("MemoryPoolFinalize", P(&virtual));
    CALL("MemoryPoolFinalize", P(&physical));
}

static void textures(void) {
    NVNtextureBuilder tb;
    NVNtexture t;
    CALL("TextureBuilderSetDefaults", P(&tb));
    static const Kept fields[] = {{"", "Flags", NVN_TEXTURE_FLAGS_MINIMAL_LAYOUT}, {"", "Target", NVN_TEXTURE_TARGET_2D_ARRAY},
        {"", "Width", 40}, {"", "Height", 50}, {"", "Depth", 3}, {"", "Levels", 4}, {"", "Format", NVN_FORMAT_RGBA8},
        {"", "Samples", 0}, {"", "Stride", 0}, {"", "DepthStencilMode", 0}, {"", "PackagedTextureData", 0}};
    for (size_t i = 0; i < sizeof fields / sizeof *fields; i++) kept("TextureBuilder", &tb, fields[i].what, fields[i].value);
    CALL("TextureBuilderSetSwizzle", P(&tb), 4, 3, 2, 5);
    OUTS("TextureBuilderGetSwizzle", &tb, 4, 3, 2, 5);
    CALL("TextureBuilderSetStorage", P(&tb), P(&pool), 0x4000);
    IS(P(&pool), "TextureBuilderGetMemoryPool", P(&tb));
    IS(0x4000, "TextureBuilderGetMemoryOffset", P(&tb));
    uint64_t size = CALL("TextureBuilderGetStorageSize", P(&tb));
    CHECK(size && size % CALL("TextureBuilderGetStorageAlignment", P(&tb)) == 0, "storage size %#llx", ULL(size));
    CHECK(CALL("TextureInitialize", P(&t), P(&tb)) == 1, "no texture");
    for (size_t i = 0; i < 9; i++) {             // the texture knows all of them but the packaged data
        char get[64];
        snprintf(get, sizeof get, "TextureGet%s", fields[i].what);
        IS(fields[i].value, get, P(&t));
    }
    OUTS("TextureGetSwizzle", &t, 4, 3, 2, 5);
    IS(size, "TextureGetStorageSize", P(&t));
    IS(P(memory) + 0x4000, "TextureGetTextureAddress", P(&t));
    IS(1, "TextureCompare", P(&t), P(&t));
    IS(0, "TextureCompare", P(&t), P(&texture));

    // Two textures at one place: the later one is the live one, and the earlier ending does not change that.
    NVNtexture later;
    tex_t live;
    CALL("TextureInitialize", P(&later), P(&tb));
    uint64_t newest = ((const tex_t *)(const void *)&later)->serial;
    CHECK(((const tex_t *)(const void *)&t)->pool_flags == ((const pool_t *)(const void *)&pool)->flags, "the pool flags in a texture");
    CHECK(newest > ((const tex_t *)(const void *)&t)->serial, "serials do not rise");
    CALL("TextureFinalize", P(&t));
    CHECK(nvn_tex_live_at(memory + 0x4000, &live) && live.serial == newest, "the live texture at a place");
    CALL("TextureFinalize", P(&later));
    CHECK(!nvn_tex_live_at(memory + 0x4000, &live), "a texture is live after its end");

    // Packaged data lands in the storage.
    static uint8_t packed[0x10000];
    for (size_t i = 0; i < sizeof packed; i++) packed[i] = (uint8_t)(i * 7 + i / 256);
    CHECK(size <= sizeof packed, "the test texture grew");
    CALL("TextureBuilderSetPackagedTextureData", P(&tb), P(packed));
    CALL("TextureInitialize", P(&t), P(&tb));
    CHECK(!memcmp(memory + 0x4000, packed, size), "packaged texels in the storage");
    CALL("TextureFinalize", P(&t));

    NVNtextureView view, same;
    CALL("TextureViewSetDefaults", P(&view));
    int32_t out[2];
    IS(0, "TextureViewGetLevels", P(&view), P(&out[0]), P(&out[1]));   // not set
    CALL("TextureViewSetLevels", P(&view), 2, 3);
    CALL("TextureViewSetLayers", P(&view), 1, 2);
    CALL("TextureViewSetFormat", P(&view), NVN_FORMAT_RGBA8_SRGB);
    CALL("TextureViewSetTarget", P(&view), NVN_TEXTURE_TARGET_2D);
    CALL("TextureViewSetSwizzle", P(&view), 5, 4, 3, 2);
    CALL("TextureViewSetDepthStencilMode", P(&view), 0);
    OUTS("TextureViewGetLevels", &view, 2, 3);
    OUTS("TextureViewGetLayers", &view, 1, 2);
    OUTS("TextureViewGetFormat", &view, NVN_FORMAT_RGBA8_SRGB);
    OUTS("TextureViewGetTarget", &view, NVN_TEXTURE_TARGET_2D);
    OUTS("TextureViewGetSwizzle", &view, 5, 4, 3, 2);
    OUTS("TextureViewGetDepthStencilMode", &view, 0);
    same = view;
    IS(1, "TextureViewCompare", P(&view), P(&same));
    CALL("TextureViewSetLevels", P(&same), 2, 2);
    IS(0, "TextureViewCompare", P(&view), P(&same));
}

static void samplers(void) {
    NVNsamplerBuilder sb;
    NVNsampler s;
    CALL("SamplerBuilderSetDefaults", P(&sb));
    CALL("SamplerBuilderSetMinMagFilter", P(&sb), 5, 1);
    CALL("SamplerBuilderSetWrapMode", P(&sb), 1, 2, 4);
    CALL("SamplerBuilderSetCompare", P(&sb), 1, 3);
    floats(-2, 9.5f, 0), CALL("SamplerBuilderSetLodClamp", P(&sb));
    floats(0.25f, 0, 0), CALL("SamplerBuilderSetLodBias", P(&sb));
    floats(8, 0, 0), CALL("SamplerBuilderSetMaxAnisotropy", P(&sb));
    static const float border[4] = {0.5f, 1, 0, 0.25f};
    CALL("SamplerBuilderSetBorderColor", P(&sb), P(border));
    CHECK(CALL("SamplerInitialize", P(&s), P(&sb)) == 1, "no sampler");
    for (int built = 0; built < 2; built++) {
        const void *o = built ? (const void *)&s : &sb;
        char name[64];
#define OF(what) (snprintf(name, sizeof name, built ? "SamplerGet%s" : "SamplerBuilderGet%s", what), name)
        OUTS(OF("MinMagFilter"), o, 5, 1);
        OUTS(OF("WrapMode"), o, 1, 2, 4);
        OUTS(OF("Compare"), o, 1, 3);
        float clamp[2], colour[4];
        CALL(OF("LodClamp"), P(o), P(&clamp[0]), P(&clamp[1]));
        CHECK(clamp[0] == -2 && clamp[1] == 9.5f, "%s: %g to %g", name, clamp[0], clamp[1]);
        IS_FLOAT(0.25f, OF("LodBias"), P(o));
        IS_FLOAT(8, OF("MaxAnisotropy"), P(o));
        CALL(OF("BorderColor"), P(o), P(colour));
        CHECK(!memcmp(colour, border, sizeof border), "%s", name);
#undef OF
    }
    NVNsampler other;
    IS(1, "SamplerCompare", P(&s), P(&s));
    CALL("SamplerBuilderSetWrapMode", P(&sb), 1, 2, 3);
    CALL("SamplerInitialize", P(&other), P(&sb));
    IS(0, "SamplerCompare", P(&s), P(&other));
}

static void states(void) {
    NVNblendState blend;
    CALL("BlendStateSetDefaults", P(&blend));
    CALL("BlendStateSetBlendTarget", P(&blend), 3);
    CALL("BlendStateSetBlendFunc", P(&blend), 5, 6, 7, 8);
    CALL("BlendStateSetBlendEquation", P(&blend), 2, 3);
    IS(3, "BlendStateGetBlendTarget", P(&blend));
    OUTS("BlendStateGetBlendFunc", &blend, 5, 6, 7, 8);
    OUTS("BlendStateGetBlendEquation", &blend, 2, 3);
    NVNcolorState colour;
    CALL("ColorStateSetDefaults", P(&colour));
    CALL("ColorStateSetBlendEnable", P(&colour), 2, 0xffffff01);   // an NVNboolean is the low byte
    CALL("ColorStateSetBlendEnable", P(&colour), 3, 0xffffff00);
    IS(1, "ColorStateGetBlendEnable", P(&colour), 2);
    IS(0, "ColorStateGetBlendEnable", P(&colour), 3);
    NVNchannelMaskState mask;
    CALL("ChannelMaskStateSetDefaults", P(&mask));
    CALL("ChannelMaskStateSetChannelMask", P(&mask), 5, 1, 0, 0, 1);
    uint8_t on[4];
    CALL("ChannelMaskStateGetChannelMask", P(&mask), 5, P(&on[0]), P(&on[1]), P(&on[2]), P(&on[3]));
    CHECK(on[0] == 1 && !on[1] && !on[2] && on[3] == 1, "channel mask %d %d %d %d", on[0], on[1], on[2], on[3]);
    NVNdepthStencilState depth;
    CALL("DepthStencilStateSetDefaults", P(&depth));
    kept("DepthStencilState", &depth, "DepthTestEnable", 1);
    kept("DepthStencilState", &depth, "DepthWriteEnable", 0);
    kept("DepthStencilState", &depth, "DepthFunc", 7);
    kept("DepthStencilState", &depth, "StencilTestEnable", 1);
    CALL("DepthStencilStateSetStencilFunc", P(&depth), NVN_FACE_BACK, 4);
    IS(4, "DepthStencilStateGetStencilFunc", P(&depth), NVN_FACE_BACK);
    NVNpolygonState poly;
    CALL("PolygonStateSetDefaults", P(&poly));
    kept("PolygonState", &poly, "CullFace", 1);
    kept("PolygonState", &poly, "FrontFace", 1);
    kept("PolygonState", &poly, "PolygonMode", 1);
    kept("PolygonState", &poly, "PolygonOffsetEnables", 5);
    NVNmultisampleState ms;
    CALL("MultisampleStateSetDefaults", P(&ms));
    kept("MultisampleState", &ms, "Samples", 4);
    kept("MultisampleState", &ms, "AlphaToCoverageEnable", 1);
    kept("MultisampleState", &ms, "AlphaToCoverageDither", 1);
    kept("MultisampleState", &ms, "SampleLocationsEnable", 1);
    NVNvertexStreamState stream;
    CALL("VertexStreamStateSetDefaults", P(&stream));
    kept("VertexStreamState", &stream, "Stride", 28);
    kept("VertexStreamState", &stream, "Divisor", 2);
}

static void syncs(void) {
    NVNsync sync;
    CHECK(CALL("SyncInitialize", P(&sync), P(&device)) == 1, "no sync");
    CALL("QueueFenceSync", P(&queue), P(&sync), NVN_SYNC_CONDITION_ALL_GPU_COMMANDS_COMPLETE, 0);
    uint64_t r = CALL("SyncWait", P(&sync), 1000000);
    CHECK(r == NVN_SYNC_WAIT_RESULT_ALREADY_SIGNALED || r == NVN_SYNC_WAIT_RESULT_CONDITION_SATISFIED, "wait for a done sync: %llu", ULL(r));
    nvn_sync_fence((sync_t *)(void *)&sync, nvn_fence_last() + 1000);
    IS(NVN_SYNC_WAIT_RESULT_TIMEOUT_EXPIRED, "SyncWait", P(&sync), 1000000);
    CALL("SyncFinalize", P(&sync));
    CALL("EventSignal", P(&event), NVN_EVENT_SIGNAL_MODE_WRITE, 40);
    CALL("EventSignal", P(&event), NVN_EVENT_SIGNAL_MODE_ADD, 2);
    IS(42, "EventGetValue", P(&event));
    CHECK(*counter == 42, "the event's memory holds %u", *counter);
}

// ---- records
static void begin(NVNcommandBuffer *b, uint8_t *ctl, uint64_t ctl_size) {
    CALL("CommandBufferAddCommandMemory", P(b), P(&pool), 0x20000, 0x10000);
    CALL("CommandBufferAddControlMemory", P(b), P(ctl), ctl_size);
    CALL("CommandBufferBeginRecording", P(b));
}
static uint64_t end(NVNcommandBuffer *b) { return CALL("CommandBufferEndRecording", P(b)); }

static uint32_t ops_seen[OP_COUNT_];
// Runs one command alone in a recording and gives its record's payload. The next call ends that recording.
static const void *alone(uint32_t op, const char *name, int n, const uint64_t *rest) {
    static const uint64_t nothing[64];
    char full[64];
    uint64_t a[9] = {P(&cb)};
    memcpy(a + 1, rest, sizeof *rest * (size_t)n);
    snprintf(full, sizeof full, "CommandBuffer%s", name);
    cpu->x[30] = 0x1122334455ull;                 // where the game calls from; dispatches note it
    begin(&cb, control, 0x1000);
    call(full, n + 1, a);
    uint64_t handle = end(&cb);
    const op_hdr *h = nvn_op_first(handle);
    CHECK(h->op == OP_BEGIN, "%s: a recording starts with %s", name, nvn_op_name(h->op));
    h = nvn_op_next(h);
    int right = h->op == op && nvn_op_next(h)->op == OP_END && h->size % 8 == 0;
    CHECK(right, "%s: record %s of %u bytes, then %s; expected one %s", name, nvn_op_name(h->op), h->size,
          h->op == OP_END ? "nothing" : nvn_op_name(nvn_op_next(h)->op), nvn_op_name(op));
    ops_seen[op]++;
    return right ? nvn_op_payload(h) : nothing;
}
#define RECORDS(T, OP, name, args, ok) do { const uint64_t a_[] = {NVN_ARGS args}; \
    const T *p = alone(OP, name, (int)(sizeof a_ / 8), a_); (void)p; CHECK(ok, "%s: %s", name, #ok); } while (0)
#define NVN_ARGS(...) __VA_ARGS__

static void records(void) {
    const tex_t *tex = (const tex_t *)(const void *)&texture;
    const uint64_t at = P(memory) + DATA_AT;
    static const float f4[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    static const int32_t i4[4] = {1, 2, 30, 40};
    const NVNcopyRegion part = {1, 2, 0, 8, 16, 1};
    NVNtextureView view;
    CALL("TextureViewSetDefaults", P(&view));
    CALL("TextureViewSetFormat", P(&view), NVN_FORMAT_RGBA8_SRGB);
    NVNtexture other = texture;                  // another texture to the recordings, which go by the serial
    ((tex_t *)(void *)&other)->serial += 7000;
    const NVNtexture *targets[2] = {&texture, &texture};
    const NVNtextureView *views[2] = {NULL, &view};

    RECORDS(p_set_rt, OP_SET_RT, "SetRenderTargets", (2, P(targets), P(views), P(&texture), 0),
            p->n == 2 && p->color[0] == p->color[1] && p->color[0] != tex && p->color[0]->serial == tex->serial &&
            !p->has_cview[0] && p->has_cview[1] && p->cview[1].format == NVN_FORMAT_RGBA8_SRGB && p->depth && !p->has_dview);
    RECORDS(p_clear_color, OP_CLEAR_COLOR, "ClearColor", (1, P(f4), 15), p->index == 1 && p->mask == 15 && !memcmp(p->rgba, f4, 16));
    floats(0.5f, 0, 0);
    RECORDS(p_clear_ds, OP_CLEAR_DS, "ClearDepthStencil", (1, 7, 0xff),
            p->depth == 0.5f && p->depth_mask == 1 && p->stencil == 7 && p->stencil_mask == 0xff);
    RECORDS(p_clear_tex, OP_CLEAR_TEX, "ClearTexture", (P(&texture), P(&view), P(&part), P(f4), 3),
            p->tex->serial == tex->serial && p->has_view && !p->is_uint && p->r.width == 8 && p->mask == 3 && p->c.f[3] == 4);
    RECORDS(p_clear_tex, OP_CLEAR_TEX, "ClearTextureui", (P(&texture), 0, P(&part), P(i4), 3), !p->has_view && p->is_uint && p->c.u[2] == 30);
    RECORDS(p_viewports, OP_VIEWPORTS, "SetViewport", (1, 2, 30, 40), p->first == 0 && p->n == 1 && p->v[0][0] == 1 && p->v[0][3] == 40);
    RECORDS(p_viewports, OP_VIEWPORTS, "SetViewports", (3, 2, P(f4)), p->first == 3 && p->n == 2 && p->v[1][0] == 5 && p->v[1][3] == 8);
    RECORDS(p_scissor, OP_SCISSOR, "SetScissor", (1, 2, 30, 40), p->x == 1 && p->y == 2 && p->w == 30 && p->h == 40);
    RECORDS(p_scissor, OP_SCISSOR, "SetScissors", (0, 1, P(i4)), p->x == 1 && p->y == 2 && p->w == 30 && p->h == 40);
    floats(0.25f, 0.75f, 0);
    RECORDS(p_depth_range, OP_DEPTH_RANGE, "SetDepthRange", (0), p->n == 0.25f && p->f == 0.75f);
    RECORDS(p_depth_range, OP_DEPTH_RANGE, "SetDepthRanges", (0, 1, P(f4)), p->n == 1 && p->f == 2);

    NVNdepthStencilState depth;
    CALL("DepthStencilStateSetDefaults", P(&depth));
    CALL("DepthStencilStateSetDepthTestEnable", P(&depth), 1);
    static const struct { const char *name; int kind; size_t size; } state[] = {
        {"BindBlendState", NVN_STATE_BLEND, sizeof(blend_st)}, {"BindColorState", NVN_STATE_COLOR, sizeof(color_st)},
        {"BindChannelMaskState", NVN_STATE_CHMASK, sizeof(chmask_st)}, {"BindMultisampleState", NVN_STATE_MS, sizeof(ms_st)},
        {"BindPolygonState", NVN_STATE_POLY, sizeof(poly_st)}, {"BindDepthStencilState", NVN_STATE_DS, sizeof(ds_st)}};
    for (size_t i = 0; i < sizeof state / sizeof *state; i++)
        RECORDS(p_bind_state, OP_BIND_STATE, state[i].name, (P(f4)), p->kind == state[i].kind && !memcmp(p->bytes, f4, state[i].size));
    floats(3, 0, 0);
    RECORDS(p_bind_state, OP_BIND_STATE, "SetPointSize", (0), p->kind == NVN_STATE_POINT_SIZE && *(const float *)(const void *)p->bytes == 3);
    RECORDS(p_flag, OP_DEPTH_CLAMP, "SetDepthClamp", (0x101), p->value == 1);
    RECORDS(p_flag, OP_RENDER_ENABLE, "SetRenderEnable", (0x100), p->value == 0);
    RECORDS(p_flag, OP_RASTER_DISCARD, "SetRasterizerDiscard", (1), p->value == 1);
    RECORDS(p_render_cond, OP_RENDER_COND, "SetRenderEnableConditional", (1, at), p->mode == 1 && p->addr == at);
    RECORDS(p_prim_restart, OP_PRIM_RESTART, "SetPrimitiveRestart", (1, 0xffff), p->enable == 1 && p->index == 0xffff);
    RECORDS(p_blend_color, OP_BLEND_COLOR, "SetBlendColor", (P(f4)), !memcmp(p->rgba, f4, 16));
    RECORDS(p_stencil, OP_STENCIL, "SetStencilValueMask", (3, 0x55), p->face == 3 && p->which == 0 && p->value_mask == 0x55);
    RECORDS(p_stencil, OP_STENCIL, "SetStencilMask", (1, 0x66), p->face == 1 && p->which == 1 && p->mask == 0x66);
    RECORDS(p_stencil, OP_STENCIL, "SetStencilRef", (2, 0x77), p->face == 2 && p->which == 2 && p->ref == 0x77);
    floats(1.5f, -2, 0.5f);
    RECORDS(p_poly_offset, OP_POLY_OFFSET, "SetPolygonOffsetClamp", (0), p->factor == 1.5f && p->units == -2 && p->clamp == 0.5f);

    // A program of a fragment and a vertex stage, in that order; the control section says which is which.
    static uint8_t fragment[0x800], vertex[0x800];
    const uint32_t kinds[] = {NVN_SHADER_STAGE_FRAGMENT, NVN_SHADER_STAGE_VERTEX}, length = 0x140;
    memcpy(fragment + 0x714, &kinds[0], 4);
    memcpy(vertex + 0x714, &kinds[1], 4);
    memcpy(vertex + 0x704, &length, 4);
    const NVNshaderData stages[2] = {{.data = at, .control = fragment}, {.data = at + 0x100, .control = vertex}};
    NVNprogram program;
    CHECK(CALL("ProgramInitialize", P(&program), P(&device)) == 1, "no program");
    IS(1, "ProgramSetShaders", P(&program), 2, P(stages));
    RECORDS(p_bind_program, OP_BIND_PROGRAM, "BindProgram", (P(&program), 0x1f),
            (const void *)p->prog == &program && p->serial == p->prog->serial && p->stages == 0x1f && p->st[0].ctl == vertex &&
            P(p->st[0].code) == at + 0x100 && p->st[0].len == length && p->st[1].ctl == fragment && !p->st[2].ctl);
    CALL("ProgramFinalize", P(&program));

    static const uint32_t attributes[2] = {0x1234, 0x5678}, streams[4] = {28, 0, 32, 1};
    const NVNbufferRange ranges[2] = {{at, 0x100}, {at + 0x200, 0x80}};
    static uint64_t handles[4] = {0x100001, 0x200002, 0x300003, 0x400004};
    RECORDS(p_bind_vattr, OP_BIND_VATTR, "BindVertexAttribState", (2, P(attributes)), p->n == 2 && p->st[1] == 0x5678);
    RECORDS(p_bind_vstream, OP_BIND_VSTREAM, "BindVertexStreamState", (2, P(streams)), p->n == 2 && p->st[1].stride == 32 && p->st[1].divisor == 1);
    RECORDS(p_bind_vbuf, OP_BIND_VBUF, "BindVertexBuffer", (4, at, 0x40), p->first == 4 && p->n == 1 && p->r[0].address == at && p->r[0].size == 0x40);
    RECORDS(p_bind_vbuf, OP_BIND_VBUF, "BindVertexBuffers", (1, 2, P(ranges)), p->first == 1 && p->n == 2 && p->r[1].address == at + 0x200);
    RECORDS(p_bind_buf, OP_BIND_UBO, "BindUniformBuffer", (1, 5, at, 0x90), p->stage == 1 && p->index == 5 && p->addr == at && p->size == 0x90);
    RECORDS(p_bind_buf, OP_BIND_UBO, "BindUniformBuffers", (0, 7, 1, P(ranges)), p->index == 7 && p->addr == at && p->size == 0x100);
    RECORDS(p_bind_buf, OP_BIND_SSBO, "BindStorageBuffer", (5, 6, at, 0x90), p->stage == 5 && p->index == 6 && p->size == 0x90);
    static const struct { const char *one, *many, *deferred; uint32_t op; } bind[] = {
        {"BindTexture", "BindTextures", "BindTexturesDeferred", OP_BIND_TEX}, {"BindImage", "BindImages", "BindImagesDeferred", OP_BIND_IMG},
        {"BindSeparateTexture", "BindSeparateTextures", "BindSeparateTexturesDeferred", OP_BIND_TEX},
        {"BindSeparateSampler", "BindSeparateSamplers", "BindSeparateSamplersDeferred", OP_BIND_SAMP}};
    for (size_t i = 0; i < sizeof bind / sizeof *bind; i++) {
        RECORDS(p_bind_handles, bind[i].op, bind[i].one, (1, 3, 0x9abc), p->stage == 1 && p->first == 3 && p->n == 1 && !p->src && p->h[0] == 0x9abc);
        RECORDS(p_bind_handles, bind[i].op, bind[i].many, (0, 2, 4, P(handles)), p->first == 2 && p->n == 4 && !p->src && !memcmp(p->h, handles, 32));
        RECORDS(p_bind_handles, bind[i].op, bind[i].deferred, (0, 2, 4, P(handles)), p->n == 4 && p->src == P(handles));
    }
    NVNtexturePool tp;
    NVNsamplerPool sp;
    RECORDS(p_set_pool, OP_SET_TEX_POOL, "SetTexturePool", (P(&tp)), (const void *)p->pool == &tp);
    RECORDS(p_set_pool, OP_SET_SAMP_POOL, "SetSamplerPool", (P(&sp)), (const void *)p->pool == &sp);

    RECORDS(p_draw, OP_DRAW, "DrawArrays", (4, 10, 6), p->prim == 4 && p->first == 10 && p->count == 6 && p->instances == 1 && !p->base_instance);
    RECORDS(p_draw, OP_DRAW, "DrawArraysInstanced", (5, 0, 4, 2, 100), p->prim == 5 && p->base_instance == 2 && p->instances == 100);
    RECORDS(p_draw_idx, OP_DRAW_IDX, "DrawElements", (4, 1, 36, at), p->itype == 1 && p->count == 36 && p->ibuf == at && !p->base_vertex);
    RECORDS(p_draw_idx, OP_DRAW_IDX, "DrawElementsBaseVertex", (4, 1, 36, at, (uint32_t)-5), p->base_vertex == -5 && p->instances == 1);
    RECORDS(p_draw_idx, OP_DRAW_IDX, "DrawElementsInstanced", (4, 1, 36, at, 5, 6, 7), p->base_vertex == 5 && p->base_instance == 6 && p->instances == 7);
    RECORDS(p_draw_idx_ind, OP_DRAW_IDX_IND, "DrawElementsIndirect", (4, 2, at, at + 64), p->itype == 2 && p->ibuf == at && p->ind == at + 64);
    RECORDS(p_dispatch, OP_DISPATCH, "DispatchCompute", (8, 9, 10), p->x == 8 && p->y == 9 && p->z == 10 && p->caller == 0x1122334455ull);
    RECORDS(p_dispatch_ind, OP_DISPATCH_IND, "DispatchComputeIndirect", (at), p->ind == at && p->caller == 0x1122334455ull);

    RECORDS(p_copy_b2t, OP_COPY_B2T, "CopyBufferToTexture", (at, P(&texture), P(&view), P(&part), 2),
            p->src == at && p->tex->serial == tex->serial && p->has_view && p->r.height == 16 && p->flags == 2);
    RECORDS(p_copy_b2t, OP_COPY_T2B, "CopyTextureToBuffer", (P(&texture), 0, P(&part), at, 0), p->src == at && !p->has_view && p->r.xoffset == 1);
    RECORDS(p_copy_t2t, OP_COPY_T2T, "CopyTextureToTexture", (P(&texture), 0, P(&part), P(&other), P(&view), P(&part), 1),
            p->src->serial == tex->serial && p->dst->serial == tex->serial + 7000 && !p->has_sv && p->has_dv && p->sr.width == 8 && p->dr.yoffset == 2 && p->flags == 1);
    RECORDS(p_copy_t2t, OP_COPY_T2T, "Downsample", (P(&texture), P(&texture)), p->sr.width == 64 && p->dr.height == 64);
    RECORDS(p_copy_stride, OP_COPY_STRIDE, "SetCopyRowStride", (256), p->stride == 256);
    RECORDS(p_copy_b2b, OP_COPY_B2B, "CopyBufferToBuffer", (at, at + 0x100, 0x40, 0), p->src == at && p->dst == at + 0x100 && p->size == 0x40);
    RECORDS(p_clear_buf, OP_CLEAR_BUF, "ClearBuffer", (at, 0x80, 0xaabbccdd), p->addr == at && p->size == 0x80 && p->value == 0xaabbccdd);
    RECORDS(p_clear_buf, OP_CLEAR_BUF, "ReportValue", (99, at), p->addr == at && p->size == 4 && p->value == 99);
    RECORDS(p_update_ub, OP_UPDATE_UB, "UpdateUniformBuffer", (at, 0x1000, 0x20, 12, P(f4)), p->dst == at + 0x20 && p->size == 12 && !memcmp(p->data, f4, 12));
    RECORDS(p_barrier, OP_BARRIER, "Barrier", (0x15), p->bits == 0x15);
    RECORDS(p_signal_event, OP_SIGNAL_EVENT, "SignalEvent", (P(&event), NVN_EVENT_SIGNAL_MODE_ADD, 0, 0, 5), p->val == counter && p->mode == NVN_EVENT_SIGNAL_MODE_ADD && p->value == 5);
    RECORDS(p_reset_counter, OP_RESET_COUNTER, "ResetCounter", (1), p->type == 1);
    RECORDS(p_report_counter, OP_REPORT_COUNTER, "ReportCounter", (0, at), p->type == 0 && p->addr == at);
    NVNsync sync;
    RECORDS(p_fence_sync, OP_FENCE_SYNC, "FenceSync", (P(&sync), 0, 0), (const void *)p->sync == &sync);
    for (uint32_t op = OP_CALL + 1; op < OP_COUNT_; op++) CHECK(ops_seen[op], "no command here records %s", nvn_op_name(op));
    CHECK(!strcmp(nvn_op_name(OP_DRAW_IDX), "DRAW_IDX") && !strcmp(nvn_op_name(OP_COUNT_), "?"), "names of ops");

    // The copy of a texture in a recording outlives the texture, and is freed a while after the recording.
    uint64_t live, freed, live_after, freed_after;
    begin(&cb, control, 0x1000);
    end(&cb);
    nvn_pins_sweep(nvn_submit_count() + 3 * NVN_PIN_AGE, NULL, 0);
    nvn_pins_stats(&live, &freed);
    NVNtexture passing;
    NVNtextureBuilder tb;
    CALL("TextureBuilderSetDefaults", P(&tb));
    CALL("TextureBuilderSetSize2D", P(&tb), 16, 16);
    CALL("TextureBuilderSetFormat", P(&tb), NVN_FORMAT_RGBA8);
    CALL("TextureBuilderSetStorage", P(&tb), P(&pool), 0x8000);
    CALL("TextureInitialize", P(&passing), P(&tb));
    const uint64_t a[] = {P(&passing), 0, P(&part), P(f4), 15};
    const tex_t *copy = ((const p_clear_tex *)alone(OP_CLEAR_TEX, "ClearTexture", 5, a))->tex;
    CALL("TextureFinalize", P(&passing));
    memset(&passing, 0xee, sizeof passing);
    CHECK(copy && copy->d.width == 16, "a recording's copy of a texture that ended");
    nvn_pins_sweep(nvn_submit_count() + 6 * NVN_PIN_AGE, NULL, 0);
    nvn_pins_stats(&live_after, &freed_after);
    CHECK(live_after == live + 1 && freed_after == freed, "%llu texture copies while a recording has one more than %llu", ULL(live_after), ULL(live));
    begin(&cb, control, 0x1000);
    end(&cb);
    uint64_t gone = nvn_submit_count();
    nvn_pins_sweep(gone + NVN_PIN_AGE - 1, NULL, 0);
    nvn_pins_stats(&live_after, &freed_after);
    CHECK(live_after == live + 1, "a texture copy is freed before its time");
    nvn_pins_sweep(gone + 2 * NVN_PIN_AGE + 1, &copy, 1);
    nvn_pins_stats(&live_after, &freed_after);
    CHECK(live_after == live + 1, "a texture copy the replay keeps is freed");
    nvn_pins_sweep(gone + 4 * NVN_PIN_AGE, NULL, 0);
    nvn_pins_stats(&live_after, &freed_after);
    CHECK(live_after == live && freed_after == freed + 1, "%llu texture copies are left, %llu before", ULL(live_after), ULL(live));
}

// ---- effects
static void submit(uint64_t handle) { CALL("QueueSubmitCommands", P(&queue), 1, P(&handle)); }

static void effects(void) {
    uint32_t *w = (uint32_t *)(void *)(memory + DATA_AT);
    const uint64_t at = P(w);
    static const uint32_t first[4] = {10, 20, 30, 40}, second[2] = {50, 60};
    memset(w, 0, 0x400);
    *counter = 5;
    begin(&cb, control, 0x1000);
    CALL("CommandBufferUpdateUniformBuffer", P(&cb), at, 0x100, 0, 16, P(first));
    CALL("CommandBufferCopyBufferToBuffer", P(&cb), at, at + 0x100, 16, 0);      // has the first values
    CALL("CommandBufferUpdateUniformBuffer", P(&cb), at, 0x100, 4, 8, P(second));
    CALL("CommandBufferClearBuffer", P(&cb), at + 0x200, 12, 0x01010101);
    CALL("CommandBufferReportCounter", P(&cb), NVN_COUNTER_TYPE_TIMESTAMP, at + 0x300);
    CALL("CommandBufferSignalEvent", P(&cb), P(&event), NVN_EVENT_SIGNAL_MODE_ADD, 0, 0, 3);
    NVNsync sync;
    CALL("SyncInitialize", P(&sync), P(&device));
    CALL("CommandBufferFenceSync", P(&cb), P(&sync), 0, 0);
    uint64_t handle = end(&cb);
    CHECK(!w[0] && !w[64] && !w[128] && *counter == 5, "recording wrote to memory");
    uint64_t before = nvn_submit_count();
    submit(handle);
    CHECK(nvn_submit_count() == before + 1, "submits are not counted");
    CHECK(w[0] == 10 && w[1] == 50 && w[2] == 60 && w[3] == 40, "uniform updates: %u %u %u %u", w[0], w[1], w[2], w[3]);
    CHECK(!memcmp(w + 64, first, 16), "a copy between two updates: %u %u %u %u", w[64], w[65], w[66], w[67]);
    CHECK(w[128] == 0x01010101 && w[130] == 0x01010101 && !w[131], "buffer fill");
    CHECK(((const NVNcounterData *)(const void *)(w + 192))->timestamp, "no timestamp");
    CHECK(*counter == 8, "event value %u", *counter);
    const sync_t *s = (const sync_t *)(const void *)&sync;
    CHECK(s->fenced == 1 && s->fence == nvn_fence_last(), "a recorded sync has fence %llu of %llu", ULL(s->fence), ULL(nvn_fence_last()));
    submit(handle);
    CHECK(*counter == 11, "event value %u after a second submit", *counter);

    // Uniform buffer binds in replay order, through a call by reference.
    static const uint8_t large[0x400];
    NVNcommandBuffer outer;
    nvn_rec_force(1, 0, 0);
    CALL("CommandBufferInitialize", P(&outer), P(&device));
    begin(&cb, control, 0x1000);
    CALL("CommandBufferBindUniformBuffer", P(&cb), 0, 2, at + 0x100, 0x10);
    CALL("CommandBufferUpdateUniformBuffer", P(&cb), at, 0x1000, 0, sizeof large, P(large));   // worth a call
    handle = end(&cb);
    begin(&outer, control + 0x1000, 0x1000);
    CALL("CommandBufferBindUniformBuffer", P(&outer), 0, 1, at, 0x10);
    CALL("CommandBufferCallCommands", P(&outer), 1, P(&handle));
    CALL("CommandBufferBindUniformBuffer", P(&outer), 0, 3, at + 0x200, 0x10);
    handle = end(&outer);
    const p_bind_buf *binds;
    uint32_t n = 0;
    nvn_submit_ubo_log(1);
    submit(handle);
    CHECK(nvn_submit_ubo_binds(&handle, 1, &binds, &n) && n == 3 && binds[0].index == 1 && binds[1].index == 2 && binds[2].index == 3,
          "%u uniform buffer binds listed, expected 3", n);
    CHECK(!nvn_submit_ubo_binds(&handle, 1, &binds, &n), "the list is given out twice");
    nvn_submit_ubo_log(0);
    nvn_rec_force(0, 0, 0);
    CALL("CommandBufferFinalize", P(&outer));
}

// The handles of deferred binds are those the array holds at the submit. While an earlier submission waits for the
// replay thread, it keeps the ones it had.
static void deferred(void) {
    static uint64_t array[2] = {1, 2};
    nvn_rec_counts start, before, after;
    CALL("CommandBufferAddControlMemory", P(&cb), P(control), 0x10000);
    nvn_rec_stats(&start);
    begin(&cb, control, 0x1000);
    CALL("CommandBufferBindTexturesDeferred", P(&cb), 0, 0, 2, P(array));
    uint64_t handle = end(&cb), first, second, third;
#define HANDLE_0(of) (((const p_bind_handles *)nvn_op_payload(nvn_op_next(nvn_op_first(of))))->h[0])
    array[0] = 3;
    submit(handle);
    CHECK(HANDLE_0(handle) == 3, "a deferred bind has handle %llu", ULL(HANDLE_0(handle)));

    NVNcommandBuffer into;                       // a copy of it reads the array as well
    CALL("CommandBufferInitialize", P(&into), P(&device));
    begin(&into, control + 0x2000, 0x1000);
    CALL("CommandBufferCopyCommands", P(&into), 1, P(&handle));
    first = end(&into);
    array[0] = 6;
    submit(first);
    CHECK(HANDLE_0(first) == 6 && HANDLE_0(handle) == 3, "a deferred bind copied along has handle %llu", ULL(HANDLE_0(first)));
    CALL("CommandBufferFinalize", P(&into));

    nvn_rec_force(0, 0, 1);                      // from here on a recording read after its end is a mismatch
    nvn_rec_hold_replay(1);
    array[0] = 4;
    nvn_submit_prepare_async(&handle, &first, 1);
    array[0] = 5;
    nvn_submit_prepare_async(&handle, &second, 1);
    CHECK(first != second && HANDLE_0(first) == 4 && HANDLE_0(second) == 5, "two waiting submissions have handles %llu and %llu",
          ULL(HANDLE_0(first)), ULL(HANDLE_0(second)));
    begin(&cb, control, 0x1000);                 // the game reuses the memory while both still wait
    CHECK(!nvn_handle_live(handle), "a handle lives on after its memory was added again");
    nvn_rec_stats(&before);
    nvn_rec_check(first);
    nvn_rec_check(second);
    nvn_rec_stats(&after);
    CHECK(after.mismatches == before.mismatches && HANDLE_0(first) == 4 && HANDLE_0(second) == 5, "a waiting submission lost its records");
    CALL("CommandBufferBindTexturesDeferred", P(&cb), 0, 0, 2, P(array));
    handle = end(&cb);
    nvn_rec_hold_replay(0);
    nvn_submit_prepare_async(&handle, &third, 1);
    CHECK(third == handle, "a recording no submission waits with was copied");
    CALL("CommandBufferAddControlMemory", P(&cb), P(control), 0x10000);
    static const uint64_t none[1];
    nvn_submit_prepare_async(none, &third, 0);   // lets go of what the replay is done with
    nvn_rec_stats(&after);
    uint64_t made = after.handed + after.copied + after.clones - start.handed - start.copied - start.clones;
    CHECK(made == 4 && after.freed - start.freed == made, "%llu recordings made, %llu freed", ULL(made), ULL(after.freed - start.freed));
    nvn_rec_force(0, 0, 0);
#undef HANDLE_0
}

// ---- recordings
static uint64_t random_state;
static uint32_t below(uint32_t n) {
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return (uint32_t)(random_state >> 24) % n;
}

// Command buffers record into slots of control memory. A slot's recordings end when it is added again.
enum { WRITERS = 5, PLACES = 24, PLACE = 0x400, HANDLES = 64 };
typedef struct { uint64_t handle; uint32_t adds, deep; int place; } Made;
static void model(int by_ref, int hand_over, uint64_t seed) {
    static NVNcommandBuffer writer[WRITERS];
    static Made made[HANDLES], now[WRITERS];
    static uint32_t filler[256];
    int nmade = 0, recording[WRITERS] = {0}, taken[PLACES] = {0};
    uint32_t total = 0;
    nvn_rec_counts before, after;
    nvn_rec_force(by_ref, hand_over, 1);
    CALL("CommandBufferAddControlMemory", P(&cb), P(control), 0x10000);   // ends what the parts before left
    nvn_rec_stats(&before);
    random_state = seed;
    memset(now, 0, sizeof now);
    for (int i = 0; i < WRITERS; i++) {
        CALL("CommandBufferInitialize", P(&writer[i]), P(&device));
        now[i].place = -1;
    }
    *counter = 0;
    for (int step = 0; step < 6000; step++) {
        int i = (int)below(WRITERS);
        uint64_t b = P(&writer[i]);
        if (!recording[i]) {
            int place = (int)below(PLACES);
            if (taken[place]) continue;          // another writer's
            if (now[i].place >= 0) taken[now[i].place] = 0;
            taken[place] = 1;
            for (int k = 0; k < nmade; k++)
                if (made[k].place == place) made[k--] = made[--nmade];
            begin(&writer[i], control + 0x1000 + place * PLACE, PLACE);
            recording[i] = 1;
            now[i] = (Made){.place = place};
            continue;
        }
        uint32_t what = below(20);
        if (what < 8) {
            uint32_t add = below(100);
            CALL("CommandBufferSignalEvent", b, P(&event), NVN_EVENT_SIGNAL_MODE_ADD, 0, 0, add);
            now[i].adds += add;
        } else if (what < 11) {                  // makes some large enough to go by reference or fill a block
            uint32_t n = below(20) ? 1 : 100 + below(900);   // now and then enough to fill a block
            for (uint32_t size = n > 1 ? 1000 : 4 * below(256); n; n--)
                CALL("CommandBufferUpdateUniformBuffer", b, P(memory) + DATA_AT, 0x1000, 0, size, P(filler));
        } else if (what == 11) {
            const NVNtexture *t = &texture;
            CALL("CommandBufferSetRenderTargets", b, 1, P(&t), 0, 0, 0);
        } else if (what < 15 && nmade) {
            const Made *m = &made[below((uint32_t)nmade)];
            if (m->deep > 40 || m->adds > 1u << 24 || nvn_handle_bytes(m->handle) > 200000) continue;
            const uint64_t handles[2] = {m->handle, m->handle};
            uint32_t n = 1 + below(2);
            CALL(what < 14 ? "CommandBufferCallCommands" : "CommandBufferCopyCommands", b, n, P(handles));
            now[i].adds += n * m->adds;
            if (now[i].deep <= m->deep) now[i].deep = m->deep + 1;
        } else if (what == 15 && !below(4)) {    // thrown away: what it called has to survive that, and end some time
            CALL("CommandBufferInitialize", b, P(&device));
            recording[i] = 0;
        } else if (what == 16 && nmade < HANDLES) {
            now[i].handle = end(&writer[i]);
            made[nmade++] = now[i];
            recording[i] = 0;
        } else if (nmade) {
            const Made *m = &made[below((uint32_t)nmade)];
            submit(m->handle);
            total += m->adds;
            if (*counter == total) continue;
            CHECK(0, "seed %llu step %d: event value %u, expected %u", ULL(seed), step, *counter, total);
            total = *counter;
        }
    }
    checks++;
    for (int i = 0; i < WRITERS; i++) CALL("CommandBufferFinalize", P(&writer[i]));
    CALL("CommandBufferAddControlMemory", P(&cb), P(control + 0x1000), PLACES * PLACE);   // ends all there is
    for (int k = 0; k < nmade; k++) CHECK(!nvn_handle_live(made[k].handle), "a recording outlives its memory");
    CALL("CommandBufferInitialize", P(&cb), P(&device));
    nvn_rec_stats(&after);
    uint64_t begun = after.handed + after.copied + after.clones - before.handed - before.copied - before.clones;
    CHECK(begun == after.freed - before.freed, "%llu recordings made, %llu freed", ULL(begun), ULL(after.freed - before.freed));
    CHECK(after.mismatches == before.mismatches, "%llu recordings changed after they were made", ULL(after.mismatches - before.mismatches));
    CHECK((after.called > before.called) == by_ref, "%llu calls by reference", ULL(after.called - before.called));
    CHECK((after.handed > before.handed) == hand_over, "%llu blocks handed over", ULL(after.handed - before.handed));
    nvn_rec_force(0, 0, 0);
}

static void change_is_noticed(void) {            // the check mode itself: a recording is overwritten
    nvn_rec_counts before, after;
    nvn_rec_force(1, 0, 1);
    begin(&cb, control, 0x1000);
    CALL("CommandBufferBarrier", P(&cb), 1);
    uint64_t handle = end(&cb);
    nvn_rec_stats(&before);
    p_barrier *p = (p_barrier *)(uintptr_t)nvn_op_payload(nvn_op_next(nvn_op_first(handle)));
    p->bits = 2;
    printf("(the next lines about a changed recording are part of the test)\n");
    submit(handle);
    p->bits = 1;
    nvn_rec_stats(&after);
    CHECK(after.mismatches > before.mismatches, "a changed recording goes unnoticed");
    nvn_rec_force(0, 0, 0);
}

// The game's own out-of-memory callback is not needed, but a command buffer without memory has to work, and the
// questions about memory have to add up.
static void command_memory(void) {
    NVNcommandBuffer b;
    CALL("CommandBufferInitialize", P(&b), P(&device));
    begin(&b, control, 0x1000);
    IS(0x10000, "CommandBufferGetCommandMemorySize", P(&b));
    IS(0x1000, "CommandBufferGetControlMemorySize", P(&b));
    uint64_t before = CALL("CommandBufferGetCommandMemoryUsed", P(&b));
    CALL("CommandBufferDrawArrays", P(&b), 4, 0, 3);
    uint64_t used = CALL("CommandBufferGetCommandMemoryUsed", P(&b));
    CHECK(used > before, "a draw uses no command memory");
    IS(0x10000 - used, "CommandBufferGetCommandMemoryFree", P(&b));
    IS(1, "CommandBufferIsRecording", P(&b));
    uint64_t handle = end(&b);
    IS(0, "CommandBufferIsRecording", P(&b));
    CHECK(handle && nvn_handle_live(handle), "no live recording");
    CALL("CommandBufferFinalize", P(&b));
    CHECK(nvn_handle_live(handle), "a recording ends with its command buffer");
}

// ---- the proc table
static void proc_table(void) {
    IS(nvn_proc_address("nvnBufferGetSize"), "DeviceGetProcAddress", P(&device), P("nvnBufferGetSize"));
    IS(0, "DeviceGetProcAddress", P(&device), P("nvnNoSuchProc"));
    CHECK(!nvn_proc_address("") && !nvn_proc_address(NULL), "an address without a name");
    uint64_t a = nvn_proc_address("nvnBufferGetSize"), b = nvn_proc_address("nvnBufferGetAddress");
    CHECK(a && b && a != b && !strcmp(hostfn_name(a), "nvn:nvnBufferGetSize"), "names of the addresses");
}

// ---- stops
#define CHILD "TOTK_PROBE_NVN_CHILD"
static const struct { const char *test, *says; } stops[] = {
    {"SyncGetNvRmSyncNVX", "NVN nvnSyncGetNvRmSyncNVX is not implemented"},
    {"CommandBufferDrawTexture", "NVN nvnCommandBufferDrawTexture is not implemented"},
    {"ended", "is not a live recording"},
    {"property", "unsupported NVN device property"},
};
static const char *child;
static void stop_here(Cpu *c) {
    cpu = c;
    set_up();
    if (!strcmp(child, "ended")) {
        begin(&cb, control, 0x1000);
        uint64_t handle = end(&cb);
        begin(&cb, control, 0x1000);
        submit(handle);
    } else if (!strcmp(child, "property")) CALL("DeviceGetInteger", P(&device), 0x7fff, P(&checks));
    else CALL(child, P(&device));
    printf("%s went on\n", child);
}
static void children(void) {
    static char out[16384];
    for (size_t i = 0; i < sizeof stops / sizeof *stops; i++) {
        out[0] = 0;
        int code = plat_run_self(CHILD, stops[i].test, out, sizeof out, 0);
        CHECK(code == 70 && strstr(out, stops[i].says), "%s: exit code %d, output: %s", stops[i].test, code, out);
    }
}

static void on_main(Cpu *c) {
    cpu = c;
    set_up();
    proc_table();
    device_and_memory();
    textures();
    samplers();
    states();
    syncs();
    records();
    effects();
    deferred();
    command_memory();
    for (int way = 0; way < 4; way++)
        for (uint64_t seed = 1; seed <= 3; seed++) model(way & 1, way >> 1, seed * 0x9e3779b97f4a7c15ull + (uint64_t)way);
    change_is_noticed();
    CALL("QueueFinish", P(&queue));
    CALL("QueueFinalize", P(&queue));
    CALL("DeviceFinalize", P(&device));
}

int probe_nvn(void) {
    ((RtConfig *)rt_config())->gpu = "null";     // chosen once, at the first object
    nvn_procs_register();
    hostfn_seal();
    child = getenv(CHILD);
    if (child && *child) {
        kern_run_on_guest_main(stop_here);
        return 0;
    }
    kern_run_on_guest_main(on_main);
    children();
    if (failed) printf("probe-nvn: FAILED, %d of %d checks\n", failed, checks);
    else printf("probe-nvn: passed (%d checks)\n", checks);
    return failed != 0;
}
