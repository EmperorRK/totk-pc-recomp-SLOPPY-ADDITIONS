// The player's other cameras (mouse_direct.h): aiming, abilities, riding, climbing, the Purah Pad's and more. Each reads the
// stick, makes a turn of it with rates of its own and adds that to an angle it keeps. Two of its loads for each axis are
// calls to mouse_camera_load here: the one of the stick gets the stick without the mouse, and the one of the angle the
// angle with the mouse's degrees. The game's limits, collision and fading come after that, as always.
#include "mouse_direct.h"

#include <math.h>

#include "input.h"
#include "layout.h"

enum {
    CAM_AIM, CAM_SCOPE, CAM_ABILITY, CAM_RECALL, CAM_PURAH_PAD, CAM_LOCK, CAM_LOCK_BOW, CAM_LOCK_HORSE, CAM_HORSE, CAM_CLIMB_THING,
    CAM_CLIMB, CAM_WATERFALL, CAM_SHIELD, CAM_WAKEBOARD, CAM_TALK, CAM_TALK_FREE
};
static const struct { const char *name; uint8_t context; } kinds[] = {
    [CAM_AIM] = {"aiming (bow, throw)", INPUT_CAM_AIM},
    [CAM_SCOPE] = {"scope", INPUT_CAM_SCOPE},
    [CAM_ABILITY] = {"ability", INPUT_CAM_ABILITY},
    [CAM_RECALL] = {"Recall cursor (ability offset mode)", INPUT_CAM_ABILITY},
    [CAM_PURAH_PAD] = {"Purah Pad camera", INPUT_CAM_SCOPE},
    [CAM_LOCK] = {"LockOn / Target", INPUT_CAM_LOCK_ON},
    [CAM_LOCK_BOW] = {"bow lock-on (LockOnAimingAt)", INPUT_CAM_AIM},
    [CAM_LOCK_HORSE] = {"HorseLockOnEmpty", INPUT_CAM_VEHICLE},
    [CAM_HORSE] = {"horse", INPUT_CAM_VEHICLE},
    [CAM_CLIMB_THING] = {"climbing an object (ClimbObj)", INPUT_CAM_FREE_ROAM},
    [CAM_CLIMB] = {"climbing (Tail)", INPUT_CAM_FREE_ROAM},
    [CAM_WATERFALL] = {"waterfall climbing (WaterfallClimb)", INPUT_CAM_FREE_ROAM},
    [CAM_SHIELD] = {"shield surfing", INPUT_CAM_FREE_ROAM},
    [CAM_WAKEBOARD] = {"Wakeboard", INPUT_CAM_FREE_ROAM},
    [CAM_TALK] = {"dialogue (EventMultiTalk)", INPUT_CAM_DISABLED},
    [CAM_TALK_FREE] = {"dialogue (EventTalkManual)", INPUT_CAM_DISABLED},
};

// ---- where they read
//
// One row for each axis a camera turns by: the reads of the stick, then those of the angle, each with its offset in main and
// the instruction that was there. Where there are two of a kind the last one does the work and the first must only give
// the same number: some cameras read the stick for its length before they read it for its direction, and the lock-on
// tests its turn before it adds it. The comment shows where the angle is.
//
// How an axis differs:
enum {
    LIMITED = 1,   // pitch goes through a curve between two limits (+0x1ac, +0x1b0), and past them the stick moves the
                   // camera away from Link instead: what the mouse has left over stays stick
    TESTED = 2,    // the read also decides whether there is input at all, so the mouse must show without turning
    SQUARED = 4,   // the stick moves the distance too, so it keeps the mouse; the turn made of its square (the last
                   // place of the row) is cut to what the stick alone gives
    WATCHED = 8,   // nothing is changed: no angle, or one that goes back with the stick, or a read that is only good to
                   // see that this camera runs
    RANGE = 16,    // not the stick: how far Recall's cursor turns the camera, y here and x before it
};
typedef struct { uint32_t at, was; } Place;
typedef struct { uint8_t camera, axis, how; Place stick[2], angle[2], squared; } Turn;

