// The procs the game finds by name. It asks nvnBootstrapLoader once and nvnDeviceGetProcAddress for the rest, and calls
// what it gets; each proc therefore has an address of its own in the host function window (hostfn.c).
//
// The procs come from two places: the section every NVN_PROC adds itself to (nvn_call.h), and the list below of procs
// that exist on the console but do nothing here. Those have an address too, so asking for one is fine, and calling one
// ends the game with its name rather than going on with a wrong picture.
#include <stdlib.h>
#include <string.h>

#include "nvn_call.h"
#include "platform/platform.h"

#ifdef _WIN32
__attribute__((section(".nvp$a"), used)) static const NvnProc list_start[1];
__attribute__((section(".nvp$z"), used)) static const NvnProc list_stop[1];
#else
extern const NvnProc __start_totk_nvp[], __stop_totk_nvp[];
#define list_start __start_totk_nvp
#define list_stop __stop_totk_nvp
#endif

static const char *const missing[] = {
    // transform feedback, tessellation levels and subroutines: no shader of the game uses them
    "nvnCommandBufferBeginTransformFeedback", "nvnCommandBufferEndTransformFeedback",
    "nvnCommandBufferPauseTransformFeedback", "nvnCommandBufferResumeTransformFeedback",
    "nvnCommandBufferDrawTransformFeedback", "nvnCommandBufferBindTransformFeedbackBuffer",
    "nvnCommandBufferBindTransformFeedbackBuffers", "nvnCommandBufferSetInnerTessellationLevels",
    "nvnCommandBufferSetOuterTessellationLevels", "nvnCommandBufferSetProgramSubroutines",
    "nvnProgramSetSubroutineLinkage", "nvnProgramSetSampleShading",
    // draws, clears and copies no record exists for
    "nvnCommandBufferClearColori", "nvnCommandBufferClearColorui", "nvnCommandBufferClearTexturei",
    "nvnCommandBufferDrawArraysIndirect", "nvnCommandBufferDrawTexture",
    "nvnCommandBufferMultiDrawArraysIndirectCount", "nvnCommandBufferMultiDrawElementsIndirectCount",
    "nvnCommandBufferDownsampleTextureView", "nvnCommandBufferTiledDownsample",
    "nvnCommandBufferTiledDownsampleTextureView", "nvnCommandBufferResolveDepthBuffer",
    "nvnCommandBufferGetCopyRowStride", "nvnCommandBufferGetCopyImageStride", "nvnCommandBufferSetCopyImageStride",
    "nvnCommandBufferSetStencilCullCriteria", "nvnCommandBufferSetViewportSwizzles",
    "nvnCommandBufferBindCoverageModulationTable",
    // coverage modulation, coverage to colour, sample location grids
    "nvnMultisampleStateSetCoverageModulationMode", "nvnMultisampleStateSetCoverageToColorEnable",
    "nvnMultisampleStateSetCoverageToColorOutput", "nvnMultisampleStateSetSampleLocationsGridEnable",
    "nvnMultisampleStateGetSampleLocationsGrid",
    "nvnMultisampleStateGetCoverageModulationMode", "nvnMultisampleStateGetCoverageToColorEnable",
    "nvnMultisampleStateGetCoverageToColorOutput", "nvnMultisampleStateGetSampleLocationsGridEnable",
    // questions back about what was set
    "nvnBlendStateGetAdvancedNormalizedDst", "nvnBlendStateGetAdvancedOverlap", "nvnBlendStateGetAdvancedPremultipliedSrc",
    "nvnEventBuilderGetStorage", "nvnEventGetMemoryOffset", "nvnEventGetMemoryPool",
    "nvnTextureBuilderGetPackagedTextureLayout",
    // sharing objects with OpenGL and the driver's own interface, sparse layouts
    "nvnSyncCreateGLSync", "nvnSyncInitializeFromFencedGLSync", "nvnSyncGetNvRmSyncNVX",
    "nvnSyncInitializeFromNvRmSyncNVX", "nvnTextureGetNvRmSurfaceNVX", "nvnTextureBuilderGetGLTextureName",
    "nvnTextureBuilderSetGLTextureName", "nvnTextureBuilderGetSparseTileLayout", "nvnTextureGetSparseTileLayout",
    "nvnTextureBuilderGetRawStorageClass", "nvnTexturePoolRegisterImage", "nvnSamplerPoolRegisterSamplerBuilder",
    // queue waits and usage, debugging and driver caches
    "nvnQueueWaitSync", "nvnQueueGetTotalCommandMemoryUsed", "nvnQueueGetTotalComputeMemoryUsed",
    "nvnQueueGetTotalControlMemoryUsed", "nvnQueueResetMemoryUsageCounts", "nvnQueueBuilderGetQueuePriority",
    "nvnQueueBuilderSetQueuePriority", "nvnBufferGetDebugID", "nvnDeviceGenerateDebugDomainId",
    "nvnDeviceWalkDebugDatabase", "nvnDeviceSetIntermediateShaderCache", "nvnDeviceSetAutomaticCheckpointsByDebugGroup",
    "nvnDeviceSetAutomaticCheckpointsEnable", "nvnDeviceSetAutomaticCheckpointsSamplingInterval",
    "nvnDeviceSetCheckpointCallStacksEnable", "nvnDeviceSetCheckpointMaxCallStacksDepth",
};
enum { MISSING = sizeof missing / sizeof *missing };

