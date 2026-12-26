// Which machine this is, and what that means for the settings: a handheld and a screen that is not 16:9 have defaults of
// their own, over the table's and under everything the player sets, and the menu's "Recommended for this PC" picks a set.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "cfg_own.h"
#include "host.h"
#include "input_map.h"
#include "platform/platform.h"

#define COUNT(a) (sizeof(a) / sizeof *(a))

typedef struct { const char *key, *value; } Pair;

// ---- handhelds. The same values as installer/presets.py, so a first start and the menu's button agree.

#define FHD "1920x1080"
#define WUXGA "1920x1200"
#define WINDOWS_HANDHELD(size, fps) \
    {"FULLSCREEN", "1"}, {"WINDOW_SIZE", size}, {"OUTPUT_RES", size}, {"RENDER_SCALE", "game"}, {"SCENE_UPSCALER", "fsr3"}, \
    {"DLSS", "quality"}, {"VK_PRESENT", "mailbox"}, {"FPS_LIMIT", fps}, {"ANISO", "8"}, {NULL, NULL}

typedef struct {
    const char *setting, *label;   // device_profile's word for it, and what the menu calls it
    const char *products[6];       // it is this one when the product's name holds one of these
    Pair defaults[10];
} Handheld;
static const Handheld handhelds[] = {
    {"deck", "Steam Deck", {"steam deck"},
     {{"FULLSCREEN", "1"}, {"WINDOW_SIZE", "1280x800"}, {"OUTPUT_RES", "1280x800"}, {"RENDER_SCALE", "game"},
      {"VK_PRESENT", "fifo"}, {"FPS_LIMIT", "40"}, {"SCENE_UPSCALER", "off"}, {"ANISO", "8"}, {NULL, NULL}}},
    {"ally", "ASUS ROG Ally", {"rog ally", "rc71l", "rc72l"}, {WINDOWS_HANDHELD(FHD, "60")}},
    {"legion_go", "Lenovo Legion Go", {"legion go", "8apu1", "83e1", "83l3", "83n6"}, {WINDOWS_HANDHELD(WUXGA, "60")}},
    // The larger Claw stands first for its product name; device_profile = claw means the one after it.
    {"claw", "MSI Claw 8", {"claw 8"}, {WINDOWS_HANDHELD(WUXGA, "45")}},
    {"claw", "MSI Claw", {"claw"}, {WINDOWS_HANDHELD(FHD, "45")}},
};

static int holds(const char *text, const char *word) {   // in any case
    size_t n = strlen(word);
    for (; strlen(text) >= n; text++)
        if (cfg_same(text, n, word)) return 1;
    return 0;
}