// 1.2.1 and 1.1.0 add some turns in a function that several cameras share. There the angle is the turn that function is
// given (riding), or the store of what it returned (aiming's pitch).
static const Turn turns_143[] = {
    {CAM_AIM, YAW, 0, {{0x23bee2c, 0xbd4422c1}}, {{0x23beeec, 0xbc5b83a1}}},   // ldr s1, [x29, #-0x48]
    {CAM_AIM, PITCH, 0, {{0x23beb94, 0xbd4426c1}}, {{0x23bebc8, 0xbd415e61}}},   // ldr s1, [x19, #0x15c]
    {CAM_SCOPE, YAW, 0, {{0x23c0a10, 0xbd4422e0}}, {{0x23c0e80, 0xbd405be1}}},   // ldr s1, [sp, #0x58]
    {CAM_SCOPE, PITCH, LIMITED, {{0x23c0a1c, 0xbd4426eb}}, {{0x23c0b00, 0xbd416260}}},   // ldr s0, [x19, #0x160]
    {CAM_ABILITY, YAW, 0, {{0x23d2eec, 0xbd4422e8}}, {{0x23d34cc, 0xbc5b03a1}}},   // ldr s1, [x29, #-0x50]
    {CAM_ABILITY, PITCH, LIMITED, {{0x23d2ef4, 0xbd4426ee}}, {{0x23d3158, 0xbd416260}}},   // ldr s0, [x19, #0x160]
    {CAM_RECALL, YAW, 0, {{0x23d2f30, 0xbd4422e8}}, {{0x23d2f5c, 0xbd41da62}}},   // ldr s2, [x19, #0x1d8]
    {CAM_RECALL, PITCH, 0, {{0x23d2f6c, 0xbd4426e8}}, {{0x23d2f98, 0xbd41de62}}},   // ldr s2, [x19, #0x1dc]
    {CAM_RECALL, PITCH, RANGE, {{0x23d3210, 0xbd400400}}},   // ldr s0, [x0, #0x4]
    {CAM_PURAH_PAD, YAW, 0, {{0x23c2934, 0xbd4422ad}}, {{0x23c2964, 0xbd404be1}}},   // ldr s1, [sp, #0x48]
    {CAM_PURAH_PAD, YAW, WATCHED, {{0x23c2740, 0xbd4422a0}}},   // ldr s0, [x21, #0x420]
    {CAM_PURAH_PAD, PITCH, 0, {{0x23c2890, 0xbd4426ad}}, {{0x23c28b4, 0xbd405261}}},   // ldr s1, [x19, #0x50]
    {CAM_LOCK, YAW, 0, {{0x23d7594, 0xbd442301}}, {{0x23d75b4, 0xbd4023e0}, {0x23d75c4, 0xbd4023e9}}},   // ldr s9, [sp, #0x20]
    {CAM_LOCK, YAW, WATCHED, {{0x23d756c, 0xbd442300}}},   // ldr s0, [x24, #0x420]
    {CAM_LOCK, PITCH, 0, {{0x23d7998, 0xbd442701}}, {{0x23d79b8, 0xbd4023e0}, {0x23d79c8, 0xbd4023ea}}},   // ldr s10, [sp, #0x20]
    {CAM_LOCK_BOW, YAW, 0, {{0x23ced0c, 0xbd4422a9}}, {{0x23ced4c, 0xbd419e61}}},   // ldr s1, [x19, #0x19c]
    {CAM_LOCK_BOW, PITCH, 0, {{0x23cecb4, 0xbd4426a9}}, {{0x23cecf8, 0xbd419a61}}},   // ldr s1, [x19, #0x198]
    {CAM_LOCK_HORSE, YAW, WATCHED, {{0x23cc4b4, 0xbd44232b}}},   // ldr s11, [x25, #0x420]
    {CAM_HORSE, YAW, 0, {{0x23cb274, 0xbd442288}}, {{0x23cb2a0, 0xbd406a61}}},   // ldr s1, [x19, #0x68]
    {CAM_HORSE, PITCH, 0, {{0x23cb3f8, 0xbd4426a8}}, {{0x23cb424, 0xbd406661}}},   // ldr s1, [x19, #0x64]
    {CAM_CLIMB_THING, YAW, 0, {{0x23c3dd0, 0xbd442301}}, {{0x23c3dd8, 0xbd409261}}},   // ldr s1, [x19, #0x90]
    {CAM_CLIMB_THING, PITCH, 0, {{0x23c3d64, 0xbd442701}}, {{0x23c3d70, 0xbd4002c1}}},   // ldr s1, [x22]
    {CAM_CLIMB, YAW, 0, {{0x23d4b14, 0xbd44228c}}, {{0x23d4f34, 0xbd40c260}}},   // ldr s0, [x19, #0xc0]
    {CAM_CLIMB, PITCH, 0, {{0x23d4b1c, 0xbd44268d}}, {{0x23d5028, 0xbd40b661}}},   // ldr s1, [x19, #0xb4]
    {CAM_WATERFALL, YAW, 0, {{0x23dced8, 0xbd4422cd}}, {{0x23dd070, 0xb85cc3a8}}},   // ldr w8, [x29, #-0x34]
    {CAM_WATERFALL, PITCH, WATCHED, {{0x23dd008, 0xbd4426c9}}},   // ldr s9, [x22, #0x424]
    {CAM_SHIELD, YAW, TESTED, {{0x23d0100, 0xbd4422c1}}, {{0x23d087c, 0xbd403fe9}}},   // ldr s9, [sp, #0x3c]
    {CAM_SHIELD, PITCH, SQUARED, {{0x23d0104, 0xbd4426c0}}, {{0x23d02ac, 0xbd40de60}}, {0x23d0a34, 0xbd4013e0}},   // ldr s0, [x19, #0xdc]
    {CAM_WAKEBOARD, YAW, TESTED, {{0x23da694, 0xbd4422c1}}, {{0x23daed8, 0xbd403fe9}}},   // ldr s9, [sp, #0x3c]
    {CAM_WAKEBOARD, PITCH, SQUARED, {{0x23da698, 0xbd4426c0}}, {{0x23da840, 0xbd40da60}}, {0x23da894, 0xbd4017e0}},   // ldr s0, [x19, #0xd8]
    {CAM_TALK, YAW, TESTED, {{0x23c54d4, 0xbd4422eb}}, {{0x23c5554, 0xbd406661}}},   // ldr s1, [x19, #0x64]
    {CAM_TALK, PITCH, 0, {{0x23c542c, 0xbd4426eb}}, {{0x23c546c, 0xbd405e61}}},   // ldr s1, [x19, #0x5c]
    {CAM_TALK_FREE, YAW, 0, {{0x23c9140, 0xbd442309}}, {{0x23c9170, 0xbd407e61}}},   // ldr s1, [x19, #0x7c]
    {CAM_TALK_FREE, PITCH, 0, {{0x23c90ac, 0xbd442709}}, {{0x23c90d8, 0xbd407661}}},   // ldr s1, [x19, #0x74]
};

