// Keep the player visible near the camera: TOTK_KEEP_PLAYER_VISIBLE (0 or 1, read at start).
//
// The game fades the player out when the camera comes close. The test is a capsule around the player that the actor's
// ActiveCameraAlphaParam describes (Pack/Actor/Player.pack.zs, member Component/ActiveCameraAlphaParam/
// Player.game__component__ActiveCameraAlphaParam.bgyml: Radius 0.25, Height 1.25, LocalCenter 1 m up): the camera
// inside it, the player fades. With the setting on, romfs.c serves a copy of the pack with Radius and Height set to 0,
// so the third-person camera never enters the capsule and the player stays drawn even with the camera against her.
//
// The Purah Pad camera, the scope and the port's first person hide the player another way, through the player
// camera's own hide counter and alpha override (first_person.c, FP_PCAM_HIDE_CNT / FP_PCAM_ALPHA_OVR), so they still
// hide her with the setting on.
//
// A mod's or the merged mods' Player pack is the base when one is served (romfs.c packed_overlay), so a character mod
// keeps its model. Both floats live in the parameter table's root entries, so the new values take the old ones' four
// bytes and nothing moves.
#include <stdint.h>
#include <string.h>

#include "player_fade.h"

#ifndef PLAYER_FADE_NO_RUNTIME
#include "cfg.h"
#include "host.h"
#include "restbl.h"
#endif

static int u32_at(const uint8_t *p, size_t n, size_t off, uint32_t *v) {
    if (off > n || n - off < 4) return 0;
    memcpy(v, p + off, 4);
    return 1;
}

int player_fade_patch_byml(uint8_t *p, size_t n, float was[2]) {
    static const char *const keys_wanted[2] = {"Radius", "Height"};
    uint32_t keys, root, head, khead;
    if (n < 16 || memcmp(p, "YB", 2) || !u32_at(p, n, 4, &keys) || !u32_at(p, n, 12, &root) ||
        !u32_at(p, n, root, &head) || (head & 0xff) != 0xc1 || !u32_at(p, n, keys, &khead) || (khead & 0xff) != 0xc2)
        return -1;
    uint32_t nkeys = khead >> 8;
    size_t slots[2] = {0, 0};   // the value bytes of Radius and Height; 0 not found
    for (uint32_t i = 0; i < head >> 8; i++) {
        uint32_t e, at;
        size_t slot = root + 4 + 8 * (size_t)i;
        if (!u32_at(p, n, slot, &e) || (e & 0xffffff) >= nkeys ||
            !u32_at(p, n, keys + 4 + 4 * (size_t)(e & 0xffffff), &at) || (size_t)keys + at >= n)
            return -1;
        const char *name = (const char *)p + keys + at;
        size_t room = n - (keys + at);
        for (int k = 0; k < 2; k++) {
            size_t len = strlen(keys_wanted[k]);
            if (room <= len || memcmp(name, keys_wanted[k], len + 1)) continue;
            if (e >> 24 != 0xd2 || slot + 8 > n) return -1;   // not a float: a table the port does not know
            slots[k] = slot + 4;
        }
    }
    if (!slots[0] || !slots[1]) return 0;   // both or neither: a half-shrunk capsule would fade at odd distances
    for (int k = 0; k < 2; k++) {
        float zero = 0.0f;
        memcpy(&was[k], p + slots[k], 4);
        memcpy(p + slots[k], &zero, 4);
    }
    return 2;
}

#ifndef PLAYER_FADE_NO_RUNTIME
int player_fade_off_wanted(void) { return cfg_bool("TOTK_KEEP_PLAYER_VISIBLE") != 0; }

typedef struct {
    int tables, odd;
    float was[2];
} FadeCtx;

static void member_patch(const char *name, const uint8_t *data, size_t size, void *ctx) {
    FadeCtx *c = ctx;
    if (!strstr(name, "ActiveCameraAlphaParam/")) return;
    float was[2] = {0, 0};
    int r = player_fade_patch_byml((uint8_t *)data, size, was);   // pack_zs_rewrite's own buffer
    if (r == 2) {
        if (!c->tables) memcpy(c->was, was, sizeof was);
        c->tables++;
    } else {
        c->odd++;
        rt_log("player fade: %s has no float Radius and Height; left as it is", name);
    }
}

static int pack_patch(uint8_t *raw, size_t size, void *ctx) {
    FadeCtx *c = ctx;
    if (!restbl_sarc_each(raw, size, member_patch, c)) {
        rt_log("player fade: the pack is not a SARC archive; the player fades near the camera as in the game");
        return 0;
    }
    if (!c->tables) {
        rt_log("player fade: no ActiveCameraAlphaParam in the player's pack; the player fades near the camera as in "
               "the game");
        return 0;
    }
    rt_log("player fade: off, fade capsule radius %.2f height %.2f -> 0 in %d table%s", c->was[0], c->was[1], c->tables,
           c->tables == 1 ? "" : "s");
    return 1;
}

int player_fade_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    *out = NULL;
    if (!player_fade_off_wanted()) return 0;
    if (!in) return 1;   // romfs.c asks whether the pack is needed before reading it
    FadeCtx c = {0};
    return pack_zs_rewrite("player fade: Pack/Actor/Player.pack.zs", in, n, zsdic, zsdic_n, out, out_n, pack_patch,
                           &c);
}
#endif
