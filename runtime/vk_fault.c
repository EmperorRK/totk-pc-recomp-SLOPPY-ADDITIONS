// What is known when the device is lost: the reports of everybody who watches the GPU, then the driver's own words
// (VK_EXT_device_fault). An address in those words says little, so with TOTK_ADDR_REPORT=1 the driver tells us of every
// range of GPU addresses it gives to an image, a buffer or a block of memory and takes back
// (VK_EXT_device_address_binding_report), and the fault is told with the name of what was there. A range taken back
// shortly before means memory freed under a submission that still used it.
//
// The map is off by default because of what the driver does for it: AMD's for Windows (26.10.1) looks ranges up in a
// table on nearly every recorded command, the table grows as textures come and go, and after minutes in a busy place
// recording took 3 to 4 times as long (#1174).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_fault.h"
#include "vk_transient.h"

// ---- the map: the newest events. Writers take a number each and never wait; an event counts while its number is right.
enum { EVENTS = 1 << 15, TOLD = 6 };
typedef struct {
    uint64_t number;           // from 1; 0 while it is written
    uint64_t base, size, object;
    uint64_t issued, done;     // submissions handed over and finished at that time
    int32_t type;              // VkObjectType
    int taken_back;
} Event;
static Event *events;
static uint64_t events_made;

int vk_addr_map_open(void) {
    if (!events) events = calloc(EVENTS, sizeof *events);
    return events != NULL;
}

