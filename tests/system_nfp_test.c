// runtime/sys_nfp.c: the amiibo reader as the game sees it.
#include "system_host.h"
#include MODULE
#define NF "_ZN2nn3nfp"
#define DEVICE "ERKNS0_12DeviceHandleE"
#define ATTACH(which, event) CALL(NF which "EventEPNS_2os15SystemEventType" DEVICE, event, 0)
#define LIST(out, count, room) CALL(NF "11ListDevicesEPNS0_12DeviceHandleEPii", AT(out), AT(count), (uint32_t)(room))

int main(void) {
    SAME(CALL(NF "8GetStateEv", 0), 0);
    SAME(CALL(NF "10InitializeEv", 0), 0);
    SAME(CALL(NF "8GetStateEv", 0), 1);
    CHECK(amiibo.placed && amiibo.removed, "the reader can tell the game");
    amiibo.placed();
    amiibo.removed();
    CHECK(did(""), "before the game has attached its events");

    uint64_t device[2] = {7ull << 32 | 7, 7};
    int32_t count = 7;
    SAME(LIST(device, &count, 1), 0x8073);
    CHECK((uint32_t)device[0] == 7 && count == 0, "without a reader");
    amiibo.reader = true;
    SAME(LIST(device, &count, 0), 0);
    CHECK((uint32_t)device[0] == 7 && count == 1, "no room");
    SAME(LIST(device, &count, -1), 0);
    SAME(device[0], 7ull << 32 | 7);
    SAME(LIST(device, NULL, 1), 0);
    CHECK(device[0] == 1 && device[1] == 7, "the reader");
    SAME(LIST(NULL, &count, 1), 0);

    CHECK(FATAL(CALL(NF "29AttachAvailabilityChangeEventEPNS_2os15SystemEventTypeE", 0)), "no event");
    SAME(CALL(NF "29AttachAvailabilityChangeEventEPNS_2os15SystemEventTypeE", 50), 0);
    CHECK(did("bind50,1 signal50 "), "the reader is there at once");
    amiibo.placed = amiibo.removed = NULL;
    SAME(ATTACH("19AttachActivate", 60), 0);
    CHECK(did("bind60,1 ") && amiibo.placed, "no amiibo yet");
    amiibo.placed = amiibo.removed = NULL;
    SAME(ATTACH("21AttachDeactivate", 70), 0);
    CHECK(did("bind70,1 ") && amiibo.placed, "the other event");
    amiibo.placed();
    CHECK(did("bound60 "), "an amiibo comes");
    amiibo.removed();
    CHECK(did("bound70 "), "and goes");
    amiibo.tag = true;
    ATTACH("19AttachActivate", 61);
    CHECK(did("bind61,1 signal61 "), "an amiibo that is there already");
    ATTACH("21AttachDeactivate", 71);
    CHECK(did("bind71,1 "), "has not gone");
    SAME(ATTACH("19AttachActivate", 0), 0);
    SAME(ATTACH("21AttachDeactivate", 0), 0);
    amiibo.placed();
    amiibo.removed();
    CHECK(did(""), "no events any more");

    SAME(CALL(NF "14GetDeviceState" DEVICE, 0), AMIIBO_DEV_STATE_TAG_REMOVED);
    uint32_t pad[2] = {7, 7};
    SAME(CALL(NF "9GetNpadIdEPj" "RKNS0_12DeviceHandleE", AT(pad), 0), 0);
    CHECK(pad[0] == 0 && pad[1] == 7, "the first player");
    SAME(CALL(NF "9GetNpadIdEPj" "RKNS0_12DeviceHandleE", 0, 0), 0);
    SAME(CALL(NF "14StartDetection" DEVICE, 0), 0);
    SAME(CALL(NF "13StopDetection" DEVICE, 0), 0);
    CHECK(did("start stop "), "the search");
#define MOUNT CALL(NF "5MountERKNS0_12DeviceHandleENS0_9ModelTypeENS0_11MountTargetE", 0)
    SAME(MOUNT, 0);
    CHECK(did("mount "), "mounted");
    amiibo.tag = false;
    SAME(MOUNT, 0x8073);
    CHECK(did(""), "nothing to mount");

    static const struct { const char *symbol; uint8_t fill; } info[] = {{NF "10GetTagInfoEPNS0_7TagInfoERKNS0_12DeviceHandleE", 0x11}, {NF "12GetModelInfoEPNS0_9ModelInfoERKNS0_12DeviceHandleE", 0x22}};
    for (int i = 0; i < 2; i++)
        for (int there = 0; there < 4; there++) {
            uint8_t out[0x58] = {0};
            amiibo.tag = there & 1;
            amiibo.mounted = there >> 1;
            SAME(CALL(info[i].symbol, AT(out), 0), there ? 0 : 0x8073);
            SAME(out[0], there ? info[i].fill : 0);
            SAME(CALL(info[i].symbol, 0, 0), there ? 0 : 0x8073);
        }

    ATTACH("19AttachActivate", 60);
    ATTACH("21AttachDeactivate", 70);
    void (*placed_before)(void) = amiibo.placed, (*removed_before)(void) = amiibo.removed;
    happened[0] = 0;
    SAME(CALL(NF "8FinalizeEv", 0), 0);
    CHECK(did("stop unmount ") && !amiibo.placed && !amiibo.removed, "the end");
    SAME(CALL(NF "8GetStateEv", 0), 0);
    placed_before();
    removed_before();
    CHECK(did(""), "a reader that still calls reaches nobody");
    DONE("system_nfp");
}
