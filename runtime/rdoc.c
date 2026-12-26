// RenderDoc captures of chosen frames, for debugging the renderer: TOTK_RDOC=<frame>[,<frame>...] captures them into
// TOTK_RDOC_DIR (build/captures). RenderDoc must be loaded before Vulkan starts; TOTK_RDOC_DLL says where it is when it
// is not found by itself.
//
// Its interface is a table of functions, stable by their place in it. Only the places used here are given a type, as
// RenderDoc's documentation of version 1.4.1 describes them, so its header is not needed.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"

enum { API_VERSION = 10401, FRAMES_MAX = 64 };

enum {   // places in the table
    SET_OPTION = 1, SET_PATH = 11, CAPTURE_COUNT = 13, CAPTURE_PATH = 14, BEGIN = 19, END = 21,
};
typedef uint32_t SetOption(int option, uint32_t value);
typedef void SetPath(const char *path_and_prefix);
typedef uint32_t CaptureCount(void);
typedef uint32_t CapturePath(uint32_t index, char *path, uint32_t *size, uint64_t *when);
typedef void Begin(void *device, void *window);
typedef uint32_t End(void *device, void *window);
#define CALL(type, place) ((type *)table[place])

static void **table;   // NULL: no captures this run
static uint64_t wanted[FRAMES_MAX];
static int wanted_n, capturing;

int rdoc_active(void) { return table != NULL; }

static void options(void) {
    static const struct { int id; const char *name; } on[] = {
        {12, "AllowUnsupportedVendorExtensions"},   // or it hides VK_EXT_external_memory_host, which the renderer needs
        {8, "RefAllResources"},
        {9, "SaveAllInitials"},
    };
    for (size_t i = 0; i < sizeof on / sizeof *on; i++)
        if (!CALL(SetOption, SET_OPTION)(on[i].id, 1)) rt_log("rdoc: it refused the option %s", on[i].name);
}

void rdoc_init(void) {
    const char *frames = cfg_get("TOTK_RDOC"), *lib = cfg_get("TOTK_RDOC_DLL"), *dir = cfg_get("TOTK_RDOC_DIR");
    if (!frames || !*frames) return;
    for (const char *at = frames; wanted_n < FRAMES_MAX; at++) {
        char *end;
        uint64_t frame = strtoull(at, &end, 10);
        if (end == at) break;
        wanted[wanted_n++] = frame;
        if (*(at = end) != ',') break;
    }
    if (!wanted_n) {
        rt_log("rdoc: TOTK_RDOC=%s has no frame numbers", frames);
        return;
    }
#ifdef _WIN32
    if (!lib || !*lib) lib = "C:/Program Files/RenderDoc/renderdoc.dll";
#else
    if (!lib || !*lib) lib = "librenderdoc.so";
#endif
    void *module = plat_lib_open(lib), *found = NULL;
    if (!module) {
        rt_log("rdoc: cannot load %s; set TOTK_RDOC_DLL", lib);
        return;
    }
    int (*get)(int version, void **out) = (int (*)(int, void **))plat_lib_sym(module, "RENDERDOC_GetAPI");
    if (!get || get(API_VERSION, &found) != 1 || !found) {
        rt_log("rdoc: RENDERDOC_GetAPI(1.4.1) failed");
        return;
    }
    char folder[PLAT_PATH_MAX], prefix[PLAT_PATH_MAX + 8];
    if (!plat_full_path(dir && *dir ? dir : "build/captures", folder, sizeof folder)) {
        rt_log("rdoc: TOTK_RDOC_DIR is no usable path; no captures");
        return;
    }
    table = found;
    options();
    plat_file_mkdir_p(folder);
    snprintf(prefix, sizeof prefix, "%s/totk", folder);
    CALL(SetPath, SET_PATH)(prefix);
    rt_log("rdoc: ready, %d frame(s), captures %s", wanted_n, folder);
}

// The renderer calls this once frame `frame` is shown and its queue is empty (vk_backend.c). A capture runs from here to
// the next call, so it holds one frame whole, its present too.
void rdoc_after_present(uint64_t frame) {
    if (!table) return;
    if (capturing) {
        char path[PLAT_PATH_MAX];
        uint32_t size = sizeof path;
        capturing = 0;
        int ok = CALL(End, END)(NULL, NULL) == 1;
        uint32_t n = CALL(CaptureCount, CAPTURE_COUNT)();
        if (ok && n && CALL(CapturePath, CAPTURE_PATH)(n - 1, path, &size, NULL))
            rt_log("rdoc: frame %llu captured: %s", (unsigned long long)frame, path);
        else
            rt_log("rdoc: frame %llu capture failed", (unsigned long long)frame);
    }
    for (int i = 0; i < wanted_n && !capturing; i++) capturing = wanted[i] == frame + 1;
    if (!capturing) return;
    CALL(Begin, BEGIN)(NULL, NULL);
    rt_log("rdoc: capture of frame %llu started", (unsigned long long)frame + 1);
}
