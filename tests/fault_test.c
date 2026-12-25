// Test of runtime/vk_fault.c on a pretended driver: the words for a lost device in every way the driver can answer, once
// only, without a leak; and the map of GPU addresses against a plain list of all events.
//   fault_test [<case 0-9> | random <seed>] [trace]
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_fault.h"
#include "vk_transient.h"

static int live, refuse;   // blocks not freed; the allocation that fails
static void *test_calloc(size_t n, size_t s) { if (refuse && !--refuse) return NULL; live++; return (calloc)(n, s); }
static void test_free(void *p) { if (p) live--; (free)(p); }
#define calloc(n, s) test_calloc(n, s)
#define free(p) test_free(p)
#ifndef FAULT_SRC
#define FAULT_SRC "vk_fault.c"
#endif
#include FAULT_SRC
#undef calloc
#undef free

#define CHECK(c, ...) do { if (!(c)) { printf("line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n%s", said); exit(1); } } while (0)
static char said[1 << 16];
static size_t said_n;
static uint32_t seed = 1;
static uint32_t rnd(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }
void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f);
    said_n += (size_t)vsnprintf(said + said_n, sizeof said - said_n, f, a);
    va_end(a);
    said[said_n++] = '\n', said[said_n] = 0;
}
static int locked, taken;
void plat_mutex_lock(PlatMutex *m) { (void)m; CHECK(!locked, "locked twice"); locked++, taken++; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; locked--; }
void vk_crumbs_report(void) { rt_log("crumbs"); }
void vk_pass_marks_report(void) { rt_log("marks"); }
void vk_sync_stall_log(void) { rt_log("stall"); }
void vk_present_fault_log(void) { rt_log("presents"); }
void vk_mem_fault_log(void) { rt_log("memory"); }
void vkt_report(void) { rt_log("transient"); }
static uint64_t issued = 100;
uint64_t vk_sync_issued(void) { return issued; }
uint64_t vk_sync_fence_done(void) { return issued - 3; }

enum { GOOD, NO_ADDRESS_ROOM, NO_VENDOR_ROOM, NO_COUNTS, NOTHING, INCOMPLETE, FAILS, NOT_ENABLED, NO_ENTRY, NO_DEVICE, CASES };
static int way, asked, with_device = 1;
static uint64_t fault_at = 0x1234, precision = 0x1000;
static VkCtx ctx = {.has_device_fault = 1};
VkCtx *vk_ctx(void) { return with_device ? &ctx : NULL; }
static VKAPI_ATTR VkResult VKAPI_CALL query(VkDevice d, VkDeviceFaultCountsEXT *n, VkDeviceFaultInfoEXT *o) {
    (void)d;
    asked++;
    CHECK(n->sType == VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT, "sType");
    if (!o) {
        n->addressInfoCount = way == NOTHING ? 0 : 2, n->vendorInfoCount = way == NOTHING ? 0 : 1, n->vendorBinarySize = 77;
        return way == NO_COUNTS ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS;
    }
    CHECK(o->sType == VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT && !n->vendorBinarySize && !o->pVendorBinaryData, "the second question");
    if (way == FAILS) return VK_ERROR_OUT_OF_HOST_MEMORY;
    strcpy(o->description, "it broke");
    if (n->addressInfoCount) {
        n->addressInfoCount = way == INCOMPLETE ? 1 : 2;
        o->pAddressInfos[0] = (VkDeviceFaultAddressInfoEXT){VK_DEVICE_FAULT_ADDRESS_TYPE_WRITE_INVALID_EXT, fault_at, precision};
        o->pAddressInfos[1] = (VkDeviceFaultAddressInfoEXT){(VkDeviceFaultAddressTypeEXT)99, 0x777, 1};
        o->pVendorInfos[0] = (VkDeviceFaultVendorInfoEXT){"driver detail", 0xab, 0xcd};
    }
    return way == INCOMPLETE ? VK_INCOMPLETE : VK_SUCCESS;
}
PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice d, const char *n) {
    (void)d;
    return way != NO_ENTRY && !strcmp(n, "vkGetDeviceFaultInfoEXT") ? (PFN_vkVoidFunction)query : NULL;
}

static void one(int which) {
    way = which;
    ctx.has_device_fault = way != NOT_ENABLED, with_device = way != NO_DEVICE;
    refuse = way == NO_ADDRESS_ROOM ? 1 : way == NO_VENDOR_ROOM ? 2 : 0;
    vk_device_fault_report(VK_SUCCESS), vk_device_fault_report(VK_ERROR_SURFACE_LOST_KHR);
    CHECK(!said_n && !taken, "a report without a loss");
    vk_device_fault_report(VK_ERROR_DEVICE_LOST);
    const size_t once = said_n;
    vk_device_fault_report(VK_ERROR_DEVICE_LOST);
    CHECK(said_n == once && taken == 2 && !locked, "told twice, or without waiting");
    CHECK(!strncmp(said, "crumbs\nmarks\nstall\npresents\nmemory\ntransient\n", 45), "the reports of the others");
    CHECK(!live, "%d blocks not freed", live);
    static const char *const words[CASES] = {
        "device fault: \"it broke\" (2 address infos, 1 vendor infos, vendor binary 77 bytes)", "cannot allocate fault report (2 address infos, 1 vendor infos)", "cannot allocate fault report",
        "counts failed (-1)", "(0 address infos, 0 vendor infos", "(1 address infos, 1 vendor infos", "vkGetDeviceFaultInfoEXT failed (-1)", "(VK_EXT_device_fault not enabled)",
        "(VK_EXT_device_fault has no entry point)", "(VK_EXT_device_fault not enabled)"};
    CHECK(strstr(said, words[way]), "not said: %s", words[way]);
    const int address = way == GOOD || way == INCOMPLETE;
    CHECK(!strstr(said, "vk: device fault address 0: write invalid at 0x1234, precision 0x1000\n") == !address, "the address");
    CHECK(!strstr(said, "vk: device fault address 1: unknown type at 0x777") == (way != GOOD), "the second address");
    CHECK(!strstr(said, "vk: device fault vendor info 0: \"driver detail\" code 0xab data 0xcd") == !address, "the vendor's part");
    CHECK(asked == (way >= NOT_ENABLED ? 0 : way <= NO_COUNTS && way != GOOD ? 1 : 2), "asked %d times", asked);
}

