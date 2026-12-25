// The surfaces picked with the gloss key (vk_itempick.h): the list and its file, and the frame that finds what is in the
// middle of the picture.
#include "vk_itempick.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "vk.h"
#include "vk_exec.h"
#include "vk_itemtype.h"
#include "vk_matlayer.h"

static const char *const LEVELS[VK_PICK_LEVELS] = {"none", "satin", "polished", "wet"};
static const float VALUES[VK_PICK_LEVELS] = {0, 0.45f, 0.75f, 1};

// ---- The list

static struct {
    VkItemPick p[VK_PICKS_MAX];
    int n;   // read without the lock by vk_itempick_any
    PlatMutex lock;
} P = {.lock = PLAT_MUTEX_INIT};

float vk_itempick_value(int level) { return level > 0 && level < VK_PICK_LEVELS ? VALUES[level] : 0; }
int vk_itempick_any(void) { return __atomic_load_n(&P.n, __ATOMIC_ACQUIRE) > 0; }

static int find(uint64_t id) {
    for (int i = 0; i < P.n; i++)
        if (P.p[i].id == id) return i;
    return -1;
}

int vk_itempick_level(uint64_t id) {
    if (!id || !vk_itempick_any()) return VK_PICK_NONE;
    plat_mutex_lock(&P.lock);
    int i = find(id), level = i < 0 ? VK_PICK_NONE : P.p[i].level;
    plat_mutex_unlock(&P.lock);
    return level;
}

int vk_itempick_list(VkItemPick *out, int cap) {
    plat_mutex_lock(&P.lock);
    int n = P.n < cap ? P.n : cap;
    memcpy(out, P.p, sizeof *out * (size_t)n);
    plat_mutex_unlock(&P.lock);
    return n;
}

static int file_path(char *path, size_t cap) {
    static const char FILE_NAME[] = "glossy-surfaces.txt";
    char *cut = plat_exe_path(path, cap) ? plat_last_sep(path) : NULL;
    if (!cut || (size_t)(cut + 1 - path) + sizeof FILE_NAME > cap) return 0;
    strcpy(cut + 1, FILE_NAME);
    return 1;
}

static void save(void) {   // P.lock held
    char path[PLAT_PATH_MAX];
    size_t cap = 256 + (size_t)P.n * (sizeof P.p[0].name + 32), n;
    char *buf = file_path(path, sizeof path) ? malloc(cap) : NULL;
    if (!buf) return;
    n = (size_t)snprintf(buf, cap, "# Surfaces made glossy with the gloss key: id, satin / polished / wet, name\n");
    for (int i = 0; i < P.n; i++)
        n += (size_t)snprintf(buf + n, cap - n, "%016llx %s %s\n", (unsigned long long)P.p[i].id, LEVELS[P.p[i].level], P.p[i].name);
    if (!plat_file_write_atomic(path, buf, n)) rt_log("vk_itempick: could not write glossy-surfaces.txt");
    free(buf);
}

void vk_itempick_load(void) {
    char path[PLAT_PATH_MAX];
    uint64_t size;
    char *text = file_path(path, sizeof path) ? (char *)plat_file_read(path, &size) : NULL;
    if (!text) return;
    plat_mutex_lock(&P.lock);
    int n = 0;
    for (char *s = text, *next; s && *s && n < VK_PICKS_MAX; s = next) {
        next = strchr(s, '\n');
        if (next) *next++ = 0;
        s[strcspn(s, "\r")] = 0;
        unsigned long long id;
        char word[16];
        int at = 0, level = VK_PICK_NONE;
        if (sscanf(s, "%16llx %15s %n", &id, word, &at) != 2 || !id) continue;   // a comment or a broken line
        for (int l = VK_PICK_SATIN; l < VK_PICK_LEVELS; l++)
            if (!strcasecmp(word, LEVELS[l])) level = l;
        if (level == VK_PICK_NONE) continue;
        P.p[n] = (VkItemPick){.id = id, .level = level};
        snprintf(P.p[n].name, sizeof P.p[n].name, "%s", s + at);
        n++;
    }
    __atomic_store_n(&P.n, n, __ATOMIC_RELEASE);
    plat_mutex_unlock(&P.lock);
    free(text);
    if (n) rt_log("vk_itempick: %d glossy surfaces picked by the player", n);
    vk_itemtype_picks_changed();
}