static const Turn turns_121[] = {
    {CAM_AIM, YAW, 0, {{0x1d34584, 0xbd4422c1}}, {{0x1d345d0, 0xbc5b83a1}}},   // ldr s1, [x29, #-0x48]
    {CAM_AIM, PITCH, 0, {{0x1d34338, 0xbd4426c1}}, {{0x1d34374, 0xbd015660}}},   // str s0, [x19, #0x154]
    {CAM_SCOPE, YAW, 0, {{0x1d35fd4, 0xbd4422e0}}, {{0x1d36224, 0xbd405be1}}},   // ldr s1, [sp, #0x58]
    {CAM_SCOPE, PITCH, LIMITED, {{0x1d35fe0, 0xbd4426e9}}, {{0x1d36280, 0xbd416260}}},   // ldr s0, [x19, #0x160]
    {CAM_ABILITY, YAW, 0, {{0x1d48478, 0xbd4422cf}}, {{0x1d48b38, 0xbc5a83a1}}},   // ldr s1, [x29, #-0x58]
    {CAM_ABILITY, PITCH, LIMITED, {{0x1d48480, 0xbd4426cc}}, {{0x1d48bb4, 0xbd416262}}},   // ldr s2, [x19, #0x160]
    {CAM_RECALL, YAW, 0, {{0x1d48ccc, 0xbd4422c9}}, {{0x1d48cf0, 0xbd41da61}}},   // ldr s1, [x19, #0x1d8]
    {CAM_RECALL, PITCH, 0, {{0x1d48cfc, 0xbd4426c9}}, {{0x1d48d18, 0xbd41de61}}},   // ldr s1, [x19, #0x1dc]
    {CAM_RECALL, PITCH, RANGE, {{0x1d485f8, 0xbd400400}}},   // ldr s0, [x0, #0x4]
    {CAM_PURAH_PAD, YAW, 0, {{0x1d37bcc, 0xbd4422ad}}, {{0x1d37bf4, 0xbd405be1}}},   // ldr s1, [sp, #0x58]
    {CAM_PURAH_PAD, YAW, WATCHED, {{0x1d37a40, 0xbd4422a0}}},   // ldr s0, [x21, #0x420]
    {CAM_PURAH_PAD, PITCH, 0, {{0x1d37b44, 0xbd4426ad}}, {{0x1d37b68, 0xbd405261}}},   // ldr s1, [x19, #0x50]
    {CAM_LOCK, YAW, 0, {{0x1d4c958, 0xbd442321}}, {{0x1d4c97c, 0xbd402be0}, {0x1d4c98c, 0xbd402be9}}},   // ldr s9, [sp, #0x28]
    {CAM_LOCK, YAW, WATCHED, {{0x1d4c930, 0xbd442320}}},   // ldr s0, [x25, #0x420]
    {CAM_LOCK, PITCH, 0, {{0x1d4cd5c, 0xbd442721}}, {{0x1d4cd80, 0xbd402be0}, {0x1d4cd90, 0xbd402beb}}},   // ldr s11, [sp, #0x28]
    {CAM_LOCK_BOW, YAW, 0, {{0x1d44444, 0xbd4422a9}}, {{0x1d44490, 0xbd419e61}}},   // ldr s1, [x19, #0x19c]
    {CAM_LOCK_BOW, PITCH, 0, {{0x1d443e8, 0xbd4426a9}}, {{0x1d44430, 0xbd419a61}}},   // ldr s1, [x19, #0x198]
    {CAM_LOCK_HORSE, YAW, WATCHED, {{0x1d418dc, 0xbd44234b}}},   // ldr s11, [x26, #0x420]
    {CAM_HORSE, YAW, 0, {{0x1d4070c, 0xbd442288}}, {{0x1d40740, 0xbd401be0}}},   // ldr s0, [sp, #0x18]
    {CAM_HORSE, PITCH, 0, {{0x1d408f8, 0xbd4426a8}}, {{0x1d409ac, 0xbd406661}}},   // ldr s1, [x19, #0x64]
    {CAM_CLIMB_THING, YAW, 0, {{0x1d38e08, 0xbd442301}}, {{0x1d38e10, 0xbd409261}}},   // ldr s1, [x19, #0x90]
    {CAM_CLIMB_THING, PITCH, 0, {{0x1d38dac, 0xbd442701}}, {{0x1d38db8, 0xbd4002c1}}},   // ldr s1, [x22]
    {CAM_CLIMB, YAW, 0, {{0x1d4a11c, 0xbd442280}, {0x1d4a150, 0xbd442281}}, {{0x1d4a4a0, 0xbd40c260}}},   // ldr s0, [x19, #0xc0]
    {CAM_CLIMB, PITCH, 0, {{0x1d4a124, 0xbd442681}, {0x1d4a14c, 0xbd442680}}, {{0x1d4a514, 0xbd40b661}}},   // ldr s1, [x19, #0xb4]
    {CAM_WATERFALL, YAW, 0, {{0x1d51e10, 0xbd4422cd}}, {{0x1d51fb8, 0xb9403be8}}},   // ldr w8, [sp, #0x38]
    {CAM_WATERFALL, PITCH, WATCHED, {{0x1d51f48, 0xbd4426c9}}},   // ldr s9, [x22, #0x424]
    {CAM_SHIELD, YAW, TESTED, {{0x1d46108, 0xbd4422e0}, {0x1d4613c, 0xbd4422e1}}, {{0x1d467b4, 0xbd403bec}}},   // ldr s12, [sp, #0x38]
    {CAM_SHIELD, PITCH, SQUARED, {{0x1d46110, 0xbd4426e1}, {0x1d46138, 0xbd4426e0}}, {{0x1d46788, 0xbd40de60}}, {0x1d46910, 0xbd401fa0}},   // ldr s0, [x19, #0xdc]
    {CAM_WAKEBOARD, YAW, TESTED, {{0x1d50738, 0xbd4422c0}, {0x1d5076c, 0xbd4422c1}}, {{0x1d50f20, 0xbd403bec}}},   // ldr s12, [sp, #0x38]
    {CAM_WAKEBOARD, PITCH, SQUARED, {{0x1d50740, 0xbd4426c1}, {0x1d50768, 0xbd4426c0}}, {{0x1d50e5c, 0xbd40da60}}, {0x1d508bc, 0xbd401fa0}},   // ldr s0, [x19, #0xd8]
    {CAM_TALK, YAW, TESTED, {{0x1d3a484, 0xbd44230b}}, {{0x1d3a4e4, 0xbd4002c1}}},   // ldr s1, [x22]
    {CAM_TALK, PITCH, 0, {{0x1d3a3f8, 0xbd44270b}}, {{0x1d3a420, 0xbd4002e1}}},   // ldr s1, [x23]
    {CAM_TALK_FREE, YAW, 0, {{0x1d3e33c, 0xbd442329}}, {{0x1d3e364, 0xbd4002c1}}},   // ldr s1, [x22]
    {CAM_TALK_FREE, PITCH, 0, {{0x1d3e2b0, 0xbd442729}}, {{0x1d3e2d8, 0xbd400301}}},   // ldr s1, [x24]
};

