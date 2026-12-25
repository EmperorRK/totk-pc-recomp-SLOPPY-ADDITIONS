// The device, its queues' settings, shader programs, and the calls that only serve NVN's debugging tools.
#include <string.h>

#include "nvn_call.h"

#define DEVICE_MAGIC MAGIC('D', 'E', 'V', 0)
#define QUEUE_MAGIC MAGIC('Q', 'U', 'E', 'U')

uint64_t nvn_new_serial(void) {
    static uint64_t newest;
    return __atomic_add_fetch(&newest, 1, __ATOMIC_RELAXED);
}

// ---- device
// What a Switch answers to DeviceGetInteger, by property number. The game checks the version (55.15) and sizes its own
// memory by the rest, so these are the console's numbers whatever the PC could do.
static const int32_t device_info[] = {
    /* 00 version, uniform buffers  */ 55, 15, 14, 65536, 256,
    /* 05 colour, vertex, feedback  */ 8, 16, 4,
    /* 08 storage buffers, textures */ 16, 32,
    /* 0a counter, feedback, draws  */ 16, 4, 4, 4,
    /* 0e attributes, descriptors   */ 16, 32, 32, 256, 256,
    /* 13 command, control memory   */ 4, 8, 512, 256,
    /* 17 shader scratch memory     */ 2, 256, 4096, 131072,
    /* 1b anisotropy                */ 16,
    /* 1c compute group and count   */ 1536, 1024, 64, 1536, 65535, 65535, 65535,
    /* 23 images, descriptor pools  */ 8, 1048576, 4096,
    /* 26 viewports, object page    */ 16, 4096,
    /* 28 min/max, stencil8, ASTC   */ 1, 1, 1,
    /* 2b L2 cache, levels, layers  */ 262144, 15, 2048,
    /* 2e shader compiler versions  */ 1, 1, 14, 5,
    /* 32 raster: conservative, ... */ 1, 8, 8,
    /* 35 dispatch, ZCull, scratch  */ 4, 32, 128,
    /* 38 linear stride alignment   */ 32, 128,
    /* 3a pool pages                */ 65536, 1, 4,
    /* 3d largest textures          */ 16384, 134217728, 2048, 16384, 16384,
    /* 42 geometry, swizzle, ...    */ 1, 1, 1, 1,
    /* 46 present interval          */ 5,
    /* 47 features                  */ 1, 1, 1, 1, 1, 1,
    /* 4d sample table, code pad    */ 16, 1024,
    /* 4f patch size                */ 32,
    /* 50 queue command memory      */ 4096, 65536, 65536,
    /* 53 queue compute memory      */ 256, 16384, 262144,
    /* 56 queue flush, interlock    */ 4096, 1,
    /* 58 window textures           */ 4, 2,
    /* 5a debug layer               */ 0,
    /* 5b queue control memory      */ 4096, 16384, 4096,
    /* 5e separate bindings         */ 128, 4096,
};
_Static_assert(sizeof device_info / sizeof *device_info == 0x60, "a row above has a number too many or too few");

static int minus_w;   // the depth mode of the one device, read for each vertex shader the back end builds
int nvn_depth_minus_w(void) { return __atomic_load_n(&minus_w, __ATOMIC_RELAXED); }

NVN_CLEAR(nvnDeviceBuilderSetDefaults, dev_builder_t)
NVN_SET(nvnDeviceBuilderSetFlags, dev_builder_t, flags)
NVN_GET(nvnDeviceBuilderGetFlags, dev_builder_t, flags)

// NVNboolean nvnDeviceInitialize(NVNdevice *device, const NVNdeviceBuilder *builder)
NVN_PROC(nvnDeviceInitialize) {
    dev_t_ *d = ARG_OBJ(dev_t_);
    uint32_t flags = ((const dev_builder_t *)arg_p(c, 1))->flags;
    *d = (dev_t_){.magic = DEVICE_MAGIC, .flags = flags};
    NVN_LOG("DeviceInitialize %p flags %#x, back end %s", (void *)d, flags, gfx_backend()->name);
    ret_x(c, 1);
}
NVN_PROC(nvnDeviceFinalize) { ARG_OBJ(dev_t_)->magic = 0; }