void vk_itempick_set(uint64_t id, int level) {
    if (!id || level < 0 || level >= VK_PICK_LEVELS) return;
    char name[sizeof P.p[0].name] = "";
    vk_itemtype_name_of_id(id, name, sizeof name);
    plat_mutex_lock(&P.lock);
    int i = find(id), n = P.n;
    if (level == VK_PICK_NONE) {
        if (i >= 0) memmove(&P.p[i], &P.p[i + 1], sizeof P.p[0] * (size_t)(--n - i));
    } else if (i >= 0) {
        P.p[i].level = level;
    } else if (n < VK_PICKS_MAX) {
        P.p[n] = (VkItemPick){.id = id, .level = level};
        memcpy(P.p[n++].name, name, sizeof name);
    }
    __atomic_store_n(&P.n, n, __ATOMIC_RELEASE);
    save();
    plat_mutex_unlock(&P.lock);
    vk_itemtype_picks_changed();
}

void vk_itempick_clear(void) {
    plat_mutex_lock(&P.lock);
    __atomic_store_n(&P.n, 0, __ATOMIC_RELEASE);
    save();
    plat_mutex_unlock(&P.lock);
    vk_itemtype_picks_changed();
}

// The names of the surfaces picked before the texture files were read, once more of them are known. Skin, hair and eyes
// never take a gloss from here (vk_itemtype.c gloss_spirv): one that turns out to be such a part leaves the list again.
static void learn_names(void) {
    static uint32_t seen;
    uint32_t g = vk_itemtype_gen();
    if (seen == g) return;
    seen = g;
    uint64_t body = 0;
    int changed = 0;
    plat_mutex_lock(&P.lock);
    for (int i = 0; i < P.n; i++) {
        if (P.p[i].name[0]) continue;
        int r = vk_itemtype_name_of_id(P.p[i].id, P.p[i].name, sizeof P.p[i].name);
        changed |= r != 0;
        if (r == 2) body = P.p[i].id;
    }
    if (changed) save();
    plat_mutex_unlock(&P.lock);
    if (body) {
        vk_itempick_set(body, VK_PICK_NONE);
        menu_toast(UI_MENU_GLOSS_PICK_BODY, 3500);
    }
}

// ---- The picking frame

// SETTLE: presents until the frame has normally been drawn. NAMES: how long the first press waits for the files' names.
enum { DRAWS = 8192, SETTLE = 3, GIVE_UP = 240, NAMES = 900 };
enum { IDLE, WANTED, ARMED, READING };
typedef struct {
    uint64_t order, id;   // order: the submission, then the op's place in it, as the threads record out of order
    const GfxShader *fs;
    uint32_t area;
    uint8_t type, begun;
} Rec;
static struct {
    volatile int state;
    VkQueryPool pool;
    Rec *r;
    uint32_t n;
    int waited;
} F;

void vk_itempick_hotkey(void) {
    int idle = IDLE;
    vk_itemtype_learn();   // the names
    __atomic_compare_exchange_n(&F.state, &idle, WANTED, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
}

int vk_itempick_armed(void) { return __atomic_load_n(&F.state, __ATOMIC_ACQUIRE) == ARMED; }

uint32_t vk_itempick_note(const VkExec *ex, uint64_t id, int type, const GfxShader *fs) {
    uint32_t i = __atomic_fetch_add(&F.n, 1, __ATOMIC_RELAXED);
    if (i >= DRAWS) return 0;
    F.r[i] = (Rec){ex->fence << 32 | ex->pos, id, fs, ex->pass_w * ex->pass_h, (uint8_t)type, 0};
    return i + 1;
}

void vk_itempick_begin(VkCommandBuffer cb, uint32_t n) {
    vkCmdBeginQuery(cb, F.pool, n - 1, 0);   // any sample will do, so not a precise query
    F.r[n - 1].begun = 1;
}
void vk_itempick_end(VkCommandBuffer cb, uint32_t n) { vkCmdEndQuery(cb, F.pool, n - 1); }

static int ready(void) {
    VkCtx *c = vk_ctx();
    if (!c) return 0;
    if (!F.r && !(F.r = calloc(DRAWS, sizeof *F.r))) return 0;
    if (!F.pool) {
        VkPhysicalDeviceVulkan12Features f12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 f2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f12};
        vkGetPhysicalDeviceFeatures2(c->phys, &f2);
        VkQueryPoolCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_OCCLUSION,
                                    .queryCount = DRAWS};
        if (!f12.hostQueryReset || vkCreateQueryPool(c->device, &qi, NULL, &F.pool) != VK_SUCCESS) {
            F.pool = VK_NULL_HANDLE;
            rt_log("vk_itempick: no occlusion queries to find the surface with");
            return 0;
        }
    }
    vkResetQueryPool(c->device, F.pool, 0, DRAWS);
    F.n = 0, F.waited = 0;
    return 1;
}

