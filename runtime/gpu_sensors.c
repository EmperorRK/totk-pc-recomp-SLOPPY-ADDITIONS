// The GPU makers' sensor libraries (gpu_sensors.h): NVIDIA's NVML and, on Windows, AMD's ADL. Both come with the driver
// and are looked up by name at run time. One thread uses this (perfmon.c's).
#include "gpu_sensors.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

typedef void (*ReadFn)(GpuSensors *out);
static ReadFn read_gpu;

// A library's functions by name; 0 when one is missing
typedef struct { void **fn; const char *name; } Import;
static int import_all(void *lib, const Import *list, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (!(*list[i].fn = plat_lib_sym(lib, list[i].name))) return 0;
    return 1;
}

// Vulkan's name of a GPU and the maker's differ by a prefix at most
static int same_gpu(const char *a, const char *b) { return *a && *b && (strstr(a, b) || strstr(b, a)); }

// ---- NVML
static void *nv_gpu;
static int (*nv_load)(void *gpu, unsigned percent[2]);                      // the GPU's, its memory's
static int (*nv_memory)(void *gpu, uint64_t bytes[3]);                      // total, free, used
static int (*nv_temperature)(void *gpu, int sensor, unsigned *celsius);     // sensor 0: the chip
static int (*nv_power)(void *gpu, unsigned *milliwatts);
static int (*nv_clock)(void *gpu, int domain, unsigned *mhz);               // domain 0: graphics

static void nv_read(GpuSensors *out) {
    unsigned percent[2], v;
    uint64_t bytes[3];
    if (!nv_load(nv_gpu, percent)) out->load_pct = (float)percent[0];
    if (!nv_memory(nv_gpu, bytes)) out->vram_total_mb = (float)(bytes[0] >> 20), out->vram_used_mb = (float)(bytes[2] >> 20);
    if (!nv_temperature(nv_gpu, 0, &v)) out->temp_c = (float)v;
    if (!nv_power(nv_gpu, &v)) out->power_w = (float)v / 1000;
    if (!nv_clock(nv_gpu, 0, &v)) out->clock_mhz = (float)v;
}

static int nv_open(const char *name) {
#ifdef _WIN32
    void *lib = plat_lib_open("nvml.dll");
    if (!lib) lib = plat_lib_open("C:\\Program Files\\NVIDIA Corporation\\NVSMI\\nvml.dll");   // older drivers
#else
    void *lib = plat_lib_open("libnvidia-ml.so.1");
#endif
    int (*start)(void), (*count)(unsigned *), (*at)(unsigned, void **), (*name_of)(void *, char *, unsigned);
    const Import need[] = {
        {(void **)&start, "nvmlInit_v2"},
        {(void **)&count, "nvmlDeviceGetCount_v2"},
        {(void **)&at, "nvmlDeviceGetHandleByIndex_v2"},
        {(void **)&name_of, "nvmlDeviceGetName"},
        {(void **)&nv_load, "nvmlDeviceGetUtilizationRates"},
        {(void **)&nv_memory, "nvmlDeviceGetMemoryInfo"},
        {(void **)&nv_temperature, "nvmlDeviceGetTemperature"},
        {(void **)&nv_power, "nvmlDeviceGetPowerUsage"},
        {(void **)&nv_clock, "nvmlDeviceGetClockInfo"},
    };
    unsigned n = 0;
    if (!lib || !import_all(lib, need, sizeof need / sizeof *need) || start() || count(&n)) return 0;
    for (unsigned i = 0; i < n; i++) {
        void *gpu;
        char its[96] = "";
        if (!at(i, &gpu) && !name_of(gpu, its, sizeof its) && same_gpu(name, its)) nv_gpu = gpu;
        if (nv_gpu) break;
    }
    rt_log("perfmon: NVML %s", nv_gpu ? "matched rendering GPU" : "no device matched rendering GPU");
    return nv_gpu != NULL;
}

