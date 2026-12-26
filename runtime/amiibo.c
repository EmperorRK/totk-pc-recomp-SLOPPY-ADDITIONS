// The amiibo reader (amiibo.h). An amiibo's chip, an NTAG215, holds 540 bytes, and that is what a file has. The game only
// asks which figure it is: the chip's serial number and the amiibo ID, which stand unencrypted in the file. What else a
// console reads and writes (the owner, a game's own data) this game never asks for.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "amiibo.h"
#include "cfg.h"
#include "host.h"
#include "platform/platform.h"

enum { CHIP_BYTES = AMIIBO_DUMP_SIZE, SERIAL = 7 };
enum { AT_CONTAINER = 0x0c, AT_ID = 0x54 };   // where the chip keeps its kind, and the amiibo ID
#define SECOND 1000000000ull

// Everything under one lock. A figure is loaded (its file was read), then placed on the reader, then opened by the game.
static struct {
    PlatMutex lock;
    uint8_t chip[CHIP_BYTES];
    AmiiboInfo info;
    enum { NOTHING, PLACED, OPENED } figure;
    bool loaded, searching;
    bool leaves;                // the figure goes by itself
    bool leave_wanted;          // the setting for the next one
    float stay_s;
    uint64_t placed_ns, stopped_ns, searches;
    void (*found)(void), (*gone)(void);
} reader = {.lock = PLAT_MUTEX_INIT, .leave_wanted = true, .stay_s = 2.5f};

static void lock(void) { plat_mutex_lock(&reader.lock); }

// Leaves the lock and then tells the game, whose event may well make another thread come here at once.
static void unlock_and(void (*tell)(void)) {
    plat_mutex_unlock(&reader.lock);
    if (tell) tell();
}
static void unlock(void) { unlock_and(NULL); }

// ---- the file ----

// The serial number is bytes 0-2 and 4-7. Bytes 3 and 8 check the two halves (ISO 14443-3): a file that was put together
// or damaged fails there.
static const char *wrong_with(const uint8_t *chip, uint64_t bytes) {
    static const uint8_t container[4] = {0xf1, 0x10, 0xff, 0xee};   // an amiibo's; other NTAG215 chips begin with e1
    if (bytes != CHIP_BYTES) return "it does not have the 540 bytes of an amiibo";
    if (memcmp(chip + AT_CONTAINER, container, sizeof container)) return "its chip is not an amiibo's";
    if (chip[3] != (0x88 ^ chip[0] ^ chip[1] ^ chip[2]) || chip[8] != (chip[4] ^ chip[5] ^ chip[6] ^ chip[7]))
        return "its serial number is damaged";
    uint8_t any = 0, all = 0xff;
    for (int i = 0; i < 8; i++)
        if (i != 3) any |= chip[i], all &= chip[i];
    return any == 0 || all == 0xff ? "it has no serial number" : NULL;
}

static void read_info(const char *path) {
    AmiiboInfo *info = &reader.info;
    const uint8_t *chip = reader.chip, *id = chip + AT_ID;
    const char *name = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') name = p + 1;
    *info = (AmiiboInfo){.nfp_type = id[3], .numbering_id = (uint16_t)(id[4] << 8 | id[5]), .series_id = id[6]};
    snprintf(info->filename, sizeof info->filename, "%s", name);
    memcpy(info->character_id, id, 3);
    memcpy(info->uuid, chip, 3);
    memcpy(info->uuid + 3, chip + 4, 4);
}

bool amiibo_load_file(const char *path) {
    if (!path || !*path) return false;
    uint64_t bytes = 0;
    uint8_t *file = plat_file_read(path, &bytes);
    const char *wrong = file ? wrong_with(file, bytes) : "it cannot be read";
    if (wrong) {
        rt_log("amiibo: '%s' was not loaded: %s", path, wrong);
        free(file);
        return false;
    }
    lock();
    memcpy(reader.chip, file, CHIP_BYTES);
    read_info(path);
    reader.loaded = true;
    AmiiboInfo i = reader.info;
    unlock();
    free(file);
    rt_log("amiibo: loaded '%s' (character %02x%02x%02x, series %02x, number %04x)", i.filename, i.character_id[0],
           i.character_id[1], i.character_id[2], i.series_id, i.numbering_id);
    return true;
}

const AmiiboInfo *amiibo_get_current_info(void) { return &reader.info; }

// ---- the player ----

void amiibo_tap_tag(void) {
    lock();
    bool placed = reader.loaded;
    if (placed) {
        if (reader.figure == NOTHING) reader.figure = PLACED;   // over an opened one: the game keeps it open
        reader.placed_ns = plat_now_ns();
        reader.leaves |= reader.leave_wanted;
    }
    unlock_and(placed && reader.searching ? reader.found : NULL);
    if (placed) rt_log("amiibo: '%s' is on the reader", reader.info.filename);
}

bool amiibo_scan_and_tap(const char *path) {
    if (!amiibo_load_file(path)) return false;
    amiibo_tap_tag();
    return true;
}

// Under the lock, which it leaves.
static void take_off(const char *why) {
    bool was_there = reader.figure != NOTHING;
    reader.figure = NOTHING;
    reader.leaves = false;
    unlock_and(was_there ? reader.gone : NULL);
    if (was_there) rt_log("amiibo: the figure left the reader%s", why);
}