static const Turn turns_110[] = {
    {CAM_AIM, YAW, 0, {{0x1d418a4, 0xbd4422c1}}, {{0x1d418f0, 0xbc5b83a1}}},   // ldr s1, [x29, #-0x48]
    {CAM_AIM, PITCH, 0, {{0x1d41658, 0xbd4426c1}}, {{0x1d41694, 0xbd015660}}},   // str s0, [x19, #0x154]
    {CAM_SCOPE, YAW, 0, {{0x1d4318c, 0xbd4422e0}}, {{0x1d433dc, 0xbd405be1}}},   // ldr s1, [sp, #0x58]
    {CAM_SCOPE, PITCH, LIMITED, {{0x1d43198, 0xbd4426e9}}, {{0x1d43438, 0xbd416260}}},   // ldr s0, [x19, #0x160]
    {CAM_ABILITY, YAW, 0, {{0x1d55638, 0xbd4422cf}}, {{0x1d55cf8, 0xbc5a83a1}}},   // ldr s1, [x29, #-0x58]
    {CAM_ABILITY, PITCH, LIMITED, {{0x1d55640, 0xbd4426cc}}, {{0x1d55d74, 0xbd416262}}},   // ldr s2, [x19, #0x160]
    {CAM_RECALL, YAW, 0, {{0x1d55e8c, 0xbd4422c9}}, {{0x1d55eb0, 0xbd41da61}}},   // ldr s1, [x19, #0x1d8]
    {CAM_RECALL, PITCH, 0, {{0x1d55ebc, 0xbd4426c9}}, {{0x1d55ed8, 0xbd41de61}}},   // ldr s1, [x19, #0x1dc]
    {CAM_RECALL, PITCH, RANGE, {{0x1d557b8, 0xbd400400}}},   // ldr s0, [x0, #0x4]
    {CAM_PURAH_PAD, YAW, 0, {{0x1d44d84, 0xbd4422ad}}, {{0x1d44dac, 0xbc5c03a1}}},   // ldr s1, [x29, #-0x40]
    {CAM_PURAH_PAD, PITCH, 0, {{0x1d44cfc, 0xbd4426ad}}, {{0x1d44d20, 0xbd405261}}},   // ldr s1, [x19, #0x50]
    {CAM_LOCK, YAW, 0, {{0x1d59b18, 0xbd442321}}, {{0x1d59b3c, 0xbd402be0}, {0x1d59b4c, 0xbd402be9}}},   // ldr s9, [sp, #0x28]
    {CAM_LOCK, YAW, WATCHED, {{0x1d59af0, 0xbd442320}}},   // ldr s0, [x25, #0x420]
    {CAM_LOCK, PITCH, 0, {{0x1d59f1c, 0xbd442721}}, {{0x1d59f40, 0xbd402be0}, {0x1d59f50, 0xbd402beb}}},   // ldr s11, [sp, #0x28]
    {CAM_LOCK_BOW, YAW, 0, {{0x1d51604, 0xbd4422a9}}, {{0x1d51650, 0xbd419e61}}},   // ldr s1, [x19, #0x19c]
    {CAM_LOCK_BOW, PITCH, 0, {{0x1d515a8, 0xbd4426a9}}, {{0x1d515f0, 0xbd419a61}}},   // ldr s1, [x19, #0x198]
    {CAM_LOCK_HORSE, YAW, WATCHED, {{0x1d4ea9c, 0xbd44234b}}},   // ldr s11, [x26, #0x420]
    {CAM_HORSE, YAW, 0, {{0x1d4d8cc, 0xbd442288}}, {{0x1d4d900, 0xbd401be0}}},   // ldr s0, [sp, #0x18]
    {CAM_HORSE, PITCH, 0, {{0x1d4dab8, 0xbd4426a8}}, {{0x1d4db6c, 0xbd406661}}},   // ldr s1, [x19, #0x64]
    {CAM_CLIMB_THING, YAW, 0, {{0x1d45fcc, 0xbd442301}}, {{0x1d45fd4, 0xbd409261}}},   // ldr s1, [x19, #0x90]
    {CAM_CLIMB_THING, PITCH, 0, {{0x1d45f70, 0xbd442701}}, {{0x1d45f7c, 0xbd4002c1}}},   // ldr s1, [x22]
    {CAM_CLIMB, YAW, 0, {{0x1d572dc, 0xbd442280}, {0x1d57310, 0xbd442281}}, {{0x1d57660, 0xbd40c260}}},   // ldr s0, [x19, #0xc0]
    {CAM_CLIMB, PITCH, 0, {{0x1d572e4, 0xbd442681}, {0x1d5730c, 0xbd442680}}, {{0x1d576d4, 0xbd40b661}}},   // ldr s1, [x19, #0xb4]
    {CAM_WATERFALL, YAW, 0, {{0x1d5efd0, 0xbd4422cd}}, {{0x1d5f178, 0xb9403be8}}},   // ldr w8, [sp, #0x38]
    {CAM_WATERFALL, PITCH, WATCHED, {{0x1d5f108, 0xbd4426c9}}},   // ldr s9, [x22, #0x424]
    {CAM_SHIELD, YAW, TESTED, {{0x1d532c8, 0xbd4422e0}, {0x1d532fc, 0xbd4422e1}}, {{0x1d53974, 0xbd403bec}}},   // ldr s12, [sp, #0x38]
    {CAM_SHIELD, PITCH, SQUARED, {{0x1d532d0, 0xbd4426e1}, {0x1d532f8, 0xbd4426e0}}, {{0x1d53948, 0xbd40de60}}, {0x1d53ad0, 0xbd401fa0}},   // ldr s0, [x19, #0xdc]
    {CAM_WAKEBOARD, YAW, TESTED, {{0x1d5d8f8, 0xbd4422c0}, {0x1d5d92c, 0xbd4422c1}}, {{0x1d5e0e0, 0xbd403bec}}},   // ldr s12, [sp, #0x38]
    {CAM_WAKEBOARD, PITCH, SQUARED, {{0x1d5d900, 0xbd4426c1}, {0x1d5d928, 0xbd4426c0}}, {{0x1d5e01c, 0xbd40da60}}, {0x1d5da7c, 0xbd401fa0}},   // ldr s0, [x19, #0xd8]
    {CAM_TALK, YAW, TESTED, {{0x1d47648, 0xbd44230b}}, {{0x1d476a8, 0xbd4002c1}}},   // ldr s1, [x22]
    {CAM_TALK, PITCH, 0, {{0x1d475bc, 0xbd44270b}}, {{0x1d475e4, 0xbd4002e1}}},   // ldr s1, [x23]
    {CAM_TALK_FREE, YAW, 0, {{0x1d4b4fc, 0xbd442329}}, {{0x1d4b524, 0xbd4002c1}}},   // ldr s1, [x22]
    {CAM_TALK_FREE, PITCH, 0, {{0x1d4b470, 0xbd442729}}, {{0x1d4b498, 0xbd400301}}},   // ldr s1, [x24]
};

