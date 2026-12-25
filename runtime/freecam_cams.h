// The camera components of the game that the free camera moves (freecam.c freecam_hook), and what they held before it.
// The game updates several of them in one frame: the view, but also ones for the map or a scene to come. The free
// camera takes the first that is set to anything as the view, and with it every other that looks from the same spot.
// Needs no game: tests/photo_tools_check.c runs it on memory of its own.
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

enum {   // the fields of a camera component, the same in 1.2.1 and 1.4.3; positions are three doubles
    CAM_LINK = 0x18, CAM_EYE = 0xe8, CAM_TARGET = 0x110,
    CAM_UP = 0x128,             // three floats
    CAM_FOV = 0x13c,            // vertical, radians, float
    CAM_EYE_OVERRIDE = 0x180, CAM_TARGET_OVERRIDE = 0x198,
    CAM_UP_OFFSET = 0x200,      // three floats the game adds to the up vector and never clears by itself
    CAM_USED = CAM_UP_OFFSET + 12 - CAM_EYE,   // the bytes from CAM_EYE on that are read and written here
};

typedef struct {
    uint64_t addr, seen;        // addr 0: a free place; seen: when the game last updated it
    float up_offset[3], fov;    // the game's own; fov 0: it held none
} FreecamCam;

typedef struct {
    FreecamCam cam[8];
    double spot[3];             // where the game's own view is
    uint64_t spot_seen;
    int has_spot;
} FreecamCams;

#define FREECAM_SPOT_M 2.0      // two components this near to each other show the same view
#define FREECAM_SPOT_NS 500000000ull   // a view without an update for this long is gone; the next one starts anew

static inline void *cam_at(uint64_t cam, int field) { return (void *)(uintptr_t)(cam + (unsigned)field); }

static inline float cam_fov(uint64_t cam) {   // 0 when the field holds no angle a view can have
    float rad;
    memcpy(&rad, cam_at(cam, CAM_FOV), sizeof rad);
    return rad > 0.1f && rad < 2.8f ? rad : 0;
}

static inline FreecamCam *cams_find(FreecamCams *s, uint64_t cam) {   // cam 0: a free place
    for (FreecamCam *c = s->cam; c < s->cam + 8; c++)
        if (c->addr == cam) return c;
    return NULL;
}

static inline int cams_any(const FreecamCams *s) {
    uint64_t any = 0;
    for (int i = 0; i < 8; i++) any |= s->cam[i].addr;
    return any != 0;
}

// Gives a component back to the game as it was; readable says whether its memory is still there.
static inline void cams_release(FreecamCam *c, int (*readable)(uint64_t at, uint64_t size)) {
    if (c->addr && readable(c->addr + CAM_EYE, CAM_USED)) {
        memcpy(cam_at(c->addr, CAM_UP_OFFSET), c->up_offset, sizeof c->up_offset);
        if (c->fov) memcpy(cam_at(c->addr, CAM_FOV), &c->fov, sizeof c->fov);
    }
    c->addr = 0;
}

// All at once: one that is paused would get no update of its own in which to do it, and stay tilted.
static inline void cams_release_all(FreecamCams *s, int (*readable)(uint64_t at, uint64_t size)) {
    for (int i = 0; i < 8; i++) cams_release(&s->cam[i], readable);
}

static inline void cams_level(FreecamCams *s) {   // the horizon they get back is level
    for (int i = 0; i < 8; i++) memset(s->cam[i].up_offset, 0, sizeof s->cam[i].up_offset);
}

// The game updated the component cam, which looks from eye at target. Its place when it shows the view, taken now if
// need be; NULL when it does not.
static inline FreecamCam *cams_update(FreecamCams *s, uint64_t cam, const double eye[3], const double target[3], uint64_t now,
                                      int (*readable)(uint64_t at, uint64_t size)) {
    static const double unset[6] = {0, 0, 10, 0, 0, 0};   // eye and target of a component nothing has set
    if (s->has_spot && now - s->spot_seen > FREECAM_SPOT_NS) s->has_spot = 0;
    FreecamCam *c = cams_find(s, cam);
    if (!c) {
        int set = 0;
        double apart = 0;
        for (int k = 0; k < 3; k++) set |= eye[k] != unset[k] || target[k] != unset[3 + k];
        if (!set) return NULL;
        if (!s->has_spot) memcpy(s->spot, eye, sizeof s->spot), s->has_spot = 1;
        for (int k = 0; k < 3; k++) apart = hypot(apart, eye[k] - s->spot[k]);
        if (apart > FREECAM_SPOT_M) return NULL;
        if (!(c = cams_find(s, 0))) {   // full: the one that has waited longest for an update goes
            c = s->cam;
            for (int i = 1; i < 8; i++)
                if (s->cam[i].seen < c->seen) c = &s->cam[i];
            cams_release(c, readable);
        }
        c->addr = cam;
        memcpy(c->up_offset, cam_at(cam, CAM_UP_OFFSET), sizeof c->up_offset);
        c->fov = cam_fov(cam);
    }
    c->seen = s->spot_seen = now;
    return c;
}