// The nearest surface of the main view (the largest G-buffer; smaller ones are other views, such as a mirror's). 1 with
// *best (NULL: nothing there), 0 while a result is outstanding.
static int result(const Rec **best) {
    VkDevice dev = vk_ctx()->device;
    uint32_t n = F.n < DRAWS ? F.n : DRAWS, area = 0;
    *best = NULL;
    for (uint32_t i = 0; i < n; i++)
        if (F.r[i].begun && F.r[i].area > area) area = F.r[i].area;
    for (uint32_t i = 0; i < n; i++) {
        uint64_t v[2] = {0};
        if (!F.r[i].begun) continue;
        VkResult r = vkGetQueryPoolResults(dev, F.pool, i, 1, sizeof v, v, sizeof v,
                                           VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if ((r != VK_SUCCESS && r != VK_NOT_READY) || !v[1]) return 0;
        if (v[0] && F.r[i].area == area && (!*best || F.r[i].order > (*best)->order)) *best = &F.r[i];
    }
    return 1;
}

// The names may still be on their way: the files are read from the first press on.
static int name_pending(const Rec *b) {
    char name[96];
    return b && b->id && b->type != VK_ITEM_TERRAIN && !vk_itemtype_learned() && !vk_itemtype_name_of_id(b->id, name, sizeof name);
}

static void step_surface(const Rec *b) {
    static const UiTextId SAID[VK_PICK_LEVELS] = {UI_MENU_GLOSS_PICK_OFF, UI_MENU_GLOSS_PICK_SATIN_ON,
                                                  UI_MENU_GLOSS_PICK_POLISHED_ON, UI_MENU_GLOSS_PICK_WET_ON};
    int terrain = b && b->type == VK_ITEM_TERRAIN;
    if (!b || (!terrain && !b->id) || !vk_itemtype_can(b->fs)) {
        rt_log("vk_itempick: nothing in the middle can take a gloss (%s)", b ? "no texture file or no gloss output" : "no surface");
        return menu_toast(UI_MENU_GLOSS_PICK_NOTHING, 2500);
    }
    char name[96] = "";
    int level = VK_PICK_SATIN;
    if (terrain) {
        float have = vk_itemtype_gloss(VK_ITEM_TERRAIN);
        while (level < VK_PICK_LEVELS && have > VALUES[level] - 0.01f) level++;
        level %= VK_PICK_LEVELS;
        vk_matlayer_type_set(VK_ITEM_TERRAIN, VALUES[level]);
        vk_matlayer_profile_save();
        snprintf(name, sizeof name, "%s", ui_text(UI_MENU_MATL_TYPE_TERRAIN));
    } else {
        int known = vk_itemtype_name_of_id(b->id, name, sizeof name), have = vk_itempick_level(b->id);
        if (known == 2 && !have) return menu_toast(UI_MENU_GLOSS_PICK_BODY, 3500);
        if (!known && !have) {   // drawn by the game itself: its id is another one the next time
            rt_log("vk_itempick: %016llx comes from no texture file", (unsigned long long)b->id);
            return menu_toast(UI_MENU_GLOSS_PICK_NOTHING, 2500);
        }
        level = (have + 1) % VK_PICK_LEVELS;
        vk_itempick_set(b->id, level);
        if (level && !vk_itempick_level(b->id)) return menu_toast(UI_MENU_GLOSS_PICK_FULL, 3500);
        if (!known) snprintf(name, sizeof name, "%s", ui_text(UI_MENU_GLOSS_PICK_UNNAMED));
    }
    rt_log("vk_itempick: %016llx %s: %s", (unsigned long long)b->id, name, LEVELS[level]);
    menu_toast_name(SAID[level], name, 2500);
}

void vk_itempick_tick(void) {
    if (vk_itempick_any()) learn_names();
    int s = __atomic_load_n(&F.state, __ATOMIC_ACQUIRE);
    if (s == IDLE) return;
    if (s == WANTED) {
        s = ready() ? ARMED : IDLE;
        if (s == IDLE) menu_toast(UI_MENU_GLOSS_PICK_NOTHING, 2500);
    } else if (s == ARMED) {
        s = READING;
    } else if (++F.waited >= SETTLE) {
        const Rec *best;
        int done = result(&best);
        if (done && name_pending(best) && F.waited < NAMES) return;
        if (done) {
            rt_log("vk_itempick: %u surfaces drawn in the frame", F.n);
            step_surface(best);
            s = IDLE;
        } else if (F.waited >= GIVE_UP) {   // a submission never ran: these queries are left alone, the next press makes new ones
            rt_log("vk_itempick: the picking frame gave no result");
            F.pool = VK_NULL_HANDLE;
            s = IDLE;
        }
    }
    __atomic_store_n(&F.state, s, __ATOMIC_RELEASE);
}