static const struct { const Turn *turns; size_t count; } versions[] = {
    {turns_143, sizeof turns_143 / sizeof *turns_143},
    {turns_121, sizeof turns_121 / sizeof *turns_121},
    {turns_110, sizeof turns_110 / sizeof *turns_110},
};

typedef enum { STICK, ANGLE, SQUARE } Part;
typedef struct { const Turn *turn; Part part; int first; uint32_t was; } Load;   // first: of two

static Load load_at(uint64_t at) {
    int v = RT_V143 ? 0 : RT_V110 ? 2 : 1;
    for (const Turn *t = versions[v].turns, *end = t + versions[v].count; t < end; t++) {
        for (int i = 0; i < 2; i++) {
            if (t->stick[i].at == at) return (Load){t, STICK, i == 0 && t->stick[1].at, t->stick[i].was};
            if (t->angle[i].at == at) return (Load){t, ANGLE, i == 0 && t->angle[1].at, t->angle[i].was};
        }
        if (t->squared.at == at) return (Load){t, SQUARE, 0, t->squared.was};
    }
    rt_fatal("mouse: a camera load at main+%#llx that no table has", (unsigned long long)at);
}

// ---- Recall
//
// Its cursor goes over a camera that stays: the stick moves the cursor (+0x1d8, +0x1dc; 1 is the edge of the screen), and the
// camera follows it by a few degrees (the range). So the world under the cursor moves by both, and the cursor has to go
// as far as makes the mouse's degrees of it.
#define TO_DEGREES 57.2957795f

