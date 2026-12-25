// How busy the machine is, on Linux (platform.h, "machine load"): /proc for the processors, the drivers' files in /sys for
// heat and the GPU. NVIDIA's driver has no such files; the overlay asks its library instead.
#include "plat_linux.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct PlatLoad {
    uint64_t idle, all, ours_ns;    // at the last call, idle and all in clock ticks; all is 0 before the first
    char heat[128], gpu[128];       // the sensor's file and the GPU's folder; empty when there is none
    uint64_t gpu_memory;            // which of several GPUs has the most in use
    int bus;
};

// Of the sensors the processor's own is wanted, by its driver's name; failing that, any.
static int look_at_sensor(const char *name, int kind, uint64_t size, void *ctx) {
    (void)kind, (void)size;
    PlatLoad *l = ctx;
    char path[128], driver[32] = "";
    if ((size_t)snprintf(path, sizeof path, "/sys/class/hwmon/%s/name", name) >= sizeof path) return 1;
    FILE *f = fopen(path, "re");
    if (!f) return 1;
    int named = fscanf(f, "%31s", driver) == 1;
    fclose(f);
    int processor = named && (!strcmp(driver, "k10temp") || !strcmp(driver, "zenpower") || !strcmp(driver, "coretemp"));
    snprintf(path, sizeof path, "/sys/class/hwmon/%s/temp1_input", name);
    if ((!processor && *l->heat) || !plat_file_exists(path)) return 1;
    strcpy(l->heat, path);
    return !processor;
}

// Of the cards the one on the game's bus is wanted; when nobody can tell the bus, the one with the most memory in use.
static int look_at_card(const char *name, int kind, uint64_t size, void *ctx) {
    (void)kind, (void)size;
    PlatLoad *l = ctx;
    char folder[100], path[160], line[128];
    uint64_t v, used = 0;
    if (strncmp(name, "card", 4) || strchr(name, '-')) return 1;   // "card0-DP-1" is a socket of card0
    if ((size_t)snprintf(folder, sizeof folder, "/sys/class/drm/%s/device", name) >= sizeof folder) return 1;
    snprintf(path, sizeof path, "%s/gpu_busy_percent", folder);
    if (!plat_linux_read_number(path, &v)) return 1;
    if (l->bus >= 0) {
        int on = 0;
        snprintf(path, sizeof path, "%s/uevent", folder);
        FILE *f = fopen(path, "re");
        for (unsigned bus; f && fgets(line, sizeof line, f);) on |= sscanf(line, "PCI_SLOT_NAME=%*x:%x:", &bus) == 1 && (int)bus == l->bus;
        if (f) fclose(f);
        if (!on) return 1;
    }
    snprintf(path, sizeof path, "%s/mem_info_vram_used", folder);
    plat_linux_read_number(path, &used);
    if (*l->gpu && used <= l->gpu_memory) return 1;
    strcpy(l->gpu, folder);
    l->gpu_memory = used;
    return 1;
}

PlatLoad *plat_load_open(const uint8_t *gpu_luid, int pci_bus) {
    (void)gpu_luid;
    PlatLoad *l = calloc(1, sizeof *l);
    if (!l) return NULL;
    l->bus = pci_bus;
    plat_fs_list("/sys/class/hwmon", look_at_sensor, l);
    plat_fs_list("/sys/class/drm", look_at_card, l);
    return l;
}
void plat_load_close(PlatLoad *l) { free(l); }

void plat_cpu_load(PlatLoad *l, float *total_pct, float *proc_pct, float *temp_c) {
    *total_pct = *proc_pct = *temp_c = -1;
    if (!l) return;
    // user, nice, system, idle, waiting for a disk, interrupts, soft interrupts, stolen; guests' time is in user already
    unsigned long long t[8];
    FILE *f = fopen("/proc/stat", "re");
    int n = f ? fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", t, t + 1, t + 2, t + 3, t + 4, t + 5, t + 6, t + 7) : 0;
    if (f) fclose(f);
    if (n == 8) {
        uint64_t ours_ns = plat_process_cpu_ns(), idle = t[3] + t[4], all = 0;
        for (int i = 0; i < 8; i++) all += t[i];
        if (l->all && all > l->all) {
            double ticks = (double)(all - l->all), tick_ns = 1e9 / (double)sysconf(_SC_CLK_TCK);
            double rested = idle > l->idle ? (double)(idle - l->idle) : 0;   // the wait for a disk may be counted back
            *total_pct = (float)(100 * (1 - rested / ticks));
            *proc_pct = (float)(100 * (double)(ours_ns - l->ours_ns) / (ticks * tick_ns));
        }
        l->idle = idle;
        l->all = all;
        l->ours_ns = ours_ns;
    }
    uint64_t thousandths;
    if (*l->heat && plat_linux_read_number(l->heat, &thousandths)) *temp_c = (float)thousandths / 1000;
}

void plat_gpu_load(PlatLoad *l, float *load_pct, float *vram_used_mb) {
    *load_pct = *vram_used_mb = -1;
    if (!l || !*l->gpu) return;
    char path[160];
    uint64_t v;
    snprintf(path, sizeof path, "%s/gpu_busy_percent", l->gpu);
    if (plat_linux_read_number(path, &v)) *load_pct = (float)v;
    snprintf(path, sizeof path, "%s/mem_info_vram_used", l->gpu);
    if (plat_linux_read_number(path, &v)) *vram_used_mb = (float)(v >> 20);
}
