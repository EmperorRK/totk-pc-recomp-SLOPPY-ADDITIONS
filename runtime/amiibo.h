// The amiibo reader: a file the player picks in the menu lies on it as a figure would (amiibo.c). The game asks through
// nn::nfp (ov_system.c), the menu's page is ui/amiibo_page.cpp. Any thread, except where it says otherwise.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { AMIIBO_DUMP_SIZE = 540 };   // bytes of a file: all of the figure's chip, an NTAG215

// nn::nfp::DeviceState
typedef enum {
    AMIIBO_DEV_STATE_INITIALIZED,
    AMIIBO_DEV_STATE_SEARCHING,
    AMIIBO_DEV_STATE_TAG_FOUND,
    AMIIBO_DEV_STATE_TAG_REMOVED,
    AMIIBO_DEV_STATE_TAG_MOUNTED,
    AMIIBO_DEV_STATE_UNAVAILABLE
} AmiiboDeviceState;

// ---- the game's side ----
bool amiibo_is_device_present(void);                 // always: the reader is part of the port
AmiiboDeviceState amiibo_get_device_state(void);
void amiibo_start_detection(void);
void amiibo_stop_detection(void);
bool amiibo_has_tag(void);
bool amiibo_mount(void);                             // false without a figure on the reader
void amiibo_unmount(void);
bool amiibo_is_mounted(void);
void amiibo_get_tag_info(void *out);                 // nn::nfp::TagInfo, 0x58 bytes
void amiibo_get_model_info(void *out);               // nn::nfp::ModelInfo, 0x40 bytes
// Who to tell that a figure was found, or taken away. Called without any lock of the reader held. NULL for nobody.
void amiibo_set_event_callbacks(void (*found)(void), void (*gone)(void));

// ---- the player's side: the menu's thread ----
// What the reader does as the page shows it. The game restarts its search many times a second while it waits, so a stop
// only counts after a second.
AmiiboDeviceState amiibo_get_reader_state(void);
bool amiibo_load_file(const char *path);             // read it; false, with the reason in the log, for anything but an amiibo
void amiibo_tap_tag(void);                           // put the loaded one on the reader
bool amiibo_scan_and_tap(const char *path);          // both
void amiibo_remove_tag(void);
void amiibo_tick(void);                              // every frame: takes a figure off when its time is up
// Taking it off by itself, on at start after 2.5 s, as a player lifts a figure once the game has read it. A figure put
// down while this is off stays. Times outside 0.5 to 10 s are ignored.
void amiibo_set_auto_remove(bool on);
bool amiibo_get_auto_remove(void);
void amiibo_set_auto_remove_delay_s(float seconds);
float amiibo_get_auto_remove_delay_s(void);

typedef struct {
    char filename[128];
    uint8_t uuid[7];
    uint8_t character_id[3], series_id, nfp_type;
    uint16_t numbering_id;
} AmiiboInfo;
const AmiiboInfo *amiibo_get_current_info(void);     // of the loaded file; good until the next one is loaded

#ifdef __cplusplus
}
#endif