static float page_factor(const char *set, int at, float most, float otherwise) {   // resolution.c's, when that set is on
    const uint8_t *page = rt_patch_page();
    float f = page && rt_patch_enabled(rt_patch_set(set)) ? guest_f32((uintptr_t)page + (uint64_t)at) : 0;
    return f > 0.5f && f < most ? f : otherwise;
}

static float recall_edge(int axis) {   // the tangent of the angle to the edge; the ability camera sees 50 degrees of height
    float up = tanf(25 / TO_DEGREES * page_factor("fov", 60, 2, 1));
    return axis == PITCH ? up : up * page_factor("aspect", 56, 5, 16.0f / 9);
}

static float recall_move(float cursor, float range, float edge, float degrees) {
    float at = cursor;   // Newton's way: the angle under the cursor grows with it everywhere
    for (int i = 0; i < 5; i++) {
        float missing = degrees - (at - cursor) * range - (atanf(at * edge) - atanf(cursor * edge)) * TO_DEGREES;
        at += missing / (range + TO_DEGREES * edge / (1 + at * edge * at * edge));
    }
    return isfinite(at) ? at - cursor : 0;
}

// ---- the parts of a turn; mouse_lock is held

// What the stick is for this camera, from what the game stored for it. The degrees wait for the angle.
static float stick_part(const Load *l, MouseCamera *cam, uint64_t input, float game) {
    const Turn *t = l->turn;
    const MouseStep *s = mouse_step();
    const int axis = t->axis;
    if (!l->first && cam->left[axis].turn == t) cam->left[axis].turn = NULL;
    if (s->input != input || !s->counts || plat_now_ns() - s->when >= MOUSE_FRESH_NS) return game;
    if (!s->degrees[YAW] && !s->degrees[PITCH] && !s->shaking) return game;   // the game may have changed it since: leave it

    if (t->camera == CAM_ABILITY || t->camera == CAM_RECALL) {   // one camera, and this bit says which of the two it is
        int recall = (guest_u32(input + 0x15c) & 0x100) != 0;
        if (recall != (t->camera == CAM_RECALL)) return game;
        if (recall && !(isfinite(cam->range[axis]) && fabsf(cam->range[axis]) >= 1e-4f)) return game;   // not read yet
    }
    float stick = s->pad[axis], mouse = game - stick, degrees = s->degrees[axis];
    if (t->how & SQUARED) {
        cam->squared.turn = t;
        cam->squared.pad = stick;
        cam->squared.all = game;
        stick = game;
    }
    if (t->how & TESTED && stick == 0 && mouse != 0) stick = copysignf(1e-12f, mouse);
    if (l->first) return stick;

    if (degrees && cam->turned_by[axis] == s->number) degrees = 0;
    if (degrees) cam->turned_by[axis] = s->number;
    if (degrees && t->camera == CAM_RECALL)   // the camera turns against the cursor
        degrees = recall_move(guest_f32(cam->object + (axis == PITCH ? 0x1dc : 0x1d8)), cam->range[axis], recall_edge(axis), -degrees);
    if (degrees && t->how & LIMITED) {
        float pitch = guest_f32(cam->object + 0x160), a = guest_f32(cam->object + 0x1ac), b = guest_f32(cam->object + 0x1b0);
        float room = fminf(fmaxf(pitch + degrees, fminf(a, b)), fmaxf(a, b)) - pitch;
        if (isfinite(pitch) && isfinite(a) && isfinite(b) && pitch + room != pitch + degrees) {
            stick += mouse * (degrees - room) / degrees;
            degrees = room;
        }
    }
    cam->left[axis].turn = t;
    cam->left[axis].step = s->number;
    cam->left[axis].degrees = degrees;
    return stick;
}