void amiibo_remove_tag(void) {
    lock();
    take_off("");
}

// For test runs without a player. TOTK_TEST_AMIIBO=<file> lays that file on the reader whenever the game searches and
// nothing is there, TOTK_TEST_AMIIBO_TAPS times (1): the game keeps searching after a figure it refused, and would
// otherwise read the same one for ever. A file that cannot be loaded is not tried again.
static void test_tap(void) {
    static int done;
    const char *path = cfg_get("TOTK_TEST_AMIIBO"), *times = cfg_get("TOTK_TEST_AMIIBO_TAPS");
    if (!path || !*path || done >= (times && *times ? atoi(times) : 1)) return;
    if (amiibo_get_device_state() == AMIIBO_DEV_STATE_SEARCHING) done = amiibo_scan_and_tap(path) ? done + 1 : INT32_MAX;
}

void amiibo_tick(void) {
    test_tap();
    lock();
    uint64_t now = plat_now_ns(), stay = (uint64_t)((double)reader.stay_s * SECOND);
    if (reader.leaves && now >= reader.placed_ns + stay) take_off(" by itself");
    else unlock();
}

void amiibo_set_auto_remove(bool on) {
    lock();
    reader.leave_wanted = on;
    reader.leaves &= on;
    unlock();
}

bool amiibo_get_auto_remove(void) {
    lock();
    bool on = reader.leave_wanted;
    unlock();
    return on;
}

void amiibo_set_auto_remove_delay_s(float seconds) {
    lock();
    if (seconds >= 0.5f && seconds <= 10) reader.stay_s = seconds;
    unlock();
}

float amiibo_get_auto_remove_delay_s(void) {
    lock();
    float seconds = reader.stay_s;
    unlock();
    return seconds;
}

// ---- the game ----

void amiibo_set_event_callbacks(void (*found)(void), void (*gone)(void)) {
    lock();
    reader.found = found;
    reader.gone = gone;
    unlock();
}

bool amiibo_is_device_present(void) { return true; }

static AmiiboDeviceState state_locked(void) {
    if (reader.figure == OPENED) return AMIIBO_DEV_STATE_TAG_MOUNTED;
    if (reader.figure == PLACED) return AMIIBO_DEV_STATE_TAG_FOUND;
    return reader.searching ? AMIIBO_DEV_STATE_SEARCHING : AMIIBO_DEV_STATE_INITIALIZED;
}

AmiiboDeviceState amiibo_get_device_state(void) {
    lock();
    AmiiboDeviceState state = state_locked();
    unlock();
    return state;
}

AmiiboDeviceState amiibo_get_reader_state(void) {
    lock();
    AmiiboDeviceState state = state_locked();
    if (state == AMIIBO_DEV_STATE_INITIALIZED && reader.stopped_ns && plat_now_ns() - reader.stopped_ns < SECOND)
        state = AMIIBO_DEV_STATE_SEARCHING;
    unlock();
    return state;
}

// The search starts and stops up to tens of times a second: the log has the first three and then every 200th.
void amiibo_start_detection(void) {
    lock();
    reader.searching = true;
    uint64_t n = ++reader.searches;
    unlock_and(reader.figure != NOTHING ? reader.found : NULL);
    if (n <= 3 || n % 200 == 0) rt_log("amiibo: search %llu", (unsigned long long)n);
}

void amiibo_stop_detection(void) {
    lock();
    if (reader.searching) reader.stopped_ns = plat_now_ns();
    reader.searching = false;
    unlock();
}

bool amiibo_has_tag(void) {
    lock();
    bool there = reader.figure != NOTHING;
    unlock();
    return there;
}

bool amiibo_mount(void) {
    lock();
    bool there = reader.figure != NOTHING;
    if (there) reader.figure = OPENED;
    unlock();
    if (there) rt_log("amiibo: the game opened the figure");
    return there;
}

void amiibo_unmount(void) {
    lock();
    bool was_open = reader.figure == OPENED;
    if (was_open) reader.figure = PLACED;
    unlock();
    if (was_open) rt_log("amiibo: the game closed the figure");
}

bool amiibo_is_mounted(void) { return amiibo_get_device_state() == AMIIBO_DEV_STATE_TAG_MOUNTED; }

void amiibo_get_tag_info(void *out) {
    // The serial number has room for 10 bytes; its length follows them.
    struct { uint8_t serial[10], length, unused[21]; uint32_t protocol, kind; uint8_t more[0x30]; } tag = {
        .length = SERIAL, .protocol = 1 /* type A */, .kind = 2 /* an NTAG215 */};
    _Static_assert(sizeof tag == 0x58, "nn::nfp::TagInfo");
    lock();
    memcpy(tag.serial, reader.chip, 3);
    memcpy(tag.serial + 3, reader.chip + 4, 4);
    unlock();
    memcpy(out, &tag, sizeof tag);
}

// The amiibo ID, with the figure's number the other way round than on the chip. That number is what tells several
// figures of one character apart.
void amiibo_get_model_info(void *out) {
    uint8_t model[0x40] = {0};
    lock();
    const uint8_t *id = reader.chip + AT_ID;
    const uint8_t order[7] = {id[0], id[1], id[2], id[6], id[5], id[4], id[3]};   // character, series, number, kind
    unlock();
    memcpy(model, order, sizeof order);
    memcpy(out, model, sizeof model);
}