// ---- ADL. Its structures are read by offset; the layout and the sensor numbers are from AMD's adl_structures.h and
// adl_defines.h (THIRD_PARTY_NOTICES.md).
#ifdef _WIN32
enum { AMD_INFO = 1572, AMD_INFO_INDEX = 4, AMD_INFO_BUS = 264, AMD_INFO_VENDOR = 276, AMD_INFO_NAME = 280 };   // AdapterInfo
enum { AMD_VENDOR = 1002, AMD_SENSORS = 256 };
enum { AMD_CLOCK = 1, AMD_TEMP_EDGE = 8, AMD_LOAD = 19, AMD_POWER_CHIP = 23, AMD_TEMP_HOTSPOT = 27, AMD_POWER_BOARD = 73 };

static void *amd;
static int amd_index;
static int (*amd_sensors)(void *context, int index, int *data);

static void *__stdcall amd_memory(int n) { return malloc((size_t)n); }

// The data: its own size, then per sensor whether the GPU has it and its value
static int amd_take(int data[1 + 2 * AMD_SENSORS], int index) {
    memset(data, 0, (1 + 2 * AMD_SENSORS) * sizeof *data);
    data[0] = (1 + 2 * AMD_SENSORS) * (int)sizeof *data;
    return amd_sensors(amd, index, data) == 0;
}

static float amd_first(const int *data, int sensor, int instead) {
    for (int i = 0; i < 2; i++, sensor = instead)
        if (data[1 + 2 * sensor]) return (float)data[2 + 2 * sensor];
    return -1;
}

static void amd_read(GpuSensors *out) {
    int data[1 + 2 * AMD_SENSORS];
    if (!amd_take(data, amd_index)) return;
    out->load_pct = amd_first(data, AMD_LOAD, AMD_LOAD);
    out->temp_c = amd_first(data, AMD_TEMP_EDGE, AMD_TEMP_HOTSPOT);
    out->power_w = amd_first(data, AMD_POWER_BOARD, AMD_POWER_CHIP);
    out->clock_mhz = amd_first(data, AMD_CLOCK, AMD_CLOCK);
}

static int amd_open(const char *name, int pci_bus) {
    void *lib = plat_lib_open("atiadlxx.dll");
    int (*start)(void *(__stdcall *)(int), int, void **), (*count)(void *, int *), (*infos)(void *, char *, int);
    const Import need[] = {
        {(void **)&start, "ADL2_Main_Control_Create"},
        {(void **)&count, "ADL2_Adapter_NumberOfAdapters_Get"},
        {(void **)&infos, "ADL2_Adapter_AdapterInfo_Get"},
        {(void **)&amd_sensors, "ADL2_New_QueryPMLogData_Get"},
    };
    int n = 0, found = 0;
    if (!lib || !import_all(lib, need, sizeof need / sizeof *need) || start(amd_memory, 1, &amd) || count(amd, &n) || n < 1 ||
        n > 256)
        return 0;
    char *list = calloc((size_t)n, AMD_INFO);
    if (!list) return 0;
    for (int i = 0; i < n; i++) memcpy(list + i * AMD_INFO, &(int){AMD_INFO}, sizeof(int));
    int data[1 + 2 * AMD_SENSORS];
    if (!infos(amd, list, n * AMD_INFO))
        for (int i = 0; i < n && !found; i++) {
            const char *info = list + i * AMD_INFO;
            int bus, vendor;
            memcpy(&bus, info + AMD_INFO_BUS, sizeof bus), memcpy(&vendor, info + AMD_INFO_VENDOR, sizeof vendor);
            memcpy(&amd_index, info + AMD_INFO_INDEX, sizeof amd_index);
            int it = pci_bus >= 0 ? bus == pci_bus : same_gpu(name, info + AMD_INFO_NAME);
            found = vendor == AMD_VENDOR && it && amd_take(data, amd_index);
        }
    free(list);
    rt_log("perfmon: ADL %s", found ? "matched rendering GPU" : "no PM log matched rendering GPU");
    return found;
}
#else
static int amd_open(const char *name, int pci_bus) { return (void)name, (void)pci_bus, 0; }
static void amd_read(GpuSensors *out) { (void)out; }
#endif

void gpu_sensors_open(const char *name, int pci_bus) {
    static int tried;
    if (tried) return;
    tried = 1;
    read_gpu = nv_open(name) ? nv_read : amd_open(name, pci_bus) ? amd_read : NULL;
}

void gpu_sensors_read(GpuSensors *out) {
    *out = (GpuSensors){-1, -1, -1, -1, -1, -1};
    if (read_gpu) read_gpu(out);
}