void vk_addr_map_note(const VkDebugUtilsMessengerCallbackDataEXT *d) {
    const VkBaseInStructure *s = d->pNext;
    while (s && s->sType != VK_STRUCTURE_TYPE_DEVICE_ADDRESS_BINDING_CALLBACK_DATA_EXT) s = s->pNext;
    if (!s || !events) return;
    const VkDeviceAddressBindingCallbackDataEXT *b = (const void *)s;
    const uint64_t number = __atomic_add_fetch(&events_made, 1, __ATOMIC_RELAXED);
    Event *e = &events[number % EVENTS];
    __atomic_store_n(&e->number, 0, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    e->base = b->baseAddress;
    e->size = b->size;
    e->object = d->objectCount ? d->pObjects->objectHandle : 0;
    e->type = d->objectCount ? (int32_t)d->pObjects->objectType : 0;
    e->taken_back = b->bindingType == VK_DEVICE_ADDRESS_BINDING_TYPE_UNBIND_EXT;
    e->issued = vk_sync_issued();
    e->done = vk_sync_fence_done();
    __atomic_store_n(&e->number, number, __ATOMIC_RELEASE);
}

static void tell_event(uint64_t addr, uint64_t ago, const Event *e) {
    char other[32];
    const char *what = e->type == VK_OBJECT_TYPE_IMAGE ? "image" : e->type == VK_OBJECT_TYPE_BUFFER ? "buffer"
                     : e->type == VK_OBJECT_TYPE_DEVICE_MEMORY ? "memory" : other;
    snprintf(other, sizeof other, "object type %d", (int)e->type);
    rt_log("vk: fault address %#llx: %s %#llx [%#llx, +%#llx] %s %llu address events before the fault, submitted %llu, done %llu",
           (unsigned long long)addr, what, (unsigned long long)e->object, (unsigned long long)e->base, (unsigned long long)e->size,
           e->taken_back ? "unbound" : "bound", (unsigned long long)ago, (unsigned long long)e->issued, (unsigned long long)e->done);
}

// What was at addr, newest first. The driver knows the address only to a multiple of `precision`.
static void tell_address(uint64_t addr, uint64_t precision) {
    if (!events) return;
    const uint64_t unit = precision ? precision : 1, first = addr & ~(unit - 1), last = first + (unit - 1);
    const uint64_t newest = __atomic_load_n(&events_made, __ATOMIC_ACQUIRE), kept = newest < EVENTS ? newest : EVENTS;
    int told = 0;
    for (uint64_t ago = 1; ago <= kept && told < TOLD; ago++) {
        const uint64_t number = newest + 1 - ago;
        const Event *e = &events[number % EVENTS];
        if (__atomic_load_n(&e->number, __ATOMIC_ACQUIRE) != number) continue;
        if (!e->size || e->base > last || e->base + (e->size - 1) < first) continue;
        tell_event(addr, ago, e);
        told++;
    }
    if (!told) rt_log("vk: fault address %#llx: no binding in the last %llu address events", (unsigned long long)addr, (unsigned long long)kept);
}

// ---- the driver's words
static const char *access_name(VkDeviceFaultAddressTypeEXT t) {
    static const char *const names[] = {
        [VK_DEVICE_FAULT_ADDRESS_TYPE_NONE_EXT] = "none",
        [VK_DEVICE_FAULT_ADDRESS_TYPE_READ_INVALID_EXT] = "read invalid",
        [VK_DEVICE_FAULT_ADDRESS_TYPE_WRITE_INVALID_EXT] = "write invalid",
        [VK_DEVICE_FAULT_ADDRESS_TYPE_EXECUTE_INVALID_EXT] = "execute invalid",
        [VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_UNKNOWN_EXT] = "instruction pointer (unknown)",
        [VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_INVALID_EXT] = "instruction pointer (invalid)",
        [VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_FAULT_EXT] = "instruction pointer (fault)"};
    return (unsigned)t < sizeof names / sizeof *names ? names[t] : "unknown type";
}

static void tell_fault(const VkCtx *c) {
    const int on = c && c->has_device_fault;
    PFN_vkGetDeviceFaultInfoEXT ask = on ? (PFN_vkGetDeviceFaultInfoEXT)vkGetDeviceProcAddr(c->device, "vkGetDeviceFaultInfoEXT") : NULL;
    if (!ask) {
        rt_log("vk: device lost; no fault report (VK_EXT_device_fault %s)", on ? "has no entry point" : "not enabled");
        return;
    }
    VkDeviceFaultCountsEXT n = {.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
    VkResult r = ask(c->device, &n, NULL);
    if (r != VK_SUCCESS) {
        rt_log("vk: device lost; vkGetDeviceFaultInfoEXT counts failed (%d)", (int)r);
        return;
    }
    const unsigned long long dump = n.vendorBinarySize;
    n.vendorBinarySize = 0;   // nobody here can read it: only its size is told
    VkDeviceFaultInfoEXT info = {.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT,
                                 .pAddressInfos = calloc(n.addressInfoCount + 1, sizeof *info.pAddressInfos),
                                 .pVendorInfos = calloc(n.vendorInfoCount + 1, sizeof *info.pVendorInfos)};
    if (!info.pAddressInfos || !info.pVendorInfos)
        rt_log("vk: device lost; cannot allocate fault report (%u address infos, %u vendor infos)", n.addressInfoCount, n.vendorInfoCount);
    else if ((r = ask(c->device, &n, &info)) != VK_SUCCESS && r != VK_INCOMPLETE)
        rt_log("vk: device lost; vkGetDeviceFaultInfoEXT failed (%d)", (int)r);
    else {
        rt_log("vk: device fault: \"%s\" (%u address infos, %u vendor infos, vendor binary %llu bytes)", info.description,
               n.addressInfoCount, n.vendorInfoCount, dump);
        for (uint32_t i = 0; i < n.addressInfoCount; i++) {
            const VkDeviceFaultAddressInfoEXT *a = &info.pAddressInfos[i];
            rt_log("vk: device fault address %u: %s at %#llx, precision %#llx", i, access_name(a->addressType),
                   (unsigned long long)a->reportedAddress, (unsigned long long)a->addressPrecision);
            tell_address(a->reportedAddress, a->addressPrecision);
        }
        for (uint32_t i = 0; i < n.vendorInfoCount; i++) {
            const VkDeviceFaultVendorInfoEXT *v = &info.pVendorInfos[i];
            rt_log("vk: device fault vendor info %u: \"%s\" code %#llx data %#llx", i, v->description,
                   (unsigned long long)v->vendorFaultCode, (unsigned long long)v->vendorFaultData);
        }
    }
    free(info.pAddressInfos);
    free(info.pVendorInfos);
}

// Several threads may meet the loss at once, and each ends the process when this returns. So the first one tells, and the
// others wait here until all is in the log.
void vk_device_fault_report(VkResult r) {
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static int told;
    if (r != VK_ERROR_DEVICE_LOST) return;
    plat_mutex_lock(&lock);
    if (!told) {
        told = 1;
        vk_crumbs_report();
        vk_pass_marks_report();
        vk_sync_stall_log();
        vk_present_fault_log();
        vk_mem_fault_log();
        vkt_report();
        tell_fault(vk_ctx());
    }
    plat_mutex_unlock(&lock);
}