// void nvnDeviceGetInteger(const NVNdevice *device, int property, int *value)
NVN_PROC(nvnDeviceGetInteger) {
    uint32_t what = ARG_U(1);
    if (what >= sizeof device_info / sizeof *device_info) rt_fatal("nvn: unsupported NVN device property %#x", what);
    OUT_I(2, device_info[what]);
    NVN_LOG("DeviceGetInteger %#x -> %d", what, device_info[what]);
}

NVN_GET(nvnDeviceGetDepthMode, dev_t_, depth_mode)
NVN_GET(nvnDeviceGetWindowOriginMode, dev_t_, origin)
NVN_PROC(nvnDeviceSetDepthMode) {
    uint32_t mode = ARG_U(1);
    ARG_OBJ(dev_t_)->depth_mode = mode;
    __atomic_store_n(&minus_w, mode == NVN_DEPTH_MODE_NEAR_IS_MINUS_W, __ATOMIC_RELAXED);
    NVN_LOG("depth range of clip space: %s", mode ? "0 to w" : "-w to w, vertex shaders move it to 0 to w");
}
NVN_PROC(nvnDeviceSetWindowOriginMode) {
    ARG_OBJ(dev_t_)->origin = ARG_U(1);
    NVN_LOG("window origin: %s left", ARG_U(1) ? "upper" : "lower");
}

// NVNtextureHandle nvnDeviceGetTextureHandle(const NVNdevice *device, int texture_id, int sampler_id). The replay takes
// the two apart again with NVN_HANDLE_TEX and NVN_HANDLE_SAMP.
NVN_PROC(nvnDeviceGetTextureHandle) {
    uint32_t tex = ARG_U(1), samp = ARG_U(2);
    if (tex >> 20 || samp >> 12) rt_fatal("nvn: texture handle ids out of range %d/%d", (int)tex, (int)samp);
    ret_x(c, tex | (uint64_t)samp << 20);
}
NVN_PROC(nvnDeviceGetTexelFetchHandle) {
    uint32_t tex = ARG_U(1);
    if (tex >> 20) rt_fatal("nvn: texel fetch id out of range %d", (int)tex);
    ret_x(c, tex);
}
// Handles of one descriptor alone: the id, a sampler's at the place it has in the combined handle.
NVN_PROC(nvnDeviceGetImageHandle) { ret_x(c, (int64_t)ARG_I(1)); }
NVN_PROC(nvnDeviceGetSeparateTextureHandle) { ret_x(c, (int64_t)ARG_I(1)); }
NVN_PROC(nvnDeviceGetSeparateSamplerHandle) { ret_x(c, (uint64_t)(int64_t)ARG_I(1) << 20); }

// Registering a clear colour lets the console clear faster. The answer "no room" is always allowed.
NVN_ZERO(nvnDeviceRegisterFastClearColor)
NVN_ZERO(nvnDeviceRegisterFastClearColori)
NVN_ZERO(nvnDeviceRegisterFastClearColorui)
NVN_ZERO(nvnDeviceRegisterFastClearDepth)
NVN_NOP(nvnDeviceFinalizeCommandHandle)   // a recording ends when its control memory is used again (nvn_recording.c)

// ---- time: the GPU counts the same 19.2 MHz ticks as the CPU; 625 ns are 12 of them
static uint64_t ns_of_ticks(uint64_t ticks) { return ticks / 12 * 625 + ticks % 12 * 625 / 12; }
NVN_PROC(nvnDeviceGetCurrentTimestampInNanoseconds) { ret_x(c, ns_of_ticks(rt_ticks())); }
// uint64_t nvnDeviceGetTimestampInNanoseconds(const NVNdevice *device, const NVNcounterData *report)
NVN_PROC(nvnDeviceGetTimestampInNanoseconds) {
    const NVNcounterData *report = arg_p(c, 1);
    ret_x(c, ns_of_ticks(vk_counter_timestamp((uintptr_t)report, report->timestamp)));
}