static float angle_part(const Load *l, MouseCamera *cam, float angle) {
    const Turn *t = l->turn;
    if (cam->left[t->axis].turn != t) return angle;
    float degrees = cam->left[t->axis].degrees;
    if (!l->first) cam->left[t->axis].turn = NULL;
    if (!degrees) return angle;   // as it is: adding 0 would change a -0
    mouse_step_turned(cam->left[t->axis].step);
    static uint32_t told;
    if (!(told >> t->camera & 1)) rt_log("mouse: %s camera angles directly", kinds[t->camera].name);
    told |= 1u << t->camera;
    return angle + degrees;
}

// The game turned by the square of stick and mouse together.
static float square_part(const Load *l, MouseCamera *cam, float turn) {
    float pad = cam->squared.pad, all = cam->squared.all;
    if (cam->squared.turn != l->turn) return turn;
    cam->squared.turn = NULL;
    return all != 0 && isfinite(turn) ? turn * (pad * fabsf(pad)) / (all * fabsf(all)) : turn;
}

// ---- the hook

// Where the instruction reads or writes: [x<n>] or [sp] with an offset, in fours without a sign (bit 24) or in bytes with one.
// None writes its base register back: the code around a call keeps those registers to itself (recomp/regs.py).
static uint64_t address_of(const Cpu *c, uint32_t was) {
    unsigned n = was >> 5 & 31;
    int64_t offset = was >> 24 & 1 ? (int64_t)(was >> 10 & 0xfff) * 4 : (int32_t)(was << 11) >> 23;
    return (n == 31 ? c->sp : c->x[n]) + (uint64_t)offset;
}

