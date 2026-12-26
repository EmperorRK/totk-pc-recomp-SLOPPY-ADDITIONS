#include "memx.h"

#include "cfg.h"
#include "host.h"

int vk_memx_mode = -1;

void vk_memx_init(void) {
    if (vk_memx_mode >= 0) return;
    const char *v = cfg_value("TOTK_MEMX");
    int mode = !strcmp(v, "check") ? 2 : strcmp(v, "0") && strcmp(v, "off");
    __atomic_store_n(&vk_memx_mode, mode, __ATOMIC_RELAXED);
    rt_log("vk: inline compares and copies (TOTK_MEMX) %s", mode == 2 ? "check" : mode ? "on" : "off");
}

void vk_memx_bad(const char *file, int line, size_t n) {
    static uint64_t count;
    uint64_t nth = __atomic_add_fetch(&count, 1, __ATOMIC_RELAXED);
    if (nth <= 20 || nth % 100000 == 0)
        rt_log("vk: TOTK_MEMX check: %s:%d: %zu bytes compared inline and with memcmp differ (%llu so far)", file, line, n,
               (unsigned long long)nth);
}