// ---- queues: one GPU queue, and none of the memory the game sizes here is ever used
NVN_PROC(nvnQueueBuilderSetDefaults) {
    queue_builder_t *b = ARG_OBJ(queue_builder_t);
    *b = (queue_builder_t){.dev = b->dev, .cmd_sz = 64 << 10, .comp_sz = 256 << 10, .ctl_sz = 16 << 10, .flush = 4 << 10};
}
NVN_SETP(nvnQueueBuilderSetDevice, queue_builder_t, dev)
NVN_SET(nvnQueueBuilderSetFlags, queue_builder_t, flags)
NVN_SET64(nvnQueueBuilderSetCommandMemorySize, queue_builder_t, cmd_sz)
NVN_SET64(nvnQueueBuilderSetComputeMemorySize, queue_builder_t, comp_sz)
NVN_SET64(nvnQueueBuilderSetControlMemorySize, queue_builder_t, ctl_sz)
NVN_SET64(nvnQueueBuilderSetCommandFlushThreshold, queue_builder_t, flush)
NVN_PROC(nvnQueueBuilderSetQueueMemory) {
    queue_builder_t *b = ARG_OBJ(queue_builder_t);
    b->mem = arg_p(c, 1);
    b->mem_sz = arg_x(c, 2);
}
NVN_GETP(nvnQueueBuilderGetDevice, queue_builder_t, dev)
NVN_GET(nvnQueueBuilderGetFlags, queue_builder_t, flags)
NVN_GET64(nvnQueueBuilderGetCommandMemorySize, queue_builder_t, cmd_sz)
NVN_GET64(nvnQueueBuilderGetComputeMemorySize, queue_builder_t, comp_sz)
NVN_GET64(nvnQueueBuilderGetControlMemorySize, queue_builder_t, ctl_sz)
NVN_GET64(nvnQueueBuilderGetCommandFlushThreshold, queue_builder_t, flush)
NVN_GETP(nvnQueueBuilderGetMemory, queue_builder_t, mem)
NVN_GET64(nvnQueueBuilderGetMemorySize, queue_builder_t, mem_sz)
NVN_PROC(nvnQueueBuilderGetQueueMemorySize) {
    const queue_builder_t *b = ARG_OBJ(queue_builder_t);
    uint64_t need = b->cmd_sz + b->comp_sz + b->ctl_sz;
    ret_x(c, need + (-need & 0xfff));   // whole 4 KiB pages
}
NVN_PROC(nvnQueueInitialize) {
    queue_t *q = ARG_OBJ(queue_t);
    *q = (queue_t){.magic = QUEUE_MAGIC, .dev = ((const queue_builder_t *)arg_p(c, 1))->dev};
    NVN_LOG("QueueInitialize %p", (void *)q);
    ret_x(c, 1);
}
NVN_PROC(nvnQueueFinalize) { ARG_OBJ(queue_t)->magic = 0; }
// NVNqueueGetErrorResult nvnQueueGetError(NVNqueue *queue, NVNqueueErrorInfo *info): a lost device ends the game elsewhere
NVN_PROC(nvnQueueGetError) {
    NVNqueueErrorInfo *info = arg_p(c, 1);
    if (info) *info = (NVNqueueErrorInfo){0};
    ret_x(c, NVN_QUEUE_GET_ERROR_RESULT_GPU_NO_ERROR);
}

// ---- programs
// NVNboolean nvnProgramInitialize(NVNprogram *program, NVNdevice *device)
NVN_PROC(nvnProgramInitialize) {
    *ARG_OBJ(prog_t) = (prog_t){.magic = NVN_PROG_MAGIC};
    ret_x(c, 1);
}
static void drop_shaders(prog_t *p) {
    if (!p->serial) return;
    gfx_backend()->program_release(p);
    p->serial = 0;
}
NVN_PROC(nvnProgramFinalize) {
    drop_shaders(ARG_OBJ(prog_t));
    ARG_OBJ(prog_t)->magic = 0;
}