// What the maker wrote into the machine: "" when it is not there.
#ifdef _WIN32
static void bios_text(const char *name, const char *or_else, char *out, size_t cap) {
    typedef LONG(WINAPI * Read)(HKEY, LPCSTR, LPCSTR, DWORD, LPDWORD, PVOID, LPDWORD);
    HMODULE dll = LoadLibraryA("advapi32.dll");
    Read read = dll ? (Read)(void *)GetProcAddress(dll, "RegGetValueA") : NULL;
    const char *names[] = {name, or_else};
    *out = 0;
    for (int i = 0; read && i < 2 && !*out; i++) {
        DWORD n = (DWORD)cap;
        if (read(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\BIOS", names[i], RRF_RT_REG_SZ, NULL, out, &n)) *out = 0;
    }
    if (dll) FreeLibrary(dll);
}
#define BIOS_VENDOR "SystemManufacturer", "BaseBoardManufacturer"
#define BIOS_PRODUCT "SystemProductName", "BaseBoardProduct"
#else
static void bios_text(const char *name, const char *or_else, char *out, size_t cap) {
    const char *names[] = {name, or_else};
    *out = 0;
    for (int i = 0; i < 2 && !*out; i++) {
        char path[64];
        snprintf(path, sizeof path, "/sys/class/dmi/id/%s", names[i]);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (!fgets(out, (int)cap, f)) *out = 0;
        out[strcspn(out, "\r\n")] = 0;
        fclose(f);
    }
}
#define BIOS_VENDOR "board_vendor", "sys_vendor"
#define BIOS_PRODUCT "product_name", "board_name"
#endif

static const Handheld *this_handheld(void) {   // NULL: a desktop, or a handheld nobody here knows
    char vendor[128], product[128];
    const char *steam = getenv("SteamDeck");
    if (steam && !strcmp(steam, "1")) return &handhelds[0];
    bios_text(BIOS_VENDOR, vendor, sizeof vendor);
    bios_text(BIOS_PRODUCT, product, sizeof product);
    size_t n = strlen(product);
    if (holds(vendor, "valve") && (cfg_same(product, n, "Jupiter") || cfg_same(product, n, "Galileo"))) return &handhelds[0];
    for (size_t i = 0; i < COUNT(handhelds); i++)
        for (const char *const *p = handhelds[i].products; *p; p++)
            if (holds(product, *p)) return &handhelds[i];
    return NULL;
}

// The handheld whose defaults count in this run: device_profile's, or the one it finds. Asked once; a race asks twice and
// gets the same answer.
static const Handheld *profile(void) {
    static const Handheld *found;
    static int asked;
    if (__atomic_load_n(&asked, __ATOMIC_ACQUIRE)) return found;
    const char *set = cfg_raw("TOTK_DEVICE_PROFILE");
    const Handheld *h = NULL;
    if (!set || !*set || cfg_same(set, strlen(set), "auto")) h = this_handheld();
    else
        for (size_t i = 0; i < COUNT(handhelds); i++)
            if (cfg_same(set, strlen(set), handhelds[i].setting)) h = &handhelds[i];
    __atomic_store_n(&found, h, __ATOMIC_RELAXED);
    __atomic_store_n(&asked, 1, __ATOMIC_RELEASE);
    return h;
}

const char *cfg_device_profile(void) {
    const Handheld *h = profile();
    return h ? h->setting : "desktop";
}

// ---- screens. A picture of another shape than 16:9 needs a UI layout made for that shape (tools/ultrawide_layout.py),
// which lies in a folder named after a size. installer/core/shapes.py picks sizes by the same list and the same rules.

typedef struct { unsigned w, h; } Size;
static const Size shaped[] = {
    {2560, 1080}, {3440, 1440}, {3840, 1600}, {5120, 2160},                 // about 21:9
    {3840, 1080}, {5120, 1440}, {7680, 2160},                               // 32:9
    {1280, 800},  {1680, 1050}, {1920, 1200}, {2560, 1600},                 // 16:10
    {1920, 1280}, {2160, 1440}, {2256, 1504}, {2880, 1920}, {3000, 2000},   // 3:2
    {1440, 1080}, {1600, 1200}, {2048, 1536}, {2732, 2048},                 // 4:3
    {2340, 1080}, {3120, 1440}, {2400, 1080}, {3200, 1440},                 // phones
};
#define SAME_SHAPE 0.01   // this much apart, two aspect ratios count as one

static double apart(double a, double b) { return fabs(a / b - 1); }
static double aspect(Size s) { return (double)s.w / s.h; }

int cfg_shape_size(unsigned w, unsigned h, unsigned out[2]) {
    if (!w || !h) return 0;
    double ours = (double)w / h, least = SAME_SHAPE;
    if (apart(ours, 16.0 / 9) <= SAME_SHAPE) return 0;
    const Size *best = NULL;
    for (const Size *s = shaped; s < shaped + COUNT(shaped); s++) {
        double d = apart(aspect(*s), ours);
        if (best ? d < least : d <= least) best = s, least = d;
    }
    // A shape without a size of its own in the list, up to the two ends that the layout tool can do, is its own size.
    if (!best && (ours < 4.0 / 3.0 * (1 - SAME_SHAPE) || ours > 32.0 / 9.0 * (1 + SAME_SHAPE))) return 0;
    out[0] = best ? best->w : w, out[1] = best ? best->h : h;
    return 1;
}

// What output_res is on this screen while nobody sets it: with the screen's shape a first start fills the screen. w = 0
// keeps the table's default. Set by cfg_device_init, before other threads read settings.
static Size screen;
static char screen_text[24];
// Button prompts lie in folders of their own for each shape. Without one the default stays 1920x1080, as the player would
// see the Switch's buttons in place of the chosen ones.
static struct { const char *folder; int there; } prompts[] = {
    {"romfs-patches-xbox", 0},        {"romfs-patches-xbox-label", 0},       {"romfs-patches-xbox-western", 0},
    {"romfs-patches-playstation", 0}, {"romfs-patches-playstation-xbox", 0}, {"romfs-patches-playstation-western", 0},
    {"romfs-patches-pc", 0},
};

static int prompts_fit_screen(void) {
    const char *layout = cfg_raw("TOTK_PAD_LAYOUT");
    const char *folder = input_prompts_folder(input_prompts_pick(cfg_raw("TOTK_PROMPTS"), layout), layout);
    for (size_t i = 0; folder && i < COUNT(prompts); i++)
        if (!strcmp(folder, prompts[i].folder)) return prompts[i].there;
    return 1;
}

// The smallest listed size of the screen's shape that has 1080 lines, or else the largest one that fits.
static Size size_for(int w, int h) {
    Size best = {0, 0};
    if (apart((double)w / h, 16.0 / 9) <= SAME_SHAPE) return best;
    for (const Size *s = shaped; s < shaped + COUNT(shaped); s++) {
        if ((int)s->w > w || (int)s->h > h || apart(aspect(*s), (double)w / h) > SAME_SHAPE) continue;
        int tall = s->h >= 1080, had = best.h >= 1080;
        if (tall != had ? tall : tall ? s->w < best.w : s->w > best.w) best = *s;
    }
    return best;
}

int cfg_screen_size(unsigned out[2]) {
    if (!screen.w || cfg_raw("TOTK_OUTPUT_RES")) return 0;
    out[0] = screen.w, out[1] = screen.h;
    return 1;
}

const char *cfg_device_default(const char *key) {
    const Handheld *h = profile();
    if (!h) return screen.w && cfg_same(key, strlen(key), "OUTPUT_RES") && prompts_fit_screen() ? screen_text : NULL;
    for (const Pair *p = h->defaults; p->key; p++)
        if (cfg_same(key, strlen(key), p->key)) return p->value;
    return NULL;
}

void cfg_device_init(void) {
    const Handheld *h = profile();
    int w, height;
    if (h) {
        rt_log("cfg: device profile %s: defaults for the keys totk.ini does not set (TOTK_DEVICE_PROFILE=desktop turns it off)",
               h->label);
        return;
    }
    if (!plat_screen_size(&w, &height)) return;
    Size s = size_for(w, height);
    if (!s.w) return;
    snprintf(screen_text, sizeof screen_text, "%ux%u", s.w, s.h);
    for (size_t i = 0; i < COUNT(prompts); i++) prompts[i].there = romfs_shaped_prompts_ready(prompts[i].folder, s.w, s.h);
    screen = s;
    if (!cfg_raw("TOTK_OUTPUT_RES") && prompts_fit_screen())
        rt_log("cfg: the display is %dx%d: output_res defaults to %s, its shape (totk.ini output_res sets another)", w,
               height, screen_text);
}

// ---- the recommended settings

// Graphics cards by what their names hold. A name in both lists is in the first ("rtx 5070 ti").
static const char *const fast_cards[] = {"rtx 3090", "rtx 4080", "rtx 4090", "rtx 5070 ti", "rtx 5080", "rtx 5090", "rx 7900",
                                         "rx 9070", NULL};
static const char *const middle_cards[] = {
    "rtx 2060", "rtx 2070", "rtx 2080", "rtx 3060", "rtx 3070", "rtx 3080", "rtx 4060", "rtx 4070", "rtx 5060", "rtx 5070",
    "rx 6600",  "rx 6650",  "rx 6700",  "rx 6750",  "rx 6800",  "rx 6900",  "rx 6950",  "rx 7600",  "rx 7700",  "rx 7800",
    "rx 9060",  "arc a750", "arc a770", "arc b570", "arc b580", NULL};
static const char *const fsr4_cards[] = {"rx 9060", "rx 9070", "rx 9080", NULL};

static int one_of(const char *card, const char *const *names) {
    for (; *names; names++)
        if (holds(card, *names)) return 1;
    return 0;
}

enum { MOST = 12 };   // settings in a recommendation

// Fills p with the settings for this machine and returns how many; *label names it.
static int recommend(const char *card, int mon_w, int mon_h, Pair p[MOST], const char **label) {
    const Handheld *h = this_handheld();
    int n = 0;
    if (h) {
        *label = h->label;
        p[n++] = (Pair){"DEVICE_PROFILE", h->setting};
        for (const Pair *d = h->defaults; d->key; d++) p[n++] = *d;
        return n;
    }
    card = card ? card : "";
    enum { ENTRY, MIDDLE, FAST } level = one_of(card, fast_cards) ? FAST : one_of(card, middle_cards) ? MIDDLE : ENTRY;
    *label = level == FAST ? "High-end desktop" : level == MIDDLE ? "Mid-range desktop" : "Entry desktop";
    // As many lines as the card can do and the screen has; a screen on its side counts by its longer edge.
    int wide = mon_w > mon_h ? mon_w : mon_h, high = mon_w > mon_h ? mon_h : mon_w;
    int lines = level == FAST ? 2160 : level == MIDDLE ? 1440 : 1080;
    if (high > 0 && high < lines) lines = high;
    const char *size = lines >= 2160 && (!wide || wide >= 3840)   ? "3840x2160"
                       : lines >= 1440 && (!wide || wide >= 2560) ? "2560x1440"
                                                                  : "1920x1080";
    const char *upscaler = "fsr3";
    if (level != ENTRY && holds(card, "nvidia") && holds(card, "rtx")) upscaler = "dlss";
#ifdef _WIN32
    else if (level == FAST && one_of(card, fsr4_cards)) upscaler = "fsr4";   // AMD has it for Windows only
#else
    (void)fsr4_cards;
#endif
    const Pair desktop[] = {
        {"DEVICE_PROFILE", "desktop"},
        {"OUTPUT_RES", size},
        {"RENDER_SCALE", level == ENTRY ? "game" : "100"},
        {"FPS_LIMIT", "60"},
        {"ANISO", level == ENTRY ? "8" : "16"},
        {"SHADOW_RES", level == ENTRY ? "game" : "1024"},
        {"SHADOW_SCALE", level == FAST ? "2" : "1"},
        {"SCENE_UPSCALER", upscaler},
        {"DLSS", level == FAST && lines <= 1440 ? "dlaa" : "quality"},
    };
    memcpy(p, desktop, sizeof desktop);
    return COUNT(desktop);
}

int cfg_recommended_preset(const char *gpu_name, int mon_w, int mon_h, char *label_out, size_t label_cap, int apply) {
    Pair p[MOST];
    const char *label;
    int n = recommend(gpu_name, mon_w, mon_h, p, &label);
    if (label_out && label_cap) snprintf(label_out, label_cap, "%s", label);
    if (!apply) return 1;
    for (int i = 0; i < n; i++) {
        char name[64];
        snprintf(name, sizeof name, CFG_PREFIX "%s", p[i].key);
        cfg_set(name, p[i].value);
    }
    return cfg_save();
}

int cfg_recommended_preview(const char *gpu_name, int mon_w, int mon_h, char *out, size_t cap) {
    if (!out || !cap) return 0;
    Pair p[MOST];
    const char *label;
    int n = recommend(gpu_name, mon_w, mon_h, p, &label);
    size_t used = 0;
    *out = 0;
    for (int i = 0; i < n && used < cap; i++) {
        char name[64], small[64];
        snprintf(name, sizeof name, CFG_PREFIX "%s", p[i].key);
        const char *now = cfg_value(name);
        if (!strcmp(now, p[i].value)) continue;
        size_t k = 0;
        do small[k] = cfg_lower(p[i].key[k]);
        while (p[i].key[k++]);
        used += (size_t)snprintf(out + used, cap - used, "%s%s = %s (%s)", used ? "\n" : "", small, p[i].value, *now ? now : "-");
    }
    return 1;
}