// ---- the map
typedef struct { uint64_t base, size, object, issued; int type, back; } Note;
static Note notes[70000];
static void note(Note n) {
    const VkDeviceAddressBindingCallbackDataEXT b = {.sType = VK_STRUCTURE_TYPE_DEVICE_ADDRESS_BINDING_CALLBACK_DATA_EXT, .baseAddress = n.base, .size = n.size,
        .bindingType = n.back ? VK_DEVICE_ADDRESS_BINDING_TYPE_UNBIND_EXT : VK_DEVICE_ADDRESS_BINDING_TYPE_BIND_EXT};
    const VkApplicationInfo other = {VK_STRUCTURE_TYPE_APPLICATION_INFO, &b};   // something else in the chain before it
    const VkDebugUtilsObjectNameInfoEXT o = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT, .objectType = (VkObjectType)n.type, .objectHandle = n.object};
    const VkDebugUtilsMessengerCallbackDataEXT d = {.pNext = n.issued & 1 ? (const void *)&b : &other, .objectCount = n.type >= 0, .pObjects = n.type >= 0 ? &o : NULL};
    issued = n.issued;
    vk_addr_map_note(&d);
}
static void map(int trace) {
    const VkDebugUtilsMessengerCallbackDataEXT nothing = {0};
    note((Note){1, 1, 1, 1, 1, 0});   // before the map is open
    CHECK(vk_addr_map_open() && vk_addr_map_open() && live == 1, "the map opens once");
    vk_addr_map_note(&nothing);
    const int n = rnd(4) ? (int)rnd(3000) : 32768 + (int)rnd(37000);
    const uint64_t top = rnd(5) ? 0 : UINT64_MAX - 0xfffff;   // the last addresses of all
    for (int i = 0; i < n; i++) {
        static const int types[] = {VK_OBJECT_TYPE_IMAGE, VK_OBJECT_TYPE_BUFFER, VK_OBJECT_TYPE_DEVICE_MEMORY, VK_OBJECT_TYPE_FENCE, -1};
        const uint32_t base = rnd(0x100000), room = 0x100000 - base, size = 1 + rnd(0x1000);
        notes[i] = (Note){top + base, size < room && rnd(20) ? size : room, rnd(1u << 24), 200 + (uint64_t)i / 3, types[rnd(5)], (int)rnd(2)};
        note(notes[i]);
    }
    precision = rnd(6) ? 1ull << rnd(17) : 0;
    fault_at = top && rnd(2) ? UINT64_MAX - rnd(0x1000) : top + rnd(0x100000) + (top ? 0 : rnd(4) ? 0 : 0x5000000);
    way = INCOMPLETE;
    vk_device_fault_report(VK_ERROR_DEVICE_LOST);
    if (trace) { fputs(said, stdout); return; }
    const uint64_t unit = precision ? precision : 1, first = fault_at / unit * unit;
    char *at = strstr(said, "precision"), line[400];
    CHECK(at, "no address");
    at = strchr(at, '\n') + 1;
    int told = 0;
    for (int ago = 1; ago <= n && ago <= 32768 && told < 6; ago++) {
        const Note *k = &notes[n - ago];
        if (k->base - first >= unit && first - k->base >= k->size) continue;   // apart on both sides, also at the end of all addresses
        char other[40];
        const int t = k->type < 0 ? 0 : k->type;
        snprintf(other, sizeof other, "object type %d", t);
        snprintf(line, sizeof line, "vk: fault address %#llx: %s %#llx [%#llx, +%#llx] %s %d address events before the fault, submitted %llu, done %llu\n", (unsigned long long)fault_at,
                 t == VK_OBJECT_TYPE_IMAGE ? "image" : t == VK_OBJECT_TYPE_BUFFER ? "buffer" : t == VK_OBJECT_TYPE_DEVICE_MEMORY ? "memory" : other,
                 (unsigned long long)(k->type < 0 ? 0 : k->object), (unsigned long long)k->base, (unsigned long long)k->size, k->back ? "unbound" : "bound", ago, (unsigned long long)k->issued,
                 (unsigned long long)k->issued - 3);
        CHECK(!strncmp(at, line, strlen(line)), "expected: %s", line);
        at += strlen(line), told++;
    }
    if (!told) {
        snprintf(line, sizeof line, "no binding in the last %d address events\n", n < 32768 ? n : 32768);
        CHECK(strstr(at, line), "expected: %s", line);
    }
    CHECK(!strstr(at + 1, told ? "vk: fault address" : "[0x"), "more events than expected");
}

int main(int argc, char **argv) {
    if (argc > 2) seed = (uint32_t)atoi(argv[2]) * 2654435761u, map(!strcmp(argv[argc - 1], "trace"));
    else one(argc > 1 ? atoi(argv[1]) : GOOD);
    if (strcmp(argv[argc - 1], "trace")) printf("ok\n");
    return 0;
}