// The two procs below differ in the array they take: entries of stride bytes that begin with an NVNshaderData.
static int set_shaders(Cpu *c, const char *proc, size_t stride) {
    prog_t *p = ARG_OBJ(prog_t);
    int n = ARG_I(1);
    const uint8_t *stages = arg_p(c, 2);
    if (n < 0 || n > (int)(sizeof p->sd / sizeof *p->sd) || (n && !stages)) {
        rt_log("nvn: %s with %d stages at %p", proc, n, (const void *)stages);
        return 0;
    }
    NVNshaderData sd[6];
    for (int i = 0; i < n; i++) {
        uint64_t rest = 0;
        memcpy(&sd[i], stages + i * stride, sizeof *sd);
        memcpy(&rest, stages + i * stride + sizeof *sd, stride - sizeof *sd);
        if (rest) rt_fatal("nvn: %s: unknown non-zero field %#llx in stage %d", proc, (unsigned long long)rest, i);
    }
    drop_shaders(p);
    p->nstage = (uint32_t)n;
    memcpy(p->sd, sd, sizeof *sd * (size_t)n);
    p->serial = nvn_new_serial();
    NVN_LOG("%s %p n=%d data0=%#llx", proc, (void *)p, n, n ? (unsigned long long)sd[0].data : 0ull);
    return 1;
}
// NVNboolean nvnProgramSetShaders(NVNprogram *program, int count, const NVNshaderData *stages)
NVN_PROC(nvnProgramSetShaders) {
    NVN_BLOCKING();
    ret_x(c, set_shaders(c, "ProgramSetShaders", sizeof(NVNshaderData)));
}
// The same with one more word per stage, which the game leaves 0.
NVN_PROC(nvnProgramSetShadersExt) {
    NVN_BLOCKING();
    ret_x(c, set_shaders(c, "ProgramSetShadersExt", sizeof(NVNshaderData) + 8));
}
NVN_PROC(nvnProgramGetSubtileSize) { (void)c, rt_fatal("nvn: nvnProgramGetSubtileSize: signature not identified"); }

// ---- debugging tools: nothing listens
// void nvnDeviceInstallDebugCallback(NVNdevice *device, callback, void *data, NVNboolean enable): kept, never called
NVN_PROC(nvnDeviceInstallDebugCallback) {
    dev_t_ *d = ARG_OBJ(dev_t_);
    d->dbg_cb = ARG_BOOL(3) ? arg_p(c, 1) : NULL;
    d->dbg_data = arg_p(c, 2);
}
NVN_ZERO(nvnDeviceIsExternalDebuggerAttached)
NVN_NOP(nvnDeviceSetAutomaticCheckpointsMask)
NVN_NOP(nvnDeviceSetDebugLabel)
NVN_NOP(nvnQueueSetDebugLabel)
NVN_NOP(nvnMemoryPoolSetDebugLabel)
NVN_NOP(nvnBufferSetDebugLabel)
NVN_NOP(nvnTexturePoolSetDebugLabel)
NVN_NOP(nvnSamplerPoolSetDebugLabel)
NVN_NOP(nvnTextureSetDebugLabel)
NVN_NOP(nvnSamplerSetDebugLabel)
NVN_NOP(nvnProgramSetDebugLabel)
NVN_NOP(nvnSyncSetDebugLabel)
NVN_NOP(nvnWindowSetDebugLabel)
NVN_NOP(nvnCommandBufferSetDebugLabel)
NVN_NOP(nvnCommandBufferPushDebugGroup)
NVN_NOP(nvnCommandBufferPushDebugGroupStatic)
NVN_NOP(nvnCommandBufferPushDebugGroupDynamic)
NVN_NOP(nvnCommandBufferPopDebugGroup)
NVN_NOP(nvnCommandBufferPopDebugGroupId)
NVN_NOP(nvnCommandBufferInsertDebugMarker)
NVN_NOP(nvnCommandBufferInsertDebugMarkerStatic)
NVN_NOP(nvnCommandBufferInsertDebugMarkerDynamic)
NVN_NOP(nvnCommandBufferInsertCheckpointStatic)
NVN_NOP(nvnCommandBufferInsertCheckpointDynamic)
