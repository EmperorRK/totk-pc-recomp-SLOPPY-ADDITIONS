// The PC as a bug report describes it (sysinfo.h). platform.h answers for the operating system, the game's own Vulkan
// device for the GPU.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#ifdef __x86_64__
#include <cpuid.h>
#endif

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "sysinfo.h"
#include "vk.h"

void sysinfo_cpu_name(char *out, size_t n) {
    char name[49] = "";
#ifdef __x86_64__
    enum { FIRST = 0x80000002, LAST = 0x80000004 };   // the leaves that hold the name, 16 characters each
    unsigned part[4];
    for (unsigned leaf = FIRST; leaf <= LAST && __get_cpuid(leaf, &part[0], &part[1], &part[2], &part[3]); leaf++)
        memcpy(name + 16 * (leaf - FIRST), part, 16);
#endif
    size_t from = strspn(name, " "), to = strlen(name);   // some CPUs pad it on either side
    while (to > from && name[to - 1] == ' ') to--;
    snprintf(out, n, "%.*s", (int)(to - from), name + from);
}

int sysinfo_log_folder(char *out, size_t n) {
    const char *log = rt_log_path();
    if (log) snprintf(out, n, "%s", log);
    else if (!plat_stderr_path(out, n) && !plat_exe_path(out, n)) return 0;
    char *sep = plat_last_sep(out);
    if (sep) *sep = 0;
    return sep != NULL;
}

// ---- the text
typedef struct { char *at, *end; } Text;   // *at is its 0; end is the end of the buffer

__attribute__((format(printf, 2, 3))) static void line(Text *t, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int len = vsnprintf(t->at, (size_t)(t->end - t->at), fmt, args);
    va_end(args);
    if (len > 0) t->at = len < t->end - t->at ? t->at + len : t->end - 1;
}

static void gpu_lines(Text *t) {
    const VkCtx *vk = vk_ctx();
    if (!vk) {
        line(t, "GPU: no Vulkan device yet\n");
        return;
    }
    VkPhysicalDeviceDriverProperties driver = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
    VkPhysicalDeviceProperties2 device = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &driver};
    vkGetPhysicalDeviceProperties2(vk->phys, &device);
    double own_memory = 0;
    for (const VkMemoryHeap *h = vk->mem_props.memoryHeaps, *end = h + vk->mem_props.memoryHeapCount; h < end; h++)
        if (h->flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) own_memory += (double)h->size;
    const VkPhysicalDeviceProperties *gpu = &device.properties;
    uint32_t api = gpu->apiVersion;
    line(t, "GPU: %s (vendor 0x%04x, device 0x%04x), %.1f GB device-local memory\n", gpu->deviceName, gpu->vendorID,
         gpu->deviceID, own_memory / (1 << 30));
    line(t, "Driver: %s %s, driver version 0x%08x, Vulkan %u.%u.%u\n", driver.driverName, driver.driverInfo,
         gpu->driverVersion, VK_API_VERSION_MAJOR(api), VK_API_VERSION_MINOR(api), VK_API_VERSION_PATCH(api));
}

static void setting_line(const char *key, const char *value, int from_env, void *text) {
    if (from_env) line(text, "  TOTK_%s=%s (environment)\n", key, value);
    else line(text, "  %s = %s\n", key, value);
}

int sysinfo_text(char *buf, size_t n) {
    if (!n) return 0;
    Text t = {buf, buf + n};
    char os[256], cpu[64];
    float in_use, all, game;
    sysinfo_cpu_name(cpu, sizeof cpu);
    plat_mem_info(&in_use, &all, &game);
    line(&t, "TotK Recomp system info\n");
    line(&t, "OS: %s\n", plat_os_version(os, sizeof os) ? os : "unknown");
    line(&t, "CPU: %s, %u logical processors\n", *cpu ? cpu : "unknown", plat_cpu_count());
    if (all > 0) line(&t, "RAM: %.1f GB, %.1f GB in use, the game %.1f GB\n", all / 1024, in_use / 1024, game / 1024);
    gpu_lines(&t);
    line(&t, "Settings with a value:\n");
    const char *before = t.at;
    cfg_each_active(setting_line, &t);
    if (t.at == before) line(&t, "  none\n");
    return (int)(t.at - buf);
}