// The host function table keeps "nvn:<proc>" for traces and crash reports; the proc's own name starts after the colon.
enum { PREFIX = 4 };
static void missing_proc(Cpu *c) {
    const char *name = hostfn_name(c->pc);
    rt_fatal("NVN %s is not implemented", name ? name + PREFIX : "proc");
}

typedef struct { const char *name; uint64_t addr; } Row;
static Row *rows;                                // by name; written once, before any guest thread runs
static size_t nrows;

static int by_name(const void *a, const void *b) { return strcmp(((const Row *)a)->name, ((const Row *)b)->name); }

static void add(const char *name, GuestFn fn) {
    size_t n = strlen(name) + 1;
    char *full = malloc(PREFIX + n);
    if (!full) rt_fatal("nvn: out of memory for the proc table");
    memcpy(full, "nvn:", PREFIX);
    memcpy(full + PREFIX, name, n);
    rows[nrows++] = (Row){full + PREFIX, hostfn_register(full, fn)};
}

void nvn_procs_register(void) {
    if (rows) return;
    const NvnProc *at = list_start, *stop = list_stop;
    __asm__("" : "+r"(at), "+r"(stop));          // two objects to the compiler, one array to the linker
    rows = malloc(sizeof *rows * ((size_t)(stop - at) + MISSING));
    if (!rows) rt_fatal("nvn: out of memory for the proc table");
    for (; at < stop; at++)
        if (at->name) add(at->name, at->fn);     // the linker may pad between two files' entries
    for (int i = 0; i < MISSING; i++) add(missing[i], missing_proc);
    qsort(rows, nrows, sizeof *rows, by_name);
    for (size_t i = 1; i < nrows; i++)
        if (!strcmp(rows[i - 1].name, rows[i].name)) rt_fatal("nvn: proc %s is defined twice", rows[i].name);
}

uint64_t nvn_proc_address(const char *name) {
    if (!name) return 0;
    Row want = {name, 0};
    const Row *r = nrows ? bsearch(&want, rows, nrows, sizeof *rows, by_name) : NULL;
    if (r) return r->addr;
    // The console answers NULL as well; the log names each unknown proc once.
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static char *told[32];
    plat_mutex_lock(&lock);
    int i = 0;
    while (i < 32 && told[i] && strcmp(told[i], name)) i++;
    int fresh = i < 32 && !told[i];
    if (fresh) {
        size_t n = strlen(name) + 1;
        if ((told[i] = malloc(n))) memcpy(told[i], name, n);
    }
    plat_mutex_unlock(&lock);
    if (fresh) rt_log("nvn: no such proc \"%s\", returning NULL", name);
    return 0;
}

// void *nvnDeviceGetProcAddress(const NVNdevice *device, const char *name)
NVN_PROC(nvnDeviceGetProcAddress) { ret_x(c, nvn_proc_address(arg_p(c, 1))); }

// Calls are counted for the statistics line, a thousand at a time per thread: every recording thread makes hundreds of
// thousands a second, and a shared counter would travel between their cores on each.
void nvn_count_call(uint8_t *seen, const char *name) {
    static _Thread_local uint32_t mine;
    if (++mine >= 1024) {
        __atomic_fetch_add(&gfx_counters.nvn_calls, mine, __ATOMIC_RELAXED);
        mine = 0;
    }
    if (__builtin_expect(!__atomic_load_n(seen, __ATOMIC_RELAXED), 0) && !__atomic_exchange_n(seen, 1, __ATOMIC_RELAXED)) {
        uint64_t n = __atomic_add_fetch(&gfx_counters.nvn_distinct, 1, __ATOMIC_RELAXED);
        NVN_LOG("first call %llu: %s", (unsigned long long)n, name);
    }
}