void mouse_camera_load(Cpu *c) {   // in place of the load that the return address follows
    const Load l = load_at(c->x[30] - 4 - MOD_MAIN_BASE);
    const Turn *t = l.turn;
    const uint64_t at = address_of(c, l.was);
    const unsigned reg = l.was & 31;
    const int is_store = !(l.was >> 22 & 1), on = mouse_direct_on();
    mouse_hook_ran(kinds[t->camera].context, t->camera == CAM_SHIELD || t->camera == CAM_WAKEBOARD);
    float was = is_store ? reg_f32(c, reg) : guest_f32(at), v = was;

    plat_mutex_lock(&mouse_lock);
    MouseCamera *cam = mouse_camera(c->x[19]);
    uint64_t base = c->x[l.was >> 5 & 31];   // of a stick: the input object
    if (t->how & RANGE) {
        cam->range[YAW] = guest_f32(at - 4);
        cam->range[PITCH] = was;
    } else if (t->how & WATCHED) {
        MouseStep *s = mouse_step();
        if (on && s->input == base) s->seen_by = kinds[t->camera].name;
    } else if (on) {
        v = l.part == STICK ? stick_part(&l, cam, base, was) : l.part == ANGLE ? angle_part(&l, cam, was) : square_part(&l, cam, was);
    }
    plat_mutex_unlock(&mouse_lock);

    if (is_store) {
        if (v != was) reg_f32_set(c, reg, v = remainderf(v, 360));   // what follows goes on with the register
        guest_f32_set(at, v);
    } else if (l.was >> 26 & 1) {
        reg_f32_set(c, reg, v);
    } else {   // an angle on its way through a general register
        c->x[reg] = 0;
        memcpy(&c->x[reg], &v, sizeof v);
    }
}
