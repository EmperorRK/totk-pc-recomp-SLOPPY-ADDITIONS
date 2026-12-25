// The console's amiibo reader as the SDK's functions see it (nn::nfp). The reader itself, with the amiibo the player
// picked in the menu, is amiibo.c; here are the game's calls and the two events it waits on.
#include <stdatomic.h>
#include <string.h>

#include "amiibo.h"
#include "host.h"

enum { NOT_THERE = 0x8073 };                     // result: no reader, or no amiibo on it

// The game's events. It destroys them and attaches new ones before every search, so an address kept here may belong to
// an event that is gone; kern_signal_bound_system_event passes over those.
static _Atomic uint64_t placed, removed;
static void signal_event(_Atomic uint64_t *event) {
    const uint64_t e = atomic_load(event);
    if (e) kern_signal_bound_system_event(e);
}
static void on_placed(void) { signal_event(&placed); }
static void on_removed(void) { signal_event(&removed); }

static _Atomic int running;
static void initialize(Cpu *c) {
    atomic_store(&running, 1);
    amiibo_set_event_callbacks(on_placed, on_removed);
    ret_x(c, 0);
}
static void finalize(Cpu *c) {
    atomic_store(&placed, 0);
    atomic_store(&removed, 0);
    amiibo_set_event_callbacks(NULL, NULL);
    amiibo_stop_detection();
    amiibo_unmount();
    atomic_store(&running, 0);
    ret_x(c, 0);
}
static void state(Cpu *c) { ret_x(c, (uint64_t)atomic_load(&running)); }

// The game looks at its events with TryWait and never clears them, so each clears itself when it is seen. One that
// stayed set made the game start its search over, or mount the amiibo again, at every look.
static void attach(Cpu *c, uint64_t event) { kern_bind_system_event(c, event, 1); }

// Result AttachAvailabilityChangeEvent(SystemEventType *): the reader is there from the start, which this tells
static void attach_availability(Cpu *c) {
    const uint64_t event = arg_x(c, 0);
    if (!event) rt_fatal("nn::nfp::AttachAvailabilityChangeEvent: no event");
    attach(c, event);
    kern_signal_system_event(event);
    ret_x(c, 0);
}

// Result AttachActivateEvent(SystemEventType *, const DeviceHandle &), and the same for Deactivate
static void attach_to(Cpu *c, _Atomic uint64_t *slot) {
    const uint64_t event = arg_x(c, 0);
    if (event) attach(c, event);
    atomic_store(slot, event);
    if (event) amiibo_set_event_callbacks(on_placed, on_removed);
}
static void attach_activate(Cpu *c) {
    const uint64_t event = arg_x(c, 0);
    attach_to(c, &placed);
    if (event && amiibo_has_tag()) kern_signal_system_event(event);
    ret_x(c, 0);
}
static void attach_deactivate(Cpu *c) {
    attach_to(c, &removed);
    ret_x(c, 0);
}

// Result ListDevices(DeviceHandle *out, int *count, int room)
static void list_devices(Cpu *c) {
    static const uint64_t reader = 1;
    void *out = arg_p(c, 0);
    int32_t *count = arg_p(c, 1);
    const int there = amiibo_is_device_present();
    if (there && out && (int32_t)arg_x(c, 2) > 0) memcpy(out, &reader, sizeof reader);
    if (count) *count = there;
    ret_x(c, there ? 0 : NOT_THERE);
}
static void device_state(Cpu *c) { ret_x(c, (uint64_t)amiibo_get_device_state()); }

// Result GetNpadId(uint32_t *out, const DeviceHandle &): the first player's controller
static void npad_id(Cpu *c) {
    uint32_t *out = arg_p(c, 0);
    if (out) *out = 0;
    ret_x(c, 0);
}

static void start_detection(Cpu *c) { amiibo_start_detection(); ret_x(c, 0); }
static void stop_detection(Cpu *c) { amiibo_stop_detection(); ret_x(c, 0); }
static void mount(Cpu *c) {
    const int there = amiibo_has_tag();
    if (there) amiibo_mount();
    ret_x(c, there ? 0 : NOT_THERE);
}

// Result GetTagInfo(TagInfo *out, const DeviceHandle &), Result GetModelInfo(ModelInfo *out, const DeviceHandle &)
static void describe(Cpu *c, void (*write)(void *)) {
    void *out = arg_p(c, 0);
    const int there = amiibo_has_tag() || amiibo_is_mounted();
    if (there && out) write(out);
    ret_x(c, there ? 0 : NOT_THERE);
}
static void write_tag(void *out) { amiibo_get_tag_info(out); }
static void write_model(void *out) { amiibo_get_model_info(out); }
static void tag_info(Cpu *c) { describe(c, write_tag); }
static void model_info(Cpu *c) { describe(c, write_model); }

HOST_OVERRIDE("_ZN2nn3nfp10InitializeEv", initialize);
HOST_OVERRIDE("_ZN2nn3nfp8FinalizeEv", finalize);
HOST_OVERRIDE("_ZN2nn3nfp8GetStateEv", state);
HOST_OVERRIDE("_ZN2nn3nfp11ListDevicesEPNS0_12DeviceHandleEPii", list_devices);
HOST_OVERRIDE("_ZN2nn3nfp29AttachAvailabilityChangeEventEPNS_2os15SystemEventTypeE", attach_availability);
HOST_OVERRIDE("_ZN2nn3nfp19AttachActivateEventEPNS_2os15SystemEventTypeERKNS0_12DeviceHandleE", attach_activate);
HOST_OVERRIDE("_ZN2nn3nfp21AttachDeactivateEventEPNS_2os15SystemEventTypeERKNS0_12DeviceHandleE", attach_deactivate);
HOST_OVERRIDE("_ZN2nn3nfp14GetDeviceStateERKNS0_12DeviceHandleE", device_state);
HOST_OVERRIDE("_ZN2nn3nfp9GetNpadIdEPjRKNS0_12DeviceHandleE", npad_id);
HOST_OVERRIDE("_ZN2nn3nfp14StartDetectionERKNS0_12DeviceHandleE", start_detection);
HOST_OVERRIDE("_ZN2nn3nfp13StopDetectionERKNS0_12DeviceHandleE", stop_detection);
HOST_OVERRIDE("_ZN2nn3nfp5MountERKNS0_12DeviceHandleENS0_9ModelTypeENS0_11MountTargetE", mount);
HOST_OVERRIDE("_ZN2nn3nfp10GetTagInfoEPNS0_7TagInfoERKNS0_12DeviceHandleE", tag_info);
HOST_OVERRIDE("_ZN2nn3nfp12GetModelInfoEPNS0_9ModelInfoERKNS0_12DeviceHandleE", model_info);
